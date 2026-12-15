# ADR 0054. Item visibility: Rust's rules

Status: DONE: R0–R6 landed, `logos_30` ledger empty. R5 landed d98169bbc (D6: `private_interfaces` and `private_bounds` at Warn through `lint_`, rustc's text; not in a metaprogram handler's output, as rustc in an external macro; logos_30 hand programs x48..x67 under `#[deny]`; no ABI change; compiler +123/-12 against +100) with neighbour 8fb8fe4e7 (an archive's `impl Trait` results keep their bounds and hidden types: a method or bound of an opaque type returned from another module, ABI 0.135.0, kSemaVersion 15, compiler +33/-6) and squeue row int_literal_trait_method_receiver_refused (reason 3); R6 is the commit that sets this status (D7: spec rules `module.visibility.import-scope`, `.type-privacy`, `.private-interfaces-lint`, `.private-bounds-lint`, `metaprog.quote-item.vis-antiquote`, md and rules JSON; DIVERGENCES A9 states visibility is not part of it, its divergence entries went in R1). Was: ACCEPTED; R0 landed a6ad9c725 (gate logos_30_visibility_{smoke,full}, ledger 358); R1 landed 2aa18eddc (ABI 0.132.0, kSemaVersion 12; the generator's `pub(module)` axis went with Q2 in 18aff7c7e; a fn's `.abi-pub` export follows its Visibility since abc465e45, gate logos_00_abi_pub_visibility; ledger 358 -> 335; R1 closed G_SELF 63, G_CHILD_PRIV 28, G_IN 21, G_SUPER 21, V8 2, V12 2, ledger 198); R2 landed 4742814c3..025b5a474 (ABI 0.133.0, kSemaVersion 13; fields, inherent consts, aliases, traits at every naming site, containers; E0449 on a trait impl item, 33 `pub` sites removed; closed V1 V2 V3 V4 V5 V6 V9, ledger 198 -> 6, compiler +127/-89); R3 landed 59d51aae7..963be1ac9 + 0aa38be08 (no ABI change; `pub use` E0364 / E0603 at the declaration, a plain `use` of an inaccessible item E0603, a glob brings only the items visible here in every namespace, a bare const resolves by scope, a path through a package re-export; neighbours: `<T as a.b.Tr>` by its whole path, a collided trait-impl method takes its trait's visibility, E0599 names an unreachable trait; closed V7 V11 PKG_REEXPORT, ledger 6 -> 1, compiler +185/-125 of which R3 proper +149/-81).; R4 landed 833266163 (no ABI change; a binding's and an expression's type names no type or trait inaccessible here, walking args, pointees, elements, tuple elements and a fn signature, not fields nor an opaque type; closed V10, ledger 1 -> 0; callgrind A/B stdlib/lang one build dir +0.14% Ir) with neighbours 3e9b21233 (a const read carries sema's resolved key, mlir_gen's const index deleted) and db72ed886 (`pub(crate|super|self|in path) use`, a restricted re-export reaches its scope only, ABI 0.134.0, kSemaVersion 14), squeue rows 0cf984b68; compiler +147/-101 of which R4 proper +46/-0). (proposed the same day; Q1–Q4 decided by User the same day: «да, по твоим рекомендациям», see §Open questions). R0 is this text and its census. Open questions resolve as rustc 1.98.1 (`--edition 2021`) does, under the standing ruling of; the ABI may break (minor bump and `abi/logos.abi` regenerated in the same commit). §Open questions lists the four that rustc does not answer, because Logos has packages where Rust has a module tree (DIVERGENCES A9).

The mapping this ADR takes as given: a Logos MODULE (a library archive, or the implicit module of one `logosc` invocation) is Rust's CRATE; a Logos PACKAGE (`package a.b;`) is Rust's MODULE.

## Problem

Visibility today (`docs/spec/modules.md` §Visibility) is two booleans per item, `is_pub` and `is_module_only`, checked by `SemaChecker::check_pub_access` (`sema_collect.cpp`) and by a second copy for consts and statics, `value_item_visible_` (`sema_impl.hpp`, over `defs_.vis`):

1. empty defining or current package: allowed;
2. same package (string equality): allowed;
3. `is_module_only`: allowed iff the module ids match;
4. otherwise allowed iff `is_pub`.

`pub(crate)`, `pub(super)`, `pub(self)` and `pub(in path)` all parse and all mean `pub(module)`; the path of `pub(in path)` is discarded by the grammar (`pub_vis`). Rust: a private item is visible in its module and every descendant; `pub(self)` is private; `pub(super)` is the parent module and its descendants; `pub(in path)` names an ancestor (E0742 otherwise, E0433 if it does not resolve).

### Census, logosc vs rustc 1.98.1

Generated battery, 1435 cases + 23 hand-written, paired programs: package `a.b` ↔ `pub mod a { pub mod b {} }` in one crate, another module ↔ a separate crate with `--extern`; stdout compared on every run that compiled on both sides (none differed). `logosc 0.129.0-preview+main-ga2dd2f00-dirty` (R0 re-runs the battery on a clean main build before R1). Result: 1060 agree, 269 over-accept, 29 over-refuse, 77 syntax errors on forms rustc accepts.

R0 re-run (`logos_30_visibility_full`, `tests/visibility_exhaustive`) on a clean full build of main eecee2cf6, `logosc 0.131.0-preview+worktree-agent-a5f8e1be3b0d57e0d-g61234d12`: every grid verdict as above. Of the 77 syntax errors, 49 are on programs rustc accepts and 28 on programs rustc refuses as well (a restricted associated const or tuple field read out of scope), which agree by verdict; so the grid is 1088 agree (1060 + the 28), 269 over-accept, 78 over-refuse (29 + 49). With the 23 hand-written programs the ledger holds 358 rows (276 admits, 82 refuses).

Free fn (the same grid holds for struct type, struct literal, tuple ctor, enum, method, associated fn, trait impl, const, static, extern fn). Each cell: logosc, rustc; `+` compiles, `-` refused.

| vis \ site | same | child `a.b.d` | parent `a` | sibling `a.c` | unrelated `x` | other module |
|---|---|---|---|---|---|---|
| private | ++ | **-+** | -- | -- | -- | -- |
| `pub(self)` | ++ | ++ | **+-** | **+-** | **+-** | -- |
| `pub(super)` | ++ | ++ | ++ | ++ | **+-** | -- |
| `pub(in a)` | ++ | ++ | ++ | ++ | **+-** | -- |
| `pub(crate)` / `pub(module)` | ++ | ++ | ++ | ++ | ++ | -- |
| `pub` | ++ | ++ | ++ | ++ | ++ | ++ |

Deviations outside the grid:

| # | shape | rustc | logosc | class |
|---|---|---|---|---|
| V1 | field (named, tuple, ctor, pattern) with `pub(self/super/crate/module)` read from another module | E0616 / E0451 / E0603 | admitted: `field_def` emits `IS_PUB:1` and no `VIS`, every restricted field is `pub` | over-accept, 14 per kind; contradicts the spec for `pub(module)` |
| V2 | tuple field with `pub(in a)` | ok | syntax error | syntax |
| V3 | private associated const, read from parent / sibling / unrelated / other module | E0624 | admitted: not recorded, not checked | over-accept |
| V4 | associated const with `pub(self/super/in/crate)` | ok | syntax error (only plain `pub` parses in `impl`) | syntax, 55 |
| V5 | private trait used by method call, UFCS, or a bound | E0405 / E0599 | admitted everywhere, other module included (`find_trait_by_name` is unchecked by design, spec `module.visibility.trait-lookup-deferred`) | over-accept, 28 per kind |
| V6 | private type alias | E0412 | admitted everywhere: `collect_type_alias` ignores `IS_PUB` and `VIS` | over-accept, 28 |
| V7 | `pub use` of a private item; `pub use` of a `pub(crate)` item (declaration only) | E0364 / E0365 | admitted; only a use site is checked against the original item | over-accept |
| V8 | `pub(in a::b)` in `a.c` (not an ancestor); `pub(in zz)` (no such path) | E0742; E0433 | admitted | over-accept |
| V9 | `pub fn` in a trait impl | E0449 | admitted | over-accept |
| V10 | pub method of a private type reached through a pub fn (type privacy) | "type `b::P` is private" | admitted, runs | over-accept |
| V11 | glob of a private `f` plus glob of a pub `f` (same module and cross-module) | ok | "ambiguous call to `f`": globs import invisible items | over-refuse |
| V12 | private const / static read by a child, bare form | ok | "undefined variable" (the message is wrong as well) | over-refuse |
| V13 | pub fn whose signature names a private type / bound | `private_interfaces` / `private_bounds` warn | silent | missing lint |
| V14 | container items | — | not checked (`reconstruct_container_def`) | over-accept (Logos-only kind) |

Agree today: private across unrelated packages and modules; `use` of a private item (E0603); `pub use` of a `pub(crate)` item called from another module (refused at the call); shared prefix `ab` vs `a` is not a child; private tuple field in a pattern; struct update with a private field; pub alias of a private type used from another module; `pub` on a variant or a trait item declaration (syntax error vs E0449).

Is `a.b` a child of `a` anywhere today: no. `check_pub_access` compares strings; `super::`, `self::`, `crate::` paths do not resolve (there is no `KW_SUPER`/`KW_CRATE`); the loader indexes packages by their header, not by directory.

### Exposure

- Markers in code (tests 14,439 files, stdlib 262): `pub(module)` 6 items in 4 test files, `pub(crate)` 4 and `pub(self)` 1 and `pub(in crate)` 1 all in `tests/logos/pass/rust_item_syntax.logos`; stdlib 0.
- Widening private to "package + descendants" breaks nothing that passes (it only admits). Of the 15 fail fixtures with a privacy diagnostic, none has a descendant reading an ancestor.
- Narrowing `pub(self)`/`pub(super)`/`pub(in)` and giving fields their restricted scope breaks 0 fixtures (only `rust_item_syntax.logos`, a single file).
- Stdlib: 18 of 226 packages have an ancestor package; 3 child files `use` their ancestor (`lang/fabric/string_store`, `mem/bt/pkd/pdtbuf`, `mem/bt/pkd/sseq`).
- V3, V5, V6, V7 can newly refuse stdlib/conuco/deem code that relies on a private trait, alias or associated const across packages; R2/R3 census those before landing.

### Linkage

Visibility does not reach LLVM linkage: private fns are external (`emit_module.cpp`); only the `.abi-pub` member and `abi_treat_pub` filter by `pub`. Rust gives unreachable items internal linkage. Not in this ADR (§Out of scope).

## Decision

D1. **Package tree.** Package `p.q` is a child of `p` when both are in the same module and `p.q` is `p` plus one segment (segment-wise, not prefix: `ab` is not a child of `a`). Ancestors and descendants follow. Packages in different modules are never related (crate boundary), even with the same dotted prefix. (Q1.)

D2. **One visibility value**, as rustc's `ty::Visibility`: `Public` or `Restricted(package)`. Private = `Restricted(own package)`; `pub(self)` = the same; `pub(super)` = `Restricted(parent)` (E0433-class error at the root package of a module); `pub(in path)` = `Restricted(path)`, which must name the own package or an ancestor (E0742) and must resolve (E0433); `pub(crate)` = `Restricted(module root)`, a value that admits every package of the module. One predicate, `is_accessible_from(vis, from_package)`: `Public`, or `from_package` is the restricted package or its descendant within the same module. `check_pub_access` and `value_item_visible_` become callers of it; the `is_pub`/`is_module_only` booleans and `defs_.vis` go.

D3. **Every item kind carries D2's value and is checked at every use**: fields (V1, V2), associated consts (V3, V4), traits at every naming site, bounds, UFCS and method resolution included (V5; the trait-lookup deferral is deleted), type aliases (V6), containers (V14), mappings (today's inline check in `enrich_deem_params` becomes a caller). Trait items and trait-impl items take the trait's visibility; `pub` on a trait-impl item is E0449 (V9).

D4. **Imports as Rust**: a `pub use` may not re-export an item more widely than the item is visible (E0364 / E0365, V7); a glob import brings only the items visible to the importing package (V11); a private value read by a descendant resolves (V12) and an invisible one reports privacy, not "undefined".

D5. **Type privacy** (V10): an expression whose type, or a method whose receiver or signature, names a type not accessible at the site is refused as rustc's type-privacy pass does.

D6. **Lints** `private_interfaces` and `private_bounds` (V13), warn by default, through `lint_`.

D7. Spec rules `module.visibility.*` and `module.vis.*` restate D1–D6; DIVERGENCES A9 drops the visibility clause (the widening of `pub(super)`/`pub(self)`/`pub(in)` stops being a divergence).

The language does not change for a program rustc accepts, except that it now compiles where it was refused (the over-refusals and syntax errors). Programs that rely on the over-accepts are refused.

## Steps

Budgets are lines of compiler source added/removed, fixtures excluded; a step that exceeds its budget by 50% stops and reports before going on.

| step | content | budget |
|---|---|---|
| R0 | this text; the census battery committed as gate generator `logos_30_visibility` (generator vs rustc, ledger of disagreements as in `logos_27`–`logos_29`), re-run on a clean main build | generator ~400 py, compiler 0 |
| R1 | D1 + D2: package tree, the visibility value, the one predicate; grammar keeps the `pub(in path)` path (dotted, Q3); `pub(crate)`/`pub(module)` per Q2; ABI/kSemaVersion bump if the persisted item flags change | +250 / −150 |
| R2 | D3: fields (`field_def` emits `VIS`), associated consts (grammar accepts the restricted forms in `impl`), traits at every naming site, type aliases, containers, mappings onto the predicate; E0449 | +250 / −60 |
| R3 | D4: `pub use` E0364/E0365, glob filtering, the value-path message; the qualified path through a re-exported package (`pub use a.b;` in `a.c`, then `a.c::h()`: "cannot find type `c`", ledger class `PKG_REEXPORT`) | +120 / −30 |
| R4 | D5: type privacy | +150 |
| R5 | D6: the two lints | +100 |
| R6 | D7: spec rules and their JSON in `tools/spec-extract/rules`, DIVERGENCES A9, `pub(#v)` antiquote values (`crate`, `super`, `self`, `in`) in the quote docs | docs only |

Each step: neighbours found close in the same commit or become squeue rows with a named reason; `logos_30` ledger shrinks monotonically and is empty at R5.

## ABI

The persisted item record (archive metadata) carries `is_pub` / `is_module_only`; R1 replaces them with the D2 value, a format change: minor version bump, `abi/logos.abi` regenerated, kSemaVersion bumped, in the R1 commit. `.abi-pub` keeps filtering by `Public`.

## Open questions (decided)

Rustc does not answer these. Each was decided as recommended (the first option).

- Q1. Is the package tree by dotted name (D1), or should a package declare its parent? Recommend by name, within one module: Logos already names packages by full dotted path (A9), and an explicit parent would be a second source of the same fact.
- Q2. `pub(module)`: keep as a Logos synonym of `pub(crate)`, or delete it (6 test items, the `pub(#v)` antiquote value `"module"`, deem mappings)? Recommend delete in R1: Rust's spelling exists, the grammar is a Rust superset, two spellings of one value is a divergence with no use. Pre-release, so no deprecation period.
- Q3. Path syntax inside `pub(in …)`: Logos dotted `pub(in a.b)` (A9), Rust's `pub(in crate::a::b)`, or both? Recommend both, resolving to the same package: dotted is the Logos path, `crate::`-rooted is the Rust form the grammar superset already promises; `super`/`self` inside the path as Rust.
- Q4. Relative paths `super::f()`, `self::f()`, `crate::a::f()` in expressions and `use`. Recommend out of scope here (they are the A9 path model, not visibility); a separate ADR if wanted.

## Acceptance

`logos_30_visibility` ledger empty; the merge tier green with `logos_30` ×1 added to it; no stdlib/conuco/deem source relies on an over-accept (census per step); spec re-extraction reproduces the edited rules.

## Risks

- R2/R3 refuse stdlib or deem code that today reads a private trait, alias or associated const across packages. The census per step finds them; the fix is the stdlib's (`pub(crate)` or `pub`), not a rule exception.
- Type privacy (R4) touches every expression type; compile-time cost is measured A/B (callgrind, one build dir) after R4.
- The deem branch uses `pub(module)` in mappings (Q2): coordinated with deem before R1.

## Out of scope

- Internal LLVM linkage for items not reachable from outside the module (rustc's effective visibilities): a codegen/size question, later.
- Q4 relative paths.
- `--emit-module` exits 0 and writes the archive when one of several files fails to parse (found by the census): a separate fix, not a visibility rule.

## Follow-ups

-, class XDEF (found by ADR 0056 R1: `Allocator::grow`'s default body refused in a user's `impl Allocator`). A body lowered away from where it is written was judged at the package that lowers it: a trait's default method and default associated const, per impl; an inherent or trait-impl associated const's value, at each reader (lowered, matched as a pattern, folded as an array length). rustc checks such a body once, in its own module, for privacy and for names. Measured by logos_30 hand programs y01..y38 (74, from an unrelated package and from another module): before, 53 failures (47 refused "private to package", 6 ran the reader's own `h` / `C`); generic fns and methods, blanket impls, consts and statics agreed (bodies checked where written already). Fix: `DefaultBodyScope` sets the package and module along with the imports, every associated const value is lowered and folded inside it (three private copies of `assoc_const_value_` deleted), and what the body declares or emits (its fn's identity, a closure) stays the lowering package's; a type reached through `Self` passes type privacy (D5) when the implementing package may name it. One row stays in the ledger, no visibility class (`y14_dflt_closure_other`, ICE of `--emit-module` with a closure in a default body and no impl); squeue `array_len_imported_const_ice` found on the way.
