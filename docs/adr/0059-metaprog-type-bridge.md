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
- `has_trait_args(h, trait_path, &[TypeH])` (accepted by User, requested by deem for U3): the full bound `h: Tr<A..>`, the same solver call with the trait's arguments; `has_trait` holds for an impl at any arguments. Every type parameter of the trait takes an argument (a differing count is an error, an omitted one never reads as "any"); a derive pending in the round names no arguments and is an error, not a guess.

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

D5 as landed, `quote_type!` (deem,, R4 T3). A `TypeH` is lifetime-erased, so a template that needs either `&'k str` (the key as the template's borrowed form) or a handle by value cannot hold both in one `#h`. `quote_type! { T }` is the type-position twin of `quote_expr!` / `quote_block!`: the same QUOTE_EXPR lowering and the same `ExprBlob`, spliced as `#(t)` at a type position, with antiquotes inside (`quote_type! { #kh }`). It needs no node code. It is not `quote_ty!`, which yields a runtime `Type` value (reflection). Fixtures: `pass/quote_type_fragment` (both forms through one variable, told apart by size), `fail/quote_type_not_a_type_fail`. Fragment kind (deem,, closes squeue `quote_type_fragment_in_expr_position_admitted`): the top byte of an `ExprBlob`'s `[u64 size]` prefix holds its kind. The values are 1 for an expression (`parse_expr`, `parse_block`, `quote_expr!`, `quote_block!`) and 2 for a type (`parse_type`, `quote_type!`, OP 2 on its QUOTE_EXPR). The producer sets it: `logos_parse_as` by rule, the static quote through `EWritLit::frag`, and `logos_quote_expr_subst` from the template wrapper's OP. Every prefix reader masks it, and the blob and cursor packers keep the prefix. The `quote_item!` and `quote_expr!` splices refuse a type fragment at a `VAR_REF` and an expression fragment at a `TYPE_REF`. Untagged blobs (type params, params, `wstatic`, raw, metacall arguments) are not checked. Fixtures: `fail/quote_fragment_type_in_expr_position_fail`, `fail/quote_fragment_type_in_quote_expr_fail`, `fail/quote_fragment_type_in_expr_cursor_fail`, `fail/quote_fragment_expr_in_type_position_fail`, and the ADMIT twin `pass/quote_fragment_kind_admits`.

D5 as landed, tuple index (deem,, gap (b)). `x.#i` with an unsigned integer value is a tuple index, as Rust's `syn::Index` (a `usize`): the substitution turns the `FIELD_READ` into a `TUPLE_INDEX` with the decimal text, through `quote_item!`, `quote_expr!` and a spliced receiver `#(r).#i`. A signed integer, `bool` or string there is refused ("a field selector takes an Ident or an unsigned integer"). An `Ident` still names a field; `Ident::new("1")` is no index (it reads as a field named `1`). Fixtures: `pass/quote_tuple_index_antiquote` (elements of distinct values and types, so a wrong index reads back another number), `fail/quote_tuple_index_signed_item_fail`, `fail/quote_tuple_index_signed_expr_fail`. Canon's rowkey statistic accessor uses it (`self.key_at(i).#ix`).

D5 as landed, Writ literals in a quote (deem,, X1b; gaps (d) and (e)). Six Canon CFG documents are still `parse_wstatic` of built text (emit_cfg_doc ×5, emit_cfg_doc_multimap). A quoted Writ literal already takes a `&str`/`String` value (`"encoding": #enc`) and a type (`<type:#h>`). It lacks two things. (d) A repeated element: `[ #(#xs),* ]` inside `@{…}` is a syntax error today, and the multimap needs one map per column. (e) An optional entry: `"statistics"`, `"home"`, `"writ"` and `"label"` are present or absent. T4 enumerated the shapes as separate templates, and the map arm alone has 12 combinations. Decision: the quote idiom of Rust's `quote!`. A Writ array element and a Writ map entry accept a repetition group `#( … ),*` inside a quote. The existing REPEAT_GROUP array expansion does the work, and a `Vec<&str>`/`Vec<String>` cursor splices as Writ strings. An optional entry is a repetition over a 0/1-length cursor (`#( "home": #home ),*`), as `quote!` spells an `Option` (`#(#opt)*`); no syntax of its own. An `Ident` (scalar or cursor) at a Writ value is the Writ string of its text, as `##name` is a string label, so a cursor of names needs no new cursor class. Outside a quote the parser refuses the repetition. Fixtures: `pass/quote_writ_repeat_and_optional` (columns by two lockstep cursors, an escaped quote in a name, an optional entry present and absent, the quote_expr! path; each equal to its hand-written literal and not to a reordered one), `fail/quote_writ_repeat_outside_quote_fail`. Rejected: building the document as a Writ value in the metafn and splicing it whole. That would be a second producer, and it would need a Writ-value-to-literal converter plus a type-literal slot that metafn Writ values do not carry.

D5a. **Generated items belong to the call site.** They are emitted into the package of the declaration being expanded and privacy-checked there normally. The primary reason is the ADR 0054 visibility model: any exemption for generated code would be a hole in it. Supporting evidence: Rust places a proc macro's output in the user's crate and checks its privacy there. Code that must live in Canon's own package is generic over the key type instead of spelling it — the library emits generic code, the user's package instantiates it. A private key type then works by construction.

D6. **Scope.** Typed bodies (the type of an expression or a local) are out of scope; Deem's EL typer stays. Hooks still see the triggering module's syntax through `OView`; D2 covers what they need from other modules.

## Rows

| Row | Owner | Content | Budget | Acceptance |
|---|---|---|---|---|
| R0 | deem | DONE (d86861ff2, R0 record): this text; battery `mp_bridge_*`: one fixture per defect class above (alias key, tuple-of-alias key, imported alias, private key type, generic instance field types, enum payload types, blanket-impl `has_trait`, PARAM `has_trait`/`size`, unknown-name query), expectations written by hand before the run | +350 (fixtures) | battery measured on main and recorded here |
| c1–c3 | main | defects against today's API, before R1 (agreed) | +120 −40 | own fixtures |
| R1a | main | `TypeH` + intern table + D1/D1a queries + `target_type` + `type_named` + generated kind constants; ABI bump | +450 −60 | battery rows for D1/D2 pass; `meta.logos`/`ast.logos` kind copies deleted; `has_impl` a wrapper over `has_trait` |
| R1b | main | `type_of_node` (D2) | +150 | a hook types a field node whose type is an imported alias and a generic instance |
| R1c | main | D2 through sema (route A): the round's checker outlives `sema_lower` as a `SemaResolver`; `type_named` parses its text with the parser and resolves it at `scope_node` as written code there (imports, renames, prelude, privacy, E0659, generic alias instances; scope 0 the root scope, pub paths only); the target's parameters over its subtree; a top-level tuple a row (R3a Class A); `has_impl`/`has_trait` trait paths through it; `mp_named_`/`mp_spelled_` deleted. A `pkg::Name` key is written `pkg.Name` at the call site (`type_path`); a natspec column type an `@` package declares and the consumer does not import is written as its path (`logos.gen.HsValue`), and the circuit's state types (`HashMap`, `BTreeMap`, `ZSet`, `Arrangement`) are spelled as paths. The legacy name-keyed queries (`field_type_name`, `struct_field_count`, …) stay on the host tables: wql asks them with spellings of the emitted code's scope (`ElError`), not the hook module's | +150 (stop +250) | squeue rows `metaprog_type_named_generic_alias_instance_refused` (pass) and `metaprog_type_named_ignores_privacy` (fail) close; census of every program vs the base names each diff |
| R2 | main | D5 `#ty` + literal antiquotes | +200 −40 | a fixture splices a tuple-of-alias key and an unsized tuple key |
| R3 | main | D3 `source_rels`, container declaration document, `fn_sig`, `const_value` | +500 | natspec and spec line still emitted beside (one release), equal on the corpus |
| R4 | deem | DONE (R4b, T1–T6 through 6dd017b92; acceptance re-measured: no `str_eq(ty, "<prim>")` in `stdlib/lcm/canon`, the one `"str"` compare is the CFG tag of an unsized column): Canon onto handles: `spec.logos`/`mir.logos` column parsing, integer tables, whole-word scans, `codec_admits`, `alphabet` from an enum's variant count; D5a emission into the user's package (generic where it stays in Canon) | +400 −700 | zero `str_eq(ty, "<prim>")` in `stdlib/lcm/canon`; a private key type works |
| R5 | deem | DONE (S1–S9, R5 record): Deem onto `source_rels` and handles: the four natspec parsers, `reflect.logos` resolver, `Option<`/`Vec<` prefixes, UDA by `fn_sig` | +400 −1000 | natspec parsers deleted; spelling-compare census of `stdlib/mem/wql` reduced to the EL lattice's measured rows |
| R6 | deem | DONE (9e698b4c6, 5e519b517, 87ede2b6a, a7c03d390): derives onto handles: `derive_shape` carries field/payload `TypeH`; `derive_row_key` typed lets; `derive_graph_source` dispatch by kind; `derive_hash` by discriminant | +200 −150 | `memoria_derive_row_key` and graph-source fixtures with alias and generic fields |
| R7 | main | delete the spec line, natspec emitters and `has_impl` | −600 | census |
| U3 | deem | DONE (4d8368f67, bed7211fe): a DML statement's write semantics are the DML trait the target implements (`DmlMap` keyed, `DmlBag` multimap, `DmlSeq` positional, `DmlTree<()>` tree, `DmlTree<L>` labelled tree), asked with `has_trait` (the tree's label by `has_trait_args`) on the target's `param_uids` handle; the role columns come from the source's declarations (`unique` names a map's key, `order` a position or node, the other column the value, a labelled tree's last column its label); none or several DML traits is a refusal at the statement. Deleted: the `uniq ∋ "key"`, `ord == "pos"` / `"child"`, column `label` tests and the literal role names in `core_desugar_dml` | +40 −20 | `deem_dml_unique_not_key`, `deem_dml_positional_not_pos` (a type error in the generated code before), `deem_dml_not_a_target_fail`; Canon's DML fixtures unchanged |
| X4 | deem | DONE (X4a/X4b; accepted by User the same day): the WQL expression translator (`codegen.logos` `emit_sexpr_as` family, the five rexpr_walk renderers, and the Logos-code oracle writers that share its cell rule) returns `ExprBlob` built by quotes, not `String`. Steps and budget under "X4 detail" | +900 −1350 stdlib, no C++ | G's expr counter 98 → ≤ 20; `--gen-dir` output byte-identical except integer literal spelling
| G | deem | STANDING (TYPE 1 = the query elem whose regions are text, X13c; EXPR 4 = codegen's float spellings under gap (g) and one integer above i64::MAX): gate: a census that metaprog stdlib (`stdlib/lcm`, `stdlib/mem/wql`, `metaprog/`) holds no `parse_type`/`parse_expr` of a spelling built from a host answer, pinned and falling monotonically (as `fat_kind_lint`) — the "class closed" check for R4–R6 | +120 | lands with R0 at today's count; each of R4–R6 lowers the pin. Split into two pinned counters: TYPE (`parse_type` of a spelling, target 0, closed by R4 T-steps) and EXPR (expression/statement text, the quotes-cover-all-codegen rule; steps X1 Canon, X2 circuit, X3 rexpr_walk, then X4). Not counted: user source text parsed verbatim (`parse_params`, `parse_type_params`, deem_bind's query body) |

## Open questions

- U1 (closed by D1): handles are intern indices, exact within a compile; `stable_id` for persistence.
- U2 (closed by D5a): emit into the user's package; no privacy exemption (ADR 0054).
- U3 (closed by row U3, User): DML picked its semantics by column name (`key`, `pos`, `child`, `label`). It now picks them by the target's DML trait and its source's declarations. `DmlTree<()>` is told from `DmlTree<L>` by the trait argument, `has_trait_args` (main 066bc385f); the interim reading of the source's `LabelledTreeSource` impl is deleted.
- U4. D5a moves Canon's generated items into the user's package. Which of today's per-container items must stay in Canon's package (shared runtime, registry), and so become generic over the key type, is measured in R4 before its code. Measured by deem on 26f88a369 (probes `/home/logos/sandbox/u4/`). Answer: none. Every item `container_item` emits is either in the declaring package already or in a family keyed by its CFG hash; the shared runtime (metaclass `ZStore`, `writcell`, `dvmap`, `keycodec`, `rowkey`) is library code, generic already, and is never emitted. Emission sites by path (static count of `logos_emit_*` calls, 118 in all):

| path | emits into | items | sites |
|---|---|---|---|
| declaration (`__container_item`, emit_cfg) | the declaring package | the `<Name>Cfg` const and its `CtrClass` alias for vector, ordered_map, multimap, sequence and tree (`emit_cfg_doc` 16, `emit_cfg_doc_multimap` 1); `kind node` / `kind branch` in full (`emit_leaf_node` 13, `emit_branch_node` 6; the factory's ordered_map families reuse both) | 36 |
| factory (`__container_factory`, by CFG hash) | `fam_pkg`: the CFG's `"home"`, else the shared `logos.gen` | the family: ordered_map (`emit_cow_map` 31, rowkey surface / source / keyset 11, Writ and DView surfaces 4, key walk 1), multimap and unbounded value (`emit_btfl_family` 6, `emit_btfl_bytes_family` 5), vector (`emit_btvec_family` 6), tree (louds families and sources 6, `emit_tree` 3), sequence (`emit_symseq_*` 3), statistics 3, the b+tree impls 2, the drain 1 | 82 |

A family in `logos.gen` names only builtin and stdlib types, because the CFG spells a column by its resolved type (R3a: an alias is its target). A user type reaches a CFG in one place only, an ordered_map key (alone or inside a tuple). There `key_spelling` sets `"home"` to the declaring package, so that family is emitted where the type is visible. Probes: a private struct key and a tuple key holding one build and run (exit 0); `canon_private_alias_key` covers the alias. The other kinds refuse a user-type column at the declaration: a tree label (`tree_label_width`), a vector element (`wave0_by_view_unprojectable`), a multimap column (the factory's BTFL v0 u64-only refusal). Found: an ordered_map VALUE of a struct type, public or private, gets no refusal. The CFG emission splices the qualified name through `<type:#(vt)>` (`<type:test>` is not a known type). Spelled whole, the factory takes the variable-width value for a `str` cell (`insert` expects `&str`). Rust's `BTreeMap<i64, Q>` holds it; Canon has no layout for it yet. So D5a needs no further move. Since the `column_layout` commit (deem) every column position refuses, at the declaration, a type it has no cell for (`column_layout`: a bounded ordered map's or node's value, a multimap column; a generic instance at the factory), and `char` / `bool` cells read back as their type at every key and value site (they failed in generated code); see U5.
- U5 (open, for User). Canon has no cell layout for a struct, enum, tuple, `String`, `Option` or array VALUE of a bounded ordered map (refused, `column_layout`), nor for a multimap column other than `u64` (BTFL v0). The C++ floor holds user datatypes in a map through `DataTypeTraits`, and Rust's `BTreeMap<K, V>` holds any `V`. Candidates: a fixed-width `Copy` struct as an FSE row of its fields' cells; any value as a Writ cell (the `WritObjectData` path, which an unbounded map already takes). Not decided here. Floats are recorded, not changed: an `f64` value fails in generated code (`bt_delta_rows` wants `Hash`) and an `F64Data` value fails at the CFG splice; both await the float data semantics (ADR 0048 R23).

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

## R5 record

R5 landed in nine gated steps on deem. Every step passed the full corpus and the merge tier, with zero reds.

| step | commit | what | diff |
|---|---|---|---|
| S1+S2 | 28e899c37 | `logos.std.wql.natsrc`: per-plan `NatRel` records from the hook's `param_uids` / `param_srcs` + `source_rels`; the natspec parsers (plan_walker `register_native_rels`, wql `dml_natspec_*`, dl_export `dx_natives`) deleted; a census of records vs natspec, run over the corpus and then deleted | +471 −596 |
| S3 | d74af9bf7 | program rel column types resolved once in `lower_program` (`type_named` at the hook view's scope) | +76 −137 |
| S4 | 6ff705e2e | UDF / UDA signatures by `fn_sig` | +44 −39 |
| S5 | 730318446 | struct field types by `TypeH` | +50 −147 |
| S6 | 84073cb7b | `resolve_alias_name` follows `type_named` | +22 −44 |
| S7 | 7a7afd3aa | `dl_ty`, `dx_kind`, `dx_opaque_why`, `udf_oracle_kind` and `pw_ty_bound` read the `el_ty` lattice row | +34 −39 |
| S8 | 5cf1612b3 | `el_machine_int`; `group_key_indexable` and the exact-avg accumulator read it | +14 −6 |
| S9 | 09d59e46a | circuit `rk_ok` / `elem_hashable` ask `has_trait` (`RowKey`, `Hash + Eq`), not a list of names; opens stored circuits over u8 / u16 / isize / f64 rows (`memoria_circuit_stored_rowkey_scalars`, refused before); 16 corpus circuits with F64Data rows gain `impl StoredCircuit` (pull_shape pins re-derived, A/B) | +6 −34 |

**Budget overrun, approved by User .** Total +717 −1042 against +400 −1000. The deletions met the budget; the additions ran +317 over. Nearly all of the overrun is the natsrc module from S1+S2: the `NatRel` records plus `named_text`, `sig_text` and `view_scope`. S3 through S9 all build on that module, so it stays.

**Acceptance.**
- The natspec parsers are deleted. The natspec argument is now read by nothing; its producer goes in R7.
- Spelling compares in `stdlib/mem/wql` (`str_eq` / `str_starts_with` against a type-name literal): 78 before R5, 46 after S8, 41 after S9.
- What remains is not a list of private scalar names:
  - The emitter vocabulary is keyed by EL repr names: literals such as `0u64`, wrappers such as `F64Data(`, and `String` clone/own choices.
  - The lattice's own rows in `el.logos`.
  - A few `&`-prefix tests on emitted text.

U3 (DML semantics from the declaration) is closed by row U3 (see U3 above).

## X record (row G, EXPR counter)

deem. EXPR 345 → 98.
- X1 (Canon): X1a size tables, X1c kernel decide fragments, X1b CFG documents. `container_item` 0.
- X2 (circuit), 117 → 66. Covered: lattice keys and order, delta refs, integral and explain paths, row tags, limit, `||` tests, accumulator zeros and out rows, the `new` and DeltaIn literals, explain records.
- X3 (rexpr_walk), 167 → 113: why constants, batch row / length / column hoist, outer fields, limit, slice-scan stream, sort indexes, aggregate cells and seeds. X3d, 113 → 76: the plan's sources by `src_e` (below). The rest is the EL translator's text. EXPR total 143.
- Small steps: Trama text runs as String value antiquotes, the `schema_catalog!` document by quotes (nested Writ fragments, `catalog_macro` 0), the join-order discriminant (`disc_e`).
- X5: the rel prelude by fragments. plan_walker builds the prelude as quoted statements; rexpr_walk and the circuit's Recompute splice it. The batch-row rule now lives once, in params, as quotes. X3a had added a second copy of it in rexpr_walk beside params' text version, which the drain prelude still spelled; X5 removed it. The narrowed producer call stays reified whole, because its arguments are the access plan's text (`AccessPlan.arg`).
- X6: the circuit's binding table typed. Each bound row is a `CBind { kind, ty, some }` in place of type text with a kind prefix (`&`, `~`, `=`, `!T\n<text>`). The row rebuild is a quote at all four callers, the per-source rebuilds are fragments, and the Soufflé oracle tick is a quote. EXPR unchanged: four parses removed, four left on the producers still text.
- X7: the inserted value (`ins`) as a fragment. The EL text is parsed once where it is made, not at each of its 14 consumers; `incr_rowid` (dplan) builds a row's owned tuple by quotes. EXPR 139 → 128.
- X8: the binding paths as field lists (`Vec<u64>`, folded by `#(e).#q`), and the own/view rule as `own_view_e` over fragments. EXPR 128 → 125.
- X9: the filter (`pr`) and anti-join (`on`) conditions as fragments. `pred_push` parses each conjunct once; `and_all` folds them with `#(#xs)&&*` (`true` when empty). EXPR 125 → 99.
- X10: a fragment is Copy, so it is built once and spliced at every occurrence. 149 one-binding-per-splice twins merged (circuit, rexpr_walk, plan_walker, Canon `container_item`); `--gen-dir` output byte-identical over 695 pass fixtures. EXPR 99 → 98.
- The 20 left in circuit are text from other producers:
  - the EL translator (one parse per conjunct in `pred_push`, key sides, the aggregate update, the member head, the values `ins` and `own_ex` take): X4;
  - the oracle writers dl_export builds (`prm.oracle_inc_rows` / `_snap`, and `oracle_dump` that rexpr_walk splices). Their cell rule `oracle_cell_text` is shared with the EL translator's UDF log (codegen `emit_sexpr`), so it converts in place with X4, not before it.

## X4 detail (deem)

Measured on 952db2a07.
- Producers (text today): codegen `emit_sexpr_as` (294 lines), `emit_call` (121), `emit_comp` (69), `emit_udf_call` (61), `emit_proj_value` (48), `emit_norm_operand`, `emit_truthy`, `emit_push_str`, `emit_str_view`, `emit_arith_fit_open/close`, `emit_binop`, `el_int_op_fn`, `push_float_lit`; rexpr_walk `rel_comp_value`, `rel_row_value`, `agg_key_text`, `key_norm_body`, `emit_step_texts`; oracle_rt `oracle_cell_text`, shared by codegen's UDF log and dl_export's Logos writers (`dump`, `incrows`, `incsnap`, about 80 push lines; the Soufflé `.dl` text dl_export writes is not Logos code and stays text).
- Consumers: `emit_sexpr` 61 calls (circuit 14, codegen 27, rexpr_walk 19, trama_render 1), `emit_sexpr_as` 21, `emit_proj_value` 6, `emit_truthy` 1, `emit_push_str` 3. Almost all parse the text at once; the rest embed it in a larger text (the `&&` joins, `((e) as T)`, row tuples, the oracle blocks).
- Three consumers test the rendered text, all for the direct stream door (rexpr_walk `emit_simple`): `clause_infallible` scans for `)?`, `clause_prelude_free` for `__`, `clause_param_reads` for parameter names. A fragment has no bytes to scan, so the emitter records these three facts while it builds the fragment (`?` written, prelude binding read, parameters read), and the scans are deleted. crewrite's `sexpr_fallible` is not a substitute: it answers a comprehension as always fallible, where the emitter writes `?` only for the arithmetic inside it, so swapping it in would change which queries get the door.

Design.
- The operator is chosen by a match with one quote arm per operator (18 binary, 2 unary): the EL operator set is finite. Gap (a) stays open as a convenience (Rust's `quote!` splices a `syn::BinOp`), but X4 does not wait for it. A checked operator is a call through an Ident antiquote: `#f(#(a), #(b))?`.
- Leaves: an integer literal is a value antiquote (it prints `<dec><suffix>`, main.cpp `LIT_INT`, so `5i64` stays `5i64`; a hex or `_` spelling prints decimal); `bool` the same; a string a `&str` value antiquote; a cast `#(e) as #ty` over `cty`; a field `#(e).#name` / `#(e).#k`. A float literal stays a one-token `parse_expr` of its spelling (gap (g), f64 hands-off), counted by the census.
- Each quote keeps the parentheses the text emitter writes, so `--gen-dir` stays byte-identical over the reaching fixtures (X10's oracle). Dropping redundant parentheses is a later, separate change.
- Converted in place, no `*_e` twin. The recursive emitter cannot be split (a node renders its children), and `oracle_cell_text` ties the UDF log to dl_export's writers. So the core is one commit.

Steps.
| step | content | budget | gate |
|---|---|---|---|
| X4a | the core: the codegen emitter family and the facts it records (replacing the three text scans), `oracle_cell_text` and dl_export's Logos writers (`MacroParams.oracle_*` become fragments), the five rexpr_walk renderers, every caller in circuit, rexpr_walk, trama_render, codegen | +880 −1310 | `--gen-dir` identity; the direct-door refusal fixtures and the dx census unchanged over 695+ fixtures, full gate |
| X4b | census pins, ADR record, memory | +35 −60 | census |

Risks: X4a is large for one commit; the `--gen-dir` identity is what makes it reviewable. trama_render is in main's Trama area (R10): its three call sites change signature only.

Result (deem). X4a landed: +929 −1145 (declared +880 −1310). `--gen-dir` over 698 fixtures is identical except 15 files, in three expected classes: integer literal spelling (`-1i32` for `(-1i32)`), parentheses on `*`, and string literals printed by value. The census expr count fell 98 → 17: circuit 0, rexpr_walk 12, trama_render 0, and codegen 4, a literal kept by its spelling (a float, gap (g); an integer above i64::MAX; an integer type of another width such as `u24`). Found on the way:
- A fourth text scan: chain_nest's `where` hoisting tested the conjunct's text for a `?` byte. It reads the emitter's fallible fact now, so a `?` inside a string literal no longer keeps a conjunct innermost.
- A string literal with an escape outside Rust's set is refused at the query (before, it reached the host compiler).
- Two quote-grammar defects, worked around and rowed by main in squeue: `#(a) * #(b)` parses as the repetition `#(..)*` (`quote_antiquote_times_antiquote_refused`); `( #(#xs),* )` is a paren around the group and splices null (`quote_paren_repeat_tuple_refused`). Every workaround site names its row. Both CLOSED by deem: in expr position a separator-less `#(e)*` is a repeat only when no operand follows; `( #(#xs),* )` expands as Rust's `( $($x),* )` (`()` / the item / a tuple). The 11 workaround sites and 2 hand-written 0/1-item branches are gone; `--gen-dir` over 698 fixtures differs only in the product's redundant parentheses.
X4b: codegen's `sx_soff` is gone for `SExpr::soff` (el_ir, main's R7e-2b-1).

X11 (deem,, after X4): the rexpr_walk texts that do not come from a plan record. Six sites are quotes now: the stream facade body, the stream state's parameter rebinding, the full join's order variable, the reporter-count cell, and the lattice row (`agg_row_e`, two callers). The direct door's constructor is `mat_call_e` (moved from plan_walker), not a second spelling of it. `--gen-dir` over 698 fixtures is byte-identical. Census EXPR 17 → 9: codegen 4 (literal spellings), rexpr_walk 5. Budget declared +70 −110, actual +53 −82.

X12 (DONE, accepted by User the same day; deem): the texts plan records carry become structured facts, rendered twice from one record.

Measured population (5 parse sites left in rexpr_walk, after X11):
- Run-time size facts: `JoinPlan.szs: [String; 4]` (join_order `size_expr_of` / `run_size_expr_of`, from `rel_size_at` text, a source name, or the caller's `fsz`), copied into `Prepared.sz0..3` and `Why.ssz`. The same text is (a) spliced into the `prepare` body and the deferred order binding (`push_size_bindings_4`), (b) printed by `why_render` in the plan's ground, (c) compared by string equality in `derive_orders` to find two sides with one size.
- `Prepared.measure` (`size_binding_text`, params) and `Prepared.tbl` (`push_jctable`, 26 pushes): statements and a struct literal spliced into `prepare`.
- `AccessPlan.arg` → `rel_marg2` (plan_walker's narrowing constants `lo, hi`, a literal typed by its column or a param name) and `AccessPlan.agg_call` (`pw_reporter_call`, 19 pushes): spliced through `mat_call_e` and the reporter-count arm; `arg` is also printed in the access plan's explain line.

Design.
- A size fact is a record, not a spelling: `SzFact { kind: SZ_REL | SZ_SRC | SZ_FIXED, rel: i64, src: CTrav-or-name }`. `sz_render(&SzFact, &mut String)` is the ground's text (byte-identical to today's, so every `[plan]` line and `.expected` stays); `sz_e(&SzFact) -> ExprBlob` is the code. Equality in `derive_orders` compares the facts (kind + rel/src), not their text: filter candidates, don't recompose the key.
- `measure` and `tbl` are built as fragments where they are built today (`Vec<ExprBlob>` statements, a struct-literal quote); `Prepared` holds `ExprBlob`s. Neither is displayed.
- A narrowing constant is a record (`NarrowArg { lit: WRef<SExpr> | param: &str, col_ty }`) with a text renderer for the explain line and a fragment through codegen's literal rule. `agg_call` is built as a fragment where `pw_reporter_call` builds it; its text form is kept only if a trace prints it (measured before code).
- Converted in place, no `*_e` twin: each builder returns the record, and the two renderers read it.

Steps.
| step | content | budget | gate |
|---|---|---|---|
| X12a | `SzFact` through join_order/Prepared/Why; `push_size_bindings_4` quoted; `measure`, `tbl` fragments | +220 −170 | `--gen-dir` identity over the reaching fixtures; `[plan]` lines unchanged |
| X12b | `NarrowArg` and `agg_call` fragments; `mat_call_e` has no parse | +120 −90 | same |
| X12c | census pins (rexpr_walk 5 → 0), ADR record | +10 −10 | census |

Risk: `Why` is the plan's justification and travels to the plan object and every trace channel; a renderer that differs by a byte moves `.expected` files. The identity oracle and the trace fixtures catch it.

Result (deem). Landed as one commit: the plan_walker builders feed the size facts, so X12a and X12b do not build apart. Budget declared +350 −270, actual +369 −325 (stdlib). Overrun: +19 added lines (5%) — the leaves return text and code from one decision, so each builder grew a fragment line beside every push; −55 more deleted than declared (the frame-held `argb` chain and `reg_native`'s `marg2` went with it).
- `JoinPlan.szf: SzFacts` (kind, rel, source name, filtered-size fragment) beside `szs`; `size_bindings_e` / `size_fact_e` / `size_binding_e` build the `prepare` and deferred bindings; the duplicate-size check still compares the ground's text, which one builder wrote. `Prepared` holds `pre: Vec<ExprBlob>` and `tbl: ExprBlob` (`jctable_e`).
- The leaves (`pw_conj_bound_c`, `pw_ty_bound`) return the text and the fragment from one decision; `pw_reporter_call`, `pw_estimate_call`, `pw_filtered_sizes` build both, the text only for the ground. `AccessPlan.arg` / `rel_marg2` are `NarrowArgs` (code only, never printed); `agg_call` is a fragment. The frame-held `argb` buffer and `reg_native`'s always-empty `marg2` are gone.
- `--gen-dir` over 698 fixtures: rc identical; 89 files differ, all in one class — parentheses around a negative integer literal (`(-1i64)` against `-1i64`, both directions); with those removed every file is identical.
- Census EXPR 9 → 4 (codegen's literal spellings only); rexpr_walk and plan_walker hold no parse of a built text.

X13 (deem): TYPE spellings the emitter re-parses.
- X13a (DONE, census, 61e2907ed). The census counted a fn as a wrapper only when its parameter reached the parser call directly. rexpr_walk's `parse_col_ty` and trama_render's `parse_lty` build a local from the parameter (`push_logos_col_ty(&mut lt, t); parse_type(lt.as_str())`), so they hid 84 call sites. The rule now follows one local, and the canary has that shape. Measured TYPE 2 → 86; nothing in stdlib changed.
- X13b (DONE, f678aa7b7). Row, column, key and accumulator types are spliced by handle: `col_ty` / `lty` = codegen's `cty`, as circuit has done since X2. The prepared plan type is the emitter's own item of the round, so it is spliced as a name. A keyless join step keys by unit; it used to parse "" into an empty fragment. TYPE 86 → 3. `--gen-dir` over 698 fixtures gives identical rc, with three text classes: types print module-qualified, lifetimes are erased in let/turbofish positions, and unit prints `()` (was `void`). `slice_scan_shape.golden` was re-goldened as measured equal (census 8l). Budget declared +100 −100 (stdlib), actual +125 −107; overrun +25 added: the plan-type name, the keyless step's unit key, and the kept `parse_col_ty` with its note.
- X13c (DONE, accepted by User; d311ccd66). The 3 left are the query fn's return type: `Result<Buffer<E>, ElError>`, `Result<Option<&E>, …>`, `Result<&[E], …>`. 13 builders compose it as text in rexpr_walk, and `emit_fn_quote_blob` / `emit_prepared_fns` take it as `ret_ty: &str`.
  - It cannot go by handle. `cty` resolves in the user module, where `Buffer` is not in scope. `TypeH` also erases lifetimes, and the signature needs them: `region_annotate`, `has_elided_ref` and `names_query_region` read and rewrite the text to place the query region `'q`.
  - Design: the 13 builders return a `RetTy { shape: i32, elem: ExprBlob, elem_text: String }`. `shape` is BUFFER / VEC / OPTION / OPTION_REF / SLICE_REF / UNIT.
  - `elem` is the user's row type as the user wrote it. It is parsed once at the boundary, as `parse_params` is (user source, not counted).
  - The wrapper is composed by `quote_type!`, e.g. `quote_type! { Result<Buffer<#(elem)>, logos.std.wql.el.ElError> }`.
  - The region decisions keep reading `elem_text`, a fact about the user's text. The `'q` placement becomes a `RetTy` field (`region: bool`), and the fragment is built with or without `&'q`. The text rewrite goes.
  - Budget: +140 −110 stdlib. Oracle: `--gen-dir` identity over the 698 fixtures (the return type is text-built today, so spellings should not move); census TYPE 3 → 0; `parse_col_ty` deleted.
  - Result. `RetTy { shape, elem, annot }` as designed. There are 7 shapes: the five above, plus UNIT and NAMED (the prepare fn returns the plan by name). `quote_type!` builds the wrapper. `rt_elided` / `rt_names_region` read the elem, and an annotated RetTy places `'a` on both the elem and the wrapper's own borrow. `parse_col_ty` is deleted. `--gen-dir` over 698 fixtures is byte-identical. Budget declared +140 −110 (stdlib); actual +78 −94, under budget.
  - DEVIATION from the proposal: census TYPE is 3 → 1, not 3 → 0. The proposal took `elem` for the user's text, to be parsed once and not counted. In fact the typing builds `elem`, and `'a` has to go INSIDE it: `Vec<(&'a str, i64)>`, `Value<'a>`, `TableRow<'a, i64, …>`. Of the 456 distinct return types in the corpus, 70 carry a region inside the elem, so "wrap the elem in `&'q`" does not cover them. `region_annotate` still rewrites the elem text, and `rt_frag` parses that text once. A TypeH cannot replace the parse, because a TypeH carries no regions; X13b measured this (lifetimes are erased in let/turbofish positions).
  - What would close it: a region-carrying type fragment. Either TypeH gains regions, or the typing builds the elem as a fragment from column TypeH plus explicit `'a` positions. That is compiler/metaprog work and a row of its own, not opened here.

X3 prerequisite, measured: a plan's source is not always a name.
- A Trav source is a field path `base.seg[.as_slice()]`. typing.resolve_trav builds it as text into `CTrav.name`, and it travels as `src_name` / `c.src` through 14 wql files (77 uses).
- Quoting rexpr_walk's 23 source forwards as identifiers (`name_e`, an ICE on any other spelling) stopped on `e.skills.as_slice()` in 10+ fixtures.
- So the source has to become a structured value: the base, its segments and the slice flag, or a fragment built once in resolve_trav. Splitting the spelling again would hide a parse from the census.
- X3d takes the first form. `CTrav` carries `slice`. `src_e(prm, name)` looks the name up among the planned core's traversal literals, compares the names exactly, and folds `base`, `.seg` and `.as_slice()` by quotes. Any other source is an Ident, and a path name with no literal behind it is an ICE. The name stays as the source's identity.

Quote-machinery gaps (each with a fixture where right and wrong differ):
- (b) `x.#i` with an unsigned value: a tuple index.
- (c) `#( … )||*`: a left `||` fold.
- (d) `#( … ),*` in a quoted Writ array or map.
- (e) an optional Writ entry: a repetition over a 0/1 cursor. A quote_expr! Ident cursor is span kind 5, so a 0/1-length cursor still repeats.
- (f) is covered by `1u8 as #kh`.
- Open:
  - (a) a binary operator chosen at expansion time, the X4 prerequisite;
  - (g) f64 (and f32): an integer value antiquote is exact at the width edges (fixture `quote_value_int_extremes`: `i64::MIN`, a negative, `i128::MAX`, `u128::MAX`, `u8::MAX`), but a float value is refused ("expected Ident or ExprBlob"). Rust's quote! splices `0.1f64`. Recorded only, under the f64 hands-off rule;
  - (h) `( #(#es),* )` is a PAREN_EXPR around the group, and the expansion refuses it. Write `( #(#es),*, )` for a tuple of two or more. Rust's quote! gives `(a)` for one element and a tuple otherwise, so which AST N = 1 should give is a decision to make.
