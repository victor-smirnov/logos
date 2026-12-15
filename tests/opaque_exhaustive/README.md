# `tests/opaque_exhaustive`: the opaque-type generator

A gate: `lt` runs it as `logos_33_opaque_exhaustive_{smoke,full,refuse}` (`run_gate.sh`). It is ADR 0058's G0: the facts every later row of that ADR is measured against. The harness (both compilers, verdicts, digest, ledger drift) is `tests/dyn_exhaustive/dyngen.py`'s. The oracle is rustc 1.98.1 `--edition 2021` with `RUSTC_BOOTSTRAP=1`, `#![feature(type_alias_impl_trait)]` and `#![feature(impl_trait_in_assoc_type)]`, compared by stdout plus exit code, or by its refusal. One model renders one text; the Logos twin differs only in the header (`package`, its `use` lines; both keep the two `#![feature]` lines, which Logos accepts and ignores) and in the spelling `VecIntoIter<` for `std::vec::IntoIter<`. The twin keeps `#[define_opaque]`.

## Axes

Program id `<form>_<bound>_<hidden>_<use>_<defs>`.

| axis | values |
|---|---|
| form | `rpit` (`fn mk() -> impl B`, ADR 0041), `rpitit` (`trait Mk { fn it(&self) -> impl B; }`, ADR 0041 D6), `tait` (`type It = impl B;`, `#[define_opaque(It)] fn mk() -> It`), `taitg` (`type It<T> = impl B;`, `fn mk<T>(_t: T) -> It<T>`, used at `It<i32>`), `atpit` (`trait Mk { type It: B; .. }`, `impl Mk for X { type It = impl B; .. }`, named `<X as Mk>::It`) |
| bound | `copy` (`Copy`), `debug` (`Debug`), `iter` (`Iterator<Item = i64>`), `fn` (`Fn() -> i32`), `tr` (a user trait `Tr`), `trsend` (`Tr + Send`) |
| hidden | `r` (`R { w }`: Copy, Debug, Tr, a field, an inherent method), `i32`, `clo` (`\|\| 7`), `viter` (`vec![..].into_iter()`), `opq` (`inner()`, another RPIT of the same bound) |
| use | `bmeth` (a method of the bound), `field` (`x.w`), `inh` (`x.get()`), `name` (`let x: R = ..` / `let x: i32 = ..`), `gen` (`show::<T: Debug>`), `copy` (`let b = a; let c = a;`), `send` (`need::<T: Send>`), `eqty` (`let mut a = mk(); a = mk();`), `annot` (`let x: It = ..`), `fieldpos` (`struct H { it: It }`), `thru` (returned through a non-defining fn) |
| defs | `one`, `two` (a second defining item with the same hidden type), `twodiff` (one with another: `inner()`, or `inner()`'s own type at `opq`), `none` (no defining item: no attribute; at `atpit` a `panic!()` body), `letdef` (`let x: It = hidden; x`), `nondef` (`fn mk<T>(_t: T) -> It<i32>`, E0792) |

Every use prints, so the run compares stdout. `redundant()` keeps one value of an axis that does not apply: `defs` exists for `tait` / `taitg` / `atpit` only, `nondef` for `taitg` only, `annot` / `fieldpos` need a name (the bare `impl` in a `let` is the refuse tier's E0562), and the defs rustc refuses at the definition (`twodiff`, `none`, `nondef`) are crossed with `bmeth` and `thru` only. `infeasible()` is one Rust rule per exclusion: the hidden type must satisfy the bound; only `R` has a field and an inherent method; a closure or an opaque type cannot be named; two closure expressions are two types (`two` at `clo` would be `twodiff`). Anything else rustc refuses stays in the product as a verdict (kind `mixed`): 799 of 2088.

## Refuse tier

One template per rule, rustc's code written by hand (`NEG`) and checked against rustc on every run (GATE BROKEN otherwise): `field` E0609, `inhatpit` E0599 (`X.it().len()` on the ATPIT, ta09), `name` E0308, `copy` E0382, `gen` E0277, `differ` "concrete type differs from previous defining opaque type use", `unconstrained` "unconstrained opaque type", `nondef` E0792, `cycle` E0720, `barelet` E0562. Each has a legal twin `negok_<rule>` that rustc must run. `ok_*` are rustc's legal shapes the product does not render: `fielddef` (defined through a struct field, ta06), `atpitbound` (ATPIT through `T: Mk` and a trait default body, ta16), `letonly` (defined by a `let` only, ta19). ta20 (a `pub` alias of another module) is R4's: Logos has no inline `mod`.

## Verdicts and classes

`MASKED`: rustc refuses and Logos refuses, but at a refusal Logos gives every program of that shape, legal or not, so the refusal measures nothing: the unknown attribute `#[define_opaque]` (before R1; the six admits of ADR 0058's battery hide there), an ATPIT impl refused at its own associated type ("the trait bound `impl Iterator: Iterator` is not satisfied, required by the bound on `Mk::It`", before R3), VecIntoIter's missing impls (STD); and a `neg_` template whose twin does not agree. A ledger row that closes with the row of its class.

The class is the ADR 0058 row that closes the row: `R1` (`tait` / `taitg` and their refuse templates: the alias as one opaque type, `#[define_opaque]`, agreement, E0792, unconstrained), `R2` (`annot`, `fieldpos`, `barelet`, `fielddef`: positions), `R3` (`atpit`), `STD` (a refusal at `VecIntoIter<T>`'s missing `Debug` / `Send`: squeue `vec_into_iter_not_debug_not_send`, no 0058 row), `A41` (an `rpit` / `rpitit` failure: ADR 0041's regression family), `WRONG` (DIFFERS / CRASH).

## Tiers

| tier | programs | how chosen |
|---|---|---|
| `smoke` | 78 | greedy all-pairs over the feasible product |
| `full` | 2088 | the feasible product (about 35 s at 20 jobs) |
| `refuse` | 23 | 10 templates, their twins, 3 `ok_` |

## Running

    tests/opaque_exhaustive/opaquegen.py --tier full --jobs 16 --workdir /tmp/opx --json /tmp/opx.json
    tests/opaque_exhaustive/opaquegen.py --emit tait_copy_r_field_one     # both texts of one program
    tests/opaque_exhaustive/opaquegen.py --count                           # tier sizes
