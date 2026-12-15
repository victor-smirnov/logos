// Auto trait satisfaction engine.
//
// is_auto_trait_satisfied recursively checks whether a concrete type satisfies
// an auto trait (e.g. "Send" or "Sync") based on its structural composition.
//
// Rules:
//   Scalar types (iN/uN/fN/bool/unit/never/fn-ptr): always satisfied.
//   *mut T, *const T: never satisfied unless an explicit unsafe impl exists.
//   &T:             satisfied iff T: Sync  (for both Send and Sync).
//   &mut T:         Send iff T: Send;  Sync iff T: Sync.
//   Struct/ZonedStruct: explicit unsafe impl  OR  every field satisfies.
//   Enum:           explicit unsafe impl  OR  every variant field satisfies.
//   Array/Slice:    element type must satisfy.
//   Tuple:          every element must satisfy.
//   TypeVar:        satisfied iff bounds contain the trait name.
//   TraitObject / UnsizedDyn: trait_object_auto (the `+ Send` / `+ Sync` bits,
//                   or the trait's supertraits).
//   Slice / DstRef: fat_ptr_auto (the pointer form's rule over its pointee).
//   Other (Closure, ...): conservative false.

#include "sema_impl.hpp"

namespace logos::compiler {

using Kind = LogosType::Kind;

// #438: the four markers this engine special-cases are LANG ITEMS
// (logos.lang.marker::{Send,Sync,Unpin,Fst}); `impl_trait_id` resolves each to
// the one identity the impl registry is keyed by (and, in a build with no
// stdlib, to a root id the same call produces for the bound's spelling), so a
// user's own `auto trait Send` gets the structural rule and none of the
// reference/pointer rules written for the marker.
void SemaChecker::check_deferred_opaque_auto_() {
    auto pending = std::move(deferred_opaque_auto_);
    deferred_opaque_auto_.clear();
    for (auto& d : pending) {
        StrSet visited;
        TypeRef h = reveal_opaque_(d.opaque);
        if (!h || is_auto_trait_satisfied(h, d.trait, visited)) continue;
        result_.diags.push_back(std::move(d.diag));
    }
}

bool SemaChecker::is_auto_trait_satisfied(
    TypeRef tv,
    std::string_view trait_name,
    StrSet& visited)
{
    if (!tv) return true;
    if (tv.kind() == Kind::Error) return true;

    const DefId auto_trait_id = impl_trait_id(trait_name);
    const DefId kSend  = impl_trait_id("Send");
    const DefId kSync  = impl_trait_id("Sync");
    const DefId kUnpin = impl_trait_id("Unpin");
    const DefId kFst   = impl_trait_id("Fst");

    // Cycle guard — prevents infinite recursion on recursive types.
    auto cycle_key = type_str(tv) + "::" + std::to_string(auto_trait_id.v);
    if (visited.count(cycle_key)) return true;
    visited.insert(cycle_key);
    // ADR 0030 S9b row 2: the impl of this auto trait for `ty` by the owner's
    // identity — an exact Self first, else a Self pattern (`impl<T> Send for
    // W<T>`); a negative impl answers too.
    auto find_impl = [&](TypeRef ty) -> const SemaImplInfo* {
        const SemaImplInfo* by_pattern = nullptr;
        for (auto* info : impls_for_(trait_name, ty)) {
            TypeRef st = info->self_type ? info->self_type : info->target_typeref;
            if (!st) continue;
            if (types_equal(st, ty)) return info;
            if (!by_pattern && self_pattern_match_(st, ty)) by_pattern = info;
        }
        return by_pattern;
    };
    // Check explicit impl (positive or negative) for one of the candidate keys.
    // Returns: 1 = positive (accept), 0 = no match, -1 = negative (reject).
    auto check_impl_for_struct = [&](TypeRef ty) -> int {
        const SemaImplInfo* info = find_impl(ty);
        if (!info) return 0;
        if (info->is_negative) return -1;
        // Positive impl. If it's a generic-target impl with type params, honour
        // the bounds: each impl type param must satisfy its declared bounds
        // when substituted with the corresponding query type arg.
        if (!info->impl_type_params.empty() && info->target_typeref &&
            !ty.type_args().empty()) {
            // Build subst: pattern TypeVar name → query type arg.
            StrMap<TypeRef> subst;
            auto pattern_args = TypeRef(info->target_typeref).type_args();
            size_t n = std::min(pattern_args.size(), ty.type_args().size());
            for (size_t j = 0; j < n; ++j) {
                if (pattern_args[j] && TypeRef(pattern_args[j]).kind() == Kind::TypeVar)
                    subst[std::string(TypeRef(pattern_args[j]).type_var_name())]
                        = ty.type_args()[j];
            }
            // For each impl type param, check each bound that names an auto trait.
            for (auto& tp : info->impl_type_params) {
                auto sit = subst.find(tp.name);
                if (sit == subst.end()) continue;
                for (auto& b : tp.bounds) {
                    const SemaTraitInfo* bti = trait_info(b.trait_def);
                    if (!bti || !bti->is_auto) continue;
                    if (!is_auto_trait_satisfied(sit->second, b.trait_name, visited)) {
                        if (last_offender_.field_name.empty())
                            last_offender_ = {tp.name, sit->second};
                        return -1;
                    }
                }
            }
        }
        return 1;
    };

    // A generic ADT instance's parameter -> argument map (`Option<i64>`: T -> i64).
    auto instance_subst = [&](const std::vector<TypeParam>& tps) {
        SemaSubst m;
        auto args = tv.type_args();
        for (size_t j = 0; j < std::min(args.size(), tps.size()); ++j) m[tps[j].name] = args[j];
        return m;
    };
    // Send / Sync of a fat pointer over what it points at (`&[T]`, `Box<[T]>`,
    // `&S<dyn Tr>`): `&` asks Sync, `&mut` and `Box` the trait itself, `Arc`
    // both; `Rc` and a raw pointer are neither.
    auto fat_ptr_auto = [&](TypeRef pointee, TypeRef ptr, TypeRef::OwningKind own) -> bool {
        using O = TypeRef::OwningKind;
        if (ptr.raw_fat()) return false;
        switch (own) {
        case O::Borrow: return is_auto_trait_satisfied(pointee, ptr.mut_ptr() && auto_trait_id == kSend ? "Send" : "Sync", visited);
        case O::Box:    return is_auto_trait_satisfied(pointee, trait_name, visited);
        case O::Arc:    return is_auto_trait_satisfied(pointee, "Send", visited) && is_auto_trait_satisfied(pointee, "Sync", visited);
        default:        return false;
        }
    };
    // `trait Tr: Sync` makes `dyn Tr` Sync: the object's trait reaches the marker
    // through its supertraits (the obligation env's `dyn Tr: Tr` rule).
    bool sup_send = false, sup_sync = false;
    if (tv.kind() == Kind::TraitObject || tv.kind() == Kind::UnsizedDyn) {
        TypeRef ud = tv.kind() == Kind::UnsizedDyn ? tv : TypeRef(pool_->alloc(unsized_dyn_builder(tv)));
        const obl::Env& e = obl_env_();
        sup_send = kSend && e.object_implements(ud, defs_.path(kSend));
        sup_sync = kSync && e.object_implements(ud, defs_.path(kSync));
    }
    if (auto o = trait_object_auto(tv, auto_trait_id == kSend ? "Send" : auto_trait_id == kSync ? "Sync"
                                       : auto_trait_id == kUnpin ? "Unpin" : auto_trait_id == kFst ? "Fst" : "",
                                   sup_send, sup_sync))
        return *o;
    switch (tv.kind()) {
    // ── Scalars and fn-ptr: always Send + Sync ─────────────────────────────
    case Kind::Void:
    case Kind::Str:
    case Kind::Bool:
    case Kind::I8:  case Kind::I16:  case Kind::I32:  case Kind::I64:
    case Kind::U8:  case Kind::U16:  case Kind::U32:  case Kind::U64:
    case Kind::I24: case Kind::U24:  case Kind::I56:  case Kind::U56:
    case Kind::I128: case Kind::U128:
    case Kind::Usize: case Kind::Isize: case Kind::Char:
    case Kind::F32: case Kind::F64:
    case Kind::IntLit: case Kind::FloatLit:
        return true;

    // Fn items/pointers: satisfied for Send/Sync/Unpin (code identity is
    // process-global), NOT for Fst (a code address in a dumpable block is
    // meaningless in another address space).
    case Kind::FnItem:
    case Kind::FnPtr:
        return auto_trait_id != kFst;

    // ── Unpin: default-TRUE world (Rust semantics) ──────────────────────────
    // Everything is Unpin unless it (transitively) stores a PhantomPinned,
    // is a #[pinned] arena-resident type, or carries an explicit negative
    // impl. Pointers/references are ALWAYS Unpin (the pointee's pin-ness
    // doesn't infect the pointer — Rust's rule). Handled before the
    // Send/Sync-shaped cases below.
    case Kind::Ptr: {
        if (auto_trait_id == kUnpin) {
            auto* info0 = find_impl(tv);
            if (info0 && info0->is_negative) return false;
            return true;
        }
        auto* info = find_impl(tv);
        if (info) return !info->is_negative;
        return false;
    }

    // ── Shared reference &T: Send iff T:Sync; Sync iff T:Sync ──────────────
    case Kind::Ref:
        if (auto_trait_id == kUnpin) return true;   // &T is always Unpin
        if (auto_trait_id == kFst) return false;    // references are never
                                                  // relocation-safe (no opt-in)
        return is_auto_trait_satisfied(tv.pointee(), "Sync", visited);

    // ── Mutable reference &mut T: Send iff T:Send; Sync iff T:Sync ─────────
    case Kind::MutRef:
        if (auto_trait_id == kUnpin) return true;   // &mut T is always Unpin
        if (auto_trait_id == kFst) return false;    // never relocation-safe
        if (auto_trait_id == kSend)
            return is_auto_trait_satisfied(tv.pointee(), "Send", visited);
        else
            return is_auto_trait_satisfied(tv.pointee(), "Sync", visited);

    // ── TypeVar: satisfied if bound list includes the trait ─────────────────
    case Kind::TypeVar: {
        // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the signature being
        // checked — see SemaChecker::normalize_assoc_eq for the full ground.
        auto it = current_type_bounds_.find(std::string(tv.type_var_name()));
        if (it != current_type_bounds_.end()) {
            for (auto& b : it->second) {
                // #438: the bound's own identity, captured where it was
                // written — a spelling match would accept a homonym's bound.
                DefId bid = b.trait_def ? b.trait_def : impl_trait_id(b.trait_name);
                if (bid == auto_trait_id) return true;
            }
        }
        // ADR 0041 D3: an opaque type's auto traits are its hidden type's (Rust leaks them).
        if (is_opaque_(tv)) {
            if (TypeRef h = reveal_opaque_(tv)) return is_auto_trait_satisfied(h, trait_name, visited);
            if (!bounds_probe_)
                deferred_opaque_auto_.push_back({tv, std::string(trait_name),
                    Diag{Diag::Level::Error, ctx_,
                         std::format("type '{}' does not satisfy auto trait '{}': its hidden type does not",
                                     type_display(tv), trait_name),
                         file_, node_line_, node_col_()}});
            return true;
        }
        return false;
    }

    // ── Struct / ZonedStruct: explicit impl OR all fields satisfied ─────────
    case Kind::Struct:
    case Kind::ZonedStruct: {
        // Fst is "pure bytes": a type with a destructor (its own impl Drop —
        // fields recurse below and catch their own) is NOT relocation-safe:
        // bitwise duplication into a dumpable block would double its drop
        // obligation. Explicit impls (positive/negative) still win below.
        if (auto_trait_id == kFst && !drop_fn_for(tv).empty()) {
            int expl0 = check_impl_for_struct(tv);
            if (expl0 == 1) return true;
            return false;
        }
        // logos-core 2.2: `UnsafeCell<T>` is the foundational interior-
        // mutability lang-item. A type reachable through `UnsafeCell` is
        // auto-`!Sync` (Rust's rule: shared `&T` can mutate the interior,
        // so two threads racing on it would race-write). `Send` follows
        // T's Send (the cell can move across threads if T can).
        // Recognised by qualified name `logos.lang.cell.UnsafeCell` to
        // avoid colliding with a user-defined `UnsafeCell` in another
        // package.
        if (type_is_lang_item_exact(tv, "unsafe_cell")) {
            if (auto_trait_id == kSync) return false;
            // Send: defer to the wrapped T (the single field `value: T`).
            if (!tv.type_args().empty())
                return is_auto_trait_satisfied(tv.type_args()[0], "Send", visited);
            return false;
        }
        // `PhantomData<T>` is Send / Sync iff T is (Rust): it stands for a T.
        if ((auto_trait_id == kSend || auto_trait_id == kSync) && type_is_lang_item_exact(tv, "phantom_data"))
            return tv.type_args().empty() || is_auto_trait_satisfied(tv.type_args()[0], trait_name, visited);
        // Unpin structural opt-outs: PhantomPinned is the canonical !Unpin
        // marker; #[pinned] arena residents have no value form, so pin-ness
        // is moot for them — treat as !Unpin for parity with their intent.
        if (auto_trait_id == kUnpin) {
            if (type_is_lang_item_exact(tv, "phantom_pinned")) return false;
        }
        int verdict = check_impl_for_struct(tv);
        if (verdict == 1) return true;
        if (verdict == -1) return false;
        auto* si = get_struct_si(tv);
        if (!si) {
            si = get_datatype_si(tv);
            if (!si) return true; // unknown struct — be lenient
        }
        if (auto_trait_id == kUnpin && si->pinned) return false;   // #[pinned] => !Unpin
        // Bug 3 fix: a field's type under the instance's type arguments, at any
        // depth (`data: T`, `o: Option<T>`, `p: *mut T`).
        const SemaSubst subst = instance_subst(si->type_params);
        for (auto& f : si->fields) {
            TypeRef ftype = subst.empty() || !f.type ? f.type : subst_type_sema(f.type, subst);
            if (!is_auto_trait_satisfied(ftype, trait_name, visited)) {
                if (last_offender_.field_name.empty())
                    last_offender_ = {std::string(f.name), ftype};
                return false;
            }
        }
        return true;
    }

    // ── Enum: explicit impl OR every variant payload satisfied ──────────────
    case Kind::UnsizedSlice:
        // Bare `[E]` (the VALUE, not the fat &[E] carrier): its bytes are the
        // elements' bytes — Fst iff E is Fst; Send / Sync iff E is (Rust).
        // Unpin keeps the conservative default.
        if (auto_trait_id == kFst || auto_trait_id == kSend || auto_trait_id == kSync)
            return tv.elem() ? is_auto_trait_satisfied(tv.elem(), trait_name, visited) : true;
        return false;

    // `&S<dyn Tr>` / `Box<S<[T]>>` (a fat pointer to a custom-DST struct): the
    // rule of its pointer form over the struct it points at. A raw one is
    // neither Send nor Sync; Unpin / Fst keep the conservative default.
    case Kind::DstRef: {
        if (auto_trait_id != kSend && auto_trait_id != kSync) return false;
        return fat_ptr_auto(make_generic_struct(tv.struct_name(), tv.type_args(), {}, tv.pkg_name()),
                            tv, tv.dst_owning_kind());
    }

    case Kind::Enum: {
        if (auto_trait_id == kFst && !drop_fn_for(tv).empty()) return false;
        int verdict = check_impl_for_struct(tv);
        if (verdict == 1) return true;
        if (verdict == -1) return false;
        auto* ei = get_enum_si(tv);
        if (!ei) return true; // unknown enum — be lenient
        const SemaSubst subst = instance_subst(ei->type_params);
        for (auto& v : ei->variants) {
            for (auto pt0 : v.payload_types) {
                TypeRef pt = subst.empty() || !pt0 ? pt0 : subst_type_sema(pt0, subst);
                if (!is_auto_trait_satisfied(pt, trait_name, visited)) {
                    if (last_offender_.field_name.empty())
                        last_offender_ = {std::string(v.name), pt};
                    return false;
                }
            }
        }
        return true;
    }

    // ── Array: element must satisfy ─────────────────────────────────────────
    case Kind::Array:
        return tv.elem() ? is_auto_trait_satisfied(tv.elem(), trait_name, visited) : true;

    // ── Slice &[T]: like &T, both Send and Sync require the element to be Sync ─
    // Bug 2 fix: &[T] is a shared reference; must check T: Sync, not T: trait_name.
    case Kind::Slice:
        if (auto_trait_id == kFst) return false;    // a fat reference — never
        if (tv.elem() && (auto_trait_id == kSend || auto_trait_id == kSync))
            return fat_ptr_auto(tv.elem(), tv, tv.slice_owning_kind());   // `[T]` is T's answer
        return tv.elem() ? is_auto_trait_satisfied(tv.elem(), "Sync", visited) : true;

    // ── Tuple: every element must satisfy ───────────────────────────────────
    case Kind::Tuple:
        for (auto e : tv.tuple_elems())
            if (!is_auto_trait_satisfied(e, trait_name, visited)) return false;
        return true;

    // ── Closure: walk CAPTURE types (spec lang-types.auto-traits.closure)
    //    so a closure capturing only Send/Sync values auto-derives
    //    Send/Sync. closure_params on the type are the PARAMETER types
    //    (FnPtr-style envelope) — walking those was unsound (T1-7: a
    //    closure capturing `*mut i32` passed `T: Send`). Captures are
    //    the literal's own type (ADR 0029 S2; by-ref captures as `&[mut] T`
    //    so the reference rules apply). A closure type with NO recorded literal
    //    (e.g. a bare `dyn Fn` annotation) is conservative `false` — like
    //    Rust's `dyn Fn()` without an explicit `+ Send`.
    case Kind::Closure: {
        // ADR 0029 S2: ASK THE TYPE. The env is IN the closure type now, so
        // this answers about THIS literal and no other.
        //
        // ⚠ THE NOTE THAT USED TO STAND HERE WAS WRONG IN BOTH DIRECTIONS, and
        // both were measured before the change. It claimed the signature key
        // was "the intent here" and that a union "cannot admit an unsound
        // answer — only a stricter one":
        //
        //   OVER-REFUSAL. Two literals of one signature, one capturing a
        //   `*mut i32` and one capturing an `i32`, made the SECOND one !Send.
        //   Deleting the first admitted the same program — a legal program
        //   refused by a verdict belonging to its sibling, exactly #90's shape
        //   in this map rather than a different one.
        //
        //   AND AN UNSOUND ADMIT, which the note's "safe direction" argument
        //   misses because the union's members are not only literals ASKED
        //   about: a bare `Box<dyn Fn() -> i32>` — a box that may hold any
        //   closure at all, including one built in another package around a
        //   raw pointer — read its Send answer off whatever same-signature
        //   literal the file happened to contain. `fn take(b: Box<dyn Fn() ->
        //   i32>) { need_send(b) }` was ADMITTED when a trivial `move || x`
        //   appeared earlier in the file and REFUSED when it did not, and
        //   refused again when `take` was merely moved above it. A
        //   thread-safety verdict that turns on declaration order is not a
        //   stricter answer, it is no answer.
        //
        // An erased form records no env and stays conservative `false`, which
        // is Rust's `dyn Fn()` without an explicit `+ Send`. A capture-FREE
        // literal is Send, and it is the literal id, not the empty list, that
        // separates the two.
        if (!tv.closure_literal_id()) return false;
        for (auto e : tv.closure_captures())
            if (!is_auto_trait_satisfied(e, trait_name, visited)) return false;
        return true;
    }

    // ── Conservative false for everything else ──────────────────────────────
    default:
        return false;
    }
}

} // namespace logos::compiler
