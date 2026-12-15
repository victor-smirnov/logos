# ADR 0047. Trait objects: one model, one handle query

Status: ACCEPTED (proposed the same day). DONE: R1–R10 landed (R10 0fa9029b5, ABI 0.120.0). The generator agrees with rustc on 1761/1761 full-tier and 81/81 refuse-tier programs; failures.ledger has no rows. Remaining non-generator gaps are squeue rows (D11 `Box`/`Rc`/`Arc<&dyn>`, fn item through a generic method, `Rc<dyn Fn>` from a fn value, a supertrait item binding in `dyn`, unique-borrow capture), and the census items D4, D8–D10, D13–D16, D18–D20 have been read but never measured. The semantics are Rust's, under the standing ruling "open questions resolve as Rust" (User). Evidence:
- `tests/dyn_exhaustive/CENSUS.md`: clusters, repros, predicate census;
- `tests/dyn_exhaustive/failures.ledger`: the open failures, per program;
- the generator and its gates `logos_27_dyn_exhaustive_{smoke,full,refuse}`.

Superseded in part by ADR 0052 and ADR 0053: `dyn Fn*` is a trait object (0052), and the closure env and `{fn, env}` pair this text mentions as the closure value are gone (0053: a closure is the struct of its captures).

## Problem

`Box<dyn Tr>` has had more defects than any other construct, and new ones keep appearing. About 11% of all commits mention dyn, trait objects or vtables. Hand probes did not converge:
- the ADR 0043 R5 battery found 3 holes the hand-written probes had missed;
- one R4 defect had passed only because two wrong loads cancelled each other out.

`tests/dyn_exhaustive` now enumerates the space. A generator writes each program from one model as Rust and as its Logos twin. rustc 1.98.1, run as `--edition 2024`, is the oracle, and stdout and exit code are compared.

The axes:
- handle: `Box`, `&`, `&mut`, `Rc`, `Arc`;
- container position (7);
- Send/Sync marker (4);
- trait shape (12, including `Fn*` and `Iterator`);
- implementor (4);
- unsize origin (6);
- operation (14).

Measured on `logosc 0.117.0-preview+main-g0506945d`,:

| tier | programs | agree | differ | refuses legal | ICE | crash | admits illegal |
|---|---|---|---|---|---|---|---|
| smoke (all pairs) | 161 | 124 | 5 | 30 | 0 | 2 | – |
| full (+1600 seeded) | 1,761 | 1,342 | 36 | 339 | 33 | 11 | – |
| refuse | 81 | 67 refused | – | – | 4 by ICE | – | 10 |

Failure rate by axis value (full tier):

| axis | worst | best |
|---|---|---|
| trait | `fn` 80%, `fnmut` 69%, `debug` 32%, `display` 28% | `plain` 9%, `generic` 9%, `super` 8% |
| handle | `&mut dyn` 35%, `Arc` 31%, `&dyn` 23% | `Box` 16%, `Rc` 14% |
| origin | generic fn returning the handle 45% | `let`, `ret` 17% |
| op | forwarding impl 42%, iterate 36%, closure 30%, temporary 30% | call 14%, `drop` 13%, upcast 4% |
| pos | struct field 30% | tuple 17% |
| mark | no effect (21–26% for each value) | |

A plain user trait behind `Box` is mostly sound. The holes cluster in four places:
- the `Fn` family;
- `&mut dyn`;
- `Arc`;
- generic creation of borrowed objects.

## Root causes

1. **`dyn Fn` is outside the model.** `dyn Fn(A) -> R` is a closure-function type (`&|i64| -> i64`, `Box<|i64| -> i64>`), not a `Kind::TraitObject`. It has its own callee, coercion, drop and printing paths, and none of the TraitObject rules reach it. 11 of the 19 R-clusters and 2 of the 7 A-clusters live there. Among them are every `&dyn Fn` / `Rc<dyn Fn>` crash and wrong answer: R15, R16, R17.
2. **The handle question has about 75 private answers.** "Is this an owning handle, a borrowed object, the unsized pointee, a smart pointer around dyn?" is asked inline at about 75 sites across sema, obl, mono, mlir_gen and BIR. The shared `TypeRef::fat_borrow` has 2 callers against more than 20 inline copies. The copies disagree on owning versus borrowed, raw, `&mut`, Rc/Arc, `&H` and the Send/Sync bits (CENSUS D1–D20).
3. **Two callee resolvers.** `SemaChecker::lower_invoke_on` (`(e)(args)`) and the path-callee arm of `SemaChecker::lower_call` (`h(args)`) accept different handle types (R02, 84 programs).
4. **Copy-ness of `&mut dyn` is three-way inconsistent.** The obl builtin says Copy; `compute_auto_copy_types` says no TraitObject is Copy; both `is_move_type` copies say a mutable-borrowed TraitObject does not move. The result is the A01 admits: use after move, move out of an index, `clone`.
5. **Smart-pointer recognition by string.** `check_dyn_auto_bounds_at_coercion` and `is_box_deref_call_` compare `struct_name()` with `"Box"` / `"Rc"` / `"Arc"`. `wraps_dyn` (two identical copies) knows Box only, which is R10.
6. **No dyn-compatibility check at the type.** A trait that is not dyn compatible is accepted as `dyn` (A02). With a generic method it then ICEs at vtable emission.

## Decision

**D1. One handle query.** `TypeRef::handle_kind()` returns one of:
- `None`;
- `OwnBox`, `OwnRc`, `OwnArc` (owning, of `dyn`);
- `Ref`, `RefMut` (a borrowed object);
- `Raw`;
- `Pointee` (`UnsizedDyn`).

Each value carries the trait, the arguments, the bindings and the Send/Sync bits. sema, obl, mono, mlir_gen and BIR ask only this query. Every inline copy listed in CENSUS Q1–Q6 is deleted, or rewritten as a call to it. A new inline test of `Kind::TraitObject` together with `const_val` bits outside `sema.hpp` is refused by a lint.

**D2. `dyn Fn` / `dyn FnMut` / `dyn FnOnce` are trait objects of the Fn traits, as in Rust.** `Box<dyn Fn(i64) -> i64>` is `TraitObject(Box)` of `Fn<(i64,)>` with `Output = i64`. The call goes through the vtable slot `call` / `call_mut` / `call_once`. Closure types stay concrete implementors. The closure-function-type spelling of objects is deleted. Std's forwarding impls then decide the handles, as for any trait:
- `&F: Fn`;
- `&mut F: FnMut`;
- `Box<F>: FnOnce`.

`Rc<dyn Fn>` has no `Fn` impl, as in Rust: it is called through `Deref`.

**D3. One callee resolver.** `(e)(args)` and `p(args)` resolve the callee the same way: autoderef the callee type, then pick the Fn-family impl. Rust's overloaded-call rule, nothing more.

**D4. `&mut dyn Tr` is not Copy and moves; `&dyn Tr` is Copy.** obl's builtin, `compute_auto_copy_types` and both `is_move_type` copies answer from D1.

**D5. Smart pointers by lang item, never by string.** `Box` / `Rc` / `Arc` are recognised through `type_is_lang_item` (`owned_box`, `rc`, `arc`) only. A user struct named `Box` is not a box.

**D6. Dyn compatibility is checked at the type `dyn Tr` (E0038).** It is checked where the type is written or resolved, not when a vtable is emitted:
- a method without `where Self: Sized` that is generic, returns `Self`, or takes `Self` by value in a non-receiver position makes the trait not dyn compatible;
- an associated type left unspecified in `dyn Tr` is E0191.

**D7. An unsized place is refused.** A local, argument or temporary whose type is `dyn Tr` is E0277 (Sized). `*rc` may be borrowed, never moved.

**D8. Implied outlives bounds.** The object-lifetime check (`check_object_lifetime_bound`) uses the bounds implied by the fn's argument types (`&'a T` implies `T: 'a`), as rustc's implied-bounds rule does.

**D9. Probe order on every receiver (ADR 0043 D3, completed).** The `Box<T>` / `&T` / `&mut T` impl step comes before the vtable for every receiver whose autoderef passes through that form, not only for an owning-Box local. That covers `&mut dyn Tr`, the places `(*p)` and `(*r)`, and field places.

## Steps

Steps run in order of danger:
1. unsound admits, wrong answers and crashes;
2. the consolidation that closes whole classes;
3. the refusals;
4. the stdlib gap.

Each step is accepted on generator numbers: the clusters it names have no ledger rows left, and no NEW failure appears (the gate's three directions). Counts are full-tier programs at g0506945d.

| step | decision | closes | acceptance |
|---|---|---|---|
| R0 | – | – | This text; the census; the gates and the ledger landed; the diff budget declared before R1 |
| R1 | D4 | A01 (3) | refuse tier: A01 rows 0 |
| R2 | D6, D7 | A02, A03, A04 (6 admits + 4 ICE refusals) | refuse tier: 0 ADMITS outside A05–A07, 0 ICE |
| R3 | – (mlir) | R03 (32 ICE) | full: R03 rows 0; `repros/R03_*` agrees |
| R4 | D9 | R04 (23 DIFFERS) | full: R04 rows 0 |
| R5 | – (sema drop scheduling) | R05 (12 DIFFERS) | full: R05 rows 0 |
| R6 | D2 (representation), D3 | R15, R16, R17, R19, A05, A06 (12 + hand) and R02 (84), R06, R07, R11, R12, R18 | full: no CRASH, no ICE; R02/R06/R07/R11/R12/R15–R19 rows 0; refuse: A05, A06 rows 0 |
| R7 | D1, D5 | the classes of CENSUS D1, D2, D3, D5, D6, D8–D19; R10 (14) | the CENSUS Q1–Q6 sites call `handle_kind` (a lint counts the inline tests: 0); full: R10 rows 0; one new pass fixture per measured D-item |
| R8 | D8 | R01 (89), H01 | full: R01 rows 0 |
| R9 | – | R09 (19), R13 (8), R14 (5), A07 | full + refuse: those rows 0 |
| R10 | – (stdlib) | R08 (59): `impl<T: Display + ?Sized> Display for Arc<T>`, and Debug; ABI regen and minor bump | full: R08 rows 0 |

Diff budgets, declared before each step is implemented (compiler sources and headers, comments included; fixtures and ledger rows not counted). A step that exceeds its budget stops and is re-planned here first.

| step | budget | plan |
|---|---|---|
| R1 | 90 lines | `TypeRef::exclusive_borrow()` (`&mut T`, `&mut dyn Tr`, `&mut dyn FnMut`; raw excluded) and `TypeRef::trait_object_copy()` in sema.hpp; obl's Copy builtin, `compute_auto_copy_types`, the BIR `is_move_type` leaf, `struct_type_is_copy`'s argument guard and `mark_moved_expr` ask them |
| R1 (actual) | 60 lines | as planned, plus the reborrow of `&mut dyn` at coercion sites (`try_implicit_reborrow_mut`, `&*m`, the BIR `AddrOfTemp` shortcut), which a moving `&mut dyn` needs |
| R2 | 60 lines | E0038 asked at every resolution of `dyn Tr` (also the unsized `Box<dyn Tr>` argument form), E0191 whether or not any binding is written; `*h` through a `Deref` impl to an unsized target marks the place unsized, and a static call's argument refuses it as other calls do |
| R2 (actual) | 13 lines | as planned; the stdlib's `str::parse` passed `*self` to `F::from_str` and passes `self` |
| R3 | 15 lines | `MLIRGenImpl::repr_lower`'s Fat arm stores a loaded `{ptr, ptr}` pair value instead of copying from it as an address |
| R3 (actual) | 12 lines | the census named the wrong site: `repr_lower` is not on the path. The by-value dyn field read reaches two memcpy consumers, `gen_arr_lit`'s dyn element store and the closure env copy; each now takes the pair value |
| R4 | 45 lines | `try_method_on_dyn`: the D3 probe (`probe_method_`) is asked for every non-raw receiver, not only an owning-Box local; a borrowed object keeps its own slot when the slot's receiver is its form (rustc's by-value step); `dyn Tr` itself (`*b` written over the owning object, a `*` that lowered to no L-IR deref) skips it, the place `(*p)` over `p: &mut Box<dyn Tr>` does not |
| R5 | 20 lines | a fresh owning object used through a borrowing slot (`mk().get()`) or a fresh owning `Box<dyn Fn/FnMut>` called in place (`(mk())(3)`) is hoisted as a statement temporary (`hoist_stmt_temp`), so it drops at the end of the statement as in rustc; a `dyn FnOnce` call and a by-value slot keep consuming it |
| R6 (re-plan) | – | R6 splits into R6a (D3), R6b (the borrowed `dyn Fn*` handle: R17, R19, A06, H01) and R6c (the refusals R07, R11, R12). D2's representation change (`dyn Fn*` as `Kind::TraitObject` of the Fn traits, called through the `call*` slots) is not needed by R6a: the handle forms already carry the TraitObject const_val layout (owning kind, mut bit, family); R6b decides whether the remaining handle rules can ask D1 on that layout or need D2 |
| R6a | 120 lines | D3: `lower_invoke_on` is the one callee resolver; it autoderefs (`&`, `&mut`, Box, Rc, Arc, any `Deref`) to a closure, fn pointer or Fn-bounded parameter. `lower_call`'s path arm hands it every local handle callee (`&dyn Fn*`, `&&dyn`, `&Box<dyn>`, `Box<dyn>`, `Rc<dyn>`, `&F`); its private `&callable` and `Box<callable>` copies are deleted (the Box `FnOnce` dealloc moves with it). An `FnOnce` reached through a borrow or an Rc is refused (A05). mono's ClosureCall autoderefs `F = &H` the same way (R15). A raw `*mut Closure` addresses the inline pair like `&Closure` (R16: `drop_in_place` in `Rc<dyn Fn>`'s drop). `as` into a `dyn Fn*` object is the `let` coercion (R06, R18) |
| R6a (actual) | +142 −173 lines (net −31) | as planned; the budget was declared late, after the resolver change was half written, and the added lines exceed it by 22 (the Box `FnOnce` dealloc moved into the resolver as `call_box_fn_once_`, and the HR fn-pointer binder instantiation became the shared `fnptr_binder_subst_`). The cast also retypes its value to the target, so two literals cast to one `dyn Fn` object merge in an array literal (5 R11 programs close). Unmasked, not caused: two programs that refused now DIFFER as R17 (a `Vec<&mut dyn FnMut>` drops its referents; `vec![&a as &dyn Fn, ..]` moved-out output); one R06 program now refuses as R19 (`clone` on `&dyn Fn`) |
| R6b | 80 lines | the borrowed `dyn Fn*` handle without D2: `&c` at a borrowed `dyn Fn*` slot takes the slot's type at the one coercion step (`coerce_arg_to_param`), as the `as` cast does, so a store copies the pair instead of the address (R17); a `let` of a closure-typed value owns its pair slot instead of aliasing the source's (R17); obl's builtin answers `&mut dyn Fn: Fn` no (A06); `&F` against `&dyn Fn*` binds `F` to the object and passes the pair's address (H01); `clone` on a shared `&dyn Fn*` is `*self` (R19). D2's representation change stays deferred: none of these rows needs it |
| R6b (actual) | +83 −27 lines | as planned, with the budget declared after the first two edits were written. Three neighbours of the same root closed here: `&(dyn Fn + Sync)` resolved as `&` over the owning form (the R19 rows), so a parenthesised `dyn Fn*` behind `&`/`&mut` is now the borrowed object (`dyn_callable_behind_ref_`); that made the borrowed object a lifetime position, so `fat_borrow` answers yes for it (elision, E0106) and `variance_in_type` got a Closure arm (R12, E0392); `if let Some(p) = &mut o` over `Option<&mut dyn FnMut>` never matched because `Some(&mut c)` was built as `Option<&mut Closure>` (nullable pointer) under the tagged layout, so the two private `wraps_dyn` copies are one predicate `payload_wraps_dyn_` that knows `dyn Fn*`. `&*h` / `&mut *h` reborrow a borrowed `dyn Fn*` as the TraitObject arms do, and mlir-gen's reborrow peephole takes it. 9 R11 programs closed with R17 (vec literals of `&c`). Generator: full 1535/1761 (+16: R17 4, R19 2, R12 1, R11 9), refuse 80/81 (A06) |
| R6c | 70 lines | one unsize step into a `dyn Fn*` object in `coerce_arg_to_param`, its target read by one predicate (`dyn_callable_in_`, also the `as` cast's): a closure under the slot's form (`&`/`&mut`, Box, Rc, Arc) takes the slot's type (R11: the `vec![Box::new(c1), Box::new(c2)]` elements meet at the object); a generic `F` whose Fn-family bound fits the object (signature equal, family at most the object's) is wrapped in a Cast that mlir-gen lowers after mono as the identity when `F` is a closure, and reports as unsupported (D2) when `F` is a fn item or pointer (R07). R12 closed in R6b |
| R6c (actual) | +75 −14 lines | as planned. One neighbour: `check_object_lifetime_bound` took a borrowed `dyn Fn*` for an owned one (`!const_val()`, stale since the family moved into const_val) and demanded `F: 'static` of `&F -> &dyn Fn`; it asks `borrowed_dyn_callable()`. `box_vec_sync_fnmut_generic_lit_reassign` now refuses as R14 (`(v[0])(3)` through Index), unmasked. Generator: full 1566/1761 (+31: R07 23, R11 8), refuse 80/81 |
| R7 | +300 −160 lines | D1: `HandleKind TypeRef::handle_kind()` (sema.hpp, defined in sema.cpp): the form (`OwnBox`/`OwnRc`/`OwnArc`/`Ref`/`RefMut`/`Raw`/`Pointee`), the carrier (TraitObject pair, `dyn Fn*` object, or the Rc/Arc struct at T = `dyn Tr`, the last by lang item), the mut, Send and Sync bits and the object type. `owning_trait_object`, `trait_owning_kind` and `mut_borrowed_trait_object` are deleted; their call sites ask `handle_kind()` (mechanical, about 105 lines changed). D5: `payload_wraps_dyn_` knows the Rc/Arc object (R10), `check_dyn_auto_bounds_at_coercion`, `is_box_deref_call_` and BIR's residency test ask the lang items. Measured D-items: D1/D11 (`&dyn Tr` written as a Box/Rc/Arc argument resolves to the unsized pointee: `IS_REF` is read under `unsized_ok_`), D2 (`owndyn_`/`refdyn_`/`udyn_` omit the bindings: `Box<dyn Iterator<Item = i64>>` and `<Item = String>` share code, segfault), D5 (`cast_permitted_`: `Box<dyn> as &dyn`, `&dyn as &mut dyn` admitted), D6 (`coerce_dyn_upcast`: `Box<dyn Sub>` into `&dyn Super` admitted), D17 (`&mut &dyn Tr` calls a `&mut self` slot). The lint `dyn_handle_lint.sh` (gate `logos_00_dyn_handle_lint`) counts the accessor calls, `Kind::TraitObject` beside `const_val`, and `struct_name()` compared with Box/Rc/Arc outside sema.hpp/sema.cpp: 0. Neighbour: a fn item or fn pointer unsized into `dyn Fn*` (concrete: sema refused; generic `F`: mlir-gen bug_null) admits and runs |
| R7 (actual) | +344 −178 lines | over the declared +300 by 44 (the fn-value lowering, `fn_value_as_dyn_callable_`, took 68 lines: an owning `Box<dyn Fn*>` holds a heap pair whose env is a fresh {free-glue, fn} cell; the plan had none for it). As planned otherwise: `handle_kind()`; the three accessors deleted (about 100 call sites, mechanical); `exclusive_borrow`, `trait_object_copy`, `fat_borrow` answer from it; lint gate `logos_00_dyn_handle_lint` at 0. D5 sites by lang item; R10 closed (`payload_wraps_dyn_` knows the Rc/Arc object, and that payload is struct-unsized, `try_struct_unsize_coerce`, at both enum-literal paths). Measured D-items closed with fixtures: D1 (`IS_REF` under `unsized_ok_`; the Box collapse takes only the pointee: pass/a47_r7_box_rc_of_ref_dyn), D2 + D3 (one `mangle_dyn_tail_` with bindings and bits; mono's UnsizedDyn arm keeps const_val and package: pass/a47_r7_dyn_binding_identity), D5 (fail/a47_r7_cast_*), D6 (fail/a47_r7_upcast_box_to_ref_fail), D17 (fail/a47_r7_mut_ref_shared_dyn_fail), D12 (pass/a47_r7_user_struct_named_box). Neighbour: a fn pointer, or a fn item behind `&`, unsizes into `dyn Fn*` concretely and through a generic `F` (pass/a47_r7_fn_value_into_dyn_fn). Rowed with reason 3: `generic_method_fn_item_arg_undeclared` (a generic struct's method at T = fn item is never instantiated, so `Box::new(dbl)` cannot reach the unsize), `rc_dyn_fn_from_fn_value_refused` (RcInner re-layout), `box_new_of_ref_dyn_collapses` and `rc_arc_of_ref_dyn_refused` (D11: a TraitObject(Borrow) still stands for a bound `dyn Tr` in substitution and the DST-tail tests; `Rc<&dyn Tr>` is now refused rather than crash). Generator: full 1578/1761 (+12, R10 14 → 0: 12 closed, 2 unmasked as R09 and R08), refuse 80/81; no DIFFERS, ICE or CRASH in full |
| R8 | 25 lines | D8: the implied `T: 'r` bounds are deposited from the signature AFTER the elision engine minted its regions (`deposit_implied_type_outlives` reads the minted parameter and return types), so `fn mk<T: Tr>(t: &T) -> &dyn Tr` deposits `T: '%1` and the returned object's default lifetime is that same `'%1` (rule 1), instead of `T: '_`, which names no region and discharges nothing. Every consumer of the deposited bound only discharges with it |
| R8 (actual) | +16 −7 lines | as planned, plus one neighbour of the same root: `expand_wf_preds` dropped a minted region (`wf_lt_usable`), so `W<'_, T>` with `struct W<'a, T> { r: &'a T }` implied nothing; the deposit asks it with `minted_ok`, and `W<'%1, T>` implies `T: '%1` (rustc's inferred outlives, RFC 2093). Unmasked, not caused: `fn mm(&self, t: &T) -> &dyn Tr { return t; }` is now refused for rustc's reason (rule 3 ties the result to `&self`; returning `t` is the region error) instead of the missing `T: 'r`. Fixtures: pass/a47_r8_implied_outlives, fail/a47_r8_implied_bound_other_region_fail, fail/a47_r8_rule3_return_not_self_fail. Generator: full 1665/1761 (+87, R01 89 → 0: 87 closed, 2 unmasked as R09 `ref_local_none_assoc_string_genfn_fwd` and R14 `mut_vec_sync_sizedwhere_generic_genfn_call`), refuse 80/81. H01 has no rows (closed in R6b) |
| R9 | 75 lines, by cause | rustc 1.98.1 runs every R09/R13/R14 program and refuses A07. Four causes, one commit each. R09 (20 lines): `obl::Solver::project` answers `<dyn Tr<Out = X> as Tr>::Out` (and a supertrait's item bound on the object) from the object's own binding, as rustc's object candidate does; it searched impls only, so an impl's `T: Tr<Out = i64>` bound failed at T = `dyn Tr<Out = i64>` for every forwarding impl. R13 (10 lines): grammar, `&'a mut dyn Name(args) -> R` and its three neighbours are alternatives before the bare `&'a mut dyn Name` one, which committed on the prefix and left `(i64) -> i64` unparsed. R14 (25 lines): an indexed place is a mutable use (`IndexMut`) when it is a trait-object handle element whose method takes `&mut self` (`v[0].bump()`, `v[0].next()` over `Vec<&mut dyn Tr>`), and when it is called as an `FnMut` (`(v[0])(3)` over `Vec<Box<dyn FnMut>>` / `Vec<&mut dyn FnMut>`). A07 (20 lines): BIR, at the return of an `Fn`/`FnMut` closure body a loan reached through a capture's `&mut` deref escapes with the environment borrow (`&'env mut &'a mut T` reborrows at `'env`), as rustc's "captured variable cannot escape `FnMut` closure body"; an `FnOnce` body owns its environment and is exempt |
| R9 (actual) | +52 −7 lines | as planned, one commit per cause: R09 +12 (budget 20), R13 +8 (10), R14 +21 −5 (25), A07 +11 −2 (20). R09's site was not the census hypothesis (the D1 form slot keeps the binding; the impl's nested bound projected through impls only). Rowed with reason 3: `dyn_binding_of_supertrait_item_refused` (`dyn Tr<Out = i64>` with `Out` a supertrait's item is E0220; E0191 over the supertrait closure needs its own census) and `unique_borrow_capture_needs_mut_binding` (found beside A07, not a dyn defect: a non-move closure reborrowing through a captured `&mut` asks `mut` of the binding, no unique-immutable-borrow capture mode). Fixtures: pass/a47_r9_object_binding_projection, pass/a47_r9_ref_mut_dyn_fn_lifetime, pass/a47_r9_index_mut_dyn_element, pass/a47_r9_fnonce_closure_returns_captured_mut (the admit twin), fail/a47_r9_closure_escapes_captured_mut_ref_fail. Generator: full 1701/1761 (+36: R09 21, R13 8, R14 7), refuse 81/81 (A07); the 60 left are R08 (R10). callgrind `wql_incr_eligibility_matrix --emit-mlir` 41.571G → 41.619G Ir (+0.11%, all of it outside logosc's own symbols) |
| R10 | 10 lines (stdlib; compiler 0) | `mem/core/fmt/fmt.logos` takes `use logos.mem.sync` and gains `impl<T: Display + ?Sized> Display for Arc<T>` and the Debug twin, forwarding to `(**self)` as the Box and Rc impls beside them do (Rust's `alloc::sync`). Box and Rc already have both impls at `T: ?Sized`. The impls live in fmt, not in `mem/core/sync/arc.logos`, so an Arc user does not load fmt (ADR 0046). ABI regen and a minor bump |
| R10 (actual) | +7 −1 lines | as planned. All 60 rows (59 at g0506945d plus the one R7 unmasked) were this gap, confirmed per program: rustc 1.98.1 compiles and runs each, and each Logos refusal was `Arc<…>` not implementing `Debug` / `Display` (3 of them through a user `impl Tr for Arc<T>` whose supertrait is Debug or Display). No row was relabelled. Box and Rc already had both impls at `T: ?Sized`; `Ref` / `RefMut` lack `?Sized`, but `RefCell<T: ?Sized>` does not exist yet, so no program can reach them. `abi/logos.abi` is unchanged (an uninstantiated generic impl emits no symbol); the minor bump is 0.120.0. Fixture: pass/a47_r10_smart_pointer_fmt (Box/Rc/Arc over `dyn Display`, `dyn Debug`, `dyn Tr: Debug`, sized and nested pointees, `Vec<Arc<dyn Tr>>`). Generator: full 1725/1761 on its own base (+60, R08 60 → 0); merged with R9: full 1761/1761, refuse 81/81, `failures.ledger` holds no rows (the final acceptance's generator half). Callgrind (`wql_incr_eligibility_matrix`): 41.475G → 41.486G with only fmt.logos differing (+0.03%) |

R6 is the largest step. It is listed after the crash-only steps because R15–R17 cannot be fixed inside the current `dyn Fn` representation without adding a fifth private model. It may split once its diff budget is declared at R0.

**Final acceptance:**
- `logos_27_dyn_exhaustive_full`: 1,761 of 1,761 agree, and `failures.ledger` holds no rows;
- `logos_27_dyn_exhaustive_refuse`: 81 of 81 refused by a diagnostic (no ICE);
- every `repros/*` agrees with its `.rustc`;
- the full merge gate is green.

## Out of scope

- **The `soundness_queue` rows that are not dyn defects:** `paren_deref_assign_skips_old_drop_run` and `qualified_call_static_arg_refused`.
- **`box_dyn_unsize_to_impl_trait_refused` (squeue):** a vtable whose implementor is an owning object. Closed after R10 (a handle behind `&` or in a Box is a sized implementor; pass/a47_handle_as_implementor).
