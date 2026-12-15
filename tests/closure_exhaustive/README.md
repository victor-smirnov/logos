# `tests/closure_exhaustive`: the closure generator

A gate: `lt` runs it as `logos_29_closure_exhaustive_{smoke,full,refuse}` (`run_gate.sh`). It is ADR 0053's R1: the facts every later step of that ADR is measured against. The harness (both compilers, verdicts, digest, ledger drift) is `tests/dyn_exhaustive/dyngen.py`'s; the oracle is rustc 1.98.1 `--edition 2024`, compared by stdout plus exit code.

## Axes

| axis | values |
|---|---|
| caps | 1 capture (`a`), 0, 3 (`a`, `b`, `e`, first mentioned as b, a, e, so capture order is not declaration order), `fi` a fn item, `fp` a fn pointer |
| mode | `move` read, `ref` read by reference, `mut` written through `&mut`, `movemut` written by `move` (state in the closure), `consume` moved in the body, `mixed` (3 captures: b by reference, a by `&mut`, e consumed), `narrow` (`move` reading only `X.f` of `N { f, g }`) |
| ty | `i64`, `d` (`D { n }`, printing its drop and its clone), `String`, `&'static str`, `struct` (`P { u: i64, v: D }`) |
| carrier | local, `H<F>` field, `Vec<F>` filled in a loop, `Option<F>`, `[F; 1]`, `Box<F>`, `Box<dyn Fn*>`, a generic `wrap(f) -> H<F>`, and the returned forms (W3): `-> impl Fn*`, `-> H<impl Fn*>` through `let h = H {..}; return h` and through `wrap`, `-> Option<impl Fn*>`, `-> (impl Fn*, i64)`, `-> Vec<impl Fn*>` from a loop |
| op | `call2` (each element called twice), `size` (`size_of_val` of the closure, `size_of::<H<F>>()`, `size_of::<[F; 3]>()`; one value for `dyn`), `copy` (`let d = c`, call both: W1), `copyb` (`dup<T: Copy>(&c)`), `clone`, `consume` (`eat<F: FnOnce>`), `drop` (timing against "after drop") |

Values are distinct (captures 3, 5, 8, plus 10 per loop iteration; the result weighs a by 1, b by 100, e by 10000), so a lucky layout reads a wrong number. Every `D` prints its drop, so drop count and order are stdout.

Not ops (ADR 0053 Q3): `Option<closure>` sizes and padded capture sizes (every capture here is 8-aligned). The closure's family follows from mode and ty (a `consume` of a Copy value is a by-reference capture, edition 2021); `wrap`'s bound is the closure's own family, since a bound decides the kind of a literal passed to it.

`redundant()` keeps one value of an axis that does not apply (no capture: one mode and ty; `mixed` needs 3 captures). `infeasible()` is one Rust rule per excluded combination. A rustc refusal in the product is still a verdict (`BOTH_REFUSE`/`ADMITS`); at R1 there is none.

## Tiers

| tier | programs | how chosen |
|---|---|---|
| `smoke` | 120 | greedy all-pairs over the feasible product |
| `full` | 3982 | the whole feasible product (about 2 min at 24 jobs) |
| `refuse` | 15 | one template per Rust rule: W4 (`&mut` capture copied, `dup`'d, cloned), E0382 (move-only closure copied, `FnOnce` twice, capture used after `move`), E0596, E0503, E0373, E0597, E0308 (capturing closure to `fn`, two literals, two fn items), E0277 (`Rc` capture not `Send`), E0507 (`Fn` bound on a consuming closure) |

## Clusters (failures.ledger, R1: 2220 rows; after R3: 2205; after R5: 1142; after R6: 455; after R6b: 68)

| cluster | rows | what | closed by |
|---|---|---|---|
| W5 | 0 | a closure was never `Copy`/`Clone` (739 rows at R5; R6 closed 661, the 78 left DIFFER as PC kin and are ledgered PC 36, W2 12, W3 30) | R6 |
| PC | 0 | `move` reading `a.u + a.v.n` (`v: D`) captured more than rustc's precise places, so `D` dropped (or was cloned) with the closure (159 rows at R6; closed by R6b) | R6b (precise places) |
| W3 | 0 (511 at R3) | returned through a carrier: closed by R5 except the `struct` rows, PC's drop timing (and, from R6, its clone): 120 rows at R6, closed by R6b | R5, R6b |
| SZ | 0 (462 at R3) | sizes: closed by R5 except precise places: a `ref`/`mut` struct capture of `a.u + a.v.n` (rustc: two place refs), a Copy `&str` used whole (rustc: `&&str`, 8): 48 rows at R6, closed by R6b | R5, R6b |
| W2 | 0 (274 at R3) | a loop's closures: closed by R5 except the `struct` rows, PC's drop timing (and, from R6, its clone): 60 rows at R6, closed by R6b | R5, R6b |
| N1 | 68 | `size_of_val` of `dyn Fn*`: stdlib `size_of_val<T>` is not `?Sized` | R8 neighbour |
| N2 | 0 | `.clone()` of a fn item / fn pointer refused or ICE (26 rows; closed by R6) | R6 |
| W1 | 0 | a copy shared the captured state (20 rows at R3; closed by R5) | R5 |
| F | 0 | a fn item was 8 bytes, and `Box<fn item>` / `Box<fn ptr>` consumed by `FnOnce` an ICE (15 rows at R1; closed by R3) | R3 |
| W4 | 0 | `let d = c` of a `&mut`-capturing closure admitted (1 row at R1 on d0b06fafe; closed by R2 dbfe6d81b before R1 landed) | R2 |

Every row's verdict is compared exactly. Until ADR 0053 R5 an escaping carrier (`vec`, `ret*`) read a dead stack env, CRASH or DIFFERS varying run to run (lt run 14), and the gate compared the two as one verdict; R5 carries the closure by value and the equivalence is gone.

W6 (`Holder<impl Fn>` well-formedness) is not in this product; it stays ADR 0053 R8's own fixture.

## Found on the way

- An unsuffixed integer literal in a generic struct literal (`N { f: 3, g: 99 }`) is `i32` in Logos whatever a later use asks (`x + a.f` with `x: i64` is refused, E0277); rustc infers `T = i64`. Not about closures; the generator spells `(3) as i64` so the cells measure closures. Kin of squeue `generic_struct_update_literal_infer_refused`.

## Running

    tests/closure_exhaustive/clgen.py --tier full --jobs 24 --workdir /tmp/clx --json /tmp/clx.json
    tests/closure_exhaustive/clgen.py --emit 1_movemut_i64_local_copy     # both texts of one program
