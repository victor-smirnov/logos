# `tests/box_exhaustive`: the Box generator

A gate: `lt` runs it as `logos_31_box_exhaustive_{smoke,full,refuse}` (`run_gate.sh`). It is ADR 0055's R0: the facts every later row of that ADR is measured against. The harness (both compilers, verdicts, digest, ledger drift) is `tests/dyn_exhaustive/dyngen.py`'s; the oracle is rustc 1.98.1 `--edition 2024`, compared by stdout plus exit code.

## Axes

| axis | values |
|---|---|
| t (pointee) | `sized` (`P { a: A, b: A }`), `zst` (`Z`), `arr` (`[i64; 3]`), `slice` (`[i64]`), `slicea` (`[A]`, elements that print their drop), `str`, `dyn` (`dyn Tr`), `dynfn` (`dyn Fn(i64) -> i64`), `sdyn` (`S<dyn Tr>`), `sslice` (`S<[i64]>`), `bbdyn` (`Box<dyn Tr>`), `bbslice` (`Box<[i64]>`) |
| op | place: `rd` (autoderef read), `rdref` (`&*b`), `rdrr` (`&**rb`), `dcoerce` (`let r: &T = &b`), `argco` (`&b` to `fn(&T)`), `wr`, `wrref` (`&mut *b`), `wrrr` (`&mut **rb`), `asg` (`*b = v`, sized), `matchref` (`match *b { ref r => .. }`); move: `mv`, `mvout` (`*b` by value, sized), `part` (a field out of `*b`), `leak` (`Box::leak`); drop: `reasg`, `tmp` (a temporary), `eat` (a concrete callee), `geat` (`fn<U: ?Sized>(Box<U>)`); `gview` (`fn<U: ?Sized>(&Box<U>) -> &U`); method: `inh` (`into_vec` / `into_string`), `usert` (a user trait on T), `poke` (its `&mut self` method); traits: `userbox` (`impl<U: ?Sized> Name for Box<U>`), `eq`, `ord`, `clone`, `debug`, `display`, `default`, `asref`; capture: `capref`, `capmut`, `capmove`; `size` (`size_of_val(&*b)`, `size_of::<Box<T>>()`, `size_of::<Option<Box<T>>>()`); coercion of an unsizing source at `colet`, `coarg`, `coret`, `cofield`, `covariant` (`Some(..)`), `coarray`, `coas`, `cogst` (`W<T> { b: .. }`), `covec` (`vec![..]`) |
| ctx | `conc` (a local), `gfn` (through `fn pass<T: ?Sized>(Box<T>) -> Box<T>`), `gst` (the field of `W<T: ?Sized> { b: Box<T> }`) |
| wrap | `bare`, `opt` (`Option<..>`, `let ob = o.as_mut().unwrap();` once and the place `(*ob)`, the move-out `o.unwrap()`), `vec` (`Vec<..>`, `v[0]`, `v.remove(0)`) |

Every `A` and `Z` prints its drop, so drop count and order are stdout. `redundant()` keeps one value of an axis that does not apply (an op that builds its own value is measured concrete and bare; a generic context is crossed with `bare` and `opt`; a coercion op needs an unsizing source; a write needs a mutable pointee). `infeasible()` is one Rust rule per excluded combination; anything else rustc refuses stays in the product as a verdict (`BOTH_REFUSE` / `ADMITS`, kind `mixed`).

## The invalidation family (`inv_*`)

A loan through the owner's Box, the owner invalidated, then the loan used: rustc's rule that a Box deref is an OWNING step (its content is part of the owner, so invalidating the owner kills a loan of `*q`), where a `&`/`&mut` deref is a borrowing one. Program id `inv_<own>_<loan>_<kill>_<t>_<g>_<use>`:

| axis | values |
|---|---|
| own | `box` (`q: Box<T>`), `bb` (`Box<Box<T>>`), `st` (`H<T> { tag, b: Box<T> }`), `dimpl` (`D<T>` with a user `Deref`), `viaref` (`p = &q`, the loan through p), `viamut` (`m = &mut q`, the loan through m, the kill on `*m`) |
| loan | any reference whose provenance is the Box's content (its lifetime comes from `*q`), by producer: the place `fld` / `fldm` (`&q.f` / `&mut q.f`), `all` / `allm` (`&*q` / `&mut *q`, `&**q` …), `idx` (`&q[0]`, `&q[0..1]`, `&q.t[0]`); a method of `&Box` itself, `meth` (`as_ref()`, `deref()` at `dimpl`); the autoderef'd receiver of a trait method, `rcv` / `rcvm` (`q.me()` / `q.me_m()`, `Look` for every pointee, `dyn Tr` included); an inherent method into the prefix or the tail, `mpre` / `mprem` / `mtl` / `mtlm` (`pre`, `pre_m`, `tl`, `tl_m` of `S` / `P`); a generic fn, `gfn` / `gfnm` (`idr(&*q)` / `idr_m(&mut *q)`, `fn idr<X: ?Sized>(x: &X) -> &X`); a closure, `clo` (`(|| &*q)()`). The user `Deref` / `AsRef` producer is the `dimpl` owner, crossed with every loan |
| kill | `asg` (`q = new`), `inner` (one level in: `*q = v`, `*q = Box`, `q.b = Box`, `**m = v`), `mv`, `eat` (by value to a fn), `drop`, `scope` (the owner's block ends), `repl` (`mem::replace`), `swap`, `sib` (a write to a SIBLING field), `keep` (none: the control) |
| t | `sized`, `slice`, `str`, `dyn`, `sdyn` (`S<dyn Tr>`), `sslice` (`S<[i64]>`) |
| g | `conc`, `gen` (the body in `fn run<T: ?Sized + Look>` instantiated at t) |
| use | `rd`, `wr` (mutable loans), `meth` (`r.look()`), `none` (NLL: always admitted) |

`inv_infeasible()` is one Rust rule per excluded combination. `inv_expect()` is rustc's verdict written BY HAND (E0506 assign, E0505 move, E0597 scope end, E0502/E0499 `replace`/`swap`; a sibling write under a field loan, `keep` and `none` compile); every run checks it against rustc's error code (GATE BROKEN otherwise). Verdicts and classes, by property: a cell whose `keep` twin (the same loan and use, no kill) fails takes the twin's class; a rustc-refused cell Logos refuses while the twin does not compile is `MASKED` (its refusal measures the twin's defect, not the invalidation rule), a ledger row that closes with the twin's class; a failure whose twin agrees depends on the kill: class `INVAL`, which must stay empty. The smoke tier takes the pairwise cover of the family plus every chosen cell's `keep` twin.

## The unsized-tail family (`tail_*`)

Every producer of a struct tail's metadata, by property (ADR 0055 R1, D2 `pointee_meta`). Program id `tail_<prod>_<t>_<g>_<path>`:

| axis | values |
|---|---|
| prod | `fld` (`let r: &T = &q.t;` then `size_of_val(r)`, `r.look()`), `szv` (`size_of_val` of `*q` and of the tail), `alv` (`align_of_val` of both), `meth` (`q.t.look()`), `tlm` (`q.tl()`, `impl<U: ?Sized> S<U> { fn tl(&self) -> &U }`), `cap` (a closure capturing the tail), `uns` (the Box built by a generic unsize `fn mkd<X: Tr>(x: X) -> Box<S<dyn Tr>>`, `mks<X>` to `S<[X]>`) |
| t | `sized` (`S<A>`, the control), `dyn` (`S<dyn Tr>`), `slice` (`S<[i64]>`), `ndyn` / `nslice` (one struct down: `O<X> { k: u8, s: S<X> }`, the tail `q.s.t`) |
| g | `conc`, `gen` (the reading body in `fn run<T: ?Sized + Look>(q0: Box<S<T>>)` instantiated at the tail) |
| path | `loc` (`q`), `st` (`h.b` of `H { tag, b }`), `call` (`*hb(&h)`, `fn hb<U: ?Sized>(h: &H<U>) -> &Box<U>`) |

`tail_infeasible()`: no unsize to a sized tail. 204 programs; rustc compiles and runs all of them. A failure is class `WRONG` (DIFFERS / CRASH) or `LAYOUT`. The smoke tier takes the pairwise cover (34).

## Tiers

| tier | programs | how chosen |
|---|---|---|
| `smoke` | 740 | greedy all-pairs over the feasible product (425), plus the `inv_*` family's (281 with the `keep` twins), plus the `tail_*` family's (34) |
| `full` | 22535 | the whole feasible product: 2504, plus `inv_*` 19827, plus `tail_*` 204 (about 25 min at 28 jobs) |
| `refuse` | 27 | one template per Rust rule: E0161/E0277 (an unsized value by value), E0382, E0594/E0596, E0507, E0505/E0506, E0277 (`Box<dyn Tr>: Tr`), E0369 (`==` / `<` over elements without the trait), E0308, E0599 (`Clone`), E0015 (Box in a const), E0605 |

## Classes (failures.ledger)

The class column names the ADR 0055 row that closes it: `WRONG` (a silent wrong answer or a crash: DIFFERS / CRASH), `ADMIT` (a program rustc refuses), `GENERIC` (a `?Sized` context: `pass`, `W<T>`, `geat`, `gview`, `cogst`; R2a), then the op's class: `PLACE` / `MOVE` / `CAPTURE` (R3), `DROP` (R2b), `METHOD` (R6), `TRAITS` (R2a, R7), `COERCE` (R4), `LAYOUT` (R1). Counts are in the ledger header and ADR 0055 §R0. Every row is a program rustc compiles and runs (exit 0); the 322 programs rustc refuses are the intended negative cells (T without the trait; `&Box<dyn Tr>` to `&dyn Tr`) and must be BOTH_REFUSE.

## Running

    tests/box_exhaustive/boxgen.py --tier full --jobs 16 --workdir /tmp/bxx --json /tmp/bxx.json
    tests/box_exhaustive/boxgen.py --emit slice_eq_conc_bare     # both texts of one program
