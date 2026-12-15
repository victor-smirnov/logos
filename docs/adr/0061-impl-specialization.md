# ADR 0061. Impl specialization: a more specific impl overrides `default` items

Status: ACCEPTED (User: «возьмись за нее»); R0 DONE; R1, R3 DONE (532f08c3f, 44ae45783); R2 DONE (b9ba3367a, 4e88665df); R4 DONE (3391c21f6, 67a343dac); R5 CLOSED by an amendment of D2 (below): the `fallback` rule is kept; R6 DONE. Proposed (main). Direction set by User: Rust compatibility is not a goal here («совместимость с Rust не является целью. Для нормальной поддержки специализации обобщенных типов мы можем изменить семантику языка»); impls first, specialization of type definitions later («да, сначала impl»).

## Problem

Coherence refuses any two impls of one trait that may apply to one type (`trait.resolve.overlap-refused`, `SemaChecker::check_impl_overlap_`, E0119), as rustc does. So a generic impl cannot have a faster or different body for a narrower set of types:

```
impl<T: Clone> CloneInto for [T] { fn clone_into(&self, d: &mut [T]) { /* element loop */ } }
impl<T: Copy>  CloneInto for [T] { fn clone_into(&self, d: &mut [T]) { /* memcpy */ } }   // E0119 today
```

The workarounds are each worse: a second trait the caller must choose (the generic caller cannot, it only knows `T: Clone`); a metaprogram that tests `has_trait` and emits one body or the other (works only where the type is concrete at expansion); a run-time branch on `type_of::<T>()` (a cost and no static guarantee).

The compiler already carries one hand-made exception: `impl … for str` facts are `fallback` (`obl::ImplFact::fallback`) and answer only when no other impl does, because `str` is `[u8]` underneath and `impl Hash for str` must coexist with `impl<T: Hash> Hash for [T]`. That is specialization by a private rule.

C++ Memoria, the floor (Logos not worse than C++ in features), dispatches on types through class template partial specialization throughout (`TypeHash`, `DataTypeTraits`, `ValueCodec`, `DatatypeConverter`, …).

## Precedent

- C++ class template partial specialization: the most specialized matching partial specialization is chosen by partial ordering ([temp.class.order]); no `default` marker; checked at instantiation.
- Rust RFC 1210 (`#![feature(specialization)]`, nightly since, not stabilized): `default fn` / `default type` / `default const`; impls ordered by applicability-set inclusion; overlapping impls must form a chain. Known unsound: selection happens after regions are erased, so an impl distinguished by a lifetime (`impl Foo for &'static str` under `impl<T> Foo for T`) can be chosen where the borrow checker proved the other.
- rustc `#![feature(min_specialization)]` (used by std itself): the specializing impl must be "always applicable" (no repeated parameters, no lifetime constraints, bounds only on `#[rustc_specialization_trait]` traits); no `default type`.

Logos adopts the RFC 1210 shape with a soundness rule of its own (D3) in place of rustc's marker attribute. This is Logos design; DIVERGENCES gains an entry.

## Decision

D1. **`default` marks an overridable item.** In an impl, `default fn`, `default type`, `default const` may be overridden by a more specific impl (D2). An item without `default` is final: a more specific impl that defines it again is an error. A trait's own default method body is unchanged (an impl that omits the method inherits it) and is not what `default` means here. Grammar: the contextual keyword `default` before an impl item (rustc nightly syntax; `default` stays usable as an identifier).

D2. **Specialization order and the relaxed overlap rule.** Impl B *specializes* impl A (B ≺ A) when every type B applies to, A applies to as well, and not conversely:
- A's head (Self and the trait's arguments) matches B's head one-way: a substitution of A's generics alone makes A's head equal to B's (`obl::heads_unify` with only A's generics as variables);
- under that substitution, each bound of A holds assuming B's bounds (an obligation with B's where-clauses as the environment).

Two impls of one trait that overlap (today's test in `check_impl_overlap_`) are accepted iff one specializes the other; otherwise E0119 as now. The overlapping impls of one trait over any type form a CHAIN (RFC 1210): if A, B, C all apply to some type, they are totally ordered. Two overlapping impls neither of which specializes the other stay refused, with a note naming the intersection an impl would have to cover (U1).

The `fallback` facts of `impl … for str` are NOT specialization and stay a rule of their own (amended, R5). `impl Tr for str` is two facts: Rust's, about the unsized `str`, and Logos's, about the `&str` value (Logos's bare `str` names it). The second answers only when no other impl does: it is the LEAST preferred answer, the opposite of D2. Ordered by D2 it would be the most specific (`&str` is an instance of `&T`) and would take `&str: Tr` from `impl<T: Tr + ?Sized> Tr for &T`, which is where rustc takes it: `impl_spec_str_ref_blanket` (rustc's output) changes in four of nine values when the rule is folded into D2. The `fallback` facts are skipped by the overlap check, so they never enter a chain.

D3. **Selection is region-blind, so a specializing impl may not depend on regions.** Logos already treats type identity as region-blind (the RTTI uid, as `TypeId`; mono instances). Selection among overlapping impls is defined on region-erased types, and the language guarantees that this is the same answer the borrow checker reasoned with: a specializing impl B ≺ A is accepted only if B is *region-blind* relative to A:
1. B's head names no lifetime other than distinct generic lifetime parameters (no `'static`, no lifetime written twice);
2. no generic type parameter of B appears twice in its head (`impl<T> Tr for (T, T)` would compare two types up to regions);
3. B adds no outlives bound (`T: 'a`, `'a: 'b`) beyond those of A;
4. every trait bound B adds beyond A's is on a *region-blind trait*: a trait whose every impl satisfies 1–3 relative to the trait's blanket form, computed by the compiler over the impl table (not declared by an attribute, unlike rustc's `#[rustc_specialization_trait]`). Builtin rules (`Copy`, `Sized`, auto traits) are region-blind by definition of their rules; `Copy` for `&'a T` holds for every `'a`.

A refused B gets a diagnostic naming the clause (1–4) and the region or bound that distinguishes it. Impls that do not overlap anything are unaffected: their region constraints are obligations as today.

D4. **`default type` is opaque until the type is concrete.** Inside generic code — including the bodies of the same impl's `default fn`s — `<T as Tr>::Out` from a `default type` normalizes to nothing: only the trait's declared bounds on `Out` are known. It normalizes when Self and the trait arguments are concrete enough that no more specific impl can apply (at the latest, at mono). A non-`default` associated type is final and normalizes as now; a more specific impl must not redefine it. This is rustc's planned semantics for `default type`, not C++'s check-at-instantiation: errors stay at the definition (the BIR checker and sema check generic bodies, as now).

D5. **Item lookup walks the chain.** For a concrete Self and trait arguments, `obl::select` returns the MOST specific applicable impl (the chain's minimum). An item is taken from the most specific impl that defines it, walking up the chain; a `default fn` body that calls `self.other()` dispatches to the most specific `other`, as any trait call. In generic code a call still resolves through the trait's item signature; the body is chosen at mono. Metaprog `has_trait` / `has_trait_args` answer whether the bound holds and are unchanged.

D6. **Out of scope.** Specialization of type definitions (different fields or layout per argument, C++ `template<> class Foo<bool>`) is a later ADR; until then a type that needs it writes a field of type `<T as Repr>::Out` with `Repr` specialized. Function specialization (DIVERGENCES A6, `generic.spec.*`) is unchanged; whether it becomes sugar for a specialized impl is U3.

## Rows

| Row | Content | Acceptance |
|---|---|---|
| R0 | Grammar: contextual `default` before impl `fn`/`type`/`const`; AST key; sema reads it. No semantics yet: `default` on a non-overlapping impl is accepted and inert. | parse + round-trip fixtures; `default` as an identifier still parses; gate `/^peg_/` |
| R1 | D2 order + relaxed overlap check in `check_impl_overlap_`: chain accepted, non-chain refused with the intersection note; D1 finality (redefining a final item is an error). | pass: Clone/Copy slice pair, three-level chain (`T` / `Vec<T>` / `Vec<u8>`); fail: two incomparable overlapping blankets, override of a final item, non-chain triple |
| R2 | D3 region-blind check, clauses 1–4, region-blind trait computed over the impl table. | fail: one fixture per clause (`&'static str`, `(T, T)`, `T: 'static`, bound on a region-dependent trait); pass: `T: Copy` specialization over `T: Clone` |
| R3 | D5 selection: `obl::select` returns the chain minimum; item lookup walks up; mono emits the specialized body; vtables of `dyn Tr` take the specialized items. | run fixtures where right and wrong differ in output: direct call, generic call, `dyn` call, `default fn` calling an overridden sibling |
| R4 | D4 `default type` opacity in generic code; normalization once no more specific impl can apply. | fail: a generic body that relies on a `default type`'s value; pass: the same at a concrete type |
| R5 | ~~Fold `fallback` (`impl … for str`) into D2; delete `ImplFact::fallback` and its selection rule.~~ CLOSED by the D2 amendment: the rule orders the opposite way (the `&str` fact answers last), so folding it changes `&str` selection against rustc. | pass `impl_spec_str_ref_blanket` (rustc 1.98's output): `&str` through `impl<T: Tr + ?Sized> Tr for &T`, the `str` body only at `str` |
| R6 | Spec: `traits-generics.md` (`trait.resolve.overlap-refused` rewritten, new `trait.spec.*` rules), DIVERGENCES entry, ADR record. | spec lints green |

Each row is gated by tier; R1–R4 each carry an ADMIT twin for every refusal.

## Open questions

U1. **Chain or lattice.** RFC 1210 requires a chain; the "lattice" refinement (an impl for the intersection of two incomparable impls makes them acceptable) is more expressive and is what C++ partial ordering effectively allows when a more specialized partial specialization exists. Recommendation: chain in R1; lattice as a later row if a real case needs it.

U2. **`default impl` (partial impls, RFC 1210 §"default impl").** An impl that provides only some items, as a base for more specific impls. Recommendation: not now.

U3. **Function specialization (A6) as sugar.** `fn f<*T>` legs could lower to a private trait with specialized impls, giving one mechanism. Recommendation: decide after R3, with a census of A6 users.

U4. **Specialization across modules.** A specializing impl in another module than the impl it specializes is allowed when the orphan rule admits it (as RFC 1210). Adding a less specific impl upstream later may change which impl downstream code gets; the ABI spec does not record impls today, so no gate reports it (a row if needed). Recommendation: allow, as RFC 1210.
