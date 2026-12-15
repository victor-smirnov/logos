# ADR 0041. Return-position `impl Trait` is opaque at the call site

Status: ACCEPTED (User). R0, R1, R2 and R3 done (R3: one imported fixture). Implementation notes below. Implementation notes below. The semantics are Rust's, under the standing ruling "open questions resolve as Rust" (User). Only the implementation is proposed here. Closes squeue row `rpit_hidden_type_visible_admitted` (tier 4) and the matrix cluster `tests/interactions/clusters/rpit-not-opaque/` (six shapes).

## Problem

`fn mk() -> impl Area { Rect { w: 1 } }` is TRANSPARENT in Logos. `lower_fn` (sema_decl.cpp, "Resolve impl Trait return type") replaces the function's return type with the hidden type it inferred from the returns (`impl_ret_type_inferred_`). Every caller therefore sees `Rect`, and the following programs are admitted although rustc refuses them:

| shape | rustc |
|---|---|
| `mk().w`: a field of the hidden type | E0609 |
| `mk().inherent()`: an inherent method | E0599 |
| `let r: Rect = mk();`: the hidden type named | E0308 |
| `mk().clone()` with `Clone` not in the bound | E0599 / E0277 |
| `let a = mk(); let b = a; use(a)` where the hidden type is `Copy` and the bound is not | E0382 |
| `f(mk())` with `f<T: Debug>` and `Debug` not in the bound | E0277 |

The hidden type does not leak through the signature in Rust. A program that compiles against it here breaks the moment the callee's body changes.

Census: about 95 test files use RPIT; no file in stdlib, tools or examples does.

## Decision

### D1. An opaque type kind

Revised in R2: no new kind. The opaque type is a `TypeVar` with an identity and registered bounds (see Implementation), because sema already answers every question D3 asks for a bounded type variable, and the pre-mono BIR already treats one as unrevealed. It carries three parts:

- **identity**: the defining function's key, plus the position of the `impl` in its return type, plus the function's generic arguments;
- **bounds**: every trait written in `impl A + B + 'r`, with its arguments and associated-type bindings (`impl Shape<Unit = i64>`, `impl Iterator<Item = T>`). Today's `ImplTrait` keeps only the first trait's name;
- **hidden type**: the inferred type, carried along but never consulted by sema at a use site.

Two opaque types are equal iff their identities and generic arguments are equal (Rust: one opaque type per defining item, per instantiation). `Kind::ImplTrait` stays the type as written, inside the defining signature.

### D2. Inside the defining function, transparent; outside, opaque

The body is checked against the hidden type, as today, and `fi.ret_type` stays the hidden type for the body and the backend. A new field `fi.opaque_ret` holds the opaque type; the call sites' result type is `fi.opaque_ret`, with the call's generic arguments substituted.

### D3. Sema answers from the bounds

- **Method call** on an opaque receiver: only the bounds' trait methods, supertraits included. Dispatch resolves to the hidden type's impl, which the receiver's hidden type names.
- **Field access** and inherent methods: refused (E0609 / E0599).
- **Trait obligation** `Opaque: Tr`:
  - holds iff `Tr` is a bound or a supertrait of one;
  - auto traits (`Send`, `Sync`) leak the hidden type's answer, as in Rust;
  - `Copy` and `Clone` do not leak.
- **Moves** follow the bounds: not `Copy` unless `Copy` is a bound.
- **Drop** is the hidden type's drop glue (a backend fact, not a sema answer).

### D4. Reveal before the backend

The LIR a function lowers to holds types with an opaque type in them: lets, expressions, patterns and call results. Revised after R0: the reveal cannot run at the end of `lower_fn`, because a caller may be lowered before the defining function's body, when the hidden type is not known yet (R0 finding 1). The hidden types are recorded per defining function in the program (`fn key -> hidden type`, over the function's own type parameters), and mono reveals: its `subst_type` rewrites an opaque type to its hidden type, recursively and with the opaque's generic arguments substituted; a non-generic function that mentions an opaque type is cloned through that substitution instead of passed through. After mono, the BIR and codegen never see an opaque type. The generic-template borrow check that runs before mono already treats `ImplTrait` like a type variable. A hidden type may itself be another function's opaque type (`fn f() -> impl Fn() { mk() }`); the reveal iterates to a fixpoint, and a cycle is refused (Rust E0720).

The borrow check sees the hidden type. A region the bound does not capture is the open question in D5.

### D5. Regions (deferred, stated)

Rust 2024 captures every in-scope lifetime in an RPIT. Logos's RPIT has no capture list today, and `rpit-capture` (matrix 14_24) is a separate tracked cluster, so this ADR does not change regions. The opaque type carries the defining function's lifetime arguments, so a later ADR can add capture rules without changing D1.

## Steps

| row | content | acceptance |
|---|---|---|
| R0 (done) | Census under the probe `LOGOS_PROBE=rpitopaque`, which types call results as `Opaque` and reports every site that consults the hidden type: field, inherent method, obligation, move, equality. | Per-file list for the ~95 RPIT test files; each refused site checked with rustc. |
| R1 (done) | The opaque identity on `ImplTrait` (D1), the hidden-type table and mono's reveal (D4); call sites still typed with the hidden type. | Corpus unchanged (a no-op by construction). |
| R2 (done) | Call sites typed opaque (D2), with the D3 answers. | The six rpit-not-opaque shapes refused with rustc's codes; the squeue row closes; every R0 legal site admitted, and the caller-first order (R0 finding 1) admitted. |
| R3 (done) | Fixtures migrated: the R0 sites that relied on transparency are rewritten as rustc requires them. | Gate green. |

## R0 census

Probe `LOGOS_PROBE=rpitopaque` (sema_decl.cpp, `lower_fn`): the function's signature keeps the as-written `impl Trait` return type, so every caller sees today's raw `ImplTrait` regardless of order, and every sema answer that needed the hidden type becomes a diagnostic. Population: every tracked `*.logos` with a return-position `impl` (158 files: 124 tests, 34 hand copies under `src/compiler/probes`; none in stdlib, tools or examples). Each test compiled with and without the probe; 92 changed.

1. **Order dependence (a defect today).** A caller lowered before the defining function already sees the raw `ImplTrait`: `fn main() { mk().area() }` placed above `fn mk() -> impl Area` is refused ("method call: receiver is not a struct (got impl Area)"), and compiles when the order is swapped. R2 closes it; an admit fixture with the caller first lands with R2.
2. **Sites that rely on the hidden type: 8 found here, all already rowed** (a ninth, below, was missed). The six `rpit-not-opaque` shapes (field read 2, annotated `let` 2, a trait outside the bound 1, a method through the hidden iterator 1), its minimisation `interactions/min/rpit_yphZ__rpit_field`, and the squeue row `rpit_hidden_type_visible_admitted`. ⚠ The census was blind to `tests/imported`: those files were compiled with `--test`, which refuses a file with its own `fn main` in both runs, so the 17 imported files compared rc 1 with rc 1. R2's corpus run found the ninth site there: `imported/pass/impl-trait/impl-trait-return-then-generic-it2` called `use_it::<W>(&a)`, naming the hidden type (rustc E0308); R3 rewrote it as `use_it(&a)`.
3. **Every other changed site is legal Rust that R2's D3 must answer from the bounds.** Checked per site against the written bound:
   - trait method calls on the opaque receiver: 31 sites, every method in the bound (`pairs-7_45` calls `.clone()` on `impl Debug + Clone`, so the second bound counts);
   - calls of an `impl Fn` value: ~60 sites ("call to undefined function 'f'", "receiver type 'impl Fn' is not callable");
   - obligations from the bound: `impl Fn` passed where `Fn`/`FnOnce` is required (8), `impl Display`/`impl Debug` passed to fmt (3), a local trait (1), and generic argument inference through `impl Fn(T) -> U` (3);
   - associated-type bindings: `impl Shape<Unit = i64>` (`.unit()` typed i64), `impl Iterator<Item = i64>` driving `collect` / `sum` / `for` (5);
   - a hidden type that is itself an opaque type (`impl_trait_tail_if_is_value`: `f` returns `mk(1)`);
   - a nested opaque (`-> Option<impl Src>`, `-> (impl Src, i64)`).

## Implementation (R1 + R2)

R1 and R2 landed as one step: an opaque type no use site sees cannot be tested.

- **The opaque type** is a `TypeVar` named `impl Tr@<pkg::fn-signature><args>`, its key `impl#<pkg::fn-signature>#<i>` in the `struct_name` slot (`SemaChecker::is_opaque_`), the defining fn's type parameters as its `type_args`. Its bounds are registered in `current_type_bounds_` under its name (`make_opaque_`), so every sema question a bounded type variable answers (method lookup, `param_holds`, Fn calls, associated-type bindings, Copy) answers from the written bounds. A `+ Copy` bound also sets the TypeVar's `mut_ptr` slot, which the borrow checker reads.
- **Signatures**: `collect` replaces each `impl` position of a fn's or method's return type (a trait impl's method since D6) with its opaque type and keeps the written type in `SemaFuncInfo::rpit_written`; the body is checked against the written type, as before. The bounds are read where `resolve_type` meets the `impl` (`rpit_bounds_sink_`).
- **Reveal**: `lower_fn` records `LProgram::opaque_hidden` (key → the fn's type parameters, the hidden type); mono's `subst_type` reveals an opaque type, arguments substituted, recursively.
- **Bound checks**: an opaque type is rigid, not a type variable that waits for mono (`check_type_bounds`' `mentions_tv`, the obligation env).
- **Moves**: a body with a local of opaque type is flagged `MENTIONS_OPAQUE` and is borrow-checked before mono too, where the opaque type is unrevealed and moves unless `Copy` is a bound.

- **Auto traits** leak the hidden type's answer (`reveal_opaque_`); asked before the defining body is lowered, the answer is deferred to the end of lowering (`check_deferred_opaque_auto_`).

### D6. A trait method returning `impl Trait` (RPITIT), added

Rust desugars it to an associated type per method. Here the trait declaration's method returns an opaque type of the trait, keyed `impl#<pkg::Trait>::<method>#<i>`, over `Self`, the trait's and the method's type parameters, with the bounds written in the trait. A call through a bound (`M: Maker`) sees it; a call through the concrete impl sees the impl method's own opaque type (as an inherent method's). Each impl records its Self pattern and its method's opaque key in `LProgram::opaque_impls`; mono reveals the trait's opaque type by matching `Self` against the patterns (`unify_impl_target`) and revealing the impl's. A default method body keeps its own transparent return. Dyn compatibility asks for an opaque type before `Self` (a trait's opaque type has `Self` among its arguments). Closed squeue row `rpitit_hidden_type_visible_admitted`, and its neighbour: a call through a bound was refused before (`method call: receiver is not a struct (got impl Area)`), rustc admits it.

## Consequences

- **ABI:** none for stdlib (it has no RPIT); a new sparse LIR decl key `MENTIONS_OPAQUE` ("abi можно ломать", pre-release).
- **Blast radius:** every sema switch over `Kind` that may meet a call result. R1 makes `Opaque` reach only the sites R2 opts in, so R0's census decides R2's scope.
