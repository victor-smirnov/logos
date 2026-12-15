# ADR 0059. Metaprog type bridge: metaprograms see the program's types, not their spellings

Status: ACCEPTED (User). PROPOSED (deem, v3: rationales reframed on C++26 P2996 / Zig comptime per User), compiler-side review: main, folded in (handles as intern indices, PARAM kind, raw visibility, `type_of_node` on type nodes only, `#ty` as tokens, `has_impl` folded into `has_trait`, budgets, census row); for User. User: «метапрограммы имеют доступ ко всей информации о программе, включая типы; если не имеют — это недоработка»; (a)+(b) approved, high priority. Split agreed with main: compiler rows are main's, stdlib migration rows are deem's. The ABI may break: a minor bump, with `abi/logos.abi` regenerated in the implementing row's commit.

## Problem

A metaprogram (hook, derive, metaclass factory, token macro) reaches the program through three channels. None joins the item it works on to a resolved type. Audit at deem 73445eaae (four read-only passes plus runs):

1. **The AST view (`OView`)**: the raw parse tree of the triggering module only. Name resolution writes `RES` into a copy of each node in its own document (`hir_lower.cpp`), so resolved paths never reach a hook. The target arrives as a `u32` offset.
2. **Host queries keyed by a name string** (`main.cpp` `note_metaprog_impl_facts`, filled from the lowered program after full sema, every round): `field_type`, `struct_field_count/name`, `type_decl_kind`, `type_alias_target`, `value_known/type`, `has_impl`. They answer **spellings** (`type_str`, with `&str`/`&'static str` rewritten to `str`). Keys are `pkg::Name` or bare `Name`; aliases are keyed bare only (`pkg.Ix` misses); `Foo<i64>` is no key; a miss answers `""`/`0`/`false`, indistinguishable from "no". `has_impl` excludes blanket and negative impls and matches a generic impl by "the parameter has bounds", not by their content, so it disagrees with `has_trait`.
3. **Consteval reflection over `Type`** (`field_types_of`, `variant_*_of`, `has_trait`, `sizeof`, `type_apply`, …, folded in `mono_clone.cpp`): precise, but only for a type spelled as `::<T>` in the metaprogram's own source. Nothing produces a `Type` for the target or for a name.

So every consumer re-derives types from text:

| Layer | Text channel / re-derivation | Size (deem 73445eaae) |
|---|---|---|
| Canon | sema serializes the declaration as a spec line `entry=name:ty:is_param|generics=…|backing=…`; Canon parses it twice (`spec.logos`, `mir.logos` column loop); tuples split by bracket counting (`cf_next_comma`, `ty_tuple_comp`); float/str found as whole words in the spelling; three hand copies of the integer list (`ty_fixed_width`/`ty_integer`, `sum_key`, `key_cmp_of`) | 92 `str_eq(ty, "<prim>")`, 50 `parse_expr`, 51 `parse_type` |
| Deem/WQL | `native_source_spec` (sema) flattens typed facts into `reg=mat!flags%ret@mod:param(cols){ops}^col?col;`, read back by four parsers (`plan_walker` `register_native_rels`, `dl_export` `dx_natives`, `wql.logos` `dml_natspec_*`, `params.logos` `natspec_col_ty_end`); `reflect.logos` keeps its own module-local alias/declaration resolver beside the host's; `Option<…>`/`Vec<…>` recognised by prefix; UDAs by `_init/_step/_fin` names, argument types unchecked | 118 spelling compares, 235 `parse_expr`, 121 `parse_type`, natspec in 10 files |
| derives | `derive_shape` keeps payload counts, not types (`derive_row_key` decodes tuple-variant fields into untyped lets); `derive_graph_source` dispatches on the head of the field type's spelling; `meta.logos`/`ast.logos` hand-copy the type-kind numbering (`is_integer` misses `usize`/`isize`/`char`) | — |

Defects this produced, each verified:
- `type Id = i64; container S { kind ordered_map; entry { key: Id, … } }` was refused (`key_order`): `ty_named` took `Id` for a user type without `RowKey`. Fixed in stdlib by the defect row below (deem, `ty_unaliased`), over today's bare-name alias key.
- A private alias or private user type as a key yields ~100 "is private to package" errors from Canon's emitted code instead of one diagnostic: emission re-spells the type in another package.
- `__variant_payload_types_flat_of__` substitutes payload types with the caller's map, not the enum's own arguments (main, defect c1).

## Reference models

Rust is not the model for the bridge: a proc macro sees tokens only, with no types, no compile-time reflection and no metaclasses. The models, cited per decision below:
- **C++26 static reflection (P2996).** `std::meta::info` is an opaque handle to a program entity; `type_of`, `members_of`, `size_of`, `is_public`, … are queries on it; `[: r :]` splices a reflection back into code. `TypeH`, the D1 queries and `#ty` take this shape.
- **Zig `@typeInfo` / comptime.** A type is a value with a structural description (`.Struct.fields`, `.Int.signedness`, …) navigated by ordinary code. D1's structural queries (fields, variants, tuple elements, signedness) take this shape.
- **Rust `quote!`.** The precedent for quote repetition `#( … )*`, and, for D5a only, for where generated items are placed and how their privacy is checked.
- **No precedent (Logos design).** D3's structured container declarations, `source_rels`, `fn_sig` / `const_value` as the channel from sema to a metaclass, and the hook-target model (`target_type()` of the item a hook is attached to) have no counterpart elsewhere: they serve Canon and Deem, which are Logos's own layers.

## Decision

D1. **A type handle** (model: P2996 `std::meta::info`; Zig `@typeInfo` for the structural queries). A runtime value `TypeH`: a dense index into a host-side, append-only intern table of `TypeRef`s, one table for the whole compile, kept across dispatch rounds. Equality of handles is equality of types, exactly; nothing collides. A handle is valid only within one compile; anything persisted uses `stable_id(h)` (today's `type_uid`). Queries on a handle, all host calls valid in any hook:
- `kind` (the compiler's `Kind` plus `PARAM`, exported as constants generated from `sema.hpp`, not hand-copied), `size`, `align`, `is_signed`, `is_integer`, `is_float`, `is_unsized`;
- `tuple_elems`, `array_elem/len`, `ref_pointee/mut`, `generic_head` + `args`;
- `fields` (name, `TypeH`, visibility) of a struct instance, substituted with the instance's arguments (on the generic declaration: in terms of its PARAM handles); `variants` (name, discriminant, payload `TypeH`s, field names) likewise. Visibility is raw (`pub`, `pub(crate)`, `pub(in path)`, private), never pre-filtered; `visible_from(h_field, scope_node)` answers by the ADR 0054 rule;
- `alias_target` is never needed: a handle is already through every alias;
- `decl_path` (the declaring package and name) and `spelling` (the diagnostic text);
- `has_trait(h, trait_path)` with the same candidate set as method dispatch and consteval `has_trait` (blanket, negative and where-clause impls included), answered in the parameter environment of the hook's target item (its bounds and where-clauses), as the compiler's own trait solver answers inside that item. P2996 has no analogue: a C++ template parameter is checked only at instantiation, while a Logos bound holds inside the item.

D1a. **Parameters** (Logos design: P2996 reflects a template only through its instantiations, Zig has no bounded parameters). `target_type()` of `struct S<T: Ord>` is `S<T>` with `T` a PARAM handle: owner item, index, bounds. On a PARAM or a type depending on one, `size`/`align` are a loud error, never 0; so they are on an unsized type. `has_trait(T, Ord)` is true there through the bound (D1).

D2. **Where handles come from** (P2996 `^^T` reflects a named entity, as `type_named` does; `target_type()` and `type_of_node` are the hook-target model, Logos design).
- `target_type()` in a hook on a type item: the item's own type (generic parameters as parameter handles).
- `type_of_node(node)`: the resolved type of a TYPE node in the hook's AST (a path type, tuple, reference, array or generic argument: a field type, a metacall's type argument, a container column), resolved in that node's module scope through imports, aliases and generics — the `RES` sema already computed. The host maps an `OView` node to its HIR copy by (document, node offset), filled where `hir_lower` copies the node. Any other node kind is a loud error (D6: no expression types).
- `type_named(path, scope_node)`: a path resolved by Logos name resolution at `scope_node` (imports, aliases, visibility as ADR 0054). A failure is a compile error at the hook's location (D4), never a null handle.
- Navigation from another handle (D1).

D3. **Structured declarations replace text channels** (Logos design, no precedent elsewhere).
- A container declaration reaches its metaclass as a Writ document whose column types are `TypeH`, not the spec line; `backing` is not carried: `for <type>` is retired.
- `source_rels(h)`: the facts `native_source_spec` computes today (relations, materialiser fn, `(name, TypeH)` columns, unique columns, order column, ops, iterator/batch/ordered flags), as a document, replacing natspec.
- `fn_sig(path)`: parameter and return `TypeH`s, generic parameters with their bounds and where-clauses, for local and imported fns and methods.
- `const_value(path)`: the evaluated value of a scalar or `&str` const.

D4. **Unresolved is loud, and one question has one candidate set.** Every name-keyed query (today's included, main defect c3) errors at the hook's location on an unknown or ambiguous name. "No" (not an alias, no impl) and "unknown name" are different answers. `has_impl` is deleted in favour of `has_trait` on a handle; during migration it is a thin wrapper over it (c2 makes them agree first; R1a removes the duplicate).

D5. **A handle splices into a quote, as tokens** (model: P2996's splice `[: r :]`; quote repetition `#( … )*` as Rust `quote!`). Where we differ from P2996: `#ty` emits absolute-path tokens rather than a reflection splice, so quotes stay serializable (`--emit-module`). `quote_item!`/`quote_expr!` take a `TypeH` antiquote (`#ty`) that emits the type as tokens: a fully qualified absolute path rooted at its declaring package (a `$crate`-like root), arguments spliced recursively. It never emits an opaque `TypeRef`: quotes stay token-based and serializable (`--emit-module`, AST refs by ResourceID), and the tokens re-resolve to exactly the handle's type. Emission then needs no `parse_type` of a spelling, no `qualify_user_types`, and no `<type:…>` workaround for paths and unsized types. Literal antiquotes for integers and bools come with it, retiring `parse_expr("<n>u32")`.

D5a. **Generated items belong to the call site.** They are emitted into the package of the declaration being expanded and privacy-checked there normally. The primary reason is the ADR 0054 visibility model: any exemption for generated code would be a hole in it. Supporting evidence: Rust places a proc macro's output in the user's crate and checks its privacy there. Code that must live in Canon's own package is generic over the key type instead of spelling it — the library emits generic code, the user's package instantiates it. A private key type then works by construction.

D6. **Scope.** Typed bodies (the type of an expression or a local) are out of scope; Deem's EL typer stays. Hooks still see the triggering module's syntax through `OView`; D2 covers what they need from other modules.

## Rows

| Row | Owner | Content | Budget | Acceptance |
|---|---|---|---|---|
| R0 | deem | this text; battery `mp_bridge_*`: one fixture per defect class above (alias key, tuple-of-alias key, imported alias, private key type, generic instance field types, enum payload types, blanket-impl `has_trait`, PARAM `has_trait`/`size`, unknown-name query), expectations written by hand before the run | +350 (fixtures) | battery measured on main and recorded here |
| c1–c3 | main | defects against today's API, before R1 (agreed) | +120 −40 | own fixtures |
| R1a | main | `TypeH` + intern table + D1/D1a queries + `target_type` + `type_named` + generated kind constants; ABI bump | +450 −60 | battery rows for D1/D2 pass; `meta.logos`/`ast.logos` kind copies deleted; `has_impl` a wrapper over `has_trait` |
| R1b | main | `type_of_node` (D2) | +150 | a hook types a field node whose type is an imported alias and a generic instance |
| R1c | main | D2 through sema (route A): the round's checker outlives `sema_lower` as a `SemaResolver`; `type_named` parses its text with the parser and resolves it at `scope_node` as written code there (imports, renames, prelude, privacy, E0659, generic alias instances; scope 0 the root scope, pub paths only); the target's parameters over its subtree; a top-level tuple a row (R3a Class A); `has_impl`/`has_trait` trait paths through it; `mp_named_`/`mp_spelled_` deleted. A `pkg::Name` key is written `pkg.Name` at the call site (`type_path`); a natspec column type an `@` package declares and the consumer does not import is written as its path (`logos.gen.HsValue`), and the circuit's state types (`HashMap`, `BTreeMap`, `ZSet`, `Arrangement`) are spelled as paths. The legacy name-keyed queries (`field_type_name`, `struct_field_count`, …) stay on the host tables: wql asks them with spellings of the emitted code's scope (`ElError`), not the hook module's | +150 (stop +250) | squeue rows `metaprog_type_named_generic_alias_instance_refused` (pass) and `metaprog_type_named_ignores_privacy` (fail) close; census of every program vs the base names each diff |
| R2 | main | D5 `#ty` + literal antiquotes | +200 −40 | a fixture splices a tuple-of-alias key and an unsized tuple key |
| R3 | main | D3 `source_rels`, container declaration document, `fn_sig`, `const_value` | +500 | natspec and spec line still emitted beside (one release), equal on the corpus |
| R4 | deem | Canon onto handles: `spec.logos`/`mir.logos` column parsing, integer tables, whole-word scans, `codec_admits`, `alphabet` from an enum's variant count; D5a emission into the user's package (generic where it stays in Canon) | +400 −700 | zero `str_eq(ty, "<prim>")` in `stdlib/lcm/canon`; a private key type works |
| R5 | deem | Deem onto `source_rels` and handles: the four natspec parsers, `reflect.logos` resolver, `Option<`/`Vec<` prefixes, UDA by `fn_sig` | +400 −1000 | natspec parsers deleted; spelling-compare census of `stdlib/mem/wql` reduced to the EL lattice's measured rows |
| R6 | deem | derives onto handles: `derive_shape` carries field/payload `TypeH`; `derive_row_key` typed lets; `derive_graph_source` dispatch by kind; `derive_hash` by discriminant | +200 −150 | `memoria_derive_row_key` and graph-source fixtures with alias and generic fields |
| R7 | main | delete the spec line, natspec emitters and `has_impl` | −600 | census |
| G | deem | gate: a census that metaprog stdlib (`stdlib/lcm`, `stdlib/mem/wql`, `metaprog/`) holds no `parse_type`/`parse_expr` of a spelling built from a host answer, pinned and falling monotonically (as `fat_kind_lint`) — the "class closed" check for R4–R6 | +120 | lands with R0 at today's count; each of R4–R6 lowers the pin |

## Open questions

- U1 (closed by D1): handles are intern indices, exact within a compile; `stable_id` for persistence.
- U2 (closed by D5a): emit into the user's package; no privacy exemption (ADR 0054).
- U3. DML picks its semantics by column name (`key`, `pos`, `child`, `label`). With D3 the choice can come from the declaration (unique key, order column, labelled tree) instead; deem to propose in R5.
- U4. D5a moves Canon's generated items into the user's package. Which of today's per-container items must stay in Canon's package (shared runtime, registry), and so become generic over the key type, is measured in R4 before its code.

## R0 record

Battery written by hand against the R1a surface before any run (deem, `/home/logos/sandbox/mpaudit/r0/README.md`), landing with R1a as its acceptance:

| fixture | clause | baseline deem 49232bd6c (`logosc 0.146.0-preview+deem-g49232bd6`) | R1a (main's run, as reported) |
|---|---|---|---|
| pass/mp_bridge_alias_handles | D1/D2 | no compile (no API) | pass |
| pass/mp_bridge_generic_fields | D1 | no compile | pass |
| pass/mp_bridge_enum_payloads | D1, c1 class | no compile | pass |
| pass/mp_bridge_has_trait_candidates | D1/D4 | ICE in the metaprog round (a handler's callee calling an undeclared fn: "deferred to a trap", then `cf.cond_br` over i32); main fixes the class | pass |
| pass/mp_bridge_target_param | D1a/D2 | no compile | pass |
| fail/mp_bridge_unknown_name_fail | D4 | no compile | pass |
| fail/mp_bridge_param_size_fail | D1a | no compile | pass |
| fail/mp_bridge_unsized_size_fail | D1a | no compile | pass |
| fail/mp_bridge_generic_alias_fail | D4 | no compile | pass |

9/9 on R1a with no expectation touched (main). R1a also turned two WQL claims that asserted a wrong refusal into admits (wql_join_order_key_fidelity_e2e claim 6, wql_key_spelling_e2e claim 5: a key `Wrap<i64>`/`El<i64>` over `type W<T> = T` is i64) and closed squeue wql_generic_alias_column_as_int on its own run.

Outside R1a: squeue `canon_private_alias_key_refused` (a private alias as a Canon key, 99 × "is private to package"), closed by R4 (D5a). Row G: `logos_00_mp_spelling_parse_census`, pinned at 578 on deem a6d599384.
