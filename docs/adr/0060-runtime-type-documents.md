# ADR 0060. Runtime type documents: `<type:T>` carries the type's structure

Status: ACCEPTED (User: «Принимаю ADR 0060»; U1 as recommended, (b)). Proposed (main). Direction set by User: run-time code that needs a type's facts names the real type and the compiler supplies its document («Первый путь, расширяй литерал, отдельный ADR 0060»); the mechanism is RTTI over Writ («Writ для этого предоставляет всё сразу из коробки»), not string comparison of type spellings.

## Problem

Canon's spec/mir/lir analysis runs at compile time (metaprogram: `container_item`, `deem_bind`) and also at program run time. It reads column types as TEXT. At compile time ADR 0059 gives metaprograms `TypeH`; at run time there is no type value, so ADR 0059 R4's acceptance ("zero `str_eq(ty, "<prim>")` in `stdlib/lcm/canon`") cannot hold while the run-time path reads text.

Run-time entry points (deem census, `stdlib/lcm/canon/**`, pub fns taking `spec: &str`):
- `container_facts(name, spec) -> Writ` (spec.logos): the root; every downstream stage (`canon_verdicts`, `hir_derive`, `lir_of`, `lir_*`, `lir_kernel_spec`) reads the facts document, but the column types in it are text copied from `spec`, read by `key_cmp_of`, `codec_key_type`, `ty_*`.
- `mir_of(name, spec, codec, &verdicts) -> Writ` (mir.logos): parses `spec` a second time (`mir_build`).
- 13 run-time fixtures write the spec as a hand-made string literal (`canon_mir_families`, `canon_sequence_rules`, `canon_verdicts_basic`, `canon_tree_label_rules`, `canon_tuple_key_rules`, `canon_lir_runtime_schema`, `canon_container_facts`, `canon_lir_layouts`, `canon_hir_rules`, `canon_tree_rules`, `canon_noncanonical_col_refused`, `memoria_alg_kernel_diff`, `memoria_alg_kernel_family`). A literal has no type to take facts from.

Text is wrong in kind, not in detail: `type Gap = u64` reaches a predicate as `Gap` (the `(Name, Off)` E0277 of ADR 0059 R4b), and a canonical spelling (`is_canonical_col_ty`, R4b interim) only moves the problem to every producer of text.

The language already has the seed. A `<type:T>` inside a Writ literal (`@{.. "symbol": <type:u8> ..}`, `WRIT_TYPE_LIT` → `lir::WVType` → a `TinyObjectMap` of schema `type_hash::Type` = 107) embeds `{0: kind, 1: uid, 2: name}` in the program image. It carries no structure (no tuple elements, arguments, size), and for a bare name its `name` is the WRITTEN spelling (`<type:Gap>` names `Gap`).

## Precedent

- Zig: `@typeInfo(T)` returns `std.builtin.Type`, an ordinary value; a comptime-known one is usable at run time.
- C++26 P2996: `std::meta::info` is consteval-only; run-time code gets facts the program copied out at compile time (`define_static_array`, `define_static_string`).
- Rust has `TypeId` and `type_name` only, no structural run-time type information. This is Logos design, not a Rust parity claim.

## Decision

D1. **`<type:T>` lowers to the type's DOCUMENT.** The schema-107 map keeps keys 0–2 and gains structure:

| key | field | value |
|---|---|---|
| 0 | `kind` | `TYPE_KIND_*` (`reflected_kind`, the codes `TypeH::kind` answers) |
| 1 | `uid` | first 8 bytes of the type UID (as today) |
| 2 | `name` | the RESOLVED type in rustc display form, never the written alias; a nominal type by its qualified path as written code spells it in type position (`logos.lang.cmp.Reverse<i32>`), as Rust's `std::any::type_name`; `uid` stays the identity |
| 3 | `size` | bytes, sized types only |
| 4 | `align` | bytes, sized types only |
| 5 | `elems` | array of documents: tuple components; the element of an array or slice; the pointee of a reference or pointer |
| 6 | `args` | array of documents: a nominal type's generic arguments |
| 7 | `len` | an array's static length |

Struct fields and enum variants are not in v1 (no run-time consumer; U2).

A COLUMN's type is either a type document or a PARAMETER MARKER `{"param": i}`, an index into the spec's `generics`: a generic container is analysed per declaration, not per instantiation (5 of the 49 run-time spec literals and every generic declaration have such columns, `entry=key:K:1`). The rule is the same at both times.

`<type:..>` resolves with entry-column well-formedness EVERYWHERE, the one rule sema applies to container columns (shared, not copied): its own top-level tuple is a row whose components may be unsized (Canon's `(str, X)` keys), where written code refuses a non-last unsized component. A document makes no value, so no position test is needed (User, «Везде», amending U1(b), which keyed it to Writ key names and so to Canon's vocabulary). A row tuple's document carries no size. The `name` of `()` is `()` (rustc display form), not the internal `void`.

D2. **One vocabulary at both times.** The kind codes are `type_kind.logos`'s. A metaprogram turns a `TypeH` into the same document (`type_doc(h)`), so a facts document built at compile time (`container_item`) and one built at run time from `<type:T>` are STRUCTURALLY equal (`writ_eq`) for the same type; bytes may differ with emission order and sub-document sharing.

D3. **A static image, emitted once per type.** The documents are zero-copy Writ data in the program image (as all persisted metadata, no byte-stream codec); one document per distinct type in a compilation unit, sub-documents shared by reference. As landed by R1/R2: one per type within a LITERAL. A literal is a self-contained image (self-relative references only), so two literals cannot share a document; the per-unit table is R6's, and the literals' documents become the registry's there.

D4. **Canon reads documents, not text.** A column in the facts document carries its type document. The run-time API takes the spec as a Writ document whose column types are `<type:T>` (`@{ .. "entry": [{"name": "key", "type": <type:(String, i32)>}] .. }`), not a `spec: &str`. The 13 fixtures move to it. `spec/mir/lir` predicates read `kind` / `elems` / `args`; `is_canonical_col_ty`, the text predicates and the column-text copies are deleted. ADR 0059 R4's original acceptance is restored: zero `str_eq(ty, "<prim>")` in `stdlib/lcm/canon`. The resolved codec passed to `mir_of` is a type document too (`mir_of(name, spec, codec: WAny, verd)`), and Canon recognises a type it knows (`DView`, `OrdRow`, `F64Data`, …) by uid against a static `<type:..>` document, never by name (deem R3/R4): with D1's qualified names a bare-name test cannot hold.

D6. **RTTI beyond the literal** (User: «Тип по имени искать можно, но лучше это сделать специальной runtime библиотекой. Аналог typeid из C++ сделать тоже можно … У нас с Writ метаданные RTTI дешевые и быстрые»; R6/R7 accepted the same day). A type is looked up by name or uid through a run-time LIBRARY over the unit's registry of type documents, never through the compiler. A value reports its type the way C++ `typeid` does, through its vtable, and a Writ value through its tag. Memory cost is an optimisation question (which types get a document), not a reason against. Precedent: C++ `typeid` / `std::type_info`; Zig `@typeInfo` for the documents.

D7. **One type document, not three** (User, «Объединение принимаю»). Before R6 the language had three: `type_of::<T>()` (a `Type` struct built at mono time: kind, name, size, align, uid), `reflect::<T>()` (a Writ TypeInfo per type: name, pkg, fields, annotations, `reflection_emit`) and `<type:T>` (D1). They describe the same thing with different keys and different producers. R6 makes D1's document the only one; the other two are views of it.

D5. **The spec line goes with it.** The host's `container_spec_line` becomes the container declaration document of ADR 0059 R3, with type documents for columns; ADR 0059 R7 deletes the line.

## Rows

| Row | Owner | Scope | Budget | Acceptance |
|---|---|---|---|---|
| R1 | main | D1: `<type:T>` and `<type:CFG.path>` lower to the document; `name` from the resolved type; a stdlib view (`TypeDoc`: `kind()`, `name()`, `uid()`, `size()`, `align()`, `elem(i)`, `elem_count()`, `arg(i)`, `arg_count()`, `len()`) | +250 C++, +120 Logos | a fixture reads each field for a builtin, `str`, a tuple, an alias (`<type:Gap>` is `u64`), an array, a slice, a reference, a generic struct; values compared against the compile-time `TypeH` answers |
| R2 | main | D2/D3: `type_doc(h)` in metaprog; one document per type, sub-documents shared | +100 | a compile-time and a run-time document of the same type are `writ_eq`, a generic container's parameter markers included |
| R3 | deem | D4: facts document columns carry type documents or parameter markers; `container_facts` / `mir_of` take the Writ spec document; the 49 literals of the 13 fixtures move to `<type:T>`; delete `container_facts_in_program` (it exists to follow aliases; a document is resolved) | +300 −150 | the 13 fixtures' outputs unchanged (`type_str` spells a tuple `(a, b)` and a 1-tuple `(a,)`, as the R4b column text does) |
| R4 | deem | D4: spec/mir/lir/container_item predicates on documents (184 lines of text predicates, 55 call sites rewritten, 36 `str_eq(.., "<prim>")` sites of which 19 in `container_item`); delete the ADR 0059 R4b interim (`is_canonical_col_ty`, `spec_noncanonical_col`, the entry checks) | +150 −350 | zero `str_eq(ty, "<prim>")` in `stdlib/lcm/canon` (ADR 0059 R4 as accepted; not yet met in `container_item` either) |
| R5 | main | D5: the host emits the declaration document; ADR 0059 R7 | −300 | census: no `spec_line` producer or reader |
| R6 | main | D6/D3/D7: one type document per type per PROGRAM: a WeakODR global per type (as `reflect::<T>()`'s `__logos_reflect__<hash>` today, deduplicated by the linker), its address collected in a section; a run-time library `logos.lang.rtti` looks a type up (`type_by_name`, `type_by_uid`) and enumerates over that section. `<type:T>`, `type_of::<T>()` and `reflect::<T>()` answer that one document: `Type` becomes a view over it like `TypeDoc`; reflect's fields and annotations join the document (U2); `type_of`'s mono-time path gives `<type:T>` under a type parameter (U3); `reflection_emit` and the separate `Type` builder are deleted | +300 C++, +120 Logos, −150 | a fixture looks up 8 types by name and by uid and gets documents `writ_equal` to their `<type:T>`; `type_of::<T>()` and `reflect::<T>()` in a generic body give the same document for the same instance; an unknown name answers none; census: one producer of a type document |
| R7 | main | D6: `typeid` analog: `type_of_val(&dyn Tr) -> TypeDoc` through a vtable slot pointing at the registry document; for a Writ value, its tag's type | +150 C++, +40 Logos | a fixture over three impls of one trait gets three distinct documents through one `&dyn Tr`, each `writ_equal` to its `<type:T>`; the memory cost (one slot per vtable, one document per type used) is measured and recorded |

## Open questions

- U1. **Canon's `(str, X)` dialect.** Canon keys a tuple whose non-last component is `str` (15 files of user declarations, 3 of the 49 run-time literals); written code refuses `(str, X)`. Options: (a) run-time literals write `(String, i32)` and Canon maps `String` components to its unsized storage; (b) `<type:..>` in an entry-column position admits entry-column well-formedness (D1). Recommendation (b): (a) breaks D2 (sema already admits `(str, X)` in an entry column, so the compile-time document says `str` where the run-time one would say `String`), changes R3's outputs, and its mapping is a `"String"` name test of the kind R4 deletes.
- U2. Struct fields and enum variants in the document (for `derive_*` at run time, Deem dynamic sources of ADR 0016 M4): add when a consumer exists.
- U3/U2 are answered by R6 (D7): `type_of`'s mono-time path, and reflect's fields/annotations.
- U4. R7's document set: a document for every vtable, or only for types `type_of_val` can reach. An optimisation, decided by R7's measurement.
- U3. Generic `<type:T>` under a type parameter: today refused unless `T` is the enclosing const's parameter (B-ca-06); a per-instantiation document follows the parametric WritStatic work and is out of v1.
