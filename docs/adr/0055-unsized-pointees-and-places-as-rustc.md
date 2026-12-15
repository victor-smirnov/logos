# ADR 0055. Unsized pointees and places: rustc's model

Status: ACCEPTED (User: «да, принимаем ADR, начинай с R0»). R0 is this text, the generator `logos_31_box_exhaustive`, the lint `logos_00_fat_kind_lint`, the squeue rows of shapes outside the generator, and the `==` fix of §R0. Open questions resolve as rustc 1.98.1 does, under the standing ruling of. The ABI may break (minor bump and `abi/logos.abi` regenerated in the same commit).

Amended (User approved adopting `ptr_metadata` and `derive(CoercePointee)` ): D7 and row R5m, the stdlib face of D2 (§Amendment: `ptr_metadata`); D5 amended (coercion by `CoerceUnsized` impl), D8 and row R4p (§Amendment: `derive(CoercePointee)`). PROPOSED; the landed rows are unchanged.

This ADR extends ADR 0043 (owning `dyn` = `Box<T>` at `T = dyn`), ADR 0047 (one trait-object model) and ADR 0052 (handles as Rust, the `Rc`/`Arc` flip to structs). It does not restate them: it applies their result to every unsized pointee and retires the per-kind forms they kept.

## Problem

Logos folds an unsized pointee into the pointer kind:

| Rust type | Logos type today |
|---|---|
| `&[T]`, `&mut [T]`, `*const [T]`, `&str` | `Slice{elem}` (str: `Slice{Kind::Str}`) |
| `&dyn Tr` | `TraitObject` (`DYN_MUT_BORROW_BIT`, `RAW_FAT_BIT`) |
| `&S<dyn>`, `&S<[T]>` | `DstRef` |
| `Box<dyn>`, `Box<[T]>`, `Box<str>`, `Box<S<..>>` | the same kinds with `OwningKind::Box` |
| `Box<T>`, T sized | the lang struct `Box<T>` |

So every pointer rule exists once per kind, and every Box rule four times (sized, slice/str, DST, dyn): four predicates for "is it a Box" (60 + 71 + 59 + 70 lines), three producers of the canonical `Box<U>` that disagree (`resolve_type` collapses all three unsized classes, `subst_type_sema` and `Mono::subst_type` only dyn), seven answers to "is it a DST", four per-class `&*b` reborrows, four drop routines. A generic `Box<T: ?Sized>` at `T = [i64]` is a fifth, uncollapsed form. dyn agrees with rustc only because ADR 0043/0047/0052 rebuilt its identity by hand.

History 88 Box fixes (+9,883 / −4,469 lines), about 6 a week. Of the classes, only MOVE declined (ADR 0028 made `*b` a place, for a sized T only); COERCE, TRAITS, METHOD, REPR, LAYOUT rise. 17 of 25 sampled fixes would not have been needed under this design, 3 partly.

`&[T] == &[T]` and `Box<[T]> == Box<[T]>` compared the two descriptor pointers and printed `false` for equal contents (pilot d05): `lower_binop` routed only byte-unit slices to `str_eq`, and the element-wise arm it had for other slices tested `Ref → Slice`, a shape `&[T]` never has.

## Decision

D1 (M1). **One pointer type over any pointee.** `Ref(T)`, `MutRef(T)`, `Ptr(T)` for every `T`, including `[U]`, `str`, `dyn Tr` and a custom DST. `str` is its own pointee type, not `[u8]` with a tag. `Kind::Slice`, `TraitObject` as a pointer, `DstRef`, `RAW_FAT_BIT`, `DYN_MUT_BORROW_BIT` and `OwningKind` are deleted. Mutability, rawness and regions are the pointer's, as for a sized pointee.

D2 (M2). **One `lay::pointee_meta(T)`**: `Thin`, `Len` or `VTable`, following the struct tail (rustc's `struct_tail_for_codegen`, `Pointee::Metadata`). It answers layout, niche, `size_of_val` / `align_of_val`, the free size, the E0606/E0607 width and the fat-pair builder. The seven DST predicates are deleted.

D3 (M3). **`Box<T>` is always the lang struct** `#[lang = "owned_box"] struct Box<T: ?Sized> { ptr: *const T }`, for every `T` (ADR 0052's `Rc` flip applied to Box). Its layout is its field's, so `pointee_meta` decides it. One `is_box(t)` (rustc `Ty::is_box`); the three collapses, the ADR 0043 equivalence sites, `$boxdyn$`, `type_str_owning_`, `lookup_owning_dyn` and the private Box predicates are deleted. A type prints and mangles as written.

D4 (M4). **One `builtin_deref(t)`**: the pointee of `&`, `&mut`, a raw pointer (explicit `*` only) and a Box, for every pointee, a `?Sized` type parameter included. `*b` is a place: borrowable whatever its type, movable only out of a Box and only when Sized (E0161/E0277 otherwise), mutable iff `b` is. Partial moves and `match *b` are ordinary move paths. The per-class reborrows (`borrow_owning_dyn_`, `reborrow_box_slice_recv_`, `reborrow_dst_place_`, `box_obj_borrow_`), `is_builtin_box_deref` and `is_owning_fat` are deleted.

D5 (M5). **One `unsize(src, dst)`** with rustc's three cases (`T → dyn`, `[T; N] → [T]`, `S<..T> → S<..U>` through the last field) and one `coerce_unsized` over `&`, `&mut`, raw pointers and the lang `CoerceUnsized` structs (`Box`, `Rc`, `Arc`, `Weak`, `NonNull`, `Pin`). Every coercion site calls it; mlir-gen builds the metadata in one place. `try_dst_unsize_coerce_`, the per-class arms of `coerce_arg_to_dyn` and `unsize_payload_to_hint_`, `struct_unsize_shape_ok` and the per-class cast arms are deleted. The coercion SITES stay enumerated (rustc's list).

D6 (M6). **Drop, probe and operators by the pointee.**
- Drop: drop elaboration drops the place `*b` (`drop_in_place` by `pointee_meta`: a loop over `len`, the vtable slot, a struct's fields), then Box's `Drop`, which only frees (`Layout::for_value_raw`). The `gen_drop_owning_*` trio, `gen_drop_box_after_deref_move`, `let_init_is_owned_dyn_tail` and `owned_dst_place_` are deleted.
- Probe: autoderef steps are `builtin_deref`, then `Deref::Target`, then the final array unsize; each step by value, `&`, `&mut`. Inherent impls are keyed by simplified type (`Box<..>` is `Adt(box)`; `str` and `[T]` their own). `Box<str>::into_string` and `<[T]>::into_vec` are inherent methods found at the `Box` step. The per-kind probe arms and the lookup halves of `try_method_on_*` are deleted.
- Operators: `==` and the orderings go through impls (`PartialEq for [T]`, `str`, `&A`, `Box<T>`, `Vec<T>`); `bytes_slice_pair_` and the slice arm of §R0 are deleted.

The language does not change for a program rustc accepts, except that it compiles where it was refused and prints rustc's output where it printed another. Layouts do not change: they are rustc's already (ADR 0052).

## Rows

Budgets are compiler sources and headers, comments included (fixtures, generators, ledgers, `abi/logos.abi` not counted; stdlib separate). A row that reaches 2× its budget stops and reports. Each row: neighbours close in the same commit or become squeue rows with a named reason; the `logos_31` ledger and the `fat_kind_lint` pins fall monotonically; the row lowers the pins it lowered.

| row | content | budget | gate | deletes |
|---|---|---|---|---|
| R0 | this text; generator `logos_31_box_exhaustive` + ledger; `logos_00_fat_kind_lint`; squeue rows of shapes outside the generator; the `==` / ordering fix over slices (§R0) | compiler +80 −25, stdlib +45; generator ~500 py | logos_31 ×3, lint | the dead `Ref → Slice` arm of `==` |
| R1 | D2 `pointee_meta` | +180 −320 | layout agreement, logos_31 LAYOUT | 7 DST predicates → 1 |
| R2a | D3: Box never collapses; `is_box`; print and mangle as written | +250 −700 | logos_27/28/31 | 3 collapses, the owning readers of Box, `$boxdyn$`, `lookup_owning_dyn`, `type_str_owning_`, the Box arm of `object_form_slot`, the owning-Box probe arm, 4× `is_stdlib_box` |
| R2i | the `logos_31` invalidation axis: owner invalidation × loan through an owning deref, enumerated against rustc (§R2i) | compiler ≤ +60 | logos_31 ×3 | — |
| R2b | D6 drop: `drop_in_place(pointee, meta)` plus a free-only Box `Drop` | +200 −420; stdlib ±15 | valgrind on the DROP cells | `gen_drop_owning_*`, `gen_drop_box_after_deref_move`, `let_init_is_owned_dyn_tail`, `owned_dst_place_`, the owning drop arms |
| R2c | D6 drop flags for a move out of `*b`: a whole move out of `*b` sets a drop flag on the place `*b`, the block stays with `b` and is freed by `b`'s own drop (rustc drop elaboration); `*b = v` after the move re-initialises the place; every move site (let, `return`, block tail, match arm, `if` branch, call argument) (§Amendment: drop flags for `*b`, amended) | +180 −150; stdlib −15 | logos_31 DROP/MOVE ×3, valgrind on the DROP cells, squeue `box_deref_move_frees_at_the_move`, `box_deref_reinit_after_move_refused` | the `box_take` desugaring and stdlib `box_take` |
| R3 | D4 `builtin_deref`, the place model, the move rule | +220 −480 | logos_29, logos_31 PLACE/MOVE/CAPTURE, BIR ledger | `is_builtin_box_deref`, `borrow_owning_dyn_`, `reborrow_box_slice_recv_`, `reborrow_dst_place_`, `box_obj_borrow_`, `is_owning_fat` |
| R4 | D5 one unsize, one coercion entry; `coerce_unsized` is a `CoerceUnsized` impl query over rustc's stdlib impls, with the `coerce_unsized_info` field rule (amended) | +340 −650; stdlib +90 | logos_27, logos_31 COERCE | `try_dst_unsize_coerce_`, the per-class arms, `struct_unsize_shape_ok` |
| R4p | D8 `#[derive_coerce_pointee]`: the handler, `CoerceUnsized` / `DispatchFromDyn` / `Unsize` in stdlib, user impls refused (E0658 / E0328) | +120 −10; stdlib +200 | logos_31 COERCE `wrap` ×3, logos_27 | the user-struct admit of the structural rule |
| R5a | D1 for a custom DST | +300 −600 | logos_27, `a52_*` | `Kind::DstRef` |
| R5b | D1 for slice and str | +450 −1,000 | logos_28, str/slice spec | `Kind::Slice`, `Str` as an element, `RAW_FAT_BIT` |
| R5c | D1 for dyn; the object lifetime bound (`dyn Tr + 'b`) is its own field of the dyn type, apart from the reference region, with rustc's default-object-lifetime rules (amended: today one region slot holds either, squeue `dyn_object_lifetime_lost_at_trait_method_outlives_admitted`) | +350 −800 | logos_27, logos_29 | `TraitObject` as a pointer, `DYN_MUT_BORROW_BIT`, `OwningKind` |
| R5m | D7 `ptr_metadata`: `Pointee`, `metadata`, `from_raw_parts(_mut)`, `to_raw_parts`, `DynMetadata`, `Thin`; the per-class raw constructors become stdlib functions over `from_raw_parts` | +220 −200; stdlib +220 −40 | logos_31 META ×3, logos_27 | the intrinsic arms of `slice_from_raw(_mut)`, `str_from_raw(_mut)`, `dst_from_raw_parts(_mut)` (`lower_intrinsic_dst_from_raw_parts`), `vtable_of` / `__vtable_of__`, `__dyn_from_parts__` |
| R6 | D6 probe | +200 −750 | logos_28, logos_31 METHOD | the probe arms, the `try_method_on_*` lookup halves |
| R7 | D6 operators and std impls by impl; `Box::leak`, `into_raw` | +80 −140; stdlib +180 | logos_31 TRAITS | `bytes_slice_pair_`, §R0's slice arm |
| R8 | residue | +40 −300 | lint pins all 0 | leftovers |

Total ≈ +2,610 / −6,185 (net ≈ −3,600) plus stdlib ≈ +240, ±50%. Order: R0; R2a, R2b, R3, R2c (the Box classes and most of the pilot); R4 (COERCE); R5a–c (references: the str/dyn half); R5m; R6, R7; R4p after R4. The amendments add R4 +80 and stdlib +90, R4p +120 −10 and stdlib +200, R5m +220 −200 and stdlib +180, and R2c +180 −150 and stdlib −15 to the total. At merges: logos_27/28/29/30/31 ×3, logos_09, valgrind on the DROP cells.

## R0 record

**Generator** `logos_31_box_exhaustive` (tests/box_exhaustive, README there): 12 pointees × 43 ops × 3 contexts × 3 wraps, `redundant()` / `infeasible()` as in logos_29; full 2504 programs (about 2.5 min at 16 jobs), smoke 425 (all-pairs), refuse 27 (one template per rule). Oracle rustc 1.98.1 (48a229cea). Of the 2504, rustc compiles 2182 (every one exits 0) and refuses 322, all intended negative cells: `eq` / `ord` / `clone` / `debug` / `display` / `default` where T lacks the trait (308; Logos must refuse them too), and `&Box<dyn Tr>` to `&dyn Tr` at `dcoerce` / `argco` (14). Every ledger row below is a program rustc compiles and runs.

Measured on main 79f6448d3 before R0's fix (`logosc 0.141.0-preview…-g79f6448d`, the baseline; main's Box<str> / Box<[T]> autoderef step a47db0eb8 included) and after it:

| verdict (full) | baseline | after R0's fix |
|---|---|---|
| AGREE | 1194 | 1206 |
| BOTH_REFUSE | 297 | 322 |
| REFUSES (rustc runs it, Logos refuses) | 964 | 955 |
| ICE | 23 | 7 |
| CRASH | 8 | 8 |
| DIFFERS | 9 | 6 |
| ADMITS | 9 | 0 |
| refuse tier (27) | BOTH_REFUSE 24, ADMITS 3 | BOTH_REFUSE 27 |

failures.ledger, by class (the row that closes it):

| class | baseline | after R0's fix | closes in |
|---|---|---|---|
| GENERIC (`fn<T: ?Sized>`, `W<T: ?Sized>`, `gview`, `geat`, `cogst`) | 774 | 774 | R2a |
| TRAITS | 59 | 50 | R2a, R7 |
| MOVE | 42 | 42 | R3 |
| PLACE | 36 | 36 | R3 |
| METHOD | 27 | 27 | R6 |
| ADMIT (rustc refuses: admitted, or an ICE) | 28 | 0 | R7 |
| CAPTURE | 18 | 18 | R3 |
| WRONG (DIFFERS, CRASH) | 17 | 14 | the row of each cell |
| DROP | 13 | 13 | R2b |
| COERCE | 2 | 2 | R4 |
| **total** | **1016** | **976** | |

R0's comparison arm closes 40 (ADMIT 28, TRAITS 9, WRONG 3; 3 of the ADMIT in the refuse tier). Measured on main 506519e45, before main's autoderef step, the ledger was 1023 + 3: that step closed 10 (METHOD 6, GENERIC 4).

By pointee (full; programs / rustc compiles / ledger rows / of which GENERIC):

| pointee | programs | rustc compiles | rows | GENERIC |
|---|---|---|---|---|
| sized `P` | 218 | 182 | 7 | 4 |
| zst `Z` | 212 | 176 | 7 | 4 |
| `[i64; 3]` | 212 | 205 | 106 | 60 |
| `[i64]` | 214 | 207 | 130 | 119 |
| `[A]` | 214 | 179 | 112 | 103 |
| `str` | 205 | 205 | 132 | 122 |
| `dyn Tr` | 207 | 157 | 58 | 48 |
| `dyn Fn` | 172 | 136 | 46 | 40 |
| `S<dyn Tr>` | 213 | 177 | 120 | 103 |
| `S<[i64]>` | 213 | 177 | 130 | 103 |
| `Box<dyn Tr>` | 212 | 176 | 22 | 8 |
| `Box<[i64]>` | 212 | 205 | 106 | 60 |

By context: `conc` 1116 programs, 974 compile, 232 rows (34 of them GENERIC ops `gview` / `geat` / `cogst`); `gfn` 694 / 604 / 338; `gst` 694 / 604 / 406. The GENERIC class is the `?Sized` contexts at an unsized (or array: `Box<[T; N]>` through `pass`) pointee; sized and ZST have 4 rows each.

**Priority within R1+: the ICE and CRASH cells**, by cell id:
- ICE 7: `bbdyn_dcoerce_{conc_bare, conc_opt, conc_vec, gfn_bare, gfn_opt, gst_bare, gst_opt}` (`let r: &Box<dyn Tr> = &b` at `b: Box<Box<dyn Tr>>`).
- CRASH 8: `bbdyn_argco_{conc_bare, conc_opt, conc_vec, gfn_bare, gfn_opt, gst_bare, gst_opt}` (`look(&b)` to `fn look(x: &Box<dyn Tr>)` at `b: Box<Box<dyn Tr>>`, segfault); `sdyn_matchref_conc_vec` (`match *v[0] { ref r => .. }` over `Vec<Box<S<dyn Tr>>>`, segfault).
- DIFFERS 6: `slicea_tmp_conc_bare`, `dyn_tmp_conc_bare`, `sdyn_tmp_conc_bare` (a temporary `Box<[A]>` / `Box<dyn>` / `Box<S<dyn>>` in `look(&*mk())` is never dropped); `sslice_size_conc_{bare, opt, vec}` (`size_of_val(&*b)` of `Box<S<[i64]>>` is 16, rustc 24; R1).

Two generator defects found by checking every program against rustc and fixed before these numbers: the `opt` wrap spliced a fresh `*o.as_mut().unwrap()` at each use of the place (E0499 for two uses in one expression, E0596 in a capturing closure: 147 cells were rustc-invalid, so BOTH_REFUSE, lost coverage), now `let ob = o.as_mut().unwrap();` once and the place `(*ob)`; `default` over an empty `Box<[T]>` indexed `d[0]` (3 rows measured a rustc panic), now it prints the length.

**Lint** `logos_00_fat_kind_lint`: pins owning 309, fat_kind 867, fat_ctor 92, fat_bits 162, box_pred 71, str_split 95, dst_pred 59, per_class 82; total 1737, measured on main 79f6448d3 (1732) and raised once by R0's slice-comparison arm (owning +2, fat_bits +2, str_split +1), a stop-the-bleed arm that R7 deletes. Main's Box<str> / Box<[T]> autoderef step is counted (+5 owning, +5 fat_kind, +3 fat_ctor, +1 per_class over 506519e45).

**squeue** (TOTAL 7 → 10 over main 79f6448d3). Only shapes outside the generator's axes are rows; a shape logos_31 has a cell for burns down through the ledger and this ADR's rows. Kept: slice_compare_mixed_rhs_refused (`Vec<T> == &[T]`, `&[T] == &[T; N]`, `&[T] == [T; N]`: the `eq` op compares one type with itself), generic_unsized_ref_eq_refused (`fn<T: PartialEq + ?Sized>(&T, &T)`: no Box), byte_string_literal_slice_let_refused (`b"ab"` as `&[u8]`: no Box). Not rowed, covered by cells: the pilot's c16/c41 (`slice_gview_*`, `str_gview_*`), c18/c42 (`slice_geat_*`, `sdyn_geat_*`), d15 (`slice_rd_gst_*`), c31 (`slice_covariant_conc_bare`), c28 (`*_leak_*`), `Box<i64> == Box<i64>` (`arr_eq_*`, `arr_ord_*`), and the generator's CRASH / DIFFERS cells above. box_slice_eq_compares_pointers (d05) was rowed and closed in R0.

**Stop the bleed (d05).** `lower_binop`: a comparison (`==` `!=` `<` `<=` `>` `>=`) of two slices — `&[T]`, `&mut [T]`, `Box<[T]>`, `Box<str>`, or a reference to one — reborrows each operand as `&[T]` (never moved) and calls `logos.lang.cmp::slice_eq::<T>` or the new `slice_lt|le|gt|ge::<T>` (over `slice_partial_cmp`); byte-unit pairs go on to `str_eq` / `str_cmp`. Two forms (`Box` vs `&`, different depths) are E0308; an element without the operator's trait is E0369; a trait object or custom DST pair without an impl is E0369 (it compared addresses, or was an MLIR verifier ICE under `<`). The old element-wise arm tested `Ref → Slice` and never fired. Neighbour closed: `PartialOrd for Vec<T>` (stdlib). Hand battery 109 programs, expectations written first: base 65 disagree, fix 9; the 9 are the 3 kept rows above and `Box<i64>` comparisons (cells `arr_eq_*`, `arr_ord_*`). Census base vs fix over 6171 corpus files with a comparison: 6 verdicts differ, all R0's new fixtures. Budget: compiler +70 −25 declared, +85 −24 actual; stdlib +45 declared, +33 actual. ABI: additions only (193 instance symbols), no version bump.

## R2a record

`Box<T>` is the lang struct for every `T`: `Box<dyn Tr>`, `Box<[T]>`, `Box<str>` no longer collapse to an owning `TraitObject` / `Slice` (the collapses in `resolve_type`, `subst_type_sema` and `mono_subst` are deleted), so nothing produces `OwningKind` any more and its readers are dead. One `is_box(t)` (sema.hpp, the `owned_box` lang item) replaces `is_stdlib_box` / `is_std_box`. Types print and mangle as written (`Box$M…$G1$udyn_Tr`, not `owndyn_Tr` / `own1slice_T`). Box's `Drop` frees `sizeof_val(*p)` bytes after `drop_in_place(p)`; a vtable for `Box<T>` at `dyn` is filled from the struct's impls (`fill_vtables_`, `HandleKind::Form::OwnBox`).

Deleted: the 3 collapses; `$boxdyn$` / `$boxslice$` impl targets (`box_dyn_impl_target_`, the static-call box-dyn Self block); `lookup_owning_dyn`, `VarInfo::owning_dyn`, `type_str_owning_`, the `owndyn_` / `own1` mangles; the Box arm of `object_form_slot` and the ADR 0043 D5 struct-template lookup in `enqueue_method_inst`; the owning-Box probe arm (ADR 0043 D3) and its hoist; `LParam::owning_box_dyn` with its LIR key; `__box_dyn__drop` (producers in mono_clone, arms in sema and mlir_gen_stmt); `stdlib_smart_ptr_kind`; the `Box<[T; N]>` → owning-slice and `box as Box<dyn>` casts; and, ahead of R3, `borrow_owning_dyn_` and `reborrow_box_slice_recv_`. A `Box::from(x)` / `T::f(..)` whose Self is the expected concrete struct resolves to that struct's own impl (it was the `$boxdyn$` special case).

Neighbours closed (each wrong on main before R2a; fixtures `pass/a55_r2a_*`, stdout = rustc twin, valgrind clean):
- a partial-spec impl's parameter named as the struct's (`impl<T> W<[T]>` over `W<T: ?Sized>`, as `impl<T> Box<[T]>`) bound to the struct's positional `T`, not the pattern's (sema `lower_method_call`, mono `enqueue_method_inst`): `into_vec` returned `Vec<[i64]>`;
- `match <rvalue &S<dyn Tr>> { r => }` read through one indirection too many (segfault: `match_scrut_place` for `DstRef`);
- `match *b { ref r => }` over an unsized place bound `&&S<..>` at a temporary (`unsized_place_scrut_`);
- `self.ptr as *mut T` at `T = dyn Tr` (a fat pair to its own kind) was an MLIR "unsupported cast" ICE;
- `Rc::new(Rc::new(a))` at `Rc<Rc<dyn Tr>>`: the expectation was not the inner call's unsize target (`infer_type_args`);
- LIR persistence of a file adding methods to a struct of a file not yet lowered was an ICE (`lir_install_`);
- a Box's drop reached no loan through its `*`: `let r = &q.b; q = Box::new(..); *r` with a SIZED `Box<C>` was admitted, a use after free (rustc E0506; `extends_without_borrowing_deref` asked only the collapsed owning kinds). `fail/a55_r2a_box_reassign_while_content_borrowed_fail`.

The census (base vs R2a over the 15152 `.logos` of tests, stdlib, conuco, examples, bench, tools) differs in 46 files and flips no verdict but the three new `pass/a55_r2a_*` (refused on main). The rest are mangled names in the emitted MLIR and refusal texts: 12 `fail/*.expected` follow the struct unsize's E0277 (`the trait bound `N: Tr` is not satisfied — required for the unsize from `Box<N>` to `Box<dyn Tr>``), the arg mismatch of an aggregate (`expected (Box<dyn Shape>, i64), got (Box<Sq>, i64)`), E0599 for `a43_sized_box_impl_not_dyn_fail`, the operator text for `dst_compare_no_impl_fail`, and `'q'` for `'*q'` in the two return-a-local fixtures (`&*q` of a `Box<dyn Tr>` / `Box<S<dyn Tr>>` is `Deref::deref(&q)` until R3's builtin deref). Through `Box<S<dyn Tr>>` the owning-DST paths were re-keyed to the Box: a field of `*b` is `*b.ptr` as a custom-DST reference (`box_dst_star_`), moved paths `b.*.f`, drop elaboration of a partial / conditional move, re-initialisation, a closure's narrow capture of a prefix field or the unsized tail, and `drop_in_place` of a declared custom DST.
Rowed: box_closure_ref_as_dyn_fn_ice (`&Box<{closure}>` to `&dyn Fn`: no `Fn for Box<F>`; main fails the same way). Closed: std's forwarding impls (`&F`, `&mut F`, `Box<F>` at any `F: Fn*`) answer the vtable (pass/box_closure_ref_as_dyn_fn, pass/dyn_fn_forwarding_impls). Noted, not rowed: `match *b { r => }` binding an unsized place by value is admitted (rustc E0277); `Rc::from(vec)` into `Rc<[T]>` is refused on main too.

| verdict (full) | after R0 | after R2a |
|---|---|---|
| AGREE | 1206 | 2015 |
| BOTH_REFUSE | 322 | 322 |
| REFUSES | 955 | 167 |
| ICE | 7 | 0 |
| CRASH | 8 | 0 |
| DIFFERS | 6 | 0 |
| refuse tier (27) | BOTH_REFUSE 27 | BOTH_REFUSE 27 |

Ledger 976 → 167 (closed 809): GENERIC 774 → 92, TRAITS 50 → 26, MOVE 42 → 36, PLACE 36 → 0, METHOD 27 → 12, CAPTURE 18 → 0, WRONG 14 → 0, DROP 13 → 1, COERCE 2 → 0. By pointee: `[i64; 3]` 106 → 22, `[i64]` 130 → 15, `[A]` 112 → 8, `str` 132 → 15, `dyn Tr` 58 → 7, `dyn Fn` 46 → 7, `S<dyn Tr>` 120 → 21, `S<[i64]>` 130 → 21, `Box<dyn Tr>` 22 → 8, `Box<[i64]>` 106 → 29, sized and ZST 7 each (unchanged). The ICE 7 (`bbdyn_dcoerce_*`), CRASH 8 (`bbdyn_argco_*`, `sdyn_matchref_conc_vec`) and DIFFERS 6 all agree. Left: `Box::leak` (84: GENERIC 48, MOVE 36; R7), `eq` / `ord` / `clone` / `default` over Box of an array, slice, str or Box (54: TRAITS 26, GENERIC 28; R7), `impl Mark for S<dyn Tr>` / `S<[i64]>` called through the Box (`usert` / `poke`, 28, METHOD 12 and GENERIC 16: the impl's receiver `&S<dyn Tr>` is refused as a mismatch with itself, on main too; R6), `v[0] = Box::new(Box::new(A))` at `Vec<Box<Box<dyn Tr>>>` (1, DROP cell `bbdyn_reasg_conc_vec`: the place's type is not the RHS's unsize target; R4).

**Priority lead for R1 / R2b (found by R2i, WRONG 63, `inv_*_sib_*` and `inv_*_keep_*` at `g = gen`):** a SILENT WRONG ANSWER from DST tail metadata through a generic `Box<S<T>>`. In `fn run<T: ?Sized>(q: Box<S<T>>)` instantiated at `T = dyn Tr` / `[i64]`, the tail place `q.t` carries the wrong metadata: `size_of_val(&q.t)` prints 0 or garbage (rustc 8 / 16), `(&q.t).look()` segfaults; no loan or kill is involved (`fn run<T: ?Sized>(q: Box<S<T>>) { size_of_val(&q.t) }` at `S<dyn Tr>` crashes alone). The concrete `S<[i64]>` and the direct `Box<S<T>>` local at `[i64]` are right; through `H { b: Box<S<T>> }` or a method call they are not.

**Lint** pins: owning 309 → 182, fat_kind 867 → 836, fat_ctor 92 → 82, fat_bits 162 → 158, box_pred 71 → 5 (the lang-item tests, `is_box` itself), per_class 82 → 65, str_split 95 unchanged; dst_pred 59 → 61 RAISED by two sites, both DUE FOR DELETION by the D2 (M2) `pointee_meta` row, the row that introduces the struct tail: the drop after a partial move out of a `Box<S<dyn Tr>>` (`gen_drop_box_after_deref_move` asks `dst_tail_is_dyn_`) and the BIR source of a closure's capture of its unsized tail (the closure-aggregate lowering asks `is_dst_tail_`); total 1737 → 1484. The owning readers left are of the collapsed `TraitObject` / `Slice` that no producer makes: R2b (drop arms), R3, R5c.

ABI 0.141.0 → 0.142.0 (break: the `owndyn_` / `own1` instance names become `Box$M…$G1$u…`; `drop_in_place` instances at the pointees added). Budget: compiler +250 −450 declared (stop at +500), +481 −1034 actual; stdlib +5 −3. squeue TOTAL 10 → 11.

## R2i record (the invalidation axis)

R2a closed the use after free `let r = &q.b; q = Box::new(..); *r`: the rule (a Box deref is an owning step, so invalidating the owner kills a loan of `*q`; a `&`/`&mut` deref is a borrowing step) became rustc's, but nothing enumerated the class. R2i enumerates it: the `inv_*` family of the generator (tests/box_exhaustive/README.md), the product of the owner (`Box<T>`, `Box<Box<T>>`, a struct field holding the Box, a user `Deref`, through `p = &q`, through `m = &mut q` with the kill on `*m`), the loan (`&q.f`, `&mut q.f`, `&*q`, `&mut *q`, an index, a method's ref), the kill (assign, one level in, `let z = q`, a by-value call, `drop`, scope end, `mem::replace`, `swap`, a sibling-field write, and `keep`: none), the pointee (sized, `[T]`, `str`, `dyn Tr`, `S<dyn Tr>`, `S<[T]>`), concrete or generic (`fn run<T: ?Sized>` instantiated at it), and the use (read, write, method, none). Asked of rustc before encoding: `*q = v` under `&q.b` is E0506; `q.a = ..` under `&q.b` compiles (disjoint); `replace` / `swap` are E0502 (E0499 under a `&mut` loan).

7546 programs. rustc's error code equals the hand-written `inv_expect()` in all of them (checked on every run): compiles 3004, refuses 4542 (E0505 1764, E0506 1014, E0502 768, E0597 588, E0499 408). Classes by property: a cell whose `keep` twin fails takes the twin's class; a rustc-refused cell Logos refuses while the twin does not compile is `MASKED` (748: its refusal is the twin's defect, the invalidation rule unmeasured there; the row closes with the twin's class); a failure whose twin agrees depends on the kill: class `INVAL`.

**INVAL is 0 over the 3794 MEASURABLE refusals.** The 4542 rustc refusals are 3794 measured (Logos refuses them and their `keep` twin compiles: the refusal is the kill's; none admitted, none refused for a kill-independent reason) and 748 MASKED, which this row does NOT claim: METHOD 658 (the twin's method or user-`Deref` defect) and GENERIC 90 (`r.poke()` on `&mut T`); each re-measures when its masking class closes. The one kill-dependent over-refusal (11 `inv_bb_*_sib_*` cells in the first run, concrete) was a disjoint write `q.tag = 9` under `&q.t` with `q: Box<Box<S<dyn Tr>>>` (and `S<[i64]>`): `emit_generic_deref_step` lowered the inner `Box<S<dyn Tr>>` step to a `Box::deref_mut` call, a reborrow of the whole inner box, because `is_builtin_box_deref` answers no for a custom-DST pointee; the step now takes the box's own place (`box_dst_star_`), the owning step `q.tag` already took at depth one. Fixtures `pass/box_nested_dst_disjoint_field_write`, `fail/box_nested_dst_inner_reassign_fail` (rustc E0506). Compiler +4 (budget 60). Census base vs fix over 15153 files: 0 sites changed.

Rows of other classes (1077): METHOD 908 (user-`Deref` autoderef in places, `D<T>` read as its own field or type; `as_ref` through `&Box` / `&mut Box`: mono ICE, no `AsRef for &T`; `look()` on `dyn Tr` through a user impl for it; a `&self` method on a `&mut S<dyn Tr>`: "cannot move out of `_t`"), GENERIC 106 (`r.poke()` on `r: &mut T`, `T: ?Sized`: "written behind a `&` reference"), WRONG 63 (the unsized tail `q.t` of `Box<S<T>>` read in a generic body at `T = dyn Tr` / `[i64]`: `size_of_val` 0 or garbage, a method call segfaults; no kill involved). Noted, not rowed: a refusal of `*q = Box::new(..)` under `&q.t` says "cannot borrow … as mutable" where rustc says "cannot assign to `*q`" (wording, on main too).

| verdict (full) | after R2a | after R2i |
|---|---|---|
| programs | 2504 | 10050 (+7546 `inv_*`) |
| AGREE | 2015 | 4690 |
| BOTH_REFUSE | 322 | 4116 |
| MASKED | — | 748 |
| REFUSES | 167 | 363 |
| ICE | 0 | 70 |
| CRASH | 0 | 55 |
| DIFFERS | 0 | 8 |

Ledger 167 → 1244 (the 167 unchanged; +1077 `inv_*`). Smoke 425 → 551.

## R1 record (D2 `pointee_meta`)

One law, `layout::pointee_meta(t, tail_of)` (layout_law.hpp, rustc's `ptr_metadata_ty` over `struct_tail`): `Thin` for a sized `t`, `Len` for `[T]` / `str`, `VTable` for `dyn`, a struct's tail's for a struct whose last field is unsized, recursively. Each engine supplies only `struct_tail_` (the last field of the struct instance after substitution: sema's registry with `subst_type_sema`, mono's `resolve_struct_layout`, mlir_gen's instance by concrete name). It replaces the seven DST predicates (`is_effective_dst`, `dyn_tail_dst_` in sema; `dst_tail_is_dyn_`, `inst_is_dst_` in mono; `struct_is_unsized`, `dst_tail_is_dyn_` in mlir_gen; `is_dst_tail_` in BIR, folded into `dst_place_`) and the `is_dst` flag of a struct (SemaStructInfo, persisted; the LIR `IS_DST` key is written by nobody). A pointer to `t` is the custom-DST pointer when `t` is a struct and its metadata is not `Thin`.

Producers made correct through it (the `tail_*` family: 204 programs, rustc compiles and runs all; on main 110 failed: CRASH 72, DIFFERS 24, ICE 12, REFUSES 2; now all agree):
- the tail `q.t` of `Box<S<T>>` in a generic body at `T = dyn Tr` / `[i64]` (the R2i lead, WRONG 63): mono re-lowers `*b` of a Box whose pointee this instance made unsized to the custom-DST reference (`Cast(b.ptr)`, as sema spells it concretely) and `&P` of such a place to its loan; the method instance of a custom-DST receiver is the struct's (`dst_struct_`);
- `size_of_val` / `align_of_val` walk the tail recursively (`O<T> { k, s: S<T> }`: the tail's tail; rustc's `size_and_align_of_dst`);
- a nested tail at `[i64]` projects at its static offset with the slice length (it took the dyn rule's run-time align);
- a closure capturing a nested tail (`b.*.s.t`) and a `&self -> &U` method on it.

**The loan through a Box's `*b`** (main's direction). The R2i axis enumerated the loan by spelling; R1 makes it the property: any reference whose provenance is the Box's content. Producers, each a `loan` value of the `inv_*` family: the place (`&q.f`, `&*q`, `&q[0]`), a method of `&Box` (`q.as_ref()`), the autoderef'd receiver of a trait method (`q.me()`, `Look` for `dyn Tr` too), an inherent method into the prefix or the tail, a generic fn (`idr(&*q)`), a closure (`(|| &*q)()`); the user `Deref` producer is the `dimpl` owner. +12281 programs (7546 → 19827); rustc's code equals `inv_expect()` in every one. 504 were INVAL ADMITS on main, a use after free (`let r = q.tg(); drop(q); *r` at `Box<S<dyn Tr>>`; rustc E0505): the receiver `cast(q.ptr)` (sema's `box_dst_star_`) was copied as a pointer, so the borrow tied nothing to `q`. BIR now lowers that value as the reborrow `&*b`, a loan of `*b` and so of `b`. **INVAL 0.** `box_star_of_` (borrow_bir.inc) is a **TEMPORARY ADAPTER**: it recognises the lowering after the fact, not the place. It is due for deletion by R3 (D4 `builtin_deref`: `*b` of a Box is a native Deref projection, every loan through it a loan of `*b` whatever produced it), with `is_builtin_box_deref` and the rest of R3's list.

Open on the new axis (ledger, NEW 3696, none INVAL): legal programs refused, and the refusals they mask (MASKED 2424): the `&mut` receiver of `Box<S<dyn Tr>>` (`q.me_m()`, `q.pre_m()`: "cannot move out of `_t`", the receiver is the fat pointer's temporary; R3), the user-`Deref` owner (no method through `D<T>`, `&*q` typed `&D<T>`; METHOD, R6), `&mut X` at `X = [i64]` / a generic `X` ("written behind a `&` reference"; GENERIC, R5b). R2i's MASKED over the original loans 748 → 498.

Regressions met on the way and fixed before landing (census): `*const str` / `&T` at `T = str` canonicalised to a nameless custom-DST pointer (the canonicalisation asks a struct); `&DstRef` collapsed into `DstRef` (same); `size_of_val` of `&Buf` in `Box<Buf>`'s drop (a non-generic custom-DST pointer missed the registry); the layout verifier on a struct with a non-last `#[self_describing]` DST field (`W { b: B, _t }`; it asks every field); mono's `&P` rule re-borrowing a `[u8]`-tailed struct place that was not re-lowered (`node_pkd` returned a stack copy of `PkdAlloc`).

Census (base c2b2a3c42 vs R1 over the 15156 `.logos` of tests, stdlib, conuco, examples, bench, tools): 530 differ, one verdict flips (`pass/a55_r1_struct_tail_meta`, refused on main). By the normalised text: 188 emission order only; 325 only the body of `Box::drop`: its `sizeof_val(*p)` (the bytes `free`d) is now `pointee_meta` answering per class, the vtable's size slot as rustc's `size_of_val` (already a multiple of the align, so the round-up arithmetic is gone), `len × elem` for a slice, a struct's prefix and then its tail recursively (valgrind clean on the 264 logos_31 DROP cells, 263 run and 1 the ledgered refusal, and on 20 of the 325 across custom DST, `dyn`, `dyn Fn`, `[T]`, `str`, sized); 14 more precise parameter attributes on Box methods at `Box<[i32]>` (`dereferenceable = 16`: the fat Box's layout is now known); the fixture. Neighbours: closed in this commit, the use after free above; rowed, squeue `generic_unsized_slice_ret_ref_index_refused` (reason 1: `[i64]` as a type argument is the collapsed slice, R5b) and `trait_default_mut_self_ret_dyn_impl_refused` (reason 3: an inherited default's `Self` for an unnamed impl target). squeue TOTAL 11 → 13.

| verdict (full) | after R2i | after R1 |
|---|---|---|
| programs | 10050 | 22535 (+204 `tail_*`, +12281 `inv_*`) |
| AGREE | 4690 | 8354 |
| BOTH_REFUSE | 4116 | 9584 |
| MASKED | 748 | 2922 (498 on the R2i loans) |
| REFUSES | 363 | 1635 |
| ICE | 70 | 40 |
| CRASH | 55 | 0 |
| DIFFERS | 8 | 0 |

Ledger 1244 → 901 on the R2i cells (closed 343: WRONG 63, METHOD 280), + 3696 on the new loan axis = 4597 (METHOD 2356, GENERIC 1290, PLACE 888, MOVE 36, TRAITS 26, DROP 1). Smoke 551 → 740. **Lint** dst_pred 61 → 0, fat_kind 836 → 829; total 1484 → 1416. ABI unchanged (0.142.0; `abi/logos.abi` regenerates identical). Valgrind clean on the 63 fixed WRONG cells and the 110 tail cells. Budget: compiler +180 −320 declared, +247 −307 actual.

## R3 record (D4 `builtin_deref`, the place model, the move rule)

One `builtin_deref(t, explicit)` (sema): the pointee of `&T`, `&mut T`, a raw pointer (explicit `*` only) and `Box<T>`, for every `T`, a `?Sized` type parameter's too. `*b` of a Box is the native place `Deref(b)`: every Box step of autoderef, a field path, a capture source, the `&*b` / `&mut *b` arms and an operator's operand (`take_operand_ref`: `*a == *b` was `eq(&a, &b)`, a Box compared as a Box) name that one place. Until D1 an unsized place is spelled by its reference, so `*b` at an unsized pointee is the reborrow `&*b` (`box_reborrow_`, typed by `place_ref_`), a loan of `*b` and hence of `b`; a fresh rvalue box is the statement's temporary (`&*mk()` dropped it at the end of the scope, a silent reordering the first smoke run caught in 6 `tmp` cells). Mono re-lowers `*b` at a `?Sized` parameter that its instance made unsized to the same reborrow, and a `ref` binding over such a place (`match **b { ref r => r }`) binds the reference, the rule sema's concrete match already had. Mutability is `b`'s; a move out of `*b` is a move of a Box path (`b.*`), Sized only.

The `&mut` receiver of a custom-DST reference (`q.pre_m()` on `Box<S<dyn Tr>>`, and on a plain `m: &mut S<dyn Tr>`: "cannot move out of `_t`"; R1's lead) was the probe: a DstRef step took an autoref of its own (`&mut <fat temp>`, then `move *_t`). The steps now add the struct step `S<..>` after a DstRef, a `&S<U>` / `&mut S<U>` self accepts the DstRef of its mutability (`dst_ref_is_`), the DstRef at one deref is a reborrow (`reborrow_fat_place_`, which replaces `reborrow_dst_place_`), and neither receiver autoref re-borrows it. mlir-gen reads the fat pointer of a Box at the box's own address (`box_heap_ptr`). `&mut X` at `X = [U]` kept `mut_ptr` in mono's substitution (sema's did): a GENERIC neighbour, closed.

**Deleted** (grep 0): `box_star_of_` (R1's temporary adapter), `box_dst_star_` (sema's `cast(b.ptr)` producer: 0 producers of that form remain in sema, HIR or mono), `is_builtin_box_deref`, `borrow_owning_dyn_`, `reborrow_box_slice_recv_`, `reborrow_dst_place_`, `box_obj_borrow_`, `is_owning_fat`; every owning reader of borrow_bir, borrow_check and the flow summary, and the place / move ones of sema and lir_view (`OwningKind` has had no producer since R2a). `box_dst_pointee_` stays: drop elaboration's, R2b.

**Consumers** read the projection: BIR loans (`place_of(Deref(b))`), drop elaboration's moved-path test (`is_box` on the place), mlir-gen (`gen_lvalue_addr` of the Deref). **Named gap, owned by R5a**: a custom-DST field projection (`dst_field_of`) takes a REFERENCE operand, so `(*b).f` at `Box<S<dyn Tr>>` arrives as `dst_field(&*b, f)`; the place under it is recovered by ONE helper, `lir_view::dst_place_of_fat_ref_` (the place `*b` that `&*b` reborrows), asked by its four consumers: BIR loans (`deref_of`), the capture path (`try_path`), the capture rewrite (`lir_mirror_rewrite_capture_refs`) and the move path (sema's walker). They replaced four private recognisers of `cast(b.ptr)`. D1 for a custom DST makes the projection's operand the place and deletes the helper; `fat_kind_lint` counts it (per_class).

**Producers enumerated by property** (logos_31): the place `*b` is produced by an explicit `*` (rd, wr, asg, matchref, mv, part, and new `iflet`), a reborrow `&*b` / `&mut *b` (rdref, wrref, dcoerce, argco), autoderef of a field, a method receiver or an index (rd / wr per pointee, inh, usert, poke), a capture (capref, capmut, capmove), an operator's operand (new `cmpref`, `*b == *n`), and a generic body. Concrete × generic: the context axis (conc / gfn / gst) moves the box through generic code but derefs it concretely, and the `inv_*` family's `g = gen` covers the loans; the value-side producers had no cell inside a `U: ?Sized` body, now `gmatch` (`match **b { ref r => r }`), `gwr` (`&mut **b`), `gcap` (a closure over `&**b`), `gmv` (`*b` at `U: Sized`; rustc refuses the unsized), `gcmp` (`**b == **b`). rustc decides every cell. Full 22535 → 23116 (+581), smoke 740 → 823, refuse unchanged. The generic producers found two R3 holes on their first run, both closed: the `ref` binding over a re-lowered place (49 REFUSES) and `take_operand_ref` (14 ICE, on main too).

| verdict (full) | after R1 | after R3 |
|---|---|---|
| programs | 22535 | 23116 |
| AGREE | 8354 | 9664 |
| BOTH_REFUSE | 9584 | 11701 |
| MASKED | 2922 | 966 |
| REFUSES | 1635 | 745 |
| ICE | 40 | 40 |

Ledger 4597 → 1751: closed 2860 (PLACE 888 → 0; METHOD 2356 → 1582 and GENERIC 1290 → 100, the rows the `&mut` receiver and `&mut [U]` masked or refused); NEW 14, one fact: no `PartialEq` for `[i64]` / `Box<[i64]>` (`gcmp`; R5b/R7, as squeue `generic_unsized_ref_eq_refused`). Open: METHOD 1582 (R6), GENERIC 100, MOVE 36 (all `Box::leak`, unimplemented: R7), TRAITS 32, DROP 1. INVAL 0, CAPTURE 0. MASKED 2922 → 966. Valgrind clean on 1322 cells (the 904 closed rows that now run, the 418 new and `tmp` cells): every run exit 0, no error.

Census (base 753cdc598 vs R3 over the 15158 `.logos` of tests, stdlib, conuco, examples, bench, tools): 561 differ by text, one verdict flips (squeue `generic_unsized_slice_ret_ref_index_refused`, refused → exit 3 as rustc: closed, landed as pass/). By function: 5923 a Box `deref` / `deref_mut` call replaced by the builtin read of the box's pointer (thin: a load; fat: the `{data, meta}` pair at the box's own address, no spill); 66 the Box's field-0 GEP elided (the same address); 7 callers of a `Box<dyn>` method name its struct-instance symbol instead of the method-generic one (the R3-deleted mono arm), and 16 method-generic instances are no longer emitted; 24 bodies mixing the first and third kinds, their fixtures run under lt (21) or against base (2 interaction programs, same output). ABI unchanged (0.142.0; `abi/logos.abi` regenerates identical). **Lint** owning 182 → 115, fat_kind 829 → 816, fat_bits 158 → 152, per_class 65 → 58 (53 + the counted helper); total 1416 → 1323. squeue TOTAL 13 → 12. Budget: compiler +260 −480 declared, +251 −307 actual. The −173 short of the estimate is alive and owned by later rows (counted at 622939070): **R2b** (drop): `gen_drop_owning_slice`, `gen_drop_owning_dst`, `gen_drop_owning_dyn_handle`, `gen_drop_box_after_deref_move`, `owned_dst_place_`, `box_dst_pointee_`, and the owning-bit drop arms of mlir_gen_stmt (11 lines), sema.cpp's drop elaboration and mono_clone's `drop_fields`; **R5c** (`OwningKind` goes with D1 for dyn): most of the 115 owning-bit lines left, the `OwningKind::Borrow` argument of every slice / dyn / custom-DST constructor and its region readers (sema_impl, sema.hpp, sema_*); **R5a–c** (D1): the pre-D1 spelling of an unsized place, `deref_yielded_unsized_` (13 lines), `unsized_place_scrut_` (6), mono's `unsized_pointee_` re-lowering (6) and `dst_place_of_fat_ref_` (5).

**Diagnostics of a loan of a Box's content** (the merge tier's fail tier, 10 reds; the commit tier's 10% sample missed them). Before R3, `&*b` loaned `b`; now it loans the place `*b`, so a message rendered from the loan said `*b` where rustc names the Box. Asked of rustc 1.98.1 per shape: a conflict names the ACCESSED place (`&*x; free(x)` is E0505 on `x`; `&*a` then `&mut a` is E0502 on `a`; but `&*v` then `&mut *v` is E0502 on `*v`); a death names the borrowed place (`*bx` / `*b` does not live long enough, E0597; E0515 on `*v`); a use after move names the moved Box (`eat(b); b.v()` is E0382 on `b`, not `b.*`); a reassignment of the Box under a loan of its content is E0506 on `q`. Measured first, the general rule (every conflict names the accessed place) moves 124 fail pins, many of them imported rustc texts: not rustc's rule. Landed rules, keyed to the property R3 changed: (1) a conflict names the access's place when the loan's place is it followed by a Box deref (`box_content_of`); (2) E0713 needs a BORROWING deref in the loan (`has_borrowing_deref`; a Box's content is freed by its drop, E0597/E0716); (3) the drop before an assignment's write is marked (`bir::Stmt::replace`) and its kill is E0506; (4) E0382 walks up across a Box-deref move path to the moved Box. Five pins change to the rustc text (`fail/a55_r2a_box_reassign_while_content_borrowed_fail` and `fail/box_dst_closure_capture_owner_assign_fail`, whose headers already said E0506; `fail/box_local_deref_escape_through_out_param_admits` `*bx`; imported `regions-adjusted-lvalue-op--c26` `*v`; `regions-close-object-into-object-1` `*v`). Fail tier 4257: 10 red → 0. Compiler +67 −15 (borrow_bir.inc).

## R2b record (D6: drop elaboration drops `*b`, Box's `Drop` only frees)

Drop elaboration of a `Box<T>` place drops its pointee `*b` first, through `drop_in_place(ptr, meta)` by `pointee_meta(T)`: Thin, the value's own drop; Len, each element of the slice; VTable, slot 0 of the vtable; a custom DST, its sized prefix fields at their `aggregate_layout` offsets and then its tail at the offset `size_align_of_val_` gives under the metadata (mlir-gen `gen_drop_in_place_`). Then the struct path runs as for any struct: the user `Drop` of Box, which now only frees (`Layout::for_value`, nothing for a zero-sized value), then the fields. A partial move out of `*b` (`let x = (*b).f`) skips the moved paths under `*` by the same `split_skip_paths` every struct drop uses; the cond-move elaboration (sema `open`) of a Box opens the pointee's sized fields as `*.f` for every pointee kind, not only a thin one. The content goes through an out-of-line linkonce glue per pointee type (`emit_drop_in_place_glue`, now `(ptr, i64)` for an unsized pointee), as rustc's `drop_in_place` shims: the inline form recursed without end on `struct Nd { nx: Option<Box<Nd>> }`. `ptr::drop_in_place<T: ?Sized>` is that glue (the intrinsic `drop_in_place_glue`), so a user call and drop elaboration lower one way.

**Deleted** (grep 0 in src/, include/, stdlib/): `gen_drop_owning_dyn_handle`, `gen_drop_owning_slice`, `gen_drop_owning_dst`, `gen_drop_dyn_in_place`, `gen_drop_box_after_deref_move`, `let_init_is_owned_dyn_tail`, `owned_dst_place_`, `box_dst_pointee_`; the pseudo-callees `__dyn_drop_in_place__`, `__slice_drop_in_place__`, `__dst_drop_in_place__` and their arms in mlir-gen's SDrop and in mono (the `drop_symbol_` exclusions, the `drop_fields` owning conditions); the owning TraitObject / Slice / DstRef arms of `value_needs_drop` and at the head of `gen_drop_value`; the SDrop step-2 owning Slice / DstRef arms; `handle_kind().owning_object()` in the four drop-old predicates of sema_stmt (local reassign, `index_mut` write, deref write, field write). Box's `Drop` lost its `drop_in_place::<T>(self.ptr)` call. Each was a second spelling of "drop the pointee by its kind"; one function asks `pointee_meta` now.

**Acceptance.** Valgrind and R2a's checking allocator over logos_31's 264 DROP cells: 263 AGREE with rustc, valgrind clean on all 263 that compile, no ALLOCHECK verdict; 1 REFUSES as at base. Hand battery (expectations written first, rustc 1.98.1 run): `drop_in_place` on `*mut [D]` and `*mut dyn Tr`; `Box<S<[D]>>`, `Box<S<dyn Tr>>`, `Box<Box<dyn Tr>>`, `Option<Box<[D]>>`, `Vec<Box<dyn Tr>>`; a partial move out of `Box<P>` and out of `Box<S<dyn Tr>>`; `Rc<dyn Tr>`; a conditional move; `Box<[D]>` / `Box<str>`: the drop order agrees with rustc, valgrind clean. Census base vs R2b over the 15216 `.logos` of tests, stdlib, conuco, examples, bench, tools: 0 verdicts differ.

**ABI** 0.144.0 -> 0.145.0: seven `drop_in_place::<T>` instances (`DevSpace`, `RamDevice`, `SnapDesc`, `dyn BlockDevice`, `[i32]`, `[str]`, `[u8]`) are no longer emitted, since Box's `Drop` does not call `drop_in_place`. **Lint** owning 115 -> 95, fat_kind 816 -> 795, fat_bits 152 -> 150, per_class 58 -> 33; total 1323 -> 1255. Malfunction reports: mlir_gen_stmt 16 -> 18 (the two of `gen_drop_in_place_`); bare-name intercepts +1 in sema_expr and mono_clone (`drop_in_place_glue`, inside the intrinsic guard, beside `sizeof_val`).

Budget: compiler +200 −420 declared, +157 −573 actual; stdlib ±15 declared, +7 −26 actual.

**Remaining special case: the box_take desugaring.** A whole move out of `*b` (`let m = *b`, sized `T`) still lowers through `box_take`, which frees the block at the move. rustc's drop elaboration instead puts a drop flag on the place `*b` and leaves the block to `b`'s own drop. Deleting the desugaring was measured during ADR 0056 R3. `let d = *b` then agrees with rustc. But `return *b`, a block tail over a parameter, a match arm's `*b` and an `if` branch's `*b` drop the content twice, so the deletion was reverted. Two squeue rows record the cost: `box_deref_move_frees_at_the_move` (the free and the allocator's deallocate run at the move) and `box_deref_reinit_after_move_refused` (`*b = v` after the move is refused). This is D6 work; row R2c (§Amendment: drop flags for `*b`) owns it.

**Neighbour closed** (pass/r2b_dst_user_drop): the struct's own `Drop::drop` of a custom DST never ran (`impl<T: ?Sized> Drop for S<T>` at `S<dyn Tr>` / `S<[D]>`: rustc prints `drop S3 D4 D5 S1 D2`, base and the first cut of R2b `D4 D5 D2`; the deleted `gen_drop_owning_dst` skipped it as well). The struct arm of `gen_drop_in_place_` calls it first with the `{data, meta}` pair, as the sized struct glue does. The glue function now owns its entry block for allocas (`cur_entry_block_`); an alloca made inside it went to the caller's entry.

Callgrind (one build dir; base 06643db4f vs R2b): compile `-O2 -c` memoria_ssrle_algebra 5,066,783,499 -> 5,059,977,672 (−0.13%), a43_box_dyn_iterator 5,297,563,883 -> 5,274,725,750 (−0.43%), deem_incr_diff_harness 42,109,269,463 -> 42,266,324,382 (+0.37%); run of a Box-heavy program (2M `Box<dyn>`, `Box<[i64]>`, `Box<dyn Fn>`, `Box<i64>` from `#[inline(never)]` makers and a 10000-node `Option<Box<Nd>>` list) 1,403,614,282 -> 1,403,564,287 (−0.004%). CPU time of `logosc` over logos_31's 264 DROP cells: 93.3 / 92.6 s base, 92.0 s R2b.

logos_31_box_exhaustive_full timed out at lt's 1200 s in the commit tier's L0 (it passed once at 1074 s) at load ~50 from other agents. Measured back to back on snapshots of both builds, same load: base wall 1578 s (user 9168 s), R2b wall 1482 s (user 10030 s, with logos_32's full tier running beside it); both OK against the ledger. The timeout is the machine's load, not R2b; the gate's 1200 s budget is under the full tier's time at that load.

## Amendment: drop flags for `*b` (D6, R2c)

Accepted (User). D6 gains the rule rustc's drop elaboration applies to the place `*b` of a `Box<T, A>`: a whole move out of `*b` (sized `T`) moves the pointee and sets a drop flag on `*b`; the block is not freed at the move. At `b`'s drop the pointee is dropped only if the flag says it is initialised, and the block is deallocated by `b`'s allocator in every case. An assignment `*b = v` after the move writes into the block and sets the flag again, as rustc admits. The rule holds at every site that moves `*b`: a `let`, `return *b`, a block tail, a match arm, an `if` branch, a call argument; a conditional move gives a dynamic flag, as for any local.

R2c deletes the `box_take` desugaring and stdlib `box_take`. The measured reason it could not be deleted at ADR 0056 R3 (the double drop at `return`, block tails, match arms and `if` branches) is the acceptance: those sites agree with rustc under valgrind and the checking allocator. Squeue rows `box_deref_move_frees_at_the_move` and `box_deref_reinit_after_move_refused` close in R2c.

## R2c record (D6: drop flags for a move out of `*b`)

A whole move out of `*b` (sized `T`) is a move of the place `b.*`, at every site: `mark_moved_in_expr_recursive`, the walk every consuming position (`return`, a block tail, a match arm, an `if` branch's value) runs over its value, gained the `Deref` arm the `let` and call-argument paths already reached through `mark_moved_expr`; `move_path_of` spells a Box's deref `*`. Drop elaboration then needs nothing new: a static move skips `*` in `b`'s drop (mlir-gen `gen_drop_value`, the R2b `split_skip_paths`), so the content is not dropped and Box's `Drop` frees the block with `b`'s allocator; a conditional move gives `b.*` a drop flag (`cond_move_flag_for` already resolves the `*` segment, and the Box arm of `emit_cond_move_field_drops` opens it). The borrow checker's rules needed no change (only a message, below): BIR already lowers `*b` as a `Deref` projection of `b`, a move of it is `path_moved_at_base` on `b.*`, and a use after it is E0382.

`*b = v` is a write of the place `b.*`, lowered as a field write is (`lower_place_assign_` with `box_content`, reached from `lower_deref_write_` for a sized Box operand that is a place): `*(&mut b.*) = v` with the borrow stamped Desugar, which BIR reads as an assignment that re-initialises the path. The old value drops iff it is there: not after a static move (the moved path is lifted), under the flag after a conditional one (`{ let t = v; if flag { write, dropping } else { write } flag = true; }`), and only the parts not moved out after a partial one (`{ let t = v; let o = place; drop o but the moved parts; write }`).

**Deleted** (grep 0 in src/, include/, stdlib/): `try_lower_box_deref_move` and its three call sites (`let`, `return`, `lower_moved_operand_`, which is now `lower_tail_operand_` without the Box arm), the lang item `box_take` and stdlib `box_take`.

**Neighbours closed, by the property "a place whose drop is elaborated per path"** (the same three gaps over a local and a field, found by the battery's twins):
- a conditional re-initialisation after a static move (`let d = x; if c { x = v; }`, the same for `q.a` and `*b`): the new value leaked when `c`; `elaborate_cond_moves` now gives a path moved before a join and re-initialised on some reaching branches a flag, set at the end of those branches and cleared at the others' (an `if` without `else` gets the else block the flag needs);
- an assignment over a partly moved value (`let d = q.a; q = Q{..}`, `let x = b.a; *b = Q{..}`): the parts not moved leaked, and after a whole-local assignment the moved part of the NEW value leaked too (`moved_vars_` kept `q.a`); the other parts drop before the write, and the write lifts every moved path under it;
- a field written after a conditional move (`if c { let x = q.a; } q.a = v;`): the old value leaked on `!c` and the new one leaked on `c`; the field write consults the path's flag as a local's write does.

**New squeue row** (reason 3, its own cost) `closure_once_body_moved_capture_leaks`: an FnOnce body that moves a by-value capture on some paths only, or only part of it (`let d = *b` over a captured Box), never drops the rest, since a closure carries one body-moved bit per capture. The `if c { eat(s); }` shape leaks on the base; the `*b` shape freed the block at the move through `box_take` there and leaks the block now.

**Acceptance.** Hand battery, expectations written before rustc 1.98.1 ran (`RUSTC_BOOTSTRAP=1`, allocator_api; a printing `Allocator` and printing `Drop`s; all 37 hand expectations matched rustc): the sites `let`, `return *b`, a block tail over a parameter, a match arm (expression, value and statement forms), an `if` branch (tail and `let`), a call argument, a struct-literal field, a method receiver `(*b).eat()`, `Vec::push(*b)`, `loop { break *b }`, a tuple / `Some(*b)` tail, a generic `T`; a conditional move, a conditional return; `*b = v` after the move, conditionally after it, in a loop, after a conditional move; `*w.b` (b a struct field), `*t.0` and `*w.b` over a parameter, `**bb` and `*bb` of `Box<Box<E>>`, `*w.b = v`, `**bb = v`; `while let Some(b) = v.pop()`; a partial move then `*b = Q{..}`; seven refusals (use, move, borrow, second move, loop move, `eat(b)` after `*b` moved; `*b = v` on an immutable `b`). Base: 13 of the 36 runs differ from rustc (the block freed at the move: `let`, match arm statement form, `if` + `let`, the conditional move, `*bb`, a block tail in a `let`, `Box<Q>`, tuple box, closure; a double drop at `*t.0` / `*w.b` tails over a parameter, which the deleted desugaring did not reach; `*b = v` refused 4 times). R2c: 36 of 36 agree; the 7 refusals refuse. As fixtures: pass/a55_r2c_* (36), fail/a55_r2c_*_fail (7), pass/a55_r2c_local_reinit (the local / field twins). valgrind (`--leak-check=full`, definite) clean on the 36; R2a's checking allocator over them: no ALLOCHECK verdict, stdout unchanged. The 37th program (a `*b` move inside a `move ||` FnOnce body) leaks 8 bytes, the new squeue row below.

logos_31 smoke (its DROP / MOVE cells) green in the commit tier; the full tier timed out at 2400 s at load ~120 from other agents and runs in the merge tier. logos_32 full: the 22 `mvout` rows (WRONG at bump / own / zsta) CLOSED (AGREE), no other drift; tests/alloc_exhaustive/failures.ledger is R4 1710, refuse none.

Census (base 1263062d9 vs R2c over the 15309 `.logos` of tests, stdlib, conuco, examples, bench, tools): 8 verdicts differ, all refused on the base and admitted now: 7 battery programs (`*b = v` after a move, `*w.b = v`, `**bb = v`, a partial move then `*b = Q{..}`) and the closed squeue fixture box_deref_reinit_after_move_refused. 11 messages differ: the 5 new fail fixtures (`'b.*'` where the base said `'b'`), and 6 existing fail pins, since `*b = v` is now a place write: bc_mutplace_box_deref_assign_immut_fail and bc_bindmut_paren_deref_immut_box_fail say `assignment to immutable variable 'b'` (rustc E0594), bc_mutplace_box_write_while_reborrow_via_sharedref_fail `cannot assign to 'y' because it is borrowed` (E0506), bc_mutplace_shared_ref_box_param_write_fail `assignment through a shared reference` (E0594), box_nested_dst_inner_reassign_fail `cannot assign to '*q' because it is borrowed` (its pin `borrowed` holds); bc_bindmut_paren_deref_moved_box_fail read `assign to part of moved value 'b.*'` until the borrow checker's partial_reinit report learned rustc's form: a re-initialisation whose moved ancestor is reached only through Box derefs is E0382 `use of moved value: 'b'` (borrow_bir `box_reinit_moved_`, +8).

**ABI** 0.146.0 -> 0.147.0: stdlib `box_take` (a public generic fn) is deleted. `abi/logos.abi` regenerates identical: `box_take` had no instance in the stdlib archives.

Callgrind (one build dir; base 1263062d9 vs R2c, compile `-O2 -c`): memoria_ssrle_algebra 5,154,297,318 -> 5,157,841,873 (+0.07%), a43_box_dyn_iterator 5,512,550,760 -> 5,511,517,703 (−0.02%), deem_incr_diff_harness 43,784,817,088 -> 43,911,827,959 (+0.29%).

Budget: compiler +180 −150 declared, +153 −100 actual; stdlib −15 declared, −14 actual.

## Amendment: `derive(CoercePointee)` (D5 amended, D8, R4p)

`derive(CoercePointee)` (#123430) lets a user smart pointer unsize: a Memoria `BlockRef<S>` can become `BlockRef<dyn Tr>`, and a `self: BlockRef<Self>` method can be dispatched through `dyn`. Rust allows this only through the derive. The raw `CoerceUnsized`, `DispatchFromDyn` and `Unsize` traits stay unavailable to users, because of #68015: a user `CoerceUnsized` impl over a field that is not a pointer is unsound. The feature is unstable on master as of the survey, and DIVERGENCES A5 applies.

**Measured.**
- rustc 1.98.1 with `RUSTC_BOOTSTRAP=1` and `#![feature(derive_coerce_pointee)]` decided a 16-program battery.
- It ran 9:
  - `MyBox<T: ?Sized>(Box<T>)` to `MyBox<dyn Tr>`;
  - a raw-pointer `BlockRef<T: ?Sized> { p: *const T }` to `BlockRef<dyn Tr>`;
  - `MyBox<[i64; 3]>` to `MyBox<[i64]>`;
  - two type parameters with `#[pointee]` on one;
  - the coercion at an argument, an annotated `let` and a return;
  - a ZST `PhantomData` field beside the pointer;
  - the upcast `MyBox<dyn B>` to `MyBox<dyn A>`;
  - dispatch of `self: MyRc<Self>` through `MyRc<dyn Tr>`, with `arbitrary_self_types` (the derive also implements `DispatchFromDyn`).
- It refused 7:
  - E0802 for five shapes: no `repr(transparent)`, a pointee that is not `?Sized`, two type parameters without `#[pointee]`, no type parameter, an enum;
  - "it must be possible to coerce the field of type `T`" for `W<T: ?Sized>(T)`;
  - E0277 for an unsize to `dyn Tr` when `S: !Tr`.
- Without the feature, a user `impl CoerceUnsized` is E0658 (`coerce_unsized`, `unsize`).

**Logos today: one structural rule for every struct.** `struct_unsize_shape_ok` (sema_expr.cpp), the shape half of `try_struct_unsize_coerce`, coerces `S<A>` to `S<B>` for ANY struct of exactly one field whose substituted type goes from a thin pointer to a fat one. That is how `Rc`, `Arc`, `Weak`, `NonNull`, `Pin` and `Box` unsize: there is no `CoerceUnsized` impl and no lang list. Measured on origin/main dbc5f92bf (`logosc 0.142.0-preview+worktree-agent-af3574c9cf8a66b7d-gd156224c`) with stable-Rust twins:
- **ADMITS** (rustc E0308): `struct BlockRef<T: ?Sized> { p: *const T }`, `let d: BlockRef<dyn Tr> = b`. A user handle unsizes with no opt-in, which is the #68015 surface.
- Refused, as rustc refuses: a one-field `{ p: Box<T> }` (since R2a the field is the `Box` struct, not a fat kind), `&BlockRef<S>` to `&BlockRef<dyn Tr>`, a two-field `{ n, p: &'a T }` / `{ n, p: Rc<T> }`, and a non-last `*const T`.
- Agrees: the struct-tail unsize `&BlockRef<S>` to `&BlockRef<dyn Tr>` with `struct BlockRef<T: ?Sized> { n: i64, p: T }` runs (rustc runs).
- So there are two errors against the derive model: the rule admits user handles rustc refuses, and it cannot express the ones the derive admits (a field that is itself a `CoerceUnsized` struct, as in `MyBox(Box<T>)`, or a pointer beside a ZST field).
- `CoerceUnsized`, `DispatchFromDyn`, `Unsize` and `CoercePointee` exist nowhere in stdlib.

**D5, amended.** `coerce_unsized(src, dst)` holds iff an impl `CoerceUnsized<dst> for src` holds. There is no shape rule and no struct list. The impls are rustc's, in stdlib:
- `&'a T` to `&'b U`, `&mut`, `*const`, `*mut`, all where `T: Unsize<U>`;
- `Box<T, A>`, `Rc`, `Arc`, `rc::Weak`, `sync::Weak`, `NonNull`;
- `Pin<P>` where `P: CoerceUnsized<Q>`;
- `Cell`, `RefCell`, `UnsafeCell`.

`Unsize` is built in, with rustc's three cases (D5's `unsize`). An impl of `CoerceUnsized` for a struct is well-formed by rustc's `coerce_unsized_info` rule: exactly one field whose type differs between `S<..T..>` and `S<..U..>` is not a ZST, and that field's type is itself `CoerceUnsized`, recursively. Otherwise the impl is refused with rustc's text. `struct_unsize_shape_ok` (8 call sites in sema_expr.cpp and sema_impl.hpp) is deleted. The R4 row carries this. The coercion sites stay enumerated (D5).

D8. **`#[derive_coerce_pointee]`** is `#[derive(CoercePointee)]`, spelled by DIVERGENCES A3: one trigger annotation per derive, as `#[derive_clone]`. Its parameter is chosen by `#[pointee]` when there are several. It is a metaprog handler in `stdlib/mem/core/compiler/metaprog`, like the other derives. It emits:
- `impl<.., T: ?Sized + Unsize<U>, U: ?Sized, ..> CoerceUnsized<S<.., U, ..>> for S<.., T, ..>`;
- the same impl for `DispatchFromDyn`.

It refuses with rustc's E0802 texts: not a struct, no `#[repr(transparent)]`, no type parameter, a pointee that is not `?Sized`, and zero or several `#[pointee]` among several type parameters. A user impl of `CoerceUnsized` or `DispatchFromDyn` is refused with rustc's E0658 text, and of `Unsize` with E0328. The compiler admits one only from a `logos.lang` / `logos.mem` package or from the derive handler's expansion (provenance, not a name). Dispatch through a derived handle (`self: BlockRef<Self>` called on `BlockRef<dyn Tr>`) needs ADR 0057's receivers; until ADR 0057 lands, those cells are `infeasible()` and name it.

**Rows.** R4 (amended) is D5 plus the impl query and the stdlib impls: +260 −650 as before, then +80 compiler (the `coerce_unsized_info` check), stdlib +90, and it deletes `struct_unsize_shape_ok`. R4p is D8, coming after R4: compiler +120 −10 (provenance, E0328/E0658, the `#[pointee]` attribute), stdlib +200 (the handler, `CoerceUnsized` / `DispatchFromDyn` / `Unsize` declarations), with gates logos_31 COERCE `wrap` ×3, logos_27 and `fail/*` re-expected.

R4 starts by measuring the census: the user (non-lang) structs in tests, stdlib, conuco, examples, bench and tools that the structural rule coerces today (a probe on `try_struct_unsize_coerce` at a struct outside `logos.lang` / `logos.mem`). Each such site either gets the derive, if rustc with the derive runs it, or becomes a refusal fixture, if rustc refuses it. ABI: R4 adds the impls, R4p the traits and the handler. Additions only, so no bump unless `abi/logos.abi` shows otherwise.

**Gate:** `logos_31` COERCE gains a `wrap` axis over the coercing type:
- `&`, `&mut`, `*const`;
- `Box`, `Rc`, `Arc`, `Weak`, `NonNull`, `Pin<Box>`, `Cell<&T>`;
- a derived handle over each of `Box<T>`, `*const T`, `NonNull<T>` and `&'a T`;
- the same with a `PhantomData` beside it;
- a two-parameter `#[pointee]` handle;
- an underived one-field `*const T` struct (rustc E0308: the admit above).

It is crossed with the pointee targets `dyn Tr`, `[T]` (from `[T; N]`) and the upcast `dyn B` to `dyn A`, and with the coercion sites (`let`, argument, return, `as`, struct field, array element). The refuse tier is each E0802 shape, the field rule, E0658 / E0328 for user impls, and E0277 for a missing trait.

**Out of scope, revised:** `DispatchFromDyn` for user smart pointers comes only through `#[derive_coerce_pointee]`, never by a user impl.

## Amendment: `ptr_metadata` (D7, R5m)

`ptr_metadata` (#81513) is the library face of D2. rustc's `Pointee::Metadata` is the type that `pointee_meta` names: `()` for `Thin`, `usize` for `Len`, `DynMetadata<dyn Tr>` for `VTable`, and the tail's metadata for a struct. The feature is unstable on master as of the survey. DIVERGENCES A5 applies: there is no gate, and `#![feature(ptr_metadata)]` is accepted and ignored.

**Measured.** The battery was 14 programs, with expectations written before the run.
- rustc 1.98.1 with `RUSTC_BOOTSTRAP=1` ran 12 of them, every one as expected:
  - `metadata(&[1,2,3][..])` is 3;
  - `size_of` of the metadata is 8 for `[i32]`, 0 for `i32` and 8 for `DynMetadata<dyn Tr>`, and `Option<DynMetadata<..>>` is 8 (a niche);
  - `from_raw_parts::<[i32]>(p, 2)` and the `dyn` round trip through `to_raw_parts` / `from_raw_parts` both work;
  - `DynMetadata::size_of` / `align_of` of a 16-byte struct is `16 8`, and two metadata values from one vtable compare `==`;
  - the struct tail `S<[i64]>` gives 4;
  - `from_raw_parts_mut::<str>` works, and so does `NonNull::<[u8]>::from_raw_parts`;
  - `metadata(&5i32)` prints `()`;
  - a generic `Raw<T: ?Sized> { p: *const (), m: <T as Pointee>::Metadata }` round-trips at `[i64]`;
  - after the upcast `&dyn B` → `&dyn A`, the metadata still gives `size_of` 8.
- rustc refused the other 2: `T: Thin` at `[i32]` is E0271 (`type mismatch resolving <[i32] as Pointee>::Metadata == ()`), and a user `impl Pointee` is E0322.
- On origin/main dbc5f92bf (`logosc 0.142.0-preview+worktree-agent-af3574c9cf8a66b7d-gd156224c`, fresh build), Logos refuses all 14. The reasons: `core::ptr` names no item (7), there is no `to_raw_parts` (2), the Rust `use core::ptr::{..}` line is A9 syntax (4), and pm10 hits a parse error (1); the twins with `use logos.lang.ptr` meet the missing items.
- What Logos has instead is one constructor per pointee class:
  - `slice_from_raw(_mut)`: 66 lines in stdlib, conuco, examples, bench and tools, and 8 test lines;
  - `str_from_raw(_mut)`: 221 and 46;
  - `dst_from_raw_parts(_mut)`: 0 and 25;
  - `vtable_of`: 0 and 7.
- These have 68 compiler lines between them (counted by name, probes excluded). The 14-program battery is the seed of the `meta_*` family below.

D7 (M7). **`Pointee` is answered by `pointee_meta`.** `logos.lang.ptr` (`core::ptr`) holds:
- `pub trait Pointee { type Metadata: Debug + Copy + Send + Sync + Ord + Hash + Unpin; }`.
  - It is a lang item, implemented by the compiler for every type: `pointee_meta(T)` gives `()`, `usize`, `DynMetadata<T>`, or the tail's recursively.
  - At a `?Sized` type parameter, `<T as Pointee>::Metadata` is a projection that mono normalises.
  - A user impl is E0322.
- `Thin`, which holds iff `<T as Pointee>::Metadata == ()`. A failed `T: Thin` is E0271 with rustc's text. The bound is checked as that equality; Logos has no trait aliases.
- `metadata<T: ?Sized>(*const T)`.
- `from_raw_parts<T: ?Sized>(data: *const impl Thin, meta)` and `from_raw_parts_mut`.
- `<*const T>::to_raw_parts` / `<*mut T>::to_raw_parts`, and `NonNull::from_raw_parts` / `to_raw_parts`.
- `slice_from_raw_parts(_mut)`, plus `slice::from_raw_parts(_mut)` (stable Rust).
- `DynMetadata<Dyn: ?Sized>`:
  - one non-null vtable pointer;
  - `size_of`, `align_of` and `layout`, read from the vtable header (drop, size, align: rustc's, ADR 0052);
  - `Copy`, `Clone`, `PartialEq`, `Eq`, `PartialOrd`, `Ord`, `Hash` and `Debug`, all by vtable address;
  - `Send` and `Sync`.

The fat-pair builder of D2 is the one lowering of `from_raw_parts` and `metadata`. The per-class constructors stay as plain stdlib functions under their Logos names, written over `from_raw_parts` (`dst_from_raw_parts::<S>(p, n)` is `&*from_raw_parts::<S>(p, n)`). Their compiler arms are deleted, so the 287 call lines do not move (U-PM1).

**Order.** R5m comes after R5c because it needs D1: `*const T` must be one type for every `T` in a generic body, or `<T as Pointee>::Metadata` at `T = [U]` would be one more per-kind arm. It comes before R6, and R7's `Box::into_raw` / `from_raw` use it.

**ABI.** The new items are additions (`Pointee`, `DynMetadata`, and instances of `metadata` / `from_raw_parts`). Moving the per-class constructors from compiler arms to stdlib functions adds their symbols. Additions alone need no version bump. If `abi/logos.abi` shows a removal or a changed record, the row bumps the minor version in its own commit.

**Gate:** the `meta_*` family of `logos_31`, with the pointee axis (12) shared.
- Ops:
  - `meta`: print the metadata, or its `size_of` / `align_of` for `dyn`;
  - `rt`: `to_raw_parts`, then `from_raw_parts`, then a use;
  - `rtm`: the `_mut` round trip, then a write;
  - `nn`: the `NonNull` pair;
  - `proj`: `<T as Pointee>::Metadata` stored in a generic struct and rebuilt (pm13's `Raw<T>`);
  - `msize`: `size_of::<<T as Pointee>::Metadata>()` and its `Option`;
  - `dyneq`: `DynMetadata` copy, `==`, `<` and hash between two vtables and one;
  - `layout`: `DynMetadata::layout()` against `Layout::for_value`;
  - `upcast`: metadata after a supertrait upcast.
- Contexts: `conc`, `gfn` and `gst`.
- About 300 programs.
- Refuse tier, with rustc's codes hand-written as `inv_expect()`: user `impl Pointee` (E0322), `T: Thin` at an unsized `T` (E0271), and `from_raw_parts::<[T]>` given a `DynMetadata` (E0308).
- Valgrind on `rt` / `rtm`.

**Open questions (resolved as rustc).**
- Q-PM1. The data pointer is `*const impl Thin` (1.98.1 and master), not `*const ()`; a `*const i32` is accepted (pm03).
- Q-PM2. Master spells the bound `T: PointeeSized` (sized_hierarchy). Without extern types, Logos's `?Sized` admits the same set.
- Q-PM3. `ptr::null::<T>()` / `null_mut` require `T: Thin` (master).
- Q-PM4. `DynMetadata` compares by vtable address. Two vtables for one type in two codegen units may compare unequal, as in rustc, and the gate prints only same-unit comparisons.

**U for User.**
- U-PM1. **Resolved (User): keep the Logos names as stdlib wrappers.** **Keep the Logos names `slice_from_raw` / `str_from_raw` / `dst_from_raw_parts` / `vtable_of` as stdlib wrappers, or rewrite the 287 + 86 call lines to the Rust names** (`slice::from_raw_parts`, `ptr::from_raw_parts`; `str::from_raw_parts` is unstable `str_from_raw_parts` on master)? Recommendation: keep the wrappers in R5m, so the row touches no call site, and rename later if wanted.

## R4 detail

**Census** (a probe on the success path of `try_struct_unsize_coerce`; lt over 14154 tests, every corpus but the generators logos_26–33, plus a stdlib rebuild). It counted structs that today coerce only by the structural rule:
- Lang structs: `Box` 1800, `Rc` 252, `Arc` 31, `rc::Weak` 2.
- User structs:
  - `MyRc` in `pass/custom_dst_smartptr_{generic_methods,owning_drop,tail_dispatch}` and `fail/unsized_local_binds_place_dropped_after_free`;
  - `R8` / `R64` / `RD` in `pass/layout_clike_enum_backing` (an explicit `as`);
  - `QR_*` written by the layout-gate oracle.
  
  rustc refuses each one without `derive(CoercePointee)`. So the user-struct admit stays until R4p, as the rows table says. It becomes one named function, `user_struct_unsize_admit_`, and R4p deletes it.

**Measured against rustc 1.98.1.** These run under rustc and are refused by Logos today:
- `Pin<Box<S>>` to `Pin<Box<dyn Tr>>` (at a `let`, and via `Box::pin`);
- `Cell<&S>` to `Cell<&dyn Tr>`.

The structural rule cannot express either, because the changing field is itself a struct (`Box<S>`, `UnsafeCell<&S>`). Neighbours, missing from stdlib: `Rc::pin` / `Arc::pin`, and `From<&T>` / `From<&mut T>` for `NonNull<T>`.

**R4 splits into two rows.**

R4a covers `CoerceUnsized` as an impl query, for structs:
- stdlib gets the lang traits `Unsize` (`core::marker`, built in, no impls) and `CoerceUnsized` (`core::ops`);
- stdlib gets rustc's struct impls: `Box`, `Rc`, `rc::Weak`, `Arc`, `sync::Weak`, `NonNull` (`T: ?Sized + Unsize<U>`), `Pin<P>` (`P: CoerceUnsized<Q>`), `Cell`, `RefCell`, `UnsafeCell` (`T: CoerceUnsized<U>`);
- `coerce_unsized_(src, tgt)` reads the lang impl structurally, as `dispatch_from_dyn_` does. A parameter bounded by `Unsize<X>` is an unsize candidate (target `dyn` / `[T]` / a struct tail). A parameter bounded by `CoerceUnsized<X>` recurses. Every other argument is equal;
- the 8 call sites of `struct_unsize_shape_ok` ask `coerce_unsized_`. Non-lang structs keep the structural shape rule as `user_struct_unsize_admit_`;
- `try_struct_unsize_coerce` coerces the changing field through the same entry (a field that is a `CoerceUnsized` struct recurses), rather than a bare cast. This is what lets `Pin<Box<_>>` and `Cell<&_>` coerce;
- the E0277 obligations of the unsize stay where they are;
- the neighbours above are added.

Moved from R4 to R4p: the `coerce_unsized_info` self-check of an impl (rustc E0374 / E0375 / E0377 / E0277, measured). Only the derive's output and refused user impls can violate it; the lang impls cannot.

R4a budget: compiler +130 −70; stdlib +60.

R4a gate:
- logos_27 and logos_31 smoke, full and refuse;
- new pass fixtures for `Pin<Box>`, `Pin<Rc>`, `Cell<&>`, `RefCell<&>` and `NonNull` to `dyn`, with outputs equal to rustc's;
- a fail fixture: `Cell<S>` to `Cell<dyn Tr>` (E0308 in rustc; `S` is not `CoerceUnsized`).

The reference and raw-pointer impls are not declared until D1 (R5). `&dyn`, `&[T]` and `&S<dyn>` are kinds of their own today, so a `CoerceUnsized<&U> for &T` impl would not be read. R4b keeps them built in, behind the one entry.

R4b: one `unsize(src, dst)` (rustc's three cases plus the upcast), and one coercion entry that every site calls. It deletes `try_dst_unsize_coerce_`, the per-class arms of `coerce_arg_to_dyn` and `unsize_payload_to_hint_`, `struct_unsize_shape_ok`, and the per-class cast arms. Budget: compiler +210 −580, the rest of R4's.

## R4a record

**Done.** `coerce_unsized_(src, tgt)` reads the lang `CoerceUnsized` impl structurally (the self pattern binds `src`, the trait argument `tgt`; a parameter on both sides is equal; one bounded `Unsize<X>` goes to `unsize_shape_`; one bounded `CoerceUnsized<X>` recurses through `coerce_unsized_any_`, whose pre-D1 pointer case is built in by kind). Stdlib has the lang traits `Unsize` / `CoerceUnsized` and rustc's impls for `Box`, `Rc`, `rc::Weak`, `Arc`, `sync::Weak`, `NonNull`, `Pin`, `UnsafeCell`, `Cell`, `RefCell`. `struct_unsize_shape_ok` is deleted; the user-struct field rule is `user_struct_unsize_admit_` until R4p. The struct-tail `Unsize` reads the declared last field (a pointer field does not unsize: logos_31 `bbdyn_reasg_conc_vec` stays REFUSES, the first gate had it CRASH).

**Neighbours closed in the row** (each measured against rustc 1.98.1):
- Pin's `Deref` / `DerefMut` are one `impl<P: Deref<T>, T: ?Sized> Deref<T> for Pin<P>` as core's (the `Pin<&T>` / `Pin<&mut T>` / `Pin<Box<T>>` impls deleted), with core's `Deref` / `DerefMut` for `&T` / `&mut T`. The impl's `T` is fixed through the bound (`impl_deref_target_`, `deref_target_of_`); `*p` at `P: Deref<T>` goes through the bound (`bound_deref_call_`).
- `fat_ref_pointee_`: the pointee of a pre-D1 `&dyn Tr` / `&[T]` / `&S<dyn>`, so `Pin<&mut dyn Tr>` reaches the object's own methods (rcvgen `rcv_tsz_pinm_dyn_sv_gfn` had turned ADMITS: the blanket `Sh for Pin<&mut T>` answered where rustc's object candidate refuses, and without `where Self: Sized` printed 1 where rustc prints 5). R5 deletes it with the kinds.
- `UnsafeCell` / `Cell` / `RefCell` / `Ref` / `RefMut` take `T: ?Sized` with the unsized-receiver API in `impl<T: ?Sized>` blocks, so `Box<Cell<S>>` / `Box<RefCell<S>>` coerce to `Box<Cell<dyn Tr>>` / `Box<RefCell<dyn Tr>>`. The gate's planned fail fixture "`Cell<S>` to `Cell<dyn Tr>` refused" was wrong behind a pointer: rustc compiles it; it is the pass fixture `a55_r4a_cell_unsized_tail`.
- `Rc::pin`, `Arc::pin`; `unsize_changed_arg` takes a `&S` source's pointee for a `&dyn` target (`Cell<&S>`'s vtable).
- `self.deref()` at `self: &mut Container` is now `<&mut Container as Deref>::deref` (rustc types it `&Container`): imported `issue-81365-9` / `-10` keep E0506, the place named is `self`.

**Closed squeue rows:** `pin_box_unsize_coercion_refused`, `pin_rc_self_field_read_refused` (programs landed as pass fixtures).

**Fixtures:** pass `a55_r4a_coerce_unsized_impls`, `a55_r4a_generic_param_deref`, `a55_r4a_pin_dyn_object_method`, `a55_r4a_cell_unsized_tail` (outputs equal to their rustc twins); fail `a55_r4a_pin_box_unsize_unimplemented_fail`, `a55_r4a_cell_ref_unsize_unimplemented_fail` (E0277), `a55_r4a_pin_dyn_sized_method_fail`. Each control-reverted red.

**Budget:** declared compiler +130 −70, stdlib +60; measured compiler +276 −68 (+233 −55 without comments, 1.8×), stdlib +94 −55. The overrun is the neighbours: the generic Pin Deref's bound-driven target and deref call (~+90), `fat_ref_pointee_` (+25), the `?Sized` cell family (stdlib +35). fat_kind_lint: per_class 33 → 23; fat_kind 798 → 799, fat_ctor 81 → 83, fat_bits 151 → 152 (the pre-D1 `unsize_shape_` / `coerce_unsized_any_` / `fat_ref_pointee_`, R5 deletes them); str_split re-pinned at its measured 77.

**ABI:** +2 vtable lines (`Unsize`, `CoerceUnsized`), additive.

## R4b record

**Done, in three commits** (0cbe2da74, 14b76a004, c808b759c):
- One unsize obligation, `unsize_obligation_(pointee, dyn)`, for a reference's and a struct's unsize. It is carved out of `ref_arg_satisfies_dyn_impl_`, which now calls it, and out of the struct path's loop. A type parameter or projection holds by its bounds, else by impl selection (rustc's `impl<A> Hax for A`). Then come the object's `+ Send` / `+ Sync` (`auto_obligations_`).
  - It closed an admit: `Box<T>` / `Rc<T>` to `Box<dyn Tr>` / `Rc<dyn Tr>` with only `T: 'static` compiled. The struct loop skipped a type-parameter pointee; now it is E0277 `T: Tr`, as rustc.
  - `&T` to `&dyn Hax` by a blanket impl now coerces (it was refused).
- One unsize entry, `unsize_coerce_(e, pt)`, at every coercion site and at `as`. `coerce_dyn_upcast`, `coerce_arg_to_dyn` and `try_dst_unsize_coerce_` are deleted.
  - A struct coerces by its impl (`try_struct_unsize_coerce`).
  - A reference or raw pointer coerces by `coerce_unsized_any_`, whose form rule is rustc's. It covers every pre-D1 fat kind through `fat_pointee_any_`.
  - `unsize_shape_` reads pointees only: a `&dyn Sb` pointee is a sized implementor (`&&dyn Sb` is no `&dyn Su`).
  - A deref coercion is not chained with an unsize.
  - An `{integer}` array element takes the slice's (C-LIT). A slice target stays the array decay's (`try_coerce_array_ref_to_slice`): a thin `&[T; N]` cast straight to `*const [T]` has no lowering until D1.
- The enum payload's three unsize arms under a hint (two literal paths) are one `unsize_payload_to_hint_` over the entry. This closed squeue `some_ref_into_option_dyn_let_refused` (`let o: Option<&dyn Tr> = Some(&x)`, exit 6 as rustc).
- R4a's `fat_ref_pointee_` copied a `dyn`'s bindings from two temporaries' `begin()` / `end()` (`std::length_error` on `Pin<&dyn P<Out = i64>>`). `fat_pointee_any_` reads one view.

**Fixtures** (rustc twins equal, control-reverted red):
- pass: `a55_r4b_typaram_unsize_obligation`, `a55_r4b_pin_dyn_assoc_binding`, `some_ref_into_option_dyn_let_refused`;
- fail: `a55_r4b_typaram_unsize_unbounded_fail`, `a55_r4b_typaram_rc_unsize_unbounded_fail`.

**Budget:** declared compiler +210 −580; measured +135 −206 over the three commits. The −580 counted the cast machinery's per-kind lowering of `&dyn` / `&[T]` / `&S<dyn>` (mlir-gen's fat casts, the slice decay, the E0607 / E0277 cast diagnostics) as R4b's. Those are the pre-D1 kinds' own lowering, so they go with the kinds in R5, not behind the one entry. fat_kind_lint: per_class 23 → 18, fat_kind 799 → 798.

## R5c object-lifetime half record

Landed ahead of the rest of R5c (D1 for dyn), because it needs no new representation of the pointer, only a field.

- Carrier: a borrowed `TraitObject` holds its written `+ 'o` in `lifetime_args[0]`, apart from the reference region in `lifetime`. It is written only where it differs from the borrow's region. Empty is rustc's default: `&'r dyn Tr` is `+ 'r`; `Box<dyn Tr>`'s object stays the `UnsizedDyn` bound, empty meaning `'static`. The DYN_TYPE arm, the `&` / `&mut` canonicalisations (through `dyn_binds_`, which carries it from its source), `subst_type_sema` and the region minting keep it. The pool's intern equality for `TraitObject` compares it, otherwise `alloc` returned the bound-less twin. Mono erases it with the other regions.
- Well-formedness: `&'r (dyn Tr + 'o)` implies `'o: 'r` (`compute_fn_lifetime_outlives`).
- BIR: a borrowed object's second origin is labelled by its bound (`labels`). An unsizing cast `&'r X -> &'r (dyn Tr + 'o)` relates the borrow to the borrow and X's own regions to the bound, not the loan of X. A vtable call reads the trait method's `Self: 'x` from its `$traitdecl$` signature (`dyn_self_outlives_`): the receiver's bound outlives the result's `'x`, or `'static`. The receiver is the object the call reborrows (`&*t`), a field of a struct that declares its lifetimes (`h.d`), or a `Box` / `Rc` handle.

Battery (rustc 1.98.1 vs logosc, 45 programs written by hand; two of them, `&Box<dyn Tk7>` receivers, are E0308 in both from a test error in `main`): 45 agree. Base 0ea0907c6, measured over the first 25: 11 admitted what rustc refuses (the row, `where Self: 'static`, `Box<dyn Tk7 + 'b>`, the elided `&dyn Tk7`, `'b` returned at `'a`, `&mut (dyn Tk7 + 'b)`, `&'b mut dyn Tk7`, a struct field `h.d.lk()`, `<dyn Tk7>::lk(t)`, a typed `let`, `+ '_`). The other 20 were not run on base; three of them are the row's recorded neighbours: `need(t)` at `+ 'static` (E0521) and the widened return were admitted, `'b: 'a` implied by `&'a (dyn Tk7 + 'b)` was refused ("variance mismatch"). Fixtures: fail/dyn_object_lifetime_*_fail (6), pass/dyn_object_lifetime_admit (26 shapes rustc admits). New row: squeue `trait_path_call_dyn_self_refused` (`Tk7::lk(t)` over a `&dyn Tk7`; `&?Self` does not unify with a TraitObject, owner R5c).

Left to R5c: `TraitObject` as a pointer, `DYN_MUT_BORROW_BIT`, `OwningKind`; a `Box<dyn Tr>` reached through `&T` with `T = dyn Tr` still takes the borrow's region as its bound (the `'static` of a written `Box<dyn Tr>` is not carried through a type argument), which can refuse, never admit.

## R5c record

Step 1 (7dc7c2b11): `*const dyn Tr` / `*mut dyn Tr` are `Ptr` of `dyn Tr`; `RAW_FAT_BIT` deleted. Step 2: `&dyn Tr` / `&mut dyn Tr` are `Ref` / `MutRef` of the object. The enumerator `TraitObject` keeps its number as `TraitObjectRetired`; `DYN_MUT_BORROW_BIT` and the borrow readers of `OwningKind` are gone. The `+ 'b` bound is the object's `lifetime()`, its default the reference's region; a `dyn` type argument is the object, so `Layout::for_value::<dyn Tr>(r)` binds as rustc does (squeue `layout_of_dyn_type_argument_refused` closed, the queue is empty).

Rules the new shape made explicit, each checked against rustc 1.98.1:
- `&mut (dyn Tr + 'o)` to `&mut (dyn Tr + 'a)` is the unsize coercion (`'o: 'a`): the bound is covariant through its own `&mut`, invariant under an outer `&mut`; the trait's lifetime arguments stay invariant (BIR walk_type, the synthesized autoref).
- A call's lifetime instantiation reads the bound and the trait's lifetimes of a `dyn` parameter, not its type arguments (they may name the object's own `for<'a>` binders).
- `&<literal>` at `&dyn Tr` is an unsizing: the object is no hint for the literal (the impl selects its type).
- `&mut w.h` over a `&mut dyn` / `&mut [T]` field is a loan of the field. BIR had lowered it as the field itself (a move) whenever the two reference kinds matched; the slice half was open since R5b.
- Calling a `&dyn FnMut` borrows the object mutably (E0596 behind `&`); `impl FnMut for &F` is for a sized `F: Fn`.
- Sema now refuses three region shapes over `&dyn` that only BIR refused before, with the struct analogue's message (imported region-object-lifetime-2/4, regions-trait-object-subtyping; a47_r8_rule3, objlt_local_dyn_into_*).

Fixtures: pass/layout_of_dyn_type_argument, pass/dyn_mut_ref_bound_shortens_and_fat_field_reborrow (base refuses it), fail/dyn_bound_invariant_under_outer_mut_refused, fail/dyn_fnmut_call_through_shared_ref_refused. Batteries: logos_27 smoke/refuse/full 315/81/2315 agree, logos_31 and logos_28 rcv_full match their ledgers. **Lint** owning 33 → 7, fat_kind 428 → 250, fat_ctor 41 → 28, fat_bits 10 → 3, box_pred 5 → 4, per_class 18 → 13; total 597 → 367. ABI preserved.

## R5a detail

Map of `Kind::DstRef` (an agent's read of src/compiler and include/logos/compiler): about 180 sites in 20 files — width/ABI 33, mut/raw/owning bits 13, the pointee struct's identity 22, minting 20, subtyping/unification 21, borrow checking and regions 45, metadata at codegen 9, other 17 (place projection, display, the type mirror, auto traits). Facts that shape the row:
- The owning `DstRef` is dead: nothing mints one since R2b. `owning_dst` / `dst_owning_kind` answer `Borrow` everywhere.
- Mono's two `DstRef` builders drop the reference region; sema's keep it.
- A `#[self_describing]` `&D` is 16 bytes in `sema_abi_layout` / `mono_abi_layout` (by kind) and 8 in codegen (`ref_repr_of` → `ThinPtr`).
- About 15 method-dispatch sites rebuild `Struct<args>` from a `DstRef`'s own name and arguments, because the struct is not its pointee.
- Nothing derives the width of `Ref` / `MutRef` / `Ptr` from the pointee except `&mut` to a `#[zone_mut]` struct (`FatZoneMut`, 16 bytes).

Method: the enumerator `DstRef` keeps its number (the type mirror stores kinds) under a retired name, so the C++ compiler lists every reader. `&D`, `&mut D`, `*const D`, `*mut D` are `Ref` / `MutRef` / `Ptr` (`mut_ptr` for `*mut`) of the struct instance `D<args>`, its region the pointer's. One engine query per engine, `dst_ptr_(t)`: a pointer whose pointee is a struct with `pointee_meta != Thin` (a raw pointer to a `#[self_describing]` struct stays a plain thin pointer). Width: `Len` / `VTable` → the 16-byte pair, `#[self_describing]` → 8 in every engine (codegen's answer; the by-kind 16 of sema and mono was never stored, there is no such field in the corpus). Each reader is rewritten to ask the pointer's kind for mut / raw / region and `pointee()` for the struct; a `DstRef` branch that sat after a `Ref` branch moves before it. The method-dispatch rebuilds of `Struct<args>` are deleted: the pointee is the struct. Mono substitutes the pointee and mints nothing.

Outcome. Compiler +612 −869. `fat_kind_lint`: owning 95 → 77, fat_kind 799 → 665, fat_ctor 83 → 67, fat_bits 152 → 111. `logos_31` closes 28 rows (the `sdyn_*` / `sslice_*` `poke` / `usert` cells: an `impl Tr for S<dyn Tr>` method's `&mut self` is now the receiver's own type). The ABI breaks: the mangling `dstref_` / `dstmutref_` is `ref_` / `refmut_` (0.190). Found and fixed on the way, each with a fixture against rustc 1.98.1:
- `Rc<T>`, `Arc<T>` and both `Weak<T>` were invariant in `T`: their `inner` was `*mut XInner<T>`. Rust's is `NonNull` (covariant). They now hold `*const`, as `Box` and `Vec` do, and write through `as *mut`. The `DstRef` field had hidden this for `T = dyn Tr` only (8 closure-return cells of `logos_27` went red without it).
- `(*p).f` in a generic body whose `p` an instance makes a pointer to a custom DST: mono's re-lowering missed the `Deref` receiver and read the fat pair as a thin struct.
- The borrow checker relates `&'r S<X>` unsized to `&'r S<dyn Tr + 'o>` as it does `&'r X` to `&'r (dyn Tr + 'o)`: the borrow stays the borrow, what `X` holds goes behind `'o`.
- A raw pointer to a custom DST carries no regions of its pointee, as `*mut dyn Tr` does. The four Ptr arms of the borrow checker share one predicate, `bir_raw_unsized_pointee`.

`&S<dyn Tr>` has two regions now (the borrow and the object bound) where the `DstRef` had one, and each site that related origin lists all-to-all tied the borrow to the object's default `'static`. Each was a defect at HEAD too, reproducible with `Box<dyn Tr>`. All are fixed:
- A closure capture's inferred region that the body hands to a `'static` one is a requirement the parent checks (`TyReq` with `kStaticTv`), as rustc propagates `'1: 'static`. `|| rdb(&q)` over `q: Box<dyn Tr>` was refused.
- A closure call's result takes each capture region only into the result positions the body reaches (`ClosureRetPos`, location-insensitive over the body's subset edges). An `FnOnce` literal call goes through the same receiver arm. `|| -> &Box<dyn Tr> { wq }` made the borrow of `wd` outlive `'static`.
- An inferred region of a closure's result may flow back into a capture or the result (`&mut` invariance, `'d: 'r`): it is the parent's.
- `(*r)[i]` of a slice reference keeps its origins exact.
- An out-parameter's `'static` slot takes no written `'a`.
- The flow summary: `p = o` (or `let q = o`) rebinding a `&mut` local to places does not deposit `o`'s loans into `p`'s earlier referent, and a parameter's out channel reads its own slot.
- A pattern binding's `ref` depth counts a reference to a custom DST as the value (`Some(x)` of `Option<&&S<dyn Tr>>` bound the payload's address).
- A closure that stores into a narrowly captured reference or raw-pointer field (`h.f = &s2`) holds a `&mut` to the field. It held a copy, and the store was lost: a miscompile at HEAD.

Budget: compiler +350 −550. Gate: the full list, logos_27, logos_31 ×3, `a52_*`; valgrind on the `a52_*` runs. fat_kind_lint: `fat_kind`, `fat_ctor`, `fat_bits` fall by the DstRef readers.

## Gate and deletions

- `logos_31_box_exhaustive_{smoke,full,refuse}` (tests/box_exhaustive): T × op × context × wrap, rustc 1.98.1 as oracle, stdout plus exit code, three-direction ledger drift (NEW, CLOSED, CHANGED, ORPHAN), digest per tier, canary. Run ×3 at every merge, as logos_27–30.
- `logos_00_fat_kind_lint` (tests/logos/fat_kind_lint.py): code lines in src/compiler and include/logos/compiler that ask a per-pointer-kind property (owning bits, the fat kinds and their aliases, their constructors, the raw/mutable bits, private Box predicates, the str split, the DST predicates, the per-class copies), per property against a pin. A rise is red; a row lowers its pins. R8: every pin 0.
- `logos_31` COERCE `wrap` axis (R4, R4p): the coercing type × target × site (§Amendment: `derive(CoercePointee)`).
- `logos_31` META (`meta_*`, R5m): the pointee axis × the `ptr_metadata` ops (§Amendment: `ptr_metadata`).
- Acceptance: the `logos_31` ledger is empty; every `fat_kind_lint` pin is 0; the merge tier green with logos_31 ×3.

## Open questions (resolved as rustc)

- Q1. `str`: its own pointee type (D1), `PartialEq for str` and `[u8]` separate impls; `&str` is not `&[u8]`.
- Q2. Box in a `const` / `static` initializer: refused (E0010 / E0015).
- Q3. `box` patterns: refused (unstable in rustc); `match *b` is the form.
- Q4. Moving out of `*b` at an unsized `T`: refused (E0161 / E0277); borrowing it is legal.
- Q5. Box's allocator parameter `A = Global`: not written; `Box<T, A>` is `allocator_api`, out of scope.
- Q6. `#[fundamental]` coherence for `Box<T>`: as rustc (a local trait may be implemented for `Box<LocalType>`).
- Q7. `Box<T> == Box<T>`, `<`, `Debug`, `Display`, `Clone`, `Default` for every pointee: rustc's impls (`T: ?Sized + PartialEq`, …; `Clone for Box<[T]>` needs `T: Clone`, `Box<str>: Clone`, `Box<dyn Tr>` is not Clone); R7.
- Q8. Printing: a type prints as written (`Box<[i64]>`, `Box<dyn Tr>`), never in a collapsed form (rustc's `Display` of `Ty`).

## Out of scope

- Unsized locals and unsized fn parameters (unstable in rustc).
- `DispatchFromDyn` / `CoerceUnsized` by a user impl (unstable; #68015); a user smart pointer gets them only through `#[derive_coerce_pointee]` (D8).
- `Box<T, A>` with a user allocator (Q5).
