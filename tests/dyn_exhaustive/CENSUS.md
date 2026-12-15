# Trait-object census

Two measurements of one subsystem:

1. **What the compiler does.** The generator's failure clusters and their minimal repros (`repros/`) are under "Clusters" below.
2. **How the compiler asks.** Every private copy of the question "is this a trait-object handle?" is under "Predicate census" below.

ADR 0047 is built on both.

Sites are named by SYMBOL (file → function). Line numbers go stale with the next edit, so none are given. The census was made by reading the code, at `main` 0506945db. A row marked *measured* has a failing program behind it; every other row is a reading of the code.

## Clusters

The cluster ids are the ones `dyngen.py` (`CLUSTER_RULES`, `REFUSE_CLUSTERS`) writes into `failures.ledger`.

**Counts.** "n" is the number of full-tier programs in the cluster on `logosc 0.117.0-preview+main-g0506945d-dirty.10de0e71fd91` (a frozen copy of build/). That run had 1,761 valid programs: 1,342 agree, 36 differ, 339 refuse, 33 ICE and 11 crash. The live counts are the rows of `failures.ledger`, measured on the build named in its header.

**Repros.** Each repro is `repros/<id>.{rs,logos,rustc}`. `repros/check.py` reruns all of them.

### Wrong answers, crashes, ICEs

| id | n | repro | what | site (hypothesis) |
|---|---|---|---|---|
| R03 (closed, ADR 0047 R3) | 32 | `R03_ice_field_read_fat_into_vec` | `vec![w.h]` (or a move-closure capture of a moved-out field) where `w.h: &dyn Tr` / `Box<dyn Tr>`. MLIR verifier: memcpy source is `!llvm.struct<(ptr, ptr)>`. Slices are fine. | a dyn field read carries the pair BY VALUE (`EFieldReadView`); the `[&dyn; N]` element store in `MLIRGenImpl::gen_arr_lit` and the closure env copy in mlir_gen_dyn.cpp memcpy'd from it as an address (not `repr_lower`) |
| R04 (closed, ADR 0047 R4) | 23 | `R04a_probe_mut_dyn_vs_mut_t_impl`, `R04b_probe_deref_place_vs_box_impl` | `impl Tr for &mut T` loses to the vtable on a `&mut dyn Tr` receiver (rustc 1001, Logos 1). A `Box<T>` impl loses on the place `(*p)`, `p: &mut Box<dyn Tr>`, and on `(*r)`, `r: &Box<dyn Tr>`. A named Box local is right. | ADR 0043 D3 probe order: `SemaChecker::probe_method_` / `try_method_on_dyn` apply it only to an owning-Box local receiver |
| R05 (closed, ADR 0047 R5: the method receiver in `try_method_on_dyn` and the `Box<dyn Fn/FnMut>` callee in `lower_invoke_on` are statement temporaries) | 12 | `R05_box_dyn_temporary_never_dropped` | `mk().get()` with `mk() -> Box<dyn Tr>`: the temporary is never dropped. `Box<S>` and `Rc<dyn Tr>` temporaries are dropped. | temporary-drop scheduling for an owning-dyn method receiver (sema, the `try_method_on_dyn` path) |
| R15 (closed, ADR 0047 R6a) | 7 | `R15_ref_box_dyn_fn_as_f_segfault` | `g2(&h)` with `g2<F: Fn(i64) -> i64>(t: F)` and `h: Box<dyn Fn>` segfaults. `g2(h)` works. | callee lowering through `&Box<dyn Fn>` / `&mut Box<dyn FnMut>` (the load-count class of ADR 0043 R1's `&&Box<dyn>` fix) |
| R16 (closed, ADR 0047 R6a) | 3 | `R16_rc_dyn_fn_drop_segfault` | every `Rc<dyn Fn>` / `Arc<dyn Fn>` segfaults when dropped. `Box<dyn Fn>` is fine. | Rc/Arc drop glue at T = fn-object |
| R17 (closed, ADR 0047 R6b: `&c` at a borrowed `dyn Fn*` slot takes the slot's type in `coerce_arg_to_param`; a closure-typed `let` owns its pair slot; mono's pending drop of a borrowed `dyn Fn*` is none) | 2 (+ hand) | `R17a_ref_dyn_fn_copy_aliases`, `R17b_ref_dyn_fn_replace_returns_new`, `R17c_drop_ref_dyn_fn_drops_referent`, `R17d_vec_ref_dyn_fn_double_drop` | a `&dyn Fn` handle aliases its variable instead of copying a pair. `let old = h; h = &c2; old(10)` segfaults. `mem::replace` returns the new closure. `drop(h)` and `Vec<&dyn Fn>` drop the referent closure (double free). | `dyn Fn` is not `Kind::TraitObject`: it is a closure type (`&\|i64\| -> i64` in messages), so no TraitObject handle rule reaches it |
| R18 (closed, ADR 0047 R6a) | 1 | `R18_ice_rc_closure_as_rc_dyn_fn` | `Rc::new(c) as Rc<dyn Fn>`: "unsupported cast … lowered to no value" | mlir cast lowering, `gen_expr_kind(ECastView)` |

Found while closing R04 (outside the generator, which writes one forwarding impl per program; rowed at R6a as squeue `mut_box_dyn_forwarding_impl_receiver_refused`): with both `impl Tr for &mut T` and `impl Tr for Box<T>`, `p.get()` over `p: &mut Box<dyn Tr>` is refused ("receiver is not a struct (got &mut Box<dyn Tr>)"); rustc picks `<&mut Box<dyn Tr> as Tr>::get` (4011). The probe picks the right impl; the general call path cannot lower it. Present before R4.

### Refusals of legal Rust

| id | n | repro | what | site (hypothesis) |
|---|---|---|---|---|
| R01 (closed, ADR 0047 R8: the implied `T: 'r` is deposited from the minted signature, so an elided `&T` gives `T: '%1`, the region the elided object bound unified with; 2 programs unmasked as R09, R14) | 89 | `R01_genfn_ref_implied_outlives` | `fn mk<T: Tr>(t: &T) -> &dyn Tr { return t; }`: "requires `T: '%2`" | `SemaChecker::check_object_lifetime_bound` ignores the implied bound `T: 'a` that `&'a T` gives |
| R02 (closed, ADR 0047 R6a) | 84 | `R02a_paren_callee_through_handle`, `R02b_path_callee_rc_dyn_fn` | the callee `(e)(args)` refuses `Rc`/`Arc<dyn Fn>`, `&Box<dyn Fn>`, `&&dyn Fn`, `&(dyn Fn + Send)` and `&F` with `F: Fn + ?Sized`. `h(args)` takes some of these and refuses others (Rc: "call to undefined function"). | two callee resolvers that disagree: `SemaChecker::lower_invoke_on` (expression callee) and the path-callee arm of `SemaChecker::lower_call` |
| R06 (closed, ADR 0047 R6a) | 13 | `R06_as_cast_to_ref_dyn_fn` | `&c as &dyn Fn(i64) -> i64`: "casting `&\|..\|` as `\|..\|`"; the target loses its `&` | `SemaChecker::lower_cast` |
| R07 (closed, ADR 0047 R6c: a generic `F` whose Fn bound fits the object is a Cast mlir-gen lowers as the identity for a closure; a fn item or pointer `F` is an mlir-gen refusal, D2, as the concrete `&f` is a sema one) | 23 | `R07a_generic_f_to_ref_dyn_fn`, `R07b_generic_f_to_rc_dyn_fn` | the unsize from a generic `F: Fn*` works into `Box` only; behind `&` / `&mut` / `Rc` / `Arc` it is refused at `return` | the closure-object coercion (sema_stmt.cpp, return `check_variance`) |
| R08 (closed, ADR 0047 R10: `mem/core/fmt/fmt.logos` has `Display` and `Debug` for `Arc<T: ?Sized>`; 60 programs, one unmasked by R7) | 59 | `R08_arc_dyn_display` | `Arc<dyn Display>` / `Arc<dyn Debug>` are not formattable | stdlib: `mem/core/fmt/fmt.logos` has `impl<T: Display + ?Sized> Display for Rc<T>` (and Debug), none for `Arc` |
| R09 (closed, ADR 0047 R9: `obl::Solver::project` answers `<dyn Tr<Out = X> as Tr>::Out` from the object's own binding; the D1 slot was not the site; 21 programs with the 2 unmasked at R7/R8) | 19 | `R09_assoc_binding_forwarding_impl` | `impl<T: Tr<Out = i64> + ?Sized> Tr for Box<T>` is not met by `Box<dyn Tr<Out = i64>>` (every handle) | D1 form-slot matching (`obl::object_form_slot`, `Env::unsized_dyn_of`) loses the `Out =` binding against the impl's bound |
| R10 (closed, ADR 0047 R7: `payload_wraps_dyn_` asks `handle_kind`, the Rc/Arc payload is struct-unsized; 2 programs unmasked as R08, R09) | 14 | `R10_some_rc_new_not_unsized` | `Some(Rc::new(S))` is not unsized to `Option<Rc<dyn Tr>>`; Box works | `wraps_dyn` in `SemaChecker::lower_enum_lit_data` and `lower_enum_lit_data_from_static` (Box only) |
| R11 (closed, ADR 0047 R6b/R6c: a closure under the slot's form takes the object's type in `coerce_arg_to_param`; the last program now refuses as R14) | 23 | `R11_vec_lit_distinct_closures` | `vec![Box::new(c1), Box::new(c2)]` as `Vec<Box<dyn Fn>>`: "element 1 has type … closure#B" | `SemaChecker::lower_arr_lit`: the first element's type wins; no per-element coercion to the expected type |
| R12 (closed, ADR 0047 R6b: `variance_in_type` has a Closure arm) | 1 | `R12_lifetime_in_dyn_fn_field_unseen` | `struct W<'a> { h: &'a dyn Fn(i64) -> i64 }`: E0392 | `SemaChecker::compute_variances` does not walk into fn-object types |
| R13 (closed, ADR 0047 R9: the four `&'a mut dyn Name(..)` alternatives precede the bare `&'a mut dyn Name`, which committed on the prefix) | 8 | `R13_parse_ref_mut_dyn_fnmut_field` | `&'a mut dyn FnMut(i64) -> i64` as a field or payload type: syntax error | grammar |
| R14 (closed, ADR 0047 R9: a trait-object element under a `&mut self` method, and an `FnMut` callee, take IndexMut; 7 programs with the 2 unmasked at R6c/R8) | 5 | `R14_index_mut_through_mut_dyn_element` | `v[0].bump()` with `v: Vec<&mut dyn Tr>`, and `(v[0])(3)` with `Box<dyn FnMut>`: "written … behind a `&`" | Index chosen instead of IndexMut for an element that is a handle; the BIR checker (`BirFacts::insert_into` report) then flags it |
| R19 (closed, ADR 0047 R6b: `&(dyn Fn + ..)` resolves to the borrowed object; `clone` on it is `*self`) | 1 | `R19_clone_ref_dyn_fn_marker` | `h.clone()` with `h: &(dyn Fn + Sync)`: "receiver is not a struct" | method call on a fn-object receiver (same root as R17) |
| H01 (closed, ADR 0047 R6b: `&F` against `&dyn Fn*` binds `F` to the object, the argument is reborrowed) | hand | `H01_infer_unsized_f_from_ref_dyn_fn` | `g(h)` with `g<F: Fn + ?Sized>(f: &F)` and `h: &dyn Fn`: "could not infer all type arguments" | `SemaChecker::lower_call` inference: `F = dyn Fn` not bound from a fn-object |

### Unsound admits and accidental refusals (refuse tier)

| id | repro | what | site (hypothesis) |
|---|---|---|---|
| A01 (closed, ADR 0047 R1) | `A01a_mut_dyn_use_after_move`, `A01b_mut_dyn_move_out_of_index`, `A01c_mut_dyn_clone` | `&mut dyn Tr` is Copy: use after move, move out of `v[0]` and `.clone()` are admitted. With `&mut S`, Logos refuses all three. | census D7: obligation builtin Copy (`obl` `builtin`, Copy arm: TraitObject and not owning) |
| A02 (closed, ADR 0047 R2) | `A02a_not_dyn_compatible_returns_self`, `A02b_not_dyn_compatible_generic_method_ice` | a trait that is not dyn compatible is accepted as `dyn`. With a generic method it ICEs at the vtable ("slot 0 has no function"). | no E0038 check at the type `dyn Tr` (`make_trait_object` / unsize) |
| A03 (closed, ADR 0047 R2) | `A03a_unsized_local_from_rc`, `A03b_unsized_local_from_arc`, `A03c_box_new_of_unsized_ice` | `let y = *x;` with `x: Rc<dyn Tr>` is admitted. `Box::new(*x)` ICEs (undeclared `Box…refdyn_Tr__new`). | the Sized check on a local / argument of type `dyn Tr` (`obl` builtin Sized is not asked) |
| A04 (closed, ADR 0047 R2) | `A04_assoc_type_unspecified` | `dyn As` with `type Out` left unspecified is admitted | E0191 missing at `make_trait_object` |
| A05 (closed, ADR 0047 R6a) | `A05_fnonce_called_through_ref` | `&dyn FnOnce` called through the reference is admitted | fn-object callee (R17 root) |
| A06 (closed, ADR 0047 R6b: obl's builtin answers `&mut dyn Fn: Fn` no) | `A06_ref_mut_dyn_fn_meets_fn` | `&&mut dyn Fn` meets `F: Fn` | fn-object bound solving (R17 root) |
| A07 (closed, ADR 0047 R9: BIR's closure Return arm kills a loan through a captured `&mut`'s deref unless the literal is `FnOnce`) | `A07_fnmut_closure_escapes_captured_mut_ref` | an FnMut closure returning its captured `&mut dyn` is admitted. Since ADR 0047 R1 the closure is FnMut, as in rustc, so the template declares `let mut c` (without it the refusal is the incidental "`c` is not mutable") | closure kind inference / region check of a captured `&mut` |

### Not dyn defects (rowed in `soundness_queue.ledger`)

- **`paren_deref_assign_skips_old_drop_run`:** `(*p) = v` skips the old value's drop, for any Drop type. Candidate site: `SemaChecker::lower_place_assign`.
- **`qualified_call_static_arg_refused`:** `logos.lang.mem::replace(&mut h, i64::from(5i32))` fails with "undefined static method".

## Predicate census

Abbreviations:
- **TO** = `Kind::TraitObject`.
- **own** = `TypeRef::owning_trait_object()`, which is true for owning kind Box, Rc or Arc.
- **==Box** = `trait_owning_kind() == Box`.
- **raw** = `raw_fat()`.
- **mutb** = `mut_borrowed_trait_object()`.
- **UD** = `UnsizedDyn`.
- **RcS** = the `Rc` / `Arc` STRUCT at T = UD. That is the form `Rc<dyn Tr>` / `Arc<dyn Tr>` take since B3 stage-2b.
- **&H** = a reference to a handle (`&Box<dyn>`, `&&dyn`).

Roughly 75 sites answer some form of the question. Most are inline checks, not calls to a helper.

### Shared helpers

| helper | tests | use |
|---|---|---|
| `TypeRef::trait_owning_kind`, `TypeRef::owning_trait_object` (sema.hpp) | low byte of `const_val`; true for Box, Rc, Arc | everywhere |
| `TypeRef::mut_borrowed_trait_object` | TO and the mut bit | |
| `TypeRef::fat_borrow` | TO and not own and not raw | **2 callers**; more than 20 inline copies of the same test |
| `TypeRef::trait_requires_send` / `_sync` | TO or UD, bits 8/9 | |
| `obl::object_form_slot` (obligation.cpp) | TO and not raw; ==Box against an `owned_box` pattern; Borrow against `&` / `&mut` by mutb | sema and one mono site; **not** in `Mono::unify_impl_target` |
| `unsized_dyn_builder`, `trait_object_auto` (sema.cpp) | rebuild as UD keeping bits; auto-trait rule per form | |
| `SemaChecker::dyn_binds_`, `SemaChecker::dyn_mut_` | carry bits and bindings; mut only on a borrowed, non-raw object | |
| `Mono::box_obj_borrow_` | `&` / `&mut` over a ==Box object gives the borrowed object, bits kept | |

### Q1. Is this an owning handle (drop, move, owns its pointee)?

| site | subsystem | test | Box | & | &mut | UD | RcS | &H |
|---|---|---|---|---|---|---|---|---|
| sema.cpp `is_move_type` leaf, `has_droppable_fields` | sema | own | Y | N | N | N | N | N |
| sema.cpp `make_drop_stmt`; sema_impl.hpp `cond_move_flag_for` | sema / drop | own, or the legacy `VarInfo.owning_dyn` and TO | Y | flag | flag | N | N | N |
| sema_stmt.cpp `lower_let` (two arms); sema_decl.cpp parameter binding | sema | own (sets `owning_dyn`, `owning_box_dyn`) | Y | N | N | N | N | N |
| drop-old: sema_stmt.cpp `lower_stmt_inner`, `lower_assign_to`, `try_index_mut_assign`, `lower_place_assign` | sema / drop | own | Y | N | N | N | N | N |
| sema_impl.hpp `mark_moved_expr` | sema | `borrowed_dyn` = TO and not own | Y | Y | Y | N | N | N |
| sema_expr.cpp `lower_expr_inner`, cast arm | sema | own (marks the source moved) | Y | · | · | · | · | · |
| sema_stmt.cpp `must_use_type_desc_` | diag | own | Y | N | N | N | N | N |
| borrow_check.cpp `is_move_type` leaf | BIR | own; `MutRef` counted, mutb **not** | Y | N | **N** | N | N | N |
| borrow_bir.inc `is_owning_fat`, `has_borrowing_deref` | BIR | own | Y | N | N | N | N | N |
| obligation.cpp `builtin`, Copy arm | obl | Copy = TO and not own | not Copy | Copy | **Copy** | · | · | · |
| sema.cpp `compute_auto_copy_types` | sema | every TO blocks auto-Copy | not Copy | **not Copy** | not Copy | · | · | · |
| mlir_gen_stmt.cpp `value_needs_drop`, `gen_drop_value` | drop | own, then `gen_drop_owning_dyn_handle(kind)` | Y | N | N | N | N | N |
| mlir_gen_stmt.cpp `gen_stmt_kind(SDropView)`, `__box_dyn__drop` sentinel | drop | trusts the sentinel; kind ≠ Box takes the **Rc** path | Y | (Rc path) | (Rc path) | N | N | N |
| mono_clone.cpp `Mono::subst_stmt` (three drop arms) | mono / drop | own; ==Box forces `__box_dyn__drop` | Y | N | N | N | N | N |
| mono_clone.cpp `Mono::subst_stmt` with `let_init_is_owned_dyn_tail` | mono / drop | UD, or TO(Borrow) whose init is `*p` with p raw TO or `Ptr<TO of any kind>` | · | D18 | D18 | Y | · | N |

### Q2. Is this a borrowed object (a fat borrow that carries a lifetime)?

| site | subsystem | test | raw excluded | &mut apart |
|---|---|---|---|---|
| `TypeRef::fat_borrow` | shared | TO, not own, not raw | Y | – |
| borrow_check.cpp `is_ref_kind`; `build_type_sets` (`has_any`) | BIR | TO and not own; raw tested separately | Y | – |
| borrow_check.cpp `is_plain_ref_kind` (used by borrow_flow_summary.inc) | BIR | TO and not own | **N** | – |
| borrow_bir.inc `is_borrowing_pointer`, `lifetimes_in`, `labels`, `walk_type`, `BirFacts::emit` | BIR | not own, not raw | Y | – |
| borrow_bir.inc `is_shared_borrowing_pointer` | BIR | not mutb | Y | Y |
| borrow_bir.inc `lower_into`, `lower_call` (`fat_ref`) | BIR | TO and not own | **N** | partly / N |
| sema_impl.hpp `mint_type_lts_` | sema | Borrow, not raw | Y | Y |
| sema_expr.cpp `lower_closure_expr` (`borrowed_lt_`), `ref_tv_takes_fat_borrow_` | sema | not own, not raw | Y | Y |
| sema_expr.cpp `check_object_lifetime_bound` | sema | borrowed if reached through any Ref/Ptr, or kind Borrow | · | `&Box<dyn>` counts as borrowed (D16) |
| sema_expr.cpp `try_method_on_dyn`, E0596 check | sema | (TO, not own, not raw, not mutb) or receiver is Ref | Y | `&mut &dyn` missed (D17) |

### Q3. Is this the unsized pointee (`dyn Tr` as a type argument)?

| site | subsystem | test |
|---|---|---|
| obligation.cpp `builtin` Sized arm, `by_impls` sized gate, `Solver::select` object fact | obl | UD only |
| sema.cpp `is_effective_dst` | sema / layout | UD, or (TO, Borrow, last field a bare TypeVar) |
| mono_subst.cpp `Mono::subst_type` (`inst_dst`) | mono / layout | UD, UnsizedSlice, or TO(Borrow) |
| mono_clone.cpp `Mono::subst_expr` DST-tail projection, `let_init_is_owned_dyn_tail` | mono | UD or TO(Borrow) |
| sema_decl.cpp `lower_impl_block` (`dm_unsized_self`); sema_collect.cpp `collect_impl` | sema (ADR 0043 D4) | UD, or TO and not own (the two agree) |
| sema_collect.cpp `collect_impl` (`impl_unsized_self_`); sema_decl.cpp `lower_impl_block` | sema | UD only |
| `object_implements`: sema_collect.cpp (sema `Env`), mono_clone.cpp (mono `Env`) | sema / mono | not own and the trait name present (borrowed accepted too; the obl caller passes only UD) |
| mono_clone.cpp `Mono::subst_expr` (`handle_self`) | mono | peel one ref, subst; "handle" = anything not UD |

### Q4. Should `Box<X>` collapse into the owning trait object?

| site | subsystem | test |
|---|---|---|
| sema.cpp `resolve_type`, smart-pointer arm | sema | not Rc/Arc, and inner (TO or UD) and not own |
| sema.cpp `subst_type_sema`, Struct arm | sema | `owned_box` and arg UD or (TO and not own) |
| mono_subst.cpp `Mono::subst_type`, Struct arm | mono | same test through `is_stdlib_box` |

None of the three excludes raw, mutb or a TO(Borrow) argument (D1).

### Q5. Does the type match an impl of its form (ADR 0043 D1), or take its methods (D3)?

| site | subsystem | test |
|---|---|---|
| obligation.cpp `ImplTable::of_head` | obl | not raw; own gets head "Box" (Rc/Arc too); otherwise Ref/MutRef by mutb |
| obligation.cpp `unify`, TraitObject arm | obl | `same_nominal` and equal `const_val` |
| mono_impl.hpp `Mono::unify_impl_target`, TraitObject arm | mono | package compared **strictly**, equal `const_val`, **no form slot** |
| mono_scan.cpp `shape_trait_item_symbol_` | mono | `object_form_slot`, then unify against `unsized_dyn_of` |
| mono_clone.cpp `complete_impl_subst_`; `Mono::subst_expr` impl-parameter binding | mono | `unify_impl_target` with **no form slot** |
| sema_expr.cpp `unify_types`, Ref/MutRef arm | sema | **any** TO against `&T` / `&mut T` binds T = UD |
| sema_expr.cpp `unify_types`, Struct arm | sema | `object_form_slot` |
| sema_expr.cpp `unify_types`, TO/UD arm | sema | same trait name; owning kind, package and bits ignored |
| sema_expr.cpp `self_pattern_match_`, `probe_self_head_match_`, `probe_method_` | sema | `object_form_slot`; ==Box for the owner step |
| sema_expr.cpp `try_method_on_dyn` | sema | peel one Ref/MutRef to a TO; ==Box D3 probe; string test `shape.starts_with("dyn ")` |
| sema_impl.hpp `methods_of_id_` | sema | string test: shape starts with `"Box<dyn "` |
| sema_impl.hpp `shape_head_` | sema | own prints `Box<dyn N>` (Rc/Arc also print Box) |
| sema_impl.hpp `box_dyn_impl_target_` | sema | TO, own, ==Box; key `$boxdyn$` + name only |
| mono_clone.cpp `Mono::subst_expr`, G158-7 retarget | mono | peel every Ref/Ptr to TO/UD; ==Box goes to the generic impl fn |
| sema_collect.cpp `check_orphan_rule_` (`local`) | sema | ==Box counts as local to Box's module |

### Q6. Is this a dyn target or source for unsizing?

| site | subsystem | peels | smart-pointer test |
|---|---|---|---|
| sema_expr.cpp `check_dyn_auto_bounds_at_coercion` (`is_smart_ptr`) | sema | Ref, MutRef, Ptr, up to 8 | **string** `struct_name() == "Box"/"Rc"/"Arc"` |
| mono_scan.cpp `scan_expr`, vtable demand | mono | one Ref/Ptr | lang items Box, Rc, Arc |
| sema_expr.cpp `lit_select_for_dyn_` | sema | ref-like | Box only |
| sema_expr.cpp `lower_enum_lit_data` and `lower_enum_lit_data_from_static` (`wraps_dyn`, two identical copies) | sema | one ref | Box only; RcS missed (*measured*: R10) |
| sema_impl.hpp `shared_owner_dyn_pointee_` | sema | exactly one ref | Rc/Arc only (lang item) |
| sema_impl.hpp `is_unowned_move_source` (`is_box_deref_call_`) | sema | all refs | **string** `== "Box"`; owning TO missed |
| mlir_gen_dyn.cpp `coerce_value_to_dyn_if_needed` (`unbox`); mlir_gen_expr.cpp `gen_expr_kind(ECallView)`, `gen_expr_kind(EMethodCallView)` (three copies) | mlir | – | peel one Box struct, then "is TO" |
| mlir_gen_expr.cpp `gen_expr_kind(ECastView)` | mlir | – | lang items Box/Rc/Arc; the "already dyn" guard is `kind != TO` (UD missed) |
| sema_expr.cpp `coerce_arg_to_dyn` | sema | – | Box payload rejected if TO **or UD** |
| sema_expr.cpp `aggregate_slot_needs_unsize` | sema | – | Box payload rejected if TO only |
| sema_expr.cpp `retype_aggregate_lit_to` | sema | – | Box payload rejected if TO |
| sema_expr.cpp `coerce_dyn_upcast` | sema | one ref | no owning-kind or form check |
| sema_expr.cpp `ref_arg_satisfies_dyn_impl_` | sema | – | an own pointee TO is not an upcast source; a borrowed one is |
| sema.cpp `types_compatible` | sema | – | `is_stdlib_box` source and own target |
| sema_expr.cpp `cast_permitted_` | sema | – | TO→TO allowed if the trait names are equal (form ignored) |

### Q7. Identity, printing, mangling

| site | encodes |
|---|---|
| sema.cpp `mangle_type_for_name`, `udyn_` | trait **name only** (no args, package, bindings or bits) |
| same, `owndyn_` | name and args; no bits, no bindings |
| same, `refdyn_` / `refmutdyn_` | name, args, bindings; no bits |
| sema.cpp `type_str` | full form: Box/Rc/Arc, `&`/`&mut`/raw, args, bits |
| sema_impl.hpp `type_str_owning_` | `{Box,Rc,Arc}<dyn Name>`; args and bits dropped |
| sema_impl.hpp `unsized_place_name_` | `dyn Name` |
| mono_subst.cpp `Mono::subst_type`, Ptr/Ref canonicalisation | keeps bits, mut, raw |
| mono_subst.cpp `Mono::subst_type`, **UnsizedDyn arm** | rebuilt from scratch: **drops package and bits** |
| sema.cpp `subst_type_sema`, UnsizedDyn arm | keeps package and bits |
| borrow_bir.inc `same_type_modulo_regions`, TO arm | name, package, args; ignores `const_val` (its Slice arm checks owning, raw and mut) |

The rest of mlir_gen asks only "is this the 16-byte fat value?". The owning and borrowed forms share that layout, so a plain TO test is correct there. Those sites are `mlir_gen_types.cpp`, and the let / assign / return arms of `mlir_gen_stmt.cpp`, `bind_param` and `ref_repr_of`. `deref_operand_is_ptr_to_dyn_handle` (mlir_gen_expr.cpp) is a stub that always answers false.

### The disagreements (D-items), by severity

Since ADR 0047 R7 every site asks `TypeRef::handle_kind()`; `owning_trait_object`, `trait_owning_kind` and `mut_borrowed_trait_object` are deleted and `logos_00_dyn_handle_lint` holds the inline tests at 0. Closed at R7: D1 (written `&dyn` stays borrowed), D2, D3, D5, D6, D12, D17. Open: D11 (TraitObject(Borrow) as a bound `dyn`; squeue `box_new_of_ref_dyn_collapses`, `rc_arc_of_ref_dyn_refused`), and the reading-only items D4, D8–D10, D13–D16, D18–D20.

| D | what | evidence |
|---|---|---|
| D1 | All three Q4 collapse sites accept a borrowed TO as the box argument, so `Box<&dyn Tr>` / `Box<&mut dyn Tr>` / `Box<*const dyn>` become an owning object whose drop frees the referent. The comment in `resolve_type` assumes a borrowed TO there is always the bare `dyn`. No fixture covers `Box<&dyn …>`. | reading |
| D2 | `udyn_` mangles the trait name only. `Rc<dyn Iterator<Item = i64>>` and `<Item = String>`, or `Arc<dyn Sp>` and `Arc<dyn Sp + Send>`, get one spec name (`Rc$G1$udyn_Iterator`) under different TypeUIDs. `owndyn_` / `refdyn_` omit the bits, so `Vec<Box<dyn Sp>>` and `Vec<Box<dyn Sp + Send>>` collide. | reading |
| D3 | `Mono::subst_type` (UnsizedDyn arm) drops `+ Send` / `+ Sync` and the package; sema's `subst_type_sema` keeps both. ADR 0043 R1 fixed the same defect for interning. mono's `trait_object_auto` then reads the stripped bits. | reading |
| D4 | mono's form-slot binding (ADR 0043 D1) is applied at `shape_trait_item_symbol_` only. `complete_impl_subst_` and the impl-parameter binding in `Mono::subst_expr` call `unify_impl_target`, which has no slot, although `impl_candidates_` (obl, with the slot) selected that impl. `unify_impl_target` also compares the package strictly where `obl::unify` uses `same_nominal`. | candidate for R04 / R09 |
| D5 | `cast_permitted_` allows any TO→TO cast with the same trait name: `Box<dyn Tr> as &dyn Tr`, `&dyn Tr as Box<dyn Tr>`, `&dyn as &mut dyn`, casts that add `+ Send`. Its comment says the arm is for `&mut dyn → *mut dyn` only. | reading |
| D6 | `coerce_dyn_upcast` has no owning-kind or form check: a `Box<dyn Sub>` or `&Box<dyn Sub>` source is cast to `&dyn Super`. `ref_arg_satisfies_dyn_impl_` refuses an owning pointee as an upcast source (owner ruling). `coerce_arg_to_param` runs the upcast first. | reading |
| D7 | Copy-ness of `&mut dyn` is three-way inconsistent. The obl builtin says borrowed TO (`&mut` included) is Copy. `compute_auto_copy_types` says no TO is Copy (`&dyn` included). Both `is_move_type` copies count `MutRef` as moving but not a mutb TO. | *measured*: A01 (3 admits) |
| D8 | `unify_types` Ref/MutRef arm binds `T := dyn Tr` from ANY TO: owning Box, raw, a `&mut T` formal against `&dyn`. `object_form_slot`, used by the Struct arm of the same function, requires Borrow, matching mut and not raw. | reading |
| D9 | BIR `same_type_modulo_regions` ignores the TO form (owning / borrowed, mut, bits); its own Slice arm checks them. | reading |
| D10 | `is_plain_ref_kind` treats raw `*const dyn` as a reference; its sibling `is_ref_kind` and `fat_borrow` exclude raw. BIR `lower_into` / `lower_call` omit `!raw` too. | reading |
| D11 | The "unsized dyn tail" tests (`is_effective_dst`, mono `inst_dst`, the `subst_expr` projection, `let_init_is_owned_dyn_tail`) count a TO(Borrow) bound to the tail parameter as the unsized tail, so `Arc<&dyn Tr>` (a sized `&dyn` value) is classified as a custom DST. | reading |
| D12 | The smart-pointer tests disagree. Box only: `wraps_dyn` ×2, `lit_select_for_dyn_`, the three mlir `unbox`. Lang items: mono `scan_expr`. Bare string: `check_dyn_auto_bounds_at_coercion`, `is_box_deref_call_`. `is_stdlib_box` / `type_is_lang_item` exist and are bypassed, so a user struct named `Box` matches. | *measured*: R10 |
| D13 | `Box<Box<dyn>>`: `resolve_type` refuses to collapse an owning inner, but the mlir `unbox` lambdas peel one Box struct and then see an owning TO as "the dyn slot". | reading |
| D14 | `owning_trait_object()` means Box, Rc or Arc. The ADR 0043 paths test ==Box (`probe_method_`, `try_method_on_dyn`, mono G158-7 and drop, `box_obj_borrow_`, the orphan rule). `of_head` gives every owning object the Box head. Rc/Arc TOs are no longer produced (`resolve_type`), so their arms are dead: `trait_object_auto`, `type_str`, `type_str_owning_`, `shape_head_` (prints Rc as `Box<dyn`), `expect_type`, `gen_drop_owning_dyn_handle`. | reading |
| D15 | The legacy `owning_dyn` flag: `make_drop_stmt` / `cond_move_flag_for` also drop a TO(Borrow) whose binding has it set (then `gen_drop_owning_dyn_handle` would run the Rc decrement on a borrowed pair). This is dead today, because both setters require own. `fn_param_owning_box_dyn_` (`MLIRGenImpl::forward_declare`) is written and never read. A comment in `track_args_moved` calls an owning `Box<dyn>` "not a move-type", which contradicts `is_move_type`. | reading |
| D16 | `check_object_lifetime_bound` treats `&Box<dyn Tr>` as borrowed (no `'static` default); BIR `labels` defaults an owning TO to `'static`, as Rust does. | related to R01 |
| D17 | `try_method_on_dyn` E0596 misses `MutRef` over a shared `&dyn` (`&mut &dyn Tr` calling a `&mut self` slot) and peels one reference only (`&&&dyn` is not a dyn receiver). | reading |
| D18 | `let_init_is_owned_dyn_tail` accepts `Ptr<TO of any kind>`. A `Ptr<TO(Borrow)>` is `*mut &dyn`, so `drop_in_place::<&dyn Tr>`'s `let _v: T = *p` would take `__dyn_drop_in_place__` and drop the referent. | reading |
| D19 | mono's G158-7 vtable retarget rebuilds the receiver TO with no `const_val` or bindings: the mut, owning and bits information is lost on the retyped receiver (`box_obj_borrow_` keeps the bits). | reading |
| D20 | Stale comments in `type_str_owning_` and `expect_type` say `type_str` prints every TO as `&dyn`. `type_str_owning_` is now a lossy duplicate with 3 callers. | reading |

### Outside the census: `dyn Fn` is a fourth model

`dyn Fn(A) -> R` is not a `TraitObject` at all. It is a closure-function type: `|i64| -> i64`, `&|i64| -> i64`, `Box<|i64| -> i64>`. None of the Q1–Q7 sites see it, and it has its own callee, coercion, drop and printing paths. The clusters R02, R06, R07, R11, R12, R13, R15, R16, R17, R18, R19 and A05/A06 all live there. In the full tier, `trait = fn` fails 80% and `fnmut` 69%; every other shape fails 8–32%.
