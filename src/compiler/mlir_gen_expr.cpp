// Logos project — https://github.com/victor-smirnov/logos
//
// mlir_gen_expr.cpp — Expression code generation.

#include "mangled_name.hpp"
#include "writ_runtime_fns.hpp"
#include <logos/writ/clone.hpp>
#include "mlir_gen_impl.hpp"
#include "llvm_compat.hpp"

#include <logos/compiler/sha256.hpp>
#include <logos/compiler/const_promote.hpp>   // #92 const promotion (shared predicate)
#include <logos/compiler/probe.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>

#include <cstring>

namespace logos::compiler {

using namespace lir;

namespace {
// Iterate top-level func.func ops directly (mod.getOps<>) instead of
// recursively walking ALL nested ops — orders of magnitude faster for
// modules with thousands of functions.
template<class Pred>
static mlir::func::FuncOp find_fn_matching(mlir::ModuleOp mod, Pred&& pred) {
    for (auto fn : mod.getOps<mlir::func::FuncOp>())
        if (pred(fn)) return fn;
    return {};
}

}  // namespace

// (Re)build the name→FuncOp indices if the module's FuncOp set changed.
void MLIRGenImpl::ensure_ffo_canon_index(mlir::ModuleOp mod) const {
    if (!ffo_canon_dirty_) return;   // O(1) — no per-call FuncOp recount
    ffo_symtab_.clear();
    ffo_base_first_.clear();
    for (auto fn : mod.getOps<mlir::func::FuncOp>()) {
        auto nm = fn.getName();
        // Direct name → FuncOp (a symbol name is unique, so last-wins == only).
        ffo_symtab_[std::string(nm)] = fn;
        // base = name up to the "__f__"/"__g__" method marker → first FuncOp.
        {
            llvm::StringRef nr = nm;
            size_t mk = nr.find("__f__");
            if (mk == llvm::StringRef::npos) mk = nr.find("__g__");
            if (mk != llvm::StringRef::npos)
                ffo_base_first_.emplace(std::string(nr.substr(0, mk)), fn);  // first-wins
        }
    }
    ffo_canon_dirty_ = false;
}

// find_func_op — THE callee-resolution chokepoint. Resolve a callee symbol to
// its FuncOp, tolerating the bare↔module-qualified and sig-stripped forms the
// LIR/mono/bridge produce. A member (not a file-static) so it can consult the
// per-package module map via link_name_str.
// A stdlib function mlir-gen calls on its own (a runtime helper), by its
// declaring package and declared name: the declaration's own link symbol.
mlir::func::FuncOp MLIRGenImpl::find_pkg_func_(mlir::ModuleOp mod, std::string_view pkg, std::string_view base) const {
    if (!prog_) return {};
    for (auto& fn : prog_->functions) {
        if (!fn || fn.package() != pkg || !mname::is_pkg_fn(fn.name(), pkg, base)) continue;
        if (auto f = find_func_op(mod, link_name(fn))) return f;
    }
    return {};
}

mlir::func::FuncOp MLIRGenImpl::find_func_op(mlir::ModuleOp mod,
                                             std::string_view name) const {
    // The cache covers BOTH resolution paths below, keyed by the raw callee name.
    // CRITICAL: MLIR's mod.lookupSymbol is NOT O(1) — it is a LINEAR SCAN of the
    // module's ops, reading each FuncOp's sym_name attribute (getInherentAttr).
    // The same callee recurs across many call sites, so without caching even the
    // "fast" direct-hit path every call paid O(functions) → O(calls × functions)
    // = O(n²) (profile: getInherentAttr 17% + lookupSymbolIn 8.5%). Caching every
    // HIT makes each distinct callee pay the scan ONCE, then O(1). Misses are NOT
    // cached — a name may resolve once a later forward-decl is emitted; cached
    // HITS stay valid (FuncOp defs are never renamed/removed during body-gen).
    std::string key(name);
    if (auto it = find_func_op_cache_.find(key); it != find_func_op_cache_.end())
        return it->second;
    // Build the dirty-gated name→FuncOp + canonical indices once (O(1) when
    // clean), so the lookups below are O(1) hash hits instead of O(funcs)
    // mod.lookupSymbol linear scans.
    ensure_ffo_canon_index(mod);
    // Direct symbol-table hit (free fns — already qualified in the LIR — and
    // intra-module bare names). The common case; now memoised like the rest.
    if (auto it = ffo_symtab_.find(key); it != ffo_symtab_.end()) {
        auto fn = it->second;
        find_func_op_cache_.emplace(std::move(key), fn);
        return fn;
    }
    // Bare miss (the common case for a module-qualified METHOD callee). The
    // remaining resolution is the expensive part (string-building + possible
    // O(n) walks).
    auto resolve = [&]() -> mlir::func::FuncOp {
        // Module system: the callee is BARE but its FuncOp is module-qualified.
        // Try the EXACT qualified form via an O(1) symbol-table lookup IMMEDIATELY
        // — BEFORE any O(n) find_fn_matching walk. Under modules nearly every
        // method callee misses the bare lookup, so deferring the qualified hash
        // probe past the linear walks would make resolution O(calls × functions)
        // = O(n²). It also wins correctness: the exact qualified symbol beats the
        // sig-stripping canonical fallback, which would collapse distinct-base /
        // distinct-signature defs onto the wrong one (String::from→new, or
        // set(_,WAny) for an i64 arg).
        if (auto q = link_name_str(key); q != name)
            if (auto it = ffo_symtab_.find(q); it != ffo_symtab_.end())
                return it->second;
        // An exact symbol or nothing: the canonical (package- and signature-
        // stripping) fallback is gone — every callee names its definition
        // (ADR 0030 S9 rows 2 / 8; census: 0 binds over every corpus).
        return {};
    };
    auto resolved = resolve();
    if (resolved) find_func_op_cache_.emplace(std::move(key), resolved);
    return resolved;
}

// ---------------------------------------------------------------------------
// gen_expr — main dispatcher
// ---------------------------------------------------------------------------

// THE VALUE WITNESS: an expression whose type has an MLIR value type and that
// lowered to no value, in a live block of an instantiated function, is a
// lowering failure. Every consumer reads a null as "nothing to do" — a `let`,
// an assignment, a store, an argument — so without this check the failure
// becomes a silently dropped statement (`k = addr_of(v)` vanished this way and
// the program ran wrong). A null is the value only of a type with no MLIR
// value: `()`, `!`, a zero-width tuple — the ZST convention.
mlir::Value MLIRGenImpl::gen_expr(lir_view::ExprRef er) {
    auto v = gen_expr_dispatch_(er);
    // Probe `mlirvaluedrop`: a cast's lowered value is lost — the witness's specimen
    // in logos_00_mlir_gen_exit_code (no program fails a lowering by itself).
    if (v && er && er.kind() == lir_schema::expr::Code::Cast && logos::probe::on("mlirvaluedrop")) v = {};
    if (!v && er) {
        TypeRef ty = er.type(pool_impl());
        if (ty && logos_to_mlir(ty) && !is_terminated(builder_.getBlock()) && !cur_fn_has_residue_)
            bug("expression{} of type `{}` lowered to no value in '{}' at line {} — "
                "the construct consuming it would be silently dropped",
                describe_expr(er), type_str(ty), cur_fn_name_, cur_stmt_line_);
    }
    return v;
}

mlir::Value MLIRGenImpl::gen_expr_dispatch_(lir_view::ExprRef er) {
    if (!er) {
        bug_printf("gen_expr called without LIR mirror");
        return nullptr;
    }
    TypeRef ty = er.type(pool_impl());
    using C = lir_schema::expr::Code;
    switch (er.kind()) {
    case C::LitInt:     return gen_expr_kind(lir_view::ELitIntView{er},     ty);
    case C::LitFloat:   return gen_expr_kind(lir_view::ELitFloatView{er},   ty);
    case C::LitBool:    return gen_expr_kind(lir_view::ELitBoolView{er},    ty);
    case C::LitStr:     return gen_expr_kind(lir_view::ELitStrView{er},     ty);
    case C::VarRef:     return gen_expr_kind(lir_view::EVarRefView{er},     ty);
    case C::EnvField: {
        // ADR 0029 S3.2 (bridge): a field holding the value is the capture;
        // one holding a reference is the address of the capture's storage.
        const uint32_t i = lir_view::EEnvFieldView{er}.index();
        if (i < cur_env_caps_.size()) {
            if (cur_env_reprs_[i] == 0) return gen_var_named(cur_env_caps_[i], ty);
            return gen_lvalue_addr_named(cur_env_caps_[i]);
        }
        bug_printf("env field %u outside a closure body", i);
        return nullptr;
    }
    case C::EnumLit:    return gen_expr_kind(lir_view::EEnumLitView{er},    ty);
    case C::EnumLitData:return gen_expr_kind(lir_view::EEnumLitDataView{er},ty);
    case C::Call:       return spill_slice_call_result(gen_expr_kind(lir_view::ECallView{er},       ty), ty);
    case C::MethodCall: return spill_slice_call_result(gen_expr_kind(lir_view::EMethodCallView{er}, ty), ty);
    case C::BinOp:      return gen_expr_kind(lir_view::EBinOpView{er},      ty);
    case C::Unary:      return gen_expr_kind(lir_view::EUnaryView{er},      ty);
    case C::AddrOf:     return gen_expr_kind(lir_view::EAddrOfView{er},     ty);
    case C::AddrOfTemp: return gen_expr_kind(lir_view::EAddrOfTempView{er}, ty);
    case C::Deref:
        if (auto vn = var_name_of_(er)) return gen_var_named(*vn, ty);   // `*EnvField{i}`
        return gen_expr_kind(lir_view::EDerefView{er},      ty);
    case C::FieldRead:  return gen_expr_kind(lir_view::EFieldReadView{er},  ty);
    case C::IndexRead:  return gen_expr_kind(lir_view::EIndexReadView{er},  ty);
    case C::StructLit:  return gen_expr_kind(lir_view::EStructLitView{er},  ty);
    case C::ArrLit:     return gen_expr_kind(lir_view::EArrLitView{er},     ty);
    case C::Cast:       return gen_expr_kind(lir_view::ECastView{er},       ty);
    case C::IfExpr:     return gen_expr_kind(lir_view::EIfExprView{er},     ty);
    case C::TupleLit:   return gen_expr_kind(lir_view::ETupleLitView{er},   ty);
    case C::TupleIndex: return gen_expr_kind(lir_view::ETupleIndexView{er}, ty);
    case C::SliceLit:   return gen_expr_kind(lir_view::ESliceLitView{er},   ty);
    case C::SliceIndex: return gen_expr_kind(lir_view::ESliceIndexView{er}, ty);
    case C::SliceLen:   return gen_expr_kind(lir_view::ESliceLenView{er},   ty);
    case C::SlicePtr:   return gen_expr_kind(lir_view::ESlicePtrView{er},   ty);
    case C::ClosureBox: return gen_expr_kind(lir_view::EClosureBoxView{er}, ty);
    case C::ClosureCall:return gen_expr_kind(lir_view::EClosureCallView{er},ty);
    case C::FnPtrCall:  return gen_expr_kind(lir_view::EFnPtrCallView{er},  ty);
    case C::FormatCall: return gen_expr_kind(lir_view::EFormatCallView{er}, ty);
    case C::PackExpand: return gen_expr_kind(lir_view::EPackExpandView{er}, ty);
    case C::MatchExpr:  return gen_expr_kind(lir_view::EMatchExprView{er},  ty);
    case C::SizeOf:     return gen_expr_kind(lir_view::ESizeOfView{er},     ty);
    case C::AlignOf:    return gen_expr_kind(lir_view::EAlignOfView{er},    ty);
    case C::GenericRef: {
        // Slice 2 invariant: mono_clone subst_expr rewrites every GenericRef
        // node into a VarRef of FnPtr type before mlir-gen runs. Reaching
        // here means a generic body had an unresolved GenericRef — diagnose
        // loudly rather than emit garbage.
        std::fprintf(stderr, "mlir_gen: unresolved GenericRef '%.*s' — mono failed to substitute its type-args\n",
                     (int)lir_view::EGenericRefView{er}.name().size(),
                     lir_view::EGenericRefView{er}.name().data());
        std::abort();
    }
    case C::TypeCodeOf: return gen_expr_kind(lir_view::ETypeCodeOfView{er}, ty);
    case C::BlockExpr:  return gen_expr_kind(lir_view::EBlockExprView{er},  ty);
    case C::WritLit:  return gen_expr_kind(lir_view::EWritLitView{er},  ty);
    case C::PtrArith:   return gen_expr_kind(lir_view::EPtrArithView{er},   ty);
    case C::PtrDiff:    return gen_expr_kind(lir_view::EPtrDiffView{er},    ty);
    case C::ReflectOf:  return gen_expr_kind(lir_view::EReflectOfView{er},  ty);
    }
    bug("unhandled expr code {} — the expression lowers to no value", int(er.kind()));
    return nullptr;
}

// ---------------------------------------------------------------------------
// Literals
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ELitIntView v, TypeRef type) {
    int64_t value = v.value();
    int width = 32;
    if (type) {
        switch (TypeRef(type).kind()) {
        case LogosType::Kind::I64:
        case LogosType::Kind::U64: width = 64; break;
        case LogosType::Kind::I8:
        case LogosType::Kind::U8:  width = 8;  break;
        case LogosType::Kind::I16:
        case LogosType::Kind::U16: width = 16; break;
        case LogosType::Kind::I24:
        case LogosType::Kind::U24: width = 24; break;
        case LogosType::Kind::I56:
        case LogosType::Kind::U56: width = 56; break;
        case LogosType::Kind::I128:
        case LogosType::Kind::U128: width = 128; break;
        case LogosType::Kind::Usize:
        case LogosType::Kind::Isize:
            // K10-co-05: pointer-sized integers — match the target ABI
            // bit-width so an `Nusize` suffixed literal lowers as i64
            // (on a 64-bit target) instead of falling to the default
            // i32 path. Critical for `&3usize` temp-materialisation:
            // alloca x i64 with c3_i32 stored leaves high bits
            // uninitialised; downstream `load i64` returns garbage.
            width = ::logos::compiler::g_target_pointer_bits;
            break;
        case LogosType::Kind::Bool: width = 1; break;
        case LogosType::Kind::IntLit:
            // Untyped literal: use i64 if value doesn't fit in i32.
            if (value > INT32_MAX || value < INT32_MIN) width = 64;
            break;
        default: break;
        }
    }
    // 128-bit literal: assemble the full value from both halves (low = value,
    // high = value_hi) — a bare int64 would lose the top 64 bits. APInt takes
    // the words low-first.
    if (width == 128) {
        uint64_t words[2] = { (uint64_t)value, (uint64_t)v.value_hi() };
        llvm::APInt big(128, llvm::ArrayRef<uint64_t>(words, 2));
        return builder_.create<mlir::arith::ConstantOp>(
            loc_, builder_.getIntegerType(128),
            builder_.getIntegerAttr(builder_.getIntegerType(128), big));
    }
    return builder_.create<mlir::arith::ConstantIntOp>(loc_, value, width);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ELitFloatView v, TypeRef type) {
    bool is_f32 = type && TypeRef(type).kind() == LogosType::Kind::F32;
    if (is_f32) {
        auto f32 = builder_.getF32Type();
        return logos::compat::const_float(builder_, loc_, f32,
                                          llvm::APFloat(float(v.value())));
    }
    auto f64 = builder_.getF64Type();
    return logos::compat::const_float(builder_, loc_, f64,
                                      llvm::APFloat(v.value()));
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ELitBoolView v, TypeRef) {
    return builder_.create<mlir::arith::ConstantIntOp>(loc_, v.value() ? 1 : 0, 1);
}

// A string literal's source text (quotes, raw delimiters, escapes) as bytes.
std::string MLIRGenImpl::decode_str_lit_(std::string raw) {
    bool is_raw = raw.size() >= 3 && raw[0] == 'r' &&
                  (raw[1] == '"' || raw[1] == '#');
    if (is_raw) {
        // Count '#' delimiters: r"...", r#"..."#, r##"..."##, etc.
        size_t hashes = 0;
        size_t p = 1;
        while (p < raw.size() && raw[p] == '#') { ++hashes; ++p; }
        // Strip r + hashes + opening " ... closing " + hashes
        raw = raw.substr(p + 1, raw.size() - p - 1 - hashes - 1);
    } else {
        // Regular string "..." — strip surrounding quotes.
        if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
            raw = raw.substr(1, raw.size() - 2);
    }
    // Process escape sequences (skipped for raw strings).
    std::string text;
    if (is_raw) {
        text = raw;
    } else {
        auto hexval = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size()) {
                switch (raw[i + 1]) {
                    case 'n':  text.push_back('\n'); ++i; break;
                    case 't':  text.push_back('\t'); ++i; break;
                    case 'r':  text.push_back('\r'); ++i; break;
                    case '\\': text.push_back('\\'); ++i; break;
                    case '0':  text.push_back('\0'); ++i; break;
                    case '"':  text.push_back('"');  ++i; break;
                    case '\'': text.push_back('\''); ++i; break;
                    // G160-7: `\xNN` byte escape (mirrors the char-literal
                    // decoder). Exactly two hex digits.
                    case 'x': {
                        int hi = (i + 2 < raw.size()) ? hexval(raw[i + 2]) : -1;
                        int lo = (i + 3 < raw.size()) ? hexval(raw[i + 3]) : -1;
                        if (hi >= 0 && lo >= 0) {
                            text.push_back(static_cast<char>((hi << 4) | lo));
                            i += 3;
                        } else { text.push_back(raw[i]); }
                        break;
                    }
                    // G160-7: `\u{NN..}` unicode escape → UTF-8 bytes.
                    case 'u': {
                        size_t j = i + 2;
                        if (j < raw.size() && raw[j] == '{') {
                            ++j;
                            uint32_t cp = 0; bool any = false;
                            while (j < raw.size() && raw[j] != '}') {
                                int h = hexval(raw[j]);
                                if (h < 0) break;
                                cp = (cp << 4) | (uint32_t)h; any = true; ++j;
                            }
                            if (any && j < raw.size() && raw[j] == '}') {
                                // UTF-8 encode cp.
                                if (cp <= 0x7F) text.push_back((char)cp);
                                else if (cp <= 0x7FF) {
                                    text.push_back((char)(0xC0 | (cp >> 6)));
                                    text.push_back((char)(0x80 | (cp & 0x3F)));
                                } else if (cp <= 0xFFFF) {
                                    text.push_back((char)(0xE0 | (cp >> 12)));
                                    text.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                                    text.push_back((char)(0x80 | (cp & 0x3F)));
                                } else {
                                    text.push_back((char)(0xF0 | (cp >> 18)));
                                    text.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                                    text.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                                    text.push_back((char)(0x80 | (cp & 0x3F)));
                                }
                                i = j;  // consumed through '}'
                            } else { text.push_back(raw[i]); }
                        } else { text.push_back(raw[i]); }
                        break;
                    }
                    default:   text.push_back(raw[i]); break;
                }
            } else {
                text.push_back(raw[i]);
            }
        }
    }
    return text;
}

// An internal NUL-terminated global holding `text`; its symbol.
std::string MLIRGenImpl::str_global_(const std::string& text) {
    // LLVM requires string globals to include a null terminator in the array type.
    // The fat pointer's `len` field holds the content length (without the null byte).
    auto global_name = ".str." + std::to_string(str_counter_++);
    auto parent_mod  = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto save_pt     = builder_.saveInsertionPoint();
    builder_.setInsertionPointToStart(parent_mod.getBody());

    std::string text_with_null = text + '\0';
    auto i8       = builder_.getIntegerType(8);
    auto arr_type = mlir::LLVM::LLVMArrayType::get(i8, text_with_null.size());
    auto str_attr = builder_.getStringAttr(llvm::StringRef(text_with_null.data(), text_with_null.size()));
    builder_.create<mlir::LLVM::GlobalOp>(
        loc_, arr_type, true, mlir::LLVM::Linkage::Internal, global_name, str_attr);

    builder_.restoreInsertionPoint(save_pt);
    return global_name;
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ELitStrView v, TypeRef) {
    std::string text = decode_str_lit_(std::string(v.value()));
    auto global_name = str_global_(text);
    auto raw_ptr = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), global_name);

    // Build fat pointer {ptr, len} on the stack and return pointer to it.
    auto stype  = slice_llvm_type();
    auto alloca = create_entry_alloca(stype);
    llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
    auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, alloca, pi);
    builder_.create<mlir::LLVM::StoreOp>(loc_, raw_ptr, pp);
    llvm::SmallVector<mlir::LLVM::GEPArg> li{int32_t(0), int32_t(1)};
    auto lp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, alloca, li);
    auto len_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, (int64_t)text.size(), 64);
    builder_.create<mlir::LLVM::StoreOp>(loc_, len_val, lp);
    return alloca;
}

// ---------------------------------------------------------------------------
// Variable reference
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EVarRefView v, TypeRef type) {
    return gen_var_named(std::string(v.name()), type);
}

mlir::Value MLIRGenImpl::fn_item_addr_(std::string name) {
    if (vararg_fns_.count(name)) return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), name);
    auto mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto f = mod.lookupSymbol<mlir::func::FuncOp>(name);
    if (!f) if (std::string ln = link_name_str(name); ln != name && (f = mod.lookupSymbol<mlir::func::FuncOp>(ln))) name = ln;
    if (!f) return bug_null("the fn item `{}` names no function of the module", name);
    auto ref = builder_.create<mlir::func::ConstantOp>(loc_, f.getFunctionType(), name);
    return builder_.create<mlir::UnrealizedConversionCastOp>(loc_, ptr_type(), mlir::ValueRange{ref}).getResult(0);
}

mlir::Value MLIRGenImpl::gen_var_named(std::string name, TypeRef type) {
    // §6.2 statics (S25): a "__static_addr:<sym>" VarRef is the ADDRESS of the
    // static's global storage — emit llvm.mlir.addressof. Reads wrap this in a
    // Deref (loads/yields the storage ptr per kind); `&STATIC` collapses to it
    // via the reborrow peephole; writes deref-store into it. One chokepoint.
    if (name.rfind("__static_addr:", 0) == 0) {
        auto sym = name.substr(std::string_view("__static_addr:").size());
        return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), sym);
    }
    // Module constant: re-evaluate inline. (Statics are NOT inlined — they have
    // real storage and never reach here as a bare VarRef.)
    // By the key sema resolved (lower_var_ref).
    if (auto* cv = resolve_const_(name); cv && !cv->is_static())
        return gen_expr(cv->value());

    auto it = scope_.find(name);
    if (it == scope_.end()) {
        auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
        // A fn named as a value: its symbol as declared — a library fn's link
        // name carries its module (`logos_lang..logos.lang.cmp.i64__max__f__…`),
        // exactly as a call's callee is qualified (link_name_str); no look-alike.
        auto fn_value_sym = [&]() -> mlir::func::FuncOp {
            if (auto f = parent_mod.lookupSymbol<mlir::func::FuncOp>(name)) return f;
            if (std::string ln = link_name_str(name); ln != name)
                if (auto f = parent_mod.lookupSymbol<mlir::func::FuncOp>(ln)) { name = ln; return f; }
            return {};
        };
        if (type && TypeRef(type).kind() == LogosType::Kind::FnItem) return fn_item_zst_();
        // Check if name is a free function being used as a bare fn-ptr.
        if (type && TypeRef(type).kind() == LogosType::Kind::FnPtr) {
            // A C-variadic extern is an llvm.func (forward_declare): its address.
            if (vararg_fns_.count(name))
                return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), name);
            auto fn_sym = fn_value_sym();
            if (fn_sym) {
                // Return just the function address as a raw ptr.
                auto fn_ref = builder_.create<mlir::func::ConstantOp>(
                    loc_, fn_sym.getFunctionType(), name);
                return builder_.create<mlir::UnrealizedConversionCastOp>(
                    loc_, ptr_type(), mlir::ValueRange{fn_ref}).getResult(0);
            }
        }
        // ADR 0053 D1/D4: a closure type is a literal's struct, never a fn's value.
        if (type && TypeRef(type).kind() == LogosType::Kind::Closure && fn_value_sym())
            return bug_null("the fn `{}` named as a value of the closure type `{}`", name, type_str(type));
        // Stale VarRefs left over by mono specialization of `Option<void>` /
        // `Result<void, …>` etc. — pattern variable bindings for void payloads
        // (e.g. `Option::Some(v) => return v`) become unreachable but mono
        // still clones them.
        // ── #103: UN-GUARDED. The env var made this a SILENT arm, and a
        // silent arm is the exact defect this round exists to close: the
        // lookup missed, nullptr is returned, and whatever needed the slot
        // was not emitted. It is spelled `warning:` and not routed to the
        // R2 sink because it is MEASURED to fire on correct programs.
        //
        // ⚠ THE NUMBER FIRST WRITTEN HERE WAS WRONG BY ~230x AND IS CORRECTED
        // RATHER THAN SOFTENED. It said "8 firings across 4 green fixtures",
        // measured over `tests/logos/pass` alone. Re-measured 2026-08-22 by
        // this round's verify:
        //     tests/logos/pass      8 firings /   3 fixtures
        //     imported + spec    1871 firings / 295 fixtures  (top:
        //                        test_harness_coretest_int_battery, 183)
        // and the sibling `warning: no MLIR type for TypeVar`, recorded here as
        // never-firing, fires 20 times across 11 fixtures (10 hrtb-*, coerce_3).
        // The recoverability argument was sampled on 8 of 1879 — so what is
        // established is that these firings do not break the 2275-fixture pass
        // corpus, NOT that every one of them is the stale-VarRef shape. It
        // prints every time now, and the count is a ledger row, not a silence.
        // An arm whose ground quotes a number from one tier while the tree has
        // two is exactly the reading that let this channel stay quiet.
        // A reference whose TYPE has no value representation (`!`, `()`, a
        // zero-width aggregate) is value-less BY CONSTRUCTION — its `let` bound
        // nothing for the same reason — so "no value" is correct and silent
        // here, the same predicate SLet / SExprStmt / SReturn state. Measured:
        // `Option<!>::unwrap_or`'s `return default` through a `__ret_tmp: !`
        // (the None arm now drops `self` on its own path, so the return is
        // hoisted through a temp) fired this on a correct program.
        if (type && !logos_to_mlir(type)) return nullptr;
        std::fprintf(stderr, "mlir_gen: warning: undefined '%s' in fn '%s'"
                     " — no value emitted for this reference\n",
                     name.c_str(), cur_fn_name_.c_str());
        return nullptr;
    }
    // Enum value-repr: the slot holds the inline storage ptr directly (one
    // level, like a Struct) — return it. (Legacy mutable-enum ptr-slot is gone.)
    if (var_tagged_enum_ptr_.count(name))
        return it->second;
    // Struct/array/tuple/tagged-enum/dyn-trait variables: return pointer directly.
    if (var_struct_.count(name))
        return get_struct_ptr(name);
    // A reference binding REBOUND to a slot holding its pointer (a `&T` param
    // whose address was taken — gen_addr_of): its value is the loaded pointer.
    // A ref param is also in var_subscript_ (for `p[i]`), and that arm below
    // returned the SLOT: `let r = &y; return y;` returned the spill's address.
    if (ref_slot_vars_.count(name) && let_vars_.count(name))
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), it->second);
    if (var_subscript_.count(name) || var_tuple_.count(name) ||
        var_tagged_enum_.count(name) || var_dyn_trait_.count(name))
        return it->second;
    // Let-bound scalar: load from alloca.
    if (let_vars_.count(name)) {
        auto et = var_elem_types_.find(name);
        if (et == var_elem_types_.end()) return nullptr;
        return builder_.create<mlir::LLVM::LoadOp>(loc_, et->second, it->second);
    }
    // Parameter SSA value.
    return it->second;
}

// ---------------------------------------------------------------------------
// Enum literals
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EEnumLitView v, TypeRef type) {
    std::string enum_name(v.enum_name());
    int64_t     disc = v.disc();
    // Tagged enum without payload (e.g. Option::None, HttpError::Io):
    // heap-allocate so the pointer can safely escape — including being stored
    // into another enum's payload slot as a pointer (EEnumLitData path).
    auto* te = resolve_tagged_enum(enum_name, type);
    if (te) {
        // Enum value-repr: inline stack storage (alloca), like a Struct — NOT a
        // heap block. The address is one-level `&Enum`. Recursive-by-value enums
        // are already rejected by check_recursive_value_types, so this is safe.
        auto store = create_entry_alloca(te->llvm_type);
        if (!store) return nullptr;
        enum_store_disc(store, *te, disc);
        return store;
    }
    // C-style enum: just the discriminant, sized per backing type.
    return builder_.create<mlir::arith::ConstantIntOp>(
        loc_, disc, enum_disc_bits(enum_name, type));
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EEnumLitDataView v, TypeRef type) {
    std::string enum_name(v.enum_name());
    int64_t disc = v.disc();
    std::vector<lir_view::ExprRef> payload;
    v.each_payload([&](lir_view::ExprRef pr){ payload.push_back(pr); });

    auto* te = resolve_tagged_enum(enum_name, type);
    if (!te && payload.empty()) {
        // A BRACE-EMPTY variant (`E::Empty4 {}`) carries no data, so an enum
        // whose variants are all like that is a plain C-style enum and has no
        // tagged representation to resolve. The SYNTAX said "data variant"; the
        // FACT is the payload, and the payload is empty. Lower it exactly as
        // `E::Empty5` lowers — the discriminant constant.
        // Measured before: `unknown tagged enum 'E'`, the literal lowered to
        // nothing, and the `classify(E::Empty4 {})` call vanished.
        return builder_.create<mlir::arith::ConstantIntOp>(
            loc_, disc, enum_disc_bits(enum_name, type));
    }
    if (!te) {
        bug("unknown tagged enum '{}' — the enum instance was never emitted, so "
            "every use of it lowers to nothing", enum_name);
        return nullptr;
    }
    auto& info = *te;
    // Enum value-repr: inline stack storage (alloca), like a Struct. Returned
    // by value (caller loads the {disc,payload} struct via ret_abi_type) or
    // embedded inline into a parent aggregate by memcpy.
    auto alloca = create_entry_alloca(info.llvm_type);
    if (!alloca) return nullptr;
    // Store discriminant (Phase 3.5: via the representation chokepoint).
    enum_store_disc(alloca, info, disc);
    // Store payload into the payload area, bitcasted.
    // LowBit niche: encode the single payload field into the word — the ptr arm
    // raw (low bit 0, guaranteed by ≥2 alignment), the value arm `(v<<1)|1`.
    if (info.niche.packed && info.niche.kind == TaggedEnumInfo::Niche::LowBit) {
        mlir::Value word;
        if (!payload.empty()) {
            // The one field is at the first non-`()` position; a `()` beside it
            // is evaluated for its effects only.
            const TaggedEnumInfo::VariantPayload* lvp = nullptr;
            for (auto& vi : info.variants) if (vi.disc == disc) { lvp = &vi; break; }
            mlir::Value v;
            for (size_t i = 0; i < payload.size(); ++i) {
                auto pv = payload[i] ? gen_expr(payload[i]) : nullptr;
                if (lvp && lvp->field_at(i) < 0) continue;
                if (!v) v = pv;
            }
            if (!v) return nullptr;
            if (disc == info.niche.val_disc) {
                TypeRef vt = nullptr;
                for (auto& vi : info.variants)
                    if (vi.disc == disc && !vi.logos_types.empty()) { vt = vi.logos_types[0]; break; }
                auto vi64 = coerce_int(v, builder_.getI64Type(), vt);
                if (info.niche.val_raw) {
                    // RAW mode (WAny Pod): the value IS the final word (low-bit-1
                    // already baked in by the producer) — store verbatim, no shift.
                    word = vi64;
                } else {
                    // value arm: extend to i64 (by signedness), then `(v<<1)|1`.
                    auto one = builder_.create<mlir::arith::ConstantIntOp>(loc_, 1, 64);
                    auto sh  = builder_.create<mlir::LLVM::ShlOp>(loc_, vi64, one);
                    word     = builder_.create<mlir::LLVM::OrOp>(loc_, sh, one);
                }
            } else {
                // ptr arm: pointer → i64 raw (low bit 0).
                word = (v.getType() == ptr_type())
                       ? builder_.create<mlir::LLVM::PtrToIntOp>(loc_, builder_.getI64Type(), v).getResult()
                       : coerce_int(v, builder_.getI64Type());
            }
        } else {
            word = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
        }
        builder_.create<mlir::LLVM::StoreOp>(loc_, word, alloca);
        return alloca;
    }
    if (!payload.empty()) {
        auto pay_ptr = enum_payload_ptr(alloca, info);
        // Find the variant's field types
        const TaggedEnumInfo::VariantPayload* vp = nullptr;
        for (auto& vi : info.variants)
            if (vi.disc == disc) { vp = &vi; break; }
        if (vp) {
            // Build a struct type for this variant's payload (inline aggregate
            // types so field offsets match the inline memcpy footprint).
            auto pay_struct = variant_payload_struct(*vp);
            for (size_t i = 0; i < payload.size(); ++i) {
                if (!payload[i]) return nullptr;
                TypeRef pl_ty = payload[i].type(pool_impl());
                auto val = gen_expr(payload[i]);
                // A `()` payload has no field: evaluated for its effects only.
                const int fidx = vp->field_at(i);
                if (fidx < 0) continue;
                if (fidx >= int(vp->field_types.size())) break;
                if (!val) return nullptr;
                llvm::SmallVector<mlir::LLVM::GEPArg> fi{int32_t(0), vp->field_base + int32_t(fidx)};
                auto fp = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_type(), pay_struct, pay_ptr, fi);
                // For inline structs, val is a *Struct pointer; copy bytes into payload.
                TypeRef lt = vp->logos_types[fidx];
                bool is_inline = lt && (TypeRef(lt).kind() == LogosType::Kind::Struct ||
                                        TypeRef(lt).kind() == LogosType::Kind::ZonedStruct ||
                                        tuple_like_(lt) ||
                                        fat_dst_(lt) ||
                                        TypeRef(lt).kind() == LogosType::Kind::Array);
                // Enum value-repr: a nested TAGGED enum payload is a
                // ptr-to-inline-storage; memcpy its full {disc,payload} footprint
                // inline. A C-like enum (no TaggedEnumInfo) is a bare i32 disc —
                // it takes the scalar store branch below.
                if (lt && TypeRef(lt).kind() == LogosType::Kind::Enum &&
                    resolve_tagged_enum(std::string(TypeRef(lt).enum_name()), lt))
                    is_inline = true;
                // `&dyn`/`dyn`/`Box<dyn>` payload (TraitObject): coerce a concrete
                // source to a STACK 16-byte fat pair, then store it INLINE in the
                // payload (memcpy-16) — the fat lives in the enum value, moves with
                // it, and frees with it (Box<dyn> data freed by vtable[0] on drop).
                if (lt && dyn_pointee_of(lt)) {
                    val = coerce_value_to_dyn_if_needed(val, lt, pl_ty);
                    is_inline = true;
                }
                if (is_inline) {
                    std::unordered_set<std::string> seen;
                    uint64_t sz = logos_abi_byte_size(lt, seen);
                    auto sz_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, (int64_t)sz, 64);
                    // val may be a struct / array value (e.g. result of a
                    // function call or pointer-deref returning an aggregate)
                    // rather than a pointer. memcpy requires a pointer
                    // source — spill aggregate values.
                    if (mlir::isa<mlir::LLVM::LLVMStructType>(val.getType()) ||
                        mlir::isa<mlir::LLVM::LLVMArrayType>(val.getType()))
                        val = spill_to_alloca(val);
                    builder_.create<mlir::LLVM::MemcpyOp>(loc_, fp, val, sz_val, false);
                } else {
                    // Non-inline scalar payload (a trait-object payload always
                    // takes the inline branch above, so coerce_value_to_dyn_if_needed
                    // is a no-op here — kept only for the harmless general case).
                    val = coerce_value_to_dyn_if_needed(val, lt, pl_ty);
                    builder_.create<mlir::LLVM::StoreOp>(loc_, coerce_int(val, vp->field_types[fidx]), fp);
                }
            }
        }
    }
    return alloca;
}

// ---------------------------------------------------------------------------
// Binary / Unary operators
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EBinOpView v, TypeRef) {
    // Stage D (consumers-first): read operands straight from the mirror view —
    // no lexpr_of round-trip back to the C++ skeleton. Operand types come from
    // the mirror (ExprRef::type), same value the old node->type field carried.
    if (!v.lhs() || !v.rhs()) return nullptr;
    TypeRef lhs_ty = v.lhs().type(pool_impl());
    TypeRef rhs_ty = v.rhs().type(pool_impl());
    std::string op{v.op()};
    auto lhs = gen_expr(v.lhs());
    // `()` has one value, so a comparison of two units is decided by the
    // operator alone (Rust's `PartialEq`/`PartialOrd for ()`): `==` `<=` `>=`
    // hold, `!=` `<` `>` do not. The operands are evaluated for their effects.
    if (lhs_ty && rhs_ty && lhs_ty.kind() == LogosType::Kind::Void &&
        rhs_ty.kind() == LogosType::Kind::Void &&
        (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=")) {
        (void)gen_expr(v.rhs());
        const bool holds = op == "==" || op == "<=" || op == ">=";
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, holds ? 1 : 0, 1);
    }
    if (!lhs) return nullptr;

    // Short-circuit operators: evaluate RHS only when LHS doesn't determine the result.
    // && : if LHS is false, result is false (skip RHS)
    // || : if LHS is true,  result is true  (skip RHS)
    if (op == "&&" || op == "||") {
        auto i1 = builder_.getI1Type();
        auto result_alloca = create_entry_alloca(i1);

        auto* region      = builder_.getBlock()->getParent();
        auto* rhs_block   = new mlir::Block();
        auto* sc_block    = new mlir::Block();
        auto* merge_block = new mlir::Block();
        region->push_back(rhs_block);
        region->push_back(sc_block);
        region->push_back(merge_block);

        // && : evaluate RHS when LHS=true; short-circuit to false when LHS=false
        // || : evaluate RHS when LHS=false; short-circuit to true  when LHS=true
        if (op == "&&")
            builder_.create<mlir::cf::CondBranchOp>(loc_, lhs, rhs_block, sc_block);
        else
            builder_.create<mlir::cf::CondBranchOp>(loc_, lhs, sc_block, rhs_block);

        // Short-circuit block: store the known result without evaluating RHS.
        builder_.setInsertionPointToStart(sc_block);
        auto sc_val = builder_.create<mlir::arith::ConstantIntOp>(
            loc_, (op == "||") ? 1 : 0, 1);
        builder_.create<mlir::LLVM::StoreOp>(loc_, sc_val, result_alloca);
        builder_.create<mlir::cf::BranchOp>(loc_, merge_block);

        // RHS block: evaluate RHS, store its value. A diverging RHS
        // (`c || return false`) already emitted its terminator — skip the
        // store + merge-branch so we don't append after the block terminator.
        builder_.setInsertionPointToStart(rhs_block);
        auto rhs_val = gen_expr(v.rhs());
        if (!is_terminated(builder_.getBlock())) {
            if (!rhs_val)
                rhs_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 1);
            builder_.create<mlir::LLVM::StoreOp>(loc_, rhs_val, result_alloca);
            builder_.create<mlir::cf::BranchOp>(loc_, merge_block);
        }

        builder_.setInsertionPointToStart(merge_block);
        return builder_.create<mlir::LLVM::LoadOp>(loc_, i1, result_alloca);
    }

    auto rhs = gen_expr(v.rhs());
    if (!rhs) return nullptr;
    // ADR 0052 W2: `==` / `!=` on wide raw pointers (`*const dyn Tr`, `*const S<dyn Tr>`,
    // `*const [T]`) compares the address and the metadata, as Rust does. An operand's value is
    // its pair (or the pair's address); comparing the values compared two storage addresses.
    auto wide_raw = [&](TypeRef t) { return t.kind() == LogosType::Kind::Ptr && fat_dst_(t); };
    if ((op == "==" || op == "!=") && lhs_ty && rhs_ty && wide_raw(lhs_ty) && wide_raw(rhs_ty)) {
        auto stype = slice_llvm_type();
        auto halves = [&](mlir::Value p) -> std::pair<mlir::Value, mlir::Value> {
            if (p.getType() != ptr_type()) p = spill_to_alloca(p);
            llvm::SmallVector<mlir::LLVM::GEPArg> i0{int32_t(0), int32_t(0)}, i1{int32_t(0), int32_t(1)};
            return {builder_.create<mlir::LLVM::PtrToIntOp>(loc_, builder_.getI64Type(),
                        builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
                            builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, p, i0))),
                    builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(),
                        builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, p, i1))};
        };
        auto [la, lm] = halves(lhs);
        auto [ra, rm] = halves(rhs);
        auto pred = op == "==" ? mlir::arith::CmpIPredicate::eq : mlir::arith::CmpIPredicate::ne;
        auto a = builder_.create<mlir::arith::CmpIOp>(loc_, pred, la, ra);
        auto m = builder_.create<mlir::arith::CmpIOp>(loc_, pred, lm, rm);
        if (op == "==") return builder_.create<mlir::arith::AndIOp>(loc_, a, m);
        return builder_.create<mlir::arith::OrIOp>(loc_, a, m);
    }
    // A shift is typed by its left operand (Rust's `Shl<Rhs>` / `Shr<Rhs>`):
    // the count traps at >= the left operand's width, compared in the count's
    // own width (unsigned: a negative count is huge), then is fitted to it.
    if ((op == "<<" || op == ">>") && mlir::isa<mlir::IntegerType>(lhs.getType()) &&
        mlir::isa<mlir::IntegerType>(rhs.getType()) && lhs.getType() != rhs.getType()) {
        auto li = mlir::cast<mlir::IntegerType>(lhs.getType());
        auto ri = mlir::cast<mlir::IntegerType>(rhs.getType());
        if (overflow_checks_) {
            auto wv = builder_.create<mlir::arith::ConstantIntOp>(loc_, (int64_t)li.getWidth(), ri);
            auto ovf_v = builder_.create<mlir::arith::CmpIOp>(loc_, mlir::arith::CmpIPredicate::uge, rhs, wv);
            auto* parent_region = builder_.getInsertionBlock()->getParent();
            auto* trap_block = new mlir::Block();
            auto* cont_block = new mlir::Block();
            parent_region->getBlocks().push_back(trap_block);
            parent_region->getBlocks().push_back(cont_block);
            builder_.create<mlir::cf::CondBranchOp>(loc_, ovf_v, trap_block, cont_block);
            builder_.setInsertionPointToStart(trap_block);
            builder_.create<mlir::LLVM::Trap>(loc_);
            builder_.create<mlir::LLVM::UnreachableOp>(loc_);
            builder_.setInsertionPointToStart(cont_block);
        }
        rhs = ri.getWidth() > li.getWidth()
            ? builder_.create<mlir::arith::TruncIOp>(loc_, li, rhs).getResult()
            : builder_.create<mlir::arith::ExtUIOp>(loc_, li, rhs).getResult();
    }
    // Integer operands of two widths: sema types every operator (a shift above,
    // the blessed widening as an explicit cast, ADR 0030 S9 row 9) — codegen
    // does not pick a width.
    if (auto li = mlir::dyn_cast<mlir::IntegerType>(lhs.getType()))
        if (auto ri = mlir::dyn_cast<mlir::IntegerType>(rhs.getType()); ri && li.getWidth() != ri.getWidth()) {
            bug("operator '{}' over i{} and i{}: sema owes the operand's width", op, li.getWidth(), ri.getWidth());
            return nullptr;
        }
    // Unify operand types for mixed arithmetic:
    // float+int → convert int to float; float+float of different widths → widen narrower.
    if (mlir::isa<mlir::FloatType>(lhs.getType()) &&
        mlir::isa<mlir::IntegerType>(rhs.getType())) {
        bool rhs_unsigned = rhs_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(rhs_ty).kind());
        if (rhs_unsigned)
            rhs = builder_.create<mlir::arith::UIToFPOp>(loc_, lhs.getType(), rhs);
        else
            rhs = builder_.create<mlir::arith::SIToFPOp>(loc_, lhs.getType(), rhs);
    }
    if (mlir::isa<mlir::IntegerType>(lhs.getType()) &&
        mlir::isa<mlir::FloatType>(rhs.getType())) {
        bool lhs_unsigned = lhs_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(lhs_ty).kind());
        if (lhs_unsigned)
            lhs = builder_.create<mlir::arith::UIToFPOp>(loc_, rhs.getType(), lhs);
        else
            lhs = builder_.create<mlir::arith::SIToFPOp>(loc_, rhs.getType(), lhs);
    }
    // float+float of different widths: convert the FloatLit operand to match the typed one.
    // If both are typed floats of different widths, widen the narrower.
    if (lhs.getType() != rhs.getType()) {
        auto lft = mlir::dyn_cast<mlir::FloatType>(lhs.getType());
        auto rft = mlir::dyn_cast<mlir::FloatType>(rhs.getType());
        if (lft && rft) {
            bool lhs_is_lit = lhs_ty && TypeRef(lhs_ty).kind() == LogosType::Kind::FloatLit;
            bool rhs_is_lit = rhs_ty && TypeRef(rhs_ty).kind() == LogosType::Kind::FloatLit;
            if (rhs_is_lit && !lhs_is_lit) {
                // rhs is FloatLit, lhs is typed: coerce rhs to lhs type
                rhs = coerce_float(rhs, lhs.getType());
            } else if (lhs_is_lit && !rhs_is_lit) {
                // lhs is FloatLit, rhs is typed: coerce lhs to rhs type
                lhs = coerce_float(lhs, rhs.getType());
            } else {
                // Both typed floats: widen the narrower
                if (lft.getWidth() < rft.getWidth())
                    lhs = builder_.create<mlir::arith::ExtFOp>(loc_, rhs.getType(), lhs);
                else
                    rhs = builder_.create<mlir::arith::ExtFOp>(loc_, lhs.getType(), rhs);
            }
        }
    }
    bool is_float = mlir::isa<mlir::FloatType>(lhs.getType());
    if (is_float) {
        if (op == "+")  return builder_.create<mlir::arith::AddFOp>(loc_, lhs, rhs);
        if (op == "-")  return builder_.create<mlir::arith::SubFOp>(loc_, lhs, rhs);
        if (op == "*")  return builder_.create<mlir::arith::MulFOp>(loc_, lhs, rhs);
        if (op == "/")  return builder_.create<mlir::arith::DivFOp>(loc_, lhs, rhs);
        if (op == "%")  return builder_.create<mlir::arith::RemFOp>(loc_, lhs, rhs);
        if (op == "==") return builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::OEQ, lhs, rhs);
        // `!=` is the NEGATION of `==`, so it is UNORDERED: `NaN != x` is TRUE
        // for every x (IEEE-754, and Rust's `PartialEq for f64`). ONE (ordered
        // not-equal) answers FALSE whenever either operand is NaN, which made
        // `!(a != b)` and `a == b` disagree — and made a `where k != v` filter
        // drop every NaN row. The four relational operators stay ORDERED (a
        // NaN compares false against everything), which is also Rust.
        if (op == "!=") return builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::UNE, lhs, rhs);
        if (op == "<")  return builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::OLT, lhs, rhs);
        if (op == ">")  return builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::OGT, lhs, rhs);
        if (op == "<=") return builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::OLE, lhs, rhs);
        if (op == ">=") return builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::OGE, lhs, rhs);
    }
    // B-ex-01: runtime overflow trap on integer +/-/*. Replace silent-wrap
    // arith ops with LLVM with-overflow intrinsics + cond_br + llvm.intr.trap
    // (SIGILL on overflow). Intentional wrapping — hashing, modular arith,
    // parsers — must use the `wrapping_add`/`wrapping_sub`/`wrapping_mul`
    // intrinsic family which emits the silent arith op directly.
    if (op == "+" || op == "-" || op == "*") {
        bool is_unsigned = lhs_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(lhs_ty).kind());
        auto int_ty = mlir::dyn_cast<mlir::IntegerType>(lhs.getType());
        if (int_ty && overflow_checks_) {
            mlir::Type i1 = builder_.getI1Type();
            mlir::Type result_struct = mlir::LLVM::LLVMStructType::getLiteral(
                builder_.getContext(), {int_ty, i1});
            mlir::Operation* intr = nullptr;
            if (op == "+") intr = is_unsigned
                ? (mlir::Operation*)builder_.create<mlir::LLVM::UAddWithOverflowOp>(loc_, result_struct, lhs, rhs)
                : (mlir::Operation*)builder_.create<mlir::LLVM::SAddWithOverflowOp>(loc_, result_struct, lhs, rhs);
            else if (op == "-") intr = is_unsigned
                ? (mlir::Operation*)builder_.create<mlir::LLVM::USubWithOverflowOp>(loc_, result_struct, lhs, rhs)
                : (mlir::Operation*)builder_.create<mlir::LLVM::SSubWithOverflowOp>(loc_, result_struct, lhs, rhs);
            else intr = is_unsigned
                ? (mlir::Operation*)builder_.create<mlir::LLVM::UMulWithOverflowOp>(loc_, result_struct, lhs, rhs)
                : (mlir::Operation*)builder_.create<mlir::LLVM::SMulWithOverflowOp>(loc_, result_struct, lhs, rhs);
            mlir::Value result_v = builder_.create<mlir::LLVM::ExtractValueOp>(
                loc_, intr->getResult(0), llvm::ArrayRef<int64_t>{0});
            mlir::Value ovf_v = builder_.create<mlir::LLVM::ExtractValueOp>(
                loc_, intr->getResult(0), llvm::ArrayRef<int64_t>{1});
            trap_if_(ovf_v);
            return result_v;
        }
        if (op == "+") return builder_.create<mlir::arith::AddIOp>(loc_, lhs, rhs);
        if (op == "-") return builder_.create<mlir::arith::SubIOp>(loc_, lhs, rhs);
        return builder_.create<mlir::arith::MulIOp>(loc_, lhs, rhs);
    }
    {
        bool is_unsigned = lhs_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(lhs_ty).kind());
        if (op == "/") {
            if (is_unsigned) return builder_.create<mlir::arith::DivUIOp>(loc_, lhs, rhs);
            return builder_.create<mlir::arith::DivSIOp>(loc_, lhs, rhs);
        }
        if (op == "%") {
            if (is_unsigned) return builder_.create<mlir::arith::RemUIOp>(loc_, lhs, rhs);
            return builder_.create<mlir::arith::RemSIOp>(loc_, lhs, rhs);
        }
    }
    if (op == "&&") return builder_.create<mlir::arith::AndIOp>(loc_, lhs, rhs);
    if (op == "||") return builder_.create<mlir::arith::OrIOp> (loc_, lhs, rhs);
    if (op == "&")  return builder_.create<mlir::arith::AndIOp>(loc_, lhs, rhs);
    if (op == "|")  return builder_.create<mlir::arith::OrIOp> (loc_, lhs, rhs);
    if (op == "^")  return builder_.create<mlir::arith::XOrIOp>(loc_, lhs, rhs);
    // A shift by >= the bit width traps (A13: arithmetic overflow always
    // traps; Rust panics "attempt to shift … with overflow"). A negative
    // amount reads as huge unsigned and traps too.
    if ((op == "<<" || op == ">>") && mlir::isa<mlir::IntegerType>(lhs.getType()) &&
        rhs.getType() == lhs.getType()) {
        unsigned w = mlir::cast<mlir::IntegerType>(lhs.getType()).getWidth();
        auto wv = builder_.create<mlir::arith::ConstantIntOp>(loc_, (int64_t)w, lhs.getType());
        auto ovf_v = builder_.create<mlir::arith::CmpIOp>(loc_, mlir::arith::CmpIPredicate::uge, rhs, wv);
        auto* parent_region = builder_.getInsertionBlock()->getParent();
        auto* trap_block = new mlir::Block();
        auto* cont_block = new mlir::Block();
        parent_region->getBlocks().push_back(trap_block);
        parent_region->getBlocks().push_back(cont_block);
        builder_.create<mlir::cf::CondBranchOp>(loc_, ovf_v, trap_block, cont_block);
        builder_.setInsertionPointToStart(trap_block);
        builder_.create<mlir::LLVM::Trap>(loc_);
        builder_.create<mlir::LLVM::UnreachableOp>(loc_);
        builder_.setInsertionPointToStart(cont_block);
    }
    if (op == "<<") return builder_.create<mlir::arith::ShLIOp>(loc_, lhs, rhs);
    if (op == ">>") {
        auto it = mlir::dyn_cast<mlir::IntegerType>(lhs.getType());
        bool is_unsigned = it && lhs_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(lhs_ty).kind());
        if (is_unsigned)
            return builder_.create<mlir::arith::ShRUIOp>(loc_, lhs, rhs);
        return builder_.create<mlir::arith::ShRSIOp>(loc_, lhs, rhs);
    }
    // CP-cm-08: tuple == / != — emit per-field load + cmp, AND together.
    // Without this, Kind::Tuple lowers to ptr_type (the by-pointer ABI for
    // anonymous LLVM struct values), and the generic is_ptr_cmp branch
    // below compares the pointers to the tuple slots — false for any two
    // tuple values held in distinct memory even when contents match.
    // Limitation: primitive-only fields. Tuples with str / nested-tuple /
    // struct fields fall through to the historic pointer-cmp behaviour;
    // follow-up will widen.
    if ((op == "==" || op == "!=") &&
        lhs_ty && rhs_ty &&
        TypeRef(lhs_ty).kind() == LogosType::Kind::Tuple &&
        TypeRef(rhs_ty).kind() == LogosType::Kind::Tuple) {
        auto le = TypeRef(lhs_ty).tuple_elems();
        auto re = TypeRef(rhs_ty).tuple_elems();
        if (le.size() == re.size() && !le.empty()) {
            // Check every field is primitive (handle nested/str later).
            auto is_prim = [](TypeRef t) {
                if (!t) return false;
                using K = LogosType::Kind;
                switch (t.kind()) {
                case K::I8:  case K::I16: case K::I24: case K::I32:
                case K::I56: case K::I64: case K::I128:
                case K::U8:  case K::U16: case K::U24: case K::U32:
                case K::U56: case K::U64: case K::U128:
                case K::F32: case K::F64:
                case K::Bool: case K::Char:
                case K::Usize: case K::Isize:
                case K::IntLit: case K::FloatLit:
                    return true;
                default: return false;
                }
            };
            bool all_prim = true;
            for (auto e : le) if (!is_prim(e)) { all_prim = false; break; }
            for (auto e : re) if (!is_prim(e)) { all_prim = false; break; }
            if (all_prim) {
                mlir::Type struct_ty = tuple_llvm_type(lhs_ty);
                if (struct_ty) {
                    // A call-result tuple is an SSA struct VALUE (not the
                    // by-pointer convention); GEP needs a base pointer —
                    // spill first. Mirrors ETupleIndex's G144-6 spill.
                    mlir::Value lb = lhs, rb = rhs;
                    if (lb.getType() != ptr_type()) lb = spill_to_alloca(lb);
                    if (rb.getType() != ptr_type()) rb = spill_to_alloca(rb);
                    mlir::Value acc;
                    size_t idx = 0;
                    for (auto e : le) {
                        auto elem_t = logos_to_mlir(e);
                        if (!elem_t) { acc = nullptr; break; }
                        auto l_ptr = builder_.create<mlir::LLVM::GEPOp>(
                            loc_, ptr_type(), struct_ty, lb,
                            llvm::ArrayRef<mlir::LLVM::GEPArg>{
                                0, (int32_t)idx});
                        auto r_ptr = builder_.create<mlir::LLVM::GEPOp>(
                            loc_, ptr_type(), struct_ty, rb,
                            llvm::ArrayRef<mlir::LLVM::GEPArg>{
                                0, (int32_t)idx});
                        auto l_val = builder_.create<mlir::LLVM::LoadOp>(
                            loc_, elem_t, l_ptr);
                        auto r_val = builder_.create<mlir::LLVM::LoadOp>(
                            loc_, elem_t, r_ptr);
                        mlir::Value cmp;
                        if (mlir::isa<mlir::FloatType>(elem_t)) {
                            cmp = builder_.create<mlir::arith::CmpFOp>(
                                loc_, mlir::arith::CmpFPredicate::OEQ,
                                l_val, r_val);
                        } else {
                            cmp = builder_.create<mlir::arith::CmpIOp>(
                                loc_, mlir::arith::CmpIPredicate::eq,
                                l_val, r_val);
                        }
                        if (!acc) acc = cmp;
                        else acc = builder_.create<mlir::arith::AndIOp>(
                            loc_, acc, cmp);
                        ++idx;
                    }
                    if (acc) {
                        if (op == "==") return acc;
                        // != → XOR with true (i1 not).
                        auto true_c = builder_.create<mlir::arith::ConstantIntOp>(
                            loc_, 1LL, 1);
                        return builder_.create<mlir::arith::XOrIOp>(
                            loc_, acc, true_c);
                    }
                }
            }
        }
    }

    // Array `==` / `!=` — `[T; N]` VALUE equality: GEP each element, load,
    // compare, AND together. Without this, Kind::Array lowers to a pointer (the
    // by-pointer ABI for aggregates) and the generic ptr-cmp below compares the
    // two array SLOT addresses — false for any two distinct arrays even when
    // their contents match (silent-wrong on a basic op). Primitive element type
    // only, mirroring the tuple `==` fast-path; `[str;N]` / `[Struct;N]` /
    // nested-array elements fall through to the historic pointer-cmp (follow-up
    // will widen, same limitation the tuple path carries).
    if ((op == "==" || op == "!=") &&
        lhs_ty && rhs_ty &&
        TypeRef(lhs_ty).kind() == LogosType::Kind::Array &&
        TypeRef(rhs_ty).kind() == LogosType::Kind::Array &&
        TypeRef(lhs_ty).elem() && TypeRef(rhs_ty).elem()) {
        TypeRef et = TypeRef(lhs_ty).elem();
        uint64_t n  = (uint64_t)TypeRef(lhs_ty).arr_size();
        uint64_t rn = (uint64_t)TypeRef(rhs_ty).arr_size();
        auto is_prim = [](TypeRef t) {
            if (!t) return false;
            using K = LogosType::Kind;
            switch (t.kind()) {
            case K::I8:  case K::I16: case K::I24: case K::I32:
            case K::I56: case K::I64: case K::I128:
            case K::U8:  case K::U16: case K::U24: case K::U32:
            case K::U56: case K::U64: case K::U128:
            case K::F32: case K::F64: case K::Bool: case K::Char:
            case K::Usize: case K::Isize:
            case K::IntLit: case K::FloatLit: return true;
            default: return false;
            }
        };
        // A nested array is contiguous: `[[T; M]; N]` compares as N*M `T`s.
        uint64_t total = n;
        while (et && et.kind() == LogosType::Kind::Array) {
            total *= (uint64_t)et.arr_size();
            et = et.elem();
        }
        if (n == rn && total == 0 && types_equal(lhs_ty, rhs_ty)) {   // `[T; 0]`: equal
            auto c = builder_.create<mlir::arith::ConstantIntOp>(loc_, op == "==" ? 1LL : 0LL, 1);
            return c;
        }
        if (n == rn && total > 0 && is_prim(et) && types_equal(lhs_ty, rhs_ty)) {
            auto       elem_t  = logos_to_mlir(et);
            if (elem_t) {
                mlir::Value lb = lhs, rb = rhs;
                if (lb.getType() != ptr_type()) lb = spill_to_alloca(lb);
                if (rb.getType() != ptr_type()) rb = spill_to_alloca(rb);
                mlir::Value acc;
                for (uint64_t i = 0; i < total; ++i) {
                    auto l_ptr = builder_.create<mlir::LLVM::GEPOp>(
                        loc_, ptr_type(), elem_t, lb,
                        llvm::ArrayRef<mlir::LLVM::GEPArg>{(int32_t)i});
                    auto r_ptr = builder_.create<mlir::LLVM::GEPOp>(
                        loc_, ptr_type(), elem_t, rb,
                        llvm::ArrayRef<mlir::LLVM::GEPArg>{(int32_t)i});
                    auto l_val = builder_.create<mlir::LLVM::LoadOp>(loc_, elem_t, l_ptr);
                    auto r_val = builder_.create<mlir::LLVM::LoadOp>(loc_, elem_t, r_ptr);
                    mlir::Value cmp;
                    if (mlir::isa<mlir::FloatType>(elem_t))
                        cmp = builder_.create<mlir::arith::CmpFOp>(
                            loc_, mlir::arith::CmpFPredicate::OEQ, l_val, r_val);
                    else
                        cmp = builder_.create<mlir::arith::CmpIOp>(
                            loc_, mlir::arith::CmpIPredicate::eq, l_val, r_val);
                    acc = !acc ? cmp
                               : builder_.create<mlir::arith::AndIOp>(loc_, acc, cmp).getResult();
                }
                if (acc) {
                    if (op == "==") return acc;
                    auto true_c = builder_.create<mlir::arith::ConstantIntOp>(loc_, 1LL, 1);
                    return builder_.create<mlir::arith::XOrIOp>(loc_, acc, true_c);
                }
            }
        }
    }

    // G144-5: tuple lexicographic ordering (`<` / `<=` / `>` / `>=`) on an
    // all-primitive tuple — emit per-element load + compare and fold right-to-
    // left (`lt_i || (eq_i && rest)`), mirroring the `==` fast-path above.
    // Without this the tuple lowers to a pointer and the generic path feeds the
    // slot pointer into arith.cmpi. `>`/`>=` are handled by swapping operands;
    // the seed is false for strict (`<`,`>`) and true for non-strict (`<=`,`>=`).
    if ((op == "<" || op == "<=" || op == ">" || op == ">=") &&
        lhs_ty && rhs_ty &&
        TypeRef(lhs_ty).kind() == LogosType::Kind::Tuple &&
        TypeRef(rhs_ty).kind() == LogosType::Kind::Tuple) {
        auto le = TypeRef(lhs_ty).tuple_elems();
        auto re = TypeRef(rhs_ty).tuple_elems();
        auto is_prim_ord = [this](TypeRef t) {
            if (!t) return false;
            using K = LogosType::Kind;
            switch (t.kind()) {
            case K::I8:  case K::I16: case K::I24: case K::I32:
            case K::I56: case K::I64: case K::I128:
            case K::U8:  case K::U16: case K::U24: case K::U32:
            case K::U56: case K::U64: case K::U128:
            case K::F32: case K::F64: case K::Bool: case K::Char:
            case K::Usize: case K::Isize:
            case K::IntLit: case K::FloatLit: return true;
            // A thin raw pointer orders by address (Rust's `Ord for *const T`); a wide
            // one (`*const [T]`, `*const S<dyn Tr>`) is its pair's address here, not ordered.
            case K::Ptr: return !fat_dst_(t);
            default: return false;
            }
        };
        bool all_prim = le.size() == re.size() && !le.empty();
        if (all_prim) for (auto e : le) if (!is_prim_ord(e)) { all_prim = false; break; }
        if (all_prim) {
            mlir::Type struct_ty = tuple_llvm_type(lhs_ty);
            bool swap = (op == ">" || op == ">=");
            bool strict = (op == "<" || op == ">");
            mlir::Value lp = swap ? rhs : lhs;   // "less-than" operand order
            mlir::Value rp = swap ? lhs : rhs;
            auto is_unsigned = [](LogosType::Kind k) {
                return LogosType::is_unsigned_repr_kind(k);
            };
            if (struct_ty) {
                // By-value tuple operand (call result) → spill before GEP;
                // see the `==` fast-path above.
                if (lp.getType() != ptr_type()) lp = spill_to_alloca(lp);
                if (rp.getType() != ptr_type()) rp = spill_to_alloca(rp);
                // Seed: all-equal ⇒ strict false / non-strict true.
                mlir::Value acc = builder_.create<mlir::arith::ConstantIntOp>(
                    loc_, strict ? 0LL : 1LL, 1);
                for (int i = (int)le.size() - 1; i >= 0; --i) {
                    auto elem_t = logos_to_mlir(le[i]);
                    if (!elem_t) { acc = nullptr; break; }
                    auto gep = [&](mlir::Value base) {
                        auto p = builder_.create<mlir::LLVM::GEPOp>(
                            loc_, ptr_type(), struct_ty, base,
                            llvm::ArrayRef<mlir::LLVM::GEPArg>{0, (int32_t)i});
                        return builder_.create<mlir::LLVM::LoadOp>(loc_, elem_t, p).getResult();
                    };
                    auto lv = gep(lp);
                    auto rv = gep(rp);
                    mlir::Value lt_i, eq_i;
                    if (mlir::isa<mlir::FloatType>(elem_t)) {
                        lt_i = builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::OLT, lv, rv);
                        eq_i = builder_.create<mlir::arith::CmpFOp>(loc_, mlir::arith::CmpFPredicate::OEQ, lv, rv);
                    } else if (mlir::isa<mlir::LLVM::LLVMPointerType>(elem_t)) {
                        lt_i = builder_.create<mlir::LLVM::ICmpOp>(loc_, mlir::LLVM::ICmpPredicate::ult, lv, rv);
                        eq_i = builder_.create<mlir::LLVM::ICmpOp>(loc_, mlir::LLVM::ICmpPredicate::eq, lv, rv);
                    } else {
                        auto pred = is_unsigned(TypeRef(le[i]).kind())
                            ? mlir::arith::CmpIPredicate::ult : mlir::arith::CmpIPredicate::slt;
                        lt_i = builder_.create<mlir::arith::CmpIOp>(loc_, pred, lv, rv);
                        eq_i = builder_.create<mlir::arith::CmpIOp>(loc_, mlir::arith::CmpIPredicate::eq, lv, rv);
                    }
                    // acc = lt_i || (eq_i && acc)
                    auto eq_and = builder_.create<mlir::arith::AndIOp>(loc_, eq_i, acc);
                    acc = builder_.create<mlir::arith::OrIOp>(loc_, lt_i, eq_and);
                }
                if (acc) return acc;
            }
        }
    }

    // For pointer comparisons, use llvm.icmp instead of arith.cmpi
    bool is_ptr_cmp = mlir::isa<mlir::LLVM::LLVMPointerType>(lhs.getType());
    // Rust-style auto-deref at `==` / `!=` for &T / &mut T when both
    // operands point at a primitive scalar. Closes the "ref-int" gap:
    // previously `&i32 == &i32` did pointer-equality (two refs to
    // distinct stack slots holding 1 returned false). Now matches the
    // PartialEq-for-&T blanket: dereference both sides first.
    if (is_ptr_cmp && (op == "==" || op == "!=")) {
        auto is_ref_to_prim = [](TypeRef t) -> TypeRef {
            if (!t) return TypeRef{};
            auto k = t.kind();
            if (k != LogosType::Kind::Ref && k != LogosType::Kind::MutRef)
                return TypeRef{};
            TypeRef pe = t.pointee();
            if (!pe) return TypeRef{};
            using K = LogosType::Kind;
            switch (pe.kind()) {
            case K::I8:  case K::I16: case K::I24: case K::I32: case K::I56:
            case K::I64: case K::I128:
            case K::U8:  case K::U16: case K::U24: case K::U32: case K::U56:
            case K::U64: case K::U128:
            case K::F32: case K::F64:
            case K::Bool:
            case K::IntLit: case K::FloatLit:
                return pe;
            default: return TypeRef{};
            }
        };
        TypeRef lhs_pe = is_ref_to_prim(lhs_ty);
        TypeRef rhs_pe = is_ref_to_prim(rhs_ty);
        if (lhs_pe && rhs_pe) {
            auto elem_t = logos_to_mlir(lhs_pe);
            if (elem_t) {
                lhs = builder_.create<mlir::LLVM::LoadOp>(loc_, elem_t, lhs);
                rhs = builder_.create<mlir::LLVM::LoadOp>(loc_, elem_t, rhs);
                is_ptr_cmp = false;
                // Override lhs_ty / rhs_ty pointee handling for
                // downstream signedness checks: not needed here since
                // CmpIPredicate::eq/ne are sign-agnostic.
            }
        }
    }
    if (op == "==") {
        if (is_ptr_cmp)
            return builder_.create<mlir::LLVM::ICmpOp>(
                loc_, mlir::LLVM::ICmpPredicate::eq, lhs, rhs);
        return builder_.create<mlir::arith::CmpIOp>(loc_, mlir::arith::CmpIPredicate::eq,  lhs, rhs);
    }
    if (op == "!=") {
        if (is_ptr_cmp)
            return builder_.create<mlir::LLVM::ICmpOp>(
                loc_, mlir::LLVM::ICmpPredicate::ne, lhs, rhs);
        return builder_.create<mlir::arith::CmpIOp>(loc_, mlir::arith::CmpIPredicate::ne,  lhs, rhs);
    }
    {
        // A raw / fn POINTER pair orders by UNSIGNED address (Rust `impl Ord for
        // *const T`). Gate = the LOGOS type and TYPE IDENTITY, never `is_ptr_cmp`
        // alone: that is the MLIR type, true for Ref/MutRef/TraitObject too, and
        // for `*mut` vs `*const`. PROBES.md 2026-09-17p-ordcmpland.
        using OK_ = LogosType::Kind;
        if (is_ptr_cmp && lhs_ty && rhs_ty && TypeRef(lhs_ty) == TypeRef(rhs_ty) &&
            (TypeRef(lhs_ty).kind() == OK_::Ptr ||
             LogosType::is_fn_value_kind(TypeRef(lhs_ty).kind())) &&
            (op == "<" || op == ">" || op == "<=" || op == ">=")) {
            auto p = op == "<"  ? mlir::LLVM::ICmpPredicate::ult
                   : op == ">"  ? mlir::LLVM::ICmpPredicate::ugt
                   : op == "<=" ? mlir::LLVM::ICmpPredicate::ule
                                : mlir::LLVM::ICmpPredicate::uge;
            return builder_.create<mlir::LLVM::ICmpOp>(loc_, p, lhs, rhs);
        }
        bool is_unsigned_cmp = lhs_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(lhs_ty).kind());
        if (op == "<")  return builder_.create<mlir::arith::CmpIOp>(loc_,
            is_unsigned_cmp ? mlir::arith::CmpIPredicate::ult : mlir::arith::CmpIPredicate::slt, lhs, rhs);
        if (op == ">")  return builder_.create<mlir::arith::CmpIOp>(loc_,
            is_unsigned_cmp ? mlir::arith::CmpIPredicate::ugt : mlir::arith::CmpIPredicate::sgt, lhs, rhs);
        if (op == "<=") return builder_.create<mlir::arith::CmpIOp>(loc_,
            is_unsigned_cmp ? mlir::arith::CmpIPredicate::ule : mlir::arith::CmpIPredicate::sle, lhs, rhs);
        if (op == ">=") return builder_.create<mlir::arith::CmpIOp>(loc_,
            is_unsigned_cmp ? mlir::arith::CmpIPredicate::uge : mlir::arith::CmpIPredicate::sge, lhs, rhs);
    }
    bug_printf("unknown op '%s'", op.c_str());
    return nullptr;
}

// Branch to a trap when `cond` (i1) holds; code continues in the
// fall-through block. The integer overflow checks' one shape.
void MLIRGenImpl::trap_if_(mlir::Value cond) {
    auto* parent_region = builder_.getInsertionBlock()->getParent();
    auto* trap_block = new mlir::Block();
    auto* cont_block = new mlir::Block();
    parent_region->getBlocks().push_back(trap_block);
    parent_region->getBlocks().push_back(cont_block);
    builder_.create<mlir::cf::CondBranchOp>(loc_, cond, trap_block, cont_block);
    builder_.setInsertionPointToStart(trap_block);
    builder_.create<mlir::LLVM::Trap>(loc_);
    builder_.create<mlir::LLVM::UnreachableOp>(loc_);
    builder_.setInsertionPointToStart(cont_block);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EUnaryView v, TypeRef) {
    if (!v.operand()) return nullptr;
    auto val = gen_expr(v.operand());
    if (!val) return nullptr;
    auto op = v.op();
    if (op == "-") {
        if (mlir::isa<mlir::FloatType>(val.getType()))
            return builder_.create<mlir::arith::NegFOp>(loc_, val);
        auto int_ty = mlir::cast<mlir::IntegerType>(val.getType());
        auto zero = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, int_ty.getWidth());
        // `-x` on the minimum overflows, as `0 - x` does: the same check
        // (rustc "attempt to negate with overflow"; `wrapping_neg` wraps).
        if (overflow_checks_) {
            mlir::Type result_struct = mlir::LLVM::LLVMStructType::getLiteral(
                builder_.getContext(), {int_ty, builder_.getI1Type()});
            auto intr = builder_.create<mlir::LLVM::SSubWithOverflowOp>(loc_, result_struct, zero, val);
            mlir::Value result_v = builder_.create<mlir::LLVM::ExtractValueOp>(
                loc_, intr.getResult(), llvm::ArrayRef<int64_t>{0});
            trap_if_(builder_.create<mlir::LLVM::ExtractValueOp>(
                loc_, intr.getResult(), llvm::ArrayRef<int64_t>{1}));
            return result_v;
        }
        return builder_.create<mlir::arith::SubIOp>(loc_, zero, val);
    }
    if (op == "!") {
        auto itype = mlir::dyn_cast<mlir::IntegerType>(val.getType());
        if (!itype) {
            bug_printf("unary '!' on non-integer type");
            return nullptr;
        }
        unsigned width = itype.getWidth();
        if (width == 1) {
            // bool: logical NOT via XOR with 1
            auto one = builder_.create<mlir::arith::ConstantIntOp>(loc_, 1, 1);
            return builder_.create<mlir::arith::XOrIOp>(loc_, val, one);
        } else {
            // integer: bitwise NOT via XOR with all-ones. The mask is an APInt
            // of the full width: `ConstantIntOp(-1, 128)` zero-extends the
            // int64 -1 and a 128-bit `!x` flipped only its low 64 bits.
            auto itype_all = builder_.getIntegerType(width);
            auto allones = builder_.create<mlir::arith::ConstantOp>(
                loc_, itype_all, builder_.getIntegerAttr(itype_all, llvm::APInt::getAllOnes(width)));
            return builder_.create<mlir::arith::XOrIOp>(loc_, val, allones);
        }
    }
    bug_printf("unknown unary op '%.*s'",
                 int(op.size()), op.data());
    return nullptr;
}

// ---------------------------------------------------------------------------
// AddrOf / Deref
// ---------------------------------------------------------------------------

mlir::Type MLIRGenImpl::place_slot_type(TypeRef t) {
    // A NULL TYPE IS A DECLINE, NOT A GUESS EITHER. This used to answer i32 —
    // a FOUR-byte place slot for a type the caller could not name, which is
    // smaller than every fat repr and smaller than most scalars, so an array
    // stride, a GEP or (since #80) a deferred-`let` slot built from it is
    // wrong in the direction that overwrites the neighbour. Every caller
    // (`gen_assign`'s subscript/GEP arms, the Vec/array stride sites,
    // `declare_local_place`) is asking about a type the front end DID resolve;
    // a null here means the TypeRef never arrived, which is a malfunction of
    // the caller. Reported on the `bug` channel ⇒ COMPILE FAILED, so the
    // green corpus and the green stdlib+examples build are themselves the
    // measurement that this arm is not reached (no instrument to go stale: it
    // is the same sink `logos_00_mlir_gen_bug_ledger` re-measures). The i32 is
    // kept only so the rest of the statement lowers far enough to report.
    // EXECUTED by `fail/mlirgen_place_slot_null_decline` (the
    // `__slotnull_canary*` injection in declare_local_place) — an unreachable
    // report is a green nobody ran, which is what this whole round is about.
    // ⚠ It DID fire once on correct code, and that was a SPECULATIVE ask, not
    // a defect: gen_lvalue_addr's IndexRead case computed the element stride
    // before dispatching on the receiver kind, and `TypeRef(Ptr/Ref).elem()`
    // is null. Made lazy there; see the note at that site.
    if (!t) {
        bug("place_slot_type: asked for the place slot of a NULL type — the "
            "element stride / GEP / deferred-let slot would silently become "
            "4 bytes");
        return builder_.getI32Type();
    }
    auto k = TypeRef(t).kind();
    if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct) {
        auto sit = struct_types_.find(mlir_struct_key(t));
        // `slot_decline_canary_` is the fault injection that makes the arm
        // below EXECUTABLE — see declare_local_place. Without it the miss is
        // reachable only by perturbing this line, and a report no fixture ever
        // runs is a green nobody executed.
        if (!slot_decline_canary_ && sit != struct_types_.end())
            return sit->second.llvm_type;
        // A MISS IS A DECLINE, NOT A GUESS. Falling through here answered
        // `logos_to_mlir(Struct)` = the 8-byte HANDLE `ptr` (or i32 when even
        // that declines) — a PLACE type for a struct of any size. Every
        // consumer of this function then guesses with it: the array/Vec element
        // STRIDE (adjacent elements overlap), the GEP into an aggregate, and
        // — since #80 — the deferred-`let` slot, which also registers
        // `var_struct_`, so a later `v = <struct>` memcpy's the struct's real
        // footprint into 8 bytes and reads GEP through a slot that holds a
        // pointer. The miss is the open bare-name class (#58/#60/#61): the key
        // here is pkg-qualified, `register_struct`'s bare alias is
        // first-registered-wins, and a struct never registered in this module
        // has neither. It reports a state no program in the tree reaches today
        // — and it needs no separate fire counter to say so, because the sink
        // FAILS THE COMPILE: the green stdlib+examples build and the green
        // fixture corpus could not be hiding a miss. The day one arrives it
        // must be a named compile failure and not silent 8 bytes.
        // ⚠ AND SO THE ARM IS EXECUTED BY A FIXTURE, not left as a green
        // nobody ran: `fail/mlirgen_place_slot_decline` fires it through the
        // `__slotmiss_canary*` injection in declare_local_place.
        bug("place_slot_type: no registered LLVM aggregate for struct '{}' "
            "(bare '{}') — the place slot / element stride would silently "
            "become the 8-byte handle type", mlir_struct_key(t),
            concrete_struct_name(t));
        return ptr_type();
    }
    if (tuple_like_(t)) {
        if (auto tt = tuple_llvm_type(t)) return tt;
    }
    // Enum value-repr: a TAGGED enum element occupies its full inline
    // {disc,payload} footprint as a place slot (NOT a collapsed ptr) — so
    // `arr[i]` of `[Enum; N]` strides by the real enum size.
    if (k == LogosType::Kind::Enum) {
        if (auto* te = resolve_tagged_enum(std::string(TypeRef(t).enum_name()), t);
            te && te->llvm_type)
            return te->llvm_type;
    }
    // Fat-pointer elements are stored INLINE by value (mirrors the struct-field
    // convention): a bare `&dyn`/`*dyn`/`dyn` (TraitObject) slot is the 16-byte
    // {data,vtable} pair, a slice the 16-byte {ptr,len}, a custom-DST ref (`&Wrap<[u8]>`) the 16-byte {ptr,len}.
    // logos_to_mlir collapses all of these to an 8-byte `ptr` (the by-pointer
    // value ABI), so as an array/Vec ELEMENT stride that would be half the real
    // footprint — adjacent elements would overlap. RefRepr (Phase 1): the slot
    // type IS the storage type of the reference's repr — a thin ptr stays 8B,
    // every fat kind is its 16B pair. (A self_describing DST is a thin Ptr here,
    // not a DstRef, so it correctly takes the 8B path.) This also fixes a latent
    // gap: a bare DstRef element previously fell through to the 8B ptr below.
    if (auto rk = ref_repr_of(t); rk != RefReprKind::NotARef)
        return repr_storage_type(rk);
    // `()` is zero-sized (Rust): its slot is the empty struct, so `p[i]` / a
    // stride over it advance 0 bytes and a load of it reads none.
    if (k == LogosType::Kind::Void)
        return mlir::LLVM::LLVMStructType::getLiteral(builder_.getContext(), {});
    auto m = logos_to_mlir(t);
    return m ? m : builder_.getI32Type();
}

// G163-2: recursively compute the address of an lvalue place expression.
// ── A PLACE SCRUTINEE MUST BE ADDRESSED, NOT COPIED ─────────────────────────
// Every aggregate pattern door GEPs from a base POINTER. When the scrutinee is
// an aggregate-typed PLACE reached by projection (`s.arr`, `t.0`), gen_expr
// hands back the aggregate VALUE, and a GEP on a value fails the LLVM verifier
// — which is the user-visible refusal of a legal program (soundness queue row
// match_array_field_place_verifier_error_refused).
//
// ⚠ SPILLING THAT VALUE TO A FRESH ALLOCA IS NOT THE FIX. It compiles, but it
// binds a COPY: a `ref mut` element binder then writes into the copy and the
// write to the original place is LOST — no verifier error, no exit-code change.
// That is what the match-AS-EXPRESSION door shipped before this change (hand
// program c02: rustc prints src=99, logosc printed src=2, exit 0 either way).
// Spec pat.refbind.binds-place-reference: a `ref`/`ref mut` binder binds the
// ADDRESS of the matched place, without copying.
//
// So: ask the place for its address, and spill only a genuine rvalue — which
// has no place to address, and for which a fresh slot is the correct answer.
// Only a pure place CHAIN is asked, because gen_lvalue_addr re-walks the
// receiver and a call/index receiver would be evaluated a second time.
bool MLIRGenImpl::is_place_chain(lir_view::ExprRef e) {
    namespace ec = lir_schema::expr;
    if (!e) return false;
    switch (place_kind_(e)) {
    case ec::Code::VarRef:     return true;
    case ec::Code::FieldRead:  return is_place_chain(lir_view::EFieldReadView{e}.receiver());
    case ec::Code::TupleIndex: return is_place_chain(lir_view::ETupleIndexView{e}.receiver());
    case ec::Code::Deref:      return is_place_chain(lir_view::EDerefView{e}.operand());
    default:                   return false;
    }
}

mlir::Value MLIRGenImpl::aggregate_scrut_base(lir_view::ExprRef e, mlir::Value v) {
    if (!v) return v;
    if (v.getType() == ptr_type()) return v;      // already a base pointer
    if (is_place_chain(e)) {
        if (auto a = gen_lvalue_addr(e))
            if (a.getType() == ptr_type()) return a;
    }
    auto a = create_entry_alloca(v.getType());    // genuine rvalue: own slot
    builder_.create<mlir::LLVM::StoreOp>(loc_, v, a);
    return a;
}

mlir::Value MLIRGenImpl::gen_lvalue_addr_named(const std::string& vn) {
        // A name with no slot is not a place with storage — a `const`, or a
        // binding of a zero-size type. Callers probe and fall back to the value;
        // a consumer that needed a real value is reported by gen_expr's witness.
        if (!scope_.count(vn)) return {};
        // Local pointer var (*mut/*const): scope_ holds an alloca(ptr) — the
        // place lives at the loaded pointer, so load it.
        auto lpit = var_local_ptrs_.find(vn);
        if (lpit != var_local_ptrs_.end()) {
            auto slot = get_subscript_ptr(vn);
            return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), slot);
        }
        // Reference-typed LOCAL: scope_ entry is an alloca HOLDING the pointer
        // (like the raw-pointer local above) — load it, else every place built
        // here GEPs into the binding's own slot and the store is lost. Only the
        // minting site knows; it says so in ref_slot_vars_.
        // Rule expr.place.ref-local-slot-load.
        if (ref_slot_vars_.count(vn)) {
            auto slot = get_subscript_ptr(vn);
            return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), slot);
        }
        // Aggregate / scalar local or ref/ptr param: scope_ entry is the
        // storage address (arrays/structs/tuples) or the pointer value
        // (ref/ptr params) — either way it is the address to GEP from.
        return get_subscript_ptr(vn);
}

// The element `p[i]` strides by when `p` points at `pe`: a `*[T; N]` / `&[T; N]`
// receiver indexes the array's ELEMENT, unless the index itself is typed as the
// whole pointee — `p[i]` with `p: *mut T` in a generic body, T := [T2; N] after
// mono, is pointer indexing and strides by the array.
TypeRef MLIRGenImpl::ptr_index_elem_(TypeRef pe, TypeRef result) {
    if (!pe || TypeRef(pe).kind() != LogosType::Kind::Array || !TypeRef(pe).elem()) return pe;
    if (result && TypeRef(result).kind() == LogosType::Kind::Array &&
        TypeRef(result).arr_size() == TypeRef(pe).arr_size() &&
        TypeRef(TypeRef(pe).elem()).kind() != LogosType::Kind::Array)
        return pe;
    return TypeRef(pe).elem();
}
mlir::Value MLIRGenImpl::gen_lvalue_addr(lir_view::ExprRef e) {
    namespace ec = lir_schema::expr;
    if (!e) return nullptr;
    // A VarRef, or an env projection naming a capture (ADR 0029 S3.2 bridge).
    if (auto vn = var_name_of_(e)) return gen_lvalue_addr_named(*vn);
    switch (e.kind()) {
    case ec::Code::Deref: {
        // `*op` — the pointer operand IS the place address; for a built-in
        // `*b` over a `Box<T>` it is the heap pointer the box holds.
        auto op = lir_view::EDerefView{e}.operand();
        if (!op) return nullptr;
        if (is_box(op.type(pool_impl()))) {
            auto box_v = is_place_chain(op) ? gen_lvalue_addr(op) : gen_expr(op);
            return box_v ? box_heap_ptr(box_v, op.type(pool_impl())) : mlir::Value{};
        }
        return gen_expr(op);
    }
    case ec::Code::FieldRead: {
        lir_view::EFieldReadView frv{e};
        if (!frv.receiver()) return nullptr;
        auto [struct_ptr, sname] = gen_recv_struct(frv.receiver());
        if (!struct_ptr || sname.empty()) return nullptr;
        auto sit = struct_types_.find(sname);
        if (sit == struct_types_.end()) return nullptr;
        return gep_field(struct_ptr, sit->second, std::string(frv.field()));
    }
    case ec::Code::TupleIndex: {
        lir_view::ETupleIndexView tv{e};
        if (!tv.receiver()) return nullptr;
        TypeRef recv_t = tv.receiver().type(pool_impl());
        bool through_ref = false;
        if (recv_t && TypeRef(recv_t).pointee() &&
            TypeRef(recv_t).pointee().kind() == LogosType::Kind::Tuple &&
            (TypeRef(recv_t).kind() == LogosType::Kind::Ref ||
             TypeRef(recv_t).kind() == LogosType::Kind::MutRef ||
             TypeRef(recv_t).kind() == LogosType::Kind::Ptr)) {
            recv_t = TypeRef(recv_t).pointee();
            through_ref = true;
        }
        // Tuple base address: for a Deref receiver, or one whose TYPE is a
        // reference / pointer, it is the pointer VALUE — the place address of a
        // `h.r` field holding `&(i64, i64)` is the field's slot, not the tuple.
        // Otherwise the receiver's own place address.
        mlir::Value tup_ptr = (tv.receiver().kind() == ec::Code::Deref || through_ref)
            ? gen_expr(tv.receiver())
            : gen_lvalue_addr(tv.receiver());
        if (!tup_ptr) tup_ptr = gen_expr(tv.receiver());
        auto stype = tuple_llvm_type(recv_t);
        if (!tup_ptr || !stype) return nullptr;
        // A call returning a tuple BY VALUE (`mk().0[0]`) is an SSA aggregate,
        // not an address: spill it, as the tuple-index read does.
        if (tup_ptr.getType() != ptr_type()) tup_ptr = spill_to_alloca(tup_ptr);
        llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(tv.index())};
        return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, tup_ptr, idx);
    }
    case ec::Code::SliceIndex: {
        // Slice element address `s[i]` — the place-write / `&mut s[i]` counterpart
        // of gen_expr_kind(ESliceIndexView). Computes the SAME element pointer the
        // read does (load data ptr from the fat descriptor's field 0, GEP by index
        // with the element stride) and returns it WITHOUT the final load — so reads
        // and writes address the identical slot (consistency by construction).
        lir_view::ESliceIndexView sv{e};
        if (!sv.slice() || !sv.index()) return nullptr;
        TypeRef index_ty = sv.index().type(pool_impl());
        auto slice = gen_expr(sv.slice());
        auto index = gen_expr(sv.index());
        if (!slice || !index) return nullptr;
        index_bounds_check(index, index_ty, slice_len_of_pair(slice));
        TypeRef elem_tr = e.type(pool_impl());
        auto stype = slice_llvm_type();
        llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
        auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, slice, pi);
        auto data_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), pp);
        bool idx_unsigned = index_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(index_ty).kind());
        mlir::Value gep_idx = (idx_unsigned && index.getType() != builder_.getI64Type())
            ? builder_.create<mlir::arith::ExtUIOp>(loc_, builder_.getI64Type(), index).getResult()
            : index;
        // Stride MUST match gen_expr_kind(ESliceIndexView) exactly: the concrete
        // aggregate LLVM type for inline-laid-out Struct/ZonedStruct elements,
        // else the element representation `logos_to_mlir(elem)` (ptr-sized for
        // tuples/dyn — the by-pointer ABI). Using a different stride here than the
        // read uses would make `&mut s[i]` / `s[i]=v` address a different slot.
        mlir::Type stride = place_slot_type(elem_tr);
        if (!stride) stride = builder_.getI32Type();
        llvm::SmallVector<mlir::LLVM::GEPArg> di{gep_idx};
        return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stride, data_ptr, di);
    }
    case ec::Code::IndexRead: {
        lir_view::EIndexReadView irv{e};
        auto recv     = irv.receiver();
        if (!irv.index()) return nullptr;
        TypeRef recv_t = recv.type(pool_impl());
        // A raw-pointer VALUE that is not a place (`m(q)[i]`, a call's
        // `*mut T`): the pointer itself is the base. Falling back to the
        // value-copy handler made `&mut m(q)[i]` borrow a COPY of the element.
        // A `&` / `&mut` to an array returned by a call (`pick(&mut a)[i]`) is the
        // same: the reference VALUE is the array's address — the value-copy
        // fallback indexed a spilled copy, and `pick(&mut a)[2] += 5` was lost.
        const bool ref_to_array_value_ =
            recv_t && (TypeRef(recv_t).kind() == LogosType::Kind::Ref ||
                       TypeRef(recv_t).kind() == LogosType::Kind::MutRef) &&
            TypeRef(recv_t).pointee() && TypeRef(TypeRef(recv_t).pointee()).kind() == LogosType::Kind::Array;
        if (recv && !var_name_of_(recv) && recv.kind() != ec::Code::FieldRead &&
            recv_t && (TypeRef(recv_t).kind() == LogosType::Kind::Ptr || ref_to_array_value_) &&
            TypeRef(recv_t).pointee()) {
            mlir::Value pbase = gen_expr(recv);
            if (!pbase) return nullptr;
            TypeRef et = ptr_index_elem_(TypeRef(recv_t).pointee(), e.type(pool_impl()));
            mlir::Type pstride = place_slot_type(et);
            if (!pstride) pstride = builder_.getI32Type();
            auto pidx = gen_expr(irv.index());
            if (!pidx) return nullptr;
            TypeRef pit = irv.index().type(pool_impl());
            // `&[mut] [T; N]` value: N bounds the index (array_len_of_type peels
            // the reference, not a raw pointer, which stays unchecked).
            index_bounds_check(pidx, pit, array_len_of_type(recv_t));
            if (pit && LogosType::is_unsigned_repr_kind(pit.kind()) && pidx.getType() != builder_.getI64Type())
                pidx = builder_.create<mlir::arith::ExtUIOp>(loc_, builder_.getI64Type(), pidx);
            llvm::SmallVector<mlir::LLVM::GEPArg> pgi{pidx};
            return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), pstride, pbase, pgi);
        }
        mlir::Value base = gen_lvalue_addr(recv);
        if (!base) return nullptr;
        // Element stride = the receiver's element type's slot type. ASKED
        // LAZILY, per receiver kind. It used to be computed here, once, before
        // the dispatch — and `TypeRef(Ptr/Ref).elem()` is NULL, so on the two
        // pointer-receiver arms below (which then compute their own stride from
        // the POINTEE) this asked `place_slot_type(null)` and threw the answer
        // away. Harmless while that answer was a silent i32 guess; now that a
        // null type is a reported decline (see place_slot_type), a speculative
        // ask is a false report. Every arm that uses `stride` sets it.
        TypeRef elem_t = recv_t ? TypeRef(recv_t).elem() : TypeRef(nullptr);
        mlir::Type stride;
        auto rk = recv_t ? TypeRef(recv_t).kind() : LogosType::Kind::Error;
        // Slice receiver (`&[T]`, `*const [T]`, `[T]`): `base` is the fat {ptr,len}
        // descriptor — load data ptr. A raw one is unchecked.
        mlir::Value blen;
        if (TypeRef sp = is_len_pointee(recv_t) ? TypeRef(recv_t) : slice_pointee_of(recv_t)) {
            if (rk != LogosType::Kind::Ptr) blen = slice_len_of_pair(base);
            stride = place_slot_type(seq_elem_of(sp));
            auto stype = slice_llvm_type();
            llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
            auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, base, pi);
            base = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), pp);
        } else if (rk == LogosType::Kind::Array) {
            // base is the array storage; stride is the element slot.
            blen = array_len_of_type(recv_t, base);
            stride = place_slot_type(elem_t);
        } else if (bool(var_name_of_(recv)) &&
                   (rk == LogosType::Kind::Ptr || rk == LogosType::Kind::MutRef ||
                    rk == LogosType::Kind::Ref) && TypeRef(recv_t).pointee()) {
            // Bare pointer/ref VARIABLE indexed (`p[i]`, p: *mut T / &mut [T;N]):
            // gen_lvalue_addr(VarRef) already yielded the pointer VALUE. Index it
            // by the element representation — SAME base+stride as the by-value read
            // path gen_expr_kind(EIndexReadView)'s VarRef Ptr/Ref cases (so `&p[i]`
            // and `p[i]` address the identical slot).
            // `*mut [T;N]` / `&mut [T;N]`: pointee is the array → index its element.
            TypeRef et = ptr_index_elem_(TypeRef(recv_t).pointee(), e.type(pool_impl()));
            stride = place_slot_type(et);
            if (!stride) stride = builder_.getI32Type();
            blen = array_len_of_type(recv_t);   // `&[mut] [T; N]` only; null for a raw pointer
        } else if (recv.kind() == ec::Code::FieldRead &&
                   (rk == LogosType::Kind::Ptr || rk == LogosType::Kind::MutRef ||
                    rk == LogosType::Kind::Ref) && TypeRef(recv_t).pointee() &&
                   (fat_pair_value_(TypeRef(recv_t).pointee()) ||
                    tuple_like_(TypeRef(recv_t).pointee()))) {
            // Pointer FIELD of fat or aggregate elements indexed (`self.ptr[i]`,
            // ptr: *mut T, T = a fat pair: &dyn/slice/custom-DST ref; a tuple; a closure). gen_lvalue_addr
            // gave the field's ADDRESS (slot holding the buffer ptr); LOAD it to
            // get the buffer base, then stride by the element's slot (a fat pair's
            // 16 bytes, a tuple's or closure's own size). The
            // legacy EAddrOfTemp handler used an 8-byte (logos_to_mlir) stride
            // here → adjacent fat elements overlapped (Vec<&dyn> push corruption).
            base = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), base);
            stride = place_slot_type(TypeRef(recv_t).pointee());
            if (!stride) stride = builder_.getI32Type();
        } else {
            // Other receiver shapes (e.g. a `*S` pointer FIELD index `s.ptr[i]`)
            // are handled by the EAddrOfTemp legacy handler — leave them.
            return nullptr;
        }
        auto idx = gen_expr(irv.index());
        if (!idx) return nullptr;
        TypeRef it = irv.index().type(pool_impl());
        index_bounds_check(idx, it, blen);
        bool uns = it && LogosType::is_unsigned_repr_kind(it.kind());
        if (uns && idx.getType() != builder_.getI64Type())
            idx = builder_.create<mlir::arith::ExtUIOp>(loc_, builder_.getI64Type(), idx);
        llvm::SmallVector<mlir::LLVM::GEPArg> gi{idx};
        return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stride, base, gi);
    }
    default:
        return nullptr;
    }
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EAddrOfView v, TypeRef addr_t) {
    // Address-of: return the alloca pointer directly.
    std::string var_name{v.var_name()};
    auto it = scope_.find(var_name);
    if (it == scope_.end()) {
        // B98.2: module-level const — materialize a temporary stack slot
        // and store the const value, then return the slot address.
        auto* cv = resolve_const_(var_name);
        if (cv) {
            auto val = gen_expr(cv->value());
            if (!val) {
                bug_printf("& const '%s' eval failed", var_name.c_str());
                return nullptr;
            }
            auto alloca = create_entry_alloca(val.getType());
            builder_.create<mlir::LLVM::StoreOp>(loc_, val, alloca);
            return alloca;
        }
        // `&u` of a unit-typed binding: `()` is zero-sized, so its `let` /
        // parameter bound no slot (the VarRef arm's same predicate); any valid
        // address will do, as for the `&()` of a unit expression.
        if (addr_t && addr_t.pointee() && addr_t.pointee().kind() == LogosType::Kind::Void)
            return create_entry_alloca(builder_.getI8Type());
        bug_printf("& undefined '%s'", var_name.c_str());
        return nullptr;
    }
    // Parameter whose SSA arg holds a VALUE — `&p` is the address of the param's
    // own storage, so spill the arg to an entry alloca and return that. ONE rule
    // for both shapes: the arg is a value iff its MLIR type is not `ptr` (scalar /
    // by-value fat — checked live here) OR the param is pointer-family (the arg
    // IS a pointer; ptr_family_param_). Replaces the former scalar / Ref / raw-
    // pointer special cases: a raw `*mut T` param used to fall through to
    // returning the pointer VALUE (`fn f(p:*mut T){ &p }` → garbage `*mut *mut T`
    // → segfault); a struct param (arg = object address) is neither non-ptr nor
    // pointer-family, so it returns the arg unchanged.
    if (it->second && (it->second.getType() != ptr_type() ||
                       ptr_family_param_.count(var_name))) {
        auto alloca = create_entry_alloca(it->second.getType());
        builder_.create<mlir::LLVM::StoreOp>(loc_, it->second, alloca);
        // Ref/MutRef: REBIND so reads and further `&p` share one slot —
        // write-through for `&&mut T` chains (closes B3-bg-03 / Sprint 6). Other
        // value args use address-of-a-copy (scope_ untouched).
        if (ref_param_names_.count(var_name)) {
            it->second = alloca;
            ref_param_names_.erase(var_name);
            ptr_family_param_.erase(var_name);
            // From here the binding is a SLOT holding the pointer, exactly like a
            // reference-typed `let` local: every later read must LOAD it (a cast
            // `x as *const D` after `&x` read the slot address itself).
            let_vars_.insert(var_name);
            var_elem_types_[var_name] = ptr_type();
            ref_slot_vars_.insert(var_name);
        }
        return alloca;
    }
    // `&r` over a reference binding that holds its VALUE (no slot): the address of a copy. PROBES.md 2026-09-15d-argrefland.
    if (it->second && addr_t && TypeRef(addr_t).pointee()) {
        TypeRef bt = TypeRef(addr_t).pointee();
        const bool thin_ref_binding =
            (bt.kind() == LogosType::Kind::Ref || bt.kind() == LogosType::Kind::MutRef) &&
            ref_repr_of(bt) == RefReprKind::ThinPtr;
        const bool has_slot = ref_slot_vars_.count(var_name) || var_local_ptrs_.count(var_name);
        // A reference to a fat value (`&&dyn Tr` from a `let`, a pattern, a `for`) binds its pointer too.
        const bool holds_value = var_struct_.count(var_name) || ref_param_names_.count(var_name) ||
                                 mlir::isa<mlir::BlockArgument>(it->second) ||
                                 (bt.pointee() && dyn_pointee_of(bt.pointee()));
        if (thin_ref_binding && !has_slot && holds_value && it->second.getType() == ptr_type()) {
            auto spill = create_entry_alloca(ptr_type());
            builder_.create<mlir::LLVM::StoreOp>(loc_, it->second, spill);
            return spill;
        }
    }
    // Enum value-repr: `&o` for an enum local is ONE level — the inline
    // storage address itself (like `&Struct`). scope_ already holds that
    // address, so hand it back directly.
    if (it->second && var_tagged_enum_.count(var_name))
        return it->second;
    return it->second;
}

// ── #92 CONST PROMOTION — the EMITTER half ─────────────────────────────────
//
// The tail of gen_expr_kind(EAddrOfTempView) is `create_entry_alloca` + store:
// `&0i64` and `&[1i64,2i64]` take the address of a FRAME SLOT. That is what
// makes `fn f() -> &i64 { return &0i64; }` a real dangle rather than merely a
// refused one, so relaxing the borrow checker alone would have shipped a
// permissive defect with a runtime witness. Promotion is therefore a pair:
// borrow_check stops refusing exactly the shapes this function can put in
// read-only static storage (const_promote::is_const_value is the SHARED
// predicate — see include/logos/compiler/const_promote.hpp).
//
// The empty array is emitted as a one-byte aligned global rather than a
// zero-length one: `&[]`'s data pointer is never dereferenced (its len is 0),
// and a nonnull aligned address is what Rust's empty slice carries too.
mlir::Value MLIRGenImpl::gen_promoted_const(lir_view::ExprRef e, TypeRef t) {
    namespace ec = lir_schema::expr;
    if (!e) return nullptr;
    auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    if (!parent_mod) return nullptr;
    std::string gname = "__logos_promoted." + std::to_string(promoted_const_counter_++);
    mlir::Type    gty;
    mlir::Attribute init;
    uint64_t align = 8;

    // An AGGREGATE of constants — a struct / tuple literal, or an array whose
    // elements are not all scalars: its value is built in the global's
    // initializer region, at the same LLVM type the frame temporary would have.
    bool flat = e.kind() != ec::Code::StructLit && e.kind() != ec::Code::TupleLit &&
                e.kind() != ec::Code::LitStr && e.kind() != ec::Code::AddrOfTemp &&
                e.kind() != ec::Code::SliceLit && e.kind() != ec::Code::Cast &&
                e.kind() != ec::Code::EnumLit && e.kind() != ec::Code::EnumLitData &&
                e.kind() != ec::Code::ClosureBox && e.kind() != ec::Code::Call;
    if (e.kind() == ec::Code::ArrLit)
        lir_view::EArrLitView{e}.each_elem([&](lir_view::ExprRef el) {
            if (el.kind() != ec::Code::LitInt && el.kind() != ec::Code::LitFloat &&
                el.kind() != ec::Code::LitBool) flat = false;
        });
    if (!flat) {
        gty = promoted_llvm_type_(e, t);
        if (!gty) return nullptr;
        align = std::max<uint64_t>(align, mlir_abi_align(gty));
        auto save_pt = builder_.saveInsertionPoint();
        builder_.setInsertionPointToStart(parent_mod.getBody());
        auto g = builder_.create<mlir::LLVM::GlobalOp>(
            loc_, gty, /*isConstant=*/true, mlir::LLVM::Linkage::Internal,
            gname, mlir::Attribute{}, align);
        mlir::Block* blk = new mlir::Block();
        g.getInitializerRegion().push_back(blk);
        builder_.setInsertionPointToStart(blk);
        mlir::Value val = build_promoted_value_(e, t, gty);
        if (!val) {
            builder_.restoreInsertionPoint(save_pt);
            g.erase();
            return nullptr;
        }
        if (val.getType() != gty) g.setGlobalType(val.getType());   // a byte-image struct (promoted_packed_)
        builder_.create<mlir::LLVM::ReturnOp>(loc_, val);
        builder_.restoreInsertionPoint(save_pt);
        return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), gname);
    }

    if (e.kind() == ec::Code::ArrLit) {
        std::vector<lir_view::ExprRef> elems;
        lir_view::EArrLitView{e}.each_elem(
            [&](lir_view::ExprRef el) { elems.push_back(el); });
        if (elems.empty()) {
            auto i8 = builder_.getIntegerType(8);
            gty  = mlir::LLVM::LLVMArrayType::get(i8, 1);
            init = builder_.getStringAttr(llvm::StringRef("\0", 1));
        } else {
            TypeRef et = t ? TypeRef(t).elem() : TypeRef(nullptr);
            auto elem_ty = et ? logos_to_mlir(et) : mlir::Type{};
            if (!elem_ty) return nullptr;
            auto shaped = mlir::RankedTensorType::get(
                {(int64_t)elems.size()}, elem_ty);
            if (auto ity = mlir::dyn_cast<mlir::IntegerType>(elem_ty)) {
                llvm::SmallVector<llvm::APInt> vals;
                for (auto el : elems) vals.push_back(promoted_int_(el, ity.getWidth()));
                init = mlir::DenseElementsAttr::get(shaped, vals);
            } else if (auto fty = mlir::dyn_cast<mlir::FloatType>(elem_ty)) {
                llvm::SmallVector<llvm::APFloat> vals;
                for (auto el : elems) {
                    if (el.kind() != ec::Code::LitFloat) return nullptr;
                    double d = lir_view::ELitFloatView{el}.value();
                    llvm::APFloat f(d);
                    bool lost = false;
                    f.convert(fty.getFloatSemantics(),
                              llvm::APFloat::rmNearestTiesToEven, &lost);
                    vals.push_back(f);
                }
                init = mlir::DenseElementsAttr::get(shaped, vals);
            } else {
                return nullptr;
            }
            gty = mlir::LLVM::LLVMArrayType::get(elem_ty, elems.size());
        }
    } else {
        auto sty = t ? logos_to_mlir(t) : mlir::Type{};
        if (!sty) return nullptr;
        if (auto ity = mlir::dyn_cast<mlir::IntegerType>(sty)) {
            init = builder_.getIntegerAttr(ity, promoted_int_(e, ity.getWidth()));
        } else if (auto fty = mlir::dyn_cast<mlir::FloatType>(sty)) {
            if (e.kind() != ec::Code::LitFloat) return nullptr;
            init = builder_.getFloatAttr(fty, lir_view::ELitFloatView{e}.value());
        } else {
            return nullptr;
        }
        gty = sty;
    }

    auto save_pt = builder_.saveInsertionPoint();
    builder_.setInsertionPointToStart(parent_mod.getBody());
    builder_.create<mlir::LLVM::GlobalOp>(
        loc_, gty, /*isConstant=*/true, mlir::LLVM::Linkage::Internal,
        gname, init, align);
    builder_.restoreInsertionPoint(save_pt);
    return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), gname);
}

// An integer / bool literal at `width` bits — a 128-bit one from BOTH halves
// (low = value, high = value_hi), as the ordinary literal emitter builds it.
llvm::APInt MLIRGenImpl::promoted_int_(lir_view::ExprRef e, unsigned width) {
    if (e.kind() == lir_schema::expr::Code::LitBool)
        return llvm::APInt(width, lir_view::ELitBoolView{e}.value() ? 1 : 0);
    lir_view::ELitIntView v{e};
    if (width > 64) {
        uint64_t words[2] = { (uint64_t)v.value(), (uint64_t)v.value_hi() };
        return llvm::APInt(128, llvm::ArrayRef<uint64_t>(words, 2)).zextOrTrunc(width);
    }
    return llvm::APInt(width, (uint64_t)v.value(), /*isSigned=*/true);
}

mlir::Type MLIRGenImpl::promoted_llvm_type_(lir_view::ExprRef e, TypeRef t) {
    namespace ec = lir_schema::expr;
    if (!e || !t) return {};
    if (e.kind() == ec::Code::TupleLit) return tuple_llvm_type(t);
    if (e.kind() == ec::Code::LitStr || e.kind() == ec::Code::SliceLit) return slice_llvm_type();
    if (e.kind() == ec::Code::AddrOfTemp) return ptr_type();
    if (e.kind() == ec::Code::Cast)   // a `&dyn` is stored as its `{data, vtable}` pair
        return dyn_pointee_of(t)
            ? mlir::Type(mlir::LLVM::LLVMStructType::getLiteral(builder_.getContext(), {ptr_type(), ptr_type()}))
            : logos_to_mlir(t);
    if (e.kind() == ec::Code::StructLit) {
        auto sit = struct_types_.find(mlir_struct_key(t));
        return sit == struct_types_.end() ? mlir::Type{} : sit->second.llvm_type;
    }
    if (e.kind() == ec::Code::EnumLit || e.kind() == ec::Code::EnumLitData) {
        std::string en(e.kind() == ec::Code::EnumLit ? lir_view::EEnumLitView{e}.enum_name()
                                                     : lir_view::EEnumLitDataView{e}.enum_name());
        if (auto* te = resolve_tagged_enum(en, t)) return te->llvm_type;
        return builder_.getIntegerType(enum_disc_bits(en, t));   // C-like: the discriminant
    }
    if (auto ty = logos_to_mlir(t)) return ty;
    // `[(); 3]`: zero-sized, as a `()` member is (tuple_llvm_type).
    return TypeRef(t).kind() == LogosType::Kind::Array ? mlir::LLVM::LLVMArrayType::get(builder_.getI8Type(), 0)
                                                       : mlir::Type{};
}

// ── An ENUM value in static storage ────────────────────────────────────────
//
// A tagged enum's storage type is `{i32 tag, [n x iW]}` (`{[n x iW]}` niche-packed
// or under a primitive repr): the payload is a BLOB, so a variant's fields cannot
// be inserted into it by type. The variant's payload struct is built as a constant
// (the same builder every other promoted value uses), laid into a byte image with
// the pointers it holds kept by offset, and the blob's words are read back out of
// the image — the bytes `gen_expr_kind(EEnumLitDataView)` stores at run time. A
// pointer becomes its word only when it fills a whole 8-byte word (`ptrtoint` of
// its global); a shape where it does not fails closed.
mlir::Value MLIRGenImpl::build_promoted_enum_(lir_view::ExprRef e, TypeRef t, mlir::Type lty) {
    namespace ec = lir_schema::expr;
    const bool data = e.kind() == ec::Code::EnumLitData;
    std::string en(data ? lir_view::EEnumLitDataView{e}.enum_name() : lir_view::EEnumLitView{e}.enum_name());
    const int64_t disc = data ? lir_view::EEnumLitDataView{e}.disc() : lir_view::EEnumLitView{e}.disc();
    std::vector<lir_view::ExprRef> payload;
    if (data) lir_view::EEnumLitDataView{e}.each_payload([&](lir_view::ExprRef p) { payload.push_back(p); });
    const TaggedEnumInfo* te = resolve_tagged_enum(en, t);
    if (!te) {   // C-like (a brace-empty data variant included): the discriminant
        auto ity = mlir::dyn_cast<mlir::IntegerType>(lty);
        if (!ity || !payload.empty()) return nullptr;
        return builder_.create<mlir::LLVM::ConstantOp>(loc_, ity, builder_.getIntegerAttr(ity, disc));
    }
    if (lty != mlir::Type(te->llvm_type)) return nullptr;
    const TaggedEnumInfo::VariantPayload* vp = nullptr;
    for (auto& v : te->variants) if (v.disc == disc) { vp = &v; break; }
    if (!vp) return nullptr;
    PromotedImage img;
    img.bytes.assign(mlir_abi_size(lty), 0);
    const bool at0 = te->niche.packed || te->prefixed;
    if (!at0) {   // the separate tag word (enum_store_disc)
        unsigned w = te->tag_type ? te->tag_type.getIntOrFloatBitWidth() : 32;
        for (unsigned i = 0; i < w / 8; ++i) img.bytes[i] = uint8_t(uint64_t(disc) >> (8 * i));
    }
    // A null-pointer niche's `none` is the zero image; every other variant writes its payload struct.
    if (!payload.empty() || vp->prefix) {
        auto pst = variant_payload_struct(*vp);
        auto body = pst.getBody();
        mlir::Value pv = builder_.create<mlir::LLVM::UndefOp>(loc_, pst);
        std::vector<std::pair<uint64_t, mlir::Value>> odd;
        if (vp->prefix) {
            auto pty = mlir::dyn_cast<mlir::IntegerType>(vp->prefix);
            if (!pty) return nullptr;
            auto tag = builder_.create<mlir::LLVM::ConstantOp>(loc_, pty, builder_.getIntegerAttr(pty, disc));
            pv = builder_.create<mlir::LLVM::InsertValueOp>(loc_, pv, tag, llvm::ArrayRef<int64_t>{0});
        }
        for (size_t i = 0; i < payload.size(); ++i) {
            const int fidx = vp->field_at(i);
            if (fidx < 0) continue;   // a `()` payload has no field
            const int64_t slot = vp->field_base + fidx;
            if (!payload[i] || fidx >= int(vp->logos_types.size()) || slot >= int64_t(body.size())) return nullptr;
            auto ev = build_promoted_value_(payload[i], vp->logos_types[fidx], body[slot]);
            if (!ev) return nullptr;
            if (ev.getType() != body[slot]) {   // a byte-image member: laid at its offset directly
                odd.emplace_back(mlir_field_offset(pst, unsigned(slot)), ev);
                continue;
            }
            pv = builder_.create<mlir::LLVM::InsertValueOp>(loc_, pv, ev, llvm::ArrayRef<int64_t>{slot});
        }
        const uint64_t base = at0 ? 0 : mlir_field_offset(te->llvm_type, 1);
        if (!promoted_image_(pv, base, img)) return nullptr;
        for (auto& [off, v] : odd) if (!promoted_image_(v, base + off, img)) return nullptr;
    }
    // LowBit niche: the value arm's word is `(v << 1) | 1` (RAW mode: the word as written).
    if (te->niche.packed && te->niche.kind == TaggedEnumInfo::Niche::LowBit && disc == te->niche.val_disc &&
        !te->niche.val_raw) {
        if (img.bytes.size() < 8 || !img.ptrs.empty()) return nullptr;
        uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i) v |= uint64_t(img.bytes[i]) << (8 * i);
        const unsigned bits = te->niche.val_bits ? te->niche.val_bits : 64;
        if (bits < 64) {
            v &= (uint64_t(1) << bits) - 1;
            if (te->niche.val_signed && (v >> (bits - 1)) & 1) v |= ~((uint64_t(1) << bits) - 1);
        }
        v = (v << 1) | 1;
        for (unsigned i = 0; i < 8; ++i) img.bytes[i] = uint8_t(v >> (8 * i));
    }
    if (auto v = promoted_from_image_(img, 0, lty)) return v;
    return promoted_packed_(img);
}

// The bytes of `img` as a PACKED literal struct: runs of bytes as `[k x i8]`,
// each pointer as itself. Layout-equal to whatever the image was laid from; the
// global it initialises takes this type and the value's own alignment.
mlir::Value MLIRGenImpl::promoted_packed_(const PromotedImage& img) {
    auto i8 = builder_.getI8Type();
    std::vector<mlir::Value> parts;
    auto run = [&](uint64_t from, uint64_t to) {
        if (to <= from) return;
        llvm::SmallVector<llvm::APInt> vals;
        for (uint64_t i = from; i < to; ++i) vals.push_back(llvm::APInt(8, img.bytes[i]));
        auto aty = mlir::LLVM::LLVMArrayType::get(i8, to - from);
        auto tt = mlir::RankedTensorType::get({int64_t(to - from)}, i8);
        parts.push_back(builder_.create<mlir::LLVM::ConstantOp>(loc_, aty, mlir::DenseElementsAttr::get(tt, vals)));
    };
    uint64_t at = 0;
    for (auto& [off, p] : img.ptrs) {
        if (off < at) return nullptr;
        run(at, off);
        parts.push_back(p);
        at = off + 8;
    }
    run(at, img.bytes.size());
    llvm::SmallVector<mlir::Type> tys;
    for (auto p : parts) tys.push_back(p.getType());
    auto sty = mlir::LLVM::LLVMStructType::getLiteral(builder_.getContext(), tys, /*isPacked=*/true);
    mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, sty);
    for (size_t i = 0; i < parts.size(); ++i)
        v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, parts[i], llvm::ArrayRef<int64_t>{int64_t(i)});
    return v;
}

// Lay the constant `v` (an undef / insertvalue tree over constants and global
// addresses, as build_promoted_value_ makes it) into `img` at byte `off`.
bool MLIRGenImpl::promoted_image_(mlir::Value v, uint64_t off, PromotedImage& img) {
    auto* op = v ? v.getDefiningOp() : nullptr;
    if (!op) return false;
    const uint64_t n = mlir_abi_size(v.getType());
    if (off + n > img.bytes.size()) return false;
    auto put = [&](uint64_t at, const llvm::APInt& a) {
        for (unsigned i = 0; i * 8 < a.getBitWidth(); ++i)
            img.bytes[at + i] = uint8_t(a.extractBitsAsZExtValue(std::min(8u, a.getBitWidth() - 8 * i), 8 * i));
    };
    if (mlir::isa<mlir::LLVM::UndefOp, mlir::LLVM::ZeroOp>(op)) {
        std::fill(img.bytes.begin() + off, img.bytes.begin() + off + n, 0);
        img.ptrs.erase(img.ptrs.lower_bound(off), img.ptrs.lower_bound(off + n));
        return true;
    }
    if (mlir::isa<mlir::LLVM::AddressOfOp>(op)) {
        img.ptrs[off] = v;
        return true;
    }
    // A fn item's address (fn_item_addr_: `func.constant` cast to a pointer), as a global's.
    if (auto uc = mlir::dyn_cast<mlir::UnrealizedConversionCastOp>(op);
        uc && uc.getInputs().size() == 1 && uc.getInputs()[0].getDefiningOp<mlir::func::ConstantOp>() &&
        mlir::isa<mlir::LLVM::LLVMPointerType>(v.getType())) {
        img.ptrs[off] = v;
        return true;
    }
    if (auto iv = mlir::dyn_cast<mlir::LLVM::InsertValueOp>(op)) {
        auto pos = iv.getPosition();
        if (pos.size() != 1 || !promoted_image_(iv.getContainer(), off, img)) return false;
        uint64_t at = off;
        if (auto st = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(iv.getContainer().getType()))
            at += mlir_field_offset(st, unsigned(pos[0]));
        else if (auto aty = mlir::dyn_cast<mlir::LLVM::LLVMArrayType>(iv.getContainer().getType()))
            at += uint64_t(pos[0]) * mlir_abi_size(aty.getElementType());
        else
            return false;
        return promoted_image_(iv.getValue(), at, img);
    }
    if (auto c = mlir::dyn_cast<mlir::LLVM::ConstantOp>(op)) {
        auto attr = c.getValue();
        if (auto ia = mlir::dyn_cast<mlir::IntegerAttr>(attr)) { put(off, ia.getValue()); return true; }
        if (auto fa = mlir::dyn_cast<mlir::FloatAttr>(attr)) { put(off, fa.getValue().bitcastToAPInt()); return true; }
        if (auto da = mlir::dyn_cast<mlir::DenseElementsAttr>(attr)) {
            auto aty = mlir::dyn_cast<mlir::LLVM::LLVMArrayType>(v.getType());
            if (!aty) return false;
            const uint64_t stride = mlir_abi_size(aty.getElementType());
            uint64_t i = 0;
            if (mlir::isa<mlir::IntegerType>(da.getElementType()))
                for (const llvm::APInt& a : da.getValues<llvm::APInt>()) put(off + stride * i++, a);
            else if (mlir::isa<mlir::FloatType>(da.getElementType()))
                for (const llvm::APFloat& f : da.getValues<llvm::APFloat>()) put(off + stride * i++, f.bitcastToAPInt());
            else
                return false;
            return true;
        }
    }
    return false;
}

// The constant of type `ty` whose bytes are `img` from `off`.
mlir::Value MLIRGenImpl::promoted_from_image_(const PromotedImage& img, uint64_t off, mlir::Type ty) {
    const uint64_t n = mlir_abi_size(ty);
    if (off + n > img.bytes.size()) return nullptr;
    auto pit = img.ptrs.lower_bound(off);
    const bool ptr_here = pit != img.ptrs.end() && pit->first == off;
    const bool ptr_inside = pit != img.ptrs.end() && pit->first < off + n;
    auto bits = [&](uint64_t at, unsigned w) {
        llvm::APInt a(w, 0);
        for (unsigned i = 0; i * 8 < w; ++i)
            a.insertBits(llvm::APInt(std::min(8u, w - 8 * i), img.bytes[at + i]), 8 * i);
        return a;
    };
    if (auto st = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(ty)) {
        mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, st);
        auto body = st.getBody();
        for (unsigned i = 0; i < body.size(); ++i) {
            auto ev = promoted_from_image_(img, off + mlir_field_offset(st, i), body[i]);
            if (!ev) return nullptr;
            v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, ev, llvm::ArrayRef<int64_t>{int64_t(i)});
        }
        return v;
    }
    if (auto aty = mlir::dyn_cast<mlir::LLVM::LLVMArrayType>(ty)) {
        auto et = aty.getElementType();
        const uint64_t stride = mlir_abi_size(et);
        auto ity = mlir::dyn_cast<mlir::IntegerType>(et);
        if (ity && !ptr_inside && aty.getNumElements() > 0) {   // one dense constant
            llvm::SmallVector<llvm::APInt> vals;
            for (uint64_t i = 0; i < aty.getNumElements(); ++i) vals.push_back(bits(off + i * stride, ity.getWidth()));
            auto tt = mlir::RankedTensorType::get({int64_t(vals.size())}, ity);
            return builder_.create<mlir::LLVM::ConstantOp>(loc_, aty, mlir::DenseElementsAttr::get(tt, vals));
        }
        mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, aty);
        for (uint64_t i = 0; i < aty.getNumElements(); ++i) {
            auto ev = promoted_from_image_(img, off + i * stride, et);
            if (!ev) return nullptr;
            v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, ev, llvm::ArrayRef<int64_t>{int64_t(i)});
        }
        return v;
    }
    if (mlir::isa<mlir::LLVM::LLVMPointerType>(ty)) {
        if (ptr_here) return pit->second;
        if (ptr_inside) return nullptr;
        for (uint64_t i = 0; i < n; ++i) if (img.bytes[off + i]) return nullptr;
        return builder_.create<mlir::LLVM::ZeroOp>(loc_, ty);
    }
    if (auto ity = mlir::dyn_cast<mlir::IntegerType>(ty)) {
        if (ptr_here && ity.getWidth() == 64)   // a pointer filling the whole word
            return builder_.create<mlir::LLVM::PtrToIntOp>(loc_, ity, pit->second);
        if (ptr_inside) return nullptr;
        return builder_.create<mlir::LLVM::ConstantOp>(loc_, ity, builder_.getIntegerAttr(ity, bits(off, ity.getWidth())));
    }
    if (auto fty = mlir::dyn_cast<mlir::FloatType>(ty)) {
        if (ptr_inside) return nullptr;
        return builder_.create<mlir::LLVM::ConstantOp>(
            loc_, fty, builder_.getFloatAttr(fty, llvm::APFloat(fty.getFloatSemantics(), bits(off, fty.getWidth()))));
    }
    return nullptr;
}

// The value of a promotable constant at LLVM type `lty`, emitted at the current
// insertion point (a global's initializer block). Null when a shape escapes
// const_promote::is_const_value's promise — the caller then fails closed.
mlir::Value MLIRGenImpl::build_promoted_value_(lir_view::ExprRef e, TypeRef t, mlir::Type lty) {
    namespace ec = lir_schema::expr;
    if (!e || !lty) return nullptr;
    // A member built as a byte-image struct (an enum whose pointer shares a wide
    // blob word: promoted_packed_) has no slot of its type: its aggregate is
    // re-laid as a byte image too, every member at its offset in `lty`.
    std::vector<std::pair<uint64_t, mlir::Value>> kids;
    bool odd = false;
    auto kid = [&](uint64_t off, mlir::Value v, mlir::Type slot) {
        kids.emplace_back(off, v);
        odd = odd || v.getType() != slot;
    };
    auto repack = [&](mlir::Type ty) -> mlir::Value {
        PromotedImage img;
        img.bytes.assign(mlir_abi_size(ty), 0);
        for (auto& [off, v] : kids) if (!promoted_image_(v, off, img)) return nullptr;
        return promoted_packed_(img);
    };
    // A zero-sized value (`()`, `[(); 3]`, a field-less struct) has no bytes to build.
    if (mlir::isa<mlir::LLVM::LLVMStructType, mlir::LLVM::LLVMArrayType>(lty) && mlir_abi_size(lty) == 0)
        return builder_.create<mlir::LLVM::ZeroOp>(loc_, lty);
    switch (e.kind()) {
    case ec::Code::LitInt: case ec::Code::LitBool: {
        auto ity = mlir::dyn_cast<mlir::IntegerType>(lty);
        if (!ity) return nullptr;
        return builder_.create<mlir::LLVM::ConstantOp>(
            loc_, ity, builder_.getIntegerAttr(ity, promoted_int_(e, ity.getWidth())));
    }
    case ec::Code::LitFloat: {
        auto fty = mlir::dyn_cast<mlir::FloatType>(lty);
        if (!fty) return nullptr;
        return builder_.create<mlir::LLVM::ConstantOp>(
            loc_, fty, builder_.getFloatAttr(fty, lir_view::ELitFloatView{e}.value()));
    }
    case ec::Code::LitStr: {   // the `{ptr, len}` pair over the literal's own global
        auto sty = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(lty);
        if (!sty || sty.getBody().size() != 2) return nullptr;
        std::string text = decode_str_lit_(std::string(lir_view::ELitStrView{e}.value()));
        auto gname = str_global_(text);
        mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, sty);
        auto p = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), gname);
        auto i64 = builder_.getIntegerType(64);
        auto n = builder_.create<mlir::LLVM::ConstantOp>(
            loc_, i64, builder_.getIntegerAttr(i64, (int64_t)text.size()));
        v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, p, llvm::ArrayRef<int64_t>{0});
        return builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, n, llvm::ArrayRef<int64_t>{1});
    }
    case ec::Code::Cast: {         // a widened literal: its value at the slot's type
        auto op = lir_view::ECastView{e}.operand();
        TypeRef ct = e.type(pool_impl());
        // `&dyn Tr` over a promoted referent: in memory, the `{data, vtable}` pair.
        if (TypeRef co = ct ? dyn_pointee_of(ct) : TypeRef{}; co && op && op.kind() == ec::Code::AddrOfTemp) {
            auto pty = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(lty);
            TypeRef pointee = TypeRef(op.type(pool_impl())).pointee();
            if (!pty || pty.getBody().size() != 2 || !pointee) return nullptr;
            const bool st = pointee.kind() == LogosType::Kind::Struct || pointee.kind() == LogosType::Kind::ZonedStruct;
            auto data = build_promoted_value_(op, op.type(pool_impl()), ptr_type());
            auto vt = build_inline_vtable(std::string(co.trait_name()), st ? concrete_struct_name(pointee) : type_str(pointee),
                                          pointee, co.pkg_name(), co.type_args());
            if (!data || !vt) return nullptr;
            mlir::Value pv = builder_.create<mlir::LLVM::UndefOp>(loc_, pty);
            pv = builder_.create<mlir::LLVM::InsertValueOp>(loc_, pv, data, llvm::ArrayRef<int64_t>{0});
            return builder_.create<mlir::LLVM::InsertValueOp>(loc_, pv, vt, llvm::ArrayRef<int64_t>{1});
        }
        // A fn item's address (const_promote: a non-generic item under a fn-pointer type).
        if (ct && ct.kind() == LogosType::Kind::FnPtr && op && op.kind() == ec::Code::VarRef &&
            mlir::isa<mlir::LLVM::LLVMPointerType>(lty)) {
            TypeRef ot = op.type(pool_impl());
            if (!ot || ot.kind() != LogosType::Kind::FnItem) return nullptr;
            return fn_item_addr_(std::string(ot.struct_name()));
        }
        if (auto ity = mlir::dyn_cast<mlir::IntegerType>(lty); ity && op && op.kind() == ec::Code::LitInt &&
                                                              ity.getWidth() <= 64)
            return builder_.create<mlir::LLVM::ConstantOp>(
                loc_, ity, builder_.getIntegerAttr(ity, llvm::APInt(64, (uint64_t)lir_view::ELitIntView{op}.value(),
                                                               true).trunc(ity.getWidth())));   // `as`: truncate
        if (auto fty = mlir::dyn_cast<mlir::FloatType>(lty); fty && op && op.kind() == ec::Code::LitFloat) {
            llvm::APFloat f(lir_view::ELitFloatView{op}.value());
            bool lost = false;
            f.convert(fty.getFloatSemantics(), llvm::APFloat::rmNearestTiesToEven, &lost);
            return builder_.create<mlir::LLVM::ConstantOp>(loc_, fty, builder_.getFloatAttr(fty, f));
        }
        return nullptr;
    }
    // `__vtable_of__::<T>("Tr")` (const_promote): the vtable global's address point; `__closure_fn_of__`:
    // a closure of a generic instance, by its symbol.
    case ec::Code::Call:
        if (!mlir::isa<mlir::LLVM::LLVMPointerType>(lty) || !(lir_view::ECallView{e}.callee().starts_with("__vtable_of__") ||
                                                             lir_view::ECallView{e}.callee() == "__closure_fn_of__"))
            return nullptr;
        return gen_expr(e);
    // A capture-free closure as a fn pointer (const_promote): its function, emitted once, by address.
    case ec::Code::ClosureBox:
        if (!mlir::isa<mlir::LLVM::LLVMPointerType>(lty)) return nullptr;
        return gen_expr(e);
    case ec::Code::AddrOfTemp: {   // the address of the referent's own promoted global
        auto in = lir_view::EAddrOfTempView{e}.inner();
        if (!mlir::isa<mlir::LLVM::LLVMPointerType>(lty) || !in) return nullptr;
        return gen_promoted_const(in, in.type(pool_impl()));
    }
    case ec::Code::SliceLit: {     // `{ptr, len}` over a promoted array
        auto sty = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(lty);
        lir_view::ESliceLitView sv{e};
        if (!sty || sty.getBody().size() != 2 || !sv.base() || !sv.len()) return nullptr;
        auto p = build_promoted_value_(sv.base(), sv.base().type(pool_impl()), sty.getBody()[0]);
        auto n = build_promoted_value_(sv.len(), sv.len().type(pool_impl()), sty.getBody()[1]);
        if (!p || !n) return nullptr;
        mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, sty);
        v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, p, llvm::ArrayRef<int64_t>{0});
        return builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, n, llvm::ArrayRef<int64_t>{1});
    }
    case ec::Code::ArrLit: {
        auto aty = mlir::dyn_cast<mlir::LLVM::LLVMArrayType>(lty);
        if (!aty || !t) return nullptr;
        // Scalars: one dense constant. An insertvalue chain costs LLVM a copy
        // of the whole aggregate per element (the stdlib's Unicode tables).
        if (auto ety = aty.getElementType(); mlir::isa<mlir::IntegerType, mlir::FloatType>(ety)) {
            llvm::SmallVector<mlir::Attribute> elems;
            bool scalar = true;
            lir_view::EArrLitView{e}.each_elem([&](lir_view::ExprRef el) {
                if (!scalar) return;
                const auto k = el.kind();
                if (auto ity = mlir::dyn_cast<mlir::IntegerType>(ety); ity && (k == ec::Code::LitInt || k == ec::Code::LitBool))
                    elems.push_back(builder_.getIntegerAttr(ity, promoted_int_(el, ity.getWidth())));
                else if (auto fty = mlir::dyn_cast<mlir::FloatType>(ety); fty && k == ec::Code::LitFloat)
                    elems.push_back(builder_.getFloatAttr(fty, lir_view::ELitFloatView{el}.value()));
                else
                    scalar = false;
            });
            if (scalar && elems.size() == aty.getNumElements() && !elems.empty()) {
                auto tt = mlir::RankedTensorType::get({(int64_t)elems.size()}, ety);
                return builder_.create<mlir::LLVM::ConstantOp>(loc_, aty, mlir::DenseElementsAttr::get(tt, elems));
            }
        }
        mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, aty);
        int64_t i = 0;
        bool ok = true;
        lir_view::EArrLitView{e}.each_elem([&](lir_view::ExprRef el) {
            if (!ok) return;
            auto ev = build_promoted_value_(el, TypeRef(t).elem(), aty.getElementType());
            if (!ev) { ok = false; return; }
            kid(uint64_t(i) * mlir_abi_size(aty.getElementType()), ev, aty.getElementType());
            if (!odd) v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, ev, llvm::ArrayRef<int64_t>{i});
            ++i;
        });
        return !ok ? nullptr : odd ? repack(lty) : v;
    }
    case ec::Code::TupleLit: {
        auto sty = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(lty);
        if (!sty || !t) return nullptr;
        auto ets = TypeRef(t).tuple_elems();
        if (ets.size() != sty.getBody().size()) return nullptr;
        mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, sty);
        int64_t i = 0;
        bool ok = true;
        lir_view::ETupleLitView{e}.each_elem([&](lir_view::ExprRef el) {
            if (!ok || i >= (int64_t)ets.size()) { ok = false; return; }
            auto ev = build_promoted_value_(el, ets[i], sty.getBody()[i]);
            if (!ev) { ok = false; return; }
            kid(mlir_field_offset(sty, unsigned(i)), ev, sty.getBody()[i]);
            if (!odd) v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, ev, llvm::ArrayRef<int64_t>{i});
            ++i;
        });
        return !ok ? nullptr : odd ? repack(lty) : v;
    }
    case ec::Code::StructLit: {
        auto sit = struct_types_.find(mlir_struct_key(t));
        if (sit == struct_types_.end()) return nullptr;
        auto& info = sit->second;
        auto sty = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(lty);
        if (!sty) return nullptr;
        mlir::Value v = builder_.create<mlir::LLVM::UndefOp>(loc_, sty);
        size_t n = 0;
        bool ok = true;
        lir_view::EStructLitView{e}.each_field([&](std::string_view fname, lir_view::ExprRef fv) {
            if (!ok) return;
            const FieldInfo* fi = nullptr;
            for (auto& f : info.fields) if (f.name == fname) { fi = &f; break; }
            if (!fi || fi->index >= sty.getBody().size() || !fv) { ok = false; return; }
            auto ev = build_promoted_value_(fv, fv.type(pool_impl()), sty.getBody()[fi->index]);
            if (!ev) { ok = false; return; }
            kid(mlir_field_offset(sty, fi->index), ev, sty.getBody()[fi->index]);
            if (!odd)
                v = builder_.create<mlir::LLVM::InsertValueOp>(loc_, v, ev, llvm::ArrayRef<int64_t>{(int64_t)fi->index});
            ++n;
        });
        // Every slot written: an unwritten one would be undef in the global.
        return ok && n == sty.getBody().size() ? (odd ? repack(lty) : v) : nullptr;
    }
    case ec::Code::EnumLit:
    case ec::Code::EnumLitData:
        return build_promoted_enum_(e, t, lty);
    default:
        return nullptr;
    }
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EAddrOfTempView v, TypeRef result_t) {
    namespace ec = lir_schema::expr;
    auto inner_ref = v.inner();
    if (!inner_ref) return nullptr;
    TypeRef inner_t = inner_ref.type(pool_impl());
    // `&u` for a unit value: a unit has no storage and is never read through a
    // reference (`impl Tr for ()` takes `&self`); the operand is evaluated for
    // its effects and any valid address will do.
    if (inner_t && TypeRef(inner_t).kind() == LogosType::Kind::Void) {
        (void)gen_expr(inner_ref);
        return create_entry_alloca(builder_.getI8Type());
    }

    // #92 CONST PROMOTION. Must run BEFORE every place-address special case
    // below: none of them apply to a literal, and the tail they all fall
    // through to is the frame alloca this replaces. Fails CLOSED — if the
    // emitter cannot build the initializer the compile stops, because
    // borrow_check has already stopped refusing this borrow on the strength
    // of the SAME predicate and a silent fall-through to the alloca would be
    // an admitted dangle.
    // The emitter asks NO drop question: it promotes the superset, so whatever a
    // checker admits under its own drop facts is in static storage here (the
    // permissive-direction agreement the header demands). A droppable literal
    // temporary is hoisted into a named local by sema and never reaches this arm.
    if (!v.is_mut() && logos::compiler::const_promote::is_const_value(
                           inner_ref, pool_impl(), [](TypeRef) { return false; })) {
        if (auto g = gen_promoted_const(inner_ref, inner_t)) return g;
        return bug_null("const promotion selected a shape the emitter cannot "
                        "materialise in static storage — borrow_check has "
                        "already admitted this borrow on the same predicate, "
                        "so a frame alloca here would be an admitted dangle");
    }

    // G163-2: `&mut <place>` over a chained index / deref-tuple-index place —
    // `&mut a[i][j]`, `&mut (*p).0`, deep field+index mixes. The recursive
    // place-address helper computes the real element address; if it succeeds,
    // that IS the reference. Gated to is_mut (place writes) and to the
    // IndexRead/TupleIndex tops the per-shape handlers below don't fully
    // recurse on; FieldRead keeps its dedicated, widely-relied-on handler.
    // An IndexRead place uses gen_lvalue_addr for BOTH `&` and `&mut`: it
    // computes the real element address with the correct per-element stride
    // (place_slot_type), which is exactly the reference. This is essential for
    // a `&self` method on a struct-ARRAY element (`hs[i].method()`, auto-ref'd
    // immutable) — the legacy handler below used a ptr (8-byte) stride and
    // pointed `self` into the wrong slot for wider structs (cluster A / N2).
    // gen_lvalue_addr returns null for shapes it doesn't cover (e.g. a `*S`
    // pointer-field indexed), so we fall through to the legacy handler then.
    // TupleIndex stays gated to is_mut — the immutable `&x.N` value-copy path
    // is relied on by the variadic-tuple Eq/Debug recursion.
    // A SCALAR tuple element's shared borrow is its real address too: `&t.1`
    // with `t: &'a (i64, i64)` is a `&'a i64` into the caller's tuple, and the
    // spilled copy it used to get dangled once handed out of the frame. The
    // value-copy stays for AGGREGATE elements (the variadic Eq/Debug recursion).
    auto scalar_elem = [&](lir_view::ExprRef e) {
        TypeRef et = e.type(pool_impl());
        if (!et) return false;
        auto k = TypeRef(et).kind();
        if (k == LogosType::Kind::Ptr || k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef)
            return true;
        if (k == LogosType::Kind::Enum || k == LogosType::Kind::Struct) return false;
        mlir::Type mt = logos_to_mlir(et);
        return mt && (mlir::isa<mlir::IntegerType>(mt) || mlir::isa<mlir::FloatType>(mt));
    };
    if (inner_ref.kind() == ec::Code::IndexRead ||
        inner_ref.kind() == ec::Code::SliceIndex ||
        (inner_ref.kind() == ec::Code::TupleIndex && (v.is_mut() || scalar_elem(inner_ref)))) {
        // Only an ADDRESSABLE tuple: behind a reference / pointer, or a named
        // local. A tuple VALUE (a call result, a loaded element) has no address
        // to GEP into — the value-copy below is its only reference.
        bool addressable = true;
        if (!v.is_mut() && inner_ref.kind() == ec::Code::TupleIndex) {
            auto rcv = lir_view::ETupleIndexView{inner_ref}.receiver();
            TypeRef rt = rcv ? rcv.type(pool_impl()) : TypeRef{};
            auto rk = rt ? TypeRef(rt).kind() : LogosType::Kind::Error;
            // An indexed element, a field or a dereference is a place as well
            // (`&a[i].1`, `&s.t.1`, `&v[i].1` = `&(*v.index(i)).1`): Rust borrows
            // the place, and unsafe code reads the pointer.
            const auto rck = rcv ? rcv.kind() : ec::Code::VarRef;
            addressable = rcv && (rk == LogosType::Kind::Ref || rk == LogosType::Kind::MutRef ||
                                  rk == LogosType::Kind::Ptr || bool(var_name_of_(rcv)) ||
                                  rck == ec::Code::IndexRead || rck == ec::Code::SliceIndex ||
                                  rck == ec::Code::FieldRead || rck == ec::Code::Deref);
        }
        if (addressable)
            if (auto addr = gen_lvalue_addr(inner_ref))
                return addr;
    }

    // Reborrow / pointer-identity peephole: `&[mut] *r` ≡ r when r already
    // holds a Ref/MutRef/Ptr — load r's value (which IS the pointer = the
    // reference). The sema peephole used to do this directly; moving it here
    // preserves the explicit `AddrOfTemp(Deref(...))` shape in LIR so borrow-
    // check can distinguish a reborrow from a rebind for `&mut T`.
    if (inner_ref.kind() == ec::Code::Deref) {
        auto deref_op = lir_view::EDerefView{inner_ref}.operand();
        if (deref_op) {
            TypeRef dt = deref_op.type(pool_impl());
            // A FAT reference (`&[T]` — a `&T` at `T = [u8]` after substitution —
            // or `&dyn Tr`) reborrows the same way: the pair IS the reference,
            // and the address of a temporary holding its data half is not.
            if (dt && (TypeRef(dt).kind() == LogosType::Kind::Ptr ||
                       TypeRef(dt).kind() == LogosType::Kind::MutRef ||
                       TypeRef(dt).kind() == LogosType::Kind::Ref)) {
                if (deref_op) {
                    TypeRef op_ty = dt;
                    auto thin = gen_expr(deref_op);
                    // Reborrowing a fat zone-mut `&mut T` (`&*r` / `&mut *r`): if the
                    // RESULT is a thin reference (`&T` / `*T` — a read reborrow), peel
                    // the {data,zone} pair to its data half; if the result is itself a
                    // fat `&mut T`, keep the pair (the zone rides on).
                    if (ref_repr_of(op_ty) == RefReprKind::FatZoneMut &&
                        !(result_t && ref_repr_of(result_t) == RefReprKind::FatZoneMut))
                        return repr_data(RefReprKind::FatZoneMut, thin);
                    // `&*p` of a thin pointer to a #[self_describing] DST yields a
                    // THIN &DST (DstRef): the reference IS the header pointer (the
                    // tail length is recovered in-band via dst_len at each access),
                    // so there is no fat {data,len} pair to build — and crucially
                    // nothing stack-local to dangle when the `&Foo` is returned.
                    return thin;
                }
            }
            // `&*b` / `&mut *b` / `(*b) = v` over a built-in Box deref (ADR 0028):
            // the place is the heap block, never a copy of its value.
            if (dt && is_box(dt))
                if (auto addr = gen_lvalue_addr(inner_ref)) return addr;
        }
    }

    // Special case: &mut <field_read> on an inline struct field must return a
    // GEP into the original struct, NOT a copy.  gen_expr(EFieldRead) always
    // loads, which would give us a by-value copy — useless for mutation.
    if (inner_ref.kind() == ec::Code::FieldRead) {
        lir_view::EFieldReadView frv{inner_ref};
        if (frv.receiver()) {
            auto [ptr, sname] = gen_recv_struct(frv.receiver());
            if (ptr && !sname.empty()) {
                auto sit = struct_types_.find(sname);
                if (sit != struct_types_.end()) {
                    auto& info = sit->second;
                    auto gep = gep_field(ptr, info, std::string(frv.field()));
                    if (gep) return gep;
                }
            }
        }
        // Fall through.
    }
    // `&mut x.N` on a tuple element must return a GEP into the tuple, NOT a
    // copy. gen_expr(ETupleIndex) loads the element by value, so the default
    // addr_of_temp would take the address of a fresh temp holding the copy and
    // the write would never reach the tuple (mirrors the struct-field case
    // above). Gated to `&mut`: the immutable `&x.N` path is relied on to
    // produce a spilled value-copy by the variadic tuple Eq/Debug recursion
    // (which borrows nested-aggregate elements), so leave it untouched.
    if (v.is_mut() && inner_ref.kind() == ec::Code::TupleIndex) {
        lir_view::ETupleIndexView tv{inner_ref};
        if (tv.receiver()) {
            TypeRef recv_t = tv.receiver().type(pool_impl());
            // Auto-deref &(tuple)/&mut(tuple)/*tuple for the GEP base type.
            if (recv_t && TypeRef(recv_t).pointee() &&
                TypeRef(recv_t).pointee().kind() == LogosType::Kind::Tuple &&
                (TypeRef(recv_t).kind() == LogosType::Kind::Ref ||
                 TypeRef(recv_t).kind() == LogosType::Kind::MutRef ||
                 TypeRef(recv_t).kind() == LogosType::Kind::Ptr))
                recv_t = TypeRef(recv_t).pointee();
            if (recv_t && TypeRef(recv_t).kind() == LogosType::Kind::Tuple) {
                auto stype = tuple_llvm_type(recv_t);
                auto recv = gen_expr(tv.receiver());  // pointer to the tuple
                if (stype && recv) {
                    llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(tv.index())};
                    return builder_.create<mlir::LLVM::GEPOp>(
                        loc_, ptr_type(), stype, recv, idx);
                }
            }
        }
        // Fall through.
    }
    // `&mut arr[i]` on a struct-element-typed array/pointer: take GEP address
    // directly instead of loading the struct by value and then needing to re-spill.
    if (inner_ref.kind() == ec::Code::IndexRead && inner_t) {
        lir_view::EIndexReadView irv{inner_ref};
        auto ir_recv  = irv.receiver();
        auto ir_index = irv.index();
        TypeRef ir_recv_t = ir_recv.type(pool_impl());
        mlir::Value base_ptr;
        mlir::Type  elem_type;
        if (bool(var_name_of_(ir_recv))) {
            std::string vn((*var_name_of_(ir_recv)));
            auto lpit = var_local_ptrs_.find(vn);
            if (lpit != var_local_ptrs_.end()) {
                auto slot = get_subscript_ptr(vn);
                base_ptr  = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), slot);
                elem_type = lpit->second;
            } else if (ir_recv_t && ir_recv_t.kind() == LogosType::Kind::Ptr && ir_recv_t.pointee() && !fat_dst_(ir_recv_t)) {
                auto cname = concrete_struct_name(ir_recv_t.pointee());
                auto sit   = struct_types_.find(cname);
                if (sit != struct_types_.end()) {
                    auto sc = scope_.find(vn);
                    if (sc != scope_.end()) {
                        base_ptr  = sc->second;
                        elem_type = sit->second.llvm_type;
                    }
                }
            } else if (ir_recv_t && ir_recv_t.kind() == LogosType::Kind::Array && scope_.count(vn)) {
                // A `const` array names no slot: `&XX[1]` takes the general path below
                // (the element's value, spilled), as gen_lvalue_addr_named says.
                auto sp = get_subscript_ptr(vn);
                if (sp) {
                    base_ptr  = sp;
                    elem_type = logos_to_mlir(inner_t);
                }
            }
        } else if (ir_recv.kind() == ec::Code::FieldRead) {
            std::tie(base_ptr, elem_type) = field_index_base_(lir_view::EFieldReadView{ir_recv}, ir_recv_t, inner_t);
        }
        if (base_ptr && elem_type) {
            if (!ir_index) return nullptr;
            auto idx = gen_expr(ir_index);
            if (!idx) return nullptr;
            TypeRef ir_idx_t = ir_index.type(pool_impl());
            // `[T; N]` or `&[mut] [T; N]` receiver: N bounds the index (null for a raw pointer).
            index_bounds_check(idx, ir_idx_t, array_len_of_type(ir_recv_t, base_ptr));
            bool idx_unsigned = ir_idx_t &&
                LogosType::is_unsigned_repr_kind(ir_idx_t.kind());
            if (idx_unsigned && idx.getType() != builder_.getI64Type())
                idx = builder_.create<mlir::arith::ExtUIOp>(
                    loc_, builder_.getI64Type(), idx);
            llvm::SmallVector<mlir::LLVM::GEPArg> indices{idx};
            return builder_.create<mlir::LLVM::GEPOp>(
                loc_, ptr_type(), elem_type, base_ptr, indices);
        }
    }
    // SL-sl-03: `o.take()` → autoref'd `(&mut o).take()` — for a tagged-enum
    // local we must hand back the real slot, not a spilled copy of the
    // pointer, so the callee's `*self = …` rebind reaches the caller's
    // binding. Restricted to vars that genuinely live in a slot
    // (var_tagged_enum_ptr_); the broader VarRef carve-out broke
    // ref-to-struct lets whose scope_ entry holds the ref value directly.
    if (bool(var_name_of_(inner_ref)) &&
        inner_t && inner_t.kind() == LogosType::Kind::Enum) {
        std::string vn{(*var_name_of_(inner_ref))};
        auto sc = scope_.find(vn);
        if (sc != scope_.end() && sc->second &&
            sc->second.getType() == ptr_type() &&
            var_tagged_enum_.count(vn)) {
            // Enum value-repr: scope_ holds the inline storage address (one
            // level). `(&mut o).take()`'s callee does `*self = …` which now
            // memcpies into this same storage — so hand back the slot directly.
            return sc->second;
        }
    }
    // `&mut self` autoref on a scalar-primitive local (`let mut b: u8;
    // b.make_ascii_uppercase()`): the receiver is a VarRef to a slot-backed
    // local, and the method's `*self = …` rebind must reach that slot.
    // gen_expr(VarRef) loads the value and the scalar tail below spills a
    // fresh copy — so the write would land in the throwaway copy and never
    // reach the caller's binding. Hand back the variable's own slot instead
    // (same lvalue treatment EAddrOf gives a VarRef). Gated on the slot being
    // a real alloca (scope_ entry of ptr_type) — scalar params bound as SSA
    // values (type != ptr) keep the spill path, matching by-value semantics.
    if (bool(var_name_of_(inner_ref)) && inner_t) {
        auto k = inner_t.kind();
        bool is_scalar =
            k == LogosType::Kind::I8   || k == LogosType::Kind::I16  ||
            k == LogosType::Kind::I24  || k == LogosType::Kind::I32  ||
            k == LogosType::Kind::I56  || k == LogosType::Kind::I64  ||
            k == LogosType::Kind::I128 || k == LogosType::Kind::U8   ||
            k == LogosType::Kind::U16  || k == LogosType::Kind::U24  ||
            k == LogosType::Kind::U32  || k == LogosType::Kind::U56  ||
            k == LogosType::Kind::U64  || k == LogosType::Kind::U128 ||
            k == LogosType::Kind::F32  || k == LogosType::Kind::F64  ||
            k == LogosType::Kind::Bool || k == LogosType::Kind::Char ||
            k == LogosType::Kind::Usize|| k == LogosType::Kind::Isize;
        if (is_scalar) {
            std::string vn{(*var_name_of_(inner_ref))};
            auto sc = scope_.find(vn);
            if (sc != scope_.end() && sc->second &&
                sc->second.getType() == ptr_type() && let_vars_.count(vn)) {
                return sc->second;
            }
        }
    }
    auto val = gen_expr(inner_ref);
    if (!val) return nullptr;
    if (inner_t && (inner_t.kind() == LogosType::Kind::Tuple ||
                    inner_t.kind() == LogosType::Kind::Struct ||
                    inner_t.kind() == LogosType::Kind::ZonedStruct ||
                    inner_t.kind() == LogosType::Kind::Array ||
                    // CP-cm-08b: `&[T]` / custom-DST pointer values are already
                    // ptr-to-pair (Logos ABI). Spilling them to an 8-byte alloca and
                    // passing the alloca address makes callees that expect
                    // "ptr to {ptr,i64}" read 16 bytes from an 8-byte slot.
                    // Treat as already-spilled — return the ptr value.
                    fat_dst_(inner_t) ||   // ADR 0052 R3b: a projected nested tail
                    inner_t.kind() == LogosType::Kind::Closure))   // ADR 0053 D1: the struct's address
        // T0-4 (temp lifetime extension): aggregates are normally
        // pointer-aliased so the value already IS the address — EXCEPT a
        // by-value aggregate (a fn-call return like `&String::from("x")`,
        // `&make_tuple()`), which must spill once to a stack slot; that
        // slot is the reference. spill_to_alloca is a no-op for values
        // that are already pointers, so this covers both cases.
        return spill_to_alloca(val);
    // Enum value-repr: `&<enum temp>` is ONE level — the inline storage address
    // (like `&Struct`), NOT a ptr-to-ptr. A constructed enum (EEnumLitData)
    // already returns its storage alloca ptr; return it directly. A by-value
    // aggregate (func return) spills once to a struct slot — that IS the address.
    if (inner_t && inner_t.kind() == LogosType::Kind::Enum) {
        if (val.getType() == ptr_type())
            return val;
        auto* te = resolve_tagged_enum(std::string(inner_t.enum_name()), inner_t);
        if (te) {
            auto struct_slot = create_entry_alloca(te->llvm_type);
            builder_.create<mlir::LLVM::StoreOp>(loc_, val, struct_slot);
            return struct_slot;
        }
        // C-like enum (i32 disc) — spill the scalar to a slot, address is `&Enum`.
        auto slot = create_entry_alloca(val.getType());
        builder_.create<mlir::LLVM::StoreOp>(loc_, val, slot);
        return slot;
    }
    auto llvm_type = logos_to_mlir(inner_t);
    if (!llvm_type) llvm_type = builder_.getI32Type();
    auto alloca = create_entry_alloca(llvm_type);
    builder_.create<mlir::LLVM::StoreOp>(loc_, val, alloca);
    return alloca;
}

bool MLIRGenImpl::deref_operand_is_ptr_to_dyn_handle(lir_view::ExprRef operand) {
    // UNIFORM FAT MODEL: every dyn value (`&dyn`/`*dyn`/`Box<dyn>`) is a 16-byte
    // {data,vtable} pair, and a `*const/*mut dyn` (Ptr<TraitObject>) always points
    // AT such a 16-byte slot. So `*p` is ALWAYS a no-op reinterpret — the pointer
    // to the 16-byte storage IS the `dyn` value (mirrors a struct/slice place).
    // The legacy 8-byte-handle "load the stored handle out of a container slot"
    // case (`HashMap::get -> *const Box<dyn>`) no longer exists: the slot holds
    // the inline fat pair, so the accessor's returned pointer already addresses
    // the 16-byte storage. Hence: never load here.
    (void)operand;
    return false;
}

// The heap pointer a stdlib `Box<T>` holds. A box arrives either as the
// address of its `{ptr}` slot (a place) or as the `{ptr}` value itself (a call
// result, a loaded field); both name the same block. At an unsized pointee
// (`box_t` given) the pointer is fat, and a fat reference is the address of its
// `{data, meta}` pair: the box's own `ptr` slot (a box value is spilled first).
mlir::Value MLIRGenImpl::box_heap_ptr(mlir::Value box, TypeRef box_t) {
    TypeRef pt = box_t && is_box(box_t) ? TypeRef(box_t).type_args()[0] : TypeRef{};
    const auto k = pt ? TypeRef(pt).kind() : LogosType::Kind::Error;
    const bool fat = k == LogosType::Kind::UnsizedDyn || is_len_pointee(pt) ||
                     (k == LogosType::Kind::Struct && pointee_meta_(pt) != logos::compiler::layout::Meta::Thin);
    const bool value = mlir::isa<mlir::LLVM::LLVMStructType>(box.getType());
    if (fat)
        return value ? spill_to_alloca(builder_.create<mlir::LLVM::ExtractValueOp>(loc_, box, llvm::ArrayRef<int64_t>{0}))
                     : box;   // `Box { ptr }`: the pair is at the box's own address
    if (value)
        return builder_.create<mlir::LLVM::ExtractValueOp>(loc_, box, llvm::ArrayRef<int64_t>{0});
    return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), box);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EDerefView v, TypeRef type) {
    if (!v.operand()) return nullptr;
    auto ptr = gen_expr(v.operand());
    if (!ptr) return nullptr;
    // Built-in `*b` over a `Box<T>` (ADR 0028): the box is a pointer-represented
    // `{ptr}`; the place is at the heap pointer it holds.
    if (is_box(v.operand().type(pool_impl()))) {
        ptr = box_heap_ptr(ptr);
    }
    // Structs/datatypes are always pointer-represented in MLIR/LLVM; the
    // logical *-deref just yields the same pointer.  Subsequent field
    // access or the return-by-value wrap handles the byte-level copy.
    // (Previously only Struct was covered here — Datatype fell through to
    // the load branch, producing a bogus double-load through pass-by-ptr
    // parameters: `*const V3` was treated as `ptr-to-ptr-to-V3`.)
    // `*p` over a `*const/*mut dyn Trait` (Ptr<TraitObject>): the result type is
    // TraitObject (the dyn handle). A `*const/*mut dyn` is a HANDLE by default
    // (the raw fat pointer), so `*p` is a no-op reinterpret — UNLESS p is a
    // genuine pointer-INTO-storage (a container accessor return, `HashMap::get →
    // *const Box<dyn>`), in which case `*p` must LOAD the stored handle. See
    // deref_operand_is_ptr_to_dyn_handle for the provenance discriminator.
    // `*p` over a RAW pointer whose result is a bare UNSIZED `dyn` (T bound to
    // `dyn Trait` in a generic body — `ptr::drop_in_place::<dyn Tr>`, #463): an
    // unsized value is represented as a POINTER TO its {data, vtable} pair, and
    // the raw fat pointer IS that pointer. Loading through it read the data word
    // as if it were the pair, and the vtable drop then called through garbage.
    if (type && TypeRef(type).kind() == LogosType::Kind::UnsizedDyn) {
        TypeRef ot = v.operand().type(pool_impl());
        if (ot && TypeRef(ot).kind() == LogosType::Kind::Ptr)
            return ptr;
    }
    // `*p` over a pointer to `[T]` / `str` (ADR 0055 D1), result the bare `[T]` (`&*p`'s place): the
    // unsized value is the pointer to its {data, len} pair, and `p` IS that pointer — identity, never a load.
    if (is_len_pointee(type) && slice_pointee_of(v.operand().type(pool_impl())))
        return ptr;
    if (type && dyn_pointee_of(type) &&
        deref_operand_is_ptr_to_dyn_handle(v.operand())) {
        auto pointee = logos_to_mlir(type);
        if (!pointee) pointee = ptr_type();
        return builder_.create<mlir::LLVM::LoadOp>(loc_, pointee, ptr);
    }
    if (type && (TypeRef(type).kind() == LogosType::Kind::Struct ||
                 TypeRef(type).kind() == LogosType::Kind::ZonedStruct ||
                 // Trait objects are fat-pointer-represented; the dyn handle is
                 // pointer-to-fatslot, so `*p` for a `*const dyn T` HANDLE yields
                 // the same pointer (no load). (The container-accessor exception
                 // is handled above.)
                 dyn_pointee_of(type) ||
                 // C6-cc-08 follow-up: `*p` for `p: *const [T; N]` — the array
                 // value is too large to "load by value"; we keep it pointer-
                 // represented so subsequent `(*p)[i]` indexing GEPs into it.
                 TypeRef(type).kind() == LogosType::Kind::Array ||
                 // G163-1: tuples are pointer-represented too (alloca'd, passed
                 // by pointer, indexed via GEP — see gen_expr_kind ETupleLit /
                 // ETupleIndex). `*p` over a `&(T, U)` must yield the SAME
                 // pointer; the load branch read the first tuple field's bytes
                 // AS a pointer (a lost indirection level) → GEP through garbage
                 // → SIGSEGV in `let (a,b) = *p` / `(*p).0`. A closure is the
                 // same aggregate (ADR 0053 D1).
                 tuple_like_(type)))
        return ptr;
    // F3: `*p` over a `*zoned Enum` (a zoned niche enum) MATERIALISES — the slot
    // holds the at-rest word (Ref arm self-relative, anchor = the slot `ptr`);
    // the value is a by-pointer enum with the Ref arm absolute. The `*zoned`
    // operand type is what disambiguates an at-rest slot from a value-form local
    // (both are `*Enum`); a plain `*Enum` falls through to the no-op below.
    if (TypeRef op_ty = v.operand() ? v.operand().type(pool_impl()) : TypeRef(nullptr);
        op_ty && TypeRef(op_ty).zoned_ptr() && zoned_niche_enum_info(type))
        return zoned_enum_materialize(ptr);
    // Enum value-repr: a TAGGED enum is pointer-to-inline-storage (like a
    // Struct), so `*p` over a `&Enum` yields the SAME pointer (no load) — the
    // storage address. (A C-like enum is an i32 value and DOES load below.)
    if (type && TypeRef(type).kind() == LogosType::Kind::Enum &&
        resolve_tagged_enum(std::string(TypeRef(type).enum_name()), type))
        return ptr;
    // Slice pointee — str / &[T]: the pointee's storage is its 16-byte
    // {data,len} pair and the slice VALUE convention is pointer-to-that-
    // storage, so `*p` yields the SAME pointer — exactly like the Struct/
    // Tuple/TraitObject branches above. Falling through to the 8-byte load
    // below read the DATA half of the pair and re-interpreted it as the
    // pair pointer → garbage {ptr,len} downstream. This was the fat-element
    // deref class: `*(v.borrow(i))` on a Vec<str>, and `v[i]` on any
    // Vec<str> via the Index-trait desugar `*v.index(i)`. Same convention
    // foundation as place_slot_type / the SliceIndex fat-element fix.
    //
    // Deliberately slice/DST-ONLY (a broader all-fat-kinds version regressed
    // 7 tests): TraitObject is
    // handled by its own branch above; RelOffset slots are 8B i64 offsets;
    // FatZoneMut deref is unexercised — left on the load path until a repro
    // says otherwise. A fat custom-DST reference (`&S<dyn Tr>`) is the same
    // pointer-to-pair value as a slice: `*r` over the `&&S<dyn Tr>` binder of
    // `match &opt { Some(r) => .. }` loaded the data half as the pair pointer.
    if (type && ref_repr_of(type) == RefReprKind::FatCustomDst)
        return ptr;
    auto pointee = logos_to_mlir(type);
    if (!pointee) pointee = builder_.getI32Type();
    return builder_.create<mlir::LLVM::LoadOp>(loc_, pointee, ptr);
}

// ---------------------------------------------------------------------------
// Function calls
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ECallView v, TypeRef ret_logos_type) {
    namespace ec = lir_schema::expr;
    std::string callee(v.callee());
    std::vector<lir_view::ExprRef> arg_refs;
    v.each_arg([&](lir_view::ExprRef ar){ arg_refs.push_back(ar); });
    std::vector<lir_view::ExprRef> arg_les;
    arg_les.reserve(arg_refs.size());
    for (auto& ar : arg_refs) {
        if (!ar) return nullptr;
        arg_les.push_back(ar);
    }
    auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();

    // ── Compiler intrinsics recognised by name ────────────────────────────────
    // wrapping_add / wrapping_sub / wrapping_mul — silent two's-complement
    // arithmetic that explicitly opts out of the runtime overflow trap on
    // `+`/`-`/`*`. Same signature as the built-in op; emits the silent
    // arith.* directly (B-ex-01).
    // After pkg-mangling and monomorphization the callee may take the
    // form `pkg$<name>__g__<sig>` or `<name>__g__<sig>` (or just bare
    // `<name>` pre-mono). Strip pkg prefix before matching.
    auto is_wrapping_intr = [&](std::string_view name) {
        auto dollar = callee.rfind('$');
        std::string_view suffix = (dollar == std::string::npos)
            ? std::string_view{callee}
            : std::string_view{callee}.substr(dollar + 1);
        return suffix == name ||
               (suffix.size() > name.size() + 4 &&
                suffix.compare(0, name.size(), name) == 0 &&
                suffix.compare(name.size(), 4, "__g_") == 0);
    };
    if (is_wrapping_intr("wrapping_add") || is_wrapping_intr("wrapping_sub") || is_wrapping_intr("wrapping_mul")) {
        std::string_view base_op =
            is_wrapping_intr("wrapping_add") ? "wrapping_add" :
            is_wrapping_intr("wrapping_sub") ? "wrapping_sub" : "wrapping_mul";
        if (arg_les.size() == 2) {
            auto a = gen_expr(arg_les[0]); if (!a) return nullptr;
            auto b = gen_expr(arg_les[1]); if (!b) return nullptr;
            // Coerce types so the arith op sees matching integer widths.
            if (a.getType() != b.getType()) {
                if (auto ai = mlir::dyn_cast<mlir::IntegerType>(a.getType())) {
                    if (auto bi = mlir::dyn_cast<mlir::IntegerType>(b.getType())) {
                        if (ai.getWidth() < bi.getWidth())
                            a = builder_.create<mlir::arith::ExtUIOp>(loc_, b.getType(), a);
                        else if (bi.getWidth() < ai.getWidth())
                            b = builder_.create<mlir::arith::ExtUIOp>(loc_, a.getType(), b);
                    }
                }
            }
            if (base_op == "wrapping_add")
                return builder_.create<mlir::arith::AddIOp>(loc_, a, b);
            if (base_op == "wrapping_sub")
                return builder_.create<mlir::arith::SubIOp>(loc_, a, b);
            return builder_.create<mlir::arith::MulIOp>(loc_, a, b);
        }
    }

    // ── Trait-object reconstruction intrinsics ────────────────────────────────
    // Both survive mono unfolded and are emitted here (vtables live in mlir-gen).
    // Prefix match: mono mangles a generic call by appending `__<typearg>` to
    // the callee (e.g. `__vtable_of__` → `__vtable_of____Dog`), keeping the
    // type_args on the node. Match the bare prefix; read T from type_args.
    auto match_intr = [&](std::string_view name) {
        // The synthesized callee is `__vtable_of__` / `__dyn_from_parts__`,
        // which mono mangles by APPENDING `__<typearg>` — so the name is always
        // a prefix at position 0. Check that first. A package-qualified callee
        // (hypothetically `pkg.path$name…`) is split on the FIRST `$` (package
        // paths are dotted and never contain `$`); the LAST `$` would land in
        // the middle of the mangled type-arg suffix (`$G4$u64$…$hs_…`) and lose
        // the prefix — the bug that made deeply-generic T (LeafNode<…>) miss.
        if (std::string_view{callee}.rfind(name, 0) == 0) return true;
        auto dollar = callee.find('$');
        if (dollar == std::string::npos) return false;
        return std::string_view{callee}.substr(dollar + 1).rfind(name, 0) == 0;
    };
    auto strip_quotes = [](std::string_view s) {
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
            return s.substr(1, s.size() - 2);
        return s;
    };
    // ADR 0060 D7: a `Type` value, T's document (mono substituted T); a generic constructor's by name.
    if (match_intr("__type_value_of__")) {
        auto tas = v.type_args(pool_impl());
        if (tas.empty() || !tas[0]) { bug_printf("__type_value_of__ without a type argument"); return nullptr; }
        return type_value_(tas[0], {}, 0, ret_logos_type);
    }
    if (match_intr("__generic_value_of__")) {
        if (arg_refs.size() != 2 || arg_refs[0].kind() != ec::Code::LitStr || arg_refs[1].kind() != ec::Code::LitInt) {
            bug_printf("__generic_value_of__ wants (name literal, arity literal)"); return nullptr;
        }
        return type_value_(nullptr, strip_quotes(lir_view::ELitStrView{arg_refs[0]}.value()),
                           lir_view::ELitIntView{arg_refs[1]}.value(), ret_logos_type);
    }
    // vtable_of::<Trait, T>() -> *const u8 : address of the static vtable for
    // `impl Trait for T`. arg[0] = trait name (lit_str); type_args[0] = concrete T.
    if (match_intr("__vtable_of__")) {
        std::string trait;
        if (!arg_refs.empty() && arg_refs[0].kind() == ec::Code::LitStr)
            trait = std::string(strip_quotes(lir_view::ELitStrView{arg_refs[0]}.value()));
        auto tas = v.type_args(pool_impl());
        if (trait.empty() || tas.empty() || !tas[0]) return nullptr;
        TypeRef T = tas[0];
        std::string vt_name =
            (T.kind() == LogosType::Kind::Struct ||
             T.kind() == LogosType::Kind::ZonedStruct)
                ? concrete_struct_name(T)
                : std::string(type_str(T));
        // `__vtable_of__::<T, A…>`: the trait's arguments after the type (a frozen `&dyn G<A…>`).
        return build_inline_vtable(trait, vt_name, T, {}, std::vector<TypeRef>(tas.begin() + 1, tas.end()));
    }
    // `__closure_fn_of__("<closure>")`: a closure cloned into a generic instance (a computed
    // const's fn pointer, A2), by the symbol mono gave it there; the instance emits it.
    if (match_intr("__closure_fn_of__")) {
        if (arg_refs.empty() || arg_refs[0].kind() != ec::Code::LitStr) return nullptr;
        return builder_.create<mlir::LLVM::AddressOfOp>(
            loc_, ptr_type(), std::string(strip_quotes(lir_view::ELitStrView{arg_refs[0]}.value())));
    }
    // dyn_from_parts::<Trait>(data, vtable) -> *mut dyn Trait : assemble a fat
    // {data, vtable} pair from raw halves. arg[0]=trait (lit_str, unused at
    // codegen — layout is uniform), arg[1]=data ptr, arg[2]=vtable ptr.
    if (match_intr("__dyn_from_parts__")) {
        if (arg_les.size() != 3) return nullptr;
        auto data_v  = gen_expr(arg_les[1]); if (!data_v)  return nullptr;
        auto vtable_v = gen_expr(arg_les[2]); if (!vtable_v) return nullptr;
        auto dyn_struct = dyn_llvm_type();
        auto alloca = create_entry_alloca(dyn_struct);
        if (!alloca) return nullptr;
        llvm::SmallVector<mlir::LLVM::GEPArg> idx0{int32_t(0), int32_t(0)};
        auto dp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), dyn_struct, alloca, idx0);
        builder_.create<mlir::LLVM::StoreOp>(loc_, data_v, dp);
        llvm::SmallVector<mlir::LLVM::GEPArg> idx1{int32_t(0), int32_t(1)};
        auto vp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), dyn_struct, alloca, idx1);
        builder_.create<mlir::LLVM::StoreOp>(loc_, vtable_v, vp);
        return alloca;
    }
    // __dyn_data__(a: &dyn Trait) -> *mut u8 : extract the DATA half (field 0)
    // of a `&dyn` fat pair — the inverse of __dyn_from_parts__. The operand is
    // normalised to a pointer-to-16-byte-storage by the SAME navigation that
    // vtable dispatch uses (dyn_storage_ptr), so it is correct in every
    // context — including a GENERIC body, where the naive `a as *const u8`
    // user-level cast mis-extracts (baghunt-any-primitive-dyn-and-downcast).
    // The foundation of `downcast_ref` in logos.lang.any.
    if (match_intr("__dyn_data__")) {
        if (arg_les.empty()) return nullptr;
        auto storage = dyn_storage_ptr(arg_les[0]);
        if (!storage) return nullptr;
        auto dyn_struct = dyn_llvm_type();
        llvm::SmallVector<mlir::LLVM::GEPArg> idx0{int32_t(0), int32_t(0)};
        auto dp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), dyn_struct, storage, idx0);
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), dp);
    }

    // After pkg-mangling, intrinsic names ship as
    // `std.lang.text$str_from_raw__f__pcst_u8__i64` etc. Strip pkg
    // prefix and the `__f__<sig>` / `__g__<sig>` suffix to recover
    // the bare name for matching against the known-intrinsic set.
    // ── A BUILTIN NAME IS NOT AN IDENTITY ─────────────────────────────────
    // Stripping the package to recover a bare name makes the 49 comparisons
    // below answer for WHOEVER OWNS THE SPELLING: a user package's
    // `fn popcount_u64` mangles to `cpop$popcount_u64__f__u64`, strips back to
    // `popcount_u64`, and the call becomes llvm.ctpop while the user's body is
    // emitted and never called. Same shape as ffo_canonical's package-stripping
    // canonical fallback.
    //
    // The bare slot belongs to the stdlib. A callee reaches an intrinsic match
    // only when it is UNMANGLED (compiler-spelled `popcount_u64`, or an
    // `extern fn` symbol like `logos_atomic_load32`, which names the very
    // runtime stub these ops replace) or mangled under a `logos.*` package —
    // all 192 stdlib packages are `logos.*` and no non-stdlib .logos in the
    // tree declares one. Mangled names carry `<module>.<package>$<base>`, e.g.
    // `logos_lang.logos.lang.str$str_from_raw__f__pcst_u8__i64`.
    // The package an intrinsic's name is read under: the link name's `$`
    // prefix, else a sema symbol's `pkg.` prefix (`logos.lang.str.str_from_raw
    // __f__…`, the declaration sema names the call by). Only the stdlib owns
    // intrinsic slots; a user package's same-named function is a function.
    const size_t pkg_cut = [&]() -> size_t {
        if (auto dollar = callee.rfind('$'); dollar != std::string::npos) return dollar;
        auto [pkg, rest] = mname::split_pkg(callee);
        return pkg.empty() ? std::string::npos : pkg.size();
    }();
    const bool intrinsic_slot_owned_by_stdlib = [&]() -> bool {
        if (pkg_cut == std::string::npos) return true;
        std::string_view pfx{callee.data(), pkg_cut};
        return pfx == "logos" || pfx.rfind("logos.", 0) == 0 ||
               pfx.find(".logos.") != std::string_view::npos;
    }();
    auto bare_intrinsic = [&]() -> std::string {
        // Empty is unmatchable — no intrinsic has the empty name.
        if (!intrinsic_slot_owned_by_stdlib) return std::string{};
        std::string_view body = (pkg_cut == std::string::npos)
            ? std::string_view{callee}
            : std::string_view{callee}.substr(pkg_cut + 1);
        if (auto p = body.find("__f__"); p != std::string::npos)
            return std::string(body.substr(0, p));
        if (auto p = body.find("__g__"); p != std::string::npos)
            return std::string(body.substr(0, p));
        return std::string(body);
    }();

    // logos-core 5.1: atomic intrinsics. Replace the assembly-stub call shape
    // (`logos_atomic_load32` / `_store32` / `_fetch_add32` / `_cas32` and the
    // 64-bit twins) with MLIR LLVM atomic ops carrying seq-cst ordering. On
    // x86 this generates the same machine code as the hand-written stubs in
    // `stdlib/rt/atomic_ops.S` (plain mov + LOCK-prefixed RMW), but the
    // ordering attribute carries through so non-x86 backends emit correct
    // dmb/lr-sc sequences. The stubs become dead code and link-time garbage-
    // collected; ABI-level ordering Send/Sync soundness lives in the MLIR op
    // rather than scattered in hand-written assembly.
    //
    // Note: the stdlib `_ordered` API variants (`load_ordered`,
    // `store_ordered`, etc.) currently route to the same primitives with the
    // Ordering arg discarded — the lowered MLIR op gets seq-cst regardless.
    // That's CONSERVATIVE (over-synchronizing): correctness preserved across
    // every Ordering value, performance leaves cycles on the table only for
    // Relaxed/Acquire/Release variants on weak-memory targets. Threading the
    // const Ordering value into a per-variant atomic-op attribute is a
    // separate follow-up (depends on Ordering enum const-evaluation).
    // §6.14: const-eval the Ordering arg when literal, else fall back
    // to seq_cst (conservative — always sound). The arg is an
    // ExprRef; if it's an EnumLit with enum_name="Ordering", read
    // its disc directly. The disc→AtomicOrdering map matches Rust's
    // std::sync::atomic::Ordering layout (Relaxed=0, Acquire=1,
    // Release=2, AcqRel=3, SeqCst=4).
    auto read_ordering_at = [&](size_t idx) -> mlir::LLVM::AtomicOrdering {
        if (idx >= arg_refs.size()) return mlir::LLVM::AtomicOrdering::seq_cst;
        auto er = arg_refs[idx];
        if (er.kind() == lir_schema::expr::Code::EnumLit) {
            auto ev = lir_view::EEnumLitView{er};
            // The atomic `Ordering` by identity: logos.lang.cmp declares an
            // `Ordering` too (ADR 0030 L0).
            if (type_is_lang_item(er.type(pool_impl()), "atomic_ordering")) {
                switch (ev.disc()) {
                    case 0: return mlir::LLVM::AtomicOrdering::monotonic;
                    case 1: return mlir::LLVM::AtomicOrdering::acquire;
                    case 2: return mlir::LLVM::AtomicOrdering::release;
                    case 3: return mlir::LLVM::AtomicOrdering::acq_rel;
                    case 4: return mlir::LLVM::AtomicOrdering::seq_cst;
                    default: break;
                }
            }
        }
        return mlir::LLVM::AtomicOrdering::seq_cst;
    };
    auto emit_atomic_load = [&](mlir::Type res_type, unsigned align,
                                mlir::LLVM::AtomicOrdering ord =
                                    mlir::LLVM::AtomicOrdering::seq_cst,
                                size_t expected_args = 1) -> mlir::Value {
        if (arg_les.size() != expected_args) return nullptr;
        auto ptr_v = gen_expr(arg_les[0]); if (!ptr_v) return nullptr;
        return builder_.create<mlir::LLVM::LoadOp>(
            loc_, res_type, ptr_v, align, /*isVolatile=*/false,
            /*isNonTemporal=*/false, /*isInvariant=*/false,
            /*isInvariantGroup=*/false, ord);
    };
    auto emit_atomic_store = [&](unsigned align,
                                 mlir::LLVM::AtomicOrdering ord =
                                     mlir::LLVM::AtomicOrdering::seq_cst,
                                 size_t expected_args = 2) -> mlir::Value {
        if (arg_les.size() != expected_args) return nullptr;
        auto ptr_v = gen_expr(arg_les[0]); if (!ptr_v) return nullptr;
        auto val_v = gen_expr(arg_les[1]); if (!val_v) return nullptr;
        builder_.create<mlir::LLVM::StoreOp>(
            loc_, val_v, ptr_v, align, /*isVolatile=*/false,
            /*isNonTemporal=*/false, /*isInvariantGroup=*/false, ord);
        return builder_.create<mlir::arith::ConstantIntOp>(
            loc_, /*value=*/0, /*width=*/32);
    };
    // Is the Ordering arg at `idx` a compile-time literal? (read_ordering_at
    // can't distinguish a runtime value from a literal SeqCst — both seq_cst.)
    auto ord_is_literal = [&](size_t idx) -> bool {
        if (idx >= arg_refs.size()) return false;
        auto er = arg_refs[idx];
        return er.kind() == lir_schema::expr::Code::EnumLit &&
               type_is_lang_item(er.type(pool_impl()), "atomic_ordering");
    };
    // T2-24: store with a RUNTIME Ordering (the `store_ordered` wrapper path,
    // where read_ordering_at would fall back to seq_cst). On x86-64 a seq_cst
    // store is `xchg` (a full barrier) while every weaker store is a plain
    // `mov` — the ONLY ordering that changes x86 store codegen. So branch on
    // the runtime ordering: SeqCst → seq_cst store, else → release store
    // (`release` soundly covers Relaxed too — a stronger ordering is always
    // sound). Loads / RMW / CAS are byte-identical across orderings on x86,
    // so they keep the plain seq_cst fallback (no branch worth its cost).
    auto emit_atomic_store_runtime =
        [&](unsigned align, size_t ord_idx, size_t expected_args) -> mlir::Value {
        if (arg_les.size() != expected_args) return nullptr;
        auto ptr_v = gen_expr(arg_les[0]); if (!ptr_v) return nullptr;
        auto val_v = gen_expr(arg_les[1]); if (!val_v) return nullptr;
        auto ord_v = gen_expr(arg_les[ord_idx]); if (!ord_v) return nullptr;
        auto ord_ty = mlir::dyn_cast<mlir::IntegerType>(ord_v.getType());
        auto emit_one = [&](mlir::LLVM::AtomicOrdering o) {
            builder_.create<mlir::LLVM::StoreOp>(
                loc_, val_v, ptr_v, align, /*isVolatile=*/false,
                /*isNonTemporal=*/false, /*isInvariantGroup=*/false, o);
        };
        if (!ord_ty) {  // not an integer disc — keep the sound seq_cst store
            emit_one(mlir::LLVM::AtomicOrdering::seq_cst);
            return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
        }
        auto sc_disc = builder_.create<mlir::arith::ConstantIntOp>(
            loc_, /*SeqCst=*/4, ord_ty.getWidth());
        auto is_sc = builder_.create<mlir::arith::CmpIOp>(
            loc_, mlir::arith::CmpIPredicate::eq, ord_v, sc_disc);
        auto* region = builder_.getBlock()->getParent();
        auto* sc_block    = new mlir::Block();
        auto* rel_block   = new mlir::Block();
        auto* merge_block = new mlir::Block();
        region->push_back(sc_block);
        region->push_back(rel_block);
        region->push_back(merge_block);
        builder_.create<mlir::cf::CondBranchOp>(loc_, is_sc, sc_block, rel_block);
        builder_.setInsertionPointToStart(sc_block);
        emit_one(mlir::LLVM::AtomicOrdering::seq_cst);
        builder_.create<mlir::cf::BranchOp>(loc_, merge_block);
        builder_.setInsertionPointToStart(rel_block);
        emit_one(mlir::LLVM::AtomicOrdering::release);
        builder_.create<mlir::cf::BranchOp>(loc_, merge_block);
        builder_.setInsertionPointToStart(merge_block);
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
    };
    auto emit_atomic_fetch_add = [&](mlir::Type res_type,
                                     mlir::LLVM::AtomicOrdering ord =
                                         mlir::LLVM::AtomicOrdering::seq_cst,
                                     size_t expected_args = 2) -> mlir::Value {
        if (arg_les.size() != expected_args) return nullptr;
        auto ptr_v = gen_expr(arg_les[0]); if (!ptr_v) return nullptr;
        auto val_v = gen_expr(arg_les[1]); if (!val_v) return nullptr;
        return builder_.create<mlir::LLVM::AtomicRMWOp>(
            loc_, mlir::LLVM::AtomicBinOp::add, ptr_v, val_v, ord);
    };
    auto emit_atomic_cas = [&](mlir::Type val_type,
                               mlir::LLVM::AtomicOrdering succ =
                                   mlir::LLVM::AtomicOrdering::seq_cst,
                               mlir::LLVM::AtomicOrdering fail =
                                   mlir::LLVM::AtomicOrdering::seq_cst,
                               size_t expected_args = 3) -> mlir::Value {
        if (arg_les.size() != expected_args) return nullptr;
        auto ptr_v = gen_expr(arg_les[0]); if (!ptr_v) return nullptr;
        auto exp_v = gen_expr(arg_les[1]); if (!exp_v) return nullptr;
        auto des_v = gen_expr(arg_les[2]); if (!des_v) return nullptr;
        auto cmpxchg = builder_.create<mlir::LLVM::AtomicCmpXchgOp>(
            loc_, ptr_v, exp_v, des_v, succ, fail);
        return builder_.create<mlir::LLVM::ExtractValueOp>(
            loc_, cmpxchg, mlir::ArrayRef<int64_t>{1});
    };
    // §5 Wave 9 — generic atomic RMW emit helper for swap, fetch_or,
    // fetch_and, fetch_xor, fetch_sub. The LLVM dialect's AtomicBinOp
    // enum maps directly onto the operation kind; all RMW variants
    // share the same signature shape (ptr, val) → old_value.
    auto emit_atomic_rmw = [&](mlir::LLVM::AtomicBinOp op,
                               mlir::Type res_type,
                               mlir::LLVM::AtomicOrdering ord =
                                   mlir::LLVM::AtomicOrdering::seq_cst,
                               size_t expected_args = 2) -> mlir::Value {
        if (arg_les.size() != expected_args) return nullptr;
        auto ptr_v = gen_expr(arg_les[0]); if (!ptr_v) return nullptr;
        auto val_v = gen_expr(arg_les[1]); if (!val_v) return nullptr;
        return builder_.create<mlir::LLVM::AtomicRMWOp>(
            loc_, op, ptr_v, val_v, ord);
    };
    // logos_prefetch_read(p): llvm.prefetch(p, read, locality 3, data) — a hint,
    // no result (the call's unit value is the atomic stores' constant 0).
    if (bare_intrinsic == "logos_prefetch_read" && arg_les.size() == 1) {
        auto p = gen_expr(arg_les[0]); if (!p) return nullptr;
        builder_.create<mlir::LLVM::Prefetch>(loc_, p, builder_.getI32IntegerAttr(0),
                                              builder_.getI32IntegerAttr(3), builder_.getI32IntegerAttr(1));
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, /*value=*/0, /*width=*/32);
    }
    if (bare_intrinsic == "logos_atomic_load32")
        if (auto v = emit_atomic_load(builder_.getI32Type(), 4)) return v;
    if (bare_intrinsic == "logos_atomic_load64")
        if (auto v = emit_atomic_load(builder_.getI64Type(), 8)) return v;
    if (bare_intrinsic == "logos_atomic_store32")
        if (auto v = emit_atomic_store(4)) return v;
    if (bare_intrinsic == "logos_atomic_store64")
        if (auto v = emit_atomic_store(8)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_add32")
        if (auto v = emit_atomic_fetch_add(builder_.getI32Type())) return v;
    if (bare_intrinsic == "logos_atomic_fetch_add64")
        if (auto v = emit_atomic_fetch_add(builder_.getI64Type())) return v;
    if (bare_intrinsic == "logos_atomic_cas32")
        if (auto v = emit_atomic_cas(builder_.getI32Type())) return v;
    if (bare_intrinsic == "logos_atomic_cas64")
        if (auto v = emit_atomic_cas(builder_.getI64Type())) return v;
    // §6.14 _ord variants — last arg is the Ordering enum value.
    if (bare_intrinsic == "logos_atomic_load32_ord")
        if (auto v = emit_atomic_load(builder_.getI32Type(), 4, read_ordering_at(1), 2)) return v;
    if (bare_intrinsic == "logos_atomic_load64_ord")
        if (auto v = emit_atomic_load(builder_.getI64Type(), 8, read_ordering_at(1), 2)) return v;
    if (bare_intrinsic == "logos_atomic_store32_ord")
        if (auto v = ord_is_literal(2) ? emit_atomic_store(4, read_ordering_at(2), 3)
                                       : emit_atomic_store_runtime(4, 2, 3)) return v;
    if (bare_intrinsic == "logos_atomic_store64_ord")
        if (auto v = ord_is_literal(2) ? emit_atomic_store(8, read_ordering_at(2), 3)
                                       : emit_atomic_store_runtime(8, 2, 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_add32_ord")
        if (auto v = emit_atomic_fetch_add(builder_.getI32Type(), read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_add64_ord")
        if (auto v = emit_atomic_fetch_add(builder_.getI64Type(), read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_cas32_ord")
        if (auto v = emit_atomic_cas(builder_.getI32Type(),
                                     read_ordering_at(3), read_ordering_at(4), 5)) return v;
    if (bare_intrinsic == "logos_atomic_cas64_ord")
        if (auto v = emit_atomic_cas(builder_.getI64Type(),
                                     read_ordering_at(3), read_ordering_at(4), 5)) return v;
    // §5 Wave 9 — RMW variants beyond fetch_add: swap (xchg), fetch_or,
    // fetch_and, fetch_xor, fetch_sub. Each has a 32-bit and 64-bit
    // form plus matching _ord overload taking the Ordering as the last
    // argument. compare_exchange_weak shares the same shape as the
    // regular CAS at the MLIR level — the weak vs strong distinction
    // matters only on platforms that can spuriously fail the strong
    // form; LLVM models both via the same op and the codegen picks the
    // weaker variant when the instruction follows a retry loop.
    using ABinOp = mlir::LLVM::AtomicBinOp;
    auto i32 = builder_.getI32Type();
    auto i64 = builder_.getI64Type();
    if (bare_intrinsic == "logos_atomic_swap32")
        if (auto v = emit_atomic_rmw(ABinOp::xchg, i32)) return v;
    if (bare_intrinsic == "logos_atomic_swap64")
        if (auto v = emit_atomic_rmw(ABinOp::xchg, i64)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_or32")
        if (auto v = emit_atomic_rmw(ABinOp::_or, i32)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_or64")
        if (auto v = emit_atomic_rmw(ABinOp::_or, i64)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_and32")
        if (auto v = emit_atomic_rmw(ABinOp::_and, i32)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_and64")
        if (auto v = emit_atomic_rmw(ABinOp::_and, i64)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_xor32")
        if (auto v = emit_atomic_rmw(ABinOp::_xor, i32)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_xor64")
        if (auto v = emit_atomic_rmw(ABinOp::_xor, i64)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_sub32")
        if (auto v = emit_atomic_rmw(ABinOp::sub, i32)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_sub64")
        if (auto v = emit_atomic_rmw(ABinOp::sub, i64)) return v;
    if (bare_intrinsic == "logos_atomic_cas_weak32")
        if (auto v = emit_atomic_cas(i32)) return v;
    if (bare_intrinsic == "logos_atomic_cas_weak64")
        if (auto v = emit_atomic_cas(i64)) return v;
    // _ord variants — last arg is the Ordering enum value.
    if (bare_intrinsic == "logos_atomic_swap32_ord")
        if (auto v = emit_atomic_rmw(ABinOp::xchg, i32, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_swap64_ord")
        if (auto v = emit_atomic_rmw(ABinOp::xchg, i64, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_or32_ord")
        if (auto v = emit_atomic_rmw(ABinOp::_or, i32, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_or64_ord")
        if (auto v = emit_atomic_rmw(ABinOp::_or, i64, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_and32_ord")
        if (auto v = emit_atomic_rmw(ABinOp::_and, i32, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_and64_ord")
        if (auto v = emit_atomic_rmw(ABinOp::_and, i64, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_xor32_ord")
        if (auto v = emit_atomic_rmw(ABinOp::_xor, i32, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_xor64_ord")
        if (auto v = emit_atomic_rmw(ABinOp::_xor, i64, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_sub32_ord")
        if (auto v = emit_atomic_rmw(ABinOp::sub, i32, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_fetch_sub64_ord")
        if (auto v = emit_atomic_rmw(ABinOp::sub, i64, read_ordering_at(2), 3)) return v;
    if (bare_intrinsic == "logos_atomic_cas_weak32_ord")
        if (auto v = emit_atomic_cas(i32, read_ordering_at(3), read_ordering_at(4), 5)) return v;
    if (bare_intrinsic == "logos_atomic_cas_weak64_ord")
        if (auto v = emit_atomic_cas(i64, read_ordering_at(3), read_ordering_at(4), 5)) return v;

    // asm!: the inline_asm lang item's call IS the inline assembly
    // (hir_lower.cpp asm_expansion: template, constraints, shape, inputs);
    // its value is the outputs that have a place (one, or a tuple). The
    // declared function is never called.
    if (bare_intrinsic == "__logos_asm") {
        if (arg_refs.size() < 3) return nullptr;
        auto text = [&](size_t i) -> std::string {
            if (arg_refs[i].kind() != ec::Code::LitStr) return {};
            return decode_str_lit_(std::string(lir_view::ELitStrView{arg_refs[i]}.value()));
        };
        const std::string tpl = text(0), cons = text(1), shape = text(2);
        const uint32_t flags = uint32_t(std::strtoul(shape.c_str(), nullptr, 10));
        const std::string outs = shape.substr(std::min(shape.find(':') + 1, shape.size()));
        const size_t n_place = size_t(std::count(outs.begin(), outs.end(), 'p'));
        std::vector<std::string> in_cons;   // the inputs' constraints: after the outputs, before the clobbers
        for (size_t b = 0; b <= cons.size(); ) {
            size_t e = cons.find(',', b);
            if (e == std::string::npos) e = cons.size();
            std::string c = cons.substr(b, e - b);
            if (!c.empty() && c[0] != '=' && c[0] != '~') in_cons.push_back(c);
            b = e + 1;
        }
        std::vector<mlir::Value> ins;
        for (size_t k = 3; k < arg_les.size(); ++k) {
            auto v = gen_expr(arg_les[k]);
            if (!v) return nullptr;
            ins.push_back(v);
        }
        std::vector<mlir::Type> place_tys;
        if (n_place == 1) place_tys.push_back(logos_to_mlir(ret_logos_type));
        else if (n_place > 1)
            for (auto et : TypeRef(ret_logos_type).tuple_elems()) place_tys.push_back(logos_to_mlir(et));
        if (place_tys.size() != n_place) return nullptr;
        for (auto t : place_tys) if (!t) return nullptr;
        std::vector<mlir::Type> res_tys;
        for (size_t i = 0, pj = 0; i < outs.size(); ++i) {
            if (outs[i] == 'p') res_tys.push_back(place_tys[pj++]);
            else if (outs[i] == 'b') res_tys.push_back(builder_.getIntegerType(8));
            else if (outs[i] == 'd') res_tys.push_back(builder_.getIntegerType(32));
            else {   // 't': the tied input's type
                mlir::Type tt = builder_.getIntegerType(64);
                for (size_t k = 0; k < in_cons.size() && k < ins.size(); ++k)
                    if (in_cons[k] == std::to_string(i)) tt = ins[k].getType();
                res_tys.push_back(tt);
            }
        }
        auto* ctx = builder_.getContext();
        mlir::Type res = res_tys.empty() ? mlir::Type{}
                       : res_tys.size() == 1 ? res_tys[0]
                       : mlir::LLVM::LLVMStructType::getLiteral(ctx, res_tys);
        auto dialect = mlir::LLVM::AsmDialectAttr::get(
            ctx, (flags & 64) ? mlir::LLVM::AsmDialect::AD_ATT : mlir::LLVM::AsmDialect::AD_Intel);
        // flags: 1 pure (no side effects), 32 nostack (no stack realignment), 16 noreturn
        auto op = builder_.create<mlir::LLVM::InlineAsmOp>(loc_, res, mlir::ValueRange(ins), tpl, cons,
                                                           !(flags & 1), !(flags & 32), dialect, mlir::ArrayAttr{});
        if (flags & 16) {
            builder_.create<mlir::LLVM::UnreachableOp>(loc_);
            auto* dead = new mlir::Block();
            builder_.getInsertionBlock()->getParent()->getBlocks().push_back(dead);
            builder_.setInsertionPointToStart(dead);
            return nullptr;
        }
        auto result_of = [&](size_t i) -> mlir::Value {
            if (res_tys.size() == 1) return op.getResult(0);
            return builder_.create<mlir::LLVM::ExtractValueOp>(loc_, op.getResult(0),
                                                               llvm::ArrayRef<int64_t>{int64_t(i)}).getResult();
        };
        if (n_place == 0) return nullptr;
        if (n_place == 1) {
            for (size_t i = 0; i < outs.size(); ++i) if (outs[i] == 'p') return result_of(i);
        }
        auto stype = tuple_llvm_type(ret_logos_type);
        if (!stype) return nullptr;
        auto slot = create_entry_alloca(stype);
        for (size_t i = 0, pj = 0; i < outs.size(); ++i) {
            if (outs[i] != 'p') continue;
            llvm::SmallVector<mlir::LLVM::GEPArg> gi{int32_t(0), int32_t(pj++)};
            auto fp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, slot, gi);
            builder_.create<mlir::LLVM::StoreOp>(loc_, result_of(i), fp);
        }
        return slot;
    }

    // str_from_raw(ptr: *const u8, len: usize) -> str
    // Constructs a str fat-pointer {ptr, len} on the stack, mirroring ELitStr.
    if (bare_intrinsic == "str__str_from_raw" || bare_intrinsic == "str_from_raw") {
        if (arg_les.size() == 2) {
            auto ptr_v = gen_expr(arg_les[0]); if (!ptr_v) return nullptr;
            auto len_v = gen_expr(arg_les[1]); if (!len_v) return nullptr;
            // ADR 0052 D8: a slice's data half is never null (`Option<&[T]>` is
            // 16 bytes, None = null data). A null `ptr` (`String::new()`'s
            // buffer) becomes the dangling `align as *const T`, as Rust's.
            uint64_t al = 1;
            if (TypeRef se = slice_pointee_of(ret_logos_type) ? seq_elem_of(ret_logos_type) : TypeRef{})
                al = std::max<uint64_t>(1, layout_of(se).align);
            {
                auto i64t = builder_.getI64Type();
                auto pi = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, i64t, ptr_v);
                auto z = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
                auto isnull = builder_.create<mlir::LLVM::ICmpOp>(loc_, mlir::LLVM::ICmpPredicate::eq, pi, z);
                auto dang = builder_.create<mlir::LLVM::IntToPtrOp>(
                    loc_, ptr_type(), builder_.create<mlir::arith::ConstantIntOp>(loc_, int64_t(al), 64));
                ptr_v = builder_.create<mlir::LLVM::SelectOp>(loc_, isnull, dang, ptr_v);
            }
            auto stype  = slice_llvm_type();
            auto alloca = create_entry_alloca(stype);
            llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
            auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, alloca, pi);
            builder_.create<mlir::LLVM::StoreOp>(loc_, ptr_v, pp);
            llvm::SmallVector<mlir::LLVM::GEPArg> li{int32_t(0), int32_t(1)};
            auto lp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, alloca, li);
            auto len_i64 = coerce_numeric(len_v, builder_.getIntegerType(64));
            builder_.create<mlir::LLVM::StoreOp>(loc_, len_i64, lp);
            return alloca;
        }
    }

    // Bitwise intrinsics on u64 — emit LLVM dialect ops.
    // popcount/ctlz/cttz return i64 from i64 input; truncate to i32 for u32 return.
    if (bare_intrinsic == "popcount_u64"        || bare_intrinsic == "leading_zeros_u64"  ||
        bare_intrinsic == "trailing_zeros_u64"  || bare_intrinsic == "bswap_u64"          ||
        bare_intrinsic == "bitreverse_u64") {
        if (arg_les.size() == 1) {
            auto v = gen_expr(arg_les[0]); if (!v) return nullptr;
            auto i64_ty = builder_.getIntegerType(64);
            auto i32_ty = builder_.getIntegerType(32);
            v = coerce_int(v, i64_ty);
            mlir::Value res;
            if (bare_intrinsic == "popcount_u64")
                res = builder_.create<mlir::LLVM::CtPopOp>(loc_, i64_ty, v);
            else if (bare_intrinsic == "leading_zeros_u64")
                res = builder_.create<mlir::LLVM::CountLeadingZerosOp>(
                    loc_, i64_ty, v, /*is_zero_poison=*/false);
            else if (bare_intrinsic == "trailing_zeros_u64")
                res = builder_.create<mlir::LLVM::CountTrailingZerosOp>(
                    loc_, i64_ty, v, /*is_zero_poison=*/false);
            else if (bare_intrinsic == "bswap_u64")
                res = builder_.create<mlir::LLVM::ByteSwapOp>(loc_, i64_ty, v);
            else // bitreverse_u64
                res = builder_.create<mlir::LLVM::BitReverseOp>(loc_, i64_ty, v);
            // popcount/ctlz/cttz: Logos return type is u32; truncate.
            if (bare_intrinsic == "popcount_u64"       ||
                bare_intrinsic == "leading_zeros_u64"  ||
                bare_intrinsic == "trailing_zeros_u64")
                res = coerce_int(res, i32_ty);
            return res;
        }
    }

    // pdep_u64 / pext_u64 — BMI2 parallel bit deposit/extract. ONE
    // caller-visible name; the TARGET picks the lowering (same discipline as
    // the sqrt→llvm.sqrt mapping below):
    //   target cpu has bmi2 → inline hardware intrinsic
    //                         (llvm.x86.bmi.pdep.64 / llvm.x86.bmi.pext.64)
    //   else                → call the runtime cpuid-dispatch fallback
    //                         logos_pdep_u64 / logos_pext_u64 (stdlib/rt/
    //                         bitops.c) — even "generic"-built binaries use
    //                         the hardware op on capable hosts.
    // target_has_bmi2_ is single-sourced with the TargetMachine cpu
    // (target_cpu_has_bmi2 in compile_pipeline.cpp), so ISel always accepts
    // what we emit here.
    // ADR 0053 N1: Rust's size_of_val / align_of_val. A value behind a fat reference is sized by its
    // metadata: a slice's length times its element, a `dyn`'s vtable slots (size 1, align 2), a custom
    // DST's sized prefix then its tail, rounded to the whole's alignment; the tail recursively (ADR 0055
    // D2, rustc's `size_and_align_of_dst`).
    if ((bare_intrinsic == "sizeof_val" || bare_intrinsic == "alignof_val") && arg_les.size() == 1) {
        using K = LogosType::Kind;
        TypeRef rt = arg_les[0].type(pool_impl());
        auto v = gen_expr(arg_les[0]);
        if (!v || !rt) return nullptr;
        auto i64t = builder_.getI64Type();
        auto c = [&](int64_t n) -> mlir::Value { return builder_.create<mlir::arith::ConstantIntOp>(loc_, n, 64); };
        const bool fat = fat_dst_(rt);
        if (!fat) {
            Layout l = layout_of(rt.pointee() ? TypeRef(rt.pointee()) : rt);
            return c(int64_t(bare_intrinsic == "sizeof_val" ? l.size : l.align));
        }
        if (v.getType() != ptr_type()) v = spill_to_alloca(v);
        llvm::SmallVector<mlir::LLVM::GEPArg> i1{int32_t(0), int32_t(1)};
        auto meta = builder_.create<mlir::LLVM::LoadOp>(loc_, i64t,
            builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), slice_llvm_type(), v, i1)).getResult();
        auto sa = size_align_of_val_(fat_dst_(rt) ? TypeRef(rt.pointee()) : rt, meta);
        if (!sa) return bug_null("size_of_val: no layout for `{}`", type_str(rt));
        return bare_intrinsic == "alignof_val" ? sa->second : sa->first;
    }
    // ADR 0060 R7: `type_of_val`. A `dyn`'s document is slot -1 of its vtable (ensure_vtable_global), as
    // the Itanium C++ ABI's type_info; a sized pointee's is type_of::<T>()'s.
    if (bare_intrinsic == "typeof_val" && arg_les.size() == 1) {
        TypeRef rt = arg_les[0].type(pool_impl());
        if (!rt) return nullptr;
        if (!dyn_pointee_of(rt))
            return type_value_(rt.pointee() ? TypeRef(rt.pointee()) : rt, {}, 0, ret_logos_type);
        auto v = gen_expr(arg_les[0]);
        if (!v) return nullptr;
        if (v.getType() != ptr_type()) v = spill_to_alloca(v);
        llvm::SmallVector<mlir::LLVM::GEPArg> i1{int32_t(0), int32_t(1)}, back{int32_t(-1)};
        auto vt = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
            builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), dyn_llvm_type(), v, i1)).getResult();
        mlir::Value d = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
            builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), ptr_type(), vt, back)).getResult();
        auto sit = ret_logos_type && TypeRef(ret_logos_type).kind() == LogosType::Kind::Struct ? find_struct_it(ret_logos_type) : struct_types_.end();
        if (sit == struct_types_.end() || !sit->second.llvm_type) return bug_null("typeof_val: the `Type` struct has no layout");
        auto alloca = create_entry_alloca(sit->second.llvm_type);
        auto gep = gep_field(alloca, sit->second, "d");
        if (!gep) return bug_null("typeof_val: `Type` has no field `d`");
        builder_.create<mlir::LLVM::StoreOp>(loc_, d, gep);
        return alloca;
    }
    // ADR 0055 D6: `ptr::drop_in_place`'s body, rustc's drop glue of `*p` by the pointee's metadata.
    if (bare_intrinsic == "drop_in_place_glue" && arg_les.size() == 1) {
        TypeRef rt = arg_les[0].type(pool_impl());
        auto v = gen_expr(arg_les[0]);
        if (!v || !rt) return nullptr;
        if (rt.kind() == LogosType::Kind::Ptr && !fat_dst_(rt)) {
            gen_drop_in_place_(v, rt.pointee(), {});
        } else {
            if (fat_dst_(rt)) rt = rt.pointee();   // a custom DST: dropped as its struct, by the pair's metadata
            if (v.getType() != ptr_type()) v = spill_to_alloca(v);
            llvm::SmallVector<mlir::LLVM::GEPArg> i0{int32_t(0), int32_t(0)}, i1{int32_t(0), int32_t(1)};
            gen_drop_in_place_(builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
                                   builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), slice_llvm_type(), v, i0)), rt,
                               builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(),
                                   builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), slice_llvm_type(), v, i1)));
        }
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
    }
    if (bare_intrinsic == "pdep_u64" || bare_intrinsic == "pext_u64") {
        if (arg_les.size() == 2) {
            const bool is_pdep = bare_intrinsic == "pdep_u64";
            auto x = gen_expr(arg_les[0]);
            if (!x) return nullptr;
            auto m = gen_expr(arg_les[1]);
            if (!m) return nullptr;
            auto i64_ty = builder_.getIntegerType(64);
            x = coerce_int(x, i64_ty);
            m = coerce_int(m, i64_ty);
            if (target_has_bmi2_) {
                auto op = builder_.create<mlir::LLVM::CallIntrinsicOp>(
                    loc_, i64_ty,
                    builder_.getStringAttr(is_pdep ? "llvm.x86.bmi.pdep.64"
                                                   : "llvm.x86.bmi.pext.64"),
                    mlir::ValueRange{x, m});
                return op.getResults();
            }
            const char* rt_name = is_pdep ? "logos_pdep_u64" : "logos_pext_u64";
            if (declared_fn_names_.insert(rt_name).second) {
                auto fn_type = builder_.getFunctionType({i64_ty, i64_ty}, {i64_ty});
                auto fn = mlir::func::FuncOp::create(builder_.getUnknownLoc(), rt_name, fn_type);
                fn.setPrivate();
                parent_mod.push_back(fn);
                mark_funcs_dirty();
            }
            auto rt_fn = parent_mod.lookupSymbol<mlir::func::FuncOp>(rt_name);
            if (!rt_fn) return nullptr;
            auto call = builder_.create<mlir::func::CallOp>(
                loc_, rt_fn, mlir::ValueRange{x, m});
            return call.getResult(0);
        }
    }

    // Check if this is a vararg extern fn (declared as llvm.func)
    if (vararg_fns_.count(callee)) {
        auto callee_fn = parent_mod.lookupSymbol<mlir::LLVM::LLVMFuncOp>(callee);
        if (!callee_fn) {
            bug_printf("undefined vararg function '%s'", callee.c_str());
            return nullptr;
        }
        llvm::SmallVector<mlir::Value> args;
        auto fn_type   = callee_fn.getFunctionType();
        auto fixed_inputs = fn_type.getParams();
        for (size_t i = 0; i < arg_les.size(); ++i) {
            auto v = gen_expr(arg_les[i]);
            if (!v) return nullptr;
            if (i < fixed_inputs.size()) v = coerce_numeric(v, fixed_inputs[i]);
            args.push_back(v);
        }
        mlir::Type ret_type = fn_type.getReturnType();
        bool is_void = mlir::isa<mlir::LLVM::LLVMVoidType>(ret_type);
        auto call = builder_.create<mlir::LLVM::CallOp>(
            loc_, fn_type, callee_fn.getName(), mlir::ValueRange(args));
        if (is_void) return nullptr;
        mlir::Value res = call.getResult();
        return res ? res : nullptr;
    }

    auto callee_fn  = find_func_op(parent_mod, callee);
    if (!callee_fn) {
        auto gpos = callee.find("__g__");
        if (gpos != std::string::npos)
            callee_fn = find_func_op(parent_mod, callee.substr(0, gpos));
        // Pkg-mangled generic call (`pkg$base__g__sig`) whose terminator
        // overload is registered under the bare name `base` (the first-
        // registered overload of a same-name pair stays bare when the
        // second one is generic — sema_collect's demote-rename only
        // fires for two non-generic overloads). Strip pkg + g-suffix
        // and retry.
        if (!callee_fn && gpos != std::string::npos) {
            auto dollar = callee.rfind('$', gpos);
            if (dollar != std::string::npos)
                callee_fn = find_func_op(parent_mod,
                    callee.substr(dollar + 1, gpos - dollar - 1));
        }
        // (A variadic template's empty-pack call is mono's to name: the
        // non-generic overload, Mono::clone_expr's Call case.)
        // ── SEPARATOR CLASS, JOIN DIRECTION — DELETED (#438, 2026-09-20) ──
        // Three fallbacks used to follow: `<callee>__g__` / `<callee>__f__`
        // prefix, `.<callee>__…` contains, `<callee>__` prefix. They matched a
        // candidate by composing text, so a miss on `foo` could land on `foo_`'s
        // function. They existed because mono sometimes wrote a callee that
        // equalled no emitted symbol, and each such producer is now named at
        // the source:
        //   - a concrete GENERIC instance's method (`SuccessorsIter$G2$…__next`)
        //     and a NON-generic owner's trait method reached through a bound
        //     (`A__f` for `inheritance_basic.A__f__f__ref_A`) — since ADR 0030
        //     S8 row 6 both are the impl's own method, read off the impl by
        //     Mono::trait_item_symbol_ (the composers that answered them,
        //     emitted_method_instance / declared_method_symbol, are deleted).
        // Measured with the arms disabled: L0 86/86, groups traits+iterators
        // 1007/1007, a 1101-test 10% sample of L1+L2 green. A miss now reaches
        // the R2 sink below and is reported, not bridged by luck.
    }
    if (!callee_fn) {
        if (::getenv("LOGOS_TRACE_CALL_MISS")) {
            std::fprintf(stderr, "[call-miss] '%s' — near-name FuncOps:\n",
                         callee.c_str());
            // ── SEPARATOR CLASS: AMBIGUOUS, BUT BENIGN BY PURPOSE ────────
            // This fragment is never used to resolve, name or emit anything;
            // it only widens/narrows a set of candidate names PRINTED under an
            // env-gated trace. A truncated fragment prints a SUPERSET — the
            // harmless direction. Do NOT "fix" this into a narrower filter.
            std::string frag = callee.substr(callee.rfind('$') + 1);
            if (auto us = frag.find("__"); us != std::string::npos)
                frag = frag.substr(0, us);
            parent_mod.walk([&](mlir::func::FuncOp fn) {
                if (fn.getName().contains(frag))
                    std::fprintf(stderr, "  %s\n", fn.getName().str().c_str());
            });
        }
        llvm::SmallVector<mlir::Value> args;
        for (size_t i = 0; i < arg_les.size(); ++i) {
            auto v = gen_expr(arg_les[i]);
            if (is_unit_arg_(arg_les[i])) continue;   // zero-width: effect only
            if (!v) return nullptr;
            args.push_back(v);
        }
        llvm::SmallVector<mlir::Type> result_types;
        if (ret_logos_type) {
            auto ret_mlir = logos_to_mlir(ret_logos_type);
            if (ret_mlir)
                result_types.push_back(ret_mlir);
        }
        auto call = builder_.create<mlir::func::CallOp>(
            loc_, callee, result_types, mlir::ValueRange(args));
        return call.getNumResults() > 0 ? call.getResult(0) : nullptr;
    }
    llvm::SmallVector<mlir::Value> args;
    auto param_types = callee_fn.getFunctionType().getInputs();
    // Look up Logos-level param types for dyn coercion
    auto fpit = fn_param_types_.find(callee);
    for (size_t i = 0; i < arg_les.size(); ++i) {
        mlir::Value v;
        // When the callee expects a pointer and the arg is an EFieldRead of an
        // inline-embedded struct, pass the field's GEP directly instead of
        // load+spill. This ensures mutations (e.g. &mut self.inner) write back
        // to the original struct, not a disconnected alloca copy.
        if (i < param_types.size() && param_types[i] == ptr_type() &&
            arg_refs[i].kind() == ec::Code::FieldRead) {
            lir_view::EFieldReadView frv{arg_refs[i]};
            std::string fr_field(frv.field());
            if (frv.receiver()) {
                auto [base_ptr, base_sname] = gen_recv_struct(frv.receiver());
                if (base_ptr && !base_sname.empty()) {
                    auto bit = struct_types_.find(base_sname);
                    if (bit != struct_types_.end()) {
                        auto gep = gep_field(base_ptr, bit->second, fr_field);
                        if (gep) {
                            for (auto& f : bit->second.fields) {
                                if (f.name == fr_field &&
                                    mlir::isa<mlir::LLVM::LLVMStructType>(f.type)) {
                                    v = gep;
                                    goto arg_push;
                                }
                            }
                        }
                    }
                }
            }
        }
        v = gen_expr(arg_les[i]);
        // A `()` argument is zero-width: its parameter takes no MLIR argument
        // (fn_sig), so it is evaluated for its effects and pushes nothing. The
        // callee's MLIR inputs are indexed by the arguments pushed so far.
        if (is_unit_arg_(arg_les[i])) continue;
        if (!v) return nullptr;
    arg_push:
        // Coerce concrete struct → &dyn Trait if param expects it.
        // Box<T> is laid out as { *mut T } so the box value *is* the data pointer;
        // use T as the vtable key so the impl on T (not Box<T>) is looked up.
        if (fpit != fn_param_types_.end() && i < fpit->second.size()) {
            auto param_lt = fpit->second[i];
            auto arg_lt = arg_refs[i].type(pool_impl());
            // G167-7: peel a `Box<TraitObject>` formal (and arg) so a concrete
            // `Box<Square>` passed where a generic param resolved to
            // `Box<dyn Shape>` (e.g. `Vec<Box<dyn Shape>>::push`) is unsize-
            // coerced into a fat `{data, vtable}` handle. Without peeling, the
            // formal looked like `Box<TraitObject>` (Struct), the check below
            // (bare TraitObject only) missed it, and a THIN handle was stored →
            // garbage vtable on later dispatch (SIGSEGV).
            TypeRef ptl = param_lt, alt = arg_lt;
            auto unbox = [](TypeRef& t){
                if (is_box(t))
                    t = TypeRef(t).type_args()[0];
            };
            unbox(ptl); unbox(alt);
            if (ptl && dyn_pointee_of(ptl) && alt && !dyn_pointee_of(alt)) {
                param_lt = ptl;  // use peeled trait object for trait_name below
                TypeRef vt_type = arg_lt;
                // C6-cc-09: `&T` / `&mut T` over a struct → &dyn Trait. The
                // ref value is already a data pointer at the LLVM level; unwrap
                // the pointee to look up the impl on T (not &T).
                if (TypeRef(vt_type).kind() == LogosType::Kind::Ref ||
                    TypeRef(vt_type).kind() == LogosType::Kind::MutRef)
                    vt_type = TypeRef(vt_type).pointee();
                if (is_box(vt_type))
                    vt_type = TypeRef(vt_type).type_args()[0];
                // If the source is a struct value (not a pointer) — applies to
                // bare-struct → &dyn (the original C6-cc-09 surface) — spill
                // so coerce_to_dyn has something to store as data ptr. Existing
                // Box-source path: the Box value is already a 1-field struct
                // whose payload is the data pointer, so the underlying LLVM
                // value flows verbatim; only spill when the source isn't a
                // ref/Box (i.e. genuine struct value).
                if (v.getType() != ptr_type() &&
                    TypeRef(arg_lt).kind() != LogosType::Kind::Ref &&
                    TypeRef(arg_lt).kind() != LogosType::Kind::MutRef &&
                    !is_box(arg_lt))
                    v = spill_to_alloca(v);
                // Key the vtable on the mono-mangled concrete name
                // (`Gen$G1$i64`), not the angle-bracket `type_str` form
                // (`Gen<i64>`), which never matches the registry (→ null
                // vtable → SIGSEGV; same root as G158-10).
                std::string vt_name =
                    (TypeRef(vt_type).kind() == LogosType::Kind::Struct ||
                     TypeRef(vt_type).kind() == LogosType::Kind::ZonedStruct)
                        ? concrete_struct_name(vt_type)
                        : type_str(vt_type);
                // Value model: an owning Box<dyn> arg is an inline value fat
                // pair (heap=false), just like a borrowed &dyn — the callee
                // drops it by value (free data), no separate heap handle.
                // Pass the unwrapped concrete type (`vt_type`, e.g. A) so the
                // vtable's drop_in_place slot runs the concrete destructor; an
                // empty concrete_ty here emits an EMPTY drop glue (slot 0 = no-op)
                // → the callee's drop frees the box but LEAKS the struct's
                // droppable fields (String etc.). The explicit `as Box<dyn>`
                // cast path already threads the concrete type; this implicit
                // call-arg coercion must too.
                v = coerce_to_dyn(v, std::string(dyn_pointee_of(param_lt).trait_name()), vt_name,
                                  vt_type, dyn_pointee_of(param_lt).pkg_name());
            }
        }
        if (const size_t ai = args.size(); ai < param_types.size()) {
            // A by-value aggregate / tagged-enum param has ptr SSA repr
            // (logos_to_mlir → ptr; the value lives in storage). When the arg
            // arrives as a VALUE — a struct, or a niche-packed enum word (i64,
            // e.g. an WAny read straight from `*zoned` storage) — spill it to an
            // alloca and pass the pointer, matching the callee's ptr param.
            // (Previously only structs spilled; a scalar niche word fell to
            // coerce_numeric, which can't make a ptr → arg/param type mismatch.)
            bool param_tagged_enum =
                (fpit != fn_param_types_.end() && i < fpit->second.size() &&
                 fpit->second[i] &&
                 TypeRef(fpit->second[i]).kind() == LogosType::Kind::Enum &&
                 resolve_tagged_enum(
                     std::string(TypeRef(fpit->second[i]).enum_name()),
                     fpit->second[i]) != nullptr);
            if (v.getType() != param_types[ai] &&
                param_types[ai] == ptr_type() &&
                v.getType() != ptr_type() &&
                (mlir::isa<mlir::LLVM::LLVMStructType>(v.getType()) ||
                 // an ARRAY value too (arrays are passed by pointer): `v.push(p[i])`
                 // with `T = [i64; 2]` handed the loaded array to a ptr param.
                 mlir::isa<mlir::LLVM::LLVMArrayType>(v.getType()) || param_tagged_enum))
                v = spill_to_alloca(v);
            else if (v.getType() != ptr_type())
                v = coerce_numeric(v, param_types[ai], arg_refs[i].type(pool_impl()));
        }
        args.push_back(v);
    }
    // Lower well-known libm math externs to their LLVM intrinsic (sqrt → sqrtsd,
    // etc.). Two wins: no libcall overhead, and — crucially — an opaque call in
    // a loop body blocks LLVM's unroller/vectorizer (n-body's pairwise force loop
    // stays rolled with `call sqrt`, but fully unrolls once it's `llvm.intr.sqrt`,
    // ~1.9× fewer instructions). Gated on the exact extern name + a (f64)->f64
    // shape + the callee being declaration-only (an FFI extern, not a user fn of
    // the same name). Matches rustc (f64::sqrt → llvm.sqrt) and clang's
    // -fno-math-errno: the intrinsic drops libm's errno-on-domain-error, which
    // Logos's math wrappers do not rely on.
    if (args.size() == 1 && callee_fn.isExternal() &&
        mlir::isa<mlir::Float64Type>(args[0].getType()) &&
        callee_fn.getFunctionType().getNumResults() == 1 &&
        mlir::isa<mlir::Float64Type>(callee_fn.getFunctionType().getResult(0))) {
        mlir::Value a = args[0];
        mlir::Type t = a.getType();
        // Recognize either the raw libm extern (`extern fn sqrt`) OR the
        // logos.lang.math wrapper (`sqrt_f64` etc.) — the wrapper is an opaque
        // cross-archive `declare` at the call site, so matching the extern alone
        // would not help user code (the wrapper call still blocks unrolling).
        bool math_pkg = callee.find("logos.lang.math$") != std::string::npos;
        auto is = [&](const char* raw, const char* wrap) {
            return callee == raw ||
                   (math_pkg && callee.find(std::string("$") + wrap + "__") != std::string::npos);
        };
        if (is("sqrt",  "sqrt_f64"))  return builder_.create<mlir::LLVM::SqrtOp>(loc_, t, a);
        if (is("fabs",  "abs_f64"))   return builder_.create<mlir::LLVM::FAbsOp>(loc_, t, a);
        if (is("floor", "floor_f64")) return builder_.create<mlir::LLVM::FFloorOp>(loc_, t, a);
        if (is("ceil",  "ceil_f64"))  return builder_.create<mlir::LLVM::FCeilOp>(loc_, t, a);
        if (is("trunc", "trunc_f64")) return builder_.create<mlir::LLVM::FTruncOp>(loc_, t, a);
        if (is("round", "round_f64")) return builder_.create<mlir::LLVM::RoundOp>(loc_, t, a);
        if (callee == "rint")         return builder_.create<mlir::LLVM::RintOp>(loc_, t, a);
    }
    auto call = builder_.create<mlir::func::CallOp>(loc_, callee_fn, args);
    return call.getNumResults() > 0 ? call.getResult(0) : nullptr;
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EMethodCallView v, TypeRef ret_logos_type) {
    std::string method(v.method());
    std::string tag_system(v.tag_system());
    std::string resolved_type(v.resolved_type());
    std::string resolved_symbol(v.resolved_symbol());
    int32_t     vtable_index = v.vtable_index();
    auto recv_ref = v.receiver();
    if (!recv_ref) return nullptr;
    TypeRef recv_t = recv_ref.type(pool_impl());

    std::vector<lir_view::ExprRef>    arg_refs;
    v.each_arg([&](lir_view::ExprRef ar){ arg_refs.push_back(ar); });
    std::vector<lir_view::ExprRef> arg_les;
    arg_les.reserve(arg_refs.size());
    for (auto& ar : arg_refs) {
        if (!ar) return nullptr;
        arg_les.push_back(ar);
    }

    if (method == "as_offset" && recv_t) {
        bool recv_is_anyval =
            is_anyval(recv_t) ||
            ((recv_t.kind() == LogosType::Kind::Ptr ||
              recv_t.kind() == LogosType::Kind::Ref ||
              recv_t.kind() == LogosType::Kind::MutRef) &&
             recv_t.pointee() && is_anyval(recv_t.pointee()));
        if (recv_is_anyval) {
            auto recv = gen_expr(recv_ref);
            if (!recv) return nullptr;
            if (recv.getType() == ptr_type())
                return builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI32Type(), recv);
            return coerce_numeric(recv, builder_.getI32Type());
        }
    }
    // (Removed: the `__smartptr_dyn_clone__` handler. After the B3 stage-2b
    // flip, Rc<dyn>/Arc<dyn> are structs whose .clone()/clone_ref run the real
    // generic body — the repr-aware marker is no longer emitted by sema.)
    if (!tag_system.empty())
        return gen_tagged_dispatch(v, ret_logos_type);
    // G168-A (g6/g2): a `&dyn Trait` receiver is a TraitObject; a `&(dyn Trait)`
    // (`Ref<TraitObject>`) routes to the same vtable dispatch (gen_dyn_dispatch
    // loads the handle once).
    if (recv_t && vtable_index >= 0 &&
        (dyn_pointee_of(recv_t) || recv_t.kind() == LogosType::Kind::Struct ||
         ((recv_t.kind() == LogosType::Kind::Ref ||
           recv_t.kind() == LogosType::Kind::MutRef) && recv_t.pointee() && dyn_pointee_of(recv_t.pointee()))))
        return gen_dyn_dispatch(v, ret_logos_type);
    // Primitive receiver fast-path: when the receiver isn't a struct
    // but `resolved_symbol` is supplied, emit a direct func.call to
    // that symbol. The receiver gets auto-ref'd to match the impl's
    // `&self` shape. Used by sema-time chain expansion for variadic-
    // tuple impls (Phase 3 of `[[baghunt-variadic-tuple-impl]]`).
    if (!resolved_symbol.empty() && recv_t) {
        // ⚠ This gate is the COMPLEMENT of what `gen_recv_struct` can name,
        // written as a list — and a list drifts. `usize` / `isize` are DISTINCT
        // kinds from u64/i64 and were missing, so `(str, usize)`'s Debug chain
        // lost its `usize` element call and the enclosing `return` with it
        // (tests/logos/pass/deem_rel_col_hashable, silent, exit 0). Write the
        // predicate as the complement it actually is, so a NEW scalar kind is
        // covered the day it is added; and the fall-through below now REPORTS
        // rather than returning null, so a kind this still misses is a red
        // compile and not a vanished call.
        auto k = recv_t.kind();
        using K = LogosType::Kind;
        bool primitive_recv =
            !(k == K::Struct || k == K::ZonedStruct ||
              k == K::TaggedPtr || k == K::Ref ||
              k == K::MutRef || k == K::Ptr ||
              k == K::TypeVar || k == K::AssocType || k == K::Error ||
              k == K::ImplTrait || k == K::ConstVar || k == K::CfgSlotType ||
              k == K::Never);
        // A reference whose referent is not a nominal type `gen_recv_struct` can
        // name (`&&Foo` for `impl Tr for &Foo { fn m(&self) }`, `&i32`,
        // `&(A, B)`, `&[T; N]`, `&Option<T>`, `&fn(A) -> R`, `&mut` a fn item or a closure —
        // every fn VALUE kind, as a blanket `impl<F: FnMut(char) -> bool> Tr for F`
        // reaches them): the receiver sema
        // shaped is the self argument as it stands.
        if ((k == K::Ref || k == K::MutRef) && recv_t.pointee()) {
            auto pk2 = TypeRef(recv_t.pointee()).kind();
            if (pk2 == K::Ref || pk2 == K::MutRef || pk2 == K::Ptr || is_primitive_scalar_kind(pk2) ||
                pk2 == K::Tuple || pk2 == K::Array || pk2 == K::UnsizedSlice ||
                pk2 == K::Enum || LogosType::is_fn_value_kind(pk2) || pk2 == K::Closure || pk2 == K::Void ||
                pk2 == K::UnsizedDyn)
                primitive_recv = true;
        }
        // ADR 0043 D1: a trait object whose call names an impl of its form
        // (`impl<T: ?Sized> Clone for &T` at T = `dyn Tr`) passes as it stands; a fat custom-DST reference (`&S<dyn Tr>`, ADR 0055 D2) too: the callee's `&self` is the pair.
        if (fat_dst_(recv_t)) primitive_recv = true;
        // A `str` receiver is `[u8]` — NOT a struct, so `gen_recv_struct`
        // below returns an empty type name and the whole method call lowers to
        // NOTHING, silently. Measured: `fmt_debug_to_string::<(i64,str,i64)>`
        // SIGSEGV'd, because the synthesized tuple-Debug chain's `str` element
        // call vanished and took the enclosing `return` with it — in the
        // SHIPPED stdlib archive, at compile exit 0. The gate here was a
        // hand-maintained LIST OF KINDS; the real condition is "the receiver is
        // not a struct and `resolved_symbol` names the exact callee".
        if (primitive_recv) {
            auto parent_mod = builder_.getBlock()->getParent()
                              ->getParentOfType<mlir::ModuleOp>();
            auto callee_fn = find_func_op(parent_mod, resolved_symbol);
            if (callee_fn && k == K::Void) {
                // `impl Tr for ()`: the unit receiver has no value. It is
                // evaluated for its effects; a `&self` gets a dummy slot (a unit
                // is never read), and a callee taking no self argument gets none.
                (void)gen_expr(recv_ref);
                auto fnty = callee_fn.getFunctionType();
                const size_t want = fnty.getNumInputs();
                llvm::SmallVector<mlir::Value> all_args;
                if (want == arg_les.size() + 1)
                    all_args.push_back(create_entry_alloca(builder_.getI8Type()));
                for (auto& le : arg_les) {
                    auto av = gen_expr(le);
                    if (is_unit_arg_(le)) continue;   // zero-width: effect only (see gen_call)
                    if (!av) return nullptr;
                    if (all_args.size() < want)
                        av = coerce_to_param_abi(av, fnty.getInput(all_args.size()), le.type(pool_impl()), le.type(pool_impl()));
                    all_args.push_back(av);
                }
                auto call = builder_.create<mlir::func::CallOp>(loc_, callee_fn, all_args);
                return call.getNumResults() > 0 ? call.getResult(0) : nullptr;
            }
            if (callee_fn) {
                auto recv_val = gen_expr(recv_ref);
                if (!recv_val) return nullptr;
                // The self-argument's SHAPE is read off the CALLEE's signature,
                // never assumed: `impl Debug for i64` takes `&self` as a
                // pointer (spill the scalar), `impl Debug for str` takes it as
                // the 16-byte fat slice BY VALUE (load it). Deriving this from
                // the callee is what keeps a new receiver kind from silently
                // producing a shape mismatch.
                auto fnty = callee_fn.getFunctionType();
                mlir::Type p0 = fnty.getNumInputs() ? fnty.getInput(0) : mlir::Type{};
                mlir::Value self_arg = recv_val;
                if (p0 && recv_val.getType() != p0) {
                    if (p0 == ptr_type()) {
                        // Auto-ref: spill scalar to alloca + pass alloca ptr.
                        // Mirrors the gen_expr_kind(EAddrOfTempView) scalar path.
                        auto recv_t_mlir = logos_to_mlir(recv_t);
                        if (!recv_t_mlir) recv_t_mlir = recv_val.getType();
                        auto recv_slot = create_entry_alloca(recv_t_mlir);
                        builder_.create<mlir::LLVM::StoreOp>(loc_, recv_val, recv_slot);
                        self_arg = recv_slot;
                    } else if (recv_val.getType() == ptr_type()) {
                        // The receiver is a pointer to its storage and the
                        // callee wants the value (fat slice / small aggregate).
                        self_arg = builder_.create<mlir::LLVM::LoadOp>(
                            loc_, p0, recv_val);
                    }
                }
                llvm::SmallVector<mlir::Value> all_args;
                all_args.push_back(self_arg);
                for (auto& le : arg_les) {
                    auto av = gen_expr(le);
                    if (is_unit_arg_(le)) continue;   // zero-width: effect only (see gen_call)
                    if (!av) return nullptr;
                    // Each argument in its parameter's ABI (a by-value aggregate is passed by pointer).
                    if (all_args.size() < fnty.getNumInputs())
                        av = coerce_to_param_abi(av, fnty.getInput(all_args.size()), le.type(pool_impl()), le.type(pool_impl()));
                    all_args.push_back(av);
                }
                auto call = builder_.create<mlir::func::CallOp>(
                    loc_, callee_fn, all_args);
                if (call.getNumResults() > 0) return call.getResult(0);
                return nullptr;
            }
        }
    }
    // A fat zone-mut receiver: the method's `self: &mut T` is ITSELF fat, so pass
    // the full fat value (the inner ptr-to-{data,zone} pair), not the peeled data
    // half — gen_recv_struct(self) inside the callee re-peels it for field access.
    bool recv_is_fat_zone =
        recv_t && ref_repr_of(TypeRef(recv_t)) == RefReprKind::FatZoneMut;
    auto [ptr, tname] = recv_is_fat_zone ? gen_recv_struct_inner(recv_ref)
                                         : gen_recv_struct(recv_ref);
    // A receiver no arm above takes and no struct names: the call would vanish
    // with its statement (a blanket impl's method on `&mut <closure>` did,
    // silently, exit 0). Unresolved is a malfunction, never a dropped call.
    if (!ptr || tname.empty())
        return bug_null("method call `{}`: receiver of type `{}` reached the struct path "
                        "without a struct (resolved symbol `{}`)",
                        method, recv_t ? type_str(recv_t) : std::string("?"), resolved_symbol);
    // ⚠ NOT strip_struct_pkg (task #99): the compiler-synthesised AnyVal has no
    // package, so its mlir key IS the bare "AnyVal"; a user `struct AnyVal` keys
    // as "<pkg>.AnyVal" and must not be spilled into an i32 slot.
    if (tname == "AnyVal" && ptr.getType() != ptr_type()) {
        auto slot = create_entry_alloca(builder_.getI32Type());
        builder_.create<mlir::LLVM::StoreOp>(loc_, coerce_numeric(ptr, builder_.getI32Type()), slot);
        ptr = slot;
    }
    // ADR 0030 S8 row 5: the callee is the symbol sema / mono RECORDED on the
    // call (`resolved_symbol`); nothing composes `<Type>__<method>` or scans
    // function names by suffix any more. A symbol with no FuncOp is a miss,
    // accounted below (a dead instantiation, or a dropped live effect the
    // statement level reports).
    std::string callee_name = resolved_symbol;
    auto parent_mod  = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    mlir::func::FuncOp callee_fn = callee_name.empty() ? mlir::func::FuncOp{}
                                                       : find_func_op(parent_mod, callee_name);
    if (callee_name.empty()) callee_name = tname + "__" + method + " (no recorded callee)";
    if (!callee_fn) {
        // Suppress noise from the known method-generic-trait-default
        // mono limitation (baghunt CP-cm-12 family): when a trait default
        // method calls another method-level generic method (e.g.
        // `Iterator::reduce` calling `.fold::<Item>(...)`), mono doesn't
        // always synthesize the call-site's `__g__<arg>` instance for
        // unused concrete instantiations. The unreached call site below
        // would refer to a missing FuncOp; since it's not actually
        // dispatched (the enclosing fn is itself a dead instantiation),
        // staying silent keeps build output readable. Set
        // LOGOS_MLIR_DEBUG_UNDEF=1 to re-enable for diagnosis.
        if (std::getenv("LOGOS_MLIR_DEBUG_UNDEF"))
            std::fprintf(stderr, "mlir_gen: method '%s' not found\n", callee_name.c_str());
        // Account for the miss even while staying quiet: the STATEMENT level
        // decides whether this was a dead instantiation (harmless) or a live
        // effect being dropped (a miscompile). See method_lower_misses_.
        ++method_lower_misses_;
        last_method_miss_ = callee_name;
        return nullptr;
    }
    llvm::SmallVector<mlir::Value> args;
    args.push_back(ptr);
    auto param_types = callee_fn.getFunctionType().getInputs();
    // G167-7: Logos-level param types of the (mono'd) callee, for concrete→dyn
    // coercion. Keyed by the mangled symbol; index 0 is `self`, so arg i maps
    // to param i+1.
    // Look up by the RESOLVED FuncOp name (carries the `__g__<arg-mangle>`
    // generic-instance suffix), not the un-suffixed callee_name base.
    auto m_fpit = fn_param_types_.find(callee_fn.getName().str());
    // A fat zone-mut receiver (`&mut T`) passed to a method whose `self` is THIN
    // (`&self`, a read method) must be peeled to its data half — the callee
    // expects a plain pointer, not the {data,zone} pair. A `&mut self` (fat)
    // method keeps the full pair. (self is param index 0.)
    if (recv_is_fat_zone && m_fpit != fn_param_types_.end() && !m_fpit->second.empty() &&
        ref_repr_of(m_fpit->second[0]) != RefReprKind::FatZoneMut)
        args[0] = repr_data(RefReprKind::FatZoneMut, args[0]);
    if (m_fpit != fn_param_types_.end() && !m_fpit->second.empty() && zero_width_param_(m_fpit->second[0]))
        args.clear();                             // a by-value zero-width `self` has no input (see gen_call)
    for (size_t i = 0; i < arg_les.size(); ++i) {
        auto val = gen_expr(arg_les[i]);
        if (is_unit_arg_(arg_les[i])) continue;   // zero-width: effect only (see gen_call)
        if (!val) return nullptr;
        size_t pi = i + 1;                        // the Logos param (0 = self)
        const size_t ai = args.size();            // the MLIR input it binds
        // G167-7: a concrete `Box<T>` / `&T` / struct argument passed where the
        // (mono'd) param is a trait object — possibly a GENERIC param `T` later
        // bound to `Box<dyn Trait>` (e.g. `Vec<Box<dyn Shape>>::push`) — must be
        // unsize-coerced into a fat `{data, vtable}` handle. The method-call
        // path previously skipped this entirely (only the free-fn path coerced),
        // so a thin `Box<Square>` was stored and later dispatch read a garbage
        // vtable → SIGSEGV. Mirrors the free-fn coercion; also peels a
        // `Box<TraitObject>` formal to its inner TraitObject.
        if (m_fpit != fn_param_types_.end() && pi < m_fpit->second.size()) {
            auto param_lt = m_fpit->second[pi];
            auto arg_lt   = arg_refs[i].type(pool_impl());
            TypeRef ptl = param_lt;
            if (is_box(ptl))
                ptl = TypeRef(ptl).type_args()[0];
            TypeRef alt = arg_lt;
            if (is_box(alt))
                alt = TypeRef(alt).type_args()[0];
            if (ptl && dyn_pointee_of(ptl) && alt && !dyn_pointee_of(alt)) {
                TypeRef vt_type = arg_lt;
                if (TypeRef(vt_type).kind() == LogosType::Kind::Ref ||
                    TypeRef(vt_type).kind() == LogosType::Kind::MutRef)
                    vt_type = TypeRef(vt_type).pointee();
                if (is_box(vt_type))
                    vt_type = TypeRef(vt_type).type_args()[0];
                if (val.getType() != ptr_type() &&
                    TypeRef(arg_lt).kind() != LogosType::Kind::Ref &&
                    TypeRef(arg_lt).kind() != LogosType::Kind::MutRef &&
                    !is_box(arg_lt))
                    val = spill_to_alloca(val);
                std::string vt_name =
                    (TypeRef(vt_type).kind() == LogosType::Kind::Struct ||
                     TypeRef(vt_type).kind() == LogosType::Kind::ZonedStruct)
                        ? concrete_struct_name(vt_type)
                        : type_str(vt_type);
                // Value model: owning Box<dyn> arg = inline value fat pair.
                if (auto fat = coerce_to_dyn(val, std::string(dyn_pointee_of(ptl).trait_name()),
                                             vt_name, {}, dyn_pointee_of(ptl).pkg_name())) {
                    args.push_back(fat);
                    continue;
                }
            }
        }
        if (ai < param_types.size()) {
            // See gen_call: a by-value aggregate / tagged-enum param is ptr-repr;
            // spill a value arg (struct OR niche-enum word i64) to alloca so the
            // pointer matches the callee param (else a scalar niche word would
            // hit coerce_numeric, which can't make a ptr → type mismatch).
            bool param_tagged_enum =
                (m_fpit != fn_param_types_.end() && pi < m_fpit->second.size() &&
                 m_fpit->second[pi] &&
                 TypeRef(m_fpit->second[pi]).kind() == LogosType::Kind::Enum &&
                 resolve_tagged_enum(
                     std::string(TypeRef(m_fpit->second[pi]).enum_name()),
                     m_fpit->second[pi]) != nullptr);
            if (val.getType() != param_types[ai] &&
                param_types[ai] == ptr_type() &&
                val.getType() != ptr_type() &&
                (mlir::isa<mlir::LLVM::LLVMStructType>(val.getType()) ||
                 mlir::isa<mlir::LLVM::LLVMArrayType>(val.getType()) || param_tagged_enum))
                val = spill_to_alloca(val);
            else
                val = coerce_numeric(val, param_types[ai], arg_refs[i].type(pool_impl()));
        }
        args.push_back(val);
    }
    auto call = builder_.create<mlir::func::CallOp>(loc_, callee_fn, args);
    return call.getNumResults() > 0 ? call.getResult(0) : nullptr;
}

// ---------------------------------------------------------------------------
// Field / index reads
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EFieldReadView v, TypeRef type) {
    if (!v.receiver()) return nullptr;
    TypeRef recv_ty = v.receiver().type(pool_impl());
    std::string field{v.field()};
    if (TypeRef rt(recv_ty); field == "raw" && rt) {
        bool is_anyval_v = is_anyval(recv_ty);
        bool is_anyval_ptr = (rt.kind() == LogosType::Kind::Ptr ||
                              rt.kind() == LogosType::Kind::Ref ||
                              rt.kind() == LogosType::Kind::MutRef) &&
                             rt.pointee() &&
                             is_anyval(rt.pointee());
        if (is_anyval_v || is_anyval_ptr) {
            auto recv = gen_expr(v.receiver());
            if (!recv) return nullptr;
            if (recv.getType() == ptr_type())
                return builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI32Type(), recv);
            return coerce_numeric(recv, builder_.getI32Type());
        }
    }
    auto [ptr, sname] = gen_recv_struct(v.receiver());
    if (!ptr || sname.empty()) return nullptr;
    auto& info = struct_types_[sname];
    auto gep   = gep_field(ptr, info, field);
    if (!gep) {
        if (std::getenv("LOGOS_GEP_ABORT"))
            std::fprintf(stderr, "field-read: recv struct '%s' field '%s' unregistered\n",
                         sname.c_str(), std::string(field).c_str());
        return nullptr;
    }
    // A Slice/custom-DST-ref field is stored INLINE as a 16-byte fat
    // pair, but the value convention elsewhere is a POINTER to that storage —
    // return the field address rather than loading the pair by value (mirrors
    // the inline struct/enum element convention in EIndexRead). RefRepr (Phase
    // 3): the storage->compute conversion for the always-16B-fat subset is
    // repr_materialize (returns the slot today; a future zoned-ref field would
    // convert its self-relative offset to an absolute ptr right here). A Tuple
    // is aggregate-inline (same slot convention, not a ref). TraitObject is
    // EXCLUDED — a dyn field read carries a by-value 16B aggregate (the load
    // branch below), a context-dependent dyn convention kept off this path.
    if (TypeRef rt(type); rt) {
        auto rk = field_repr(sname, rt);   // zoned2: a thin ptr field reads self-relative
        if (rk == RefReprKind::FatCustomDst || rk == RefReprKind::FatZoneMut ||
            rk == RefReprKind::RelOffset)
            return repr_materialize(rk, gep);  // RelOffset: slot + load_i64(slot)
        if (tuple_like_(rt))
            return gep;
    }
    for (auto& f : info.fields)
        if (f.name == field)
            return builder_.create<mlir::LLVM::LoadOp>(loc_, f.type, gep);
    return nullptr;
}

// The base of `recv.field[i]` — ONE computation for the read and the address
// (write) paths: the field's own storage when it holds the elements, the
// loaded pointer when it holds a pointer to them (`*T`, a thin `&[T; N]`); and
// the element type to stride by (an inline struct / tagged enum pointee
// strides by its footprint). {null, null} when the receiver is not a struct.
std::pair<mlir::Value, mlir::Type> MLIRGenImpl::field_index_base_(lir_view::EFieldReadView frv,
                                                                 TypeRef field_t, TypeRef elem_t) {
    auto fr_recv = frv.receiver();
    if (!fr_recv) return {};
    auto [struct_ptr, sname] = gen_recv_struct(fr_recv);
    if (!struct_ptr || sname.empty()) return {};
    auto field_ptr = gep_field(struct_ptr, struct_types_[sname], std::string(frv.field()));
    if (!field_ptr) return {};
    mlir::Type et;
    mlir::Value base = field_ptr;
    if (field_holds_array_ptr_(field_t)) {
        base = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), field_ptr);
        TypeRef rpt = field_t.pointee();
        if (rpt && (rpt.kind() == LogosType::Kind::Struct || rpt.kind() == LogosType::Kind::ZonedStruct)) {
            auto sit = find_struct_it(rpt);
            if (sit != struct_types_.end()) et = sit->second.llvm_type;
        }
        // A `*mut Enum` buffer (a `Vec<Enum>`'s `self.ptr`) strides by the
        // inline {disc,payload} footprint.
        if (!et && rpt && rpt.kind() == LogosType::Kind::Enum)
            if (auto* te = resolve_tagged_enum(std::string(rpt.enum_name()), rpt); te && te->llvm_type)
                et = te->llvm_type;
    }
    if (!et) et = logos_to_mlir(elem_t);
    if (!et) et = builder_.getI32Type();
    return {base, et};
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EIndexReadView v, TypeRef type) {
    namespace ec = lir_schema::expr;
    auto recv_ref = v.receiver();
    auto idx_ref  = v.index();
    if (!recv_ref || !idx_ref) return nullptr;
    TypeRef recv_t = recv_ref.type(pool_impl());
    TypeRef idx_t  = idx_ref.type(pool_impl());

    mlir::Value arr_ptr;
    mlir::Type  elem_type;

    switch (place_kind_(recv_ref)) {
    case ec::Code::VarRef: {
        std::string name((*var_name_of_(recv_ref)));
        // Ref/ptr-to-array param (`v: &[T; N]`): the var's SSA value IS the
        // pointer to the array (== &elem[0]), so index it directly with the
        // element stride — mirror the `(*v)[i]` (DEREF) path's `default:` case.
        // Without this the else-branch below uses subscript_elem_type(name),
        // which returns the whole-array slot type and loads the array.
        if (recv_t &&
            (recv_t.kind() == LogosType::Kind::Ref ||
             recv_t.kind() == LogosType::Kind::MutRef ||
             recv_t.kind() == LogosType::Kind::Ptr) &&
            recv_t.pointee() &&
            recv_t.pointee().kind() == LogosType::Kind::Array) {
            arr_ptr   = gen_expr(recv_ref);
            elem_type = logos_to_mlir(type);
            if (!elem_type) elem_type = builder_.getI32Type();
            break;
        }
        // Module constant carrying an array literal — re-materialise the
        // value as a fresh on-stack alloca, walk into it like a normal
        // local. The const's TypeRef is what drives elem_type.
        if (auto* cv = resolve_const_(name)) {
            arr_ptr = gen_expr(cv->value());
            if (!arr_ptr) return nullptr;
            // A value that is no array literal (a call a metacall program still runs, a frozen
            // value's read) arrives as the array itself: spill it, as an array rvalue is.
            if (mlir::isa<mlir::LLVM::LLVMArrayType>(arr_ptr.getType())) arr_ptr = spill_to_alloca(arr_ptr);
            TypeRef ct = cv->type(pool_impl());
            if (ct && TypeRef(ct).elem()) {
                elem_type = logos_to_mlir(TypeRef(ct).elem());
            }
            break;
        }
        // `p[i]` over a `*const/*mut dyn Trait` (Ptr<TraitObject>): p holds a
        // pointer-INTO-storage (e.g. `HashMap::get → *const Box<dyn>`); each slot
        // is an 8-byte dyn handle. Stride by `ptr` and load the handle. (`p[0]`
        // is the index form of `*p`; mirrors the EDeref ptr-to-handle LOAD.)
        if (recv_t && recv_t.kind() == LogosType::Kind::Ptr && recv_t.pointee() &&
            dyn_pointee_of(recv_t.pointee())) {
            arr_ptr   = gen_expr(recv_ref);
            elem_type = ptr_type();
            break;
        }
        auto lpit = var_local_ptrs_.find(name);
        if (lpit != var_local_ptrs_.end()) {
            auto alloca = get_subscript_ptr(name);
            arr_ptr   = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), alloca);
            elem_type = lpit->second;
        } else if (recv_t && recv_t.kind() == LogosType::Kind::Ptr &&
                   recv_t.pointee() && !fat_dst_(recv_t) &&
                   (recv_t.pointee().kind() == LogosType::Kind::Struct ||
                    recv_t.pointee().kind() == LogosType::Kind::ZonedStruct)) {
            auto cname = concrete_struct_name(recv_t.pointee());
            auto sit   = struct_types_.find(cname);
            if (sit != struct_types_.end()) {
                auto sc = scope_.find(name);
                if (sc != scope_.end()) {
                    arr_ptr   = sc->second;
                    elem_type = sit->second.llvm_type;
                }
            }
            if (!arr_ptr) {
                arr_ptr   = get_subscript_ptr(name);
                elem_type = subscript_elem_type(name);
            }
        } else {
            arr_ptr   = get_subscript_ptr(name);
            elem_type = subscript_elem_type(name);
        }
        break;
    }
    case ec::Code::IndexRead: {
        // Nested index `matrix[i][j]` (and deeper, `cube[i][j][k]`): the address
        // of the receiver place `matrix[i]` is computed RECURSIVELY by
        // gen_lvalue_addr (G163-2b); the outer GEP below then strides into it by
        // the result element type. (The old one-level form gen_expr'd a 2-deep
        // receiver, loading the inner array BY VALUE → bad GEP base → crash.)
        if (auto a = gen_lvalue_addr(recv_ref)) {
            arr_ptr   = a;
        } else if ((arr_ptr = gen_expr(recv_ref)) && mlir::isa<mlir::LLVM::LLVMArrayType>(arr_ptr.getType())) {
            // No place under it (`YY[1][0]`, `YY` a `const`): index the receiver's
            // value, spilled, as the `default:` arm indexes an array rvalue.
            arr_ptr = spill_to_alloca(arr_ptr);
        }
        elem_type = logos_to_mlir(type);
        if (!elem_type) elem_type = builder_.getI32Type();
        break;
    }
    case ec::Code::FieldRead: {
        // Field index read: the field holds the elements or a pointer to them.
        std::tie(arr_ptr, elem_type) = field_index_base_(lir_view::EFieldReadView{recv_ref}, recv_t, type);
        if (!arr_ptr) {
            arr_ptr   = gen_expr(recv_ref);
            elem_type = logos_to_mlir(type);
            if (!elem_type) elem_type = builder_.getI32Type();
        }
        break;
    }
    default:
        arr_ptr   = gen_expr(recv_ref);
        elem_type = logos_to_mlir(type);
        if (!elem_type) elem_type = builder_.getI32Type();
        // An array RVALUE (`mk()[1]`, `o.unwrap()[1]`) arrives as the array
        // value, not its address: spill it to a temporary to index it.
        if (arr_ptr && mlir::isa<mlir::LLVM::LLVMArrayType>(arr_ptr.getType()))
            arr_ptr = spill_to_alloca(arr_ptr);
        break;
    }

    auto idx = gen_expr(idx_ref);
    if (!idx || !arr_ptr) return nullptr;
    // Bounds: a static array length, or a slice local's {ptr, len} pair.
    {
        mlir::Value blen = array_len_of_type(recv_t, arr_ptr);
        if (!blen && slice_ref_pointee_of(recv_t) &&
            bool(var_name_of_(recv_ref))) {
            std::string bn((*var_name_of_(recv_ref)));
            if (var_slice_.count(bn))
                if (auto sc = scope_.find(bn); sc != scope_.end()) blen = slice_len_of_pair(sc->second);
        }
        index_bounds_check(idx, idx_t, blen);
    }
    bool idx_unsigned = idx_t && LogosType::is_unsigned_repr_kind(idx_t.kind());
    if (idx_unsigned && idx.getType() != builder_.getI64Type())
        idx = builder_.create<mlir::arith::ExtUIOp>(loc_, builder_.getI64Type(), idx);
    // Cluster A: a struct-typed element of an ARRAY is stored INLINE
    // (sizeof(Struct) per slot — see gen_arr_lit / gen_struct_lit). The
    // FieldRead / IndexRead / default cases above set elem_type =
    // logos_to_mlir(type) = `ptr` for a struct result, which both mis-strides
    // the GEP (8 vs sizeof) and skips the inline-struct return branch below
    // → reading `h.items[i]` (struct element) loaded pointer-bits / SIGSEGV.
    // Use the inline struct slot type. Slices/Vec use a pointer element
    // convention, so restrict to array / field-array (non-slice) receivers.
    if (type && (TypeRef(type).kind() == LogosType::Kind::Struct ||
                 TypeRef(type).kind() == LogosType::Kind::ZonedStruct) &&
        !slice_ref_pointee_of(recv_t)) {
        if (auto st = place_slot_type(type);
            st && mlir::isa<mlir::LLVM::LLVMStructType>(st))
            elem_type = st;
    }
    // Enum value-repr: a TAGGED enum element is stored INLINE (sizeof(Enum) per
    // slot — array, Vec buffer `*mut T`, etc). Stride by the inline {disc,payload}
    // footprint and return the slot address (value-repr = ptr-to-storage). This
    // is what makes `Vec<Enum>::get`'s `self.ptr[i]` and `[Enum;N][i]` correct.
    if (type && TypeRef(type).kind() == LogosType::Kind::Enum) {
        if (auto* te = resolve_tagged_enum(std::string(TypeRef(type).enum_name()), type);
            te && te->llvm_type)
            elem_type = te->llvm_type;
    }
    // Closure element: the capture struct is stored INLINE (ADR 0053 D1).
    // Stride by its footprint and return the slot ADDRESS.
    if (type && TypeRef(type).kind() == LogosType::Kind::Closure)
        if (auto ct = tuple_llvm_type(type)) elem_type = ct;
    // TraitObject element (`&dyn`/`*dyn`/`dyn`): the 16-byte {data,vtable} pair
    // is stored INLINE (uniform fat model — same as a slice/closure element).
    // Stride by the pair footprint and return the slot ADDRESS (a dyn value IS
    // a pointer to its fat pair), not an 8-byte load of the data half. This is
    // what makes `Vec<&dyn>::get`/`p[i]` over a `*mut T` buffer correct.
    if (type && dyn_pointee_of(type))
        elem_type = dyn_llvm_type();
    // A slice (`[&str; N]`) or custom-DST reference element: its {data, meta} pair inline,
    // as a TraitObject's; stride by it and return the slot ADDRESS. A borrowed-slice
    // RECEIVER of a borrowed-slice element keeps the pointer-element convention.
    if (type && ref_repr_of(type) == RefReprKind::FatCustomDst &&
        !(slice_ref_pointee_of(type) && slice_ref_pointee_of(recv_t)))
        elem_type = slice_llvm_type();
    // Tuple element is stored INLINE by value (Rust layout) in array/Vec buffers;
    // stride by the full tuple aggregate and return the slot ADDRESS (a tuple
    // value IS a pointer to its storage), not an 8-byte load. (`Vec<(i64,i64)>`.)
    if (type && TypeRef(type).kind() == LogosType::Kind::Tuple)
        if (auto tt = tuple_llvm_type(type)) elem_type = tt;
    llvm::SmallVector<mlir::LLVM::GEPArg> indices{idx};
    auto gep = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), elem_type, arr_ptr, indices);
    // Inline struct slot: array element IS the struct (sizeof(Struct) per
    // slot). Downstream code consumes structs by pointer, so return the
    // slot address rather than loading the aggregate.
    if (elem_type && mlir::isa<mlir::LLVM::LLVMStructType>(elem_type))
        return gep;
    return builder_.create<mlir::LLVM::LoadOp>(loc_, elem_type, gep);
}

// ---------------------------------------------------------------------------
// Struct / array / tuple literals
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EStructLitView v, TypeRef) {
    return gen_struct_lit(v);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EArrLitView v, TypeRef type) {
    mlir::Type elem_type = builder_.getI32Type();
    if (type) {
        // Derive slot type from the whole-array conversion so struct elements
        // get inline LLVM struct slots (sizeof(Struct) per slot).
        if (auto arr_t = mlir::dyn_cast_or_null<mlir::LLVM::LLVMArrayType>(
                logos_to_mlir(type))) {
            elem_type = arr_t.getElementType();
        } else if (TypeRef(type).elem()) {
            auto et = logos_to_mlir(TypeRef(type).elem());
            if (et) elem_type = et;
        }
    }
    return gen_arr_lit(v, elem_type, type ? TypeRef(type).elem() : TypeRef(nullptr));
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ETupleLitView v, TypeRef type) {
    auto stype = tuple_llvm_type(type);
    const std::vector<TypeRef> elems_t = tuple_like_elems_(type);   // a closure's are its captures
    if (!stype) return nullptr;
    // Allocate tuple on stack, store each element via GEP.
    auto alloca = create_entry_alloca(stype);
    uint32_t i = 0;
    bool ok = true;
    v.each_elem([&](lir_view::ExprRef er) {
        if (!ok) return;
        if (!er) { ok = false; return; }
        auto val = gen_expr(er);
        if (!val) {
            // A `()` element has no value and a zero-sized slot: nothing to
            // store (its side effects, if any, were emitted by gen_expr).
            TypeRef et = (i < elems_t.size())
                             ? elems_t[i] : TypeRef(nullptr);
            if (et && TypeRef(et).kind() == LogosType::Kind::Void) { ++i; return; }
            ok = false; return;
        }
        // The element slot type from the tuple layout. A Struct/ZonedStruct
        // element is embedded INLINE (tuple_llvm_type), so its slot is an
        // LLVMStructType, but gen_expr returns the struct BY POINTER. Load the
        // aggregate value and store it into the slot (a value copy) rather than
        // storing the 8-byte pointer into the inline slot — which under-filled
        // larger structs and forced ETupleIndex to compensate with a bogus
        // `load ptr` read (G156-2 / G154-4 prerequisite). Mirrors the inline
        // struct-FIELD path in gen_struct_lit.
        mlir::Type slot_ty;
        if (auto sst = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(stype);
            sst && i < sst.getBody().size())
            slot_ty = sst.getBody()[i];
        // `(&dyn Trait, …)` — the tuple slot is the 16-byte {data,vtable} fat
        // pair (tuple_llvm_type/TraitObject arm), but the element EXPRESSION may
        // still be a thin `&Concrete`: no dyn coercion happens at aggregate
        // construction. Without this arm the thin pointer falls into the
        // inline-aggregate branch below and a 16-byte load is issued against an
        // 8-byte object — the vtable half is stack garbage and `t.0.method()`
        // SIGSEGVs. Same unsize coercion gen_arr_lit applies per array element
        // and gen_struct_lit per `&dyn` field.
        // The slot type itself is asked (`&dyn Tr`, `*const dyn Tr`: a pointer to `dyn Tr`).
        TypeRef dyn_elem = (i < elems_t.size())
                               ? elems_t[i]
                               : TypeRef(nullptr);
        if (dyn_elem && dyn_pointee_of(dyn_elem)) {
            // ONE spelling of the unsize, shared with the enum-payload sites and
            // the struct-field array path: the bespoke peel-and-coerce this arm
            // used to carry was a second implementation of it.
            val = coerce_value_to_dyn_if_needed(val, dyn_elem, er.type(pool_impl()));
            // `val` now points at the fat pair; memcpy it INTO the slot (an
            // 8-byte store would leave the vtable half uninitialised). The WIDTH
            // comes from `logos_abi_byte_size` of the slot type — the same one
            // source the enum-payload inline memcpy above uses — not from a
            // second hard-coded `16` beside coerce_to_dyn's.
            if (val.getType() == ptr_type()) {
                llvm::SmallVector<mlir::LLVM::GEPArg> didx{int32_t(0), int32_t(i)};
                auto dgep = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(),
                                                              stype, alloca, didx);
                std::unordered_set<std::string> seen;
                auto sz = builder_.create<mlir::LLVM::ConstantOp>(
                    loc_, builder_.getI64Type(),
                    builder_.getI64IntegerAttr(
                        (int64_t)logos_abi_byte_size(dyn_elem, seen)));
                builder_.create<mlir::LLVM::MemcpyOp>(loc_, dgep, val, sz,
                                                      /*isVolatile=*/false);
                ++i;
                return;
            }
        }
        if (slot_ty && (mlir::isa<mlir::LLVM::LLVMStructType>(slot_ty) ||
                        mlir::isa<mlir::LLVM::LLVMArrayType>(slot_ty)) &&
            val.getType() == ptr_type()) {
            // Inline aggregate element (struct OR array): gen_expr returns it BY
            // POINTER; load the aggregate value and store it into the inline slot
            // (storing the pointer would under-fill the slot — G158-4 nested).
            val = builder_.create<mlir::LLVM::LoadOp>(loc_, slot_ty, val);
        } else if (elems_t[i]) {
            auto et = logos_to_mlir(elems_t[i]);
            if (et) val = coerce_numeric(val, et);
        }
        llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(i)};
        auto gep = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, alloca, idx);
        builder_.create<mlir::LLVM::StoreOp>(loc_, val, gep);
        ++i;
    });
    if (!ok) return nullptr;
    return alloca;
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ETupleIndexView v, TypeRef type) {
    if (!v.receiver()) return nullptr;
    TypeRef recv_type = v.receiver().type(pool_impl());
    auto recv = gen_expr(v.receiver());
    if (!recv) return nullptr;
    // Auto-deref: if receiver is &(tuple) or &mut(tuple), use pointee for GEP type.
    // recv is already a pointer to the tuple (passed as ptr in calling convention).
    if (recv_type && TypeRef(recv_type).pointee() &&
        TypeRef(recv_type).pointee().kind() == LogosType::Kind::Tuple &&
        (TypeRef(recv_type).kind() == LogosType::Kind::Ref ||
         TypeRef(recv_type).kind() == LogosType::Kind::MutRef ||
         TypeRef(recv_type).kind() == LogosType::Kind::Ptr))
        recv_type = TypeRef(recv_type).pointee();
    auto stype = tuple_llvm_type(recv_type);
    if (!stype) return nullptr;
    auto elem_mlir = logos_to_mlir(type);
    if (!elem_mlir) return nullptr;
    // G144-6: a call returning a tuple by value yields an SSA struct aggregate
    // (not a pointer); GEP requires a pointer, so spill it to a stack slot
    // first — mirrors the struct-field-on-call-result path.
    if (recv.getType() != ptr_type())
        recv = spill_to_alloca(recv);
    llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(v.index())};
    auto gep = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, recv, idx);
    // A Struct/ZonedStruct element is embedded INLINE (tuple_llvm_type) and a
    // struct value is represented BY its address (logos_to_mlir(Struct) == ptr).
    // Return the element GEP — the struct pointer — rather than `load`ing the
    // struct's first field as if the element were a scalar pointer (which fed
    // callees a bogus receiver → SIGSEGV when `t.0` was passed by value).
    // Now consistent with gen_tuple_lit's inline aggregate store. Mirrors
    // struct-field reads. Other kinds (scalars, enums-as-heap-ptr, nested
    // tuples stored as ptr) keep the load.
    if (TypeRef et(type); et && (et.kind() == LogosType::Kind::Struct ||
                                 et.kind() == LogosType::Kind::ZonedStruct))
        return gep;
    // Enum value-repr: a TAGGED enum tuple element is INLINE — its value IS the
    // GEP address (one level, like a Struct). Return it (no load).
    if (TypeRef et(type); et && et.kind() == LogosType::Kind::Enum &&
        resolve_tagged_enum(std::string(et.enum_name()), et))
        return gep;
    // A fat-pair element is INLINE (tuple_llvm_type); its value convention is the
    // GEP address (pointer to the pair), like a Struct element — don't load it.
    if (fat_pair_value_(type))
        return gep;
    // Nested tuple element is now embedded INLINE (tuple_llvm_type); its value is
    // the GEP address (a tuple value is a pointer to its storage), like a struct
    // element — return it, don't load an 8-byte ptr from the inline slot.
    if (tuple_like_(type))
        return gep;
    // An array element is inline too, and an array value is its address (the
    // by-pointer aggregate ABI): `t.0[0]` GEPs into it. Loading it produced an
    // `!llvm.array` SSA value that the index GEP cannot take.
    if (TypeRef et(type); et && et.kind() == LogosType::Kind::Array)
        return gep;
    return builder_.create<mlir::LLVM::LoadOp>(loc_, elem_mlir, gep);
}

// ---------------------------------------------------------------------------
// Cast
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ECastView v, TypeRef type) {
    if (!v.operand()) return nullptr;
    TypeRef op_ty = v.operand().type(pool_impl());
    // The exit-code gate's specimen (mlir_gen_exit_code_gate.sh): sema's cast
    // table admits only casts this function lowers, so no program reaches the
    // unsupported arm at the end; the probe sends a supported one there, to
    // prove the report still reaches the exit code.
    if (logos::probe::on("mlircastfault"))
        return bug_null("unsupported cast: probe mlircastfault routed this cast to the unsupported arm");
    if (op_ty && TypeRef(op_ty).kind() == LogosType::Kind::FnItem && type &&
        TypeRef(type).kind() != LogosType::Kind::FnItem) {   // fn item -> its address
        if (!gen_expr(v.operand())) return nullptr;
        auto a = fn_item_addr_(std::string(TypeRef(op_ty).struct_name()));
        auto it = a ? mlir::dyn_cast<mlir::IntegerType>(logos_to_mlir(type)) : nullptr;
        return it ? builder_.create<mlir::LLVM::PtrToIntOp>(loc_, it, a).getResult() : a;
    }
    if (type && TypeRef(type).kind() == LogosType::Kind::FnPtr && op_ty &&
        TypeRef(op_ty).kind() == LogosType::Kind::Closure) {
        if (!gen_expr(v.operand())) return nullptr;
        return closure_fnptr_thunk_(op_ty);
    }
    std::string writ_build_fn(v.writ_build_fn());
    // ── Writ typed container cast: &[T] as <I32>[] → Writ. ──────────
    if (!writ_build_fn.empty()) {
        auto val = gen_expr(v.operand());
        if (!val) return nullptr;
        auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
        auto build_fn = find_pkg_func_(parent_mod, writ_rt::kTypedArrPkg, writ_build_fn);
        if (!build_fn) {
            bug_printf("'%s' not found — add 'use logos.mem.writ.ctr;'",
                         writ_build_fn.c_str());
            return nullptr;
        }
        // fix3: dispatch by function name prefix, not arg count — getNumArguments() is fragile
        // (any future 3-arg array builder would silently take the wrong path).
        if (writ_build_fn.rfind("writ_build_map_", 0) == 0 ||
            writ_build_fn.rfind("writ_build_map_", 0) == 0) {
            // Map source: alloca ptr to MapSliceI32 { &[i32], &[AnyVal] }.
            // Slice fields are stored INLINE (16-byte {ptr,len} fat pairs), so
            // the LLVM layout is { {ptr,i64}, {ptr,i64} } — keys_slice IS the
            // inline storage at field 0, vals_slice at field 1 (no pointer
            // indirection, unlike the pre-inline layout).
            auto stype = slice_llvm_type();  // { ptr, i64 }
            auto mtype = mlir::LLVM::LLVMStructType::getLiteral(
                builder_.getContext(), {stype, stype});
            // keys_slice = &field 0 (inline {ptr,len}); extract data ptr + len.
            llvm::SmallVector<mlir::LLVM::GEPArg> k0i{int32_t(0), int32_t(0)};
            auto keys_slice = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), mtype, val, k0i);
            llvm::SmallVector<mlir::LLVM::GEPArg> kdi{int32_t(0), int32_t(0)};
            auto kdp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, keys_slice, kdi);
            auto keys_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), kdp);
            llvm::SmallVector<mlir::LLVM::GEPArg> kli{int32_t(0), int32_t(1)};
            auto klp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, keys_slice, kli);
            auto len = builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getIntegerType(64), klp);
            // vals_slice = &field 1 (inline {ptr,len}); extract data ptr.
            llvm::SmallVector<mlir::LLVM::GEPArg> v0i{int32_t(0), int32_t(1)};
            auto vals_slice = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), mtype, val, v0i);
            llvm::SmallVector<mlir::LLVM::GEPArg> vdi{int32_t(0), int32_t(0)};
            auto vdp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, vals_slice, vdi);
            auto vals_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), vdp);
            auto call = builder_.create<mlir::func::CallOp>(
                loc_, build_fn, mlir::ValueRange{keys_ptr, vals_ptr, len});
            return call.getNumResults() > 0 ? call.getResult(0) : nullptr;
        }
        // Array source: alloca ptr to { ptr, i64 } (slice representation).
        // Extract data_ptr (field 0) and len (field 1).
        auto stype = slice_llvm_type();
        llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
        auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, val, pi);
        auto data_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), pp);
        llvm::SmallVector<mlir::LLVM::GEPArg> li{int32_t(0), int32_t(1)};
        auto lp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, val, li);
        auto len = builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getIntegerType(64), lp);
        auto call = builder_.create<mlir::func::CallOp>(
            loc_, build_fn, mlir::ValueRange{data_ptr, len});
        return call.getNumResults() > 0 ? call.getResult(0) : nullptr;
    }

    auto val    = gen_expr(v.operand());
    if (!val) return nullptr;
    return gen_cast_value_(val, op_ty, type);
}

mlir::Value MLIRGenImpl::gen_cast_value_(mlir::Value val, TypeRef op_ty, TypeRef type) {
    // ADR 0056 D4, rustc's CoerceUnsized of a struct of several fields, one of which changes type (`Box<A, X>` to
    // `Box<dyn Tr, X>`): the other fields move as they are, the changed one is cast.
    if (op_ty && type && (TypeRef(op_ty).kind() == LogosType::Kind::Struct) && TypeRef(type).kind() == LogosType::Kind::Struct &&
        TypeRef(op_ty).struct_name() == TypeRef(type).struct_name() && type_str(op_ty) != type_str(type)) {
        auto ss = struct_instance_(op_ty), ts = struct_instance_(type);
        auto si = struct_types_.find(mlir_struct_key(op_ty)), ti = struct_types_.find(mlir_struct_key(type));
        if (!ss.valid() || !ts.valid() || ss.fields().size() != ts.fields().size() || si == struct_types_.end() ||
            ti == struct_types_.end())
            return bug_null("the unsize of a struct reached a struct without its instance or layout");
        mlir::Value src = val.getType() == ptr_type() ? val : spill_to_alloca(val);
        auto out = create_entry_alloca(ti->second.llvm_type);
        for (size_t i = 0; i < ss.fields().size(); ++i) {
            const std::string fname(ss.fields()[i].name());
            auto fit = [&](const StructInfo& in) -> const FieldInfo* {
                for (auto& f : in.fields) if (f.name == fname) return &f;
                return nullptr;
            };
            const FieldInfo *sf_i = fit(si->second), *tf_i = fit(ti->second);
            if (!sf_i || !tf_i) continue;   // zero-sized: no storage
            TypeRef sf(ss.fields()[i].type(pool_impl())), tf(ts.fields()[i].type(pool_impl()));
            mlir::Value fv = builder_.create<mlir::LLVM::LoadOp>(loc_, sf_i->type, gep_field(src, si->second, fname));
            if (type_str(sf) != type_str(tf)) {
                if (!(fv = gen_cast_value_(fv, sf, tf))) return nullptr;
                if (fv.getType() == ptr_type() && tf_i->type != ptr_type())
                    fv = builder_.create<mlir::LLVM::LoadOp>(loc_, tf_i->type, fv);
            }
            builder_.create<mlir::LLVM::StoreOp>(loc_, fv, gep_field(out, ti->second, fname));
        }
        return out;
    }

    // ── Supertrait upcast: `&dyn Sub`/`dyn Sub` → `&dyn Super` ───────────
    // Source is a {data,vtable} fat pair for trait `Sub`; recover `Super`'s
    // vtable from the stored super-vtable-pointer slot that Sub's vtable
    // carries after its method slots (Rust trait-upcasting), and build a new
    // fat pair with the SAME data pointer. Sub==Super (identity dyn casts)
    // falls through to the no-op reinterpret below.
    if (type && op_ty) {
        TypeRef tgt(type), src(op_ty);
        TypeRef tgt_to = tgt, src_to = src;
        if ((tgt.kind() == LogosType::Kind::Ref || tgt.kind() == LogosType::Kind::MutRef) &&
            tgt.pointee()) tgt_to = tgt.pointee();
        if ((src.kind() == LogosType::Kind::Ref || src.kind() == LogosType::Kind::MutRef) &&
            src.pointee()) src_to = src.pointee();
        if (TypeRef o = dyn_pointee_of(tgt)) tgt_to = o;   // ADR 0055 D1: `*const dyn Sub` (a Box's field)
        if (TypeRef o = dyn_pointee_of(src)) src_to = o;
        auto is_obj = [](TypeRef t) {
            return t.kind() == LogosType::Kind::UnsizedDyn;
        };
        if (is_obj(tgt_to) && is_obj(src_to)) {
            auto ident = [](TypeRef t) {
                return t.pkg_name().empty() ? std::string(t.trait_name())
                                            : std::string(t.pkg_name()) + "::" + std::string(t.trait_name());
            };
            std::string sub = ident(src_to), super = ident(tgt_to);
            if (!sub.empty() && !super.empty() && sub != super) {
                int idx = -1;
                if (auto sit = trait_upcast_supers_.find(sub);
                    sit != trait_upcast_supers_.end())
                    for (size_t i = 0; i < sit->second.size(); ++i)
                        if (sit->second[i] == super) { idx = (int)i; break; }
                if (idx >= 0) {
                    size_t mcount = trait_method_names_.count(sub)
                        ? trait_method_names_[sub].size() : 0;
                    auto dyn_struct = dyn_llvm_type();
                    mlir::Value src_ptr = val;
                    if (mlir::isa<mlir::LLVM::LLVMStructType>(val.getType())) src_ptr = spill_to_alloca(val);
                    // data = field 0, vtable = field 1 of the source fat pair.
                    llvm::SmallVector<mlir::LLVM::GEPArg> i0{int32_t(0), int32_t(0)};
                    llvm::SmallVector<mlir::LLVM::GEPArg> i1{int32_t(0), int32_t(1)};
                    auto dp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), dyn_struct, src_ptr, i0);
                    auto data_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), dp);
                    auto vp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), dyn_struct, src_ptr, i1);
                    auto vtable_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), vp);
                    // Stored super-vtable ptr lives at [3 + |Sub methods| + idx].
                    llvm::SmallVector<mlir::LLVM::GEPArg> si{int32_t(3 + (int)mcount + idx)};
                    auto sp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), ptr_type(), vtable_ptr, si);
                    auto super_vt = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), sp);
                    // Build the upcast {data, super_vtable} fat pair (stack).
                    auto out = create_entry_alloca(dyn_struct);
                    auto o0 = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), dyn_struct, out, i0);
                    auto o1 = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), dyn_struct, out, i1);
                    builder_.create<mlir::LLVM::StoreOp>(loc_, data_ptr, o0);
                    builder_.create<mlir::LLVM::StoreOp>(loc_, super_vt, o1);
                    return out;
                }
            }
        }
    }

    // `&str` / `&[u8]` (fat pointer {ptr, i64}) as *const u8 → extract field 0.
    // Must be checked BEFORE the val.getType() == target early-return because
    // both the alloca ptr (fat struct) and *const u8 are !llvm.ptr in LLVM 17.
    if (slice_pointee_of(op_ty) &&
        is_byte_elem(seq_elem_of(op_ty)) &&
        type && TypeRef(type).kind() == LogosType::Kind::Ptr &&
        TypeRef(type).pointee() && TypeRef(type).pointee().kind() == LogosType::Kind::U8) {
        auto stype = slice_llvm_type();
        llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
        auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, val, pi);
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), pp);
    }

    auto target = logos_to_mlir(type);
    if (!target) return val;

    // ADR 0053 N10: `&S<[T; N]>` -> `&S<[T]>`, the slice-tail custom-DST unsize: the pair
    // {the struct's address, N}.
    if (type && fat_dst_(type) && op_ty) {
        TypeRef inner = TypeRef(op_ty).kind() == LogosType::Kind::Ref || TypeRef(op_ty).kind() == LogosType::Kind::MutRef ||
                        TypeRef(op_ty).kind() == LogosType::Kind::Ptr
                      ? TypeRef(TypeRef(op_ty).pointee()) : TypeRef{};
        std::function<int64_t(TypeRef, TypeRef)> tail_len = [&](TypeRef t, TypeRef s) -> int64_t {
            if (!t || !s || t.type_args().size() != s.type_args().size()) return -1;
            for (size_t i = 0; i < t.type_args().size(); ++i) {
                TypeRef ta = t.type_args()[i], sa = s.type_args()[i];
                if (ta && sa && ta.kind() == LogosType::Kind::UnsizedSlice && sa.kind() == LogosType::Kind::Array)
                    return int64_t(sa.arr_size());
                if (int64_t n = tail_len(ta, sa); n >= 0) return n;
            }
            return -1;
        };
        if (int64_t n = inner ? tail_len(TypeRef(type).pointee(), inner) : -1; n >= 0) {
            mlir::Value data = val;
            auto stype = slice_llvm_type();
            auto out = create_entry_alloca(stype);
            llvm::SmallVector<mlir::LLVM::GEPArg> i0{int32_t(0), int32_t(0)}, i1{int32_t(0), int32_t(1)};
            builder_.create<mlir::LLVM::StoreOp>(loc_, data,
                builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, out, i0));
            builder_.create<mlir::LLVM::StoreOp>(loc_, builder_.create<mlir::arith::ConstantIntOp>(loc_, n, 64),
                builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, out, i1));
            return out;
        }
    }

    // Custom-DST unsize coercion: `*mut/*const/&  ConcreteStruct<Sized>` whose
    // tail param is bound to a concrete type → DstRef with a `dyn` tail (e.g.
    // `*mut Inner<A>` → `*mut Inner<dyn Tr>`). Build the fat {data, vtable} pair:
    // `data` = the (thin) source pointer to the WHOLE struct; `vtable` = the
    // concrete tail type's vtable for the tail trait. Reuses the same
    // {data,vtable} layout + vtable machinery as `&concrete as &dyn`; the tail-
    // field byte offset is applied later at `&p.tail as &dyn` projection (the
    // vtable is shared by the prefix-fat and the tail handle). This is Rust's
    // CoerceUnsized for a struct with an unsized (`dyn`) tail field. Gated on a
    // dyn tail only — slice-tail DSTs build their DstRef via the slice path.
    if (type && fat_dst_(type) && !dyn_pointee_of(type) &&
        !TypeRef(type).pointee().type_args().empty() && op_ty &&
        val.getType() == ptr_type()) {
        TypeRef src(op_ty);
        TypeRef src_pointee =
            (src.kind() == LogosType::Kind::Ptr ||
             src.kind() == LogosType::Kind::Ref ||
             src.kind() == LogosType::Kind::MutRef) ? src.pointee() : TypeRef(nullptr);
        // ADR 0052 W4: the unsized argument is the one the unsize changes (a `dyn` in the
        // target, a sized type in the source), wherever the `?Sized` parameter is declared and
        // however deep (`RcInner<S<A>>` -> `RcInner<S<dyn Tr>>`, R3b).
        TypeRef tgt_tail, concrete_tail;
        if (src_pointee) unsize_changed_arg(TypeRef(type).pointee(), src_pointee, tgt_tail, concrete_tail);
        if (tgt_tail) {
            if (src_pointee &&
                (TypeRef(src_pointee).kind() == LogosType::Kind::Struct ||
                 TypeRef(src_pointee).kind() == LogosType::Kind::ZonedStruct)) {
                std::string trait = std::string(TypeRef(tgt_tail).trait_name());
                std::string vt_name =
                    (TypeRef(concrete_tail).kind() == LogosType::Kind::Struct ||
                     TypeRef(concrete_tail).kind() == LogosType::Kind::ZonedStruct)
                        ? concrete_struct_name(concrete_tail)
                        : type_str(concrete_tail);
                if (auto alloca = coerce_to_dyn(val, trait, vt_name, concrete_tail,
                                                TypeRef(tgt_tail).pkg_name(),
                                                TypeRef(tgt_tail).type_args()))
                    return alloca;
            }
        }
    }

    // NOTE: there is NO "thin `Ptr<TraitObject>` handle" cast. A `*const/*mut dyn
    // Trait` is a 16-byte fat pair (sema folds the literal-`dyn` pointee to bare
    // TraitObject, exactly like `&dyn`), handled by the bare-TraitObject branch
    // below. Two former branches synthesised an 8-byte thin pointer to a
    // heap-copied fat pair for a `Ptr<TraitObject>` target — conceptually broken
    // (non-Rust; thin-handle-to-heap-fat) and provably unreachable (a sweep of
    // all 5433 tests/stdlib/examples never hit them). Removed. If a bare vtable
    // handle is ever needed it should be a `*u8` / compiler system-type widened
    // to a fat pointer via an intrinsic — not a magic heap-promoting cast.

    // `&T` / `&mut T` / `*const T` / `*mut T` (over a concrete) `as &dyn` /
    // `*mut dyn` — the target is bare TraitObject (uniform fat model: `&dyn`
    // AND `*mut dyn` are both 16-byte fat pairs). Synthesize the fat pair.
    if (TypeRef tobj = dyn_pointee_of(type);
        val.getType() == ptr_type() && target == ptr_type() &&
        tobj && op_ty &&
        (TypeRef(op_ty).kind() == LogosType::Kind::Ref ||
         TypeRef(op_ty).kind() == LogosType::Kind::MutRef ||
         TypeRef(op_ty).kind() == LogosType::Kind::Ptr) &&
        // G168-A: only unsize a ref to a CONCRETE pointee; a `&dyn`→`dyn`
        // reinterpret (source pointee already a trait object) is a no-op.
        TypeRef(op_ty).pointee() && TypeRef(op_ty).pointee().kind() != LogosType::Kind::UnsizedDyn &&
        (!dyn_pointee_of(TypeRef(op_ty).pointee()) || TypeRef(op_ty).kind() != LogosType::Kind::Ptr)) {   // a handle is the implementor: `&Box<dyn Sp> as &dyn Name`
        auto pointee = TypeRef(op_ty).pointee();
        std::string src_struct;
        if (pointee && (TypeRef(pointee).kind() == LogosType::Kind::Struct ||
                        TypeRef(pointee).kind() == LogosType::Kind::ZonedStruct))
            src_struct = concrete_struct_name(pointee);
        else if (pointee)
            // Primitive pointee (`&i64 as &dyn Trait` via a blanket impl): the
            // vtable keys on the primitive's bare type name (`i64`), not "" —
            // an empty key makes build_inline_vtable return null → no vtable
            // stored → SIGSEGV on dispatch.
            src_struct = type_str(pointee);
        std::string trait = std::string(tobj.trait_name());
        if (auto alloca = coerce_to_dyn(val, trait, src_struct, pointee, tobj.pkg_name(),
                                        tobj.type_args())) return alloca;
    }

    // C6-cc-08 follow-up: fat-pointer → thin-pointer cast.
    //
    //   * `*mut dyn Trait` / `*const dyn Trait` (Ptr<TraitObject>) → `*mut ()`
    //     / `*const ()` (Ptr<Void>): extract data field of the dyn fat pair,
    //     vtable discarded. Restricted to Void target so `*mut dyn T as *mut
    //     Node` raw-reinterpret casts (used in persistent) keep their no-op
    //     semantics.
    //
    //   * `*const [T]` / `*mut [T]` (Slice) → any thin pointer (Ptr<X>) or
    //     Ptr<Array>: extract data field of the slice {ptr,len} pair. Slice's
    //     grammar is an intentional fat-ptr declaration (no raw-reinterpret
    //     overload exists), so widening the source target permits both `as
    //     *const [T; N]` and `as *const ()` from a raw slice.
    //
    // Both MLIR types are `ptr` so the identity check below would short-
    // circuit and emit a no-op cast yielding the fat-pair address instead
    // of the contained data ptr — must run before it.
    // A dyn value materialised as a by-VALUE fat struct `{ptr,ptr}` (e.g.
    // `arc.p` where the TraitObject field was loaded) cast to a thin/void
    // pointer: extract the DATA half (element 0) directly. Mirrors the
    // ptr-form fat_to_thin below but for the already-loaded struct.
    if (op_ty && type && target == ptr_type() &&
        mlir::isa<mlir::LLVM::LLVMStructType>(val.getType())) {
        auto st = mlir::cast<mlir::LLVM::LLVMStructType>(val.getType());
        auto fkv = TypeRef(op_ty).kind();
        bool src_dyn =
            dyn_pointee_of(op_ty) ||
            ((fkv == LogosType::Kind::Ref || fkv == LogosType::Kind::MutRef) &&
             TypeRef(op_ty).pointee() && dyn_pointee_of(TypeRef(op_ty).pointee()));
        auto tkv = TypeRef(type).kind();
        bool dst_thin = tkv == LogosType::Kind::Ptr && TypeRef(type).pointee() &&
            !dyn_pointee_of(TypeRef(type).pointee()) && !dyn_pointee_of(type) &&
            !slice_pointee_of(type);
        if (src_dyn && dst_thin && st.getBody().size() == 2)
            return builder_.create<mlir::LLVM::ExtractValueOp>(
                loc_, val, llvm::ArrayRef<int64_t>{0});
        // A loaded fat pair to the same fat kind (`self.ptr as *mut T` at T = `dyn Tr`, ADR 0055 D3):
        // the pair is unchanged, its slot is the value.
        if (dyn_pointee_of(op_ty) && dyn_pointee_of(type) && st.getBody().size() == 2)   // `&dyn Tr` to `*const dyn Tr` too
            return spill_to_alloca(val);
    }

    bool fat_to_thin = false;
    auto fk = TypeRef(op_ty).kind();
    auto tk = TypeRef(type).kind();
    if (val.getType() == ptr_type() && target == ptr_type() && op_ty && type) {
        bool src_is_dyn_ptr =
            fk == LogosType::Kind::Ptr &&
            TypeRef(op_ty).pointee() && dyn_pointee_of(TypeRef(op_ty).pointee());
        // A bare `&dyn`/`*dyn` VALUE (now a 16-byte fat pair) cast to a
        // thin pointer extracts the DATA half (Rust: `*mut dyn as *mut ()` =
        // data). This is the uniform-fat model: `*mut dyn` is bare TraitObject.
        // A `&dyn`/`&mut dyn` (Ref/MutRef over TraitObject) shares the bare
        // TraitObject repr (a pointer to the 16-byte fat pair), so extracting
        // the data half works identically — treat it as a dyn value too.
        bool src_is_dyn_ref =
            (fk == LogosType::Kind::Ref || fk == LogosType::Kind::MutRef) &&
            TypeRef(op_ty).pointee() && dyn_pointee_of(TypeRef(op_ty).pointee());
        bool src_is_dyn_val = dyn_pointee_of(op_ty) || src_is_dyn_ref;
        // A custom-DST reference VALUE (DstRef, a pointer to the 16-byte
        // {data, meta} pair) cast to a thin pointer extracts the DATA half —
        // e.g. drop_rc's `free(self.inner as *mut u8)` on an `Rc<dyn>` must
        // free the heap RcInner (the data ptr), not the fat-pair storage.
        // A #[self_describing] DstRef is already a THIN ptr straight to the header
        // (the value IS the data ptr), so the cast is a no-op — exclude it.
        bool src_is_dst = fat_dst_(op_ty);
        // A fat zone-mut `&mut T` cast to a thin `*mut T`/`*const T` extracts the
        // DATA half (the object pointer), dropping the carried zone.
        bool src_is_zone_mut = (ref_repr_of(op_ty) == RefReprKind::FatZoneMut);
        bool dst_is_void_ptr =
            tk == LogosType::Kind::Ptr &&
            TypeRef(type).pointee() &&
            TypeRef(type).pointee().kind() == LogosType::Kind::Void;
        bool dst_is_thin_ptr =
            tk == LogosType::Kind::Ptr &&
            TypeRef(type).pointee() &&
            !dyn_pointee_of(TypeRef(type).pointee()) && !fat_dst_(type) && !dyn_pointee_of(type);
        if (src_is_dyn_ptr && dst_is_void_ptr) fat_to_thin = true;
        if (src_is_dyn_val && (dst_is_void_ptr || dst_is_thin_ptr)) fat_to_thin = true;
        if (src_is_dst    && dst_is_thin_ptr) fat_to_thin = true;
        if (src_is_zone_mut && dst_is_thin_ptr) fat_to_thin = true;
    }
    if (fat_to_thin) {
        auto fat_t = mlir::LLVM::LLVMStructType::getLiteral(
            builder_.getContext(), {ptr_type(), ptr_type()});
        llvm::SmallVector<mlir::LLVM::GEPArg> data_idx{int32_t(0), int32_t(0)};
        auto dp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), fat_t, val, data_idx);
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), dp);
    }
    // C6-cc-08 follow-up: thin → fat-slice cast. `*const [T; N]` / `*mut
    // [T; N]` (Ptr<Array>) cast to `*const [T]` / `*mut [T]` (Slice)
    // synthesises a `{ptr, len=N}` fat pair on the stack. Without this the
    // cast was a no-op (both ptr at MLIR), so a subsequent fat→thin
    // extraction read the array contents as if they were the data field of
    // a phantom slice pair.
    if (val.getType() == ptr_type() && target == ptr_type() && op_ty && type &&
        fk == LogosType::Kind::Ptr &&
        TypeRef(op_ty).pointee() &&
        TypeRef(op_ty).pointee().kind() == LogosType::Kind::Array &&
        slice_pointee_of(type)) {   // ADR 0055 D1: `*const [T]` / `&[T]` is a pointer to `[T]`
        auto slice_t = slice_llvm_type();
        auto alloca = create_entry_alloca(slice_t);
        llvm::SmallVector<mlir::LLVM::GEPArg> di{int32_t(0), int32_t(0)};
        auto dp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), slice_t, alloca, di);
        builder_.create<mlir::LLVM::StoreOp>(loc_, val, dp);
        llvm::SmallVector<mlir::LLVM::GEPArg> li{int32_t(0), int32_t(1)};
        auto lp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), slice_t, alloca, li);
        auto len = builder_.create<mlir::arith::ConstantIntOp>(
            loc_, int64_t(TypeRef(op_ty).pointee().arr_size()), 64);
        builder_.create<mlir::LLVM::StoreOp>(loc_, len, lp);
        return alloca;
    }
    if (val.getType() == target) return val;

    auto fi = mlir::dyn_cast<mlir::IntegerType>(val.getType());
    auto ti = mlir::dyn_cast<mlir::IntegerType>(target);
    if (fi && ti) {
        if (ti.getWidth() > fi.getWidth()) {
            bool src_unsigned = fi.getWidth() == 1 ||
                (op_ty && LogosType::is_unsigned_repr_kind(TypeRef(op_ty).kind()));
            if (src_unsigned)
                return builder_.create<mlir::arith::ExtUIOp>(loc_, target, val);
            return builder_.create<mlir::arith::ExtSIOp>(loc_, target, val);
        }
        if (ti.getWidth() < fi.getWidth())
            return builder_.create<mlir::arith::TruncIOp>(loc_, target, val);
        return val;
    }
    if (mlir::dyn_cast<mlir::IntegerType>(val.getType()) &&
        mlir::dyn_cast<mlir::FloatType>(target)) {
        // Bool must be ZERO-extended before the conversion: sitofp(i1 1) = -1.0
        // (wrong), uitofp(i1 1) = 1.0 (correct). `Kind::Bool` is named inside
        // `LogosType::is_unsigned_repr_kind` (include/logos/compiler/sema.hpp)
        // for exactly this reason, so ONE test decides the whole question here.
        //
        // ── A SECOND DISJUNCT USED TO STAND BESIDE THIS ONE, AND IT IS DELETED
        //    BY MEASUREMENT, NOT BY TASTE. ────────────────────────────────────
        // The deleted clause was a VALUE test, `val.getType() == i1`, and the
        // two were MUTUALLY REDUNDANT across the whole corpus (recorded at the
        // parent commit, 2026-08-10, and the kind-side half re-verified here as
        // control C1): dropping either one ALONE left L2, the generated tier
        // and all 31 gates green, so a two-step cleanup — drop one, see green,
        // drop the other months later, see green because the first is already
        // gone — would silently reintroduce `sitofp(i1 1) = -1.0`. Two clauses
        // that cover each other are not two guards; they are one guard and one
        // booby trap, and the trap is what a green run hides.
        //
        // What separates them is the case each answers ALONE:
        //  · the VALUE test alone answers when NO Logos type reached this site
        //    (`op_ty == nullptr`);
        //  · the KIND test alone answers for a `bool`/`char`/unsigned whose MLIR
        //    value is not i1.
        // The KIND test's private case is WITNESSED and common —
        // `tests/logos/pass/cast_unsigned_to_float.logos` (u56 2^55, u128 2^63),
        // `uint_to_f64.logos`, `int_signedness_cast_unsigned.logos` (u64 max)
        // all go negative under `sitofp` — measured as C4 below. The VALUE
        // test's private case is what was measured away:
        //
        //  (1) INSTRUMENTED COUNT, 2026-08-10. A counter at this arm, logging
        //      every call where `op_ty` is null OR the two clauses disagree, run
        //      over the stdlib build AND `ctest -LE imported` (3231/3231 green,
        //      the generated tier and all 31 gates included): 23 disagreements,
        //      EVERY ONE of them `null_op_ty=0 v=0 k=1` — a non-i1 unsigned, the
        //      KIND test answering alone. ZERO calls with a null `op_ty`. ZERO
        //      calls with an i1 value whose Logos kind is not unsigned-repr.
        //  (2) DERIVATION, which is why (1) is not a coincidence of the corpus:
        //      `Kind::Bool` is the ONLY kind `logos_to_mlir` maps to i1
        //      (`src/compiler/mlir_gen_types.cpp`, the sole `getI1Type()` there),
        //      and `Bool ∈ is_unsigned_repr_kind`. So whenever `op_ty` is
        //      PRESENT, `val.getType() == i1` IMPLIES the KIND test — the VALUE
        //      test could only ever add coverage in the null-`op_ty` case.
        //  (3) A null Logos type IS representable in mlir-gen — `lir_mirror.cpp`
        //      writes the type attribute under `if (ty)`, and the same counter
        //      caught 6 null-source coercions in the SAME run — but all six were
        //      at the `coerce_numeric` call in `MLIRGenImpl::gen_arr_lit`
        //      (`src/compiler/mlir_gen.cpp`), which passes no source type, from
        //      bare int literals in
        //      `tests/logos/pass/writ_as_array_variants.logos` (`let buf7:
        //      [f32; 3] = [1, 2, 3];`), never here. And an i1 cannot reach that
        //      site either: `let a: [f64; 2] = [true, false];` is refused by
        //      sema — "expected [f64; 2], got [bool; 2]" (measured).
        // Deleting this clause is therefore not "cleanup on a green run": it
        // makes the remaining clause SINGLY load-bearing, and THAT is what the
        // fixtures now prove. Three controls, each predicted, each restored:
        //  · C1, on the TWO-clause code: exclude `Kind::Bool` here alone.
        //    PREDICTED green, MEASURED green — `bool_as_f32`,
        //    `wql_agg_avg_bool_value_rule` and the three unsigned fixtures all
        //    pass. That is the redundancy reproducing, and it is why no
        //    single-clause edit could red this site before.
        //  · C3, on THIS code: exclude `Kind::Bool` here alone. PREDICTED red,
        //    MEASURED `bool_as_f32` exit 40 (expected 42 — `true as f32` came
        //    back -1.0) and `wql_agg_avg_bool_value_rule` exit 13, with the
        //    three unsigned fixtures still green. One-sided, so bool is pinned
        //    by itself.
        //  · C4, on THIS code: force `src_unsigned` false. PREDICTED all five
        //    red; MEASURED all five red — `bool_as_f32` 40,
        //    `cast_unsigned_to_float` 1, `int_signedness_cast_unsigned` 21
        //    (predicted 81 from a stale note — the fixture's own first unsigned
        //    check is 21), `uint_to_f64` 1, `wql_agg_avg_bool_value_rule` 13.
        // Each catch is a VALUE catch after the whole program ran, not a
        // compile refusal: the wrong `sitofp` compiles and links fine.
        //
        // ⚠ THE `Kind::Char` MEMBER OF THE SURVIVING TEST WAS CALLED UNOBSERVABLE
        // HERE, AND THAT WAS WRONG — CORRECTED 2026-08-10 BY CONSTRUCTING THE
        // WITNESS. This comment used to end "do not go looking for the char
        // fixture that reds this line, there is none", arguing that
        // `logos_to_mlir` lowers `Kind::Char` to i32 and every Unicode scalar is
        // ≤ 0x10FFFF, hence positive, hence `sitofp` ≡ `uitofp`. The premise is
        // about LEGAL chars; what is not checked is the CAST. `u32 as char` is
        // accepted today with no range test (no char arm exists in any
        // cast-validity check — the open blocklist→allowlist arc), so a `char`
        // holding 0xFFFFFFFF is reachable in an accepted program, and there the
        // two lowerings differ by the whole word: uitofp 4294967295.0 vs sitofp
        // -1.0. `tests/logos/pass/char_as_f64_unsigned.logos` was that fixture.
        // ⚠ AND SINCE 2026-09-29 (ADR 0030 S4.2) NO FIXTURE CAN RED THE Char
        // MEMBER AGAIN: only `u8` casts to `char` (E0604), so every `char` is a
        // legal scalar, positive in i32, and `sitofp` ≡ `uitofp` on it. The
        // witness program is now tests/logos/fail/char_as_f64_unsigned.logos —
        // the sensor of the refusal that made it unconstructible.
        // CONTROL, applied to `is_unsigned_repr_kind` itself
        // (`include/logos/compiler/sema.hpp`), not to this line: drop
        // `k == Kind::Char` → that fixture PREDICTED 8, MEASURED 8, while L1
        // 690/690, L2 1894/1894, the 12 684-case generated tier and all 31 gates
        // stayed GREEN — so before it was written the member had no sensor at
        // all, and this note was the reason nobody went looking. An
        // unobservability claim is a prediction; write it only after failing to
        // build the witness, and name what you tried.
        // The SAME control on `k == Kind::Bool` reds `bool_as_f32` at 40 and
        // `wql_agg_avg_bool_value_rule` at 13 (measured), which is the
        // single-clause bite the deletion above was for — measured at the shared
        // predicate rather than at this call site.
        //
        // ⚠ AND THE DELETED CLAUSE IS STILL LIVE TWICE, BOTH IN INT→INT ARMS.
        // `fi.getWidth() == 1 ||` stands in this same function's int→int
        // widening arm (see the `ExtUIOp`/`ExtSIOp` pair above) and in
        // `MLIRGenImpl::coerce_int` (`src/compiler/mlir_gen_impl.hpp`), with the
        // identical shape — a value test OR-ed with the kind test. Removing the
        // one in this function alone left L2 1894/1894 + 12 684 + 31 gates GREEN
        // (measured 2026-08-10), i.e. it is the same "one guard plus a booby
        // trap" pattern this arm was cleaned of, not yet cleaned there. It is
        // NOT deleted here: unlike this arm, `coerce_int` is called with no
        // source type from many sites, so its width-1 disjunct may be the only
        // thing choosing `zext` for a bool — that is a separate measurement,
        // owed before either is touched. Recorded so the next reader does not
        // mistake this arm's tidiness for the file's.
        bool src_unsigned = op_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(op_ty).kind());
        if (src_unsigned)
            return builder_.create<mlir::arith::UIToFPOp>(loc_, target, val);
        return builder_.create<mlir::arith::SIToFPOp>(loc_, target, val);
    }
    // float → float (truncate or extend)
    if (mlir::dyn_cast<mlir::FloatType>(val.getType()) &&
        mlir::dyn_cast<mlir::FloatType>(target)) {
        auto fv = mlir::cast<mlir::FloatType>(val.getType());
        auto ft = mlir::cast<mlir::FloatType>(target);
        if (ft.getWidth() < fv.getWidth())
            return builder_.create<mlir::arith::TruncFOp>(loc_, target, val);
        return builder_.create<mlir::arith::ExtFOp>(loc_, target, val);
    }
    if (mlir::dyn_cast<mlir::FloatType>(val.getType()) &&
        mlir::dyn_cast<mlir::IntegerType>(target)) {
        bool dst_unsigned = type &&
            LogosType::is_unsigned_repr_kind(TypeRef(type).kind());
        // Rust's `as` from float to int SATURATES: NaN is 0, an out-of-range
        // value clamps to the target's MIN / MAX. fptosi/fptoui are poison
        // there (x86: 0x80000000…).
        auto op = builder_.create<mlir::LLVM::CallIntrinsicOp>(
            loc_, target,
            builder_.getStringAttr(dst_unsigned ? "llvm.fptoui.sat" : "llvm.fptosi.sat"),
            mlir::ValueRange{val});
        return op.getResults();
    }

    // int → ptr
    if (mlir::dyn_cast<mlir::IntegerType>(val.getType()) && target == ptr_type()) {
        mlir::Value v64;
        bool src_unsigned = op_ty &&
            LogosType::is_unsigned_repr_kind(TypeRef(op_ty).kind());
        if (src_unsigned && val.getType() != builder_.getI64Type())
            v64 = builder_.create<mlir::arith::ExtUIOp>(loc_, builder_.getI64Type(), val);
        else
            v64 = coerce_int(val, builder_.getI64Type());
        // ADR 0052 R4: sema refuses an address cast to a pointer that is or may be wide
        // (E0606), so a custom-DST target here is thin (`#[self_describing]`).
        if (type && fat_dst_(type))
            return bug_null("an address cast to the wide pointer `{}` reached codegen", type_str(type));
        auto addr = builder_.create<mlir::LLVM::IntToPtrOp>(loc_, ptr_type(), v64);
        return addr;
    }
    // ptr → int
    if (val.getType() == ptr_type() && mlir::dyn_cast<mlir::IntegerType>(target))
        return builder_.create<mlir::LLVM::PtrToIntOp>(loc_, target, val);

    // ── R2: A REPORT THE EXIT CODE DOES NOT CONSULT IS A GATE THAT LIES ──────
    // This used to be a raw `fprintf` + `return nullptr`. The nullptr's fate
    // then depended entirely on WHO CONSUMED IT: a `return` statement has its
    // own R2 report, so `fn f(s: str) -> f64 { return s as f64; }` failed the
    // compile — while `a = s as f64;` in a statement position did NOT, and
    // MEASURED at the parent commit that program printed "mlir_gen: unsupported
    // cast", exited 0 and wrote a 1288-byte object file with the assignment
    // silently gone. Whether the compiler told the truth about its own
    // malfunction was decided by the syntactic context of the cast.
    //
    // The channel to say it on already existed (`bugs_`/`bug_null`, enforced at
    // generate()'s single exit, ledgered and canaried); this site simply did not
    // use it. Routing it here reports at the SITE OF THE MALFUNCTION, so the
    // verdict no longer depends on the consumer — and it names both types, which
    // the old line did not.
    //
    // ⚠ THIS CLOSES ONE SITE, NOT THE CLASS OF RAW REPORTS. 44 other
    // `fprintf(stderr, "mlir_gen: ...")` sites still bypass `bugs_`; each is its
    // own arc. Nor does it fix the reason `str as f64` reaches mlir-gen at all —
    // that is sema's cast blocklist→allowlist arc (see sema_expr.cpp, where the
    // float↔pointer instance of the same class was closed one type at a time).
    std::string from_s, to_s;
    { llvm::raw_string_ostream os(from_s); val.getType().print(os); }
    { llvm::raw_string_ostream os(to_s);   target.print(os); }
    return bug_null("unsupported cast: no lowering from '{}' to '{}' — the cast "
                    "produced no value, so whatever consumed it was not emitted",
                    from_s, to_s);
}

// ---------------------------------------------------------------------------
// If-expression / match-expression
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EIfExprView v, TypeRef type) {
    if (!v.cond() || !v.then_val() || !v.else_val()) return nullptr;
    auto cond = gen_expr(v.cond());
    if (!cond) return nullptr;

    // Void-typed if (both branches evaluate to `()`): still emit the
    // branches — they may have side effects (panic call, write, etc.).
    // Without this the cond is computed but no `br` follows, silently
    // dropping both branch bodies. Was the root cause behind
    // assert_eq!(2, 3) not panicking despite the if-then containing
    // __fmt_panic. logos_to_mlir(Void) returns nullptr, which the
    // original `if (!result_type) return nullptr;` short-circuited on.
    mlir::Type result_type = logos_to_mlir(type);
    bool void_if = (type && TypeRef(type).kind() == LogosType::Kind::Void);
    if (!result_type && !void_if) return nullptr;

    // Allocate result slot in the current (entry-reachable) block.
    mlir::Value result_alloca;
    if (result_type) result_alloca = create_entry_alloca(result_type);

    auto* region      = builder_.getBlock()->getParent();
    auto* then_block  = new mlir::Block();
    auto* else_block  = new mlir::Block();
    auto* merge_block = new mlir::Block();
    region->push_back(then_block);
    region->push_back(else_block);
    region->push_back(merge_block);

    builder_.create<mlir::cf::CondBranchOp>(loc_, cond, then_block, else_block);

    builder_.setInsertionPointToStart(then_block);
    auto then_val = gen_expr(v.then_val());
    // P3-pg-04: branch may diverge (e.g. `break` as expression) and
    // already cf.br'd the block. Skip the store+merge cf.br in that
    // case — the block is terminated and merge_block's predecessors
    // simply omit this edge.
    if (!is_terminated(builder_.getBlock())) {
        if (result_type) {
            if (!then_val) then_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
            // Branches may return a struct by-value (function call) while the merge
            // slot expects a pointer (struct values are normally pointer-aliased).
            // Spill aggregate values so both branches store a pointer — and the
            // MIRROR case, an aggregate-by-value slot fed a pointer, which is
            // what every array branch does (task #94; see the match's
            // `store_arm_result` for the measurement). Both directions first,
            // THEN the numeric coercion: `coerce_numeric` on a pointer against
            // an array slot is a no-op that silently leaves the mismatch.
            if (result_type == ptr_type() &&
                (mlir::isa<mlir::LLVM::LLVMStructType>(then_val.getType()) ||
                 mlir::isa<mlir::LLVM::LLVMArrayType>(then_val.getType())))
                then_val = spill_to_alloca(then_val);
            else if (then_val.getType() == ptr_type() && result_type != ptr_type() &&
                     (mlir::isa<mlir::LLVM::LLVMStructType>(result_type) ||
                      mlir::isa<mlir::LLVM::LLVMArrayType>(result_type)))
                then_val = builder_.create<mlir::LLVM::LoadOp>(loc_, result_type, then_val);
            then_val = coerce_numeric(then_val, result_type);
            builder_.create<mlir::LLVM::StoreOp>(loc_, then_val, result_alloca);
        }
        builder_.create<mlir::cf::BranchOp>(loc_, merge_block);
    }

    builder_.setInsertionPointToStart(else_block);
    auto else_val = gen_expr(v.else_val());
    if (!is_terminated(builder_.getBlock())) {
        if (result_type) {
            if (!else_val) else_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
            if (result_type == ptr_type() &&
                (mlir::isa<mlir::LLVM::LLVMStructType>(else_val.getType()) ||
                 mlir::isa<mlir::LLVM::LLVMArrayType>(else_val.getType())))
                else_val = spill_to_alloca(else_val);
            else if (else_val.getType() == ptr_type() && result_type != ptr_type() &&
                     (mlir::isa<mlir::LLVM::LLVMStructType>(result_type) ||
                      mlir::isa<mlir::LLVM::LLVMArrayType>(result_type)))
                else_val = builder_.create<mlir::LLVM::LoadOp>(loc_, result_type, else_val);
            else_val = coerce_numeric(else_val, result_type);
            builder_.create<mlir::LLVM::StoreOp>(loc_, else_val, result_alloca);
        }
        builder_.create<mlir::cf::BranchOp>(loc_, merge_block);
    }

    builder_.setInsertionPointToStart(merge_block);
    if (!result_type) {
        // Void if: synthetic unit value so callers don't deref nullptr.
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
    }
    return builder_.create<mlir::LLVM::LoadOp>(loc_, result_type, result_alloca);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EMatchExprView v, TypeRef type) {
    if (!v.scrut()) return nullptr;
    std::vector<lir_view::EMatchArmRef> arms;
    v.each_arm([&](lir_view::EMatchArmRef a){ arms.push_back(a); });
    return gen_match_door(v.scrut(), arms, type);
}

// ---------------------------------------------------------------------------
// Closure call
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EClosureBoxView v, TypeRef type) {
    return gen_closure(v, type);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EClosureCallView v, TypeRef type) {
    if (!v.callee()) return nullptr;
    if (TypeRef(v.callee().type(pool_impl())).handle_kind().fn != TypeRef::FnFamily::Unstated)
        return gen_fn_object_call_(v, type);
    // ADR 0053 D3: the callee's type names the body; `self` is the struct's
    // address (a `&C` / `&mut C` callee's value is that address too).
    TypeRef callee_t = v.callee().type(pool_impl());
    TypeRef clo_t = callee_t;
    if (clo_t && (clo_t.kind() == LogosType::Kind::Ref || clo_t.kind() == LogosType::Kind::MutRef ||
                  clo_t.kind() == LogosType::Kind::Ptr))
        clo_t = clo_t.pointee();
    // `<Box<F> as FnOnce>::call_once` (mono calls the Box itself): the callable
    // is the block's content, and the block is freed after the call.
    const bool box_once = is_box(callee_t);
    if (box_once) clo_t = callee_t.type_args()[0];
    if (clo_t && LogosType::is_fn_value_kind(clo_t.kind())) {
        if (!box_once) return bug_null("closure call of a `{}`", type_str(callee_t));
        auto b = gen_expr(v.callee());
        if (!b) return nullptr;
        mlir::Value block = box_heap_ptr(b);
        mlir::Value fp = clo_t.kind() == LogosType::Kind::FnItem
            ? fn_item_addr_(std::string(clo_t.struct_name()))
            : builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), block).getResult();
        std::vector<lir_view::ExprRef> fargs;
        v.each_arg([&](lir_view::ExprRef ar) { fargs.push_back(ar); });
        FnSig fsig = indirect_sig(v.callee(), fargs, type, /*leading_ptrs=*/0);
        llvm::SmallVector<mlir::Value> fa;
        if (!fp || !lower_call_args(fargs, fsig, fa)) return nullptr;
        auto r = emit_indirect_call(fp, fsig, fa);
        if (block) free_box_block_(block, clo_t);
        if (r && mlir::isa<mlir::LLVM::LLVMStructType>(r.getType())) return spill_to_alloca(r);
        return r;
    }
    if (!clo_t || clo_t.kind() != LogosType::Kind::Closure)
        return bug_null("closure call of a `{}`", type_str(callee_t));
    auto closure = gen_expr(v.callee());
    if (!closure) return nullptr;
    if (mlir::isa<mlir::LLVM::LLVMStructType>(closure.getType()))   // a call's by-value result
        closure = spill_to_alloca(closure);
    if (box_once) closure = box_heap_ptr(closure);
    std::vector<lir_view::ExprRef> arg_refs;
    v.each_arg([&](lir_view::ExprRef ar) { arg_refs.push_back(ar); });
    FnSig sig = indirect_sig(v.callee(), arg_refs, type, /*leading_ptrs=*/1);
    llvm::SmallVector<mlir::Value> args;
    args.push_back(closure);
    if (!lower_call_args(arg_refs, sig, args)) return nullptr;
    auto result = call_closure_body_(clo_t, sig, args);
    // `call_once(self)`: the call consumed the closure (sema marked the callee
    // moved). An FnOnce body dropped what it did not move out; an Fn / FnMut
    // closure given to `F: FnOnce` is dropped here; a consumed `Box<F>` frees its
    // block after.
    if (v.call_mode() == lir_schema::expr::CallMode::Once && (box_once || callee_t.kind() == LogosType::Kind::Closure)) {
        if (clo_t.closure_fn_family() != TypeRef::FnFamily::FnOnce)
            gen_drop_value(closure, clo_t);
        if (box_once) free_box_block_(closure, clo_t);
    }
    if (result && mlir::isa<mlir::LLVM::LLVMStructType>(result.getType()))
        return spill_to_alloca(result);
    return result;
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EFnPtrCallView v, TypeRef type) {
    // Bare function pointer call: fn_ptr(arg1, arg2, ...) — no env_ptr.
    if (!v.callee()) return nullptr;
    auto fn_ptr = gen_expr(v.callee());
    if (TypeRef ct = v.callee().type(pool_impl()); fn_ptr && ct && ct.kind() == LogosType::Kind::FnItem)
        fn_ptr = fn_item_addr_(std::string(ct.struct_name()));   // the item itself: a direct call
    if (!fn_ptr) return nullptr;

    std::vector<lir_view::ExprRef> arg_refs;
    v.each_arg([&](lir_view::ExprRef ar) { arg_refs.push_back(ar); });
    FnSig sig = indirect_sig(v.callee(), arg_refs, type, /*leading_ptrs=*/0);
    llvm::SmallVector<mlir::Value> args;
    if (!lower_call_args(arg_refs, sig, args)) return nullptr;
    auto result = emit_indirect_call(fn_ptr, sig, args);
    // An aggregate result is spilled so the rest of codegen, which expects
    // struct values as a pointer, can work.
    if (result && mlir::isa<mlir::LLVM::LLVMStructType>(result.getType()))
        return spill_to_alloca(result);
    return result;
}

// ---------------------------------------------------------------------------
// Slice helpers
// ---------------------------------------------------------------------------

// RefRepr op: build a reference value from its data + metadata halves
// (from_raw_parts). FatDyn spills a {data,vtable} pair; FatCustomDst a
// {data,len} pair; thin returns the data pointer. Mirrors the old slice_lit.
mlir::Value MLIRGenImpl::repr_construct(RefReprKind k, mlir::Value data, mlir::Value meta) {
    if (k == RefReprKind::ThinPtr || k == RefReprKind::NotARef) return data;
    bool is_dyn = (k == RefReprKind::FatDyn);
    auto stype = is_dyn ? dyn_llvm_type() : slice_llvm_type();
    auto alloca = create_entry_alloca(stype);
    // field 0 = data ptr
    llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
    auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, alloca, pi);
    builder_.create<mlir::LLVM::StoreOp>(loc_, data, pp);
    // field 1 = metadata: vtable (ptr) for dyn, length (i64) otherwise.
    llvm::SmallVector<mlir::LLVM::GEPArg> li{int32_t(0), int32_t(1)};
    auto lp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, alloca, li);
    if (is_dyn) {
        mlir::Value vt = meta;
        if (vt.getType() != ptr_type())
            vt = builder_.create<mlir::LLVM::IntToPtrOp>(
                loc_, ptr_type(), coerce_int(vt, builder_.getI64Type()));
        builder_.create<mlir::LLVM::StoreOp>(loc_, vt, lp);
    } else {
        auto len64 = coerce_int(meta, builder_.getI64Type());
        builder_.create<mlir::LLVM::StoreOp>(loc_, len64, lp);
    }
    return alloca;
}

// Enum representation access (Phase 3.5 chokepoint). Tagged: `{i32 disc,
// payload}`. Niche-packed (Option<&T>-shape): no disc word — the payload (a
// non-null pointer) starts at offset 0 and null encodes the `none` variant.
mlir::Value MLIRGenImpl::enum_payload_ptr(mlir::Value enum_addr,
                                          const TaggedEnumInfo& info) {
    // LowBit niche — READ side (the construct encodes inline and returns before
    // reaching here). Decode by the RUNTIME low bit into a temp the binding loop
    // reads as the variant payload field: value arm (lo=1) → `word>>1` (signed →
    // arithmetic), pointer arm (lo=0) → the word itself (the aligned pointer).
    if (info.niche.packed && info.niche.kind == TaggedEnumInfo::Niche::LowBit) {
        // RAW mode (WAny Pod(u64)): both arms read the word VERBATIM — Pod is the
        // raw tagged word, Ref is the raw pointer — so the payload IS the slot
        // (no decode). The WAny accessors decode value/code from the word.
        if (info.niche.val_raw) return enum_addr;
        // value arm (low bit 1) → read from a temp holding `word>>1` (signed →
        // arithmetic shift); pointer arm (low bit 0) → read from the enum slot
        // itself (the word IS the aligned pointer — mirrors the null-pointer-niche
        // binding, which works). Runtime-select the payload address by the low bit
        // so BOTH binding shapes (load-scalar, &Struct) behave as for a normal slot.
        auto w   = builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(), enum_addr);
        auto one = builder_.create<mlir::arith::ConstantIntOp>(loc_, 1, 64);
        auto z   = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
        auto lo  = builder_.create<mlir::LLVM::AndOp>(loc_, w, one);
        auto isval = builder_.create<mlir::LLVM::ICmpOp>(
            loc_, mlir::LLVM::ICmpPredicate::ne, lo, z);
        mlir::Value sh = info.niche.val_signed
            ? builder_.create<mlir::LLVM::AShrOp>(loc_, w, one).getResult()
            : builder_.create<mlir::LLVM::LShrOp>(loc_, w, one).getResult();
        auto tmp = create_entry_alloca(builder_.getI64Type());
        builder_.create<mlir::LLVM::StoreOp>(loc_, sh, tmp);
        return builder_.create<mlir::LLVM::SelectOp>(loc_, isval, tmp, enum_addr);
    }
    // Other niche-packed (null-pointer): the payload IS the enum storage (offset 0).
    // So it is under the primitive representation, whose variant structs start
    // with the tag.
    if (info.niche.packed || info.prefixed) return enum_addr;
    llvm::SmallVector<mlir::LLVM::GEPArg> i{int32_t(0), int32_t(1)};
    return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), info.llvm_type,
                                              enum_addr, i);
}
mlir::Value MLIRGenImpl::niche_word_addr_(mlir::Value enum_addr, const TaggedEnumInfo& info) {
    if (!info.niche.null_off) return enum_addr;
    llvm::SmallVector<mlir::LLVM::GEPArg> i{int32_t(info.niche.null_off)};
    return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), builder_.getI8Type(), enum_addr, i);
}
void MLIRGenImpl::enum_store_disc(mlir::Value enum_addr, const TaggedEnumInfo& info,
                                  int64_t disc) {
    // LowBit: the disc IS the payload word's low bit — encoded by the construct's
    // payload store (ptr arm raw / value arm `(v<<1)|1`), nothing separate here.
    if (info.niche.packed && info.niche.kind == TaggedEnumInfo::Niche::LowBit)
        return;
    if (info.niche.packed) {
        // The `none` variant writes the niche value (null) at offset 0; the
        // data (`some`) variant writes nothing here — its payload store places
        // the non-null pointer, which IS the discriminant.
        if (disc == info.niche.none_disc) {
            auto nullp = builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_type());
            builder_.create<mlir::LLVM::StoreOp>(loc_, nullp, niche_word_addr_(enum_addr, info));
        }
        return;
    }
    llvm::SmallVector<mlir::LLVM::GEPArg> i{int32_t(0), int32_t(0)};
    auto dp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), info.llvm_type,
                                                 enum_addr, i);
    auto dv = builder_.create<mlir::arith::ConstantIntOp>(
        loc_, disc, info.tag_type ? info.tag_type.getIntOrFloatBitWidth() : 32);
    builder_.create<mlir::LLVM::StoreOp>(loc_, dv, dp);
}
void MLIRGenImpl::enum_store_disc_value(mlir::Value enum_addr,
                                        const TaggedEnumInfo& info,
                                        mlir::Value disc_val) {
    if (info.niche.packed) {
        // Untyped-None reassign on a niche enum: the only nullary variant is
        // `none`, so encode it as the niche value (null) at offset 0.
        auto nullp = builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_type());
        builder_.create<mlir::LLVM::StoreOp>(loc_, nullp, niche_word_addr_(enum_addr, info));
        return;
    }
    llvm::SmallVector<mlir::LLVM::GEPArg> i{int32_t(0), int32_t(0)};
    auto dp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), info.llvm_type,
                                                 enum_addr, i);
    if (info.tag_type) disc_val = coerce_int(disc_val, info.tag_type);
    builder_.create<mlir::LLVM::StoreOp>(loc_, disc_val, dp);
}
mlir::Value MLIRGenImpl::enum_load_disc(mlir::Value enum_addr,
                                        const TaggedEnumInfo& info) {
    if (info.niche.packed && info.niche.kind == TaggedEnumInfo::Niche::LowBit) {
        // Decode: load the word; low bit 0 → ptr arm, low bit 1 → value arm.
        auto w   = builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(), enum_addr);
        auto one = builder_.create<mlir::arith::ConstantIntOp>(loc_, 1, 64);
        auto lo  = builder_.create<mlir::LLVM::AndOp>(loc_, w, one);
        auto z64 = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
        auto is_val = builder_.create<mlir::LLVM::ICmpOp>(
            loc_, mlir::LLVM::ICmpPredicate::ne, lo, z64);
        auto ptr_c = builder_.create<mlir::arith::ConstantIntOp>(loc_, info.niche.ptr_disc, 32);
        auto val_c = builder_.create<mlir::arith::ConstantIntOp>(loc_, info.niche.val_disc, 32);
        return builder_.create<mlir::LLVM::SelectOp>(loc_, is_val, val_c, ptr_c);
    }
    if (info.niche.packed) {
        // Decode: load the niche pointer; null → none_disc, non-null → some_disc.
        auto p = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), niche_word_addr_(enum_addr, info));
        auto nullp = builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_type());
        auto is_none = builder_.create<mlir::LLVM::ICmpOp>(
            loc_, mlir::LLVM::ICmpPredicate::eq, p, nullp);
        auto none_c = builder_.create<mlir::arith::ConstantIntOp>(
            loc_, info.niche.none_disc, 32);
        auto some_c = builder_.create<mlir::arith::ConstantIntOp>(
            loc_, info.niche.some_disc, 32);
        return builder_.create<mlir::LLVM::SelectOp>(loc_, is_none, none_c, some_c);
    }
    llvm::SmallVector<mlir::LLVM::GEPArg> i{int32_t(0), int32_t(0)};
    auto dp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), info.llvm_type,
                                                 enum_addr, i);
    auto i32 = builder_.getI32Type();
    if (!info.tag_type || info.tag_type == i32)
        return builder_.create<mlir::LLVM::LoadOp>(loc_, i32, dp);
    // A declared discriminant of another width: read it at its width. A
    // narrower one comes back as i32; a wider one stays as it is, because
    // `A = 1 << 40` truncated is another variant's 0. Callers compare it
    // against a constant of the width it comes back at.
    mlir::Value t = builder_.create<mlir::LLVM::LoadOp>(loc_, info.tag_type, dp);
    if (info.tag_type.getIntOrFloatBitWidth() > 32) return t;
    if (info.tag_signed) return builder_.create<mlir::LLVM::SExtOp>(loc_, i32, t);
    return builder_.create<mlir::LLVM::ZExtOp>(loc_, i32, t);
}

// True iff `t` is a DstRef whose pointee struct is `#[self_describing]`. Such a
// ref is PHYSICALLY THIN (8B = pointer straight to the header; the tail length
// is recovered in-band via `dst_len`), unlike a plain `[T]`-tail DstRef which is
// an 8B ptr to a 16-byte {data,len} pair. CRUCIAL for RETURNING a `&Foo`: a fat
// ref's pair lives in a callee stack alloca and dangles on return, whereas a thin
// ref IS the heap header pointer. The single discriminator routing every
// data/len-extraction + repr/store/access site onto the thin path.
// See docs/internals/self-describing-dst-thin-ref.md.
bool MLIRGenImpl::dstref_pointee_self_describing(TypeRef t) {
    if (!dst_ptr_(t) || slice_pointee_of(t) || dyn_pointee_of(t)) return false;
    t = TypeRef(t).pointee();
    // A monomorphized generic DST is keyed in all_struct_defs_ by its CONCRETE
    // name (`GBlock$G1$i64`), not the bare template name (`GBlock`) that
    // struct_name() returns — so look up the concrete name first (as emit_dst_len
    // does for dst_len resolution), then fall back to the bare name (non-generic).
    auto targs = TypeRef(t).type_args();
    std::vector<TypeRef> targ_vec(targs.begin(), targs.end());
    std::string concrete_pkg(TypeRef(t).pkg_name());
    std::string concrete = concrete_struct_name_raw(
        std::string(TypeRef(t).struct_name()), targ_vec, concrete_pkg);
    // #60: the PRIMARY all_struct_defs_ key is qualify_pkg(pkg, concrete); try
    // it ahead of the two unqualified spellings (bare last — sema's order).
    for (const std::string& nm : {qualify_pkg(concrete_pkg, concrete), concrete,
                                  std::string(TypeRef(t).struct_name())}) {
        auto it = all_struct_defs_.find(nm);
        if (it != all_struct_defs_.end() && it->second.valid())
            return it->second.self_describing();
    }
    return false;
}

// ADR 0055 D1, as SemaChecker::dst_ptr_: `&`, `&mut`, `*const`, `*mut` of a custom DST (a raw one to a
// #[self_describing] struct is a plain thin pointer). fat_dst_: one that carries its tail's metadata, the
// {data, meta} pair (a #[self_describing] reference is thin: its length is in band).
bool MLIRGenImpl::dst_ptr_(TypeRef t) {
    using K = LogosType::Kind;
    if (!t) return false;
    const K k = TypeRef(t).kind();
    if (k != K::Ref && k != K::MutRef && k != K::Ptr) return false;
    TypeRef p = TypeRef(t).pointee();
    if (slice_pointee_of(t) || dyn_pointee_of(t)) return true;   // R5b: `&[T]`, `*const str`; R5c: `*const dyn Tr`
    if (!p || (p.kind() != K::Struct && p.kind() != K::ZonedStruct)) return false;
    if (pointee_meta_(p) == logos::compiler::layout::Meta::Thin) return false;
    if (k != K::Ptr) return true;
    auto sv = struct_instance_(p);
    return !(sv.valid() && sv.self_describing());
}
bool MLIRGenImpl::fat_dst_(TypeRef t) {
    return dst_ptr_(t) && !dstref_pointee_self_describing(t);
}

// F3 (ref-repr-design §8): the storage↔compute bridge for a `#[zoned2]` niche
// enum — the compiler-owned generalization of writ's wa_materialize/wa_lower.
// The at-rest slot holds the 8-byte niche word with the Ref arm SELF-RELATIVE
// (anchor = the slot's own address); the compute value is a by-pointer enum
// (a fresh alloca holding the word with the Ref arm ABSOLUTE).
//
//   word r:  r==0 → null;  r&1==1 → Pod (position-independent, copied raw);
//            else Ref → absolute = slot + r  (materialize) / delta = val − slot
//            (lower). The Pod/null arms are identity; only the Ref arm shifts.
mlir::Value MLIRGenImpl::zoned_enum_materialize(mlir::Value slot) {
    auto r    = builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(), slot);
    auto zero = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
    auto one  = builder_.create<mlir::arith::ConstantIntOp>(loc_, 1, 64);
    auto lo   = builder_.create<mlir::LLVM::AndOp>(loc_, r, one);
    auto is_pod  = builder_.create<mlir::LLVM::ICmpOp>(
        loc_, mlir::LLVM::ICmpPredicate::ne, lo, zero);
    auto is_null = builder_.create<mlir::LLVM::ICmpOp>(
        loc_, mlir::LLVM::ICmpPredicate::eq, r, zero);
    auto slot_int = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, builder_.getI64Type(), slot);
    auto abs = builder_.create<mlir::LLVM::AddOp>(loc_, slot_int, r);        // Ref → slot + delta
    auto pod_or_ref = builder_.create<mlir::LLVM::SelectOp>(loc_, is_pod, mlir::Value(r), mlir::Value(abs));
    auto word = builder_.create<mlir::LLVM::SelectOp>(loc_, is_null, mlir::Value(zero), mlir::Value(pod_or_ref));
    auto a = create_entry_alloca(builder_.getI64Type());
    builder_.create<mlir::LLVM::StoreOp>(loc_, word, a);
    return a;   // by-pointer enum value: a ptr to the absolute word
}
void MLIRGenImpl::zoned_enum_lower(mlir::Value val, mlir::Value slot) {
    auto w    = builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(), val);
    auto zero = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
    auto one  = builder_.create<mlir::arith::ConstantIntOp>(loc_, 1, 64);
    auto lo   = builder_.create<mlir::LLVM::AndOp>(loc_, w, one);
    auto is_pod  = builder_.create<mlir::LLVM::ICmpOp>(
        loc_, mlir::LLVM::ICmpPredicate::ne, lo, zero);
    auto is_null = builder_.create<mlir::LLVM::ICmpOp>(
        loc_, mlir::LLVM::ICmpPredicate::eq, w, zero);
    auto slot_int = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, builder_.getI64Type(), slot);
    auto delta = builder_.create<mlir::LLVM::SubOp>(loc_, w, slot_int);      // Ref → val − slot
    auto pod_or_ref = builder_.create<mlir::LLVM::SelectOp>(loc_, is_pod, mlir::Value(w), mlir::Value(delta));
    auto stored = builder_.create<mlir::LLVM::SelectOp>(loc_, is_null, mlir::Value(zero), mlir::Value(pod_or_ref));
    builder_.create<mlir::LLVM::StoreOp>(loc_, stored, slot);
}

const TaggedEnumInfo* MLIRGenImpl::zoned_niche_enum_info(TypeRef t) {
    if (!t || t.kind() != LogosType::Kind::Enum) return nullptr;
    auto* info = resolve_tagged_enum(std::string(t.enum_name()), t);
    if (info && info->zoned && info->niche.packed) return info;
    return nullptr;
}

// RefRepr op: storage slot -> compute value. See header for the convention.
mlir::Value MLIRGenImpl::repr_materialize(RefReprKind k, mlir::Value slot) {
    if (k == RefReprKind::NotARef) return slot;
    if (k == RefReprKind::ThinPtr)
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), slot);
    if (k == RefReprKind::RelOffset) {
        // Self-relative: load the i64 byte offset stored AT the slot, then GEP the
        // slot's own address by it → absolute thin ptr. `slot` IS the anchor. A
        // null target stored as off = −slot materialises back to address 0.
        auto off = builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(), slot);
        llvm::SmallVector<mlir::LLVM::GEPArg> idx{mlir::Value(off)};
        return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(),
                                                  builder_.getI8Type(), slot, idx);
    }
    // Fat (always-16B pair): the value is the storage address.
    return slot;
}

// RefRepr op: compute value -> storage slot. See header for the convention.
void MLIRGenImpl::repr_lower(RefReprKind k, mlir::Value val, mlir::Value slot) {
    if (k == RefReprKind::ThinPtr || k == RefReprKind::NotARef) {
        builder_.create<mlir::LLVM::StoreOp>(loc_, val, slot);
        return;
    }
    if (k == RefReprKind::RelOffset) {
        // Self-relative: store the i64 byte offset (target − slot) AT the slot.
        // `slot` is the anchor; a null `val` stores −slot, which materialises to 0.
        auto val_int  = builder_.create<mlir::LLVM::PtrToIntOp>(
            loc_, builder_.getI64Type(), val);
        auto slot_int = builder_.create<mlir::LLVM::PtrToIntOp>(
            loc_, builder_.getI64Type(), slot);
        auto off = builder_.create<mlir::arith::SubIOp>(loc_, val_int, slot_int);
        builder_.create<mlir::LLVM::StoreOp>(loc_, off, slot);
        return;
    }
    // Fat: copy the 16-byte {data, meta} pair (val points at the source pair).
    auto sz = builder_.create<mlir::LLVM::ConstantOp>(
        loc_, builder_.getI64Type(), builder_.getI64IntegerAttr(16));
    builder_.create<mlir::LLVM::MemcpyOp>(loc_, slot, val, sz, /*isVolatile=*/false);
}

// Recover the tail length of a #[self_describing] DST from its THIN header
// pointer by calling its `SelfDescribing::dst_len` — the in-band metadata of a
// thin self_describing DstRef (whose physical value IS this header pointer). Used
// as the `meta` half wherever a slice/len is projected off such a ref (the thin
// counterpart of repr_meta's fat-pair-field-1 load). Returns an i64.
mlir::Value MLIRGenImpl::emit_dst_len(mlir::Value thin_ptr, TypeRef dstref_t) {
    if (!thin_ptr || !dstref_t) return thin_ptr;
    if (TypeRef(dstref_t).pointee()) dstref_t = TypeRef(dstref_t).pointee();   // the struct (ADR 0055 D1)
    // Concrete (type-arg-mangled) struct name so a GENERIC self-describing DST
    // resolves to its monomorphised `Foo$G1$i64__dst_len` instance, not the bare
    // `Foo__dst_len` (which only exists for non-generic structs).
    auto targs = TypeRef(dstref_t).type_args();
    std::vector<TypeRef> targ_vec(targs.begin(), targs.end());
    std::string dstref_pkg(TypeRef(dstref_t).pkg_name());
    std::string sname = concrete_struct_name_raw(
        std::string(TypeRef(dstref_t).struct_name()), targ_vec, dstref_pkg);
    // ADR 0030 S9b: the `SelfDescribing` lang item's `dst_len`, selected by
    // identity in mono (LProgram::dst_len_symbols). No entry, no impl or no
    // emitted function is a malfunction (sema requires the impl): ICE.
    const std::string* sym = prog_ ? symbol_table_lookup_(prog_->dst_len_symbols, sname, dstref_pkg) : nullptr;
    auto parent_mod = builder_.getBlock()->getParent()
                          ->getParentOfType<mlir::ModuleOp>();
    mlir::Value len;
    if (parent_mod && sym && !sym->empty()) {
        if (auto fn = find_func_op(parent_mod, *sym)) {
            auto call = builder_.create<mlir::func::CallOp>(
                loc_, fn, mlir::ValueRange{thin_ptr});
            if (call.getNumResults() == 1) len = call.getResult(0);
        }
    }
    if (!len) {
        bug("self-describing DST '{}' (pkg '{}'): no dst_len {}", sname, dstref_pkg,
            !sym ? "table entry" : sym->empty() ? "impl selected" : "function emitted");
        len = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
    }
    if (len.getType() != builder_.getI64Type())
        len = coerce_numeric(len, builder_.getI64Type());
    return len;
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ESliceLitView v, TypeRef type) {
    if (!v.base() || !v.len()) return nullptr;
    auto base = gen_expr(v.base());
    auto meta = gen_expr(v.len());
    if (!base || !meta) return nullptr;
    // RefRepr (Phase 1): build the fat pair for the result reference's repr —
    // a `dyn`-tail projection (FatDyn) stores {data,vtable}, a slice/custom-DST
    // (FatCustomDst) stores {data,len}. Default to FatCustomDst when the
    // type is absent/non-ref (slice_lit always builds the {data,len} shape).
    auto rk = ref_repr_of(type);
    if (rk == RefReprKind::NotARef || rk == RefReprKind::ThinPtr)
        rk = RefReprKind::FatCustomDst;
    return repr_construct(rk, base, meta);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ESliceIndexView v, TypeRef type) {
    if (!v.slice() || !v.index()) return nullptr;
    TypeRef index_ty = v.index().type(pool_impl());
    auto slice = gen_expr(v.slice());
    auto index = gen_expr(v.index());
    if (!slice || !index) return nullptr;
    index_bounds_check(index, index_ty, slice_len_of_pair(slice));
    auto stype = slice_llvm_type();
    // Load ptr from field 0
    llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
    auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, slice, pi);
    auto data_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), pp);
    // GEP into data array by index.
    bool idx_unsigned = index_ty &&
        LogosType::is_unsigned_repr_kind(TypeRef(index_ty).kind());
    mlir::Value gep_idx;
    if (idx_unsigned && index.getType() != builder_.getI64Type())
        gep_idx = builder_.create<mlir::arith::ExtUIOp>(loc_, builder_.getI64Type(), index);
    else
        gep_idx = index;
    // Element slot type + return convention derive from ONE foundation —
    // place_slot_type — exactly the type the lvalue path (`&s[i]` / `s[i]=v`,
    // gen_lvalue_addr::SliceIndex) strides by, so reads and writes address
    // the identical slot by construction. Aggregate slots (inline struct /
    // TUPLE / tagged-enum value-repr / fat {data,meta} pairs) are consumed
    // BY POINTER downstream — return the slot ADDRESS; scalar / thin-ptr
    // slots load the value. (P4-pm-15 hand-rolled only the Struct + fat-ref
    // cases here; logos_to_mlir collapses tuple/enum elements to `ptr` too,
    // so `let v: (i64, i64) = ps[k]` mis-strode by 8B and loaded value bits
    // as a pointer — SIGSEGV. place_slot_type is total over element shapes.)
    mlir::Type slot = place_slot_type(type);
    if (!slot) slot = builder_.getI32Type();
    llvm::SmallVector<mlir::LLVM::GEPArg> di{gep_idx};
    auto elem_ptr = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), slot, data_ptr, di);
    if (mlir::isa<mlir::LLVM::LLVMStructType>(slot))
        return elem_ptr;
    return builder_.create<mlir::LLVM::LoadOp>(loc_, slot, elem_ptr);
}

// RefRepr op: extract the DATA half of a reference value. Thin → the value is
// the data pointer (identity). Fat → load field 0 of the {data,meta} pair the
// value points at (field 0 is a ptr at offset 0 for every fat repr).
mlir::Value MLIRGenImpl::repr_data(RefReprKind k, mlir::Value v) {
    if (k == RefReprKind::ThinPtr || k == RefReprKind::NotARef) return v;
    auto stype = slice_llvm_type();
    llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
    auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, v, pi);
    return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), pp);
}

// RefRepr op: extract the METADATA half (len / vtable). Thin → none (null).
// Fat → load field 1 of the {data,meta} pair (returned as i64, matching the
// slice-len extraction; a vtable consumer casts the ptr-sized value).
mlir::Value MLIRGenImpl::repr_meta(RefReprKind k, mlir::Value v) {
    if (k == RefReprKind::ThinPtr || k == RefReprKind::NotARef) return nullptr;
    auto stype = slice_llvm_type();
    llvm::SmallVector<mlir::LLVM::GEPArg> li{int32_t(0), int32_t(1)};
    auto lp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, v, li);
    return builder_.create<mlir::LLVM::LoadOp>(loc_, builder_.getI64Type(), lp);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ESliceLenView v, TypeRef) {
    if (!v.slice()) return nullptr;
    TypeRef sl_ty = v.slice().type(pool_impl());
    auto slice = gen_expr(v.slice());
    if (!slice) return nullptr;
    // A thin #[self_describing] DstRef carries no out-of-band metadata — its tail
    // length is recovered IN-BAND via dst_len(header_ptr). (slice = the header
    // pointer itself, since repr_data(ThinPtr) is the value.)
    if (dstref_pointee_self_describing(sl_ty))
        return emit_dst_len(slice, sl_ty);
    // RefRepr (Phase 1): len = the metadata half of the fat receiver.
    return repr_meta(ref_repr_of(sl_ty), slice);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ESlicePtrView v, TypeRef) {
    if (!v.slice()) return nullptr;
    TypeRef sl_ty = v.slice().type(pool_impl());
    auto slice = gen_expr(v.slice());
    if (!slice) return nullptr;
    // RefRepr (Phase 1): data ptr = the data half of the fat receiver.
    return repr_data(ref_repr_of(sl_ty), slice);
}

// ---------------------------------------------------------------------------
// format() built-in
// ---------------------------------------------------------------------------

int MLIRGenImpl::format_type_tag(TypeRef t) noexcept {
    if (!t) return 0;
    if (slice_ref_pointee_of(t)) return 2;   // `&str` / `&[T]`
    switch (TypeRef(t).kind()) {
        case LogosType::Kind::I32:    return 0;
        case LogosType::Kind::I64:    return 1;
        case LogosType::Kind::Ptr:    return 2;
        case LogosType::Kind::Bool:   return 3;
        case LogosType::Kind::U8:     return 4;
        case LogosType::Kind::U32:    return 5;
        case LogosType::Kind::U64:    return 6;
        case LogosType::Kind::I8:     return 7;
        case LogosType::Kind::I16:    return 0;  // dispatches as i32
        case LogosType::Kind::U16:    return 5;  // dispatches as u32
        case LogosType::Kind::I24:    return 1;  // dispatches as i64
        case LogosType::Kind::I56:    return 1;  // dispatches as i64
        case LogosType::Kind::U24:    return 6;  // dispatches as u64
        case LogosType::Kind::U56:    return 6;  // dispatches as u64
        case LogosType::Kind::I128:   return 1;  // dispatches as i64
        case LogosType::Kind::U128:   return 6;  // dispatches as u64
        case LogosType::Kind::Usize:  return 6;  // dispatches as u64
        case LogosType::Kind::Isize:  return 1;  // dispatches as i64
        case LogosType::Kind::IntLit: return 0;
        default:                      return 0;
    }
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EFormatCallView v, TypeRef) {
    if (!v.fmt()) return nullptr;
    auto fmt_val = gen_expr(v.fmt());
    if (!fmt_val) return nullptr;

    auto arg_types = v.arg_types(pool_impl());
    std::vector<lir_view::ExprRef> arg_refs;
    v.each_arg([&](lir_view::ExprRef r) { arg_refs.push_back(r); });
    int n = (int)arg_refs.size();

    auto i32_type = builder_.getI32Type();
    auto i64_type = builder_.getI64Type();

    // Allocate [n x i32] tags and [n x i64] data arrays on stack.
    int64_t n_cnt = n > 0 ? n : 1;
    auto tags_alloca = create_entry_alloca(i32_type, n_cnt);
    auto data_alloca = create_entry_alloca(i64_type, n_cnt);

    for (int i = 0; i < n; ++i) {
        int tag = format_type_tag(arg_types[i]);

        // Store tag at tags[i]
        llvm::SmallVector<mlir::LLVM::GEPArg> ti{int32_t(i)};
        auto tgep = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), i32_type, tags_alloca, ti);
        auto tag_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, tag, 32);
        builder_.create<mlir::LLVM::StoreOp>(loc_, tag_val, tgep);

        // Evaluate arg and widen to i64.
        // Unsigned types narrower than 64 bits must be zero-extended, not sign-extended.
        if (!arg_refs[i]) return nullptr;
        auto arg_val = gen_expr(arg_refs[i]);
        if (!arg_val) return nullptr;
        mlir::Value as_i64;
        if (arg_val.getType() == ptr_type()) {
            as_i64 = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, i64_type, arg_val);
        } else {
            TypeRef arg_lt = static_cast<size_t>(i) < arg_types.size() ? arg_types[i] : TypeRef{};
            bool arg_unsigned = arg_lt &&
                LogosType::is_unsigned_repr_kind(arg_lt.kind());
            auto ai = mlir::dyn_cast<mlir::IntegerType>(arg_val.getType());
            if (arg_unsigned && ai && ai.getWidth() < 64)
                as_i64 = builder_.create<mlir::arith::ExtUIOp>(loc_, i64_type, arg_val);
            else
                as_i64 = coerce_int(arg_val, i64_type);
        }

        // Store data at data[i]
        llvm::SmallVector<mlir::LLVM::GEPArg> di{int32_t(i)};
        auto dgep = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), i64_type, data_alloca, di);
        builder_.create<mlir::LLVM::StoreOp>(loc_, as_i64, dgep);
    }

    // Call __format_impl(fmt, tags_ptr, data_ptr, nargs)
    auto mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto impl_fn = mod.lookupSymbol<mlir::func::FuncOp>("__format_impl");
    if (!impl_fn) {
        bug_printf(
            "format() requires 'use std.lang.text;' to be imported");
        return nullptr;
    }
    auto n_i32 = builder_.create<mlir::arith::ConstantIntOp>(loc_, n, 32);
    llvm::SmallVector<mlir::Value> call_args{fmt_val, tags_alloca, data_alloca, n_i32};
    auto call = builder_.create<mlir::func::CallOp>(loc_, impl_fn, call_args);
    return call.getNumResults() > 0 ? call.getResult(0) : nullptr;
}

// ---------------------------------------------------------------------------
// Misc expression kinds
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EPackExpandView, TypeRef) {
    bug_raw("unexpected EPackExpand (should have been expanded by mono)");
    return nullptr;
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ESizeOfView v, TypeRef) {
    // Compile-time constant from the unified layout — alignment-correct and
    // consistent with every other size query (enum payload bytes, Vec/HashMap
    // strides, alloc sizes). The former GEP-null trick folded through MLIR's
    // (unset) DataLayout and under-counted inter-field padding (e.g. {i32,i64}
    // → 12 instead of 16), so alloc(sizeof::<T>()) overflowed.
    uint64_t sz = layout_of(v.elem_type(pool_impl())).size;
    return builder_.create<mlir::arith::ConstantIntOp>(loc_, (int64_t)sz, 64);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EAlignOfView v, TypeRef) {
    // Compile-time constant from the same unified layout that drives sizeof.
    uint64_t a = layout_of(v.elem_type(pool_impl())).align;
    return builder_.create<mlir::arith::ConstantIntOp>(loc_, (int64_t)(a ? a : 1), 64);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EPtrArithView v, TypeRef) {
    auto ptr_ref    = v.ptr();
    auto offset_ref = v.offset();
    auto op         = EPtrArith::Op(v.op_code());
    if (!ptr_ref || !offset_ref) return nullptr;
    TypeRef ptr_ty = ptr_ref.type(pool_impl());
    TypeRef off_ty = offset_ref.type(pool_impl());
    auto p = gen_expr(ptr_ref);
    auto n = gen_expr(offset_ref);
    if (!p || !n) return nullptr;
    // Widen/narrow offset to i64 just in case.
    if (auto it = mlir::dyn_cast<mlir::IntegerType>(n.getType()))
        if (it.getWidth() != 64)
            n = coerce_int(n, builder_.getI64Type(), off_ty);
    // Negate for Sub variants.
    if (op == EPtrArith::ByteSub || op == EPtrArith::Sub) {
        auto zero = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
        n = builder_.create<mlir::arith::SubIOp>(loc_, zero, n);
    }
    mlir::Type elem_ty = builder_.getI8Type();  // default: byte indexing
    if (op == EPtrArith::Add || op == EPtrArith::Sub) {
        // Element indexing uses the pointee type from the receiver.
        // The element's SLOT — the stride `p[i]` / `&p[i]` index by
        // (gen_lvalue_addr's IndexRead). logos_to_mlir answers the VALUE
        // handle, an 8-byte `ptr` for a fat element (`&str`, `Box<dyn>`, a
        // closure, a tuple), so `p.add(1)` landed mid-element.
        TypeRef pt = ptr_ty;
        if (pt && pt.pointee())
            if (mlir::Type st = place_slot_type(pt.pointee())) elem_ty = st;
    }
    llvm::SmallVector<mlir::LLVM::GEPArg> idx{n};
    return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), elem_ty, p, idx);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EPtrDiffView v, TypeRef) {
    if (!v.lhs() || !v.rhs()) return nullptr;
    TypeRef lhs_ty = v.lhs().type(pool_impl());
    auto a = gen_expr(v.lhs());
    auto b = gen_expr(v.rhs());
    if (!a || !b) return nullptr;
    auto i64ty = builder_.getI64Type();
    auto ai = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, i64ty, a);
    auto bi = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, i64ty, b);
    mlir::Value diff = builder_.create<mlir::arith::SubIOp>(loc_, ai, bi);
    if (v.by_byte()) return diff;
    // Element distance: diff / sizeof(pointee).
    TypeRef pt = lhs_ty;
    if (!pt || !pt.pointee()) return diff;
    // The element SLOT, as EPtrArith and indexing stride by.
    mlir::Type elem_mlir = place_slot_type(pt.pointee());
    if (!elem_mlir) return diff;
    // sizeof trick.
    mlir::Value zero = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
    mlir::Value null_ptr = builder_.create<mlir::LLVM::IntToPtrOp>(loc_, ptr_type(), zero);
    llvm::SmallVector<mlir::LLVM::GEPArg> one{int32_t(1)};
    auto size_ptr = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), elem_mlir, null_ptr, one);
    auto sz = builder_.create<mlir::LLVM::PtrToIntOp>(loc_, i64ty, size_ptr);
    return builder_.create<mlir::arith::DivSIOp>(loc_, diff, sz);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::ETypeCodeOfView, TypeRef) {
    // Should have been folded to ELitInt by mono.  Emit 0 as a defensive
    // fallback (not expected to be reached for well-formed programs).
    return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EBlockExprView v, TypeRef) {
    // N3: a value-producing block expression scopes its own `let` bindings —
    // an inner `let x` must NOT leak out and clobber an outer `x`'s slot
    // (`let y = { let x = 100; x + 1 }` was silently overwriting the outer x).
    //
    // The restore is SURGICAL: sema reuses EBlockExpr for many *transparent*
    // synthetic constructs (desugar temporaries, match-arm/if-branch bodies)
    // whose bindings must LEAK to the enclosing scope, so a blanket
    // snapshot/restore (as SBlockView does for real `{}` statement blocks)
    // breaks them. We therefore revert ONLY the names that are re-bound by a
    // direct `let` at this block's top level AND already existed in the outer
    // scope — i.e. genuine user shadowing. Synthetic blocks bind fresh
    // `__`-prefixed names (not outer shadows), so they are untouched.
    std::vector<std::string> shadowed;
    if (auto br = v.block(); br) {
        br.each_stmt([&](lir_view::StmtRef s) {
            if (s.kind() != lir_schema::stmt::Code::Let) return;
            std::string n(lir_view::SLetView{s}.name());
            if (scope_.count(n)) shadowed.push_back(n);
        });
    }
    // Snapshot prior state for just the shadowed names.
    struct Saved {
        bool in_scope = false;            mlir::Value scope_val;
        bool in_local_ptr = false;        mlir::Type  local_ptr_val;
        bool in_struct = false;           std::string struct_val;
        bool in_elem = false;             mlir::Type  elem_val;
        bool in_dyn = false;              std::string dyn_val;
        bool in_subscript = false;        mlir::Type  subscript_val;
        bool in_slice = false;            mlir::Type  slice_val;
        bool in_tuple = false, in_tenum = false, in_tenum_ptr = false;
        bool in_raw_dyn = false, in_dyn_ptr_handle = false;
        bool in_ref_param = false, in_ptr_family = false;
    };
    std::unordered_map<std::string, Saved> saved;
    for (auto& n : shadowed) {
        Saved sv;
        if (auto it = scope_.find(n); it != scope_.end())            { sv.in_scope=true; sv.scope_val=it->second; }
        if (auto it = var_local_ptrs_.find(n); it != var_local_ptrs_.end()) { sv.in_local_ptr=true; sv.local_ptr_val=it->second; }
        if (auto it = var_struct_.find(n); it != var_struct_.end())  { sv.in_struct=true; sv.struct_val=it->second; }
        if (auto it = var_elem_types_.find(n); it != var_elem_types_.end()) { sv.in_elem=true; sv.elem_val=it->second; }
        if (auto it = var_dyn_trait_.find(n); it != var_dyn_trait_.end()) { sv.in_dyn=true; sv.dyn_val=it->second; }
        if (auto it = var_subscript_.find(n); it != var_subscript_.end()) { sv.in_subscript=true; sv.subscript_val=it->second; }
        if (auto it = var_slice_.find(n); it != var_slice_.end())    { sv.in_slice=true; sv.slice_val=it->second; }
        sv.in_tuple          = var_tuple_.count(n) > 0;
        sv.in_tenum          = var_tagged_enum_.count(n) > 0;
        sv.in_tenum_ptr      = var_tagged_enum_ptr_.count(n) > 0;
        sv.in_raw_dyn        = var_raw_dyn_.count(n) > 0;
        sv.in_dyn_ptr_handle = dyn_ptr_to_handle_vars_.count(n) > 0;
        sv.in_ref_param      = ref_param_names_.count(n) > 0;
        sv.in_ptr_family     = ptr_family_param_.count(n) > 0;
        saved[n] = sv;
    }
    auto restore = [&]() {
        for (auto& [n, sv] : saved) {
            if (sv.in_scope)      scope_[n] = sv.scope_val;                 else scope_.erase(n);
            if (sv.in_local_ptr)  var_local_ptrs_[n] = sv.local_ptr_val;    else var_local_ptrs_.erase(n);
            if (sv.in_struct)     var_struct_[n] = sv.struct_val;           else var_struct_.erase(n);
            if (sv.in_elem)       var_elem_types_[n] = sv.elem_val;         else var_elem_types_.erase(n);
            if (sv.in_dyn)        var_dyn_trait_[n] = sv.dyn_val;           else var_dyn_trait_.erase(n);
            if (sv.in_subscript)  var_subscript_[n] = sv.subscript_val;     else var_subscript_.erase(n);
            if (sv.in_slice)      var_slice_[n] = sv.slice_val;             else var_slice_.erase(n);
            if (sv.in_tuple)      var_tuple_.insert(n);                     else var_tuple_.erase(n);
            if (sv.in_tenum)      var_tagged_enum_.insert(n);               else var_tagged_enum_.erase(n);
            if (sv.in_tenum_ptr)  var_tagged_enum_ptr_.insert(n);           else var_tagged_enum_ptr_.erase(n);
            if (sv.in_raw_dyn)    var_raw_dyn_.insert(n);                   else var_raw_dyn_.erase(n);
            if (sv.in_dyn_ptr_handle) dyn_ptr_to_handle_vars_.insert(n);    else dyn_ptr_to_handle_vars_.erase(n);
            if (sv.in_ref_param)  ref_param_names_.insert(n);               else ref_param_names_.erase(n);
            if (sv.in_ptr_family) ptr_family_param_.insert(n);              else ptr_family_param_.erase(n);
        }
    };
    if (auto br = v.block(); br) gen_block(br);
    if (is_terminated(builder_.getBlock())) { restore(); return nullptr; }
    mlir::Value result = nullptr;
    if (auto rr = v.result(); rr) {
        result = gen_expr(rr);
    }
    restore();
    return result;
}

// ---------------------------------------------------------------------------
// Writ SDN literal — zone blob builder (C++ Writ API + clone())
// ---------------------------------------------------------------------------
//
// Strategy: construct the literal's WritVal tree into a live mutable
// Writ document via the public C++ Writ API (ObjectArray / ObjectMap /
// TypedArray<T> / TypedMap<K,V> / ArenaString / anyval_put), then clone()
// it into a packed arena. Extract the packed bytes as the emit blob.
// PARAM slot offsets come from clone()'s out_params — single source of
// truth for both wire format and PARAM bookkeeping.

namespace {

using logos::writ::AnyVal;
using logos::writ::Arena;
using logos::writ::ArenaMode;
using logos::writ::ArenaString;
using logos::writ::WritAccess;
using logos::writ::ObjectArray;
using logos::writ::ObjectMap;
using logos::writ::TypedArray;
using logos::writ::arena_offset_t;
using logos::writ::anyval_put;
using logos::writ::make_doc;

struct WritZoneBuild {
    std::vector<uint8_t>                        blob;
    std::vector<std::pair<uint32_t, uint32_t>>  param_slots;  // (blob_off, value_idx)
};

// Build a WritVal into the live `doc`, returning the raw AnyVal u32.
// For PARAM (WVCapture), returns the inline PARAM raw; the caller writes it
// into the slot, and clone() will pick it up via its out_params bookkeeping.
// Returns a proper Writ SELF-relative AnyVal (Pod for scalars/captures, Ref for
// strings/arrays/maps/types). NOT the legacy u32 base-relative "raw" — that made
// from_raw(off) resolve to &slot+off = garbage.
static AnyVal build_writ_val(lir_view::WritValRef v,
                               logos::writ::Writ& doc);
// ADR 0060 D1: a `<type:T>` lowers to T's document, built by the literal's emitter (it knows
// layouts); null outside one, and a literal without a resolved type keeps keys 0-2.
struct WritTypeDocs {
    const TypePoolImpl* pool;
    std::function<AnyVal(TypeRef, logos::writ::Writ&)> doc;
};
static thread_local const WritTypeDocs* t_writ_type_docs = nullptr;

// Self-relative Ref to an in-arena object (single-segment doc → base+off is absolute).
static AnyVal ptr_anyval(const void* obj) {
    AnyVal r; r.set_ref(obj); return r;
}

static uint32_t build_object_array(lir_view::WVArrayView arr,
                                   logos::writ::Writ& doc) {
    uint64_t n = arr.size();
    uint32_t a_off = doc.make_array(n ? n : uint64_t{4}).get().offset().value();
    for (uint64_t i = 0; i < n; ++i) {
        AnyVal elem_av = build_writ_val(arr.elem(i), doc);   // may alloc → re-fetch view
        logos::writ::ArrayView(arena_offset_t(a_off), doc.holder())
            .push_back(elem_av).get();
    }
    return a_off;
}

template <typename T>
static uint32_t build_typed_array_scalar(lir_view::WVArrayView arr,
                                         logos::writ::Writ& doc) {
    uint64_t n = arr.size();
    auto* a = doc.make_typed<TypedArray<T>>(n ? n : uint64_t{4}).get();
    uint32_t a_off = static_cast<uint32_t>(
        reinterpret_cast<uint8_t*>(a) - WritAccess::base(doc));
    for (uint64_t i = 0; i < n; ++i) {
        T val = 0;
        auto er = arr.elem(i);
        if (er && er.kind() == lir_schema::writ_val::Code::Int) {
            val = static_cast<T>(lir_view::WVIntView{er}.value());
        }
        auto* cur = reinterpret_cast<TypedArray<T>*>(
            WritAccess::base(doc) + a_off);
        cur->push_back(val, WritAccess::arena(doc)).get();
    }
    return a_off;
}

static uint32_t build_array(lir_view::WVArrayView arr,
                            logos::writ::Writ& doc) {
    auto et = arr.elem_type();
    if (et == "I8")  return build_typed_array_scalar<int8_t>(arr, doc);
    if (et == "U8")  return build_typed_array_scalar<uint8_t>(arr, doc);
    if (et == "I16") return build_typed_array_scalar<int16_t>(arr, doc);
    if (et == "U16") return build_typed_array_scalar<uint16_t>(arr, doc);
    if (et == "I32") return build_typed_array_scalar<int32_t>(arr, doc);
    if (et == "U32") return build_typed_array_scalar<uint32_t>(arr, doc);
    if (et == "I64") return build_typed_array_scalar<int64_t>(arr, doc);
    if (et == "U64") return build_typed_array_scalar<uint64_t>(arr, doc);
    if (et == "F32") return build_typed_array_scalar<float>(arr, doc);
    if (et == "F64") return build_typed_array_scalar<double>(arr, doc);
    return build_object_array(arr, doc);
}

static uint32_t build_object_map(lir_view::WVMapView map,
                                 logos::writ::Writ& doc) {
    uint64_t n = map.size();
    uint32_t cap = 8;
    while (cap < n * 2 || cap < 8) cap <<= 1;
    uint32_t m_off = doc.make_object_map(cap).get().offset().value();
    for (uint64_t i = 0; i < n; ++i) {
        std::string key_str = map.int_keyed()
            ? std::to_string(map.int_key(i))
            : std::string(map.str_key(i));
        AnyVal val_av = build_writ_val(map.value(i), doc);
        logos::writ::MapView(arena_offset_t(m_off), doc.holder())
            .put(key_str, val_av).get();
    }
    return m_off;
}

template <typename Map, typename K>
static uint32_t build_typed_map_anyval(lir_view::WVMapView map,
                                       logos::writ::Writ& doc) {
    uint64_t n = map.size();
    uint32_t cap = n == 0 ? 1 : static_cast<uint32_t>(n);
    auto* m = doc.make_typed<Map>(cap).get();
    uint32_t m_off = static_cast<uint32_t>(
        reinterpret_cast<uint8_t*>(m) - WritAccess::base(doc));
    for (uint64_t i = 0; i < n; ++i) {
        K key = static_cast<K>(map.int_key(i));
        AnyVal val_av = build_writ_val(map.value(i), doc);
        auto* cur = reinterpret_cast<Map*>(
            WritAccess::base(doc) + m_off);
        cur->put(key, val_av);
    }
    return m_off;
}

static uint32_t build_map(lir_view::WVMapView map,
                          logos::writ::Writ& doc) {
    auto kt = map.key_type();
    if (kt == "I32") return build_typed_map_anyval<logos::writ::TypedMap<int32_t>, int32_t>(map, doc);
    if (kt == "U32") return build_typed_map_anyval<logos::writ::TypedMap<uint32_t>, uint32_t>(map, doc);
    if (kt == "I64") return build_typed_map_anyval<logos::writ::TypedMap<int64_t>, int64_t>(map, doc);
    if (kt == "U64") return build_typed_map_anyval<logos::writ::TypedMap<uint64_t>, uint64_t>(map, doc);
    return build_object_map(map, doc);
}

static AnyVal build_writ_val(lir_view::WritValRef v,
                               logos::writ::Writ& doc) {
    if (!v) return AnyVal::null();
    using HC = lir_schema::writ_val::Code;
    switch (v.kind()) {
    case HC::Null:
        return AnyVal::null();
    case HC::Bool:
        // Boolean: writ WA_BOOL = 2 (was legacy type_hash 37).
        return AnyVal::from_value<uint8_t>(
            lir_view::WVBoolView{v}.value() ? 1 : 0, 2);
    case HC::Int: {
        int64_t iv = lir_view::WVIntView{v}.value();
        if (iv >= -8388608LL && iv <= 8388607LL)
            return AnyVal::from_value<int32_t>(static_cast<int32_t>(iv));
        return doc.box<int64_t>(iv).get();
    }
    case HC::Float:
        return doc.box<double>(lir_view::WVFloatView{v}.value()).get();
    case HC::Str: {
        auto sv = lir_view::WVStrView{v}.value();
        return doc.make_string(std::string(sv)).get().to_anyval();
    }
    case HC::Array: {
        uint32_t off = build_array(lir_view::WVArrayView{v}, doc);   // build FIRST (may realloc)
        return ptr_anyval(WritAccess::base(doc) + off);            // then re-fetch base
    }
    case HC::Map: {
        uint32_t off = build_map(lir_view::WVMapView{v}, doc);
        return ptr_anyval(WritAccess::base(doc) + off);
    }
    case HC::Capture:
        // Inline PARAM (tc=127): word = (value_index << 8) | ((127&0x7F)<<1) | 1.
        return AnyVal::pod(lir_view::WVCaptureView{v}.value_index(), 127);
    case HC::Type: {
        // Component-metaprog slice 1C: emit a TinyObjectMap whose
        // schema_type_code = type_hash::Type=107 carrying:
        //   key 0: kind (u32, inline AnyVal)
        //   key 1: uid  (u64, ptr-mode AnyVal)
        //   key 2: name (ArenaString ptr-mode AnyVal)
        lir_view::WVTypeView tv{v};
        if (t_writ_type_docs)
            if (TypeRef t = tv.type(t_writ_type_docs->pool)) return t_writ_type_docs->doc(t, doc);
        auto mv = doc.make_tiny_map_view(/*cap=*/4).get();
        mv.set_schema_type_code(logos::writ::type_hash::Type);
        uint32_t m_off = mv.offset().value();

        AnyVal kind_av = AnyVal::from_value<uint32_t>(tv.kind());
        AnyVal uid_av  = doc.box<uint64_t>(tv.uid()).get();
        AnyVal name_av = doc.make_string(std::string(tv.name())).get().to_anyval();

        // Re-fetch the map by offset each put (a build_*/box alloc above may have
        // relocated under GrowableSingleChunk); the TinyMapView wraps the resolve.
        auto map_at = [&] {
            return logos::writ::TinyMapView(arena_offset_t(m_off), doc.holder());
        };
        map_at().put(0, kind_av).get();
        map_at().put(1, uid_av).get();
        map_at().put(2, name_av).get();

        return map_at().to_anyval();
    }
    }
    return AnyVal::null();
}

// Build the full zone blob for an EWritLit node.
// Steps:
//   1. Make a fresh doc (DocumentHeader at offset 0).
//   2. Build the root value tree.
//   3. Write root AnyVal.raw into DocumentHeader (works for inline + ptr
//      alike — AnyVal bit0 disambiguates on read; see Task 1 in clone.cpp).
//   4. clone() → packed arena + PARAM slot list.
//   5. Extract bytes from packed head() chunk.
// Collect PARAM slots (inline Pod code 127: word = (value_idx<<8)|0xFF) by
// walking every at-rest AnyVal slot reachable from the root of a COMPACTIFIED
// single-segment writ blob. writ's compactify (unlike the legacy clone)
// has no out_params channel, so the capture-patch slot list is rebuilt here.
static void collect_param_slots(
        const uint8_t* base, size_t used, uint64_t slot_off,
        std::vector<std::pair<uint32_t, uint32_t>>& out,
        std::unordered_set<uint64_t>& visited) {
    if (slot_off + 8 > used) return;
    int64_t w = *reinterpret_cast<const int64_t*>(base + slot_off);
    if (w == 0) return;
    if (w & 1) {  // Pod
        uint64_t uw = static_cast<uint64_t>(w);
        if (((uw >> 1) & 0x7F) == 127)
            out.emplace_back(static_cast<uint32_t>(slot_off),
                             static_cast<uint32_t>(uw >> 8));
        return;
    }
    // Ref: object at slot + w; type tag immediately before it (datatag varint).
    uint64_t obj = slot_off + static_cast<uint64_t>(w);
    if (obj == 0 || obj + 8 > used) return;
    // Shared (DAG) and cyclic objects: descend each object ONCE — quote/AST blobs
    // share subtrees heavily, and an unbounded re-walk overflows the stack.
    if (!visited.insert(obj).second) return;
    uint8_t hb = base[obj - 1];
    uint64_t tc = 0;
    if (hb >= 1 && hb <= 222) {
        tc = hb;
    } else if (hb >= 223 && hb <= 230) {
        size_t n = static_cast<size_t>(hb) - 223 + 1;
        for (size_t i = 0; i < n && obj >= 2 + i; ++i)
            tc |= static_cast<uint64_t>(base[obj - 2 - i]) << (i * 8);
    } else {
        return;
    }
    auto walk_elems = [&](uint64_t relptr_field_off, uint64_t n, uint64_t stride,
                          uint64_t first_elem_delta) {
        if (relptr_field_off + 8 > used) return;
        int64_t rel = *reinterpret_cast<const int64_t*>(base + relptr_field_off);
        if (rel == 0) return;
        uint64_t elems = relptr_field_off + static_cast<uint64_t>(rel);
        for (uint64_t i = 0; i < n; ++i)
            collect_param_slots(base, used,
                                elems + i * stride + first_elem_delta, out, visited);
    };
    using namespace logos::writ;
    switch (tc) {
    case tc::ARRAY: {  // ObjectArray {size,cap,data→AnyVal[]}
        uint64_t n = *reinterpret_cast<const uint64_t*>(base + obj);
        walk_elems(obj + 16, n, 8, 0);
        break;
    }
    case tc::MAP: {    // ObjectMap {count,cap,data→MapEntry{key,val}[]} — walk vals of ALL cap slots
        uint64_t cap = *reinterpret_cast<const uint64_t*>(base + obj + 8);
        walk_elems(obj + 16, cap, 16, 8);
        break;
    }
    case tc::TINYMAP: {  // TinyObjectMap {header,schema,data→AnyVal[]}; size = header bits[58:63]
        uint64_t hdr = *reinterpret_cast<const uint64_t*>(base + obj);
        walk_elems(obj + 16, hdr >> 58, 8, 0);
        break;
    }
    case tc::TYPEDVALUE:  // 3 at-rest words {type_name,params,init}
        collect_param_slots(base, used, obj, out, visited);
        collect_param_slots(base, used, obj + 8, out, visited);
        collect_param_slots(base, used, obj + 16, out, visited);
        break;
    case tc::PARAMETER:   // Parameter object: {name,value}
        collect_param_slots(base, used, obj, out, visited);
        collect_param_slots(base, used, obj + 8, out, visited);
        break;
    case tc::MAP_I32: case tc::MAP_U32:
    case tc::MAP_I64: case tc::MAP_U64: {  // TypedMap {size,cap,keys,vals→AnyVal[]}
        uint64_t n = *reinterpret_cast<const uint64_t*>(base + obj);
        walk_elems(obj + 24, n, 8, 0);
        break;
    }
    default:  // strings, boxed scalars, typed arrays, Decimal — leaves
        break;
    }
}

static WritZoneBuild build_writ_zone(lir_view::EWritLitView e) {
    auto doc = logos::writ::make_doc_single_chunk().get();
    AnyVal root_av = build_writ_val(e.root(), doc);
    WritAccess::set_root_offset(doc, root_av);   // AnyVal overload (no offset)

    auto packed = logos::writ::compactify(doc).get();

    auto& packed_arena = WritAccess::arena(packed);
    const uint8_t* data = packed_arena.head().data();
    size_t used = packed_arena.total_used();

    WritZoneBuild out;
    out.blob.assign(data, data + used);
    // The document root word lives at blob offset 0 — walk from it.
    std::unordered_set<uint64_t> visited;
    collect_param_slots(out.blob.data(), used, 0, out.param_slots, visited);
    return out;
}
}  // namespace (zone builder helpers)

// Coerce a Logos runtime value to AnyVal.raw (u32) for writ capture substitution.
// Handles scalars that fit in 24 bits (embed_i24/embed_bool/etc.) and AnyVal passthrough.
// String/large-integer coercion is implemented in C5.
mlir::Value MLIRGenImpl::coerce_to_anyval_raw(mlir::Value v, TypeRef t) {
    if (!v || !t) return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
    auto i32_mlir = builder_.getIntegerType(32);
    using K = LogosType::Kind;
    switch (TypeRef(t).kind()) {
        case K::Bool: {
            // writ Pod bool: raw = (bool_val << 8) | (WA_BOOL<<1) | 1 = (b<<8) | 5
            // (WA_BOOL = 2). Was the legacy 0x4B (type_hash 37); build_writ_val matches.
            mlir::Value b = coerce_numeric(v, i32_mlir);
            mlir::Value shifted = builder_.create<mlir::arith::ShLIOp>(loc_, b,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 8, 32));
            return builder_.create<mlir::arith::OrIOp>(loc_, shifted,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 5, 32));
        }
        case K::I8:  case K::I16: case K::I32:
        case K::U8:  case K::U16: case K::U32:
        case K::I24: case K::U24: {
            // AnyVal::embed_i24: raw = ((v & 0xFFFFFF) << 8) | 0x2F (type_hash=23=0x17)
            mlir::Value iv = coerce_numeric(v, i32_mlir);
            mlir::Value masked = builder_.create<mlir::arith::AndIOp>(loc_, iv,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 0xFFFFFF, 32));
            mlir::Value shifted = builder_.create<mlir::arith::ShLIOp>(loc_, masked,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 8, 32));
            return builder_.create<mlir::arith::OrIOp>(loc_, shifted,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 0x2F, 32));
        }
        case K::I64: case K::U64: {
            // Truncate to low 24 bits and embed as i24. Values outside ±8M need C5.
            mlir::Value iv = coerce_numeric(v, i32_mlir);
            mlir::Value masked = builder_.create<mlir::arith::AndIOp>(loc_, iv,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 0xFFFFFF, 32));
            mlir::Value shifted = builder_.create<mlir::arith::ShLIOp>(loc_, masked,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 8, 32));
            return builder_.create<mlir::arith::OrIOp>(loc_, shifted,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 0x2F, 32));
        }
        case K::F32: case K::F64:
            // C4 bug fix: F32/F64 need zone-alloc RelPtr encoding (C5).
            // is_capturable no longer allows these; return null AnyVal as fallback.
            return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
        case K::Ptr: case K::Ref: case K::MutRef:
            // C4 bug fix: pointer/reference captures need varchar/C5 zone alloc.
            // is_capturable no longer allows these; return null AnyVal as fallback.
            return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
        case K::Struct:
            if (is_anyval(t)) {
                // C4 bug fix: use mlir::ArrayRef (not llvm::ArrayRef) for ExtractValueOp
                // to match the MLIR dialect API which takes mlir::ArrayRef<int64_t>.
                return builder_.create<mlir::LLVM::ExtractValueOp>(
                    loc_, v, mlir::ArrayRef<int64_t>{0});
            }
            break;
        default:
            break;
    }
    return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
}

// writ capture coercion: scalar capture value -> 8-byte VALUE-FORM WAny word.
// Pod = (v<<8)|(code<<1)|1 (bool code WA_BOOL=2 -> |5; ints as i56 code WA_I56=1
// -> |3). WAny captures pass their niche word through. Zone-alloc kinds
// (strings/floats/ptrs) are handled by the writ_ctr_alloc_* path, not here.
mlir::Value MLIRGenImpl::coerce_to_wany_raw(mlir::Value v, TypeRef t) {
    auto i64_mlir = builder_.getIntegerType(64);
    auto zero64 = [&]() {
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
    };
    if (!v || !t) return zero64();
    using K = LogosType::Kind;
    switch (TypeRef(t).kind()) {
        case K::Bool: {
            mlir::Value b = coerce_numeric(v, i64_mlir);
            mlir::Value shifted = builder_.create<mlir::arith::ShLIOp>(loc_, b,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 8, 64));
            return builder_.create<mlir::arith::OrIOp>(loc_, shifted,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 5, 64));
        }
        case K::I8:  case K::I16: case K::I32: case K::I64:
        case K::U8:  case K::U16: case K::U32: case K::U64:
        case K::I24: case K::U24: {
            mlir::Value iv = coerce_numeric(v, i64_mlir);
            mlir::Value shifted = builder_.create<mlir::arith::ShLIOp>(loc_, iv,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 8, 64));
            return builder_.create<mlir::arith::OrIOp>(loc_, shifted,
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 3, 64));
        }
        case K::Enum:
            if (TypeRef(t).enum_name() == "WAny") {
                if (v.getType() == i64_mlir) return v;
                if (mlir::isa<mlir::LLVM::LLVMStructType>(v.getType()))
                    return builder_.create<mlir::LLVM::ExtractValueOp>(
                        loc_, v, mlir::ArrayRef<int64_t>{0});
                return coerce_numeric(v, i64_mlir);
            }
            break;
        case K::Struct:
            if (is_anyval(t)) {
                // Legacy 4-byte AnyVal word zero-extended (i24/bool Pod encodings
                // coincide with writ in the low 32 bits).
                mlir::Value w = builder_.create<mlir::LLVM::ExtractValueOp>(
                    loc_, v, mlir::ArrayRef<int64_t>{0});
                return coerce_numeric(w, i64_mlir);
            }
            break;
        default:
            break;
    }
    return zero64();
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EReflectOfView v, TypeRef) {
    // ADR 0060 D7 (R6 S3): `reflect::<T>()` is T's document as a WritStatic over its static image.
    auto i8 = builder_.getIntegerType(8);
    int64_t root_rel = 0;
    const std::string sym = type_image_(v.type(pool_impl()), {}, 0, &root_rel);
    mlir::Value global_ptr = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), sym);
    mlir::Value offset8 = builder_.create<mlir::arith::ConstantIntOp>(loc_, 8, 64);
    mlir::Value blob_ptr = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), i8, global_ptr, mlir::ValueRange{offset8});

    // Return WritStatic { ptr: blob_ptr } as an alloca.
    //
    // QUALIFIED KEY FIRST, BARE SLOT LAST (task #99, second half). This lookup
    // was hardcoded BARE, and `struct_types_`'s bare slot is a
    // first-registered-wins alias -- so a user `struct WritStatic` in their own
    // package answered here. MEASURED, 4 lines, and it is a SILENT WRONG
    // ANSWER: the same program under nine other stdlib names and under a nonce
    // is correctly refused (`initializer type mismatch`), while the homonym is
    // ADMITTED, prints `mlir_gen: struct '<pkg>.WritStatic' has no field 'ptr'`,
    // writes the object, exits 0, and the binary then reads a field that was
    // never stored. Qualifying the PREDICATE (`is_writ_static`) was not enough
    // because this site never asks the predicate -- it asks the map by name.
    //
    // The bare fallback stays LAST and is not deleted: reversing that order
    // reddened two imported tests once, and the comment at sema's
    // `find_struct_repr_` records why. What changes is only that the stdlib's
    // own key is asked FIRST, so the alias can no longer answer ahead of it.
    static constexpr std::string_view kWritStaticPkg = "logos.lang.writ.wstatic";
    auto sit = struct_types_.find(qualify_pkg(kWritStaticPkg, "WritStatic"));
    if (sit == struct_types_.end()) sit = struct_types_.find("WritStatic");
    if (sit == struct_types_.end()) return blob_ptr;
    auto alloca = create_entry_alloca(sit->second.llvm_type);
    auto gep = gep_field(alloca, sit->second, "ptr");
    if (!gep) return blob_ptr;
    builder_.create<mlir::LLVM::StoreOp>(loc_, blob_ptr, gep);
    return alloca;
}

// An annotation argument as a Writ value: an enum value by its `Enum::Variant` text.
static AnyVal annot_value_(logos::writ::Writ& doc, lir_view::AnnotValueView v) {
    using AK = lir::LAnnotationValue::Kind;
    switch (static_cast<AK>(v.kind())) {
    case AK::Int:   return doc.box<int64_t>(v.i()).get();
    case AK::Float: return doc.box<double>(v.f()).get();
    case AK::Bool:  return AnyVal::from_value<uint8_t>(v.i() != 0 ? 1u : 0u, 37);
    case AK::Str:   return doc.make_string(v.s()).get().to_anyval();
    case AK::Enum:  return doc.make_string(std::string(v.enum_name()) + "::" + std::string(v.enum_variant())).get().to_anyval();
    case AK::Array: {
        std::vector<AnyVal> items;
        v.each_arr([&](lir_view::AnnotValueView x) { items.push_back(annot_value_(doc, x)); });
        const uint32_t a = doc.make_array(uint64_t(items.size())).get().offset().value();
        for (auto& x : items) logos::writ::ArrayView(arena_offset_t(a), doc.holder()).push_back(x).get();
        return ptr_anyval(WritAccess::base(doc) + a);
    }
    }
    return AnyVal{};
}

AnyVal type_doc_annotations(logos::writ::Writ& doc, lir_view::StructView sd) {
    if (!sd || sd.annotations_empty()) return AnyVal::null();
    std::vector<AnyVal> maps;
    sd.each_annotation([&](lir_view::AnnotInstanceView inst) {
        std::vector<std::pair<std::string, AnyVal>> kv{
            {"type", doc.make_string(inst.ann_fqn().empty() ? inst.ann_name() : inst.ann_fqn()).get().to_anyval()}};
        inst.each_kv([&](lir_view::AnnotKvView e) { kv.push_back({std::string(e.key_name()), annot_value_(doc, e.value())}); });
        const uint32_t m = doc.make_object_map(3).get().offset().value();
        for (auto& [k, x] : kv) logos::writ::MapView(arena_offset_t(m), doc.holder()).put(k, x).get();
        maps.push_back(ptr_anyval(WritAccess::base(doc) + m));
    });
    const uint32_t a = doc.make_array(uint64_t(maps.size())).get().offset().value();
    for (auto& x : maps) logos::writ::ArrayView(arena_offset_t(a), doc.holder()).push_back(x).get();
    return ptr_anyval(WritAccess::base(doc) + a);
}

AnyVal type_doc_schema(logos::writ::Writ& doc, lir_view::StructView sd, uint64_t code,
                       const std::function<TypeRef(lir_view::SchemaFieldView)>& field_type) {
    if (!sd || !sd.is_schema()) return AnyVal::null();
    std::vector<AnyVal> fs;
    for (auto f : sd.schema_fields()) {
        TypeRef ft = field_type(f);
        std::vector<std::pair<uint8_t, AnyVal>> kv{
            {0, doc.make_string(f.name()).get().to_anyval()},
            {1, AnyVal::from_value<uint32_t>(f.key())},
            {2, AnyVal::from_value<uint32_t>(schema_field_presence(ft, f.has_default(), f.retired()))},
            {3, doc.make_string(ft ? type_doc_name(ft) : std::string()).get().to_anyval()},
            {4, doc.box<uint64_t>(ft ? type_doc_uid(ft) : 0).get()},
            {5, doc.box<uint64_t>(ft ? type_doc_uid_hi(ft) : 0).get()}};
        // 6: a `#[default]`'s value, typed (i64, f64, bool or string), as protobuf's default_value.
        if (const std::string_view d = f.default_enc(); d.size() >= 2) {
            const std::string p(d.substr(2));
            switch (d[0]) {
                case 'i': kv.push_back({6, doc.box<int64_t>(std::stoll(p)).get()}); break;
                case 'f': { const uint64_t bits = std::stoull(p); double x; std::memcpy(&x, &bits, sizeof x);
                            kv.push_back({6, doc.box<double>(x).get()}); break; }
                case 'b': kv.push_back({6, AnyVal::from_value<bool>(p == "1")}); break;
                default:  kv.push_back({6, doc.make_string(p).get().to_anyval()}); break;
            }
        }
        const uint32_t m = doc.make_tiny_map_view(uint8_t(kv.size())).get().offset().value();
        for (auto& [k, x] : kv) logos::writ::TinyMapView(arena_offset_t(m), doc.holder()).put(k, x).get();
        fs.push_back(logos::writ::TinyMapView(arena_offset_t(m), doc.holder()).to_anyval());
    }
    const uint32_t a = doc.make_array(uint64_t(fs.size())).get().offset().value();
    for (auto& x : fs) logos::writ::ArrayView(arena_offset_t(a), doc.holder()).push_back(x).get();
    const AnyVal codev = doc.box<uint64_t>(code).get();
    const uint32_t m = doc.make_tiny_map_view(2).get().offset().value();
    logos::writ::TinyMapView(arena_offset_t(m), doc.holder()).put(0, codev).get();
    logos::writ::TinyMapView(arena_offset_t(m), doc.holder()).put(1, ptr_anyval(WritAccess::base(doc) + a)).get();
    return logos::writ::TinyMapView(arena_offset_t(m), doc.holder()).to_anyval();
}

// ADR 0060 D1: T's document { 0 kind, 1 uid, 2 name, 3 size, 4 align, 5 elems, 6 args, 7 len, 8 fields,
// 9 annotations }; size and align for a sized type only; one document per type in `doc`, shared by reference
// (memo). A field is { 0 name, 1 its type's uid }: a reference, as Zig's StructField.type, never a nested
// document (a type may contain itself); `field(ft)` hears each field type, whose document the registry gets too.
template <class ThickFn, class LayoutFn, class DeclFn, class FieldFn>
static AnyVal build_type_doc(TypeRef t, logos::writ::Writ& doc, std::unordered_map<const void*, uint32_t>& memo,
                             ThickFn thick, LayoutFn layout, DeclFn decl, FieldFn field, const TypePoolImpl* pool) {
    using K = LogosType::Kind;
    if (auto it = memo.find(t.addr()); it != memo.end())
        return logos::writ::TinyMapView(arena_offset_t(it->second), doc.holder()).to_anyval();
    std::vector<TypeRef> elems = type_doc_elems(t), args = t.type_args();
    auto arr = [&](const std::vector<TypeRef>& ts) -> AnyVal {
        std::vector<AnyVal> subs;
        for (TypeRef e : ts) subs.push_back(e ? build_type_doc(e, doc, memo, thick, layout, decl, field, pool) : AnyVal::null());   // build FIRST (may realloc)
        const uint32_t a_off = doc.make_array(uint64_t(subs.size())).get().offset().value();
        for (auto& sv : subs) logos::writ::ArrayView(arena_offset_t(a_off), doc.holder()).push_back(sv).get();
        return ptr_anyval(WritAccess::base(doc) + a_off);
    };
    const bool sized = type_doc_sized(t, thick);
    const uint64_t uid64 = type_doc_uid(t);   // ADR 0060 R6 S0: the TypeId uid
    std::vector<std::pair<uint8_t, AnyVal>> kv{
        {0, AnyVal::from_value<uint32_t>(uint32_t(TypeRef(t).kind()))},
        {1, doc.box<uint64_t>(uid64).get()},
        {2, doc.make_string(type_doc_name(t)).get().to_anyval()}};
    const AnyVal uid_hi = doc.box<uint64_t>(type_doc_uid_hi(t)).get();   // R8: key 10, the uid's high half
    if (sized) {
        const auto l = layout(t);
        kv.push_back({3, doc.box<uint64_t>(l.size).get()});
        kv.push_back({4, doc.box<uint64_t>(l.align).get()});
    }
    if (!elems.empty()) kv.push_back({5, arr(elems)});
    if (!args.empty()) kv.push_back({6, arr(args)});
    if (t.kind() == K::Array) kv.push_back({7, doc.box<uint64_t>(t.arr_size()).get()});
    if (lir_view::StructView sd = t.kind() == K::Struct || t.kind() == K::ZonedStruct ? decl(t) : lir_view::StructView{}) {
        std::vector<AnyVal> fs;
        for (auto f : sd.fields()) {
            TypeRef ft = f.type(pool);
            auto fm = doc.make_tiny_map_view(3).get();
            const uint32_t f_off = fm.offset().value();
            const AnyVal name = doc.make_string(f.name()).get().to_anyval(), uid = doc.box<uint64_t>(ft ? type_doc_uid(ft) : 0).get(),
                         hi = doc.box<uint64_t>(ft ? type_doc_uid_hi(ft) : 0).get();
            logos::writ::TinyMapView(arena_offset_t(f_off), doc.holder()).put(0, name).get();
            logos::writ::TinyMapView(arena_offset_t(f_off), doc.holder()).put(1, uid).get();
            logos::writ::TinyMapView(arena_offset_t(f_off), doc.holder()).put(2, hi).get();
            fs.push_back(logos::writ::TinyMapView(arena_offset_t(f_off), doc.holder()).to_anyval());
            if (ft) field(ft);
        }
        if (!fs.empty()) {
            const uint32_t a_off = doc.make_array(uint64_t(fs.size())).get().offset().value();
            for (auto& x : fs) logos::writ::ArrayView(arena_offset_t(a_off), doc.holder()).push_back(x).get();
            kv.push_back({8, ptr_anyval(WritAccess::base(doc) + a_off)});
        }
        if (AnyVal an = type_doc_annotations(doc, sd); !an.is_null()) kv.push_back({9, an});
    }
    kv.push_back({10, uid_hi});
    // ADR 0065 W6: a schema's declaration (code, fields), the evolution check's input.
    if (lir_view::StructView sd = t.kind() == K::Struct ? decl(t) : lir_view::StructView{}; sd && sd.is_schema())
        kv.push_back({11, type_doc_schema(doc, sd, sd.schema_code(),
                                          [&](lir_view::SchemaFieldView f) { return f.type(pool); })});
    auto mv = doc.make_tiny_map_view(uint8_t(kv.size())).get();
    mv.set_schema_type_code(logos::writ::type_hash::Type);
    const uint32_t m_off = mv.offset().value();
    for (auto& [k, av] : kv) logos::writ::TinyMapView(arena_offset_t(m_off), doc.holder()).put(k, av).get();
    memo.emplace(t.addr(), m_off);
    return logos::writ::TinyMapView(arena_offset_t(m_off), doc.holder()).to_anyval();
}

// One rodata global per distinct `[8-byte LE size][image]` (content-keyed: one address per image).
std::string MLIRGenImpl::static_blob_global_(const std::string& prefixed) {
    if (auto cit = writ_lit_global_cache_.find(prefixed); cit != writ_lit_global_cache_.end()) return cit->second;
    auto global_name = "__writ_lit_" + std::to_string(writ_lit_counter_++);
    auto parent_mod  = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    mlir::OpBuilder::InsertionGuard guard(builder_);
    builder_.setInsertionPointToStart(parent_mod.getBody());
    auto arr_type = mlir::LLVM::LLVMArrayType::get(builder_.getIntegerType(8), prefixed.size());
    auto g = builder_.create<mlir::LLVM::GlobalOp>(loc_, arr_type, /*isConstant=*/true, mlir::LLVM::Linkage::Internal,
        global_name, builder_.getStringAttr(llvm::StringRef(prefixed.data(), prefixed.size())));
    g.setUnnamedAddr(mlir::LLVM::UnnamedAddr::Global);
    writ_lit_global_cache_[prefixed] = global_name;
    return global_name;
}

// ADR 0060 D7: a `Type` value `{ d: *const u8 }`, the address of T's document in a static image (the
// registry holds it too), or of a generic constructor's { kind Generic, uid, name, len = arity } when t is null.
mlir::Value MLIRGenImpl::type_value_(TypeRef t, std::string_view gname, int64_t arity, TypeRef ret_type) {
    int64_t root_rel = 0;
    const std::string sym = type_image_(t, gname, arity, &root_rel);
    auto i8 = builder_.getIntegerType(8);
    mlir::Value base = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), sym);
    mlir::Value off = builder_.create<mlir::arith::ConstantIntOp>(loc_, 8 + root_rel, 64);
    mlir::Value d = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), i8, base, mlir::ValueRange{off});
    auto sit = ret_type && TypeRef(ret_type).kind() == LogosType::Kind::Struct ? find_struct_it(ret_type) : struct_types_.end();
    if (sit == struct_types_.end() || !sit->second.llvm_type) {
        bug_printf("type_value_: the `Type` struct has no layout (logos.std.compiler.metaprog not lowered)");
        return nullptr;
    }
    auto alloca = create_entry_alloca(sit->second.llvm_type);
    auto gep = gep_field(alloca, sit->second, "d");
    if (!gep) { bug_printf("type_value_: `Type` has no field `d`"); return nullptr; }
    builder_.create<mlir::LLVM::StoreOp>(loc_, d, gep);
    return alloca;
}

// The static image of t's document (a generic constructor's when t is null), `[8-byte LE size][image]`, its
// global's symbol; `root_rel` the at-rest root word, the document's offset from the image start.
std::string MLIRGenImpl::type_image_(TypeRef t, std::string_view gname, int64_t arity, int64_t* root_rel) {
    auto doc = logos::writ::make_doc_single_chunk().get();
    AnyVal root;
    if (t) {
        std::unordered_map<const void*, uint32_t> memo;
        root = type_doc_(t, doc, memo);
    } else {
        uint64_t uid = 1469598103934665603ull;   // FNV-1a over "generic:" + name, the constructor's identity
        for (char c : std::string("generic:") + std::string(gname)) { uid ^= uint8_t(c); uid *= 1099511628211ull; }
        std::vector<std::pair<uint8_t, AnyVal>> kv{
            {0, AnyVal::from_value<uint32_t>(uint32_t(LogosType::Kind::Generic))},
            {1, doc.box<uint64_t>(uid).get()},
            {2, doc.make_string(std::string(gname)).get().to_anyval()},
            {7, doc.box<uint64_t>(uint64_t(arity)).get()}};
        auto mv = doc.make_tiny_map_view(uint8_t(kv.size())).get();
        mv.set_schema_type_code(logos::writ::type_hash::Type);
        const uint32_t m_off = mv.offset().value();
        for (auto& [k, av] : kv) logos::writ::TinyMapView(arena_offset_t(m_off), doc.holder()).put(k, av).get();
        root = logos::writ::TinyMapView(arena_offset_t(m_off), doc.holder()).to_anyval();
    }
    WritAccess::set_root_offset(doc, root);
    auto packed = logos::writ::compactify(doc).get();
    auto& arena = WritAccess::arena(packed);
    std::string blob(reinterpret_cast<const char*>(arena.head().data()), arena.total_used());
    if (t) rtti_collect_(blob);
    std::memcpy(root_rel, blob.data(), sizeof *root_rel);   // the at-rest root word at image offset 0, self-relative (WView2::root)
    std::string prefixed(8, '\0');
    for (int k = 0; k < 8; ++k) prefixed[k] = char((uint64_t(blob.size()) >> (k * 8)) & 0xFF);
    prefixed += blob;
    return static_blob_global_(prefixed);
}

mlir::Value MLIRGenImpl::gen_expr_kind(lir_view::EWritLitView v, TypeRef ret_type) {
    // Metacall splice path: pre-serialised blob bypasses build_writ_zone.
    // Same rodata layout as the captures-free @-literal: [u64 size][bytes],
    // ptr returned by the wrapper points after the size prefix.
    // Helper: emit "AddressOf(global) + 8 → WritStatic alloca" given a global
    // symbol name. Used both on cache hit and after a fresh global is created.
    auto materialize_static = [&](const std::string& global_name) -> mlir::Value {
        auto i8 = builder_.getIntegerType(8);
        auto global_ptr = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), global_name);
        mlir::Value offset8 = builder_.create<mlir::arith::ConstantIntOp>(loc_, 8, 64);
        auto blob_ptr = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), i8, global_ptr, mlir::ValueRange{offset8});
        // Materialize as the WritLit's RESULT struct (WritStatic OR the
        // ABI-compatible ExprBlob — both a single `{ptr}`). A fn-macro quote
        // result is ExprBlob and may not import lang.writ.view, so WritStatic
        // can be registered-by-name but unlaid-out (null llvm_type) → prefer the
        // ret_type's registered struct, fall back to WritStatic.
        // #60: the return type's own struct is resolved through its TypeRef
        // (qualified first, folded bare, then raw bare) so a user struct sharing
        // a name with an imported one is not aliased onto the wrong layout.
        // The "WritStatic" default remains a HARDCODED BARE key — partition
        // cell (e): the intrinsic's own package is not available here, so it
        // cannot be qualified from a TypeRef. A user struct named WritStatic
        // still competes for that slot; recorded, not converted.
        std::string sname = "WritStatic";
        auto sit = struct_types_.end();
        if (ret_type && TypeRef(ret_type).kind() == LogosType::Kind::Struct) {
            auto rit = find_struct_it(ret_type);
            if (rit == struct_types_.end())
                rit = struct_types_.find(std::string(TypeRef(ret_type).struct_name()));
            if (rit != struct_types_.end() && rit->second.llvm_type) {
                sname = rit->first;
                sit = rit;
            }
        }
        if (sit == struct_types_.end()) sit = struct_types_.find(sname);
        if (sit == struct_types_.end() || !sit->second.llvm_type) return blob_ptr;
        auto alloca = create_entry_alloca(sit->second.llvm_type);
        auto gep = gep_field(alloca, sit->second, "ptr");
        if (!gep) {
            if (std::getenv("LOGOS_HLIT_DEBUG"))
                std::fprintf(stderr, "hlit: sname=%s rt=%s fields=%zu\n", sname.c_str(),
                    ret_type ? std::string(TypeRef(ret_type).struct_name()).c_str() : "<null>",
                    sit->second.fields.size());
            return blob_ptr;
        }
        builder_.create<mlir::LLVM::StoreOp>(loc_, blob_ptr, gep);
        return alloca;
    };

    if (auto sb = v.static_blob(); !sb.empty()) {
        rtti_collect_(std::string_view(reinterpret_cast<const char*>(sb.data()), sb.size()));
        auto i8 = builder_.getIntegerType(8);
        auto size_le = static_cast<uint64_t>(sb.size()) | (uint64_t(v.frag()) << 56);   // ADR 0059 D5: the fragment kind
        std::string prefixed(8, '\0');
        for (int k = 0; k < 8; ++k)
            prefixed[k] = static_cast<char>((size_le >> (k * 8)) & 0xFF);
        prefixed.append(sb.begin(), sb.end());

        // Content-keyed cache: identical bytes share one rodata global.
        if (auto cit = writ_lit_global_cache_.find(prefixed); cit != writ_lit_global_cache_.end()) {
            return materialize_static(cit->second);
        }

        auto lit_idx     = writ_lit_counter_++;
        auto global_name = "__writ_blob_" + std::to_string(lit_idx);
        auto parent_mod  = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
        auto save_pt     = builder_.saveInsertionPoint();
        builder_.setInsertionPointToStart(parent_mod.getBody());

        auto arr_type  = mlir::LLVM::LLVMArrayType::get(i8, prefixed.size());
        auto blob_attr = builder_.getStringAttr(
            llvm::StringRef(prefixed.data(), prefixed.size()));
        auto blob_global = builder_.create<mlir::LLVM::GlobalOp>(
            loc_, arr_type, /*isConstant=*/true, mlir::LLVM::Linkage::Internal,
            global_name, blob_attr);
        blob_global.setUnnamedAddr(mlir::LLVM::UnnamedAddr::Global);
        builder_.restoreInsertionPoint(save_pt);

        writ_lit_global_cache_[prefixed] = global_name;
        return materialize_static(global_name);
    }

    std::unordered_map<const void*, uint32_t> type_docs;
    std::function<AnyVal(TypeRef, logos::writ::Writ&)> type_doc = [&](TypeRef t, logos::writ::Writ& doc) -> AnyVal {
        return type_doc_(t, doc, type_docs);
    };
    const WritTypeDocs docs{pool_impl(), type_doc};
    struct DocsScope { const WritTypeDocs* prev; ~DocsScope() { t_writ_type_docs = prev; } } docs_scope{t_writ_type_docs};
    t_writ_type_docs = &docs;
    auto [blob, param_slots] = build_writ_zone(v);
    rtti_collect_(std::string_view(reinterpret_cast<const char*>(blob.data()), blob.size()));
    bool has_captures = v.has_captures();
    std::vector<TypeRef> capture_types;
    v.each_capture_type(pool_impl(), [&](TypeRef t){ capture_types.push_back(t); });
    std::vector<lir_view::ExprRef> capture_exprs;
    v.each_capture_expr([&](lir_view::ExprRef er){
        capture_exprs.push_back(er);
    });

    auto i8 = builder_.getIntegerType(8);

    // C8e: static @-literals (no captures) get an 8-byte little-endian size
    // prefix in rodata so that WritStatic::size() can read *(ptr - 8). The
    // resulting bytes are content-keyed in writ_lit_global_cache_ so
    // multiple references to the same const-value (e.g. an associated
    // constant accessed at multiple call sites) share one rodata global and
    // therefore one address.
    if (!has_captures) {
        auto size_le = static_cast<uint64_t>(blob.size());
        std::string prefixed(8, '\0');
        for (int k = 0; k < 8; ++k)
            prefixed[k] = static_cast<char>((size_le >> (k * 8)) & 0xFF);
        prefixed.append(blob.begin(), blob.end());

        if (auto cit = writ_lit_global_cache_.find(prefixed); cit != writ_lit_global_cache_.end()) {
            return materialize_static(cit->second);
        }

        auto lit_idx     = writ_lit_counter_++;
        auto global_name = "__writ_lit_" + std::to_string(lit_idx);
        auto parent_mod  = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
        auto save_pt     = builder_.saveInsertionPoint();
        builder_.setInsertionPointToStart(parent_mod.getBody());

        auto arr_type  = mlir::LLVM::LLVMArrayType::get(i8, prefixed.size());
        auto blob_attr = builder_.getStringAttr(
            llvm::StringRef(prefixed.data(), prefixed.size()));
        auto blob_global = builder_.create<mlir::LLVM::GlobalOp>(
            loc_, arr_type, /*isConstant=*/true, mlir::LLVM::Linkage::Internal,
            global_name, blob_attr);
        blob_global.setUnnamedAddr(mlir::LLVM::UnnamedAddr::Global);
        builder_.restoreInsertionPoint(save_pt);

        writ_lit_global_cache_[prefixed] = global_name;
        return materialize_static(global_name);
    }

    // Capture path: distinct lit_idx + slots table; runtime-evaluated captures
    // mean we don't dedupe these globals.
    auto lit_idx    = writ_lit_counter_++;
    auto global_name = "__writ_lit_" + std::to_string(lit_idx);
    auto parent_mod  = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto save_pt     = builder_.saveInsertionPoint();
    builder_.setInsertionPointToStart(parent_mod.getBody());

    // Capture path: emit plain blob (no size prefix).
    auto arr_type = mlir::LLVM::LLVMArrayType::get(i8, blob.size());
    auto blob_attr = builder_.getStringAttr(
        llvm::StringRef(reinterpret_cast<const char*>(blob.data()), blob.size()));
    auto cap_blob_global = builder_.create<mlir::LLVM::GlobalOp>(
        loc_, arr_type, /*isConstant=*/true, mlir::LLVM::Linkage::Internal,
        global_name, blob_attr);
    cap_blob_global.setUnnamedAddr(mlir::LLVM::UnnamedAddr::Global);

    // ── Capture path ─────────────────────────────────────────────────────────
    // Emit slots table: array of u32 pairs [blob_off, value_idx, ...].
    auto slots_name = "__writ_slots_" + std::to_string(lit_idx);
    size_t n_slots  = param_slots.size();
    size_t n_values = capture_exprs.size();

    {
        auto u32_type  = builder_.getIntegerType(32);
        auto slots_arr = mlir::LLVM::LLVMArrayType::get(u32_type, n_slots * 2);
        llvm::SmallVector<uint32_t> slot_vals;
        for (auto& [off, vidx] : param_slots) { slot_vals.push_back(off); slot_vals.push_back(vidx); }
        auto slots_attr = mlir::DenseIntElementsAttr::get(
            mlir::RankedTensorType::get({static_cast<int64_t>(n_slots * 2)}, u32_type),
            llvm::SmallVector<uint32_t>(slot_vals));
        builder_.create<mlir::LLVM::GlobalOp>(
            loc_, slots_arr, /*isConstant=*/true, mlir::LLVM::Linkage::Internal,
            slots_name, slots_attr);
    }

    builder_.restoreInsertionPoint(save_pt);

    // Check if any capture requires zone allocation (f64, string, *const u8).
    // Zone-alloc captures need the Writ to exist before coercion, so we
    // use the writ_template_ctr_new + writ_ctr_alloc_* + writ_template_patch path.
    auto is_zone_alloc_cap = [](TypeRef t) -> bool {
        if (!t) return false;
        using K = LogosType::Kind;
        K tk = TypeRef(t).kind();
        if (tk == K::F64 || tk == K::F32 || tk == K::FloatLit) return true;
        if (tk == K::Ptr) return true;  // *const u8 → C-string varchar
        if (slice_ref_pointee_of(t) && is_byte_elem(seq_elem_of(t))) return true; // str → varchar
        if (tk == K::Struct && is_stdlib_string_view(t)) return true;
        return false;
    };
    bool any_zone_alloc = false;
    for (auto ct : capture_types) {
        if (is_zone_alloc_cap(ct)) { any_zone_alloc = true; break; }
    }

    // Shared: build slots_ptr, tmpl_ptr, tmpl_size_val, n_slots_v, n_values_v.
    mlir::Value tmpl_ptr_v = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), global_name);
    mlir::Value tmpl_size_v = builder_.create<mlir::arith::ConstantIntOp>(
        loc_, static_cast<int64_t>(blob.size()), 64);
    mlir::Value slots_ptr_v = n_slots > 0
        ? builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), slots_name).getResult()
        : [&]() -> mlir::Value {
            mlir::Value z = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
            return builder_.create<mlir::LLVM::IntToPtrOp>(loc_, ptr_type(), z);
          }();
    mlir::Value n_slots_v  = builder_.create<mlir::arith::ConstantIntOp>(
        loc_, static_cast<int64_t>(n_slots), 64);
    mlir::Value n_values_v = builder_.create<mlir::arith::ConstantIntOp>(
        loc_, static_cast<int64_t>(n_values), 64);

    // Allocate resolved[] on stack: n_values × u64 (value-form WAny words).
    mlir::Value resolved_ptr = nullptr;
    auto u64_mlir = builder_.getIntegerType(64);
    if (n_values > 0) {
        auto arr_t = mlir::LLVM::LLVMArrayType::get(u64_mlir, n_values);
        resolved_ptr = create_entry_alloca(arr_t);
    } else {
        mlir::Value zero64 = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);
        resolved_ptr = builder_.create<mlir::LLVM::IntToPtrOp>(loc_, ptr_type(), zero64);
    }

    // ── Zone-alloc path (C5): one or more captures need varchar/f64 in the zone. ─
    if (any_zone_alloc) {
        constexpr std::string_view tmpl_pkg = writ_rt::kTmplPkg;
        auto new_fn    = find_pkg_func_(parent_mod, tmpl_pkg, writ_rt::kTemplateCtrNew);
        auto patch_fn  = find_pkg_func_(parent_mod, tmpl_pkg, writ_rt::kTemplateInstall);
        auto alloc_f64_fn = find_pkg_func_(parent_mod, tmpl_pkg, writ_rt::kAllocF64);
        auto alloc_str_fn = find_pkg_func_(parent_mod, tmpl_pkg, writ_rt::kAllocStr);
        auto alloc_cstr_fn = find_pkg_func_(parent_mod, tmpl_pkg, writ_rt::kAllocCstr);
        // C5-fix4: check all alloc helpers upfront — missing functions cause silent null AnyVal.
        if (!new_fn || !patch_fn || !alloc_f64_fn || !alloc_str_fn || !alloc_cstr_fn) {
            bug_printf("writ zone-alloc helpers not found — "
                         "add 'use logos.lang.writ.tmpl;' to your file");
            return nullptr;
        }

        // Count zone-alloc captures for capacity estimate (4096 per string, 16 per f64/f32).
        // C5-fix3: only count zone-alloc captures (skip scalar/AnyVal captures).
        // C5-fix2: include K::FloatLit in the f64 branch (16 bytes), not the string branch.
        int64_t extra_cap_bytes = 0;
        for (auto ct : capture_types) {
            using K = LogosType::Kind;
            if (!ct || !is_zone_alloc_cap(ct)) continue;
            K ctk = TypeRef(ct).kind();
            if (ctk == K::F64 || ctk == K::F32 || ctk == K::FloatLit)
                extra_cap_bytes += 16;
            else
                extra_cap_bytes += 4096;  // string: generous estimate
        }
        mlir::Value extra_cap_v = builder_.create<mlir::arith::ConstantIntOp>(
            loc_, extra_cap_bytes, 64);

        // Create the Rc<Writ> sized for template + captures (the template is
        // copied + patched later by writ_template_install, which keeps the
        // blob base local).
        auto new_call = builder_.create<mlir::func::CallOp>(
            loc_, new_fn,
            mlir::ValueRange{tmpl_size_v, extra_cap_v});
        if (new_call.getNumResults() == 0) return nullptr;
        mlir::Value ctr_val  = new_call.getResult(0);
        mlir::Type  ctr_type = new_fn.getFunctionType().getResult(0);

        // Alloca the Rc so we can pass &Rc<Writ> to the alloc helpers.
        mlir::Value ctr_alloca = create_entry_alloca(ctr_type);
        builder_.create<mlir::LLVM::StoreOp>(loc_, ctr_val, ctr_alloca);

        // For each unique capture: gen_expr, coerce, store in resolved[i].
        for (size_t i = 0; i < n_values; ++i) {
            mlir::Value cap_val = gen_expr(capture_exprs[i]);
            if (!cap_val) cap_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);

            TypeRef ct = capture_types[i];
            mlir::Value raw_u32 = nullptr;

            if (is_zone_alloc_cap(ct)) {
                using K = LogosType::Kind;
                K ctk = TypeRef(ct).kind();
                if ((ctk == K::F64 || ctk == K::F32 ||
                     ctk == K::FloatLit) && alloc_f64_fn) {
                    // Widen f32 → f64 if needed. FloatLit defaults to f64.
                    mlir::Value f64_val = cap_val;
                    if (ctk == K::F32) {
                        auto f64_type = builder_.getF64Type();
                        f64_val = builder_.create<mlir::arith::ExtFOp>(loc_, f64_type, cap_val);
                    }
                    // If FloatLit/F64 but value is f32-typed MLIR, widen.
                    if (f64_val && mlir::isa<mlir::Float32Type>(f64_val.getType())) {
                        auto f64_type = builder_.getF64Type();
                        f64_val = builder_.create<mlir::arith::ExtFOp>(loc_, f64_type, f64_val);
                    }
                    auto r = builder_.create<mlir::func::CallOp>(
                        loc_, alloc_f64_fn, mlir::ValueRange{ctr_alloca, f64_val});
                    raw_u32 = r.getNumResults() > 0 ? r.getResult(0) : nullptr;
                } else if (ctk == K::Ptr && alloc_cstr_fn) {
                    // *const u8 — treat as null-terminated C-string.
                    auto r = builder_.create<mlir::func::CallOp>(
                        loc_, alloc_cstr_fn, mlir::ValueRange{ctr_alloca, cap_val});
                    raw_u32 = r.getNumResults() > 0 ? r.getResult(0) : nullptr;
                } else if (slice_ref_pointee_of(ct) && is_byte_elem(seq_elem_of(ct)) && alloc_str_fn) {
                    // str (&[u8]) fat pointer — load ptr+len fields from the alloca.
                    auto stype = slice_llvm_type();
                    llvm::SmallVector<mlir::LLVM::GEPArg> pi{int32_t(0), int32_t(0)};
                    auto pp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, cap_val, pi);
                    mlir::Value sv_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), pp);
                    llvm::SmallVector<mlir::LLVM::GEPArg> li{int32_t(0), int32_t(1)};
                    auto lp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), stype, cap_val, li);
                    mlir::Value sv_len = builder_.create<mlir::LLVM::LoadOp>(
                        loc_, builder_.getI64Type(), lp);
                    auto r = builder_.create<mlir::func::CallOp>(
                        loc_, alloc_str_fn, mlir::ValueRange{ctr_alloca, sv_ptr, sv_len});
                    raw_u32 = r.getNumResults() > 0 ? r.getResult(0) : nullptr;
                } else if (ctk == K::Struct && is_stdlib_string_view(ct)
                           && alloc_str_fn) {
                    // StringView { ptr, len }: LOAD ptr (field 0) and len
                    // (field 1) THROUGH the capture pointer — the same idiom as
                    // the slice arm 12 lines up, and for the same reason.
                    //
                    // ⚠ THIS ARM USED `ExtractValueOp` ON `cap_val`, WHICH IS A
                    // POINTER. #104: `ExtractValue` takes an aggregate VALUE, so
                    // the op failed the LLVM dialect verifier and logosc died in
                    // the verifier's own diagnostic printer —
                    // `mlir::LLVM::ExtractValueOp::verifyInvariantsImpl` ->
                    // `emitOpError` -> `printFunctionalType`, core dumped, rc
                    // 139, on a 15-line program that captures a genuine
                    // `StringView` into an `@{}` literal. The neighbouring slice
                    // arm GEPs the SAME `cap_val` as a pointer, so the two arms
                    // disagreed about what a memory-represented capture is, and
                    // only one of them was ever executed by a test.
                    //
                    // ⚠ AND NOTHING IN THE CORPUS REACHES THIS ARM. #99 cited it
                    // as the live capability that argued against deleting
                    // `is_string_view`, and never compiled a program that
                    // reaches it — so the capability it was defending had never
                    // worked. That is why this fix ships with a fixture.
                    auto sv_t = find_struct_it(ct) != struct_types_.end()
                              ? find_struct_it(ct)->second.llvm_type
                              : mlir::Type{};
                    if (!sv_t) {
                        bug_printf("StringView capture: no registered layout for "
                                   "'%s' — the ptr/len load has no type to walk",
                                   std::string(type_str(ct)).c_str());
                        return nullptr;
                    }
                    llvm::SmallVector<mlir::LLVM::GEPArg> svpi{int32_t(0), int32_t(0)};
                    auto svpp = builder_.create<mlir::LLVM::GEPOp>(
                        loc_, ptr_type(), sv_t, cap_val, svpi);
                    mlir::Value sv_ptr = builder_.create<mlir::LLVM::LoadOp>(
                        loc_, ptr_type(), svpp);
                    llvm::SmallVector<mlir::LLVM::GEPArg> svli{int32_t(0), int32_t(1)};
                    auto svlp = builder_.create<mlir::LLVM::GEPOp>(
                        loc_, ptr_type(), sv_t, cap_val, svli);
                    mlir::Value sv_len = builder_.create<mlir::LLVM::LoadOp>(
                        loc_, builder_.getI64Type(), svlp);
                    auto r = builder_.create<mlir::func::CallOp>(
                        loc_, alloc_str_fn, mlir::ValueRange{ctr_alloca, sv_ptr, sv_len});
                    raw_u32 = r.getNumResults() > 0 ? r.getResult(0) : nullptr;
                }
            } else {
                raw_u32 = coerce_to_wany_raw(cap_val, ct);
            }

            if (!raw_u32) raw_u32 = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);

            // Store to resolved[i].
            llvm::SmallVector<mlir::Value> gep_idx{
                builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64),
                builder_.create<mlir::arith::ConstantIntOp>(loc_, static_cast<int64_t>(i), 64)};
            auto arr_t = mlir::LLVM::LLVMArrayType::get(u64_mlir, n_values);
            auto slot_ptr = builder_.create<mlir::LLVM::GEPOp>(
                loc_, ptr_type(), arr_t, resolved_ptr, gep_idx);
            builder_.create<mlir::LLVM::StoreOp>(loc_, raw_u32, slot_ptr);
        }

        // Copy the template into the zone, patch PARAM slots, set the root.
        builder_.create<mlir::func::CallOp>(
            loc_, patch_fn,
            mlir::ValueRange{ctr_alloca, tmpl_ptr_v, tmpl_size_v,
                             slots_ptr_v, n_slots_v, resolved_ptr, n_values_v});

        // Return the Rc<Writ> by value (load from alloca).
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ctr_type, ctr_alloca);
    }

    // ── Scalar-only path (C4): all captures are inline WAny Pods (no zone alloc). ──
    for (size_t i = 0; i < n_values; ++i) {
        mlir::Value cap_val = gen_expr(capture_exprs[i]);
        if (!cap_val) cap_val = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);

        mlir::Value raw_u32 = coerce_to_wany_raw(cap_val, capture_types[i]);
        if (!raw_u32) raw_u32 = builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64);

        llvm::SmallVector<mlir::Value> gep_idx{
            builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 64),
            builder_.create<mlir::arith::ConstantIntOp>(loc_, static_cast<int64_t>(i), 64)};
        auto arr_t = mlir::LLVM::LLVMArrayType::get(u64_mlir, n_values);
        auto slot_ptr = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), arr_t, resolved_ptr, gep_idx);
        builder_.create<mlir::LLVM::StoreOp>(loc_, raw_u32, slot_ptr);
    }

    auto build_fn = find_pkg_func_(parent_mod, writ_rt::kTmplPkg, writ_rt::kBuildFromTemplate);
    if (!build_fn) {
        bug_printf("writ_build_from_template not found — "
                     "add 'use logos.lang.writ.tmpl;' to your file");
        return nullptr;
    }
    llvm::SmallVector<mlir::Value> build_args{
        tmpl_ptr_v, tmpl_size_v, slots_ptr_v, n_slots_v, resolved_ptr, n_values_v};
    auto build_call = builder_.create<mlir::func::CallOp>(loc_, build_fn, mlir::ValueRange(build_args));
    if (build_call.getNumResults() == 0) return nullptr;
    return build_call.getResult(0);
}

// ADR 0060 R6 S1: each type document (schema 107) reachable in a literal's image, compacted alone into an
// image of its own. The copy's `pre` hook sees every object once; nothing is substituted.
AnyVal MLIRGenImpl::type_doc_(TypeRef t, logos::writ::Writ& doc, std::unordered_map<const void*, uint32_t>& memo) {
    return build_type_doc(t, doc, memo, [&](TypeRef x) { return pointee_meta_(x) != logos::compiler::layout::Meta::Thin; },
                          [&](TypeRef x) { return layout_of(x); }, [&](TypeRef x) { return struct_instance_(x); },
                          [&](TypeRef x) { rtti_fields_.push_back(x); }, pool_impl());
}

void MLIRGenImpl::rtti_collect_(std::string_view blob) {
    namespace w = logos::writ;
    if (!rtti_) { rtti_fields_.clear(); return; }   // R9: `-C rtti=off` registers nothing
    if (blob.empty()) return;
    auto src = w::WritCtr::from_bytes(blob.data(), blob.size());
    if (!src) return;
    std::vector<const uint8_t*> docs;
    auto pre = +[](void* ctx, const uint8_t* obj, w::DeepCopyState&) -> void* {
        if (w::TypeTag::read_before(obj).type_code() == w::type_hash::TinyObjectMap &&
            reinterpret_cast<const w::TinyObjectMap*>(obj)->schema_type_code() == w::type_hash::Type)
            static_cast<std::vector<const uint8_t*>*>(ctx)->push_back(obj);
        return nullptr;
    };
    if (!w::compactify(*src, pre, &docs)) return;
    for (const uint8_t* d : docs) {
        auto one = w::compactify_root(ptr_anyval(d));
        if (!one) continue;
        std::string bytes(reinterpret_cast<const char*>(one->blob_data()), one->blob_size());
        if (rtti_docs_.count(bytes)) continue;
        const uint64_t h = type_hash_64bit(type_hash_23(bytes));
        rtti_docs_.emplace(std::move(bytes), std::format("__logos_tydoc__{:016x}", h));
    }
    // R6 S3: each field type the documents name, a document of its own (a field refers to it by uid).
    while (!rtti_fields_.empty()) {
        const TypeRef ft = rtti_fields_.back();
        rtti_fields_.pop_back();
        if (!rtti_seen_.insert(ft.addr()).second) continue;
        auto fd = w::make_doc_single_chunk().get();
        std::unordered_map<const void*, uint32_t> memo;
        WritAccess::set_root_offset(fd, type_doc_(ft, fd, memo));
        auto packed = w::compactify(fd).get();
        auto& ar = WritAccess::arena(packed);
        rtti_collect_(std::string_view(reinterpret_cast<const char*>(ar.head().data()), ar.total_used()));
    }
}
// One WeakODR image per document, `[8-byte LE size][image]` as a literal's; its address in the section
// `logos_tydocs`, which the run-time library (logos.lang.rtti, rt/rtti.c) walks between __start_/__stop_.
// A document two units both hold is one symbol after linking; its section entries may repeat (rtti dedups).
void MLIRGenImpl::emit_rtti_registry_(mlir::ModuleOp mod) {
    if (rtti_docs_.empty()) return;
    mlir::OpBuilder::InsertionGuard guard(builder_);
    auto i8 = builder_.getIntegerType(8);
    for (auto& [bytes, sym] : rtti_docs_) {
        builder_.setInsertionPointToEnd(mod.getBody());
        if (!mod.lookupSymbol(sym)) {
            std::string prefixed(8, '\0');
            for (int k = 0; k < 8; ++k) prefixed[k] = char((uint64_t(bytes.size()) >> (k * 8)) & 0xFF);
            prefixed += bytes;
            builder_.create<mlir::LLVM::GlobalOp>(
                loc_, mlir::LLVM::LLVMArrayType::get(i8, prefixed.size()), /*isConstant=*/true,
                mlir::LLVM::Linkage::WeakODR, sym, builder_.getStringAttr(llvm::StringRef(prefixed.data(), prefixed.size())),
                /*alignment=*/8);
        }
        const std::string ent = sym + "__ent";
        if (mod.lookupSymbol(ent)) continue;
        auto g = builder_.create<mlir::LLVM::GlobalOp>(loc_, ptr_type(), /*isConstant=*/true,
                                                       mlir::LLVM::Linkage::WeakODR, ent, mlir::Attribute{}, /*alignment=*/8);
        g.setSection("logos_tydocs");
        auto* blk = builder_.createBlock(&g.getInitializerRegion());
        builder_.setInsertionPointToStart(blk);
        mlir::Value a = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), sym);
        builder_.create<mlir::LLVM::ReturnOp>(loc_, mlir::ValueRange{a});
    }
}

} // namespace logos::compiler
