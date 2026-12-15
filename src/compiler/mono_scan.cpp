// Logos project — https://github.com/victor-smirnov/logos
//
// mono_scan.cpp — Function scanning and generic call enqueueing.
//
// Phase 3d: walks the L-IR Writ mirror via lir_view types instead of the
// std::variant tree. Mirror entries for the function being scanned must be
// emitted via lir_mirror_emit_function before scan_fn runs — call-site
// ordering in mono.cpp / mono_clone.cpp guarantees this.

#include <functional>
#include "mono_impl.hpp"

#include "mangled_name.hpp"
#include "writ_runtime_fns.hpp"

#include <cstdio>
#include <cstdlib>
#include <logos/compiler/lir_view.hpp>
#include <logos/compiler/lir_mirror.hpp>

namespace logos::compiler {

namespace {

using ECode = lir_schema::expr::Code;
using SCode = lir_schema::stmt::Code;

} // namespace

void Mono::scan_fn(lir_view::FunctionView fn) {
    auto b = fn.body();
    if (!b) return;
    out_.type_pool.arena_or_init();   // ensure the out type-pool is live before scan
    auto saved_link = std::move(scanning_fn_link_);
    scanning_fn_link_ = sym::link_name(fn, out_.pkg_module_ids);
    scan_block(b);
    scanning_fn_link_ = std::move(saved_link);
}

// `#[zone_mut]` pointee test at MONO time. Spec-aware via resolve_struct_layout
// — the same selection instantiate_struct_templates and mlir-gen's
// find_struct_def_it make, so the three phases cannot disagree about which
// definition carries the flag.
bool Mono::mono_zone_mut_pointee(TypeRef p) {
    if (!p) return false;
    auto k = TypeRef(p).kind();
    if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct)
        return false;
    SubstMap m;
    auto sv = resolve_struct_layout(p, m);
    return sv.valid() && sv.zone_mut();
}

// THE POST-MONO REFUSAL. Every `&mut` PRODUCER in the L-IR is an AddrOf (a
// named place) or an AddrOfTemp (everything else: `&mut *p`, `&mut o.f`,
// `&mut a[i]`, `&mut <temp>`, an auto-ref'd receiver). After substitution the
// result type is concrete, so the question sema could not ask inside a generic
// body — "is this pointee `#[zone_mut]`, i.e. is the contracted value 16 bytes
// while I am about to hand over 8?" — is answerable here.
//
// The ONE legal producer is a reborrow of an ALREADY-FAT `&mut T`: the zone
// rides along. `zone_mut_ref::<T>(ptr, zone)` is a SliceLit, not an AddrOf, so
// the honest construction is untouched by this rule.
//
// Every shape below MEASURED rc=139 before this check and is pinned in
// tests/logos/fail/zone_mut_thin_source_*.logos: `box_safe` (a `Box<T>` at a
// `#[zone_mut]` T from FULLY SAFE code — the stdlib's `deref_mut` is
// `&mut *self.ptr`), `generic` (the real `WMap<WString,WAny>` reconstructed in
// three lines), `generic_place` (`&mut c.v` in `gfield<T>` — a genuinely OWNED
// place, where `zone_mut_ref` is not even an available correct spelling).
// The SEPARATION is pinned by tests/logos/pass/zone_mut_thin_source_admits_
// generic.logos: a generic instantiated AT the `#[zone_mut]` type still runs
// when it only reborrows. This rule refuses a thin MINT, not genericity.
void Mono::check_zone_mut_mint(lir_view::ExprRef e) {
    const TypePoolImpl* pool = out_.type_pool.impl();
    TypeRef rt = e.type(pool);
    if (!rt || TypeRef(rt).kind() != LogosType::Kind::MutRef) return;
    TypeRef pointee = TypeRef(rt).pointee();
    if (!mono_zone_mut_pointee(pointee)) return;

    auto is_fat_mutref = [&](TypeRef t) {
        return t && TypeRef(t).kind() == LogosType::Kind::MutRef &&
               mono_zone_mut_pointee(TypeRef(t).pointee());
    };
    if (e.kind() == ECode::AddrOfTemp) {
        auto inner = lir_view::EAddrOfTempView{e}.inner();
        if (inner) {
            if (inner.kind() == ECode::Deref) {
                if (auto op = lir_view::EDerefView{inner}.operand();
                    op && is_fat_mutref(op.type(pool)))
                    return;                       // fat → fat reborrow
            }
            if (is_fat_mutref(inner.type(pool))) return;
        }
    }

    std::string sn(TypeRef(pointee).struct_name());
    std::string where = scanning_fn_link_.empty() ? std::string("<unknown>")
                                                  : scanning_fn_link_;
    std::string key = where + "|" + sn;
    if (!zone_mut_mint_reported_.insert(key).second) return;
    in_.diags.diags.push_back({Diag::Level::Error, "mono",
        std::format(
            "instantiating '{0}' mints a THIN `&mut {1}` — '{1}' is "
            "`#[zone_mut]`, so a mutable reference to it is a FAT {{data, zone}} "
            "value and the zone (its Writ allocator) cannot be recovered from a "
            "place or a raw pointer. The body was type-checked before '{1}' was "
            "known (its `&mut` is on a type PARAMETER), so this is refused at "
            "the INSTANTIATION. Build the reference with "
            "`zone_mut_ref::<{1}>(ptr, zone)` inside `unsafe`, reborrow an "
            "existing `&mut {1}`, or do not instantiate this generic at a "
            "`#[zone_mut]` type", where, sn), diag_file_, diag_line_});
}

// Recursive Error/unresolved probe over a type's visible structure. CfgSlotType
// counts: post-substitution it can no longer resolve within this program run.
bool Mono::type_contains_error(TypeRef t, int depth) const {
    if (!t || depth > 16) return false;
    auto k = t.kind();
    if (k == LogosType::Kind::Error || k == LogosType::Kind::CfgSlotType) return true;
    // An unresolved struct name survives sema as a Struct with an EMPTY name
    // (the "struct ''" of downstream diagnostics) — same deferred-emission class.
    if ((k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct) &&
        t.struct_name().empty()) return true;
    // An array whose length is still a NAME is unresolved residue in exactly
    // the sense this predicate means — and the walk never descended into an
    // array's ELEMENT either, so `[BrokenType; 4]` read as clean.
    if (k == LogosType::Kind::Array) {
        if (!t.arr_size_var().empty()) return true;
        if (auto el = t.elem(); el && el != t)
            if (type_contains_error(el, depth + 1)) return true;
    }
    for (auto a : t.type_args())
        if (type_contains_error(a, depth + 1)) return true;
    if (auto pe = t.pointee(); pe && pe != t)
        if (type_contains_error(pe, depth + 1)) return true;
    return false;
}

void Mono::scan_block(lir_view::BlockRef b) {
    if (!b) return;
    b.each_stmt([&](lir_view::StmtRef s) { scan_stmt(s); });
}

void Mono::scan_stmt(lir_view::StmtRef s) {
    if (!s) return;
    switch (s.kind()) {
    case SCode::Let:
        scan_expr(lir_view::SLetView{s}.value());
        break;
    case SCode::Assign:
        scan_expr(lir_view::SAssignView{s}.value());
        break;
    case SCode::Return: {
        if (auto v = lir_view::SReturnView{s}.value()) scan_expr(v);
        break;
    }
    case SCode::If: {
        lir_view::SIfView v{s};
        scan_expr(v.cond());
        scan_block(v.then_block());
        scan_block(v.else_block());
        break;
    }
    case SCode::Loop:
        scan_block(lir_view::SLoopView{s}.body());
        break;
    case SCode::Block:
        scan_block(lir_view::SBlockView{s}.body());
        break;
    case SCode::FieldWrite:
        scan_expr(lir_view::SFieldWriteView{s}.value());
        break;
    case SCode::DerefFieldWrite:
        scan_expr(lir_view::SDerefFieldWriteView{s}.value());
        break;
    case SCode::IndexWrite: {
        lir_view::SIndexWriteView v{s};
        scan_expr(v.index());
        scan_expr(v.value());
        break;
    }
    case SCode::FieldIndexWrite: {
        lir_view::SFieldIndexWriteView v{s};
        scan_expr(v.index());
        scan_expr(v.value());
        break;
    }
    case SCode::DerefWrite: {
        lir_view::SDerefWriteView v{s};
        scan_expr(v.ptr());
        scan_expr(v.value());
        break;
    }
    case SCode::TupleWrite:
        scan_expr(lir_view::STupleWriteView{s}.value());
        break;
    case SCode::ChainFieldWrite:
        scan_expr(lir_view::SChainFieldWriteView{s}.value());
        break;
    case SCode::ExprStmt:
        scan_expr(lir_view::SExprStmtView{s}.expr());
        break;
    case SCode::LetElse: {
        lir_view::SLetElseView v{s};
        scan_expr(v.scrut());
        scan_block(v.else_block());
        break;
    }
    case SCode::Break: {
        if (auto v = lir_view::SBreakView{s}.value()) scan_expr(v);
        break;
    }
    case SCode::Continue:
    case SCode::Drop:
        // No sub-expressions to scan.
        break;
    }
}

void Mono::scan_expr(lir_view::ExprRef e) {
    if (!e) return;
    switch (e.kind()) {
    case ECode::Call: {
        lir_view::ECallView v{e};
        if (v.has_type_args() && v.callee().starts_with("__vtable_of__")) {
            auto tas = v.type_args(out_.type_pool.impl());
            std::string trait;
            v.each_arg([&](lir_view::ExprRef a) {
                if (trait.empty() && a.kind() == ECode::LitStr)
                    trait = std::string(lir_view::ELitStrView{a}.value());
            });
            if (trait.size() >= 2 && trait.front() == '"' && trait.back() == '"')
                trait = trait.substr(1, trait.size() - 2);
            if (!trait.empty() && !tas.empty() && tas[0]) demand_vtable_(std::move(trait), {}, tas[0]);
        } else if (v.has_type_args() && scanning_const_) {
            // A const's or static's initializer is not substituted yet: its generic call still
            // names the template, and subst_expr names (and enqueues) the instance.
            const_names_generic_ = true;
        } else if (v.has_type_args()) {
            // Post-substitution generic call: callee is already mangled.
            enqueue_if_needed(std::string(v.callee()), v.type_args(out_.type_pool.impl()));
        } else if (pruning_()) {
            // Prune mode: a direct (non-generic) call to a free fn makes that
            // fn reachable. No-op for callees that aren't non-generic free fns
            // (externs, methods, generic instances) — those flow through the
            // method/generic worklists or a linked archive.
            enqueue_free_fn(std::string(v.callee()));
        }
        if (lazy_methods_) {
            // L1.5: sema may lower `recv.method()` directly to ECall
            // `[pkg.]<Concrete>__<method>[__f__|__g__sig]`. Recover the
            // (concrete struct, method short-name) pair and enqueue.
            std::string callee{v.callee()};
            // REGISTRY-ANCHORED, longest match. `concrete_struct_types_` is
            // the registry of declared concrete owners; the boundary is the
            // longest declared prefix, NOT the first `__` (which cuts inside
            // any owner ending in `_` or containing `__`). A `$G` instance
            // name that is not yet registered still has to be deferred, so
            // the fallback below keeps the anchored-first-`__` cut for THAT
            // case only — and only when the prefix is visibly a `$G` spelling.
            std::string concrete, method_part;
            bool have_owner = false;
            if (auto om = mname::split_by_registry(
                    callee, [&](std::string_view c) {
                        return concrete_struct_types_.count(std::string(c)) != 0;
                    })) {
                // Keep the pkg-qualified spelling the registry also keys, so
                // two packages sharing a bare cname stay distinguishable.
                concrete = om->pkg.empty()
                             ? std::string(om->owner)
                             : std::string(om->pkg) + "." + std::string(om->owner);
                method_part = std::string(om->method);
                have_owner  = true;
            } else if (callee.find("$G") != std::string::npos) {
                // No registered owner is a prefix YET: defer the WHOLE callee and
                // split it by the registry once the instance exists. A cut at the
                // first `__` is a guess — an owner's arguments may spell `__`
                // (a fn item `fnitem_<pkg>$dbl__f__i64`).
                ++stats_.defer_pushes;
                deferred_method_enqueues_.emplace_back(std::move(callee), std::string{});
                if (deferred_method_enqueues_.size() > stats_.peak_deferred)
                    stats_.peak_deferred = deferred_method_enqueues_.size();
            }
            if (have_owner) {
                auto cit = concrete_struct_types_.find(concrete);
                if (cit == concrete_struct_types_.end())
                    if (auto d = concrete.rfind('.'); d != std::string::npos)
                        cit = concrete_struct_types_.find(concrete.substr(d + 1));
                if (cit != concrete_struct_types_.end())
                    enqueue_method_inst(cit->second, method_part);
                else if (concrete.find("$G") != std::string::npos) {
                    ++stats_.defer_pushes;
                    deferred_method_enqueues_.emplace_back(std::move(concrete),
                                                           std::move(method_part));
                    if (deferred_method_enqueues_.size() > stats_.peak_deferred)
                        stats_.peak_deferred = deferred_method_enqueues_.size();
                }
            }
        }
        v.each_arg([&](lir_view::ExprRef a) { scan_expr(a); });
        break;
    }
    case ECode::BinOp: {
        lir_view::EBinOpView v{e};
        scan_expr(v.lhs());
        scan_expr(v.rhs());
        break;
    }
    case ECode::Unary:
        scan_expr(lir_view::EUnaryView{e}.operand());
        break;
    case ECode::Deref:
        scan_expr(lir_view::EDerefView{e}.operand());
        break;
    case ECode::FieldRead:
        scan_expr(lir_view::EFieldReadView{e}.receiver());
        break;
    case ECode::IndexRead: {
        lir_view::EIndexReadView v{e};
        scan_expr(v.receiver());
        scan_expr(v.index());
        break;
    }
    case ECode::MethodCall: {
        lir_view::EMethodCallView v{e};
        scan_expr(v.receiver());
        v.each_arg([&](lir_view::ExprRef a) { scan_expr(a); });
        if (pruning_() && !v.resolved_symbol().empty()) enqueue_free_fn(std::string(v.resolved_symbol()));
        if (pruning_() && !v.tag_system().empty())
            for (auto& [name, fn] : free_fn_index_)
                if (mname::is_tag_read_fn(name, v.tag_system())) enqueue_free_fn(name);
        if (lazy_methods_) {
            // L1.1: hook for lazy method instantiation. Default off; only fires
            // when LOGOS_LAZY_METHODS=1. Resolve the receiver type to a concrete
            // generic struct and enqueue this method's instance for codegen.
            auto rt = v.receiver().type(out_.type_pool.impl());
            while (rt && (TypeRef(rt).kind() == LogosType::Kind::Ptr ||
                          TypeRef(rt).kind() == LogosType::Kind::Ref ||
                          TypeRef(rt).kind() == LogosType::Kind::MutRef) &&
                   TypeRef(rt).pointee())
                rt = TypeRef(rt).pointee();
            enqueue_method_inst(dst_struct_(rt), std::string(v.method()));
        }
        break;
    }
    case ECode::StructLit:
        lir_view::EStructLitView{e}.each_field_value(
            [&](lir_view::ExprRef fv) { scan_expr(fv); });
        break;
    case ECode::ArrLit:
        lir_view::EArrLitView{e}.each_elem(
            [&](lir_view::ExprRef el) { scan_expr(el); });
        break;
    case ECode::Cast: {
        lir_view::ECastView cv{e};
        scan_expr(cv.operand());
        // Prune mode: a Writ container cast (`&[T] as <I32>[]`, comprehension
        // `@{...}` with captures) lowers to a call to a named builder fn
        // (writ_build_map_*/writ_build_arr_*) — see mlir_gen's ECast path.
        // It's not a Call node, so make it reachable explicitly or the JIT
        // calls a forward-decl-only symbol → NULL.
        if (pruning_()) {
            auto bf = cv.writ_build_fn();
            if (!bf.empty()) enqueue_pkg_fn_(writ_rt::kTypedArrPkg, bf);
        }
        // A coercion to `dyn Trait` needs Self's vtable (ADR 0030 S9 row 8).
        // Self as the coercion derives it: the pointee of a `&` / `*` source,
        // the pointee of a `Box` / `Rc` / `Arc` value, a custom DST's tail argument.
        TypeRef tgt = e.type(out_.type_pool.impl());
        if (tgt && TypeRef(tgt).kind() == LogosType::Kind::Ptr && TypeRef(tgt).pointee() && !dst_ptr_(tgt))
            tgt = TypeRef(tgt).pointee();
        if (TypeRef dp = dyn_pointee_of(tgt)) tgt = dp;   // ADR 0055 D1: `*const dyn Tr`'s object
        TypeRef src = cv.operand().type(out_.type_pool.impl());
        if (tgt && src && TypeRef(tgt).kind() == LogosType::Kind::Struct && TypeRef(src).kind() == LogosType::Kind::Struct &&
            TypeRef(tgt).struct_name() == TypeRef(src).struct_name()) {
            // ADR 0056 D4: a struct cast whole (`Box<A, X>` to `Box<dyn Tr, X>`): the argument it changes.
            TypeRef tail, concrete;
            unsize_changed_arg(tgt, src, tail, concrete);
            tgt = tail;
            src = concrete;
        } else if (tgt && dst_ptr_(tgt) && !TypeRef(tgt).pointee().type_args().empty()) {
            // ADR 0052 W4/R3b: the argument the unsize changes, at any depth.
            TypeRef sp = src && TypeRef(src).pointee() ? TypeRef(TypeRef(src).pointee()) : TypeRef{};
            TypeRef tail, concrete;
            if (sp) unsize_changed_arg(TypeRef(tgt).pointee(), sp, tail, concrete);
            tgt = tail;
            src = concrete;
        } else if (src && (TypeRef(src).kind() == LogosType::Kind::Ptr ||
                           TypeRef(src).kind() == LogosType::Kind::Ref ||
                           TypeRef(src).kind() == LogosType::Kind::MutRef) &&
                   TypeRef(src).pointee()) {
            src = TypeRef(src).pointee();
        } else if ((is_box(src) || type_is_lang_item(src, "rc") || type_is_lang_item(src, "arc")) &&
                   !TypeRef(src).type_args().empty()) {
            src = TypeRef(src).type_args()[0];
        }
        // A handle behind `&` / in a Box is the implementor (`&Box<dyn Sp> as &dyn Name`);
        // an object source is an upcast, whose vtable is the source's.
        if (tgt && TypeRef(tgt).kind() == LogosType::Kind::UnsizedDyn && src &&
            TypeRef(src).kind() != LogosType::Kind::UnsizedDyn) {
            std::string id(TypeRef(tgt).trait_name());
            if (!TypeRef(tgt).pkg_name().empty()) id = std::string(TypeRef(tgt).pkg_name()) + "::" + id;
            demand_vtable_(std::move(id), TypeRef(tgt).type_args(), src);
        }
        break;
    }
    case ECode::IfExpr: {
        lir_view::EIfExprView v{e};
        scan_expr(v.cond());
        scan_expr(v.then_val());
        scan_expr(v.else_val());
        break;
    }
    case ECode::TupleLit:
        lir_view::ETupleLitView{e}.each_elem(
            [&](lir_view::ExprRef el) { scan_expr(el); });
        break;
    case ECode::TupleIndex:
        scan_expr(lir_view::ETupleIndexView{e}.receiver());
        break;
    case ECode::ClosureBox: {
        if (scanning_const_)
            lir_emit_closure_body_fn(out_, e, scanning_const_->sym(), scanning_const_->pkg(), "", "");
        // Walk the captured closure body's statements.
        scan_block(lir_view::EClosureBoxView{e}.body());
        break;
    }
    case ECode::WritLit:
        // Captured runtime sub-expressions of a `@{...}` literal (e.g. the
        // values folded into the blob) may themselves contain calls; scan them
        // so prune mode keeps their callees. (The builder fn for the capture
        // path is enqueued at the wrapping ECast — see above.)
        lir_view::EWritLitView{e}.each_capture_expr(
            [&](lir_view::ExprRef c) { scan_expr(c); });
        if (pruning_())
            for (auto f : writ_rt::kTmplFns) enqueue_pkg_fn_(writ_rt::kTmplPkg, f);
        break;
    case ECode::ClosureCall: {
        lir_view::EClosureCallView v{e};
        scan_expr(v.callee());
        v.each_arg([&](lir_view::ExprRef a) { scan_expr(a); });
        break;
    }
    case ECode::FnPtrCall: {
        lir_view::EFnPtrCallView v{e};
        scan_expr(v.callee());
        v.each_arg([&](lir_view::ExprRef a) { scan_expr(a); });
        break;
    }
    case ECode::SliceLit: {
        lir_view::ESliceLitView v{e};
        scan_expr(v.base());
        scan_expr(v.len());
        break;
    }
    case ECode::SliceIndex: {
        lir_view::ESliceIndexView v{e};
        scan_expr(v.slice());
        scan_expr(v.index());
        break;
    }
    case ECode::SliceLen:
        scan_expr(lir_view::ESliceLenView{e}.slice());
        break;
    case ECode::SlicePtr:
        scan_expr(lir_view::ESlicePtrView{e}.slice());
        break;
    case ECode::EnumLitData:
        lir_view::EEnumLitDataView{e}.each_payload(
            [&](lir_view::ExprRef p) { scan_expr(p); });
        break;
    case ECode::FormatCall: {
        lir_view::EFormatCallView v{e};
        scan_expr(v.fmt());
        v.each_arg([&](lir_view::ExprRef a) { scan_expr(a); });
        break;
    }
    case ECode::MatchExpr: {
        lir_view::EMatchExprView v{e};
        scan_expr(v.scrut());
        v.each_arm([&](lir_view::EMatchArmRef arm) {
            if (auto g = arm.guard()) scan_expr(g);
            if (auto val = arm.value()) scan_expr(val);
        });
        break;
    }
    case ECode::BlockExpr: {
        lir_view::EBlockExprView v{e};
        scan_block(v.block());
        if (auto r = v.result()) scan_expr(r);
        break;
    }
    case ECode::AddrOfTemp:
        // CP-cm-17 leg (b) — sema's autoref-on-rvalue wraps the inner
        // expression in AddrOfTemp when an outer `&self` method is
        // chained off an rvalue Call (`make_opt::<i32>(7).is_some()`).
        // Without recursing into the operand, mono never sees the
        // inner generic Call's callee/type_args and the specialisation
        // is never enqueued → mlir-gen forward-decl reference dangles.
        check_zone_mut_mint(e);
        scan_expr(lir_view::EAddrOfTempView{e}.inner());
        break;
    // `&mut <named place>`. A leaf for the reachability walk, but a `&mut`
    // PRODUCER all the same — post-substitution its pointee may be zone_mut.
    case ECode::AddrOf:
        check_zone_mut_mint(e);
        break;
    // Pointer arithmetic carries OPERAND sub-expressions. Sema lowers
    // `p.byte_add(n)` / `p.byte_offset_from(q)` to a dedicated PtrArith /
    // PtrDiff node instead of an EMethodCall, so grouping these with the
    // leaves severed the walk: every demand reachable ONLY through a pointer
    // operand went unregistered. The sharp case is a generic method producing
    // the base pointer — `v.bytes.as_ptr().byte_add(off)` never demanded
    // `Vec$G1$u8::as_ptr`, so the instantiation did not exist and the call
    // vanished from the emitted IR. Position and nesting depth are irrelevant;
    // being under a pointer-arithmetic operand is the whole condition.
    case ECode::PtrArith: {
        lir_view::EPtrArithView v{e};
        scan_expr(v.ptr());
        scan_expr(v.offset());
        break;
    }
    case ECode::PtrDiff: {
        lir_view::EPtrDiffView v{e};
        scan_expr(v.lhs());
        scan_expr(v.rhs());
        break;
    }
    // Leaf / no-recurse variants. Every code below reads only scalars, names
    // or types through its view — none has an ExprRef accessor.
    case ECode::LitInt:
    case ECode::LitFloat:
    case ECode::LitBool:
    case ECode::VarRef:   // a fn item used as a value reaches it
        if (pruning_()) enqueue_free_fn(std::string(lir_view::EVarRefView{e}.name()));
        break;
    case ECode::LitStr:
    case ECode::EnumLit:
    case ECode::PackExpand:
    case ECode::SizeOf:
    case ECode::AlignOf:
    case ECode::GenericRef:  // a body's is rewritten to VarRef by subst_expr; a const's is met here
        if (scanning_const_) const_names_generic_ = true;
        break;
    case ECode::EnvField:    // a closure body's env field: nothing to instantiate
    case ECode::TypeCodeOf:
    case ECode::ReflectOf:
        break;
    }
}


// ── Pattern matching (static, inline in mono_impl.hpp) ───────────

// Return the most specific specialisation that matches type_args, or nullptr.
lir_view::FunctionView Mono::find_best_spec(
    const std::string& base_name,
    const std::vector<TypeRef>& type_args) {
    auto sit = specs_.find(base_name);
    if (sit == specs_.end()) {
        // Strip mangling: pkg`$` prefix and the `__f__`/`__g__` suffix.
        // lower_spec_fn registers specs under the bare raw name, while
        // generic templates carry pkg + `__g__sig`. The fallback unifies
        // the two namespaces for spec lookup.
        std::string raw = base_name;
        if (auto p = mname::sig_boundary(raw, 0); p != std::string::npos)
            raw.resize(p);
        // `rfind('$')` was WRONG here: `$` is legal INSIDE a base name — it is
        // the separator `concrete_struct_name` composes (`Foo$G1$i32`), and
        // `$where$` / `$M<hex>` appear too. The ONE `$` that is a package
        // boundary is the one `sym::mangle` composed as
        // `[<module_id>.]<pkg>$<base>`, so strip it only when the head really
        // IS a declared package (registry-anchored, not positional).
        if (auto d = raw.find('$'); d != std::string::npos) {
            std::string head = raw.substr(0, d);
            bool is_pkg = is_known_pkg(head);
            // `sym::mangle` may prepend `<module_id>.` to the package segment.
            if (!is_pkg)
                if (auto dot = head.find('.'); dot != std::string::npos)
                    is_pkg = is_known_pkg(head.substr(dot + 1));
            if (is_pkg) raw = raw.substr(d + 1);
        }
        sit = specs_.find(raw);
    }
    if (sit == specs_.end()) return {};

    auto* fbs_pool = out_.type_pool.impl();
    std::vector<obl::SpecCand> cands;
    for (auto spec : sit->second) {
        obl::SpecCand c;
        c.patterns = spec.spec_patterns(fbs_pool);
        for (auto tp : spec.type_params()) c.generics.emplace_back(tp.name());
        cands.push_back(std::move(c));
    }
    auto pick = obl::pick_specialization(obl_table_now_(), obl_env_(), cands, type_args, /*open_args_hold=*/true);
    if (pick.ambiguous)
        in_.diags.diags.push_back({Diag::Level::Error, "mono",
            std::format("ambiguous specializations for function '{}'", base_name), diag_file_, diag_line_});
    return pick.index < 0 ? lir_view::FunctionView{} : sit->second[pick.index];
}


// ── Enqueue an instantiation if needed ───────────────────────

void Mono::enqueue_if_needed(const std::string& mangled_callee,
                       const std::vector<TypeRef>& type_args) {
    if (done_.count(mangled_callee)) return;
    if (lazy_enum_fns_.count(mangled_callee)) { enqueue_free_fn(mangled_callee); return; }

    // Deferred-emission poison guard (see mono_impl.hpp): an Error inside the
    // type args means an unresolved name survived substitution — do NOT
    // instantiate, and demote the scanning fn to a trap body.
    for (auto& a : type_args) {
        if (!type_contains_error(a)) continue;
        if (!scanning_fn_link_.empty()) poisoned_fns_.insert(scanning_fn_link_);
        std::fprintf(stderr,
            "mono: note: skipping instantiation '%s' (unresolved type arg; "
            "'%s' becomes a trap stub — expected only before a metaprog "
            "emission round)\n",
            mangled_callee.c_str(), scanning_fn_link_.c_str());
        return;
    }

    // Find the base name by checking templates_ and specs_.
    std::string orig_name;
    for (auto& [tname, _] : templates_)
        if (mangle(tname, type_args) == mangled_callee) { orig_name = tname; break; }
    if (orig_name.empty())
        for (auto& [sname, _] : specs_)
            if (mangle(sname, type_args) == mangled_callee) { orig_name = sname; break; }
    // Struct-method templates with method-level tparams: sema/finish_generic_call
    // emits the call with a callee name in template form `Struct__method[__g__sig]`
    // and type_args that include BOTH the struct-level tparams AND the method-
    // level tparams. enqueue_method_inst only handles struct-tparams; route
    // through a dedicated method-level enqueue here so the right specialisation
    // gets cloned.
    if (orig_name.empty()) {
        // REGISTRY-ANCHORED (longest match) over the declared struct owners.
        // `mangled_callee.find("__")` is a GUESS: it cuts inside any owner
        // ending in `_` or containing `__`, and inside any method name that
        // does. `struct_method_templates_` / `concrete_struct_types_` are the
        // registry of owners that actually exist.
        std::string struct_part, method_name;
        bool split_ok = false;
        if (auto om = split_owner_method(mangled_callee)) {
            struct_part = om->pkg.empty()
                            ? std::string(om->owner)
                            : std::string(om->pkg) + "." + std::string(om->owner);
            // ⚠ THE MARKER IS NOT A BOUNDARY. `__f__`/`__g__` are legal inside
            // a method's own name, so the cut `split_owner_method` performed at
            // the FIRST marker is a GUESS, not a decomposition: `fn a__f__b<U>`
            // composes to `Owner__a__f__b__g__<sig>` and the guess yields method
            // `a`, tail `__f__b__g__<sig>`. This code used to assert in a
            // comment that a present marker made `om->method` exact; a two-line
            // program refutes that (the call was emitted with no definition →
            // MLIR verifier error). So the marker branch gets the SAME treatment
            // the no-marker branch already had: the owner's method table is the
            // registry of method names, and the registry decides.
            //
            // `rest` is therefore the WHOLE remainder after `Owner__`, marker
            // and all — reassembled from the guess rather than trusted as one.
            const std::string rest_s = std::string(om->method) + std::string(om->tail);
            std::string_view rest = rest_s;
            // Take the longest declared method name the remainder starts with.
            // A key may itself carry a `__g__` tail (overloaded generic methods
            // are keyed by their full signature), so a key whose SHORT half
            // matches counts too.
            if (auto* smt = find_struct_method_templates_unguarded(struct_part)) {
                size_t best = 0;
                for (auto& [k, _] : *smt) {
                    // (a) the key is a prefix of the remainder, and what follows
                    // is a composed separator (or nothing) …
                    if (k.size() > best && rest.size() >= k.size() &&
                        rest.compare(0, k.size(), k) == 0 &&
                        (rest.size() == k.size() ||
                         rest.compare(k.size(), 2, "__") == 0)) {
                        best = k.size();
                        continue;
                    }
                    // (b) … or the key is exactly the remainder followed by a
                    // `__g__` signature (RECOMPOSE-AND-COMPARE, no boundary
                    // guessed): overloaded generic methods are keyed by their
                    // full signature, so `rest` is their short half.
                    if (rest.size() > best && k.size() >= rest.size() + 5 &&
                        k.compare(0, rest.size(), rest) == 0 &&
                        k.compare(rest.size(), 5, "__g__") == 0)
                        best = rest.size();
                }
                if (best) method_name = std::string(rest.substr(0, best));
            }
            if (method_name.empty()) {
                // No declared method of this owner is a prefix — the registry
                // answered "I do not know this name", which is a FACT about the
                // callee, not a licence to guess harder. The anchored marker cut
                // is kept only as the pre-registry behaviour for owners whose
                // table is not populated at this point; it is a guess and is
                // labelled as one.
                method_name = std::string(rest);
                if (auto p = mname::sig_boundary(method_name, 0); p != std::string::npos)
                    method_name.resize(p);
                else if (auto p = method_name.find("__"); p != std::string::npos)
                    method_name.resize(p);
            }
            split_ok = true;
        } else if (auto sep = mangled_callee.find("__"); sep != std::string::npos) {
            // No declared owner is a prefix. That is a FACT (the callee is not
            // an owner-method composition this round — e.g. a `$blanket$`
            // template or a spec fn), not a licence to guess; the legacy cut
            // is kept only so the pre-existing best-effort path survives, and
            // it is anchored on `sig_boundary` rather than a bare `__`.
            struct_part = mangled_callee.substr(0, sep);
            std::string method_tail = mangled_callee.substr(sep + 2);
            method_name = method_tail;
            if (auto p = mname::sig_boundary(method_name, 0); p != std::string::npos)
                method_name.resize(p);
            else if (auto p = method_name.find("__"); p != std::string::npos)
                method_name.resize(p);
            split_ok = true;
        }
        if (split_ok) {
            // Pkg-qualified struct (e.g. `std.lang.iter.SliceIter`): the call
            // emit may carry only the bare struct name. struct_method_templates_
            // keys both pkg-qualified and bare.
            auto* smt_inner = find_struct_method_templates_unguarded(struct_part);
            auto* mscan_pool = out_.type_pool.impl();
            lir_view::FunctionView tmpl;
            if (smt_inner) {
                auto mit = smt_inner->find(method_name);
                if (mit == smt_inner->end()) {
                    // Try with `__g__sig` variants.
                    for (auto& [k, _] : *smt_inner) {
                        if (k == method_name ||
                            (k.size() > method_name.size() + 5 &&
                             k.compare(0, method_name.size(), method_name) == 0 &&
                             k.compare(method_name.size(), 5, "__g__") == 0)) {
                            mit = smt_inner->find(k);
                            break;
                        }
                    }
                }
                if (mit != smt_inner->end())
                    tmpl = mit->second;
            }
            if (!tmpl) {
                // CP-cm-14 extension: primitive-receiver impl methods
                // (e.g. `impl Sum<i32> for i32`) live in templates_ as
                // free fns, not in struct_method_templates_. Walk
                // templates_ for `[pkg.]<base>__<method>__g__*`.
                std::string base_p = struct_part + "__" + method_name + "__g__";
                std::string base_p_bare = method_name + "__g__";
                std::string dot_path = "." + struct_part + "__" + method_name + "__g__";
                std::string dot_bare = "." + base_p_bare;
                for (auto& [kn, fp] : templates_) {
                    if (kn.rfind(base_p, 0) == 0 ||
                        kn.find(dot_path) != std::string::npos) {
                        tmpl = fp;
                        break;
                    }
                }
                if (!tmpl) {
                    // Strip pkg-prefix from struct_part and retry the bare form.
                    auto dot = struct_part.rfind('.');
                    if (dot != std::string::npos) {
                        std::string base_only = struct_part.substr(dot + 1);
                        std::string bare_p = base_only + "__" + method_name + "__g__";
                        std::string bare_dot = "." + bare_p;
                        for (auto& [kn, fp] : templates_) {
                            if (kn.rfind(bare_p, 0) == 0 ||
                                kn.find(bare_dot) != std::string::npos) {
                                tmpl = fp;
                                break;
                            }
                        }
                    }
                }
            }
            if (tmpl) {
                    {
                    // Find the struct template to split type_args into struct-
                    // vs method-tparam slices. Primitive receivers won't have
                    // a struct_templates_ entry; treat them as zero-tparam.
                    auto stt_ptr = find_struct_template_unguarded(struct_part);
                    {
                        std::vector<std::string> sd_tpars;
                        if (stt_ptr.valid())
                            for (auto tp : stt_ptr.type_params())
                                sd_tpars.push_back(std::string(tp.name()));
                        size_t n_struct = sd_tpars.size();
                        // Cross-package impl method on a generic receiver: the
                        // impl's type-params (e.g. T in `impl<T> Pin<&T>`) are
                        // NOT carried in the method's own FunctionDraft.type_params
                        // (they would have come from the struct-template path,
                        // which a foreign-package impl bypasses). The body is in
                        // terms of those impl params, and the call's type_args
                        // are exactly them in pattern order. Recover the names
                        // from the impl-target pattern and bind by name —
                        // otherwise type_args get mis-bound to the struct's own
                        // tparams (wrong name AND wrong value: `P=i64` instead
                        // of `T=i64`) and the body's T stays unresolved, lowering
                        // to an `llvm.unreachable` stub. See
                        // docs/track3-gaps/cross-package-impl-method-mono.md.
                        std::vector<std::string> impl_tvs;
                        TypeRef tmpl_itp = tmpl.impl_target_pattern(mscan_pool);
                        if (tmpl.type_params_empty() && tmpl_itp)
                            collect_pattern_typevars(
                                TypeRef(tmpl_itp), impl_tvs);
                        if (!impl_tvs.empty() && impl_tvs.size() == type_args.size()) {
                            SubstMap subst;
                            for (size_t i = 0; i < impl_tvs.size(); ++i)
                                subst[impl_tvs[i]] = type_args[i];
                            done_.insert(mangled_callee);
                            worklist_.push_back({mangled_callee, tmpl,
                                                 std::move(subst), {},
                                                 depth_ + 1, {}});
                            return;
                        }
                        // Shaped impl target (`impl<P, T> Tr for W<P, &T>` on
                        // `struct W<P, R>`): the call's type_args carry the
                        // IMPL-level params in impl order, not the struct's — a
                        // positional bind by struct names leaves `T` unbound
                        // (`W<i32, &T>` leaked into every generic call in the body).
                        if (tmpl_itp && !tmpl.impl_type_params().empty()) {
                            bool shaped = false;
                            auto pa = TypeRef(tmpl_itp).type_args();
                            for (size_t i = 0; i < pa.size(); ++i) {
                                if (!pa[i] || TypeRef(pa[i]).kind() != LogosType::Kind::TypeVar ||
                                    i >= sd_tpars.size() ||
                                    std::string(TypeRef(pa[i]).type_var_name()) != sd_tpars[i]) {
                                    shaped = true; break;
                                }
                            }
                            std::vector<std::string> itp_names;
                            for (auto& itp : tmpl.impl_type_params())
                                itp_names.push_back(std::string(itp.name()));
                            // An impl whose parameter list is not the struct's own
                            // (`impl<A, I: It<Item = A>> It for W<I>`): the call
                            // names the impl's parameters, in the impl's order.
                            if (itp_names != sd_tpars) shaped = true;
                            if (shaped && type_args.size() >= itp_names.size()) {
                                SubstMap subst;
                                size_t ai = 0;
                                for (auto& n : itp_names) subst[n] = type_args[ai++];
                                for (auto& mtp : tmpl.type_params()) {
                                    std::string mtp_name(mtp.name());
                                    if (subst.count(mtp_name)) continue;
                                    if (ai < type_args.size()) subst[mtp_name] = type_args[ai];
                                    ++ai;
                                }
                                done_.insert(mangled_callee);
                                worklist_.push_back({mangled_callee, tmpl,
                                                     std::move(subst), {},
                                                     depth_ + 1, {}});
                                return;
                            }
                        }
                        if (type_args.size() >= n_struct) {
                            // Build SubstMap: struct tparams from prefix +
                            // method tparams from suffix.
                            SubstMap subst;
                            for (size_t i = 0; i < n_struct && i < type_args.size(); ++i)
                                subst[sd_tpars[i]] = type_args[i];
                            size_t i_meth = 0;
                            for (auto& mtp : tmpl.type_params()) {
                                std::string mtp_name(mtp.name());
                                bool is_struct = false;
                                for (auto& stp : sd_tpars)
                                    if (stp == mtp_name) { is_struct = true; break; }
                                if (is_struct) continue;
                                if (n_struct + i_meth < type_args.size())
                                    subst[mtp_name] = type_args[n_struct + i_meth];
                                ++i_meth;
                            }
                            done_.insert(mangled_callee);
                            worklist_.push_back({mangled_callee, tmpl,
                                                 std::move(subst), {},
                                                 depth_ + 1, {}});
                            return;
                        }
                    }
                }
            }
        }
    }
    if (orig_name.empty()) return;  // not a generic/spec call we know about

    if (depth_ >= max_depth_) {
        in_.diags.diags.push_back({Diag::Level::Error, "mono",
            std::format("instantiation depth limit ({}) exceeded for '{}'",
                        max_depth_, mangled_callee), diag_file_, diag_line_});
        return;
    }

    done_.insert(mangled_callee);

    // Prefer the most-specific matching specialisation over the generic template.
    auto* mscan_pool2 = out_.type_pool.impl();
    if (auto spec = find_best_spec(orig_name, type_args)) {
        auto sp = spec.spec_patterns(mscan_pool2);
        SubstMap subst;
        for (size_t i = 0; i < sp.size(); ++i)
            match_type(type_args[i], sp[i], subst);
        worklist_.push_back({mangled_callee, spec, std::move(subst), {}, depth_ + 1, {}});
        fn_origins_.emplace(mangled_callee, std::pair{orig_name, type_args});
        return;
    }

    // Generic template fallback.
    auto tit = templates_.find(orig_name);
    if (tit == templates_.end()) return;
    lir_view::FunctionView tmpl = tit->second;

    SubstMap subst;
    PackMap  packs;
    auto tmpl_tparams = tmpl.type_params();
    bool has_variadic = !tmpl_tparams.empty() && tmpl_tparams.back().is_variadic();
    size_t non_variadic_count = tmpl_tparams.size() - (has_variadic ? 1 : 0);
    // CP-cm-16 follow-up: partial-spec impl-target unification (parallel to
    // finish_generic_call in sema_expr.cpp). When the template is a method
    // of `impl<T,E> Trait for Foo<Vec<T>, E>`, the receiver-positional
    // type_args [Vec<i32>, i32] do NOT line up positionally with the impl-
    // level tparams [T, E] — unify the pattern against type_args' head to
    // bind T=i32, then layer any method-level type_args positionally.
    size_t impl_level_n = 0;
    bool used_impl_pattern = false;
    TypeRef tmpl_itp2 = tmpl.impl_target_pattern(mscan_pool2);
    if (tmpl_itp2) {
        auto pat = TypeRef(tmpl_itp2);
        auto pa = pat.type_args();
        if (!pa.empty() && pa.size() <= type_args.size()) {
            SubstMap impl_bind;
            bool ok = true;
            for (size_t i = 0; i < pa.size(); ++i)
                if (!unify_impl_target(type_args[i], pa[i], impl_bind))
                    { ok = false; break; }
            if (ok) {
                for (size_t i = 0; i < pa.size() && i < tmpl_tparams.size(); ++i) {
                    auto it = impl_bind.find(std::string(tmpl_tparams[i].name()));
                    if (it == impl_bind.end()) { ok = false; break; }
                }
                if (ok) {
                    for (auto& [k, v] : impl_bind) subst[k] = v;
                    impl_level_n = pa.size();
                    used_impl_pattern = true;
                }
            }
        }
    }
    for (size_t i = used_impl_pattern ? impl_level_n : 0;
         i < non_variadic_count && i < type_args.size(); ++i)
        subst[std::string(tmpl_tparams[i].name())] = type_args[i];
    if (has_variadic) {
        auto vtp = tmpl_tparams.back();
        std::string vtp_name(vtp.name());
        std::vector<TypeRef> pack_types;
        for (size_t i = non_variadic_count; i < type_args.size(); ++i) {
            // Const-pack: wrap each scalar as a ConstVar carrying the param's
            // numeric type in `pointee` so PACK_EXPAND in mono_clone has the
            // info to emit a typed `lit_int(N, i64)` expression.
            if (vtp.is_const() && type_args[i] && type_args[i].const_val()) {
                LogosTypeBuilder cv;
                cv.kind = LogosType::Kind::ConstVar;
                cv.type_var_name = vtp_name;
                cv.pointee = vtp.const_type(mscan_pool2);
                cv.const_val = *type_args[i].const_val();
                pack_types.push_back(out_.type_pool.alloc(std::move(cv)));
            } else {
                pack_types.push_back(type_args[i]);
            }
        }
        packs[vtp_name] = std::move(pack_types);
    }
    if (!has_variadic && !used_impl_pattern && type_args.size() == tmpl_tparams.size())
        fn_origins_.emplace(mangled_callee, std::pair{orig_name, type_args});
    worklist_.push_back({mangled_callee, tmpl, std::move(subst), std::move(packs), depth_ + 1, {}});
}

// ── L1: lazy method instantiation (infrastructure) ────────────────────────
//
// Default scheme is still eager: clone_struct_def clones every method during
// struct instantiation, so this path is dead until lazy_methods_ is flipped
// (L1.6). It exists now so call-site rewrites (L1.1), trait-dispatch pinning
// (L1.2), and is_root_pin (L1.3) hooks have a stable target to enqueue into.

void Mono::enqueue_method_inst(TypeRef concrete_struct_t,
                               const std::string& method_name) {
    if (!concrete_struct_t) return;
    auto kind = TypeRef(concrete_struct_t).kind();
    if (kind != LogosType::Kind::Struct && kind != LogosType::Kind::ZonedStruct)
        return;
    // A NON-generic struct's methods are concrete functions sema already
    // emitted; there is no template to instantiate. Looking one up by the bare
    // name would reach a same-named generic struct of another package (a local
    // `struct Cell` against the stdlib's `Cell<T>`) and clone ITS methods onto
    // this struct.
    if (TypeRef(concrete_struct_t).type_args().empty()) return;
    std::string concrete = concrete_struct_name(concrete_struct_t);
    ++stats_.enqueue_calls;
    // The target struct instance must already be materialized in out_.structs
    // for drain_method_worklist to attach the cloned method to it. When this is
    // called BEFORE emission — the L1.1 dispatch hook fires while scan_fn walks
    // a sibling method body (e.g. a generic `GLeaf<K>::count` re-lowered with
    // K=str calls `(*self.keys()).count()`, whose receiver `PkdArray<str>` is
    // only reached through pointer casts and hasn't been instantiated yet) —
    // pushing now would drain against a null target and DROP the method, and the
    // done_methods_ marker below would then block every retry, silently omitting
    // the call → a ret-less body → SIGSEGV. Defer instead: the deferred drain
    // (also gated on struct_emitted) re-fires enqueue once the struct appears.
    // (record_needed_struct below guarantees it will.)
    if (!struct_emitted(concrete, TypeRef(concrete_struct_t).pkg_name())) {
        // Defer under the PKG-QUALIFIED name: two coexisting same-name structs
        // from different pkgs share the bare cname (concrete_struct_types_'s bare
        // key is last-wins), so a bare deferred key would re-resolve to the wrong
        // twin. The qualified key routes back to THIS exact instance.
        //
        // Record the receiver struct as needed HERE — only the deferred case
        // needs the guarantee. (Recording eagerly at every dispatched
        // method-call receiver in clone_expr tripled mono's struct
        // materialization and cost the whole suite ~2×.)
        record_needed_struct(concrete_struct_t);
        ++stats_.defer_pushes;
        deferred_method_enqueues_.emplace_back(
            qualified_cname(concrete_struct_t), method_name);
        if (deferred_method_enqueues_.size() > stats_.peak_deferred)
            stats_.peak_deferred = deferred_method_enqueues_.size();
        return;
    }
    std::string base{TypeRef(concrete_struct_t).struct_name()};
    if (auto p = base.find("$G"); p != std::string::npos)
        base = base.substr(0, p);
    // Prefer pkg-qualified lookup so cross-pkg same-named structs use
    // the correct template. If the struct exists in this pkg but has no
    // methods, don't fall back to bare (would leak other pkg's methods).
    std::string pkg{TypeRef(concrete_struct_t).pkg_name()};
    auto* sit_inner = find_struct_method_templates_guarded(pkg, base);
    if (!sit_inner) return;

    // Method names may carry overload-disambiguation suffix `__g__<sig>`.
    // Match every entry whose short-name equals `method_name` exactly, or
    // begins with `method_name + "__g__"`. Each match enqueues separately
    // (overloads keep their distinct signatures).
    auto* lmi_pool = out_.type_pool.impl();
    std::vector<std::pair<std::string, lir_view::FunctionView>> matches;
    // A trait-qualified template (`Bx__A__m`, two traits' `m` on one type) is
    // keyed `A__m…`; its carried METHOD_BASE is still `m`, and the instance
    // keeps the qualifier (method_instance_name), so both traits' `m` coexist.
    for (auto& [sn, fp] : *sit_inner) {
        if (sn == method_name || fp.method_base() == method_name ||
            (sn.size() > method_name.size() + 5 &&
             sn.compare(0, method_name.size(), method_name) == 0 &&
             sn.compare(method_name.size(), 5, "__g__") == 0))
            matches.emplace_back(sn, fp);
    }
    if (matches.empty()) return;

    auto stt_ptr = find_struct_template_pkg_first(pkg, base);
    if (!stt_ptr.valid()) return;
    auto tpars = stt_ptr.type_params();
    auto type_args = TypeRef(concrete_struct_t).type_args();

    // Bound-discriminated twins (impl<T: Copy+Fst> S<T> vs impl<T: ?Sized>
    // S<T>): an instance belongs to ONE family — the chosen spec's pattern
    // bounds (empty = the base template). Methods whose impl-level bound
    // fingerprint differs belong to the OTHER twin; cloning them here puts
    // the wrong body on the instance (a VLE dst_len reading .alc on an FSE
    // array).
    const auto family = instance_family_fp_(pkg, base, std::vector<TypeRef>(type_args.begin(), type_args.end()));

    for (auto& [sn, fp] : matches) {
        // Skip methods with method-level type-params (e.g. `fn map<U>` on
        // `impl<I, T> Iterator<T> for FilterIter<I, T>`). The root-pin /
        // dispatch path only binds the struct-level tpars; method-level
        // tparams need a real call-site turbofish to bind them. Enqueuing
        // here would leave the cloned body with literal TypeVars (e.g.
        // `MapIter<FilterIter, i32, U>`) which mlir_gen can't lower.
        // Real call sites enqueue via subst_expr's MethodCall path with
        // a SubstMap that includes the method-tparam binding.
        bool has_method_tparam = false;
        for (auto& tp : fp.type_params()) {
            std::string tp_name(tp.name());
            bool is_struct_tparam = false;
            for (auto& stp : tpars)
                if (stp.name() == tp_name) { is_struct_tparam = true; break; }
            if (!is_struct_tparam) { has_method_tparam = true; break; }
        }
        if (has_method_tparam) continue;

        // Family filter (see above): the method's IMPL-LEVEL bound
        // fingerprint (bounds of the type params that appear in its
        // impl-target pattern) must equal the instance's family.
        if (family && method_impl_fp_(fp) != *family) continue;

        // Dedup key uses the short user-facing name so multiple overloads
        // sharing it dedupe to one slot (matches eager rename semantics).
        std::string key = concrete + "__" + method_name + "::" + sn;
        if (!done_methods_.insert(key).second) continue;

        SubstMap subst;
        PackMap  packs;
        for (size_t i = 0, j = 0; i < tpars.size(); ++i) {
            if (tpars[i].is_variadic()) {
                std::vector<TypeRef> pack;
                while (j < type_args.size()) pack.push_back(type_args[j++]);
                packs[std::string(tpars[i].name())] = std::move(pack);
            } else if (j < type_args.size()) {
                subst[std::string(tpars[i].name())] = type_args[j++];
            }
        }

        // Structured impl self-type (`impl<T> Pin<&T>` on `struct Pin<P>`):
        // the positional subst above binds only the struct's own param names
        // (P), leaving impl-level params (T) unbound — and it can't tell that
        // this overload doesn't even belong to the instantiation (a Pin<&T>
        // method on a Pin<Box<…>> spec). Unify the impl pattern's args
        // against the concrete struct args: mismatch → skip the overload,
        // success → merge the impl-level bindings.
        TypeRef fp_itp = fp.impl_target_pattern(lmi_pool);
        if (fp_itp) {
            auto pa = TypeRef(fp_itp).type_args();
            if (!pa.empty() && pa.size() == tpars.size() &&
                pa.size() <= type_args.size()) {
                bool mismatch = false;
                for (size_t i = 0; i < pa.size(); ++i) {
                    if (!type_args[i] || contains_typevar(type_args[i]))
                        continue;  // defer to a later, fully concrete pass
                    if (contains_assoc_type(pa[i]))
                        continue;  // projection — not structurally decidable
                    SubstMap b;
                    if (!unify_impl_target(type_args[i], pa[i], b)) {
                        mismatch = true;
                        break;
                    }
                    // The pattern's binding wins: `impl<T> Box<[T]>` names the element `T`,
                    // not the struct's own `T` (ADR 0055 D3).
                    for (auto& [bk, bv] : b) subst[bk] = bv;
                }
                if (mismatch) continue;
            }
        }

        method_worklist_.push_back({concrete, pkg, base, method_name, fp,
                                    std::move(subst), std::move(packs), depth_ + 1});
    }
}

// The family a concrete instance of a struct with bound-discriminated
// specializations belongs to: the bounds of the spec chosen for its arguments
// (sorted; empty = the primary). nullopt when the struct has no such family.
std::optional<std::vector<std::string>> Mono::instance_family_fp_(const std::string& pkg, const std::string& base,
                                                                  const std::vector<TypeRef>& type_args) {
    const TypePoolImpl* fpool = out_.type_pool.impl();
    auto fit = struct_specs_.find(base);
    if (fit == struct_specs_.end()) fit = struct_specs_.find(pkg.empty() ? base : pkg + "." + base);
    if (fit == struct_specs_.end()) return std::nullopt;
    bool any_bounded_alltv = false;
    for (auto spec : fit->second) {
        auto pats = spec.spec_patterns(fpool);
        bool all_tv = !pats.empty();
        for (auto pp : pats)
            if (!pp || TypeRef(pp).kind() != LogosType::Kind::TypeVar) { all_tv = false; break; }
        if (!all_tv) continue;
        for (auto tp : spec.type_params())
            if (!tp.bounds_empty()) { any_bounded_alltv = true; break; }
        if (any_bounded_alltv) break;
    }
    if (!any_bounded_alltv) return std::nullopt;
    std::vector<std::string> fam;
    if (auto chosen = find_best_struct_spec(base, type_args); chosen.valid()) {
        for (auto tp : chosen.type_params())
            tp.each_bound([&](lir_view::FnTraitBoundView b) { fam.push_back(std::string(b.trait_name())); });
        std::sort(fam.begin(), fam.end());
    }
    return fam;
}

// A method template's impl-level bound fingerprint: the bounds of the type
// parameters its impl-target pattern mentions, sorted.
std::vector<std::string> Mono::method_impl_fp_(lir_view::FunctionView fp) {
    TypeRef m_itp = fp.impl_target_pattern(out_.type_pool.impl());
    std::vector<std::string> ivars;
    if (m_itp) collect_pattern_typevars(m_itp, ivars);
    std::vector<std::string> mfp;
    for (auto& tp : fp.type_params()) {
        if (std::find(ivars.begin(), ivars.end(), std::string(tp.name())) == ivars.end()) continue;
        tp.each_bound([&](lir_view::FnTraitBoundView b) { mfp.push_back(std::string(b.trait_name())); });
    }
    std::sort(mfp.begin(), mfp.end());
    return mfp;
}

// The symbol of the instance a concrete struct gets for one of its method
// templates: `[pkg.]<Concrete>__<method><sig>`, where `<sig>` is the
// template's own signature tail. ONE composition, used where the instance is
// created (drain_method_worklist) and where a call names it
// (exact_method_instance), so the two cannot drift.
std::string Mono::method_instance_name(std::string_view concrete, std::string_view pkg,
                                       std::string_view base, std::string_view method,
                                       std::string_view tmpl_name) {
    std::string sig;
    std::string tn(tmpl_name);
    // Recompose-and-compare instead of cutting `tn` at a `__` — that cut lands
    // inside any method name containing `__` and produced a DOUBLED signature
    // (`…a__f__b` + `__f__b__f__sig`), nm-verified.
    if (auto tail = mname::sig_of(tn, base, method)) {
        sig = std::string(*tail);
    } else if (auto om = mname::split_by_method(tn, method)) {
        // The owner is not `base` (G156-5's trait-qualified `G__Drop__drop`, a
        // blanket host): name the instance as clone_struct_def does — the
        // carried method part (`Drop__drop`) kept, so it is not the inherent
        // `drop`'s name (S9b row 3: measured, the destructor table picked it).
        std::string mid(om->method);
        const std::string bpfx = std::string(base) + "__";
        if (om->owner.size() > bpfx.size() && om->owner.compare(0, bpfx.size(), bpfx) == 0)
            mid = std::string(om->owner.substr(bpfx.size())) + "__" + mid;   // the trait qualifier
        std::string bare = std::string(concrete) + "__" + mid + std::string(om->tail);
        return pkg.empty() ? bare : std::string(pkg) + "." + bare;
    } else {
        // Legacy anchored scan — reached when the template's name is not that
        // composition (blanket/spec re-hosting). It is a GUESS; keep it only as
        // the fallback.
        if (auto dot = tn.rfind('.'); dot != std::string::npos)
            tn = tn.substr(dot + 1);
        auto sep1 = tn.find("__");
        if (sep1 != std::string::npos) {
            auto sep2 = mname::sig_boundary(tn, sep1 + 2);
            if (sep2 == std::string::npos) sep2 = tn.find("__", sep1 + 2);
            if (sep2 != std::string::npos) sig = tn.substr(sep2);
        }
    }
    std::string bare = std::string(concrete) + "__" + std::string(method) + sig;
    return pkg.empty() ? bare : std::string(pkg) + "." + bare;
}

// The exact instance a method call on a concrete struct receiver calls, when
// `tmpl_name` (the call's resolved symbol) IS one of that struct's method
// templates — answered by the owner's template registry, never by the name's
// shape. Empty otherwise (a trait-object call, a free fn, an abstract receiver).
// Slice 2 of ADR 0028: codegen and both borrow checkers read the callee by
// name, so the name must be the instance, not the template.
// #438: the `eq` instance for a concrete element type, found by SIGNATURE —
// a function whose method base is `eq` and whose two parameters are that type
// (by value for a slice, by shared reference otherwise). Cached by the type's
// UID because a tuple comparison asks once per element.
//
// Not by name: the caller used to scan for a `<T>__eq__f__` prefix, which
// cannot tell two packages' same-named types apart and, on a miss, invented a
// callee that no declaration carries.
std::string Mono::eq_instance_for(TypeRef et, TypeRef et_ref) {
    // Types are interned, so the handle itself is the identity of the element
    // type within this pool; `type_str` would be a spelling again.
    const uint64_t key = uint64_t(reinterpret_cast<uintptr_t>(TypeRef(et).addr()));
    if (auto it = eq_instance_cache_.find(key); it != eq_instance_cache_.end())
        return it->second;
    const bool by_value = bool(slice_ref_pointee_of(et));
    TypeRef want = by_value ? et : et_ref;
    auto matches = [&](lir_view::FunctionView fn, const TypePoolImpl* pool) {
        if (fn.method_base() != "eq") return false;
        auto ps = fn.params();
        if (ps.size() != 2) return false;
        return types_equal(ps[0].type(pool), want) && types_equal(ps[1].type(pool), want);
    };
    std::string sym;
    for (auto& fn : out_.functions)
        if (matches(fn, out_.type_pool.impl())) { sym = std::string(fn.name()); break; }
    if (sym.empty())
        for (auto& fn : in_.functions)   // in_.type_pool was moved into out_
            if (matches(fn, out_.type_pool.impl())) { sym = std::string(fn.name()); enqueue_free_fn(sym); break; }
    // A GENERIC impl (`impl<T: Eq> Eq for Option<T>`) has no instance until one
    // is demanded: unify its `eq` template's `&Option<T>` with the element and
    // request that instance, named as a generic call names it.
    if (sym.empty() && et && !by_value &&
        (TypeRef(et).kind() == LogosType::Kind::Enum || TypeRef(et).kind() == LogosType::Kind::Struct) &&
        !TypeRef(et).type_args().empty()) {
        // Template decls are read through the OUTPUT pool, as the scan reads
        // them (impl_target_pattern etc.).
        const TypePoolImpl* ipool = out_.type_pool.impl();
        for (auto& [kn, fp] : templates_) {
            if (!fp || fp.method_base() != "eq") continue;
            auto ps = fp.params();
            if (ps.size() != 2) continue;
            TypeRef p0 = ps[0].type(ipool);
            if (!p0 || TypeRef(p0).kind() != LogosType::Kind::Ref || !TypeRef(p0).pointee()) continue;
            SubstMap sb;
            if (!unify_impl_target(et, TypeRef(p0).pointee(), sb)) continue;
            std::vector<TypeRef> targs;
            bool all = true;
            for (auto& tp : fp.type_params()) {
                auto it = sb.find(std::string(tp.name()));
                if (it == sb.end()) { all = false; break; }
                targs.push_back(it->second);
            }
            if (!all || targs.empty()) continue;
            std::string mangled = mangle(std::string(fp.name()), targs);
            if (!done_.count(mangled)) {
                done_.insert(mangled);
                worklist_.push_back({mangled, fp, std::move(sb), {}, depth_ + 1, {}});
            }
            sym = std::move(mangled);
            break;
        }
    }
    eq_instance_cache_.emplace(key, sym);
    return sym;
}


// `trait` is the trait's qualified identity (`logos.lang.cmp::Eq`) when the
// caller holds it, and then only that trait answers; a bare spelling (a call's
// recorded `tag_trait`) matches the identity's last segment.
bool Mono::trait_names_(std::string_view identity, std::string_view trait) {
    if (trait.find("::") != std::string_view::npos) return identity == trait;
    if (auto p = identity.rfind("::"); p != std::string_view::npos) identity = identity.substr(p + 2);
    if (auto p = identity.rfind('.'); p != std::string_view::npos) identity = identity.substr(p + 1);
    return identity == trait;
}

bool Mono::impl_trait_args_match_(lir_view::ImplView impl, const TypePoolImpl* pool,
                                  const std::vector<TypeRef>* trait_args, SubstMap* bindings) {
    if (!trait_args || trait_args->empty()) return true;
    auto ita = impl.trait_type_args(pool);
    if (ita.size() != trait_args->size()) return ita.empty();
    SubstMap local;
    SubstMap& b = bindings ? *bindings : local;
    for (size_t i = 0; i < ita.size(); ++i) {
        TypeRef c = (*trait_args)[i], p = ita[i];
        if (!c || !p) continue;
        // A const argument (`BtBranch<K, 1>`) is its VALUE: two literals are
        // the same argument when they are the same number, whichever pool or
        // literal node carries them.
        if (c.const_val() && p.const_val() && p.kind() != LogosType::Kind::ConstVar) {
            if (*c.const_val() != *p.const_val()) return false;
            continue;
        }
        if (!unify_impl_target(c, p, b)) return false;
    }
    return true;
}

std::string Mono::trait_item_symbol_(std::string_view trait, TypeRef self, std::string_view method,
                                     int64_t arity, const std::vector<TypeRef>* arg_types,
                                     const std::vector<TypeRef>* trait_args,
                                     const std::vector<TypeRef>* method_args,
                                     const std::vector<TypeRef>* param_arg_types) {
    std::string sym = select_trait_item_(trait, self, method, arity, arg_types, trait_args, method_args,
                                         param_arg_types);
    if (pruning_() && !sym.empty()) enqueue_free_fn(sym);
    return sym;
}

// rustc's clone shim: a Copy closure is copied; otherwise the struct is built from each
// field's clone (a scalar or reference copied, a closure field expanded the same way).
lir_view::ExprRef Mono::closure_clone_(lir_view::ExprRef r, TypeRef c) {
    using K = LogosType::Kind;
    using C = lir_schema::expr::Code;
    auto at = [&](const uint8_t* p) { return lir_view::ExprRef(out_.type_pool.arena(), p); };
    // A receiver other than a place over a binding (a call, a hoisted temporary's block) is
    // evaluated once, into a `let`; each field reads that.
    std::function<bool(lir_view::ExprRef)> place = [&](lir_view::ExprRef e) {
        const C k = e.kind();
        return k == C::VarRef || k == C::AddrOf ||
               (k == C::AddrOfTemp && place(lir_view::EAddrOfTempView{e}.inner())) ||
               (k == C::Deref && place(lir_view::EDerefView{e}.operand())) ||
               (k == C::FieldRead && place(lir_view::EFieldReadView{e}.receiver())) ||
               (k == C::TupleIndex && place(lir_view::ETupleIndexView{e}.receiver()));
    };
    if (!place(r)) {
        const std::string nm = std::format("__clone_recv_{}", clone_recv_seq_++);
        const TypeRef rt = r.type(out_.type_pool.impl());
        lir_view::StmtRef let(out_.type_pool.arena(), lir_mirror_emit_let(out_, 0, nm, rt, r, false));
        auto body = closure_clone_(at(lir_mirror_emit_var_ref(out_, rt, nm)), c);
        return body ? at(lir_mirror_emit_block_expr(out_, c, lir_mirror_block(out_, {let}), body)) : body;
    }
    auto self = at(lir_mirror_emit_deref(out_, c, r));
    if (obl::select(obl_table_now_(), obl_env_(), obl_env_().lang.copy, c, {}).holds()) return self;
    std::vector<lir_view::ExprRef> elems;
    auto caps = c.closure_captures();
    for (uint32_t i = 0; i < caps.size(); ++i) {
        TypeRef f = caps[i];
        auto fld = at(lir_mirror_emit_tuple_index(out_, f, self, i));
        if (is_primitive_scalar_kind(f.kind()) || f.kind() == K::Ref || f.kind() == K::Ptr) {
            elems.push_back(fld);
            continue;
        }
        LogosTypeBuilder rb; rb.kind = K::Ref; rb.pointee = f;
        auto fr = at(lir_mirror_emit_addr_of_temp(out_, out_.type_pool.alloc(std::move(rb)), fld, false,
                                                  lir_schema::expr::BorrowOrigin::Desugar));
        std::string sym = f.kind() == K::Closure ? "" : trait_item_symbol_(obl_env_().lang.clone, f, "clone", 1);
        auto e = f.kind() == K::Closure ? closure_clone_(fr, f)
               : sym.empty() ? lir_view::ExprRef{}
                             : at(lir_mirror_emit_method_call(out_, f, fr, "clone", sym, {}, {}, -1, "", "", ""));
        if (!e) return {};
        elems.push_back(e);
    }
    return at(lir_mirror_emit_tuple_lit(out_, c, elems));
}

// The lower rank wins: a function's rank is its index; a method's is above
// every function's, ordered by its struct's index, then by when it was seen.
void Mono::FnByName::note(std::string_view name, uint64_t rank, lir_view::FunctionView f) {
    auto [it, fresh] = first.try_emplace(std::string(name), rank, f);
    if (!fresh && rank < it->second.first) it->second = {rank, f};
}

void Mono::FnByName::note_method(size_t si, lir_view::FunctionView m) {
    if (si < structs && m) note(m.name(), (uint64_t(1) << 63) | (uint64_t(si) << 32) | ++seq, m);
}

lir_view::FunctionView Mono::FnByName::find(const lir::LProgram& p, std::string_view name) {
    for (; fns < p.functions.size(); ++fns)
        if (auto& f = p.functions[fns]) note(f.name(), fns, f);
    for (; structs < p.structs.size();) {
        const size_t si = structs++;
        p.structs[si].each_method([&](lir_view::FunctionView m) { note_method(si, m); });
    }
    auto it = first.find(std::string(name));
    return it == first.end() ? lir_view::FunctionView{} : it->second.second;
}

std::string Mono::select_trait_item_(std::string_view trait, TypeRef self, std::string_view method,
                                     int64_t arity, const std::vector<TypeRef>* arg_types,
                                     const std::vector<TypeRef>* trait_args,
                                     const std::vector<TypeRef>* method_args,
                                     const std::vector<TypeRef>* param_arg_types) {
    TypeRef rt = self;
    if (!rt || contains_typevar(rt)) return {};
    using K = LogosType::Kind;
    const auto rk = TypeRef(rt).kind();
    // A primitive self (`impl Eq for i64`): its impls are nominal, keyed by the
    // type's own spelling, and never generic.
    const bool prim = is_primitive_scalar_kind(rk);
    if (!prim && rk != K::Struct && rk != K::ZonedStruct) {
        if (std::string r = shape_trait_item_symbol_(trait, rt, method, arity, trait_args, method_args,
                                                     param_arg_types); !r.empty())
            return r;
        return blanket_trait_item_symbol_(trait, rt, method, arity, trait_args, method_args, param_arg_types);
    }
    std::string base = prim ? type_str(rt) : std::string(TypeRef(rt).struct_name());
    if (auto p = base.find("$G"); !prim && p != std::string::npos) base = base.substr(0, p);
    if (auto p = base.find("$M"); !prim && p != std::string::npos) base = base.substr(0, p);
    const std::string pkg = prim ? std::string() : std::string(TypeRef(rt).pkg_name());
    // The function a symbol names: a free function, or a method of a struct
    // template (a generic impl's methods travel on the template).
    // Types are read through the OUTPUT pool: mono moved the input's pool
    // into it, so `in_.type_pool` is empty and a type read through it is null
    // (a template's parameter types then unify with nothing).
    // First match in out_, then in_.
    auto find_fn = [&](std::string_view sym, const TypePoolImpl** pool_out) -> lir_view::FunctionView {
        lir_view::FunctionView f = out_fn_by_name_.find(out_, sym);
        if (!f) f = in_fn_by_name_.find(in_, sym);
        if (f) *pool_out = out_.type_pool.impl();
        return f;
    };
    std::string best, best_exact;
    bool ambiguous = false, ambiguous_exact = false;
    // ADR 0030 S9 row 4: C-OBL selects the impls; this loop names their method.
    const auto cands = impl_candidates_(trait, rt, trait_args);
    for (auto* prog : {&out_}) {
        const TypePoolImpl* ipool = out_.type_pool.impl();   // in_.type_pool was moved into out_
        // ADR 0061 D5: rank by rank up the chain; the first rank that answers wins.
        int max_rank = 0;
        for (auto& [_i, r] : cands) max_rank = std::max(max_rank, r);
        for (int want = 0; want <= max_rank && best.empty() && !ambiguous; ++want)
        for (auto& impl : prog->impls) {
            if (impl.is_blanket() || !cands.count(uint32_t(&impl - prog->impls.data())) ||
                cands.at(uint32_t(&impl - prog->impls.data())) != want) continue;
            // The trait arguments bind the impl's parameters they name
            // (`impl<T> A<T> for i64` at `A<f64>`: T = f64).
            SubstMap tb;
            (void)impl_trait_args_match_(impl, ipool, trait_args, &tb);
            // The impl's target: a generic pattern (`impl<T> Add for V<T>`) or a
            // nominal type (`impl Add for V`), the same type as `self`.
            TypeRef pat = impl.target_typeref(ipool);
            // Generic: the pattern has a type or a const parameter (`Poly<N>`).
            std::function<bool(TypeRef)> has_param = [&](TypeRef t) -> bool {
                if (!t) return false;
                const auto k = TypeRef(t).kind();
                if (k == LogosType::Kind::TypeVar || k == LogosType::Kind::ConstVar) return true;
                for (auto a : TypeRef(t).type_args()) if (has_param(a)) return true;
                return (TypeRef(t).pointee() && has_param(TypeRef(t).pointee())) ||
                       (TypeRef(t).elem() && has_param(TypeRef(t).elem()));
            };
            const bool generic = pat && has_param(pat);
            for (auto sym : impl.method_symbols()) {
                const TypePoolImpl* fpool = nullptr;
                auto fn = find_fn(sym, &fpool);
                if (!fn || fn.method_base() != method) continue;
                if (arity >= 0 && !fn.is_vararg() && int64_t(fn.param_count()) != arity) continue;
                // A method-level generic (`fn hash<H>`) of a nominal impl: every
                // template parameter is the method's, filled from the call. Of a
                // generic struct impl: not this resolver's answer.
                const size_t mn = method_args ? method_args->size() : 0;
                // A generic impl's method that travels on the struct template
                // (no parameters of its own) is named by the struct's instance;
                // one whose template carries the impl's parameters flattened in
                // (`impl CtrFamily for CtrClass<CFG>`'s statics, `Vec<T>`'s
                // `from_iter<I>`) is instantiated like any template, its impl
                // parameters bound by unifying the pattern with Self.
                bool flat = false, own_generics = false;
                if (generic && !fn.type_params_empty()) {
                    std::vector<std::string> pvars;
                    if (pat) collect_pattern_typevars(pat, pvars);
                    StrSet fps;
                    fn.each_type_param([&](lir_view::FnTParamView tp) { fps.insert(std::string(tp.name())); });
                    flat = true;
                    for (auto& pv : pvars) flat = flat && fps.count(pv);
                    // Otherwise a method of the struct template with generics of
                    // its own (`Vec<T>::from_iter<I>`): its instance is keyed by
                    // the struct's arguments followed by the method's.
                    own_generics = !flat;
                }
                if (generic && !flat && !own_generics && mn) continue;
                SubstMap pb;
                if (flat && !(pat && unify_impl_target(rt, pat, pb))) continue;
                if (own_generics) {
                    SubstMap ab;
                    if (param_arg_types) {
                        auto ps = fn.params();
                        for (size_t i = 0; i < ps.size() && i < param_arg_types->size(); ++i)
                            if ((*param_arg_types)[i])
                                (void)unify_impl_target((*param_arg_types)[i], ps[i].type(fpool), ab);
                    }
                    std::vector<TypeRef> full = impl_leading_args_(fn, rt);
                    size_t mi = 0;
                    bool bound = true;
                    fn.each_type_param([&](lir_view::FnTParamView tp) {
                        if (!bound) return;
                        if (mi < mn) { full.push_back((*method_args)[mi++]); return; }
                        if (auto it = ab.find(std::string(tp.name())); it != ab.end() && it->second) {
                            full.push_back(it->second);
                            return;
                        }
                        bound = false;
                    });
                    bool concrete = bound && mi == mn;
                    for (auto a : full) if (!a || contains_typevar(a)) concrete = false;
                    if (!concrete) continue;
                    std::string name = mangle(std::string(sym), full);
                    enqueue_if_needed(name, full);
                    if (best.empty()) best = name; else if (best != name) ambiguous = true;
                    continue;
                }
                // A nominal impl's template parameters: the impl's, bound by the
                // trait arguments (or the pattern), then the method's own from the
                // call — spelled, or inferred from a static call's arguments.
                std::vector<TypeRef> targs;
                if (!generic || flat) {
                    for (auto& [k, v] : pb) if (!tb.count(k)) tb[k] = v;
                    SubstMap ab;
                    if (param_arg_types) {
                        auto ps = fn.params();
                        for (size_t i = 0; i < ps.size() && i < param_arg_types->size(); ++i)
                            if ((*param_arg_types)[i])
                                (void)unify_impl_target((*param_arg_types)[i], ps[i].type(fpool), ab);
                    }
                    bool bound = true;
                    size_t mi = 0;
                    fn.each_type_param([&](lir_view::FnTParamView tp) {
                        if (!bound) return;
                        if (auto it = tb.find(std::string(tp.name())); it != tb.end() && it->second) {
                            targs.push_back(it->second);
                            return;
                        }
                        if (mi < mn) { targs.push_back((*method_args)[mi++]); return; }
                        if (auto it = ab.find(std::string(tp.name())); it != ab.end() && it->second) {
                            targs.push_back(it->second);
                            return;
                        }
                        bound = false;
                    });
                    if (!bound || mi != mn) continue;
                    bool concrete = true;
                    for (auto a : targs) if (!a || contains_typevar(a)) concrete = false;
                    if (!concrete) continue;
                }
                // An impl parameter Self leaves open (`impl<T, const N: usize> PartialEq<[U; N]> for
                // W<T>`): bound by the trait arguments, its instance is the struct's method at those too.
                if (generic && !flat && !prim) {
                    bool open = false;
                    std::string name = open_param_instance_(
                        rt, fn, method_instance_name(concrete_struct_name(rt), pkg, base, method, sym), tb, &open);
                    if (open) continue;
                    if (!name.empty()) {
                        if (best.empty()) best = name; else if (best != name) ambiguous = true;
                        continue;
                    }
                }
                std::string name = generic && !flat && !prim
                                       ? method_instance_name(concrete_struct_name(rt), pkg, base, method, sym)
                                   : !targs.empty() ? mangle(std::string(sym), targs)
                                                    : std::string(sym);
                if (!targs.empty()) enqueue_if_needed(name, targs);
                // The struct instance's method is emitted on demand: Self may be
                // an instance only this call names (`T::N` at `T = S<S<Z>>`).
                if (generic && !flat && !prim) enqueue_method_inst(rt, std::string(method));
                if (best.empty()) best = name; else if (best != name) ambiguous = true;
                if (!arg_types || generic) continue;
                auto ps = fn.params();
                if (ps.size() != arg_types->size() + 1) continue;
                bool exact = true;
                for (size_t i = 0; exact && i < arg_types->size(); ++i)
                    exact = (*arg_types)[i] && types_equal(ps[i + 1].type(fpool), (*arg_types)[i]);
                if (!exact) continue;
                if (best_exact.empty()) best_exact = name; else if (best_exact != name) ambiguous_exact = true;
            }
        }
    }
    if (!ambiguous) return best.empty() ? blanket_trait_item_symbol_(trait, rt, method, arity, trait_args, method_args,
                                                                     param_arg_types)
                                        : best;
    return ambiguous_exact ? std::string() : best_exact;
}

// A blanket impl (`impl<DT: Primitive + Ord> ContainerOrd for DT`) applies to a
// Self that satisfies its bounds — asked of the trait engine by identity — and
// binds its target type variable to Self; the method's own generics come from
// the call. Coherence leaves at most one; two is no answer. Asked only when no
// impl names Self itself.
std::string Mono::blanket_trait_item_symbol_(std::string_view trait, TypeRef self,
                                             std::string_view method, int64_t arity,
                                             const std::vector<TypeRef>* trait_args,
                                             const std::vector<TypeRef>* method_args,
                                             const std::vector<TypeRef>* param_arg_types) {
    std::string best;
    std::vector<TypeRef> best_args;
    bool ambiguous = false;
    // ADR 0030 S9 row 4: C-OBL selects the blanket impls whose bounds Self meets.
    const auto cands = impl_candidates_(trait, self, trait_args);
    for (auto* prog : {&out_}) {
        const TypePoolImpl* ipool = out_.type_pool.impl();   // in_.type_pool was moved into out_
        // ADR 0061 D5: rank by rank up the chain; the first rank that answers wins.
        int max_rank = 0;
        for (auto& [_i, r] : cands) max_rank = std::max(max_rank, r);
        for (int want = 0; want <= max_rank && best.empty() && !ambiguous; ++want)
        for (auto& impl : prog->impls) {
            if (!impl.is_blanket() || !cands.count(uint32_t(&impl - prog->impls.data())) ||
                cands.at(uint32_t(&impl - prog->impls.data())) != want) continue;
            // The trait arguments bind the impl's parameters they name (the
            // OUTPUT `T` of `impl<S, T: MkFrom<S>> Into2<T> for S`).
            SubstMap tb;
            (void)impl_trait_args_match_(impl, ipool, trait_args, &tb);
            const std::string tv(impl.target_type());
            for (auto sym : impl.method_symbols()) {
                auto tit = templates_.find(std::string(sym));
                if (tit == templates_.end()) continue;
                lir_view::FunctionView fn = tit->second;
                if (fn.method_base() != method) continue;
                if (arity >= 0 && !fn.is_vararg() && int64_t(fn.param_count()) != arity) continue;
                std::vector<TypeRef> targs;
                bool bound = true;
                size_t mi = 0;
                fn.each_type_param([&](lir_view::FnTParamView tp) {
                    if (!bound) return;
                    if (tp.name() == tv) { targs.push_back(self); return; }
                    if (auto it = tb.find(std::string(tp.name())); it != tb.end() && it->second &&
                        !contains_typevar(it->second)) { targs.push_back(it->second); return; }
                    if (method_args && mi < method_args->size()) { targs.push_back((*method_args)[mi++]); return; }
                    bound = false;
                });
                if (!bound || mi != (method_args ? method_args->size() : 0)) continue;
                std::string name = mangle(std::string(sym), targs);
                if (best.empty()) { best = name; best_args = targs; }
                else if (best != name) ambiguous = true;
            }
        }
    }
    if (ambiguous || best.empty()) return {};
    enqueue_if_needed(best, best_args);
    return best;
}

// A structural self (`(i64, char)`, `[i64]`, `[i64; 2]`, `&i64`): the impls that
// can apply are patterns over the shape (`impl<A...> Eq for (A...)`,
// `impl<T> Tr for [T]`, `impl<T, const N: usize> Tr for [T; N]`,
// `impl<T> Tr for &T`). The impl is the one whose pattern unifies with `self`;
// the callee is its method's template at those bindings, enqueued. A pack
// parameter takes the whole tuple; an array pattern's length variable takes the
// array's length. No match, or two, is no answer.
std::string Mono::shape_trait_item_symbol_(std::string_view trait, TypeRef self,
                                           std::string_view method, int64_t arity,
                                           const std::vector<TypeRef>* trait_args,
                                           const std::vector<TypeRef>* method_args,
                                           const std::vector<TypeRef>* param_arg_types) {
    using K = LogosType::Kind;
    std::string best;
    std::vector<TypeRef> best_args;
    bool ambiguous = false;
    // ADR 0030 S9 row 4: C-OBL selects the impls (a nominal `&[u8]` impl —
    // Logos's `impl … for str` — only when nothing else answers); this loop
    // binds and names their method.
    const auto cands = impl_candidates_(trait, self, trait_args);
    for (auto* prog : {&out_}) {
        const TypePoolImpl* ipool = out_.type_pool.impl();   // in_.type_pool was moved into out_
        // ADR 0061 D5: rank by rank up the chain; the first rank that answers wins.
        int max_rank = 0;
        for (auto& [_i, r] : cands) max_rank = std::max(max_rank, r);
        for (int want = 0; want <= max_rank && best.empty() && !ambiguous; ++want)
        for (auto& impl : prog->impls) {
            if (impl.is_blanket() || !cands.count(uint32_t(&impl - prog->impls.data())) ||
                cands.at(uint32_t(&impl - prog->impls.data())) != want) continue;
            SubstMap tb;
            (void)impl_trait_args_match_(impl, ipool, trait_args, &tb);
            TypeRef pat = impl.target_typeref(ipool);
            // A nominal impl with no recorded pattern (`impl Debug for Ordering`,
            // `impl Pattern for str`): nothing to bind but the method's own.
            const bool nominal = !pat;
            for (auto sym : impl.method_symbols()) {
                lir_view::FunctionView fn{};
                if (auto tit = templates_.find(std::string(sym)); tit != templates_.end()) fn = tit->second;
                // A non-generic impl's method is an ordinary function.
                for (auto* pr : {&out_, &in_})
                    for (auto& f : pr->functions)
                        if (!fn && f.name() == sym) fn = f;
                if (!fn) continue;
                if (fn.method_base() != method) continue;
                if (arity >= 0 && !fn.is_vararg() && int64_t(fn.param_count()) != arity) continue;
                SubstMap b;
                std::vector<TypeRef> pack;
                std::string pack_name;
                fn.each_type_param([&](lir_view::FnTParamView tp) {
                    if (tp.is_variadic()) pack_name = std::string(tp.name());
                });
                const auto pk = pat ? TypeRef(pat).kind() : K::Void;
                if (!pack_name.empty()) {
                    // `(A...)`: the pattern is the one-element tuple of the pack.
                    if (pk != K::Tuple || TypeRef(self).kind() != K::Tuple) continue;
                    auto pe = TypeRef(pat).tuple_elems();
                    if (pe.size() != 1 ||
                        TypeRef(pe[0]).kind() != K::TypeVar || TypeRef(pe[0]).type_var_name() != pack_name)
                        continue;
                    pack = TypeRef(self).tuple_elems();
                } else if (pk == K::Array && TypeRef(self).kind() == K::Array &&
                           !TypeRef(pat).arr_size_var().empty()) {
                    if (!unify_impl_target(TypeRef(self).elem(), TypeRef(pat).elem(), b)) continue;
                    LogosTypeBuilder nl;
                    nl.kind = K::IntLit;
                    nl.const_val = int64_t(TypeRef(self).arr_size());
                    b[std::string(TypeRef(pat).arr_size_var())] = out_.type_pool.alloc(nl);
                } else if (!nominal && !unify_impl_target(self, pat, b)) {
                    continue;
                }
                // The template's parameters, in its order: the impl's, bound by
                // the pattern, then the method's own, filled from the call.
                SubstMap ab;
                if (param_arg_types) {
                    auto ps = fn.params();
                    for (size_t i = 0; i < ps.size() && i < param_arg_types->size(); ++i)
                        if ((*param_arg_types)[i])
                            (void)unify_impl_target((*param_arg_types)[i], ps[i].type(out_.type_pool.impl()), ab);
                }
                std::vector<TypeRef> targs;
                bool bound = true;
                size_t mi = 0;
                fn.each_type_param([&](lir_view::FnTParamView tp) {
                    if (!bound) return;
                    if (tp.is_variadic()) { targs.insert(targs.end(), pack.begin(), pack.end()); return; }
                    if (auto it = b.find(std::string(tp.name())); it != b.end()) { targs.push_back(it->second); return; }
                    if (auto it = tb.find(std::string(tp.name())); it != tb.end() && it->second &&
                        !contains_typevar(it->second)) { targs.push_back(it->second); return; }
                    if (method_args && mi < method_args->size()) { targs.push_back((*method_args)[mi++]); return; }
                    if (auto it = ab.find(std::string(tp.name())); it != ab.end() && it->second &&
                        !contains_typevar(it->second)) { targs.push_back(it->second); return; }
                    bound = false;
                });
                if (!bound || mi != (method_args ? method_args->size() : 0)) continue;
                std::string name = targs.empty() ? std::string(sym) : mangle(std::string(sym), targs);
                if (best.empty()) { best = name; best_args = targs; }
                else if (best != name) ambiguous = true;
            }
        }
    }
    if (ambiguous || best.empty()) return {};
    if (!best_args.empty()) enqueue_if_needed(best, best_args);
    return best;
}

TypeRef Mono::dst_struct_(TypeRef t) {
    return dst_ptr_(t) ? t.pointee() : t;
}

// The instance of a struct template's method `fn` at the struct `rt` whose impl parameters Self
// leaves open (`impl<T, const N: usize> PartialEq<[U; N]> for W<T>`'s N) are bound in `binds` (the
// trait arguments of a call, or the enclosing instance's substitution): `base_inst` with those
// arguments, enqueued under that name. Empty when no parameter is open; `*open` when one is unbound.
std::string Mono::open_param_instance_(TypeRef rt, lir_view::FunctionView fn, const std::string& base_inst,
                                       const SubstMap& binds, bool* open) {
    if (open) *open = false;
    if (!rt || !fn) return {};
    const auto rk = TypeRef(rt).kind();
    if (rk != LogosType::Kind::Struct && rk != LogosType::Kind::ZonedStruct) return {};
    TypeRef pat = fn.impl_target_pattern(out_.type_pool.impl());
    SubstMap full;
    if (pat && !unify_impl_target(rt, pat, full)) return {};
    // A parameter the others' bounds fix (`impl<A, I: Iterator<Item = A>>`) is Self's, not open; the
    // call's trait arguments come first, the completion only for what they leave.
    SubstMap fixed = full;
    complete_impl_subst_(fn, fixed, /*assoc_only=*/true);
    std::vector<TypeRef> extra;
    bool any = false;
    for (auto tp : fn.impl_type_params()) {
        const std::string tn(tp.name());
        if (full.count(tn)) continue;
        auto it = binds.find(tn);
        if (it == binds.end() || !it->second || contains_typevar(it->second)) {
            if (auto f = fixed.find(tn); f != fixed.end() && f->second && !contains_typevar(f->second)) continue;
            if (open) *open = true;
            return {};
        }
        any = true;
        full[tn] = it->second;
        extra.push_back(it->second);
    }
    if (!any) return {};
    std::string name = mangle(base_inst, extra);
    if (done_methods_.insert(name).second) {
        record_needed_struct(rt);
        std::string base{TypeRef(rt).struct_name()};
        if (auto p = base.find("$G"); p != std::string::npos) base = base.substr(0, p);
        if (auto p = base.find("$M"); p != std::string::npos) base = base.substr(0, p);
        method_worklist_.push_back({concrete_struct_name(rt), std::string(TypeRef(rt).pkg_name()), base,
                                    std::string(fn.method_base()), fn, std::move(full), {}, depth_, name});
    }
    return name;
}

std::string Mono::exact_method_instance(TypeRef recv_t, std::string_view method,
                                        std::string_view tmpl_name) {
    TypeRef rt = recv_t;
    // `&S` / `&mut S` / `*mut S` (a raw-pointer self, `Arc::clone_arc`).
    while (rt && (TypeRef(rt).kind() == LogosType::Kind::Ref ||
                  TypeRef(rt).kind() == LogosType::Kind::MutRef ||
                  TypeRef(rt).kind() == LogosType::Kind::Ptr) && TypeRef(rt).pointee())
        rt = TypeRef(rt).pointee();
    rt = dst_struct_(rt);
    if (!rt || (TypeRef(rt).kind() != LogosType::Kind::Struct &&
                TypeRef(rt).kind() != LogosType::Kind::ZonedStruct))
        return {};
    if (TypeRef(rt).type_args().empty() || contains_typevar(rt)) return {};
    std::string base{TypeRef(rt).struct_name()};
    if (auto p = base.find("$G"); p != std::string::npos) base = base.substr(0, p);
    std::string pkg{TypeRef(rt).pkg_name()};
    auto* smt = find_struct_method_templates_guarded(pkg, base);
    bool is_template = false;
    lir_view::FunctionView tmpl;
    if (smt)
        for (auto& [sn, fp] : *smt)
            if (fp.name() == tmpl_name) { is_template = true; tmpl = fp; break; }
    // A bound-discriminated family: the call names one twin's template, the
    // instance belongs to the family its arguments select (ADR 0030 S9 row 2).
    if (tmpl) {
        const auto ta = TypeRef(rt).type_args();
        if (auto family = instance_family_fp_(pkg, base, std::vector<TypeRef>(ta.begin(), ta.end()));
            family && method_impl_fp_(tmpl) != *family) {
            lir_view::FunctionView twin;
            for (auto& [sn, fp] : *smt)
                if (fp.method_base() == tmpl.method_base() && fp.param_count() == tmpl.param_count() &&
                    method_impl_fp_(fp) == *family) {
                    if (twin) return {};   // two twins of one family: no exact instance
                    twin = fp;
                }
            if (!twin) return {};
            return method_instance_name(concrete_struct_name(rt), pkg, base, method, twin.name());
        }
    }
    // A partial specialization's method (`impl<E> PkdA<[E]> { fn tag }`,
    // `impl<V> Map<Bitmap, V>`) is a method template of the same family,
    // registered with the spec, not in the base's table (which a #[datatype]
    // base may not have at all): `[pkg.]<base>__<method>__…` names it.
    if (!is_template) {
        const std::string head = (pkg.empty() ? std::string() : pkg + ".") + base + "__" + std::string(method) + "__";
        is_template = tmpl_name.starts_with(head);
    }
    if (!is_template) return {};
    return method_instance_name(concrete_struct_name(rt), pkg, base, method, tmpl_name);
}

void Mono::drain_method_worklist() {
    while (!method_worklist_.empty()) {
        auto item = std::move(method_worklist_.back());
        method_worklist_.pop_back();

        lir_view::FunctionView tmpl = item.tmpl;

        // Find the target struct in out_.structs (it must already exist —
        // struct shells are emitted before any method enqueue can fire).
        lir_view::StructView* target = nullptr;
        // Pkg-aware disambig when two same-named clones coexist.
        for (auto& sd : out_.structs)
            if (sd.name() == item.concrete_struct &&
                (item.struct_pkg.empty() || sd.pkg() == item.struct_pkg)) {
                target = &sd; break;
            }
        if (!target)
            for (auto& sd : out_.structs)
                if (sd.name() == item.concrete_struct) { target = &sd; break; }
        if (!target) {
            if (!item.dest_name.empty()) deferred_named_methods_.push_back(std::move(item));
            continue;
        }

        // Build pkg-qualified dest_name preserving the template's sig suffix
        // (`__f__sig` / `__g__sig`). With unification, the method template's
        // name is `[pkg.]Base__method__[fg]__sig`; the cloned method should
        // be `[pkg.]Concrete__method__[fg]__sig`.
        std::string dest_name = !item.dest_name.empty()
                                    ? item.dest_name
                                    : method_instance_name(item.concrete_struct, item.struct_pkg,
                                                           item.base_struct, item.method_name, tmpl.name());
        bool exists = false;
        target->each_method([&](lir_view::FunctionView m) {
            if (m.name() == dest_name) exists = true;
        });
        if (exists) continue;
        // Specialization: a non-generic `impl Foo<Concrete>` lowers to a
        // free-fn under this exact mangled name. Don't clone the blanket
        // body — the passthrough free-fn path emits the correct one.
        if (in_fn_index_now_().nongeneric.count(dest_name)) continue;

        complete_impl_subst_(tmpl, item.subst);
        if (impl_param_open_(tmpl, item.subst)) continue;
        if (!method_bound_ok(tmpl, item.subst)) continue;

        depth_ = item.depth;
        // Binary-symbol fast path: pre-baked struct-method instance in the
        // archive. Push a signature-only stub so mlir_gen can forward-declare
        // it; skip the deep body clone + scan_fn.
        if (!instance_keeps_body(tmpl) && binary_has_link(dest_name, item.struct_pkg)) {
            auto stub = clone_fn_signature(tmpl, item.subst, item.packs);
            stub.str_always(lir_schema::decl_keys::NAME, dest_name);
            lir_mirror_struct_append_method(out_, *target, stub.view<lir_view::FunctionView>());
            out_fn_by_name_.note_method(size_t(target - out_.structs.data()), stub.view<lir_view::FunctionView>());
            ++stats_.method_instances;
            note_method_worklist_size(method_worklist_.size());
            continue;
        }
        auto cloned = clone_fn(tmpl, item.subst, item.packs, dest_name);
        cloned.str_always(lir_schema::decl_keys::NAME, dest_name);
        auto cloned_v = cloned.view<lir_view::FunctionView>();
        lir_mirror_struct_append_method(out_, *target, cloned_v);
        out_fn_by_name_.note_method(size_t(target - out_.structs.data()), cloned_v);
        scan_fn(cloned_v);
        ++stats_.method_instances;
        note_method_worklist_size(method_worklist_.size());
    }
    depth_ = 0;
}

} // namespace logos::compiler
