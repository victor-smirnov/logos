#pragma once
// ── CONST PROMOTION (task #92) — ONE PREDICATE, TWO CONSUMERS ──────────────
//
// Rust promotes a borrow of a CONSTANT expression to `&'static`: `&0i64`,
// `&[]` and `&[1i64,2i64,3i64]` do not point at frame storage at all, so
// nothing dangles and nothing may be refused. Parity is the default; no
// extension needs a deviation here (Victor, 2026-08-24).
//
// ⚠ WHY THIS LIVES IN A HEADER AND NOT AT EITHER CALL SITE. Promotion is TWO
// facts that must agree exactly:
//   • borrow_check must not refuse the borrow  (prov_of, AddrOfTemp arm)
//   • mlir_gen must not put the referent in the FRAME (gen_expr_kind,
//     EAddrOfTempView) — today that path is `create_entry_alloca` + store,
//     i.e. a stack slot, which is precisely what dangles on return.
// If the two drift APART in the permissive direction the result is a checker
// that admits a real dangle — the defect class this whole arc exists to
// close. So they read the SAME function, and the promotable set is exactly
// the set the emitter can materialise: any shape this says NO to keeps
// today's frame lowering AND today's refusal, which is safe by construction.
//
// SCOPE, STATED: scalar and `str` literals, and array / tuple / struct literals whose
// every element is itself promotable, nested to any depth (the empty array
// included) — `&[[1, 2], [3, 4]]`, `&(1i64, 2.0)`, `&S { n: 1, a: [0; 2] }` —
// and a shared borrow of a promotable value (a global holding the address of
// another global: `&R` for `const R: &i64 = &7;`), a `&[T]` over one included.
// A struct or enum value is promoted only when its type has no destructor OF ITS
// OWN (asked of the caller: `has_drop`) and is not `UnsafeCell` (interior
// mutability: a promoted `&Cell` would write into read-only storage) — Rust's
// conditions. The drop question is VALUE-based, as rustc's NeedsDrop qualif
// is: a type's own `Drop` impl refuses; a field or payload is judged by the
// value written there, so `&None::<String>` and `&S { name: None }` promote
// and `&Some(D { .. })` (D: Drop) does not. Enum values — C-like, unit
// variants and data variants — and field-less structs (`&U`, `&S {}`) are in.
// The empty tuple `&()` is in at the top only: the emitter's unit arm gives its
// address, and a `()` nested in an aggregate has no member to build.
//
// ⚠ THE BORROW CHECKER'S BIR ONCE KEPT A PRIVATE COPY of this predicate that
// took nested arrays and `&"s"`: `fn f() -> &'static [[i64; 2]; 2] { &[[1, 2],
// [3, 4]] }` was admitted and returned a FRAME address (measured: the caller
// read another frame's bytes). A third consumer is a third copy; there is one.
#include <logos/compiler/lir_view.hpp>

namespace logos::compiler::const_promote {

// A literal with no storage of its own.
//
// An integer literal wider than 64 bits is promotable: the emitter reads BOTH
// halves (ELitIntView::value / value_hi). It was excluded while the emitter
// re-derived the high half by sign extension (wrong code: `*pr != bv` for
// V = 2^64); the full-width read closed that (2026-09-25).
inline bool is_const_scalar(lir_view::ExprRef e,
                            const TypePoolImpl* pool) noexcept {
    using EC = lir_schema::expr::Code;
    if (!e) return false;
    switch (e.kind()) {
        case EC::LitInt:
        case EC::LitFloat:
        case EC::LitBool:
            return true;
        default:
            return false;
    }
}

inline bool is_unsafe_cell(TypeRef t) noexcept {
    if (!t || (t.kind() != LogosType::Kind::Struct && t.kind() != LogosType::Kind::ZonedStruct))
        return false;
    std::string_view n = t.struct_name();
    n = n.substr(0, n.find('$'));   // a mono instance: `UnsafeCell$G1$i64`
    return t.pkg_name() == "logos.lang.cell" && n == "UnsafeCell";
}

// A value that can be materialised whole in read-only static storage.
// `has_drop(TypeRef)` answers whether a STRUCT or ENUM type has a destructor of
// its OWN (a `Drop` impl); each consumer asks its own drop facts.
template <class HasDrop>
bool is_const_value(lir_view::ExprRef e, const TypePoolImpl* pool,
                    const HasDrop& has_drop, int depth = 0) noexcept {
    using EC = lir_schema::expr::Code;
    if (!e || depth > 16) return false;
    if (is_const_scalar(e, pool)) return true;
    bool all = true;
    auto each = [&](lir_view::ExprRef el) {
        if (all && !is_const_value(el, pool, has_drop, depth + 1)) all = false;
    };
    switch (e.kind()) {
        case EC::LitStr:     // a `&str` value: `{ptr, len}` over its own global
            return true;
        // A literal widened to its slot's type (`(&8, 2)`: the leaves are
        // `8 as i64`): an integer literal under an integer type of at most 64
        // bits, a float literal under a float type.
        case EC::Cast: {
            TypeRef t = e.type(pool);
            auto op = lir_view::ECastView{e}.operand();
            if (!t || !op || !lir_view::ECastView{e}.writ_build_fn().empty()) return false;
            using K = LogosType::Kind;
            switch (t.kind()) {
            case K::I8: case K::U8: case K::I16: case K::U16: case K::I32: case K::U32:
            case K::I64: case K::U64: case K::Usize: case K::Isize:
                return op.kind() == EC::LitInt;
            case K::F32: case K::F64:
                return op.kind() == EC::LitFloat;
            // `seven as fn() -> i64`: a non-generic fn item's address, a link-time constant (rustc promotes it).
            case K::FnPtr: {
                TypeRef ot = op.type(pool);
                return op.kind() == EC::VarRef && ot && ot.kind() == K::FnItem && ot.type_args().empty();
            }
            // `&5i64` under `&dyn Tr`: a `{data, vtable}` pair over the promoted referent.
            case K::Ref:
                return dyn_pointee_of(t) && op.kind() == EC::AddrOfTemp && is_const_value(op, pool, has_drop, depth + 1);
            default:
                return false;
            }
        }
        // A shared borrow of a constant is itself a constant — the address of
        // the referent's own global (`const R: &i64 = &7;`, `&&9`, `[&1, &2]`).
        case EC::AddrOfTemp: {
            lir_view::EAddrOfTempView v{e};
            return !v.is_mut() && is_const_value(v.inner(), pool, has_drop, depth + 1);
        }
        // `&[1, 2]` under `&[i64]`: `{ptr, len}` over a promoted array.
        case EC::SliceLit: {
            TypeRef t = e.type(pool);
            lir_view::ESliceLitView v{e};
            auto b = v.base(), n = v.len();
            return t && t.kind() == LogosType::Kind::Ref && slice_pointee_of(t) &&
                   v.dst_field().empty() && b && b.kind() == EC::AddrOfTemp && n &&
                   n.kind() == EC::LitInt && is_const_value(b, pool, has_drop, depth + 1);
        }
        // A closure literal that captures nothing, as a fn pointer (`&[|x| x + 1]` under
        // `&[fn(i64) -> i64]`): its function's address, a link-time constant (rustc promotes it).
        case EC::ClosureBox: {
            lir_view::EClosureBoxView v{e};
            TypeRef t = e.type(pool);
            return v.as_fn_ptr() && v.capture_count() == 0 && t && t.kind() == LogosType::Kind::FnPtr;
        }
        // `__vtable_of__::<T>("Tr")`: the address of `impl Tr for T`'s static vtable, a link-time
        // constant (a frozen `&dyn Tr`'s vtable word); `__closure_fn_of__("<closure>")` is the
        // address of a closure mono cloned into a generic instance (a frozen fn pointer).
        case EC::Call: {
            lir_view::ECallView v{e};
            if (v.callee() == "__closure_fn_of__") return true;   // a closure of a generic instance, by symbol
            return v.callee().starts_with("__vtable_of__") && v.has_type_args();   // mono suffixes the callee
        }
        case EC::ArrLit:     // an EMPTY array literal answers YES — `&[]`
            lir_view::EArrLitView{e}.each_elem(each);
            return all;
        case EC::TupleLit:
            if (lir_view::ETupleLitView{e}.count() == 0) return true;
            lir_view::ETupleLitView{e}.each_elem(each);
            return all;
        case EC::StructLit: {
            TypeRef t = e.type(pool);
            if (!t || t.kind() != LogosType::Kind::Struct || is_unsafe_cell(t) || has_drop(t))
                return false;
            lir_view::EStructLitView{e}.each_field([&](std::string_view, lir_view::ExprRef v) { each(v); });
            return all;
        }
        // `&None`, `&E::B`, `&Some(3)`, `&E::S { x: 1 }`: the variant's operands.
        case EC::EnumLit:
        case EC::EnumLitData: {
            TypeRef t = e.type(pool);
            if (!t || t.kind() != LogosType::Kind::Enum || has_drop(t)) return false;
            if (e.kind() == EC::EnumLitData) lir_view::EEnumLitDataView{e}.each_payload(each);
            return all;
        }
        default:
            return false;
    }
}

// Is `e` the whole borrow of a promotable constant? `&mut` is excluded: it
// needs unique WRITABLE storage, and read-only static storage is neither.
template <class HasDrop>
bool is_promoted_borrow(lir_view::ExprRef e, const TypePoolImpl* pool,
                        const HasDrop& has_drop) noexcept {
    using EC = lir_schema::expr::Code;
    if (!e || e.kind() != EC::AddrOfTemp) return false;
    lir_view::EAddrOfTempView v{e};
    if (v.is_mut()) return false;
    return is_const_value(v.inner(), pool, has_drop);
}

}  // namespace logos::compiler::const_promote
