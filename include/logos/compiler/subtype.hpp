#pragma once
// B64: variance + outlives subtype relation.
//
// `subtype(sub, sup, outlives_adj, def_variances)` decides whether `sub` is a
// subtype of `sup` — i.e. a value of type `sub` may be used in a context
// expecting `sup`. Goes beyond TypeUID equality by inspecting lifetime
// structure with per-position variance:
//   - Ref(lt, T):  Co in lt, Co in T  →  &'long T  <:  &'short T  when 'long: 'short
//   - MutRef:      Co in lt, INV in T →  &mut &'static T  NOT  <:  &mut &'a T
//   - FnPtr(P..→R) Contra in P, Co in R
//   - Tuple/Slice/Array: Co per element
//   - Struct/Enum<P..>: per-param variance from a user-supplied table; if the
//     def isn't in the table, fall back to invariant (safe default).
//
// Lifetime fragment storage is string-keyed; the outlives query is built from
// the parsed (long, short) pairs (see include/logos/compiler/outlives.hpp).

#include <string_view>
#include <vector>
#include <unordered_map>
#include <unordered_set>

#include "logos/compiler/outlives.hpp"
#include "logos/compiler/variance.hpp"
#include "logos/compiler/sema.hpp"  // LogosType, TypeRef, types_equal

namespace logos::compiler {

using OutlivesAdj =
    std::unordered_map<std::string, std::unordered_set<std::string>>;

// Forward decl — definition below.
// `permissive_empty` is forwarded to outlives() queries: true at call-site
// coercions where the caller's region inference fills in unresolved
// lifetimes; false at fn-body coercions (return, let with annotation)
// where the lifetimes are fn-scope-fixed.
bool subtype(TypeRef sub, TypeRef sup,
             const OutlivesAdj& adj,
             const DefVarianceTable& vars,
             int depth = 0,
             bool permissive_empty = true);

namespace detail {

// Structural-equality including lifetime fragments. Stronger than TypeUID
// (which is lifetime-erased). Used for invariant positions where subtype
// must collapse to equality.
//
// Elision rule: an empty lifetime on either side is treated as a wildcard
// (region inference will resolve it). Mutual outlives via the supplied
// graph also counts as equality — `'a: 'static, 'static: 'a` implies
// `'a == 'static` for Inv comparison purposes, so `&'static T` and
// `&'a T` are equal at an Inv position when both directions hold.
inline bool types_equal_with_lifetimes(TypeRef a, TypeRef b,
                                       const OutlivesAdj* adj = nullptr,
                                       bool permissive_minted = false) {
    if (!a || !b) return a == b;
    // logos-core 1.3 (nested): `_` placeholder acts as a wildcard at any
    // position — variance/subtype walks through Vec<_> ≡ Vec<i32> by
    // treating the InferredType slot as compatible with whatever it
    // meets. types_compatible already accepts the same direction; this
    // is the variance-check parallel.
    if (a.kind() == LogosType::Kind::InferredType ||
        b.kind() == LogosType::Kind::InferredType) return true;
    if (a.kind() != b.kind()) return false;
    // PROBES lteqempty_site / lteqbothempty / lteqoneempty / ltmintfresh —
    // DOOR 1 of the elided-region minting question. `""` means both "elided
    // here" and "the same region as that other elided slot"; only the minting
    // site can tell them apart. Numbers in src/compiler/PROBES.md 2026-08-31.
    auto lt_eq = [&](std::string_view x, std::string_view y) {
        // `'_` WRITTEN in a body annotation is the elided slot spelled out
        // (rustc: an inference region), not a name (#465).
        if (x == "'_") x = {};
        if (y == "'_") y = {};
        // A MINTED REGION IS AN INFERENCE VARIABLE (probe ltregall /
        // ltregallany — see probe.hpp). Unarmed both sides here are "" and
        // this lambda returns TRUE; the mint replaced "" with two distinct
        // fresh names and the equality became a refusal of the legal program
        // `swap_ref(&mut t0, &mut t1)`. Equating two minted names restores
        // exactly the unarmed answer for slots nobody wrote.
        if (logos::probe::arm_mintiv() && lt_is_minted(x) && lt_is_minted(y) &&
            (permissive_minted || logos::probe::mintiv_any())) {
            // PROBES ltrigideq / ltrigid / ltrigidany — see PROBES.md 2026-09-05a.
            const bool bx_ = current_lt_binders().count(std::string(x)) != 0;
            const bool by_ = current_lt_binders().count(std::string(y)) != 0;
            logos::probe::census("rigid.eq.arrive");
            if (x != y) {
                logos::probe::census("rigid.eq.distinct");
                if (bx_ && by_)   logos::probe::census("rigid.eq.both");
                if (bx_ != by_)   logos::probe::census("rigid.eq.one");
                if (!bx_ && !by_) logos::probe::census("rigid.eq.none");
                // LANDED 2026-09-06a — a minted name registered in
                // current_lt_binders() is a RIGID UNIVERSAL of the signature
                // under check, not an inference variable, and two distinct ones
                // are not equal. EITHER side suffices: what faces a universal
                // here is a local's fresh region, which no bound relates to it.
                if ((bx_ || by_) && !(lt_is_meet(x) || lt_is_meet(y))) {
                    last_rigid_mismatch() = {std::string(x), std::string(y)};
                    return false;
                }
            }
            if (!((lt_is_meet(x) || lt_is_meet(y)) && (bx_ || by_)))
                return true;
        }
        if (x.empty() || y.empty()) {
            (void)logos::probe::on("lteqempty_site");
            // LANDED 2026-09-02s: an EMPTY sub region is not 'static. By
            // DIRECTION — x is the sub side; the FnPtr arm below passes
            // (sup, sub) for a parameter position, so contravariance holds.
            // The return sites yield to borrow_check's 'static-return rule.
            if (x.empty() && outlives_is_static(y) && !lt_static_yield()) {
                logos::probe::census("stland.lteq");
                return false;
            }
            if (x.empty() && y.empty() && logos::probe::on("lteqbothempty"))
                return false;
            if (!(x.empty() && y.empty()) && logos::probe::on("lteqoneempty"))
                return false;
            if (logos::probe::on("ltmintfresh")) return false;
            return true;
        }
        // 2026-09-03b repair (b): a minted region IS an elided slot, so
        // `lt_static_yield()` must keep applying. ⚠ CLOSURE-minted only —
        // keyed on lt_is_minted this un-refuses three pinned fn-side `fail`
        // fixtures (measured). PROBES.md 2026-09-03b.
        if (logos::probe::arm_closmint() &&
            closure_minted_lts().count(std::string(x)) &&
            outlives_is_static(y) && lt_static_yield()) {
            logos::probe::census("clos.static.yield");
            return true;
        }
        if (x == y) return true;
        if (!adj) return false;
        // Mutual outlives → treated as equal.
        const bool eq_ = outlives(x, y, *adj, /*permissive_empty=*/false) &&
                         outlives(y, x, *adj, /*permissive_empty=*/false);
        // LANDED 2026-09-03b — THIS tail, not the rigid arm above, is where a
        // closure's minted regions refuse: the rigid arm needs a REGISTERED
        // binder and a closure registers none (PROBES.md 2026-09-03clos §4).
        // Record the pair so check_variance can name the elided slots instead
        // of printing one spelling twice.
        if (!eq_ && logos::probe::arm_closmint() &&
            (closure_minted_lts().count(std::string(x)) ||
             closure_minted_lts().count(std::string(y))))
            last_rigid_mismatch() = {std::string(x), std::string(y)};
        return eq_;
    };
    using K = LogosType::Kind;
    switch (a.kind()) {
        case K::Ref:
        case K::MutRef: {
            if (!lt_eq(a.lifetime(), b.lifetime())) return false;
            return types_equal_with_lifetimes(a.pointee(), b.pointee(), adj, permissive_minted);
        }
        case K::Ptr:
            return types_equal_with_lifetimes(a.pointee(), b.pointee(), adj, permissive_minted);
        case K::Tuple: {
            auto ae = a.tuple_elems();
            auto be = b.tuple_elems();
            if (ae.size() != be.size()) return false;
            for (size_t i = 0; i < ae.size(); ++i)
                if (!types_equal_with_lifetimes(ae[i], be[i], adj, permissive_minted)) return false;
            return true;
        }
        case K::Array:
        case K::Slice:
            // PROBES ltsliceeq / ltslicelt — `&[T]` is its OWN KIND carrying
            // its own region, and this arm has only ever compared the ELEMENT
            // type. TWIN of the Slice arm in `subtype` (rule 18) and it runs
            // FIRST: subtype's head calls this, so an arm added there alone is
            // never reached.
            if ((logos::probe::on("ltsliceeq") || logos::probe::on("ltslicelt")) &&
                a.kind() == K::Slice && !lt_eq(a.lifetime(), b.lifetime()))
                return false;
            return types_equal_with_lifetimes(a.elem(), b.elem(), adj, permissive_minted);
        case K::AssocType: {
            // B88: AssocType (e.g. T::Item<'a>) — compare trait/name/base
            // plus GAT lifetime_args. Two `T::Item<'a>` and `T::Item<'b>`
            // are NOT equal under lifetimes; the existing TypeUID erases
            // them.
            if (a.trait_name() != b.trait_name()) return false;
            if (a.assoc_type_name() != b.assoc_type_name()) return false;
            if (!types_equal_with_lifetimes(a.assoc_base(), b.assoc_base(), adj, permissive_minted))
                return false;
            auto ag = a.gat_args();
            auto bg = b.gat_args();
            if (ag.size() != bg.size()) return false;
            for (size_t i = 0; i < ag.size(); ++i)
                if (!types_equal_with_lifetimes(ag[i], bg[i], adj, permissive_minted)) return false;
            auto alts = a.lifetime_args();
            auto blts = b.lifetime_args();
            if (alts.size() != blts.size()) return false;
            for (size_t i = 0; i < alts.size(); ++i)
                if (!lt_eq(alts[i], blts[i])) return false;
            return true;
        }
        case K::FnPtr:
        case K::Closure: {
            // B81: types_equal_with_lifetimes must recurse through FnPtr to
            // see the inner Ref's lifetime. Previously fell through to the
            // default (TypeUID), which is lifetime-erased — so two FnPtrs
            // differing only by an inner Ref's lifetime were collapsed,
            // and the surrounding subtype check skipped the variance.
            auto ap = a.closure_params();
            auto bp = b.closure_params();
            if (ap.size() != bp.size()) return false;
            // A parameter position is CONTRA — the directional arm of
            // `lt_eq` must see (sup, sub) there.
            for (size_t i = 0; i < ap.size(); ++i)
                if (!types_equal_with_lifetimes(bp[i], ap[i], adj, permissive_minted)) return false;
            // An elided OUTPUT region of a fn-pointer type is a binder.
            const bool saved_yield = lt_static_yield();
            lt_static_yield() = true;
            const bool ret_ok = types_equal_with_lifetimes(a.closure_ret(), b.closure_ret(), adj, permissive_minted);
            lt_static_yield() = saved_yield;
            return ret_ok;
        }
        case K::Struct:
        case K::ZonedStruct:
        case K::Enum: {
            if (a.struct_name() != b.struct_name() &&
                a.enum_name()   != b.enum_name()) return false;
            if (a.pkg_name() != b.pkg_name()) return false;
            auto ata = a.type_args();
            auto bta = b.type_args();
            if (ata.size() != bta.size()) return false;
            for (size_t i = 0; i < ata.size(); ++i)
                if (!types_equal_with_lifetimes(ata[i], bta[i], adj, permissive_minted)) return false;
            auto alts = a.lifetime_args();
            auto blts = b.lifetime_args();
            // Bare `P` and all-empty `P<''>` are two spellings of one elided
            // type; bare vs a NAMED region keeps its answer. PROBES.md
            // 2026-09-01n §6 (the wide form un-refused a pinned program).
            {
                auto all_empty = [](const auto& v) {
                    for (auto& l : v) if (!l.empty()) return false;
                    return true;
                };
                if (alts.empty() != blts.empty() &&
                    all_empty(alts) && all_empty(blts)) return true;
            }
            // #465: a BARE `P` in a body annotation is the elided spelling of
            // every slot — inference variables, as an elided `&`'s region is.
            // It pairs slot by slot as elided against the other side's names
            // (lt_eq's empty rule, 'static direction included). This used to
            // be refused, which pinned `ex2d-push-inference-variable-2` at its
            // LEGAL `let` (09-01n §6); the BIR checker refuses the push.
            if (alts.empty() && !blts.empty()) alts.assign(blts.size(), std::string{});
            else if (blts.empty() && !alts.empty()) blts.assign(alts.size(), std::string{});
            if (alts.size() != blts.size()) return false;
            for (size_t i = 0; i < alts.size(); ++i)
                if (!lt_eq(alts[i], blts[i])) return false;
            return true;
        }
        case K::TraitObject:
        case K::UnsizedDyn:
        case K::DstRef:
            // A trait object is INVARIANT in its trait's arguments and bindings
            // (`dyn Fn(&'a T) -> &'b U`, `dyn Tr<&'a T>`), as rustc has it.
            if (a.kind() != K::DstRef && b.kind() == a.kind()) {
                auto inv = [&](const std::vector<TypeRef>& x, const std::vector<TypeRef>& y) {
                    if (x.size() != y.size()) return true;   // the shape is types_equal's below
                    for (size_t i = 0; i < x.size(); ++i)
                        if (!types_equal_with_lifetimes(x[i], y[i], adj, permissive_minted) ||
                            !types_equal_with_lifetimes(y[i], x[i], adj, permissive_minted)) return false;
                    return true;
                };
                if (!inv(a.type_args(), b.type_args()) || !inv(a.gat_args(), b.gat_args())) return false;
                if (a.kind() == K::UnsizedDyn) return types_equal(a, b);
            }
            // PROBES ltdyneq / ltdynlt — `&dyn Tr` and `&DstStruct` are their
            // own KINDS carrying their own region and have never had an arm
            // here: they fall to lifetime-ERASED TypeUID identity. TWIN of the
            // arm added in `subtype`, and it runs first.
            if ((logos::probe::on("ltdyneq") || logos::probe::on("ltdynlt")) &&
                !lt_eq(a.lifetime(), b.lifetime()))
                return false;
            [[fallthrough]];
        default:
            // Primitives + TypeVar + closures + etc.: identity via TypeUID
            // is sufficient (no lifetime fragments to disagree on).
            return types_equal(a, b);
    }
}

// Subtype a position with variance v.
inline bool subtype_at(Variance v, TypeRef sub, TypeRef sup,
                       const OutlivesAdj& adj,
                       const DefVarianceTable& vars,
                       int depth,
                       bool permissive_empty)
{
    switch (v) {
        case Variance::BiVar:  return true;
        case Variance::Co:     return subtype(sub, sup, adj, vars, depth + 1, permissive_empty);
        case Variance::Contra: return subtype(sup, sub, adj, vars, depth + 1, permissive_empty);
        case Variance::Inv:    return types_equal_with_lifetimes(sub, sup, &adj,
                                                                 permissive_empty);
    }
    return false;
}

inline bool lifetime_at(Variance v,
                        std::string_view sub_lt,
                        std::string_view sup_lt,
                        const OutlivesAdj& adj,
                        bool permissive_empty)
{
    if (sub_lt == "'_") sub_lt = {};
    if (sup_lt == "'_") sup_lt = {};
    switch (v) {
        case Variance::BiVar: return true;
        case Variance::Co:    return outlives(sub_lt, sup_lt, adj, permissive_empty);
        case Variance::Contra: return outlives(sup_lt, sub_lt, adj, permissive_empty);
        // PROBES ltinvarm_site / ltinvempty_site / ltinvempty — DOOR 2, and
        // the census says it is nearly dead: 9 arrivals, 0 with an empty side.
        // src/compiler/PROBES.md 2026-08-31.
        case Variance::Inv: {
            (void)logos::probe::on("ltinvarm_site");
            // A meet token at an invariant position is EQUAL to a region it outlives and that outlives it.
            if (lt_is_meet(sub_lt) || lt_is_meet(sup_lt))
                return outlives(sub_lt, sup_lt, adj, false) && outlives(sup_lt, sub_lt, adj, false);
            // A MINTED REGION IS AN INFERENCE VARIABLE — the same fact as in
            // `lt_eq` above, at the OTHER equality site (rule 3: one name, and
            // both sites it is asked at).
            if (logos::probe::arm_mintiv() &&
                lt_is_minted(sub_lt) && lt_is_minted(sup_lt) &&
                (permissive_empty || logos::probe::mintiv_any())) {
                // PROBES ltrigidinv / ltrigid / ltrigidany — PROBES.md 2026-09-05a.
                const bool bs_ = current_lt_binders().count(std::string(sub_lt)) != 0;
                const bool bp_ = current_lt_binders().count(std::string(sup_lt)) != 0;
                logos::probe::census("rigid.inv.arrive");
                if (sub_lt != sup_lt) {
                    logos::probe::census("rigid.inv.distinct");
                    if (bs_ && bp_)   logos::probe::census("rigid.inv.both");
                    if (bs_ != bp_)   logos::probe::census("rigid.inv.one");
                    if (!bs_ && !bp_) logos::probe::census("rigid.inv.none");
                    if (bs_ || bp_) {
                        last_rigid_mismatch() = {std::string(sub_lt), std::string(sup_lt)};
                        return false;
                    }
                }
                return true;
            }
            if (sub_lt.empty() || sup_lt.empty()) {
                (void)logos::probe::on("ltinvempty_site");
                if (logos::probe::on("ltmintfresh")) return false;
                if (logos::probe::on("ltinvempty")) return false;
            }
            const bool ieq_ = outlives_norm(sub_lt) == outlives_norm(sup_lt);
            // LANDED 2026-09-03b — the INVARIANT twin of the lt_eq tail (rule 3:
            // one name, and both sites it is asked at). `*q = r` between two
            // closure parameters refuses HERE.
            if (!ieq_ && logos::probe::arm_closmint() &&
                (closure_minted_lts().count(std::string(sub_lt)) ||
                 closure_minted_lts().count(std::string(sup_lt))))
                last_rigid_mismatch() = {std::string(sub_lt), std::string(sup_lt)};
            return ieq_;
        }
    }
    return false;
}

// The type names a struct with type arguments (or a callable/trait object) somewhere inside it.
inline bool names_generic_struct(TypeRef t, int depth = 0) {
    if (!t || depth > 32) return false;
    using K = LogosType::Kind;
    switch (t.kind()) {
        case K::Struct: case K::ZonedStruct: return !t.type_args().empty();
        case K::Ref: case K::MutRef: case K::Ptr: return names_generic_struct(t.pointee(), depth + 1);
        case K::Array: case K::Slice: return names_generic_struct(t.elem(), depth + 1);
        case K::Tuple:
            for (auto x : t.tuple_elems()) if (names_generic_struct(x, depth + 1)) return true;
            return false;
        case K::Enum:
            for (auto x : t.type_args()) if (names_generic_struct(x, depth + 1)) return true;
            return false;
        case K::FnPtr: case K::FnItem: case K::Closure: case K::TraitObject: return true;
        default: return false;
    }
}

} // namespace detail

// Definition.
//
// Semantics: returns true when `sub` is variance-compatible with `sup` as far
// as LIFETIME STRUCTURE goes. Caller is responsible for the structural /
// kind-level compatibility check (e.g. via types_compatible) — this function
// only enforces the additional variance constraints that types_compatible
// (a lifetime-erased check) cannot see.
//
// Concretely: returns false only when sub/sup share a kind that has a
// variance rule and the lifetime-aware structure disagrees.
inline bool subtype(TypeRef sub, TypeRef sup,
                    const OutlivesAdj& adj,
                    const DefVarianceTable& vars,
                    int depth,
                    bool permissive_empty)
{
    if (depth > 64) return true;  // give up gracefully — caller has compat
    if (!sub || !sup) return true;
    using K = LogosType::Kind;
    if (detail::types_equal_with_lifetimes(sub, sup, &adj, permissive_empty)) return true;

    // A CROSS-KIND COERCION types_compatible admits is asked the rule of the kind it LANDS in; the exit below waved
    // each through with no pointee variance (nllmoves.R14). ⚠ Only at a strict site (return, let, impl item): a call
    // argument's raw-pointer regions and a struct literal's field regions arrive uninstantiated. ⚠ Not where the
    // types name a generic struct: Vec/Box read invariant in the variance table, Rust's are covariant.
    // PROBES.md 2026-09-14b-ptrcoerceland.
    if (!permissive_empty && (sub.kind() == K::Ref || sub.kind() == K::MutRef) && sup.kind() == K::Ptr &&
        sub.pointee() && sup.pointee()) {
        TypeRef sp = sub.pointee();
        if (sp.kind() == K::Array && sup.pointee().kind() != K::Array && sp.elem()) sp = sp.elem();  // array decay
        if (detail::names_generic_struct(sp) || detail::names_generic_struct(sup.pointee())) return true;
        if (sup.mut_ptr())  // the Ptr arm's own invariance test
            return detail::types_equal_with_lifetimes(sp, sup.pointee(), &adj, permissive_empty);
        return subtype(sp, sup.pointee(), adj, vars, depth + 1, permissive_empty);
    }
    if (!permissive_empty && sub.kind() == K::MutRef && sup.kind() == K::Ref && sub.pointee() && sup.pointee())
        return detail::names_generic_struct(sub.pointee()) || detail::names_generic_struct(sup.pointee()) ||
               subtype(sub.pointee(), sup.pointee(), adj, vars, depth + 1, permissive_empty);  // pointee only
    // Other different kinds (IntLit → i32, …): the caller's compat check handles them.
    //
    // EXCEPT FnItem → FnPtr. sema.hpp declares the rule this exit broke:
    // "every Kind::FnPtr check in sema/mono/mlir-gen also accepts
    // Kind::FnItem" (is_fn_value_kind), because a FnItem carries the very
    // same closure_params / closure_ret. This function was the one site that
    // never got it, so a fn ITEM auto-coerced to a fn POINTER left through
    // this `return true` and the FnPtr arm below — contra in params, co in
    // ret, already written — was dead for every fn-item value in the
    // language. Measured 2026-09-08 on the unmodified binary: SEVEN
    // positions (call arg, let-init, struct field, fn return, tuple elem,
    // array elem, and the contravariant param direction) all admitted
    // `fn(&'a S) -> &'a S` where `fn(&S) -> &'static S` was demanded.
    if (!(LogosType::is_fn_value_kind(sub.kind()) &&
          LogosType::is_fn_value_kind(sup.kind())) &&
        sub.kind() != sup.kind())
        return true;

    switch (sub.kind()) {
        case K::Ref: {
            // Co in lifetime, Co in pointee.
            if (!detail::lifetime_at(Variance::Co, sub.lifetime(), sup.lifetime(), adj, permissive_empty))
                return false;
            return subtype(sub.pointee(), sup.pointee(), adj, vars, depth + 1, permissive_empty);
        }
        case K::MutRef: {
            // Co in lifetime, Inv in pointee.
            if (!detail::lifetime_at(Variance::Co, sub.lifetime(), sup.lifetime(), adj, permissive_empty))
                return false;
            return detail::types_equal_with_lifetimes(sub.pointee(), sup.pointee(), &adj,
                                                      permissive_empty);
        }
        case K::Ptr: {
            // B84: raw pointer variance:
            //   *const T — Co in pointee (matches Rust)
            //   *mut T   — Inv in pointee
            // Both: no lifetime tracking on Ptr itself.
            if (sub.mut_ptr() != sup.mut_ptr())  // `*mut T` -> `*const U` drops write permission: pointee Co, at a strict site
                return permissive_empty || !sub.mut_ptr() || detail::names_generic_struct(sub.pointee()) ||
                       subtype(sub.pointee(), sup.pointee(), adj, vars, depth + 1, permissive_empty);
            if (sub.mut_ptr())
                return detail::types_equal_with_lifetimes(sub.pointee(), sup.pointee(), &adj,
                                                          permissive_empty);
            return subtype(sub.pointee(), sup.pointee(), adj, vars, depth + 1, permissive_empty);
        }
        case K::Tuple: {
            auto se = sub.tuple_elems();
            auto pe = sup.tuple_elems();
            if (se.size() != pe.size()) return true;  // shape diff → compat
            for (size_t i = 0; i < se.size(); ++i)
                if (!subtype(se[i], pe[i], adj, vars, depth + 1, permissive_empty)) return false;
            return true;
        }
        case K::Array:
        case K::Slice:
            // PROBES ltslicevar / ltslicelt — the variance half of the same
            // missing observation: the Slice's own region is never compared.
            if ((logos::probe::on("ltslicevar") || logos::probe::on("ltslicelt")) &&
                sub.kind() == K::Slice &&
                !detail::lifetime_at(Variance::Co, sub.lifetime(), sup.lifetime(),
                                     adj, permissive_empty))
                return false;
            // `&mut [T]` is invariant in T, as `&mut T` is.
            if (sup.kind() == K::Slice && sup.mut_ptr())
                return detail::types_equal_with_lifetimes(sub.elem(), sup.elem(), &adj, permissive_empty);
            return subtype(sub.elem(), sup.elem(), adj, vars, depth + 1, permissive_empty);
        case K::Struct:
        case K::ZonedStruct: {
            if (sub.struct_name() != sup.struct_name()) return true;
            if (sub.pkg_name() != sup.pkg_name()) return true;
            std::string key = std::string(sub.pkg_name()) + (sub.pkg_name().empty() ? "" : ".")
                            + std::string(sub.struct_name());
            auto vit = vars.find(key);
            const VarianceMap* vm = (vit == vars.end()) ? nullptr : &vit->second;
            auto var_for = [&](size_t i, bool is_lifetime) -> Variance {
                (void)i; (void)is_lifetime;
                if (!vm) return Variance::Co;
                std::string ikey = (is_lifetime ? "@" : "#") + std::to_string(i);
                auto it = vm->find(ikey);
                if (it != vm->end()) return it->second;
                return Variance::Co;
            };
            auto sta = sub.type_args();
            auto pta = sup.type_args();
            if (sta.size() != pta.size()) return true;
            for (size_t i = 0; i < sta.size(); ++i) {
                if (!detail::subtype_at(var_for(i, false), sta[i], pta[i], adj, vars, depth + 1, permissive_empty))
                    return false;
            }
            auto sl = sub.lifetime_args();
            auto pl = sup.lifetime_args();
            if (sl.empty() && !pl.empty()) {
                logos::probe::census("st.struct.bare_vs_args");
                if (logos::probe::on("stbareargs"))
                    sl.assign(pl.size(), std::string{});
                // PROBE stlandbare: only where the sup names 'static.
                if (logos::probe::on("stlandbare"))
                    for (auto& l : pl)
                        if (outlives_is_static(l)) {
                            logos::probe::census("stland.bare.struct");
                            sl.assign(pl.size(), std::string{});
                            break;
                        }
            }
            if (sl.size() != pl.size()) return true;
            for (size_t i = 0; i < sl.size(); ++i) {
                if (!detail::lifetime_at(var_for(i, true), sl[i], pl[i], adj, permissive_empty))
                    return false;
            }
            return true;
        }
        case K::Enum: {
            if (sub.enum_name() != sup.enum_name()) return true;
            if (sub.pkg_name() != sup.pkg_name()) return true;
            // Per declared parameter, as for a struct: an enum whose payload
            // holds `&mut T` is invariant in T.
            std::string key = std::string(sub.pkg_name()) + (sub.pkg_name().empty() ? "" : ".")
                            + std::string(sub.enum_name());
            auto vit = vars.find(key);
            const VarianceMap* vm = (vit == vars.end()) ? nullptr : &vit->second;
            auto var_for = [&](size_t i, bool is_lifetime) -> Variance {
                if (!vm) return Variance::Co;
                auto it = vm->find((is_lifetime ? "@" : "#") + std::to_string(i));
                return it != vm->end() ? it->second : Variance::Co;
            };
            auto sta = sub.type_args();
            auto pta = sup.type_args();
            if (sta.size() != pta.size()) return true;
            for (size_t i = 0; i < sta.size(); ++i)
                if (!detail::subtype_at(var_for(i, false), sta[i], pta[i], adj, vars, depth + 1, permissive_empty))
                    return false;
            auto sl = sub.lifetime_args();
            auto pl = sup.lifetime_args();
            if (sl.empty() && !pl.empty()) {
                logos::probe::census("st.enum.bare_vs_args");
                if (logos::probe::on("stbareargs"))
                    sl.assign(pl.size(), std::string{});
                // PROBE stlandbare: only where the sup names 'static.
                if (logos::probe::on("stlandbare"))
                    for (auto& l : pl)
                        if (outlives_is_static(l)) {
                            logos::probe::census("stland.bare.enum");
                            sl.assign(pl.size(), std::string{});
                            break;
                        }
            }
            if (sl.size() != pl.size()) return true;
            for (size_t i = 0; i < sl.size(); ++i)
                if (!detail::lifetime_at(var_for(i, true), sl[i], pl[i], adj, permissive_empty))
                    return false;
            return true;
        }
        case K::FnPtr:
        case K::FnItem:
        case K::Closure: {
            // Contra in params, Co in ret. Closure shares the same variance
            // shape as FnPtr — param/ret accessors are uniform, and FnItem
            // carries the same two slots (sema.hpp Kind::FnItem).
            auto sp = sub.closure_params();
            auto pp = sup.closure_params();
            if (sp.size() != pp.size()) return true;
            for (size_t i = 0; i < sp.size(); ++i)
                if (!subtype(pp[i], sp[i], adj, vars, depth + 1, permissive_empty)) return false;
            return subtype(sub.closure_ret(), sup.closure_ret(), adj, vars, depth + 1, permissive_empty);
        }
        case K::AssocType: {
            // B88: GAT lifetime args must match (Inv by default — GAT lt
            // variance isn't user-controllable). Type args follow Co.
            if (sub.trait_name() != sup.trait_name()) return true;
            if (sub.assoc_type_name() != sup.assoc_type_name()) return true;
            if (!subtype(sub.assoc_base(), sup.assoc_base(), adj, vars, depth + 1, permissive_empty))
                return false;
            auto sg = sub.gat_args();
            auto pg = sup.gat_args();
            if (sg.size() != pg.size()) return true;
            for (size_t i = 0; i < sg.size(); ++i)
                if (!subtype(sg[i], pg[i], adj, vars, depth + 1, permissive_empty)) return false;
            auto sl = sub.lifetime_args();
            auto pl = sup.lifetime_args();
            if (sl.size() != pl.size()) return true;
            for (size_t i = 0; i < sl.size(); ++i)
                if (!detail::lifetime_at(Variance::Inv, sl[i], pl[i], adj, permissive_empty))
                    return false;
            return true;
        }
        case K::TraitObject:
        case K::UnsizedDyn:
        case K::DstRef: {
            // The trait's arguments and bindings: invariant (detail::types_equal_with_lifetimes).
            if (sub.kind() != K::DstRef && sub.kind() == sup.kind()) {
                auto ta = sub.type_args(), pa = sup.type_args(), tg = sub.gat_args(), pg = sup.gat_args();
                for (size_t i = 0; i < ta.size() && i < pa.size(); ++i)
                    if (!detail::subtype_at(Variance::Inv, ta[i], pa[i], adj, vars, depth, permissive_empty)) return false;
                for (size_t i = 0; i < tg.size() && i < pg.size(); ++i)
                    if (!detail::subtype_at(Variance::Inv, tg[i], pg[i], adj, vars, depth, permissive_empty)) return false;
            }
            // PROBES ltdynvar / ltdynlt — variance half; both kinds fall to
            // `default: true` today, so `&'static dyn Tr` accepts any region.
            if ((logos::probe::on("ltdynvar") || logos::probe::on("ltdynlt")) &&
                !detail::lifetime_at(Variance::Co, sub.lifetime(), sup.lifetime(),
                                     adj, permissive_empty))
                return false;
            return true;
        }
        default:
            return true;
    }
}

} // namespace logos::compiler
