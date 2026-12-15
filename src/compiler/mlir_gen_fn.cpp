// Logos project — https://github.com/victor-smirnov/logos
//
// mlir_gen_fn.cpp — heap helpers, function type, forward declaration, function body.

#include "mlir_gen_impl.hpp"

namespace logos::compiler {

using namespace lir;

// ---------------------------------------------------------------------------
// Heap: ADR 0056 D3
// ---------------------------------------------------------------------------

// rustc's declarations of `__rust_alloc` and kin: `allockind` (alloc 1, realloc 2, free 4, uninitialized 8,
// zeroed 16, aligned 32), `allocsize` (argument << 32 | no count), `allocalign` / `allocptr` on the arguments.
void MLIRGenImpl::mark_heap_shim_(mlir::func::FuncOp f) {
    struct Shim { const char* name; int64_t kind; int ptr, align, size; };
    static constexpr Shim kShims[] = {{"__logos_alloc", 41, -1, 1, 0}, {"__logos_alloc_zeroed", 49, -1, 1, 0},
                                      {"__logos_dealloc", 4, 0, -1, -1}, {"__logos_realloc", 34, 0, 2, 3}};
    auto it = std::find_if(std::begin(kShims), std::end(kShims), [&](const Shim& s) { return f.getSymName() == s.name; });
    if (it == std::end(kShims) || !f.isDeclaration()) return;
    auto unit = builder_.getUnitAttr();
    auto kv = [&](llvm::StringRef k, llvm::StringRef v) { return builder_.getArrayAttr({builder_.getStringAttr(k), builder_.getStringAttr(v)}); };
    llvm::SmallVector<mlir::Attribute> pt{builder_.getStringAttr("nounwind"), kv("allockind", std::to_string(it->kind)),
                                          kv("alloc-family", "__logos_alloc")};
    if (it->size >= 0) pt.push_back(kv("allocsize", std::to_string((uint64_t(it->size) << 32) | 0xFFFFFFFFu)));
    f->setAttr("passthrough", builder_.getArrayAttr(pt));
    if (it->ptr >= 0) f.setArgAttr(it->ptr, "llvm.allocptr", unit);
    if (it->align >= 0) f.setArgAttr(it->align, "llvm.allocalign", unit);
    if (f.getNumResults()) f.setResultAttr(0, "llvm.noalias", unit);
}

void MLIRGenImpl::call_dealloc_(mlir::Value ptr, mlir::Value size, mlir::Value align) {
    auto mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto fn = mod.lookupSymbol<mlir::func::FuncOp>("__logos_dealloc");
    if (!fn) {
        mlir::OpBuilder::InsertionGuard g(builder_);
        builder_.setInsertionPointToEnd(mod.getBody());
        auto i64 = builder_.getI64Type();
        fn = builder_.create<mlir::func::FuncOp>(builder_.getUnknownLoc(), "__logos_dealloc",
                                                 builder_.getFunctionType({ptr_type(), i64, i64}, {}));
        fn.setPrivate();
        declared_fn_names_.insert("__logos_dealloc");
        mark_heap_shim_(fn);
        mark_funcs_dirty();
    }
    builder_.create<mlir::func::CallOp>(loc_, fn, mlir::ValueRange{ptr, size, align});
}

std::optional<std::pair<mlir::Value, mlir::Value>> MLIRGenImpl::size_align_of_val_(TypeRef t, mlir::Value meta, int depth) {
    using K = LogosType::Kind;
    auto i64t = builder_.getI64Type();
    auto c = [&](int64_t n) -> mlir::Value { return builder_.create<mlir::arith::ConstantIntOp>(loc_, n, 64); };
    auto up = [&](mlir::Value x, mlir::Value a) -> mlir::Value {   // (x + a - 1) & -a
        auto am1 = builder_.create<mlir::arith::SubIOp>(loc_, a, c(1));
        return builder_.create<mlir::arith::AndIOp>(loc_, builder_.create<mlir::arith::AddIOp>(loc_, x, am1),
            builder_.create<mlir::arith::SubIOp>(loc_, c(0), a));
    };
    const K k = !t ? K::UnsizedDyn : depth < 32 ? t.kind() : K::Void;
    if (k == K::UnsizedDyn) {
        auto vt = builder_.create<mlir::LLVM::IntToPtrOp>(loc_, ptr_type(), meta);
        auto slot = [&](int32_t s) -> mlir::Value {
            llvm::SmallVector<mlir::LLVM::GEPArg> si{s};
            return builder_.create<mlir::LLVM::PtrToIntOp>(loc_, i64t, builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
                builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), ptr_type(), vt, si)));
        };
        return std::pair{slot(1), slot(2)};
    }
    if (is_len_pointee(t)) {
        Layout el = seq_elem_of(t) ? layout_of(seq_elem_of(t)) : Layout{1, 1};
        return std::pair<mlir::Value, mlir::Value>{builder_.create<mlir::arith::MulIOp>(loc_, meta, c(int64_t(el.size))),
                                                   c(int64_t(el.align))};
    }
    // A struct: its sized prefix, then its tail at the tail's alignment, rounded to the whole's.
    auto sv = struct_instance_(t);
    if (!sv.valid() || sv.fields().empty()) return std::nullopt;
    auto fs = sv.fields();
    logos::compiler::layout::Agg prefix;
    for (size_t f = 0; f + 1 < fs.size(); ++f) { Layout l = layout_of(TypeRef(fs[f].type(pool_impl()))); prefix.place({l.size, l.align}); }
    auto tail = size_align_of_val_(TypeRef(fs.back().type(pool_impl())), meta, depth + 1);
    if (!tail) return std::nullopt;
    mlir::Value align = builder_.create<mlir::arith::MaxUIOp>(loc_, tail->second, c(int64_t(prefix.align())));
    mlir::Value end = builder_.create<mlir::arith::AddIOp>(loc_, up(c(int64_t(prefix.next_offset({0, 1}))), tail->second),
                                                           tail->first);
    return std::pair{up(end, align), align};
}

// ADR 0053 R5b: a Box of a zero-sized value holds a dangling pointer, not a block; Rust frees only when
// `size_of_val != 0`, with the layout it allocated (ADR 0056 D3).
void MLIRGenImpl::free_box_block_(mlir::Value ptr, TypeRef t, mlir::Value meta) {
    auto c = [&](int64_t n) -> mlir::Value { return builder_.create<mlir::arith::ConstantIntOp>(loc_, n, 64); };
    if (!meta) {
        if (Layout l = layout_of(t); l.size) call_dealloc_(ptr, c(int64_t(l.size)), c(int64_t(l.align)));
        return;
    }
    if (meta.getType() == ptr_type()) meta = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, builder_.getI64Type(), meta);
    auto sa = size_align_of_val_(t, meta);
    if (!sa) { bug_printf("free of a Box: no layout for `%s`", type_str(t).c_str()); return; }
    auto nz = builder_.create<mlir::LLVM::ICmpOp>(loc_, mlir::LLVM::ICmpPredicate::ne, sa->first, c(0));
    auto* region = builder_.getBlock()->getParent();
    auto* free_blk = new mlir::Block();
    auto* cont_blk = new mlir::Block();
    region->push_back(free_blk);
    region->push_back(cont_blk);
    builder_.create<mlir::cf::CondBranchOp>(loc_, nz, free_blk, cont_blk);
    builder_.setInsertionPointToStart(free_blk);
    call_dealloc_(ptr, sa->first, sa->second);
    builder_.create<mlir::cf::BranchOp>(loc_, cont_blk);
    builder_.setInsertionPointToStart(cont_blk);
}

// Compute sizeof an LLVM struct type via GEP null trick.
mlir::Value MLIRGenImpl::sizeof_struct(mlir::LLVM::LLVMStructType struct_type) {
    mlir::Value zero64 = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
    mlir::Value null   = builder_.create<mlir::LLVM::IntToPtrOp>(loc_, ptr_type(), zero64);
    llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(1)};
    mlir::Value gep = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), struct_type, null, idx);
    return builder_.create<mlir::LLVM::PtrToIntOp>(
        loc_, builder_.getI64Type(), gep);
}

// ---------------------------------------------------------------------------
// Function type from LFunction
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// ADR 0030 S1 — THE SIGNATURE ABI. One answer per TypeRef for each signature
// position, consumed by every definition (make_fn_type, gen_closure), every
// call whose callee is not a FuncOp (closure / fn-pointer / dyn / tag
// dispatch) and every return. There were three copies of the return half
// (make_fn_type inline, fn_call_ret_llvm_type, llvm_fn_ret_type) and they
// disagreed: llvm_fn_ret_type had no Tuple arm, so a tuple-returning closure
// was DEFINED `-> ptr` (a pointer to its own dead alloca) while its CALL was
// typed `-> {i32,i32}`; the two C-like-enum arms answered a bare i32 while
// the value repr is the declared backing type.
// ---------------------------------------------------------------------------

mlir::Type MLIRGenImpl::ret_abi_type(TypeRef t) {
    if (!t) return nullptr;
    if (is_anyval(t)) return builder_.getI32Type();
    switch (t.kind()) {
    case LogosType::Kind::Tuple:
    case LogosType::Kind::Closure:   // ADR 0053 D1: the struct of its captures, by value
        return tuple_llvm_type(t);
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct: {
        // Aggregates return BY VALUE. A struct not yet registered at the time
        // of the question is registered now, so the answer cannot depend on
        // which signature asked first (a forward declaration used to answer
        // `ptr` for one the closure definition later answered by value).
        auto sit = find_struct_it(t);
        if (sit == struct_types_.end()) {
            auto dit = find_struct_def_it(t);
            if (dit != all_struct_defs_.end() && dit->second.valid()) {
                register_struct(dit->second);
                sit = find_struct_it(t);
            }
        }
        if (sit != struct_types_.end()) return sit->second.llvm_type;
        return logos_to_mlir(t);
    }
    case LogosType::Kind::Enum:
        if (auto* te = resolve_tagged_enum(std::string(t.enum_name()), t))
            return te->llvm_type;
        return enum_disc_mlir(std::string(t.enum_name()), t);
    default:
        break;
    }
    // Reference return ABI from the RefRepr descriptor: dyn/slice/fat-zone
    // return their 16B pair by value, thin refs their 8B value pointer.
    if (auto rk = ref_repr_of(t); rk != RefReprKind::NotARef)
        return repr_return_type(rk);
    return logos_to_mlir(t);
}

mlir::Type MLIRGenImpl::param_abi_type(TypeRef t) {
    if (!t) return nullptr;
    if (is_anyval(t)) return builder_.getI32Type();
    // Arrays, like structs, are passed by pointer to the caller's storage.
    if (zero_width_param_(t)) return nullptr;
    if (t.kind() == LogosType::Kind::Array) return ptr_type();
    return logos_to_mlir(t);   // null: a zero-width param pushes no slot
}

bool MLIRGenImpl::zero_width_param_(TypeRef t) {
    if (!t) return false;
    const auto k = t.kind();
    if (k == LogosType::Kind::Void) return true;
    if (k != LogosType::Kind::Struct && k != LogosType::Kind::Tuple && k != LogosType::Kind::Array) return false;
    std::unordered_set<std::string> seen;
    return layout_of(t, seen).size == 0;
}

void MLIRGenImpl::bind_zero_width_param_(const std::string& pname, TypeRef ptype, uint32_t slot) {
    if (ptype && ptype.kind() != LogosType::Kind::Void)
        if (auto lt = logos_to_mlir(ptype)) bind_param(pname, ptype, create_entry_alloca(lt), slot);
}

MLIRGenImpl::FnSig MLIRGenImpl::fn_sig(const std::vector<TypeRef>& params, TypeRef ret,
                                       unsigned leading_ptrs) {
    FnSig sig;
    for (unsigned i = 0; i < leading_ptrs; ++i) sig.args.push_back(ptr_type());
    sig.params = params;
    for (auto pt : params) {
        auto t = param_abi_type(pt);
        sig.arg_of_param.push_back(t ? (int)sig.args.size() : -1);
        if (t) sig.args.push_back(t);
    }
    if (ret && ret.kind() != LogosType::Kind::Void) sig.ret = ret_abi_type(ret);
    return sig;
}

mlir::LLVM::LLVMFunctionType MLIRGenImpl::llvm_fn_type(const FnSig& sig) {
    mlir::Type r = sig.ret ? sig.ret : mlir::LLVM::LLVMVoidType::get(builder_.getContext());
    if (sig.vararg)
        return mlir::LLVM::LLVMFunctionType::get(
            r, llvm::ArrayRef<mlir::Type>(sig.args).take_front(sig.n_fixed), /*isVarArg=*/true);
    return mlir::LLVM::LLVMFunctionType::get(r, sig.args, /*isVarArg=*/false);
}

MLIRGenImpl::FnSig MLIRGenImpl::callable_sig(TypeRef callee_t, unsigned leading_ptrs,
                                             TypeRef ret) {
    // Peel references/boxes down to the callable itself: `&F`, `&mut F`,
    // `&dyn Fn(..)`, `Box<dyn Fn(..)>` all call with one signature.
    TypeRef c = callee_t;
    for (int guard = 0; c && guard < 8; ++guard) {
        auto k = c.kind();
        if ((k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef ||
             k == LogosType::Kind::Ptr) && c.pointee()) { c = c.pointee(); continue; }
        if (is_box(c)) { c = c.type_args()[0]; continue; }
        break;
    }
    if (c && (c.kind() == LogosType::Kind::Closure || c.kind() == LogosType::Kind::FnPtr ||
              c.kind() == LogosType::Kind::FnItem)) {
        // The return is the CALL's type when it has one: that is the type the
        // definition was lowered with after inference; the callee type's own
        // slot is the fallback.
        auto ps = c.closure_params();
        FnSig sig = fn_sig(ps, ret ? ret : c.closure_ret(), leading_ptrs);
        if (c.c_variadic()) { sig.vararg = true; sig.n_fixed = sig.args.size(); }
        return sig;
    }
    FnSig none;
    none.unknown = true;
    return none;
}

mlir::Value MLIRGenImpl::coerce_to_param_abi(mlir::Value v, mlir::Type abi,
                                             TypeRef param_t, TypeRef arg_t) {
    if (!v || !abi || v.getType() == abi) return v;
    if (arg_t && arg_t.kind() == LogosType::Kind::FnItem && abi == ptr_type() &&
        (!param_t || param_t.kind() == LogosType::Kind::FnPtr))
        return fn_item_addr_(std::string(arg_t.struct_name()));   // the coercion sema left implicit
    if (abi == ptr_type()) {
        // A by-value aggregate (struct, tuple, array, tagged enum, fat pair)
        // param is passed as a pointer to storage: a VALUE argument is
        // spilled. A scalar niche word bound for a tagged-enum param likewise.
        if (mlir::isa<mlir::LLVM::LLVMStructType, mlir::LLVM::LLVMArrayType>(v.getType()))
            return spill_to_alloca(v);
        bool tagged = param_t && param_t.kind() == LogosType::Kind::Enum &&
                      resolve_tagged_enum(std::string(param_t.enum_name()), param_t);
        if (tagged && v.getType() != ptr_type()) {
            auto slot = create_entry_alloca(v.getType());
            builder_.create<mlir::LLVM::StoreOp>(loc_, v, slot);
            return slot;
        }
        return v;
    }
    if (v.getType() == ptr_type()) {
        // A pointer to storage where the ABI wants the value itself.
        if (mlir::isa<mlir::LLVM::LLVMStructType, mlir::LLVM::LLVMArrayType>(abi))
            return builder_.create<mlir::LLVM::LoadOp>(loc_, abi, v);
        return v;
    }
    return coerce_numeric(v, abi, arg_t);
}

mlir::Value MLIRGenImpl::coerce_to_ret_abi(mlir::Value v, mlir::Type abi, TypeRef val_t) {
    if (!v || !abi || v.getType() == abi) return v;
    if (mlir::isa<mlir::LLVM::LLVMStructType, mlir::LLVM::LLVMArrayType>(abi)) {
        if (v.getType() == ptr_type())
            return builder_.create<mlir::LLVM::LoadOp>(loc_, abi, v);
        // A payload-free variant of a tagged enum lowered as its bare
        // discriminant: build the aggregate with the disc in field 0, in the
        // enum's own discriminant width.
        auto st = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(abi);
        if (st && !st.getBody().empty() && mlir::isa<mlir::IntegerType>(v.getType()) &&
            mlir::isa<mlir::IntegerType>(st.getBody()[0])) {
            auto slot = create_entry_alloca(abi);
            auto dp = builder_.create<mlir::LLVM::GEPOp>(
                loc_, ptr_type(), abi, slot,
                llvm::SmallVector<mlir::LLVM::GEPArg>{int32_t(0), int32_t(0)});
            builder_.create<mlir::LLVM::StoreOp>(loc_, coerce_int(v, st.getBody()[0]), dp);
            return builder_.create<mlir::LLVM::LoadOp>(loc_, abi, slot);
        }
        return v;
    }
    if (v.getType() == ptr_type() || abi == ptr_type()) return v;
    return coerce_numeric(v, abi, val_t);
}

mlir::Value MLIRGenImpl::emit_indirect_call(mlir::Value fn_ptr, const FnSig& sig,
                                            llvm::ArrayRef<mlir::Value> args) {
    llvm::SmallVector<mlir::Value> ops;
    ops.push_back(fn_ptr);
    ops.append(args.begin(), args.end());
    auto call = builder_.create<mlir::LLVM::CallOp>(
        loc_, llvm_fn_type(sig), mlir::FlatSymbolRefAttr{}, mlir::ValueRange(ops));
    if (!sig.ret) return nullptr;
    return call.getResult();
}

MLIRGenImpl::FnSig MLIRGenImpl::sig_from_args(const std::vector<lir_view::ExprRef>& arg_refs,
                                              TypeRef ret, unsigned leading_ptrs) {
    std::vector<TypeRef> ps;
    for (auto& ar : arg_refs) ps.push_back(ar ? ar.type(pool_impl()) : TypeRef());
    return fn_sig(ps, ret, leading_ptrs);
}

MLIRGenImpl::FnSig MLIRGenImpl::indirect_sig(lir_view::ExprRef callee,
                                             const std::vector<lir_view::ExprRef>& arg_refs,
                                             TypeRef ret, unsigned leading_ptrs) {
    FnSig sig = callable_sig(callee ? callee.type(pool_impl()) : TypeRef(), leading_ptrs, ret);
    if (!sig.unknown && sig.vararg && arg_refs.size() >= sig.params.size()) {
        for (size_t i = sig.params.size(); i < arg_refs.size(); ++i) {
            TypeRef at = arg_refs[i] ? arg_refs[i].type(pool_impl()) : TypeRef();
            auto t = param_abi_type(at);
            sig.params.push_back(at);
            sig.arg_of_param.push_back(t ? (int)sig.args.size() : -1);
            if (t) sig.args.push_back(t);
        }
        return sig;
    }
    if (sig.unknown || sig.params.size() != arg_refs.size())
        sig = sig_from_args(arg_refs, ret, leading_ptrs);
    return sig;
}

bool MLIRGenImpl::lower_call_args(const std::vector<lir_view::ExprRef>& arg_refs,
                                  const FnSig& sig, llvm::SmallVectorImpl<mlir::Value>& out) {
    for (size_t i = 0; i < arg_refs.size(); ++i) {
        auto ar = arg_refs[i];
        if (!ar) return false;
        int slot = i < sig.arg_of_param.size() ? sig.arg_of_param[i] : -1;
        auto v = gen_expr(ar);
        if (slot < 0) continue;                 // zero-width: effect only
        if (!v) return false;
        TypeRef pt = i < sig.params.size() ? sig.params[i] : TypeRef();
        out.push_back(coerce_to_param_abi(v, sig.args[slot], pt, ar.type(pool_impl())));
    }
    return true;
}

mlir::FunctionType MLIRGenImpl::make_fn_type(lir_view::FunctionView fn) {
    const auto* mft_pool = pool_impl();
    TypeRef fn_ret = fn.ret_type(mft_pool);
    std::vector<TypeRef> ptypes;
    for (auto& p : fn.params()) ptypes.push_back(p.type(mft_pool));
    // The C entry point returns `int`: a unit `fn main()` (Rust's default) is
    // given an i32 result and returns 0 (it returned an unset register).
    const bool unit_main = link_name(fn) == "main" &&
        (!fn_ret || TypeRef(fn_ret).kind() == LogosType::Kind::Void);
    FnSig sig = fn_sig(ptypes, unit_main ? TypeRef() : fn_ret);
    if (unit_main) sig.ret = builder_.getI32Type();
    // Record each param's MLIR argument index (-1 = no slot pushed) so the body
    // binder and apply_param_attrs cannot re-derive it and drift.
    fn_param_arg_index_[link_name(fn)] = sig.arg_of_param;
    llvm::SmallVector<mlir::Type> ret_types;
    if (sig.ret) ret_types.push_back(sig.ret);
    return builder_.getFunctionType(sig.args, ret_types);
}

// ---------------------------------------------------------------------------
// Type-derived LLVM parameter attributes (rustc-parity, slice 1)
//
// Emits, on a THIN ptr param only:
//   &T / &mut T   → noundef, align(N), dereferenceable(size>0)
//   &mut T        → + noalias                     (borrow-checker exclusivity)
//   &T, T Freeze  → + noalias, readonly    (rule type.shared-ref.write-through-derived-ub)
//
// ⚠ THE `@claim … @endclaim` BLOCKS BELOW ARE MECHANIZED.
// A ruling that lives only in prose gets re-written, and this comment is the
// proof: the freeze bullet once read "DEFERRED … unsound until we can prove T
// has no interior mutability (UnsafeCell AND atomics, which are NOT
// UnsafeCell-wrapped in our stdlib)" and every clause of it was false by the
// next commit, while every gate stayed green for months.
// tests/logos/shared_ref_ub_lint.sh hashes each delimited block against
// tests/logos/shared_ref_ub_claims.ledger. PROSE OUTSIDE A BLOCK IS FREE TO
// IMPROVE — that is the whole reason the blocks are narrow rather than the file
// being hashed whole; hashing everything makes each honest edit a re-bless, and
// a gate that fires on honest edits gets deleted. Inside a block, a reworded
// claim is a deliberate re-bless and a REVERSED one is caught by the same
// mechanism, because no reader can tell those two apart.
//
// Soundness gates (see project_rustc_parity_type_attrs / the audit roadmap):
//   • Kind ∈ {Ref, MutRef} AND ref_repr_of == ThinPtr. This self-excludes raw
//     *T / fn-ptr (wrong Kind) and every FAT repr (FatCustomDst/FatDyn/
//     FatZoneMut) whose ptr arg points at a 16B {data,meta} pair, not the
//     pointee — so dereferenceable/align/noalias would be wrong there.
//   • extern fns skipped: C-ABI boundary, we don't own the callee's aliasing.
//   • noalias on &mut is sound because the borrow checker guarantees a safe
//     &mut param is exclusive for the call (verified across two-&mut, split
//     borrows, two-phase, closures). raw-ptr-aliased &mut is caller UB, same
//     as rustc.
//   @claim guard.freeze-gated
//   • noalias+readonly on a shared &T is gated on `type_is_freeze(pointee)`
//     (mlir_gen_types.cpp): no UnsafeCell reachable through the pointee's own
//     inline bytes — struct fields, enum payloads, tuple/array elements, and
//     NOT across an indirection (so Rc/Arc/&Cell stay Freeze, matching rustc:
//     the count they bump lives behind a pointer they LOAD, which carries its
//     own provenance and is not derived from this argument). The predicate is
//     conservative in the safe direction — unknown/unresolvable shape → NOT
//     Freeze — so a case it misses costs an optimization, never soundness.
//     @endclaim
//     Its arms are pinned one-for-one by tests/logos/ir/param_attrs_freeze_lattice
//     and the coverage is held by tests/logos/freeze_arm_coverage.py, which
//     derives the arm population from this predicate rather than from a list.
//
//     @claim history.deferred-bullet-was-false
//     ⚠ THIS BULLET USED TO READ "DEFERRED (slice C, blocked on a freeze
//     predicate) … unsound until we can prove T has no interior mutability
//     (UnsafeCell AND atomics, which are NOT UnsafeCell-wrapped in our
//     stdlib)". Every clause of that was false by the NEXT commit: e23c099a
//     landed the predicate right after 31b57f6a wrote the bullet and did not
//     come back for it, and all 12 Atomic* types are `{ val: UnsafeCell<…> }`
//     today (stdlib/lang/atomic/atomic.logos), as are Mutex/RwLock data
//     (lcm/rt/sync/sync.logos:49,124) and the Writ arena+root
//     (lang/writ/container.logos:40,45). A comment describing a world that
//     ended one commit later is not a caveat, it is a wrong answer that
//     reads as a considered one — which is why the note stays here instead
//     of being quietly deleted.
//     @endclaim
//     The 12/Mutex/RwLock/Writ population in that paragraph is no longer a hand
//     count either: it is 19 roots derived over the whole of stdlib by
//     tests/logos/shared_ref_ub_lint.sh and checked against the emitted IR by
//     tests/logos/ir/param_attrs_freeze_interior.
//
//   @claim rule.unsafecell-is-not-a-writer
//   • WHAT LICENSES THE ATTRIBUTE — SETTLED, and it is a LANGUAGE rule, not a
//     codegen one. `readonly` says the callee performs no write through this
//     argument or anything derived from it. UnsafeCell is not a privileged
//     writer in Logos; it is only a MARKER that turns the predicate off. The
//     `&x as *const T as *mut T` cast is permitted on EVERY type in an unsafe
//     block, by explicit design (stdlib/lang/cell/cell.logos:15-16), and
//     `NonNull::from_ref(&T) -> NonNull<T>` (stdlib/lang/ptr/ptr.logos:241)
//     ships that laundering as a stdlib API. So the attribute cannot rest on
//     "nobody can make such a pointer" — it rests on a rule about the PROGRAM:
//     @endclaim
//
//     @claim rule.derived-write-ub
//       RULE type.shared-ref.write-through-derived-ub (tools/spec-extract/
//       rules/codegen/mlir_gen_fn/logos.json). Given `r: &T` with T Freeze, the
//       referent is IMMUTABLE for r's lifetime, and a write through any pointer
//       whose provenance chain is rooted at `r` is UNDEFINED.
//       EXCEPTION: a pointer VALUE loaded OUT of the referent carries its own
//       provenance and is NOT derived from `r`; writing through it is defined.
//     @endclaim
//
//     @claim rule.loaded-pointer-exception
//     THE EXCEPTION IS NOT A TECHNICALITY — IT IS WHY THE RULE IS LIVABLE.
//     `Rc<T> { inner: *mut RcInner<T> }` is Freeze exactly because the Freeze
//     recursion stops at the indirection, so `&Rc<T>` really does carry
//     noalias+readonly; and `Rc::clone` bumps a refcount reached by LOADING
//     `self.inner`, never by writing into the referent's own bytes. Drop the
//     exception and this rule condemns Rc::clone, Arc::clone, Weak::upgrade and
//     Rc/Arc::downgrade — all correct today. The mechanical guard on the
//     exception is tests/logos/ir/param_attrs_freeze_lattice's `axis_ptr_field`
//     line: it goes red the moment the recursion stops stopping at a pointer.
//     @endclaim
//
//     @claim rule.rustc-parity-not-divergence
//     THIS IS RUSTC PARITY, NOT A DIVERGENCE — rustc emits the identical
//     noalias+readonly on &T and rests on exactly this rule. It therefore
//     belongs in the SPEC, and NOT in DIVERGENCES.md.
//     @endclaim
//
//     MEASURED 2026-08-04, so the exposure is known rather than guessed:
//         @claim exposure.confined-to-unsafe
//       – THE EXPOSURE IS CONFINED TO `unsafe`. The cast itself is safe (it
//         only makes a pointer), but the write is not: dropping the unsafe
//         block off a cast-then-write repro fails the compile with "write
//         through raw pointer field requires unsafe context" + "dereference of
//         raw pointer requires unsafe context" (logosc rc=1). So no SAFE Logos
//         program can reach the rule, and it binds exactly where an obligation
//         already sits (spec `stmt.deref-write.raw-ptr-unsafe`).
//         @endclaim
//       – ⚠ AN EARLIER NOTE HERE CLAIMED the synthetic cast-then-write "returns
//         the right value at -O0 and the stale pre-call one at -O1/-O2/-O3".
//         RE-MEASURED and it does NOT reproduce in that shape: a single-file
//         `fn bump(c: &Counter)` doing read → cast-write → read exits 0 at ALL
//         FOUR levels, even though the emitted IR shows `bump` carrying
//         `ptr noalias noundef readonly`. The reason is the same one that made
//         the old behavioural canary useless: `bump` INLINES into `main`, and
//         inlining drops the parameter attributes before any pass can act on
//         them. A parameter attribute only has teeth while the call is still a
//         call. Cross an archive boundary and it bites immediately — see
//         tests/logos/ub_boundary/ (built at -O2) and the control revert
//         recorded in tests/logos/pass/interior_mut_freeze_canary.logos.
//         Recorded rather than quietly corrected, because "measured" was doing
//         the work of "true" in a claim nothing re-ran.
//         @claim exposure.no-stdlib-instance
//       – No stdlib instance of the prohibited shape. Every `as *const X as
//         *mut X` site was read: each is either behind a `&mut self` (fabric
//         push/set/insert/erase), a by-value `self` (Vec::into_iter,
//         PrimVec::drop), a non-Freeze pointee (every writ site — Writ holds
//         UnsafeCell), a READ through a `*mut`-receiver method (http types /
//         serialize / parse, hashmap_at, deem/incr, node_arc_data_ptr), or the
//         LOADED-POINTER EXCEPTION (rc.logos, arc.logos). That audit is a hand
//         read of ONE syntactic form; it is evidence, not a proof of absence,
//         which is why tests/logos/shared_ref_ub_lint.sh now holds the census
//         against a ledger instead of leaving it to the next hand read.
//         @endclaim
//
//     @claim status.write-detection-unenforced
//     STILL UNENFORCED, stated so the rule is not mistaken for a check: nothing
//     DETECTS a user program that takes the cast and writes. A real detector
//     must model the PROVENANCE CHAIN rather than the syntax, because the
//     exception above is the common and correct stdlib shape and a syntactic
//     matcher would fire on every Rc/Arc/Weak method in the tree.
//     @endclaim
//
//   • The arg index of each param is make_fn_type's recorded map.
// ---------------------------------------------------------------------------
void MLIRGenImpl::apply_param_attrs(mlir::func::FuncOp f, lir_view::FunctionView fn) {
    if (fn.is_extern()) return;            // FFI boundary — don't assert Logos aliasing
    using K = LogosType::Kind;
    const auto* pool = pool_impl();
    auto unit = mlir::UnitAttr::get(builder_.getContext());
    // The argument index of each param is make_fn_type's recorded map (the
    // one signature ABI), not a re-walk of its slot order.
    auto ai = fn_param_arg_index_.find(link_name(fn));
    if (ai == fn_param_arg_index_.end()) return;
    auto fps = fn.params();
    for (size_t pi = 0; pi < fps.size() && pi < ai->second.size(); ++pi) {
        if (ai->second[pi] < 0) continue;          // zero-width param: NO slot
        unsigned arg = (unsigned)ai->second[pi];
        TypeRef pt = fps[pi].type(pool);
        if (is_anyval(pt)) continue;               // i32 slot
        if (pt && (pt.kind() == K::Ref || pt.kind() == K::MutRef) &&
            ref_repr_of(pt) == RefReprKind::ThinPtr) {
            // ⚠ `llvm.align` / `llvm.dereferenceable` ARE A LAYOUT CLAIM, so they
            // may only be written when the pointee HAS a layout. A forward
            // declaration is emitted for every function in the program, including
            // ones whose signature still carries a TypeVar (an HRTB bound's
            // `&T`) or an Error — types no instance of which exists, which is
            // exactly what `type_has_unresolved_residue` names. Asking `layout_of`
            // for one is a question with no answer: it DECLINED and returned
            // `{8,8}`, and that guess was then written into the object file as
            // `align 8, dereferenceable 8` for a pointee whose real alignment is
            // whatever the instantiation says. MEASURED 2026-08-01 over the 5536
            // registered pass programs: 14 of them reached here, 10 with a bare
            // TypeVar (`tests/imported/pass/closures/hrtb-*`) and the rest with a
            // generic struct still carrying one.
            //
            // `noalias` / `readonly` / `noundef` are aliasing facts, not layout
            // facts, and stay — they are true of the reference whatever T is.
            bool sizeable = pt.pointee() && !type_has_unresolved_residue(pt.pointee());
            Layout lo = sizeable ? layout_of(pt.pointee()) : Layout{0, 0};
            f.setArgAttr(arg, "llvm.noundef", unit);
            if (sizeable)
                f.setArgAttr(arg, "llvm.align",
                             builder_.getI64IntegerAttr((int64_t)lo.align));
            if (lo.size > 0)
                f.setArgAttr(arg, "llvm.dereferenceable",
                             builder_.getI64IntegerAttr((int64_t)lo.size));
            if (pt.kind() == K::MutRef) {
                // &mut T is exclusive (borrow checker) → noalias.
                f.setArgAttr(arg, "llvm.noalias", unit);
            } else {
                // Shared &T: noalias + readonly ONLY when T is Freeze. The
                // UnsafeCell discipline is what makes a non-Freeze pointee
                // (Cell/atomic/Mutex/…) keep NEITHER, so mutation through a
                // coexisting interior-mut path is not mis-assumed away.
                //
                // WHAT MAKES THESE TWO LINES SOUND is not the predicate alone —
                // the const→mut cast is legal on a Freeze T too — but the
                // language rule that the header states in full:
                //   type.shared-ref.write-through-derived-ub
                // a write through a pointer DERIVED FROM a shared &T with a
                // Freeze pointee is UNDEFINED, while a write through a pointer
                // LOADED FROM the referent is not derived from it and stays
                // defined (that clause is what keeps Rc/Arc sound). Rustc
                // parity; spec rule, not a divergence.
                //
                // PINNED IN BOTH DIRECTIONS by tests/logos/ir/
                // param_attrs_freeze (definitions), _declare (the far larger
                // imported-declaration surface) and _lattice (the predicate's
                // five axes, incl. the indirection stop the exception needs).
                // The behavioural guard tests/logos/pass/
                // interior_mut_freeze_canary only bites because its mutators
                // live ACROSS AN ARCHIVE BOUNDARY (tests/logos/ub_boundary,
                // built at -O2): in one TU they inline and the attribute is
                // gone before any pass sees it. MEASURED — as a single file it
                // stayed green at -O0..-O3 with this gate forced open.
                if (type_is_freeze(pt.pointee())) {
                    f.setArgAttr(arg, "llvm.noalias", unit);
                    f.setArgAttr(arg, "llvm.readonly", unit);
                }
            }
        }
    }
    // Return value: noundef on a SCALAR or POINTER result only. Logos has no
    // undef value form (MaybeUninit is zeroed; codegen emits no poison), so a
    // scalar/ptr return is always well-defined. Aggregate returns
    // (struct/tuple/enum-with-payload, lowered to an LLVM struct) are OMITTED:
    // their padding / inactive-variant bytes are genuinely undef. Mirrors rustc.
    auto rets = f.getFunctionType().getResults();
    if (rets.size() == 1 &&
        mlir::isa<mlir::IntegerType, mlir::FloatType,
                  mlir::LLVM::LLVMPointerType>(rets[0]))
        f.setResultAttr(0, "llvm.noundef", unit);
}

// ---------------------------------------------------------------------------
// Forward declare
// ---------------------------------------------------------------------------

void MLIRGenImpl::forward_declare(mlir::ModuleOp mod, lir_view::FunctionView fn,
                                    bool is_binary_skip) {
    const auto* fd_pool = pool_impl();
    std::string fn_name(fn.name());
    TypeRef fn_ret = fn.ret_type(fd_pool);
    // Dup-check via declared_fn_names_ instead of mod.lookupSymbol:
    // MLIR's symbol table cache is invalidated by every push_back, so each
    // lookupSymbol re-walks the module — O(n) per call, O(n²) across the
    // 3500+ forward_declare iterations.
    // Module system: emit under the qualified LINK symbol (methods gain the
    // module prefix here; free fns/extern unchanged). Symbol-identity uses below
    // key off `link`; only the diagnostic keeps the raw fn.name.
    const std::string link = link_name(fn);
    if (!declared_fn_names_.insert(link).second) {
        // ADR 0053 N7: a definition replaces the runtime's declaration of its symbol (`malloc`).
        auto old = fn.is_extern() || is_binary_skip ? mlir::func::FuncOp{} : mod.lookupSymbol<mlir::func::FuncOp>(link);
        if (!old || !old.isDeclaration()) return;
        old.erase();
    }
    if (link != fn_name) link_of_name_.emplace(fn_name, link);
    if (fn.is_vararg()) {
        // Vararg extern fns use llvm.func (func dialect doesn't support varargs)
        llvm::SmallVector<mlir::Type> param_types;
        for (auto& p : fn.params()) {
            auto t = logos_to_mlir(p.type(fd_pool));
            if (t) param_types.push_back(t);
        }
        mlir::Type ret = fn_ret ? logos_to_mlir(fn_ret) : nullptr;
        if (!ret) ret = mlir::LLVM::LLVMVoidType::get(builder_.getContext());
        auto llvm_fn_type = mlir::LLVM::LLVMFunctionType::get(ret, param_types,
                                                                /*isVarArg=*/true);
        auto llvm_fn = builder_.create<mlir::LLVM::LLVMFuncOp>(loc_, link, llvm_fn_type);
        llvm_fn.setLinkage(mlir::LLVM::Linkage::External);
        mod.push_back(llvm_fn);
        vararg_fns_.insert(link);
        return;
    }
    auto f = mlir::func::FuncOp::create(loc_, link, make_fn_type(fn));
    // Binary-skip and extern fns are declaration-only — set private at
    // creation time to avoid the separate setPrivate-by-name pass.
    if (fn.is_extern() || is_binary_skip) f.setPrivate();
    // ADR 0050: a mono instance is defined by every module that instantiates it
    // and no upstream has it (sibling group members do), so it is weak_odr,
    // as C++ emits a template instance: one copy is kept at link and in the JIT.
    else if (!fn.origin().empty())
        f->setAttr("llvm.linkage", mlir::LLVM::LinkageAttr::get(builder_.getContext(), mlir::LLVM::Linkage::WeakODR));
    else if (fn.fn_hints() & lir_schema::decl_keys::HintWeak)   // `#[linkage = "weak"]`
        f->setAttr("llvm.linkage", mlir::LLVM::LinkageAttr::get(builder_.getContext(), mlir::LLVM::Linkage::Weak));
    apply_param_attrs(f, fn);
    // ADR 0044 D1: the hints, and `noreturn` from a `!` return, on the definition and on every declaration.
    {
        namespace dk = lir_schema::decl_keys;
        llvm::SmallVector<mlir::Attribute> pt;
        const int64_t h = fn.fn_hints();
        for (auto [bit, name] : {std::pair{dk::HintInline, "inlinehint"}, {dk::HintAlways, "alwaysinline"},
                                 {dk::HintNever, "noinline"}, {dk::HintCold, "cold"}})
            if (h & bit) pt.push_back(builder_.getStringAttr(name));
        if (fn_ret && fn_ret.kind() == LogosType::Kind::Never) pt.push_back(builder_.getStringAttr("noreturn"));
        if (!pt.empty()) f->setAttr("passthrough", builder_.getArrayAttr(pt));
    }
    if (fn.is_extern() || is_binary_skip) mark_heap_shim_(f);   // ADR 0056 D3
    mod.push_back(f);
    declared_funcs_.emplace(link, f);
    mark_funcs_dirty();   // invalidate the canonical-resolution index
    // Record Logos-level param types for dyn coercion at call sites.
    std::vector<TypeRef> ptypes;
    for (auto& p : fn.params()) ptypes.push_back(p.type(fd_pool));
    // Module system: key the Logos-level param maps by BOTH the qualified link
    // name (the FuncOp's actual name) AND the bare fn.name. Bodies reference
    // BARE callees during emission (the canonical() bridge only fixes call names
    // post-hoc), so call-arg coercion (fn_param_types_.find(callee)) must hit on
    // the bare key too — else args are passed un-coerced (e.g. a by-value enum
    // word not spilled to its ptr param → operand type mismatch).
    if (link != fn_name) fn_param_types_[fn_name] = ptypes;
    fn_param_types_[link] = std::move(ptypes);
}

// ---------------------------------------------------------------------------
// Function body
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// ONE parameter binder, shared by function bodies and closure bodies (the
// closure binder was a bare `scope_[name] = arg` that registered no shape, so
// a `&&dyn`, `&[T]`, `&Struct` or by-value enum closure parameter was read
// through the wrong representation). `continue` in the old loop is `return`.
// ---------------------------------------------------------------------------
void MLIRGenImpl::bind_param(const std::string& pname, TypeRef ptype, mlir::Value arg,
                             uint32_t slot) {
    scope_[pname] = arg;
    shadow_register_slot(slot, pname);
    // Pointer-family params (`*mut`/`*const`/`&`/`&mut`/`fn`): their SSA arg IS a
    // pointer VALUE, so `&p` is the address of the param's own slot — record
    // them so EAddrOf spills (scalars are caught there by an SSA-type check;
    // aggregate by-value params arrive AS a pointer = the object address and
    // are NOT recorded, so `&p` returns that address unchanged). Classified
    // by logos kind only (no MLIR-arg query — safe for zero-size/`!` params
    // that are elided from the signature). Ref/MutRef additionally rebind
    // for `&&mut T` write-through.
    // A FAT pointer (`&[T]`, `&str`, a custom-DST pointer) arrives as the address of its
    // {data, meta} pair, an aggregate: `&p` is that address, as a by-value struct's.
    if (ptype && !fat_dst_(ptype)) {
        auto pk = ptype.kind();
        // A fn pointer's arg is the code address: `&f` is its slot's, never the code's.
        if (pk == LogosType::Kind::Ptr || pk == LogosType::Kind::Ref ||
            pk == LogosType::Kind::MutRef || pk == LogosType::Kind::FnPtr)
            ptr_family_param_.insert(pname);
        if (pk == LogosType::Kind::Ref || pk == LogosType::Kind::MutRef)
            ref_param_names_.insert(pname);
    }

    // Track subscript element type for pointer / reference parameters.
    auto is_ptr_kind = [](LogosType::Kind k) {
        return k == LogosType::Kind::Ptr ||
               k == LogosType::Kind::Ref ||
               k == LogosType::Kind::MutRef;
    };
    if (ptype) {
        TypeRef pv{ptype};
        if (is_ptr_kind(pv.kind()) && pv.pointee() && !slice_pointee_of(pv)) {
            // For ptr-to-struct, the subscript stride must be
            // sizeof(struct), not sizeof(ptr) — `logos_to_mlir(Struct)`
            // collapses to ptr_type, so look up the struct's full LLVM
            // type directly. Params don't go through a local alloca
            // slot, so we register only var_subscript_ (gen_index_*
            // reads it directly off the SSA arg) — not var_local_ptrs_,
            // which would trigger a spurious LoadOp.
            TypeRef pe = pv.pointee();
            // G162-2: a `&/&mut/*[T; N]` param indexes by the ELEMENT type
            // (the pointee is the whole array — `logos_to_mlir(array)` is
            // the `[N x T]` aggregate, which would stride the GEP by
            // sizeof(array) → OOB write/read). Peel to the element.
            if (pe.kind() == LogosType::Kind::Array && pe.elem())
                pe = pe.elem();
            mlir::Type et;
            if (pe.kind() == LogosType::Kind::Struct ||
                pe.kind() == LogosType::Kind::ZonedStruct) {
                auto cname = mlir_struct_key(pe);
                auto sit = struct_types_.find(cname);
                if (sit != struct_types_.end()) et = sit->second.llvm_type;
            }
            if (!et) et = logos_to_mlir(pe);
            if (et) var_subscript_[pname] = et;
        } else if (TypeRef pse = slice_pointee_of(pv) ? seq_elem_of(pv) : TypeRef{}) {
            // G162-2: a `&[T]` / `&mut [T]` / `*const [T]` slice param arrives as a
            // pointer to the fat `{ptr, len}` descriptor. Indexed
            // read/write must deref field 0 to the data pointer first
            // (gen_index_write / EIndexRead consult var_slice_), then
            // stride by the element's SLOT type (a struct, tuple or enum
            // inline; a fat `&str`/`&[T]`/`&dyn` element its 16-byte pair).
            if (auto et = place_slot_type(pse)) var_slice_[pname] = et;
        } else if (pv.kind() == LogosType::Kind::Array && pv.elem()) {
            // Array params arrive as `ptr` (per make_fn_type). Without an
            // explicit subscript entry, gen_index_read's
            // subscript_elem_type(name) falls back to i32 — which on an
            // i64 array reads with stride-4 instead of stride-8 and
            // yields the alternating-value/zero pattern that masked the
            // assertion bug. Register the element's MLIR type so the
            // GEP stride matches the array layout.
            TypeRef ae = pv.elem();
            mlir::Type et;
            // G161-1: a `[Struct; N]` array stores INLINE structs, not
            // pointers — `logos_to_mlir(Struct)` is `ptr`, which would
            // stride the GEP by 8 and read each element as a pointer
            // (then deref garbage → SIGSEGV). Use the struct's LLVM type
            // so the stride is sizeof(Struct) and `a[i]` is the inline
            // element address (mirrors the slice-param branch above).
            if (ae.kind() == LogosType::Kind::Struct ||
                ae.kind() == LogosType::Kind::ZonedStruct) {
                auto cname = mlir_struct_key(ae);
                auto sit = struct_types_.find(cname);
                if (sit != struct_types_.end()) et = sit->second.llvm_type;
            }
            if (!et) et = logos_to_mlir(ae);
            if (et) var_subscript_[pname] = et;
        }
    }

    // Track trait-object (`dyn Trait` / `&dyn Trait`) parameters. Direct
    // dispatch works off the param type alone, but a closure capturing
    // such a param needs `var_dyn_trait_` set so it takes the dyn capture
    // branch (storing the {data,vtable} handle directly) instead of the
    // scalar branch (which allocas the handle and then mis-GEPs it as the
    // fat pair → SIGSEGV). Var-ref returns it->second either way, so this
    // doesn't change the direct path.
    if (ptype) {
        TypeRef pv{ptype};
        TypeRef trait_t;
        if (TypeRef o = dyn_pointee_of(pv))
            trait_t = o;
        else if ((pv.kind() == LogosType::Kind::Ref ||
                  pv.kind() == LogosType::Kind::MutRef ||
                  pv.kind() == LogosType::Kind::Ptr) && pv.pointee() && dyn_pointee_of(pv.pointee()))
            trait_t = dyn_pointee_of(pv.pointee());
        if (trait_t) {
            var_dyn_trait_[pname] = std::string(TypeRef(trait_t).trait_name());
            // A `*const/*mut dyn Trait` PARAM holds the raw trait-object fat
            // pointer (the handle) by value — the Rust raw-fat-ptr, not a
            // pointer-to-handle — so `*p` is the no-op default in EDeref
            // (raw-ptr-dyn-trait). No ptr-to-handle marking needed.
            return;
        }
    }

    // Track struct type for parameters (including 'self').
    if (ptype) {
        TypeRef pv{ptype};
        std::string sname;
        if (pv.kind() == LogosType::Kind::Struct ||
            pv.kind() == LogosType::Kind::ZonedStruct)
            sname = mlir_struct_key(ptype);
        else if (is_ptr_kind(pv.kind()) && pv.pointee() && !fat_dst_(pv) &&
                 (pv.pointee().kind() == LogosType::Kind::Struct ||
                  pv.pointee().kind() == LogosType::Kind::ZonedStruct))
            sname = mlir_struct_key(pv.pointee());
        if (!sname.empty()) { var_struct_[pname] = std::move(sname); return; }

        // G157-1: a by-value TAGGED-enum param (e.g. `x: Option<i64>`)
        // arrives as the heap ptr (one level). Register it like a local
        // enum `let` so `&x` spills it to a slot (EAddrOf's var_tagged_enum_
        // path) — yielding a real ptr-to-enum-ptr that the `==`→`eq` method
        // (which takes `&Enum`, two-level) can deref. Without this, `&x`
        // returned the bare heap ptr and `eq` loaded the i32 disc as a
        // pointer → SIGSEGV. C-like (no-payload) enum params are i32, not
        // ptr — their `&` is handled by EAddrOf's scalar-spill branch, so
        // gate on a resolvable TaggedEnumInfo.
        if (pv.kind() == LogosType::Kind::Enum &&
            resolve_tagged_enum(std::string(pv.enum_name()), pv)) {
            var_tagged_enum_.insert(pname);
            return;
        }
    }
}

bool MLIRGenImpl::gen_function_body(mlir::func::FuncOp func, lir_view::FunctionView fn) {
    const auto* gfb_pool = pool_impl();
    auto fn_params = fn.params();
    auto fn_body = fn.body();
    TypeRef fn_ret = fn.ret_type(gfb_pool);
    // Guard: two distinct LFunctions producing the same mangled name would
    // otherwise both call addEntryBlock on the same FuncOp, resulting in a
    // single function with two unrelated bodies stitched together. Bug
    // surfaces later as a bare MLIR verifier "func.return op expects parent
    // op func.func" error with no source location. Most common cause:
    // pkg-mangling skips a non-current package context for a free fn, so
    // a private fn in pkg A collides with a pub fn of the same base name
    // in pkg B (which A imports).
    if (!func.empty()) {
        std::fprintf(stderr,
            "mlir-gen: duplicate function body for symbol '%s'; two "
            "functions resolved to the same mangled name — likely a "
            "private fn in one package shadowed by a pub fn of the same "
            "base name in an imported package. Rename one to disambiguate.\n",
            std::string(fn.name()).c_str());
        return false;
    }
    // make_fn_type's recorded slot map for this fn: -1 = the param pushed no
    // MLIR argument, so its SSA index is NOT its Logos param index.
    const std::string fn_link = link_name(fn);
    const std::vector<int>* arg_of_param = nullptr;
    if (auto ai = fn_param_arg_index_.find(fn_link);
        ai != fn_param_arg_index_.end() && ai->second.size() == fn_params.size())
        arg_of_param = &ai->second;

    // A param whose projection FAILED to resolve takes no argument at all, so no
    // body can be lowered for it. #61/#120 precedent: a metaprog round sees a
    // SNAPSHOT, so defer with a trap body; the FINAL gen reports through the R2
    // sink. Gated on a failed projection, NOT on `type_has_unresolved_residue`:
    // that is also true of a quantified TypeVar, and an HRTB template signature
    // is not a malfunction — measured, it refused `hrtb-impl-extra-param`.
    for (size_t i = 0; i < fn_params.size(); ++i) {
        TypeRef pt = fn_params[i].type(gfb_pool);
        bool slotless = arg_of_param ? ((*arg_of_param)[i] < 0) : !logos_to_mlir(pt);
        if (!slotless || !type_has_failed_projection(pt)) continue;
        if (!metaprog_round_)
            return bug_false("function '{}': parameter '{}' has an unresolved type "
                             "'{}' — it takes no argument, so no body can be "
                             "emitted", fn_link, std::string(fn_params[i].name()),
                             type_str(pt));
        auto* trap_entry = func.addEntryBlock();
        mlir::OpBuilder::InsertionGuard trap_guard(builder_);
        builder_.setInsertionPointToStart(trap_entry);
        builder_.create<mlir::LLVM::Trap>(loc_);
        builder_.create<mlir::LLVM::UnreachableOp>(loc_);
        return true;
    }

    auto* entry = func.addEntryBlock();
    builder_.setInsertionPointToStart(entry);
    cur_entry_block_ = entry;

    // -g: open this function's DWARF scope (DISubprogram + fused debug loc).
    // No-op unless debug_info_. Prologue/param-binding ops below inherit the
    // function-scope location set here.
    begin_fn_debug(func, fn);

    clear_var_shapes();
    shadow_slot_val_.clear();
    shadow_slot_of_val_.clear();
    shadow_slot_shape_.clear();
    loop_stack_.clear();

    // Bind parameters. The SSA index comes from make_fn_type's recorded map, not
    // from the Logos param index: a slotless param must bind NOTHING rather than
    // take the next param's argument (or index past the end of the entry block).
    for (size_t i = 0; i < fn_params.size(); ++i) {
        auto& p = fn_params[i];
        int arg_i = arg_of_param ? (*arg_of_param)[i] : (int)i;
        if (arg_i < 0) bind_zero_width_param_(std::string(p.name()), p.type(gfb_pool), p.slot());
        if (arg_i < 0 || (unsigned)arg_i >= entry->getNumArguments()) continue;
        bind_param(std::string(p.name()), p.type(gfb_pool),
                   entry->getArgument((unsigned)arg_i), p.slot());
    }

    // -g: emit DWARF parameter debug info (info args / print <param>). Uses the
    // calling-convention arg SSA directly (entry args), not scope_ (which later
    // branches may remap).
    if (debug_info_ && di_subprogram_) {
        for (size_t i = 0; i < fn_params.size(); ++i) {
            // The same slot map as the binding above: a zero-width (`()`)
            // param has no argument, and the ones after it are shifted.
            int arg_i = arg_of_param ? (*arg_of_param)[i] : (int)i;
            if (arg_i < 0) continue;
            if ((unsigned)arg_i >= entry->getNumArguments()) break;
            emit_param_dbg_declare(std::string(fn_params[i].name()),
                                   fn_params[i].type(gfb_pool),
                                   entry->getArgument((unsigned)arg_i), (unsigned)i + 1,
                                   di_scope_line_);
        }
    }

    auto ret_types = func.getFunctionType().getResults();
    cur_ret_type_ = ret_types.empty() ? mlir::Type{} : ret_types[0];
    cur_fn_ret_logos_type_ = fn_ret;
    cur_fn_unit_main_ = link_name(fn) == "main" &&
        (!fn_ret || TypeRef(fn_ret).kind() == LogosType::Kind::Void);
    // A body whose own SIGNATURE still carries a TypeVar / Error / AssocType
    // is TEMPLATE RESIDUE — no instance of it exists, so nothing in it can be
    // "dropped" in the sense the R2 silent-drop guards mean. The residue is
    // mono's arc (`$tuple$variadic__fmt__g__ref_tup$1$A…` in logos.mem.fmt is
    // the live example), so the guards below are scoped OFF for it rather than
    // softened. This is a STRUCTURAL fact read off the types, not a name test.
    // …and an UNINHABITED signature (`!` anywhere in it) is dead by
    // construction for the same reason — `Option<!>::replace` in logos.lang.
    auto sig_dead = [&](TypeRef t) {
        return type_has_unresolved_residue(t) || type_mentions_never(t);
    };
    cur_fn_has_residue_ = sig_dead(fn_ret);
    if (!cur_fn_has_residue_)
        for (auto& p : fn.params())
            if (sig_dead(p.type(gfb_pool))) { cur_fn_has_residue_ = true; break; }
    cur_fn_name_ = link_name(fn);
    cur_fn_pkg_  = std::string(fn.package());   // G156-1: pkg-scoped const resolution


    gen_block(fn_body);

    if (!is_terminated(builder_.getBlock())) {
        if (cur_fn_unit_main_) {
            auto zero = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
            builder_.create<mlir::func::ReturnOp>(loc_, mlir::ValueRange{zero});
        } else if (ret_types.empty()) {
            builder_.create<mlir::func::ReturnOp>(loc_);
        } else {
            // Non-void fn whose body fell through. Sema's reachability
            // pass should have rejected genuinely missing returns; the
            // fall-through here means sema accepted the path (e.g.
            // exhaustive tuple/struct match without an explicit `_`
            // arm) but mlir-gen's dispatch lowering doesn't know that
            // and left the merge block live. Emit unreachable so the
            // function verifies; dead code, never executed.
            builder_.create<mlir::LLVM::UnreachableOp>(loc_);
        }
    }

    end_fn_debug();  // -g: close this function's DWARF scope.
    return true;
}

} // namespace logos::compiler
