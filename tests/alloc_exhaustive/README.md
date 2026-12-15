# `tests/alloc_exhaustive`: the allocator generator

A gate: `lt` runs it as `logos_32_alloc_exhaustive_{smoke,full,refuse}` (`run_gate.sh`). It is ADR 0056's G0: the facts every later row of that ADR is measured against. The pointee table, the Box op templates and their `redundant()` / `infeasible()` rules are `tests/box_exhaustive/boxgen.py`'s, imported (logos_31); the harness is `tests/dyn_exhaustive/dyngen.py`'s. The oracle is rustc 1.98.1 `--edition 2024` with `RUSTC_BOOTSTRAP=1` and `#![feature(allocator_api)]`, compared by stdout plus exit code (abort: SIGABRT on both sides).

## Axes

Program id `<alloc>_<t>_<op>_<ctx>`.

| axis | values |
|---|---|
| alloc | `dflt` (`Box<T>`), `glob` (`Box<T, Global>` written), `bump` (`&'static Bump`, a counting arena by reference), `own` (`Pool` by value: `Clone`, a `Drop`, `!Send`), `zsta` (`Zs`, a ZST by value, not `Clone`, a `Drop`), `ga` (`Box<T>` under a counting `#[global_allocator]`) |
| t | boxgen's 12 pointees |
| op | boxgen's ops (at a stateful alloc every Box constructor goes through `new_in`; `coa` is boxgen's `co*` family there, `dflta` its `default`, `leakal` its `leak`), and the allocator ops: `newin`, `rawrt` (`into_raw_with_allocator` → `from_raw_in`), `nnrt` (the `NonNull` pair), `getal` (`allocator()`), `clonea` (an untyped `clone`: at a non-`Clone` A the probe falls to `&Box`), `layout` (`Layout::for_value`), `count` (the allocator's counters after the scope), `zstnoalloc` (`new_in(Z)` allocates nothing), `dispatch` (`self: Box<Self, A>` through `dyn`), `send`, `eqmix` (`*a == *b` across allocators), `fail` (an allocator that fails: `handle_alloc_error`, abort) |
| ctx | `conc`, `gfn` (`fn pass<T: ?Sized, Al: Allocator>`), `gst` (`W<T: ?Sized, Al: Allocator = Global>`) |

Every stateful allocator prints each `allocate` / `deallocate` with its layout, and `Pool` / `Zs` print their drop, so layout, count and order (content drop, deallocate, the allocator's drop) are stdout in every cell. `ga` counts without printing and prints the live-allocation delta of the scope. `redundant()` keeps one value of an axis that does not apply (`dflt` × a Box op is logos_31's cell; `ga` crosses the ops that allocate or free; an own-value op is concrete only). `infeasible()` is one Rust rule per exclusion (no constructor of `Box<str, A>`; `new_in` of a value that coerces to `str`; `Vec<T, A>` is a later row).

## Hard facts and pending rows

Before any verdict, ADR 0056 D7 (a)–(c):

| fact | asserts | on from |
|---|---|---|
| `D7a-dflt` | `size_of` and `Option` niche of `Box<T>`, 12 pointees: 8 thin, 16 fat | now |
| `D7a-glob-bump` | the same at `Box<T, Global>`; `Box<T, &Bump>` one word more | R3 |
| `D7b-one-call` | -O2 IR of `mk() -> Box<i64> { Box::new(5i64) }`: one call | now |
| `D7b-shim` | that call is `__logos_alloc(i64 8, i64 8)` | the shim (R2a–R2c), or R3 |
| `D7c-zst-param` | no ZST parameter in the defines of `take_g(G, i64)`, `take_gl(Global, i64)`, `take_zs(Zs, i64)` | R3 |

A row LANDS by property: its probe (`PROBES`: R1 `Layout` + `A: Allocator`; R2c a `#[global_allocator]`; R3 `Box<i64, Global>`; R4 `into_raw_with_allocator` / `from_raw_in`) compiles and agrees with rustc; the shim has landed when a lib archive defines `__logos_alloc`. A fact of a row not landed is printed `PENDING` with today's value; from the landing on it holds or the gate is BROKEN (exit 4). No ledger edit turns a fact on. rustc's side of the size tables is checked against the hand table on every run.

## Refuse tier

One template per rule, rustc's code written by hand (`NEG`) and checked on every run: `dispatch` E0038, `dflta` E0277, `eqmix` E0308, `clonea` (typed, non-`Clone` A) E0308, `leakal` (a local allocator) E0597, `send` (`!Send` A) E0277, `newglob` (`Box::new` at a non-Global A) E0308, `gatwo` (two `#[global_allocator]`), `ganot` (not `GlobalAlloc`) E0277. Each has a legal twin `negok_<name>`.

## Verdicts and classes

`MASKED`: rustc refuses and Logos refuses, but Logos could not have compiled the program anyway (a `neg_` whose twin does not agree; a product cell whose row has not landed), so the refusal measures nothing. A ledger row, closing when the row lands. `VALGRIND`: the program agrees, but valgrind reports a heap error (run on the `layout`, `count`, `zstnoalloc` and DROP cells).

The class is the ADR 0056 row that closes the row, by the constructs the program needs (`need_row`): `R1` (an `impl Allocator`, `Layout`), `R2c` (the `ga` family; `ga` × `leak` is R4: Box::leak), `R3` (`Box<T, A>` written, `new_in`, drop over A), `R4` (Box's impls and the stable surface by A: traits, coercion, methods, `into_raw_with_allocator`, `allocator`, `Send`), and `WRONG` (DIFFERS / CRASH), `VALGRIND`, `ADMIT` (a refused program admitted).

## Tiers

| tier | programs | how chosen |
|---|---|---|
| `smoke` | 635 | greedy all-pairs over the feasible product |
| `full` | 6711 | the feasible product (about 75 s at 24 jobs) |
| `refuse` | 18 | 9 templates and their twins |

## Running

    tests/alloc_exhaustive/allocgen.py --tier full --jobs 16 --workdir /tmp/alx --json /tmp/alx.json
    tests/alloc_exhaustive/allocgen.py --emit bump_slice_eq_gfn     # both texts of one program
    tests/alloc_exhaustive/allocgen.py --count                       # tier sizes
