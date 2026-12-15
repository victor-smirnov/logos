# ADR 0058. Opaque type aliases and `impl Trait` in associated types: rustc's model

Status: ACCEPTED (User; U1 resolved). PROPOSED. User approved adopting `type_alias_impl_trait` (TAIT, #63063) and `impl_trait_in_assoc_type` (ATPIT) ; this text is R0. Open questions resolve as rustc does, under the standing ruling of. The ABI may break: a minor bump, with `abi/logos.abi` regenerated in the implementing row's commit.

**Which rustc.** The oracle is rustc 1.98.1 (48a229cea), run with `RUSTC_BOOTSTRAP=1` and `#![feature(type_alias_impl_trait)]` / `#![feature(impl_trait_in_assoc_type)]`. Both features are unstable there (E0658 without them: ta11, ta15) and on master, per the survey. DIVERGENCES A5 applies: there is no gate, and `#![feature(..)]` is accepted and ignored. 1.98.1 uses the current defining-scope rule: a free alias is defined only by an item carrying `#[define_opaque(Alias)]`.

This ADR extends ADR 0041 (return-position `impl Trait` is opaque; D6: RPITIT). It reuses that machinery: the opaque type as a keyed `TypeVar` with registered bounds (`make_opaque_`), `LProgram::opaque_hidden`, mono's reveal, the `MENTIONS_OPAQUE` pre-mono borrow check, and auto-trait leakage. It adds a second kind of defining item. It motivates Deem's iterator and cursor chains without `Box<dyn Iterator>`.

## Problem

**A `type X = impl Trait` alias is transparent, and where it is not transparent it is refused.** The two batteries:
- **rustc**: 20 programs (ta01–ta20), with expectations written before the run.
- **Logos**: 12 twins (lt01–lt18), on origin/main dbc5f92bf (`logosc 0.142.0-preview+worktree-agent-af3574c9cf8a66b7d-gd156224c`, fresh build). Logos does not know `#[define_opaque]` ("cannot find attribute"), so the twins omit it, and each rustc verdict below is the one with the attribute in place.

| twin | program | rustc 1.98.1 | Logos |
|---|---|---|---|
| lt01 | `type It = impl Copy; fn mk() -> It { R { w: 1 } }`, `mk().w` | E0609 | **ADMITS** (prints 1) |
| lt10 | `let r: R = mk()` (the hidden type named) | E0308 | **ADMITS** |
| lt15 | `type It = impl Debug` hiding `i32`, `let x: i32 = mk()` | E0308 | **ADMITS** |
| lt12 | `let a = mk(); let b = a; use a`, hidden `i32` (`Copy`), bound `Debug` | E0382 | **ADMITS** (prints `5 5`) |
| lt16 | two defining fns with different hidden types (`i32`, `i64`) | "concrete type differs from previous defining opaque type use" | **ADMITS** |
| lt17 | an alias no item defines | "unconstrained opaque type" | **ADMITS** |
| lt06 | `struct H { it: It }`, defined through the field | runs, 6 | **refused**: "field `it`: expected impl Iterator, got VecIntoIter<i64>" |
| lt14 | `let x: It = mk()` | runs, 5 | **refused**: E0562 |
| lt08 | `impl Tr for X { type It = impl Iterator<Item = i64>; fn it(&self) -> Self::It }` | runs, 3 | **refused**: "the trait bound `impl Iterator: Iterator` is not satisfied" |
| lt03 | `type It = impl Fn() -> i32`, `mk()()` | runs, 1 | agrees |
| lt07 | generic `type It<T> = impl Iterator<Item = T>` | runs, 6 | agrees |
| lt18 | control: RPIT `fn mk() -> impl Copy`, `mk().w` | E0609 | agrees (ADR 0041) |

So of 12, 3 agree, 6 admit a program rustc refuses, and 3 refuse a legal one.
- The admits are ADR 0041's six RPIT shapes, reopened through an alias: the alias expands to the bare `impl Trait` after ADR 0041's `collect` has already replaced each written `impl` of a signature with its opaque type, so the function falls back to the pre-0041 path (its hidden type becomes its return type).
- The refusals are the positions an RPIT cannot occupy (a field, a `let`, an associated type).

rustc's further rules, from the rustc-only programs:
- two defining fns that agree run (ta04);
- a defining fn that only uses the alias in a `let` defines it (ta19);
- a `pub` alias in a module, defined there and used outside, runs (ta20);
- `Send` leaks from the hidden type (ta12);
- a self-referential hidden type is E0720 (ta13);
- the ATPIT hidden type is not visible (`X.it().len()` on `vec::IntoIter` is E0599, ta09);
- ATPIT through a bound `T: Tr` and through a trait default body runs (ta16).

**Corpus.** No `.logos` file in tests, stdlib, conuco, examples, bench, tools or the probes declares `type X = impl ..`. rustc's ui tests at rust da5114692c9 (/home/logos/cxx/rust): 397 files use `type_alias_impl_trait` and 89 use `impl_trait_in_assoc_type`. The imported tier skipped those that need it (`tests/imported/notes/B167-borrowck-import.md`). There is nothing to migrate. The import is R4.

## Decision

D1. **An opaque alias is one opaque type per alias.**
- `type X<P..> = impl B1 + B2 + 'r;` declares the opaque type keyed `impl#<pkg::X>#<i>` (`i` is the position of the `impl` in the right-hand side, so `type X = (impl A, impl B)` declares two).
- Its type arguments are the alias's parameters. Its bounds are registered as ADR 0041 D1's are (`make_opaque_`, `rpit_bounds_sink_` at the alias).
- Every occurrence of `X<A..>`, in any position, is that opaque type at `A..`. The alias is never expanded to a bare `ImplTrait` again.
- Two occurrences are equal iff they have equal keys and arguments.

D2. **Defining uses (rustc 1.98.1 / master).**
- A free alias is defined only inside an item that carries `#[define_opaque(X, ..)]`. Inside such an item the opaque type is an inference variable, and every use there must infer one hidden type. Outside, it is opaque (D3 of ADR 0041: bounds only, fields and inherent methods refused, `Copy` / `Clone` not leaked, auto traits leaked).
- The hidden types of all defining items must be equal after mapping the alias's parameters ("concrete type differs from previous defining opaque type use").
- A defining use's arguments must be the item's own generic parameters, each once (E0792 otherwise; checked: `fn mk() -> It<i32>` is E0792 "expected generic type parameter, found `i32`").
- An item that names `X` in `#[define_opaque]` and does not constrain it is an error ("item does not constrain `X::{opaque#0}`", checked: tb2), as is an alias that no item defines ("unconstrained opaque type").
- A self-referential hidden type is E0720 (ADR 0041 D4's fixpoint already refuses the cycle).
- The hidden types are recorded in `LProgram::opaque_hidden` under the alias key. Mono reveals them as for RPIT.
- `#[define_opaque]` is sema-only (an attribute with a path list). It needs no grammar change unless the attribute parser refuses path arguments. G0 measures that.

D3. **Positions.** The opaque alias is a type, so it may appear wherever a type may: a struct or enum field (lt06), a `let` annotation (lt14, outside any `impl` in the binding), a generic argument, a tuple, a reference, another alias, a `fn` parameter. A `static` of an alias type is unconstrained without a defining item (rustc: "unconstrained opaque type"), and the generator measures whether it can be defined at all. E0562 stays for a bare `impl Trait` in a `let`, but not for an alias that names one. Defining through a field is a use inside a `#[define_opaque]` item that infers the field's hidden type (ta06).

D4. **ATPIT.** `type A = impl B;` in a trait impl declares the opaque type keyed `impl#<pkg::impl-target as Trait>::A#<i>` over the impl's generic parameters. Its defining scope is that impl's items; no attribute is needed.
- The projection `<X as Tr>::A` normalises to the opaque type, never to the hidden type, so a method of the hidden type is E0599 (ta09).
- Inside the impl it is an inference variable: each method that mentions it must agree.
- It joins ADR 0041 D6's `opaque_impls` table, so a call through a bound (`T: Tr`) and a trait default body see the bound's associated type (ta16), and mono reveals by matching the impl.
- The trait's bounds on `A` (`type It: Iterator<Item = i64>`) are checked against the opaque type's own bounds. Today that comparison is "the trait bound `impl Iterator: Iterator` is not satisfied" (lt08): the bare `ImplTrait` is checked as a type.

D5. **Persistence.** An opaque alias in a module's public interface is persisted with its bounds and its hidden type (rustc writes the hidden type into crate metadata for downstream codegen). This bumps `kSemaVersion`. The ABI file does not record an opaque type, and stdlib declares none, so `abi/logos.abi` is expected to regenerate identical. The row checks it.

The language does not change for a program rustc accepts, except that it now compiles where it was refused.

## Rows

Budgets are compiler sources and headers, comments included. Fixtures, generators, ledgers and `abi/logos.abi` are not counted. A row that reaches 2× its budget stops and reports. Each row: neighbours close in the same commit or become squeue rows with a named reason; the generator's ledger falls monotonically.

| row | content | budget | gate | deletes |
|---|---|---|---|---|
| R0 | this text | — | L0, `/^logos_00_/` | — |
| G0 | generator `logos_3N_opaque_exhaustive` (N = 33, allocated at G0; `logos_32` is ADR 0056's) + ledger, measured on main, with ADR 0041's RPIT/RPITIT as a regression family; squeue row `tait_hidden_type_visible_admitted` (lt01, lt10, lt12, lt15) and `tait_unconstrained_or_disagreeing_admitted` (lt16, lt17) | generator ~600 py | logos_3N ×3 | — |
| R1 | D1 + D2: the alias opaque type, `#[define_opaque]`, agreement, E0792, unconstrained; **closes the 6 admits** | +260 −40 | logos_3N TAIT cells, ADR 0041's fixtures | the alias-to-bare-`ImplTrait` expansion |
| R2 | D3: positions (field, `let`, generic argument, nested) | +120 −30 | logos_3N POS cells | the E0562 arm for an alias |
| R3 | D4: ATPIT | +200 −30 | logos_3N ATPIT cells, logos_28 `proj` cells | — |
| R4 | D5 persistence (`kSemaVersion`), then the import batch of rustc ui `type-alias-impl-trait` / `impl-trait/in-assoc-type` (process: DIVERGENCES §Process) | +60 −0 | `/_fail_/`, imported tier, `logos_00_census_pin` | — |

Total ≈ +640 / −100 compiler (±50%), stdlib 0. Order: G0, R1 (the admits are a parity hole, the R2/R3 refusals are not), R2, R3, R4. Every row is independent of ADR 0055/0056/0057.

## Gate: `logos_3N_opaque_exhaustive`

The generator lives in tests/opaque_exhaustive, with the harness from `../dyn_exhaustive/dyngen.py`. One model renders the Rust program and the Logos twin; they differ only in the header (the twin keeps `#[define_opaque]`, which Logos accepts from R1 on). Program id: `<form>_<bound>_<hidden>_<use>_<defs>`.

| axis | values |
|---|---|
| `form` | `rpit` (ADR 0041), `rpitit` (ADR 0041 D6), `tait`, `taitg` (generic alias `It<T>`), `atpit` |
| `bound` | `Copy`, `Debug`, `Iterator<Item = i64>`, `Fn() -> i32`, a user trait `Tr`, `Tr + Send` |
| `hidden` | a struct `R` with a field and an inherent method, `i32`, a closure, `vec::IntoIter<i64>`, another opaque type |
| `use` | `bmeth` (a method of the bound), `field`, `inh` (an inherent method), `name` (`let r: R = ..`), `gen` (passed to `fn f<T: Debug>` with `Debug` outside the bound), `copy` (use after a copy), `send` (`need::<T: Send>`), `eqty` (`a = mk()` into `let mut a = mk()`), `annot` (`let x: It = ..`), `fieldpos` (a struct field of the alias), `thru` (returned through another fn) |
| `defs` (TAIT / ATPIT) | `one`, `two` agreeing, `two` disagreeing, `none` (unconstrained), `letdef` (defined by a `let` in a `#[define_opaque]` body), `nondef` (E0792: a defining use at a concrete argument) |

Expected verdicts come from rustc only: stdout plus exit code, or the refusal code. There are about 2,000 programs after `redundant()` (`defs` only for `tait` / `taitg` / `atpit`) and `infeasible()` (a hidden type that does not satisfy the bound, e.g. `R` under `Iterator`). The tiers are smoke (all-pairs), full and refuse, the refuse tier with one template per rule: E0609, E0599, E0308, E0382, E0277, "concrete type differs", "unconstrained opaque type", E0792, E0720 and E0562 (a bare `impl` in a `let`), with hand-written `inv_expect()` checked against rustc on every run. The ledger drifts in three directions. Merge tier: logos_3N ×3, with logos_27–31.

Acceptance: the ledger is empty; the merge tier is green; the R4 import batch is recorded.

## G0 record

**Generator** `logos_33_opaque_exhaustive` (tests/opaque_exhaustive, README there; `logos_33` is the next free number on main and origin/deem). The axes are this section's; the use axis prints in every cell. `redundant()` also crosses the defs rustc refuses at the definition (`twodiff`, `none`, `nondef`) with `bmeth` and `thru` only, which brings the product from 3040 to 2088. The oracle runs at `--edition 2021`. Tiers: smoke 78 (all-pairs), full 2088, refuse 23 (10 templates, 10 twins, and 3 `ok_` programs: ta06, ta16, ta19). ta20, a `pub` alias of another module, is R4's: Logos has no inline `mod`.

Of the full 2088:
- rustc compiles 1289, all exit 0;
- rustc refuses 799: E0277 194, E0382 173, "concrete type differs" 120, E0308 88, "unconstrained opaque type" 80, E0609 44, E0599 44, E0792 40, and "item does not constrain" 16 (`atpit` `none`).

rustc refuses each refuse-tier template with the hand-written code, and runs each twin and each `ok_` program.

**Measured on main a47de6f43** (`logosc 0.143.0-preview+…-g5144783c`, fresh build), and re-measured identical, row for row, on main 35f255f8f (`0.144.0-preview+…-g05798e50`, after ADR 0056 R2a and ADR 0057 G0+R1):

| | count |
|---|---|
| full: AGREE (all of them `rpit` / `rpitit`) | 152 |
| full: BOTH_REFUSE (all of them `rpit` / `rpitit`) | 90 |
| full: REFUSES: at `#[define_opaque]` / at the ATPIT bound (lt08) / at VecIntoIter | 742 / 371 / 24 |
| full: MASKED: at the same three refusals | 402 / 221 / 10 |
| full: ADMITS (`tait` / `taitg` at `none`: an alias with no defining item; lt17) | 76 |
| refuse: MASKED / REFUSES / ADMITS (`neg_unconstrained`) | 9 / 13 / 1 |
| ledger by class: R1 / R3 / R2 / STD | 1005 / 595 / 235 / 34 = 1869 |

- `MASKED` (README): rustc refuses, and Logos refuses at a refusal it gives every program of that shape, legal or not. The admits of the battery (lt01, lt10, lt12, lt15, lt16) hide behind the unknown attribute until R1, so the generator cannot see them today; the squeue rows carry them.
- `#[define_opaque(It)]` parses: the error is "cannot find attribute `define_opaque`", not a syntax error. So R1 needs no grammar change for it (D2).
- The two `#![feature(..)]` lines after `package` are accepted and ignored.
- No `tait` / `taitg` / `atpit` cell compiles today, so R2's positions are not measured past the attribute; they surface at R1.
- The ADR 0041 family (`rpit` / `rpitit`, 272 programs) agrees except 30 cells (24 REFUSES, 6 MASKED), all of them class `STD`. The other 4 `STD` rows are `tait` / `taitg` `none` cells.

**Squeue** 20 → 23 (on main 35f255f8f):
- `tait_hidden_type_visible_admitted` (tier 2, `admits`: lt01, lt10, lt12, lt15 in one program);
- `tait_unconstrained_or_disagreeing_admitted` (tier 2, `admits`: lt16, lt17).
  Both twins omit `#[define_opaque]`. R1 closes them, with the attribute restored when the program moves to fail/.
- `vec_into_iter_not_debug_not_send` (tier 3, `refuses`), found on the way: `VecIntoIter<T>` is neither Debug nor Send, where rustc prints `IntoIter([1, 2, 3])`. Reason 3 (its own cost): two stdlib impls and an ABI regeneration, with no opaque-type question in it.

**What each row flips.** The ledger falls monotonically; a closing row is CLOSED drift until its row is deleted.
- **R1:** the 1005 R1 rows. The 76 + 1 ADMITS become BOTH_REFUSE. The 409 MASKED become BOTH_REFUSE, or ADMITS where an admit hid; those ADMITS are CHANGED drift, still R1's to close.
- **R2:** the 235 R2 rows (`annot`, `fieldpos`, `barelet`, `fielddef`).
- **R3:** the 595 `atpit` rows.
- **STD:** the squeue row's fix closes 34 rows.

## R1 record

**Implementation** (sema only; no grammar, stdlib, LIR or persisted-struct change, so no `kSemaVersion` bump: R4 still owns persistence):
- `collect_type_alias` resolves the right-hand side under `rpit_bounds_sink_`. Each `impl` becomes the opaque type keyed `impl#<pkg::X>#i` (`make_opaque_`, `OpaqueDef` over the alias's parameters). `TaitDef` keeps its written `impl` for the defining items. The alias-to-bare-`ImplTrait` expansion is gone: every use, generic or not, is the opaque type at its arguments.
- `#[define_opaque(X, ..)]` is a builtin `Fn` attribute, free fns and impl methods. `collect_fn` files the item's keys (`define_opaque_`). Where its return type names X, `rpit_written` is that type with X replaced by the written `impl`, so the body is checked as an RPIT's body is.
- `tait_record_` checks each defining use (the return's hidden types, and a `let x: X = v` in a defining item, whose binding stays opaque, as rustc's E0599 on `x.get()` shows):
  - the arguments are the item's own distinct parameters: E0792 "expected generic type parameter, found `i32`", or "non-defining opaque type use in defining scope" for a repeated one;
  - E0720 for a self-referential hidden type;
  - the alias's bounds hold of the hidden type (E0277);
  - one item's uses agree (E0308);
  - every defining item agrees over the alias's parameters ("concrete type differs from previous defining opaque type use").
  The hidden type goes to `LProgram::opaque_hidden` under the alias key, and mono reveals it as for an RPIT. "item does not constrain `X::{opaque#0}`" fires at the end of `lower_fn`, and "unconstrained opaque type" after lowering, for an alias no item names.
- **Neighbour (ADR 0041 D4, closed here):** an RPIT whose hidden type contains it (`fn mk() -> impl Debug { (mk(),) }`, also through `Box`) compiled. D4's mono fixpoint only stopped the reveal at depth 32, and nothing refused the cycle. The same `opaque_cycle_` check now refuses it with E0720, as rustc does (fixtures `fail/rpit_cycle_refused`, `fail/rpit_box_cycle_refused`; a `Box<dyn Debug>` recursion stays legal: `pass/rpit_box_dyn_recursion`).
- Generator: `ATTR_PAT` now matches only "cannot find attribute `define_opaque`". R1's own note names the attribute and is a real verdict, not a mask.

**Squeue** 23 → 21: `tait_hidden_type_visible_admitted` and `tait_unconstrained_or_disagreeing_admitted` closed and moved to fail/ with `#[define_opaque]` restored. Fixtures: 16 fail/ and 5 pass/ (`tait_*`, `taitg_*`, `rpit_*cycle*`, `rpit_box_dyn_recursion`), each verdict from a rustc 1.98.1 run. `vec_into_iter_not_debug_not_send` is untouched.

**logos_33 ledger** 1869 → 748:

| class | G0 | R1 |
|---|---|---|
| R1 | 1005 (ADMITS 77, MASKED 409, REFUSES 519) | 0 |
| R2 | 235 (MASKED 1, REFUSES 234) | 1 (REFUSES: `ok_fielddef`, defined through a struct field) |
| R3 | 595 | 595 (MASKED 222, REFUSES 373), unchanged |
| STD | 34 | 152 (MASKED 32, REFUSES 120) |

- Full tier: AGREE 152 → 798, BOTH_REFUSE 90 → 546, ADMITS 76 → 0. Refuse tier: AGREE 10, BOTH_REFUSE 9.
- No `tait` / `taitg` cell is a wrong answer.
- R2's `annot` / `fieldpos` cells closed with R1: a `let x: It` or a field `it: It` outside the defining item is now just a use of the opaque type. Left for R2: defining through a field.
- STD grew because the cells that hid behind the attribute now reach `VecIntoIter<T>`'s missing `Debug` / `Send`.

**Census** base 77e254c69 vs R1, every `.logos` of tests/ (pass, fail, spec, imported; `--test` where the file has `#[test]`), stdlib, conuco, examples, bench and tools: 15201 files, 20 changed, all of them R1's new fixtures (the 21st, `rpit_box_dyn_recursion`, compiles under both). Nothing else in the corpus moves; no file declares an opaque alias. `abi/logos.abi` regenerates identical, so no version bump.

**Compile cost** (callgrind, both binaries from one build dir, Ir): `memoria_ssrle_algebra` 1,817.37M → 1,817.56M (+0.01%), `a43_box_dyn_iterator` 2,387.01M → 2,387.56M (+0.02%), `deem_incr_diff_harness` 25,713M → 25,594M (−0.46%).

**Budget**: declared +220 / −20 (the row's is +260 / −40); actual +224 / −8 compiler sources, comments included.

## R2 record

**Implementation** (sema only):
- `tait_define_(want, got)` is called from `expect_type`, the one judgment that every expecting position goes through: a struct field, a `let` annotation, a call argument, a return, an array or tuple element. It walks `want` alongside `got` through type arguments, tuple elements, pointees and element types. An alias that the current item defines (`tait_active_`) is a defining use wherever it sits (`tait_record_`, with R1's checks), and the expectation continues as its hidden type. A position whose value is the same opaque type is a use, not a definition.
- `tait_reveal_(t)` puts in the hidden type recorded so far, for the judgments that compare after `expect_type`: `check_variance`, `lit_fit_check_`, and the nested-return binding (`finish_return_`). Without the last one, `let o: Option<D> = Some(8i32); o` bound the return hole to `D` itself. That made `D`'s hidden type `D`, so mono's reveal stopped at its depth limit and the program printed `Some(0)`. The program had been refused before R2, so this is not a shipped wrong answer.
- `lower_let`: R1's `ann_defines` special case and the `ann_is_impl` arm are gone. After the E0562 diagnostic, a bare `let x: impl Trait` drops its annotation (`ann = nullptr`), so the binding takes the right-hand side's type, as it did. This is the deleted "E0562 arm for an alias".
- **Neighbour (R1, closed here):** `sema_abi_layout` had no rule for an opaque type. A struct field `d: D` declined, and `struct H { d: D, n: i64 }` was sized 16 against llvm's 32. `LOGOS_VERIFY_LAYOUT` aborts on that disagreement, and `pass/tait_positions_define` reached it. An opaque type is now laid out as its hidden type, which is how mono reveals it. Before its defining body is lowered (the metaprog pass) it has no answer. Its enclosing struct or enum then records none either (`abi_unrevealed_`), and the final pass answers. Within a round the first answer wins, so the metaprog pass's 16 had decided the row.

**Fixtures** (each verdict from a rustc 1.98.1 run): `pass/tait_positions_define` covers a field, `Vec<It>` / `W<It>` / `Option<D>` / tuple through a `let` or a return, and a call argument. `fail/tait_field_outside_defining_refused` is E0308: a struct literal outside the defining item. `fail/tait_nested_let_disagree_refused` is E0308: two `Vec<D>` lets disagree. A 16-cell hand battery (positions × define / disagree / outside / hidden method / bare `let`, with expectations written before the run) agrees with rustc on every cell. For each refusal the reason matches as well: E0308, E0599, E0562, E0507.

**logos_33 ledger** 596 → 595: R2 1 → 0 (`ok_fielddef`). Full tier unchanged (AGREE 918, BOTH_REFUSE 578, MASKED 221, REFUSES 371). Refuse tier AGREE 10 → 11. Every non-`atpit` `annot` / `fieldpos` cell agrees. The 116 POS rows left are `atpit`, class R3.

**Census** D1 tip ffba100b1 vs R2, the same population as R1's (14947 files): 3 changed, all R2's new fixtures. `abi/logos.abi` is untouched, since there is no stdlib change.

**Compile cost** (callgrind, both binaries from one build dir, Ir): `memoria_ssrle_algebra` 1,830.62M → 1,830.45M (−0.01%), `a43_box_dyn_iterator` 2,402.08M → 2,400.61M (−0.06%), `deem_incr_diff_harness` 26,305M → 26,510M (+0.78%). By function, that +205M is in the metaprog JIT: ORC's `EmissionDepUnit` / `AsynchronousSymbolQuery` maps, `jitlink`, and JIT-compiled code at no symbol. The sema functions moved the other way (`ptr_via_mirror`, `generic_args_code` −8.5M each). R1 measured the same program at −0.46%.

**Budget**: declared +60 / −20 (the row's is +120 / −30); actual +66 / −15 compiler sources, comments included.

## Open questions (resolved as rustc)

- Q1. `#[define_opaque(X)]` is required for a free alias (1.98.1; ta02 without it: "unconstrained opaque type"). There is no inference of the defining scope from signatures (the pre-2025 rule).
- Q2. Inside a defining item, the alias is transparent for inference (ta19). Outside, it is opaque by ADR 0041 D3.
- Q3. Auto traits leak (ta12). `Copy` / `Clone` do not (ta18).
- Q4. ATPIT needs no attribute; its defining scope is the impl (ta08, ta16).
- Q5. A generic alias is opaque per argument list; a defining use must pass the item's own distinct parameters (E0792).
- Q6. Regions: a TAIT captures exactly the alias's lifetime parameters. ADR 0041 D5's capture rules for RPIT (deferred there) are not changed here.

## Open questions NOT resolved as rustc (User)

- U1. **Resolved (User): a separate measured row after R3.** **Deem / Canon adoption.** After R3, Deem's iterator and cursor chains and Canon's associated `Iter` types can name their types with ATPIT instead of `Box<dyn Iterator>` (one allocation and a dynamic call per element). Recommendation: convert them as a separate, measured row (callgrind A/B, ADR 0046 compile cost) once R3 lands, and not inside this ADR.

## Out of scope

- `impl Trait` in `let` bindings (a bare `impl` in a binding stays E0562) and in `const` / `static` types without an alias.
- Return-type notation and `impl Trait` in `Fn` bounds (`impl_trait_in_fn_trait_return`).
- The RPIT capture rules (ADR 0041 D5).
