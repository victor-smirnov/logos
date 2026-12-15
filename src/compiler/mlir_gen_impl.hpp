// Logos project — https://github.com/victor-smirnov/logos
//
// mlir_gen_impl.hpp — MLIRGenImpl class definition shared across all mlir_gen_*.cpp TUs.
//
// Each mlir_gen_*.cpp includes this header and defines a subset of MLIRGenImpl methods.
// The class itself is declared here but NOT defined (no method bodies here).

#pragma once

#include <source_location>
#include "mlir_gen.hpp"

#include <logos/compiler/lir.hpp>
#include <logos/compiler/lir_mirror.hpp>
#include <logos/compiler/lir_view.hpp>
#include <logos/compiler/sema.hpp>
#include <logos/compiler/probe.hpp>
#include "layout_law.hpp"
#include "line_reader.hpp"
#include "mangled_name.hpp"

#include <cstdlib>
#include <format>
#include <string>
#include <vector>

#include <mlir/IR/Builders.h>
#include <mlir/IR/BuiltinOps.h>
#include <mlir/IR/BuiltinTypes.h>
#include <mlir/IR/MLIRContext.h>
#include <mlir/IR/Verifier.h>
#include <mlir/Dialect/Func/IR/FuncOps.h>
#include <mlir/Dialect/Arith/IR/Arith.h>
#include <mlir/Dialect/SCF/IR/SCF.h>
#include <mlir/Dialect/ControlFlow/IR/ControlFlowOps.h>
#include <mlir/Dialect/LLVMIR/LLVMDialect.h>
#include <mlir/Dialect/LLVMIR/LLVMAttrs.h>   // DWARF debug-info attributes

#include <unordered_map>
#include <unordered_set>
#include <map>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdarg>
#include <variant>

namespace logos::compiler {

using namespace lir;

// ---------------------------------------------------------------------------
// THE MLIR-TYPE LAYOUT ENGINE — the backend's rule, over LLVM-dialect types
// ---------------------------------------------------------------------------
//
// `mlir::DataLayout` MUST NOT be used to size a value. Even with the target's
// `dlti.dl_spec` attached (`attach_target_data_layout`), MLIR's LLVMStructType
// layout accumulates each member at its STORE size — `getTypeSize(i56)` = 7 —
// while `llvm::StructLayout`, which is what the emitted GEPs and the object
// actually use, accumulates ALLOC sizes (8). For `{i56, i8, i64}` MLIR answers
// 16 and LLVM answers 24 with `id` at offset 16, so an array-literal element
// memcpy sized from MLIR copied 16 bytes and every `id` past the first was
// whatever the neighbouring row happened to leave there. `8ba3c764` moved three
// engines onto one answer and stamped the layout spec on the module; this is
// the fourth reader, and no `dl_spec` can fix it because the divergence is in
// the STRUCT ACCUMULATION RULE, not in the leaf alignments.
//
// So the walk is written here, once, and every reader of an MLIR type's size /
// alignment / field offset goes through it. Leaf integers delegate to
// `LogosType::int_layout`, the same function `LogosType::scalar_layout` uses,
// so the TypeRef engine (`layout_of`) and this one cannot disagree at a leaf.
// That they do not disagree at an AGGREGATE either — and that both equal
// `llvm::DataLayout`'s own answer — is asserted by `verify_layout_engines()`,
// which runs on every compile.

inline uint64_t layout_align_up(uint64_t v, uint64_t a) {
    return a ? (v + a - 1) / a * a : v;
}

inline uint64_t mlir_abi_align(mlir::Type t) {
    if (auto it = mlir::dyn_cast<mlir::IntegerType>(t))
        return LogosType::int_layout(it.getWidth()).align;
    if (mlir::isa<mlir::Float32Type>(t)) return 4;
    if (mlir::isa<mlir::Float64Type>(t)) return 8;
    if (mlir::isa<mlir::LLVM::LLVMPointerType>(t)) return 8;
    if (auto st = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(t)) {
        if (st.isPacked()) return 1;
        uint64_t m = 1;
        for (auto e : st.getBody()) m = std::max(m, mlir_abi_align(e));
        return m;
    }
    if (auto at = mlir::dyn_cast<mlir::LLVM::LLVMArrayType>(t))
        return mlir_abi_align(at.getElementType());
    return 1;
}

// ALLOC size — the stride the backend steps between two adjacent values of this
// type. Never the store size: `i56` occupies 8 bytes even though it writes 7.
inline uint64_t mlir_abi_size(mlir::Type t) {
    if (auto it = mlir::dyn_cast<mlir::IntegerType>(t))
        return LogosType::int_layout(it.getWidth()).size;
    if (mlir::isa<mlir::Float32Type>(t)) return 4;
    if (mlir::isa<mlir::Float64Type>(t)) return 8;
    if (mlir::isa<mlir::LLVM::LLVMPointerType>(t)) return 8;
    if (auto st = mlir::dyn_cast<mlir::LLVM::LLVMStructType>(t)) {
        bool packed = st.isPacked();
        uint64_t off = 0, maxa = 1;
        for (auto e : st.getBody()) {
            uint64_t a = packed ? 1 : mlir_abi_align(e);
            maxa = std::max(maxa, a);
            off = layout_align_up(off, a) + mlir_abi_size(e);
        }
        return layout_align_up(off, maxa);
    }
    if (auto at = mlir::dyn_cast<mlir::LLVM::LLVMArrayType>(t))
        return at.getNumElements() * mlir_abi_size(at.getElementType());
    return 1;
}

// Byte offset of member `idx` — the same accumulation, stopped early. This is
// what a `getelementptr %S, ptr, i32 0, i32 idx` resolves to.
inline uint64_t mlir_field_offset(mlir::LLVM::LLVMStructType st, unsigned idx) {
    bool packed = st.isPacked();
    uint64_t off = 0;
    auto body = st.getBody();
    for (unsigned i = 0; i < idx && i < body.size(); ++i) {
        off = layout_align_up(off, packed ? 1 : mlir_abi_align(body[i]))
              + mlir_abi_size(body[i]);
    }
    return layout_align_up(off, (packed || idx >= body.size())
                                    ? 1 : mlir_abi_align(body[idx]));
}

// ---------------------------------------------------------------------------
// Struct type registry (MLIR-level)
// ---------------------------------------------------------------------------

struct FieldInfo {
    std::string name;
    mlir::Type  type;
    uint32_t    index;
    std::string struct_name;   // non-empty if field is struct, *struct, &struct, &mut struct.
    std::string trait_name;    // non-empty if field is &dyn Trait / *const dyn Trait / *mut dyn Trait;
                               // signals struct-lit init to fat-pointer-coerce (B-dyn-field).
    bool        is_pointer = false;  // true for *T / &T / &mut T fields. The struct_name
                                     // is still populated (so chain-field access via the
                                     // pointer can resolve), but auto-Drop must skip these
                                     // — they don't own the pointee.
    std::string trait_pkg;     // #438: the `trait_name` trait's package — the identity half
                               // of the vtable key. Last so the 6-field aggregate inits of
                               // the non-dyn field kinds stay as they are.
};

struct StructInfo {
    std::string                  name;
    mlir::LLVM::LLVMStructType   llvm_type;
    std::vector<FieldInfo>       fields;
};

// Tagged enum registry: { i32 discriminant, <payload blob of payload_align> }.
// The payload blob carries the widest variant's alignment so an i64 / ptr /
// align-8 struct payload lands on an aligned offset (LLVM places the blob after
// the disc with the needed padding); the enum's own alignment = max(4, align).
struct TaggedEnumInfo {
    std::string                         name;
    mlir::LLVM::LLVMStructType          llvm_type;
    uint64_t                            payload_bytes = 0;
    uint64_t                            payload_align = 1;  // max align over variants
    // Rust's primitive representation (layout_law `primitive_repr`): a declared
    // integer discriminant. Each variant is the struct `{ tag, fields... }` laid
    // out from the enum's own address, so the payload pointer IS that address
    // and a variant's payload struct carries the tag as field 0
    // (`VariantPayload::field_base` = 1). `tag_type` is the discriminant's
    // storage type, i32 on the tagged rule; the value read and written is i32.
    bool                                prefixed = false;
    uint64_t                            prefixed_bytes = 0;
    uint64_t                            prefixed_align = 1;
    mlir::Type                          tag_type;
    bool                                tag_signed = true;
    // Per-variant payload LLVM types (for bitcasting the payload area)
    struct VariantPayload {
        int64_t disc;
        std::vector<mlir::Type>        field_types;   // empty = no payload
        std::vector<TypeRef>  logos_types;   // parallel: original LogosType per field
        mlir::Type                     prefix;        // the tag, when `prefixed`
        int32_t                        field_base = 0; // index of field 0 in the struct
        // Payload POSITION -> field index. A `()` payload is zero-size and has
        // no field (-1), so after one the positions and the fields part ways
        // (`V(i32, (), i64)`: fields 0 and 1 hold positions 0 and 2).
        std::vector<int>               field_of_payload;
        int field_at(size_t pos) const {
            return pos < field_of_payload.size() ? field_of_payload[pos] : int(pos);
        }
    };
    std::vector<VariantPayload> variants;

    // F3 (ref-repr-design §8): `#[zoned2]` on the enum. The Ref (low-bit-0)
    // arm of this niche enum is stored SELF-RELATIVE at-rest and absolute as a
    // value — the storage/compute split, bridged by zoned_enum_materialize /
    // zoned_enum_lower (the generalized wa_materialize/wa_lower). Only
    // meaningful together with a LowBit niche.
    bool zoned = false;

    // Phase 3.5 niche optimization. When `packed`, the enum has NO separate
    // discriminant: it is laid out as just its payload (`llvm_type` is the
    // niche field), and the discriminant is encoded in an invalid bit-pattern
    // of that field. MVP = the null-pointer niche for an `Option`-shape enum
    // (2 variants: one fieldless = `none_disc`, one single non-null pointer
    // field = `some_disc`); the niche value is null (0) at offset 0, so
    // sizeof(Option<&T>) == sizeof(&T) == 8, matching Rust.
    struct Niche {
        // NullPtr: Option<&T>-shape — null encodes `none_disc`, the non-null ptr
        //          encodes `some_disc`. Stored as just the pointer (8B).
        // LowBit:  WAny-shape — two data arms disambiguated by the payload word's
        //          LOW BIT. The `ptr_disc` arm holds a pointer to an align≥2 pointee
        //          (so its low bit is always 0) stored RAW; the `val_disc` arm holds
        //          a ≤63-bit integer stored as `(value << 1) | 1` (low bit 1). Read:
        //          low bit 0 → ptr arm (word as ptr), low bit 1 → val arm (word >> 1).
        enum Kind { NoNiche, NullPtr, LowBit };
        Kind    kind      = NoNiche;
        bool    packed    = false;       // kind != NoNiche (enum is just its payload word)
        int64_t none_disc = 0;           // NullPtr: the null variant
        int64_t some_disc = 0;           // NullPtr: the pointer variant
        uint32_t null_off = 0;           // NullPtr: the null word's offset (8: a raw `dyn`'s vtable; a `&` field's)
        int64_t ptr_disc  = 0;           // LowBit: the low-bit-0 pointer arm
        int64_t val_disc  = 0;           // LowBit: the low-bit-1 value arm
        uint32_t val_bits = 0;           // LowBit: value arm's bit width (for read sign/zero-extend)
        bool     val_signed = false;     // LowBit: value arm signedness
        // LowBit RAW mode (`#[zoned2]` + a 64-bit val arm, e.g. WAny's Pod(u64)):
        // the val arm word is stored/read VERBATIM — no `(v<<1)|1` shift — because
        // the producer already bakes the low-bit-1 tag into it. Pod = the raw word,
        // Ref = low-bit-0 pointer. The disc is still the low bit.
        bool     val_raw  = false;
    };
    Niche niche;
};

// ---------------------------------------------------------------------------
// MLIRGenImpl
// ---------------------------------------------------------------------------

class MLIRGenImpl {
public:
    explicit MLIRGenImpl(mlir::MLIRContext& ctx)
        : builder_(&ctx)
        , loc_(builder_.getUnknownLoc())
    {}

    mlir::OwningOpRef<mlir::ModuleOp> generate(const LProgram& prog);

    // ── R2: the self-diagnosed-malfunction channel ───────────────────────
    // A message the compiler emits ABOUT ITSELF ("compiler bug", "unknown",
    // "unhandled", "DROPPED", "should have been expanded by") must make the
    // compile FAIL. mlir-gen had no diagnostic channel at all: it printed to
    // stderr, dropped the statement, wrote the object file and returned 0 —
    // so a test could "pass" while a WRITE had silently vanished.
    //
    // Enforced ONCE, at the single exit of generate(); never at the call
    // site. The three shapes exist only so a call site keeps its return type
    // — they are the SAME sink.
    size_t bug_count() const noexcept { return bugs_; }

    // -g: enable DWARF debug-info emission. Set before generate().
    void set_debug_info(bool v) { debug_info_ = v; }
    // Emit runtime overflow checks (trap) on integer +/-/*. Default ON
    // (Logos's safety-first stance). When OFF (`-C overflow-checks=off`), `+`/
    // `-`/`*` lower to plain wrapping arith — vectorizable, branchless, matching
    // rustc release-mode arithmetic. Explicit wrapping_add/sub/mul are
    // unaffected (always unchecked). Set before generate().
    void set_overflow_checks(bool v) { overflow_checks_ = v; }
    void set_rtti(bool v) { rtti_ = v; }
    // Resolved backend target CPU has BMI2 → pdep_u64/pext_u64 lower to the
    // inline hardware intrinsic instead of the rt cpuid-dispatch fallback.
    void set_target_bmi2(bool v) { target_has_bmi2_ = v; }
    // Resolved backend target CPU name — feeds the module's data-layout spec
    // (attach_target_data_layout). Before generate().
    void set_target_cpu(std::string_view s) { target_cpu_.assign(s); }
    // Primary input source path (DWARF CU file + per-fn fallback). Before generate().
    void set_main_source(std::string_view s) { main_source_.assign(s); }
    void set_shard(int idx, int cnt) { shard_index_ = idx; shard_count_ = cnt; }
    // #61: this gen is one METAPROG FIXPOINT ROUND's JIT gen, not the final
    // object gen. In such a round the program is a SNAPSHOT taken before the
    // metaprog has finished emitting items, so a user struct whose field type
    // is still an unresolved projection (`<typeof(C) as CtrLeafFamily>::…`
    // before the container item's handler has produced `<C>Cfg`) is NOT a
    // malformed program — it is a type that does not exist YET. Registering it
    // is skipped for THIS round only; a metaprog function that actually
    // references the struct still fails loud through the normal
    // unknown-struct path, and the FINAL gen (flag false) refuses exactly as
    // before. See mlir_gen.cpp pass0.
    void set_metaprog_round(bool v) { metaprog_round_ = v; }
    void set_body_roots(const std::vector<std::string>* r) { body_roots_ = r; }

    // #120 — A TRAP STUB IN THE FINAL ROUND IS A MALFUNCTION, NOT A NOTE.
    // `poisoned_fns` demotes a function to `ud2` when mono could not
    // instantiate something it needed. Inside a metaprog round that is
    // EXPECTED and harmless: the round is superseded and its object is
    // thrown away — `mono_scan.cpp`'s own message says "expected only before a
    // metaprog emission round". Surviving into the FINAL emission it is
    // neither: the object is written, `logosc` exits 0, and the program dies
    // with SIGILL the moment it reaches the stub.
    //
    // MEASURED (#120): `a.and::<i64>(b)` binds the method-level tparam to the
    // wrong slot, `main` itself is demoted, `logosc: wrote …`, rc 0, and the
    // linked binary dies rc 132 with ZERO destructor calls. Every pass fixture
    // asserts an exit code, so a compile that replaces `main` with a trap and
    // exits 0 is invisible to the corpus BY CONSTRUCTION — the same reasoning
    // that made the `mlir_gen:` channel fatal in #103, one layer up.
    //
    // Routed through the SAME sink, so it is counted, `internal:`-marked and
    // enforced by the existing exit-code machinery rather than a second
    // mechanism that could disagree with it.
    void trap_demotion_check(const std::string& link) {
        if (metaprog_round_) return;
        bug_printf("function '%s' was demoted to a trap stub in the FINAL "
                   "emission round — mono could not instantiate something it "
                   "needs, so this symbol is `ud2` and any call to it dies "
                   "with SIGILL",
                   link.c_str());
    }

private:
    mlir::OpBuilder builder_;
    mlir::Location  loc_;
    std::string     target_cpu_;

    // Stamp the module with the BACKEND's data layout (dlti.dl_spec +
    // llvm.data_layout) so `mlir::DataLayout` and ISel are the same oracle.
    void attach_target_data_layout(mlir::ModuleOp mod);

public:
    // `lo <= scrut && scrut <= hi` for an integer range PATTERN — the ONE
    // emitter behind every site that compiles one (`match`, `if let`,
    // `let … else`, `while let`, at-bindings, or-alternatives, nested
    // `pat_test`). The comparison predicate is a property of the SCRUTINEE'S
    // TYPE and is read from `is_unsigned_repr_kind` here, once.
    //
    // Why it is a function and not a two-line idiom: it WAS the idiom, spelled
    // out at seven sites. `let 100u8..=200u8 = x else {…}` hardcoded `sge`/`sle`
    // and took the else branch for x = 150u8, while `match` on the identical
    // pattern was right; `pat_test` re-derived "is this unsigned" from its own
    // list of kind constants and left out u24, u56 and u128. A site that cannot
    // spell the predicate cannot spell it wrong.
    // The bound is 128 bits WIDE, not 64: it is as wide as the widest scrutinee
    // the language has. A 64-bit parameter truncated every i128/u128 bound.
    mlir::Value emit_range_test(mlir::Value scrut, TypeRef scrut_ty,
                                __int128 lo, __int128 hi);
private:

    // ── DWARF debug info (-g) ─────────────────────────────────────────────
    // Path: per-stmt FileLineColLoc fused with the current fn's DISubprogram →
    // translateModuleToLLVMIR emits DWARF. Locations are only debug-fused while
    // emitting a TOP-LEVEL function body; nested compiler-generated functions
    // (closures, drop glue, ctors) suspend the scope via DebugScopeSuspend so a
    // single DISubprogram never leaks onto two LLVM functions.
    bool                              debug_info_ = false;
    // Silent-drop accounting for the method-call lowering. The give-up path in
    // gen_expr_kind(EMethodCallView) (callee FuncOp missing) is deliberately
    // quiet, because DEAD generic instantiations legitimately reference
    // FuncOps mono never synthesized. But the same silence also swallows LIVE
    // calls whose instantiation mono simply missed — that is how the whole
    // payload write of logos.mem.pkd.pdtbuf's variable-length rows vanished
    // with a clean build. The counter lets the STATEMENT level tell the two
    // apart: a miss that coincides with a statement lowering to nothing is a
    // dropped effect, not a dead instantiation.
    size_t                            method_lower_misses_ = 0;
    std::string                       last_method_miss_;
    bool                              overflow_checks_ = true;  // trap on int +/-/* overflow (off = wrapping)
    bool                              rtti_ = true;   // ADR 0060 R9: off = no registry entries, no vtable documents
    bool                              target_has_bmi2_ = false; // target cpu has BMI2 (pdep/pext inline)
    std::string                       main_source_;      // primary input path (CU file + fallback)
    int                               shard_index_ = -1;  // <0 = emit every body
    int                               shard_count_ = 1;
    bool                              metaprog_round_ = false;  // #61
    const std::vector<std::string>*   body_roots_ = nullptr;    // null = emit every body
    mlir::LLVM::DICompileUnitAttr     di_cu_;            // one per module (lazy)
    mlir::LLVM::DISubprogramAttr      di_subprogram_;    // current fn (null outside a body)
    mlir::LLVM::DIFileAttr            di_file_;          // current fn's file
    uint32_t                          di_scope_line_ = 0;// current fn's decl/scope line
    std::unordered_map<std::string, mlir::LLVM::DIFileAttr> di_files_;  // path → DIFile cache

    // DIFile for `path` (split dir/name), cached.
    mlir::LLVM::DIFileAttr di_file_for(std::string_view path);
    // The single module compile unit, created on first use against `file`.
    mlir::LLVM::DICompileUnitAttr ensure_di_cu(mlir::LLVM::DIFileAttr file);
    // Build (and install in di_subprogram_/di_file_) the DISubprogram for `fn`,
    // attach it to `func`'s location so the translator sets its subprogram.
    // No-op unless debug_info_. Returns false on nothing-to-do.
    void begin_fn_debug(mlir::func::FuncOp func, lir_view::FunctionView fn);
    // Clear current-fn debug scope (loc_ → unknown, di_subprogram_ → null).
    void end_fn_debug();
    // Fused (FileLineColLoc, di_subprogram_) location for `line`; falls back to
    // the scope line for line==0. Returns unknown loc when debug is inactive.
    mlir::Location dbg_loc(uint32_t line);

    // ── DI type builder (Stage 2) ─────────────────────────────────────────
    // LogosType → DWARF DITypeAttr. Scalars→DIBasicType, ptr/ref→DIDerivedType
    // (pointer), struct/tuple→DICompositeType with members+offsets; aggregates
    // not yet modelled get an opaque sized composite. Cached by TypeRef offset;
    // di_struct_inprogress_ guards self-referential structs (via pointer fields).
    std::unordered_map<const uint8_t*, mlir::LLVM::DITypeAttr> di_type_cache_;   // by type identity (address)
    std::unordered_set<std::string> di_struct_inprogress_;
    std::unordered_map<std::string, lir_view::FunctionView> di_closure_body_;   // ADR 0053 D9: by type_symbol_code
    mlir::LLVM::DITypeAttr di_type(TypeRef t);
    mlir::LLVM::DITypeAttr di_struct_type(TypeRef t);
    mlir::LLVM::DITypeAttr di_leaf_from_mlir(mlir::Type t);
    // Build the DISubroutineType (ret + param DI types) for a function.
    mlir::LLVM::DISubroutineTypeAttr di_subroutine_type(lir_view::FunctionView fn);
    mlir::LLVM::DIScopeAttr di_closure_scope_(TypeRef closure_t, std::string_view what, std::string& name);
    void di_closure_body_of_(TypeRef closure_t);

    // Enum pretty-print metadata: MLIR 20 can't express DWARF variant parts, so
    // per-enum-instance layout (disc / variant names / payload types / niche) is
    // collected here (keyed by the DWARF type name = type_str) as JSON and
    // emitted as the `__logos_debug_meta` global, which the gdb printer reads.
    std::map<std::string, std::string> di_enum_meta_;
    void collect_enum_meta(TypeRef t);
    void emit_debug_metadata(mlir::ModuleOp mod);

    // RAII: suspend the active debug scope while emitting a nested compiler-
    // generated function (its FuncOp + body must NOT inherit the caller's
    // DISubprogram). Restores on scope exit.
    struct DebugScopeSuspend {
        MLIRGenImpl* self;
        mlir::LLVM::DISubprogramAttr saved_sp;
        mlir::Location               saved_loc;
        explicit DebugScopeSuspend(MLIRGenImpl* s)
            : self(s), saved_sp(s->di_subprogram_), saved_loc(s->loc_) {
            self->di_subprogram_ = {};
            self->loc_ = self->builder_.getUnknownLoc();
        }
        ~DebugScopeSuspend() {
            self->di_subprogram_ = saved_sp;
            self->loc_ = saved_loc;
        }
    };

    // ADR 0053 N17: a closure body is its own subprogram, `{closure#N}` in its parent's scope, with its
    // parameters and a line table; the suspended (caller-less) state is restored at the end.
    struct ClosureDebugScope {
        MLIRGenImpl& g;
        uint32_t saved_line;
        ClosureDebugScope(MLIRGenImpl& s, mlir::LLVM::LLVMFuncOp fn, TypeRef closure_t, lir_view::FunctionView cfn,
                          mlir::Block* entry, const std::vector<int>& arg_of_param,
                          const std::vector<std::pair<std::string, TypeRef>>& params)
            : g(s), saved_line(s.di_scope_line_) {
            if (!g.debug_info_ || !g.di_file_) return;
            auto* ctx = g.builder_.getContext();
            std::string nm;
            auto scope = g.di_closure_scope_(closure_t, "closure", nm);
            uint32_t line = 0;
            if (cfn.body()) cfn.body().each_stmt([&](lir_view::StmtRef st) { if (!line) line = st.line(); });
            if (!line) line = saved_line ? saved_line : 1;
            auto sp = mlir::LLVM::DISubprogramAttr::get(ctx, mlir::DistinctAttr{}, false,
                mlir::DistinctAttr::create(mlir::UnitAttr::get(ctx)), g.ensure_di_cu(g.di_file_), scope,
                mlir::StringAttr::get(ctx, nm), mlir::StringAttr{}, g.di_file_, line, line,
                mlir::LLVM::DISubprogramFlags::Definition, g.di_subroutine_type(cfn),
                llvm::ArrayRef<mlir::LLVM::DINodeAttr>{}, llvm::ArrayRef<mlir::LLVM::DINodeAttr>{});
            fn->setLoc(mlir::FusedLoc::get(ctx, {mlir::Location(mlir::FileLineColLoc::get(ctx, g.di_file_.getName(), line, 0))}, sp));
            g.di_subprogram_ = sp;
            g.di_scope_line_ = line;
            g.loc_ = g.dbg_loc(line);
            for (size_t i = 0; i < params.size() && i < arg_of_param.size(); ++i)
                if (int ai = arg_of_param[i]; ai >= 0 && unsigned(ai) < entry->getNumArguments())
                    g.emit_param_dbg_declare(params[i].first, params[i].second, entry->getArgument(unsigned(ai)),
                                             unsigned(i) + 1, line);
        }
        ~ClosureDebugScope() {
            g.di_subprogram_ = {};
            g.di_scope_line_ = saved_line;
            g.loc_ = g.builder_.getUnknownLoc();
        }
    };

    // Set in generate(); used by view-ref helpers below to resolve LExpr*/LStmt*/Pattern*
    // back to mirror offsets so callers can read fields through lir_view types.
    const LProgram*       prog_   = nullptr;
    const LirMirrorTable* mirror_ = nullptr;

    // Resolve an ExprRef back to its variant LExpr* via the mirror's reverse
    // map. Used inside view-handlers to recurse through gen_expr() on
    // sub-expressions while the rest of the dispatcher still walks variants.
    lir_view::StmtRef stmt_ref_of(const lir_view::StmtRef& s) const noexcept {
        return s;
    }
    lir_view::PatRef pat_ref_of(const Pattern& p) const noexcept {
        if (!mirror_ || !prog_) return {};
        auto it = mirror_->pat.find(&p);
        if (it == mirror_->pat.end()) return {};
        return lir_view::PatRef(prog_->type_pool.arena(), it->second);
    }
    // ── THE DESTRUCTOR IS THE `Drop` LANG ITEM'S `drop` — AT THIS LAYER TOO ──
    //
    // A method NAME (`<T>__drop`) matches ANY method spelled `drop` (an
    // inherent one, another trait's). The destructor is selected by identity in
    // mono instead (ADR 0030 S9b row 3: LProgram::drop_symbols, the `Drop` lang
    // item's impl C-OBL picks; SDrop::drop_fn, the same selection).
    //
    // An enum's key in mono's drop table: its instance name (the one composer).
    static std::string enum_drop_key_(TypeRef ty);
    // The ONE reader the drop sites use. Empty ⇒ this type has no `Drop` impl.
    // A type mono never emitted has no entry: that is a malfunction, not "no
    // Drop" (UNRESOLVED ⇒ ICE).
    std::string resolve_drop_symbol(std::string_view name, std::string_view pkg) const {
        if (const std::string* tab = prog_ ? symbol_table_lookup_(prog_->drop_symbols, name, pkg) : nullptr)
            return *tab;
        bug("drop glue asks for '{}' (pkg '{}'), a type mono emitted no drop-table "
            "entry for", name, pkg);
        return {};
    }
    // mono's table entry (drop_symbols, dst_len_symbols) for a type: its
    // emitted name, else (a non-generic struct asked by its folded spelling)
    // the declared one.
    static const std::string* symbol_table_lookup_(
            const std::unordered_map<std::string, std::string>& tab,
            std::string_view name, std::string_view pkg) {
        // The package prefix ends before the head's first `$`: a type argument
        // may spell a dotted path (`fn ITEM<pkg.f>`).
        auto dot = name.substr(0, name.find('$')).rfind('.');
        std::string_view bare = dot == std::string_view::npos ? name : name.substr(dot + 1);
        auto key = [&](std::string_view n) { return std::string(pkg) + "\x1f" + std::string(n); };
        if (auto it = tab.find(key(bare)); it != tab.end()) return &it->second;
        std::string unf = SemaResult::strip_fold_codes(std::string(bare));
        if (auto it = tab.find(key(unf)); it != tab.end()) return &it->second;
        return nullptr;
    }

    const TypePoolImpl* pool_impl() const noexcept {
        return prog_ ? prog_->type_pool.impl() : nullptr;
    }

    std::unordered_map<std::string, StructInfo>        struct_types_;
    std::unordered_map<std::string, lir_view::StructView> all_struct_defs_; // name→def for recursive registration
    std::unordered_map<std::string, lir_view::EnumView> enum_types_;
    // ⚠ KEYED ON THE PACKAGE-QUALIFIED IDENTITY, NOT ON THE BARE NAME.
    // `tagged_enum_alias_` maps a bare name to the identity key, for the
    // callers that hold a name and nothing else. A SECOND MAP rather than a
    // second entry in this one, because the value is a TaggedEnumInfo BY VALUE
    // and the fixpoint/body-setting loops in mlir_gen.cpp iterate the map: two
    // entries for one enum would be two copies, and `llvm_type`'s body is
    // set-once, so the second pass would set a body that is already set.
    std::unordered_map<std::string, TaggedEnumInfo>    tagged_enums_;
    std::unordered_map<std::string, std::string>       tagged_enum_alias_;
    std::unordered_map<std::string, mlir::Type>        type_aliases_;
    // Module consts by the identity sema resolved: `pkg::name`, or `name` for
    // the root. A const VarRef carries that key (lower_var_ref); nothing here
    // resolves a bare spelling.
    std::unordered_map<std::string, lir_view::ConstView> module_consts_;
    std::string cur_fn_pkg_;   // owning package of the function being lowered
    const lir_view::ConstView* resolve_const_(std::string_view name) const {
        auto it = module_consts_.find(std::string(name));
        return it != module_consts_.end() ? &it->second : nullptr;
    }
    // logos_to_mlir cache keyed by TypeRef offset. Same TypeRef
    // value appears in many fn signatures (e.g. `&self` across 50+
    // methods on the same struct); without the cache, make_fn_type
    // re-computes the MLIR Type for each occurrence. Offsets are
    // stable for the lifetime of a single mlir_gen invocation (the
    // LProgram's type_pool arena isn't mutated by mlir_gen).
    std::unordered_map<const uint8_t*, mlir::Type> logos_to_mlir_cache_;   // by type identity (address)

    // Names already forward-declared in the current generate() pass.
    // Replaces `mod.lookupSymbol(name)` as a duplicate-declaration guard:
    // MLIR's SymbolTable cache is invalidated by every push_back so each
    // lookupSymbol walks the module afresh — O(n) per call, O(n²) total
    // across 3500+ symbols.
    std::unordered_set<std::string>                        declared_fn_names_;
    // The FuncOp forward_declare created per link name: pass 2 finds a body's
    // op here, not by a module scan.
    std::unordered_map<std::string, mlir::func::FuncOp>    declared_funcs_;
    std::unordered_set<std::string>                    vararg_fns_;  // names of vararg extern fns

    // Per-function: variables holding &dyn Trait values (name → trait name).
    std::unordered_map<std::string, std::string>  var_dyn_trait_;
    // Subset of var_dyn_trait_ declared as RAW `*const/*mut dyn` — those keep
    // 8-byte HANDLE store semantics on assignment (aliasing is the point of a
    // raw pointer); reference/Box dyn vars get the fat-pair coercion+memcpy.
    std::unordered_set<std::string>               var_raw_dyn_;
    // Build a {data,vtable} fat pair from a CONCRETE source value (peeling
    // Ref/MutRef/Ptr, unwrapping an owning Box<T>), vtable keyed on
    // trait_name. ONE coercion shared by every dyn store site (let/assign) —
    // gen_return keeps its heap-handle variant.
    mlir::Value coerce_concrete_source_to_dyn(mlir::Value data_ptr,
                                              TypeRef s_val_ty,
                                              std::string_view trait_name);
    // Function name → Logos-level parameter types (for dyn coercion at call sites).
    std::unordered_map<std::string, std::vector<TypeRef>> fn_param_types_;
    // Per-fn MLIR argument index of each Logos param, recorded by make_fn_type;
    // -1 = the param pushed NO slot. The single copy of that contract.
    std::unordered_map<std::string, std::vector<int>> fn_param_arg_index_;
    // Function name → per-param owning-Box<dyn> flag: the param collapsed to a
    // bare TraitObject but the callee owns+frees the heap handle, so the call
    // site must coerce the arg to a HEAP fat handle (heap=true).

    // Per-function state.
    std::unordered_map<std::string, mlir::Value>  scope_;
    // A binding's SLOT -> (name, value), registered where a name is bound; an SDrop resolves its binding by slot. PROBES.md 2026-09-14p-shadowslot.
    std::unordered_map<uint32_t, std::pair<std::string, mlir::Value>> shadow_slot_val_;
    llvm::DenseMap<mlir::Value, uint32_t> shadow_slot_of_val_;
    // The name-keyed shape bits a drop reads (var_tuple_, let_vars_), as they were for the slot's own binding.
    std::unordered_map<uint32_t, std::pair<bool, bool>> shadow_slot_shape_;
    void shadow_register_slot(uint32_t s, const std::string& n) {
        if (s == 0xFFFFFFFFu) return;
        auto it = scope_.find(n);
        if (it == scope_.end() || !it->second) return;
        shadow_slot_val_[s] = {n, it->second};
        shadow_slot_of_val_[it->second] = s;
        shadow_slot_shape_[s] = {var_tuple_.count(n) != 0, let_vars_.count(n) != 0};
    }
    void shadow_register_pattern(lir_view::PatRef p);
    mlir::Value shadow_resolve_drop(uint32_t s, const std::string& n, mlir::Value cur);
    std::unordered_set<std::string>               let_vars_;
    // Per-function: let-vars bound directly from a container accessor returning
    // `*const/*mut dyn` (e.g. `let p = map.get(&k);` → `*const Box<dyn>`). Such a
    // var holds a pointer-INTO-storage, so `*p` must LOAD the stored handle —
    // unlike a coerced `*const dyn` handle / param / field, where `*p` is a no-op.
    // The two are type-indistinguishable (both `Ptr<TraitObject>`); we track the
    // accessor-return provenance here. See gen_expr_kind(EDerefView).
    std::unordered_set<std::string>               dyn_ptr_to_handle_vars_;
    std::unordered_map<std::string, mlir::Type>   var_elem_types_;
    std::unordered_map<std::string, std::string>  var_struct_;
    std::unordered_map<std::string, mlir::Type>   var_subscript_;
    // Slice-typed variables/params (`&[T]` / `&mut [T]`). scope_
    // holds a pointer to the fat `{ptr, len}` descriptor, so indexed read/write
    // must GEP field 0 + load the data pointer before striding by element.
    // Maps name → element MLIR type (the GEP stride for the data array).
    std::unordered_map<std::string, mlir::Type>   var_slice_;
    std::unordered_set<std::string>              var_tuple_;
    std::unordered_set<std::string>              var_tagged_enum_;
    // Mutable tagged-enum variables use a pointer slot (alloca-of-ptr) for rebinding.
    // scope_[name] = ptr_slot alloca; reading loads the ptr; assigning stores new ptr.
    std::unordered_set<std::string>              var_tagged_enum_ptr_;
    // Local let-bound pointer variables (*mut T / *const T): maps name → pointee MLIR type.
    // Needed because scope_[name] is an alloca(ptr), so indexing requires a load first.
    std::unordered_map<std::string, mlir::Type>   var_local_ptrs_;
    // Reference-typed LOCALS whose scope_ entry is an alloca HOLDING the pointer
    // (as a raw-pointer local's is). Recorded at gen_let's minting site — a ref
    // PARAMETER's entry is the referent's address and an immutable `&Struct`
    // local aliases the pointee, so the TYPE cannot say which shape a name has.
    // Consumed by gen_lvalue_addr(VarRef): rule expr.place.ref-local-slot-load.
    std::unordered_set<std::string>               ref_slot_vars_;

    // Full snapshot of the name-keyed variable-classification state, for correct
    // LEXICAL scoping of if-branches / loop bodies / match arms. These maps are
    // keyed by bare name; without restoring them at scope exit, a `let` in one
    // branch leaks its classification and corrupts a SIBLING `let` of the same
    // name but a different kind (e.g. `let k: WAny` then a sibling `let mut k: i64`),
    // which then mis-resolves in VarRef (returns the alloca ptr instead of a load).
    struct VarScopeSnapshot {
        std::unordered_map<std::string, mlir::Value>  scope;
        std::unordered_map<std::string, std::string>  dyn_trait;
        std::unordered_map<std::string, std::string>  var_struct;
        std::unordered_map<std::string, mlir::Type>   elem_types;
        std::unordered_map<std::string, mlir::Type>   subscript;
        std::unordered_map<std::string, mlir::Type>   local_ptrs;
        std::unordered_map<std::string, mlir::Type>   slice;
        std::unordered_set<std::string>               let_vars;
        std::unordered_set<std::string>               tuple;
        std::unordered_set<std::string>               tagged_enum;
        std::unordered_set<std::string>               tagged_enum_ptr;
        std::unordered_set<std::string>               raw_dyn;
        std::unordered_set<std::string>               dyn_ptr_handle;
        std::unordered_set<std::string>               ref_params;
        std::unordered_set<std::string>               ptr_family;
        std::unordered_set<std::string>               ref_slot_vars;
    };
    VarScopeSnapshot snapshot_var_scope() const {
        return { scope_, var_dyn_trait_, var_struct_, var_elem_types_, var_subscript_,
                 var_local_ptrs_, var_slice_, let_vars_, var_tuple_, var_tagged_enum_,
                 var_tagged_enum_ptr_, var_raw_dyn_, dyn_ptr_to_handle_vars_,
                 ref_param_names_, ptr_family_param_, ref_slot_vars_ };
    }
    // Clear every name-keyed SHAPE map: a new function or closure body starts
    // with no bindings.
    void clear_var_shapes() {
        scope_.clear(); var_dyn_trait_.clear(); var_struct_.clear();
        var_elem_types_.clear(); var_subscript_.clear(); var_local_ptrs_.clear();
        var_slice_.clear(); let_vars_.clear(); var_tuple_.clear();
        var_tagged_enum_.clear(); var_tagged_enum_ptr_.clear(); var_raw_dyn_.clear();
        dyn_ptr_to_handle_vars_.clear(); ref_param_names_.clear();
        ptr_family_param_.clear(); ref_slot_vars_.clear();
    }
    // Restore by full assignment: erases bindings introduced inside the scope AND
    // re-instates any shadowed outer bindings — exact lexical-scope semantics.
    void restore_var_scope(const VarScopeSnapshot& s) {
        scope_                  = s.scope;
        var_dyn_trait_          = s.dyn_trait;
        var_struct_             = s.var_struct;
        var_elem_types_         = s.elem_types;
        var_subscript_          = s.subscript;
        var_local_ptrs_         = s.local_ptrs;
        var_slice_              = s.slice;
        let_vars_               = s.let_vars;
        var_tuple_              = s.tuple;
        var_tagged_enum_        = s.tagged_enum;
        var_tagged_enum_ptr_    = s.tagged_enum_ptr;
        var_raw_dyn_            = s.raw_dyn;
        dyn_ptr_to_handle_vars_ = s.dyn_ptr_handle;
        ref_param_names_        = s.ref_params;
        ptr_family_param_       = s.ptr_family;
        ref_slot_vars_          = s.ref_slot_vars;
    }
    // Peer-shape eviction — THE binder foundation (gap C, 2026-07). All the
    // per-var classification maps above are keyed by BARE name; a fresh binding
    // of a name (`let`, pattern bind, loop var) must first drop every stale
    // shape claim a previous same-named binding left behind, else uses of the
    // NEW binding mis-resolve through the OLD shape (e.g. a stale var_struct_
    // entry makes a scalar re-let read as a struct pointer → verifier ICE or
    // silent garbage). Every binder registration site calls this BEFORE
    // claiming its own shape (and AFTER generating its initializer, which may
    // legitimately read the OLD binding: `let x: u64 = x.field;`).
    // Deliberately does NOT touch scope_/let_vars_ (immediately overwritten by
    // the caller).
    void evict_var_shapes(const std::string& n) {
        var_struct_.erase(n);
        var_subscript_.erase(n);
        var_tuple_.erase(n);
        var_tagged_enum_.erase(n);
        var_tagged_enum_ptr_.erase(n);
        var_dyn_trait_.erase(n);
        var_raw_dyn_.erase(n);
        var_local_ptrs_.erase(n);
        var_elem_types_.erase(n);
        var_slice_.erase(n);
        dyn_ptr_to_handle_vars_.erase(n);
        ref_param_names_.erase(n);
        ptr_family_param_.erase(n);
        ref_slot_vars_.erase(n);
    }
    // Names of fn parameters whose type is Ref/MutRef. `&p` for such a
    // param means "address of param storage" — we must spill the SSA
    // arg into an entry alloca and return the alloca. Without the
    // spill, `&p` returns p itself (the inner pointer), breaking
    // `&&mut T` chains (was B3-bg-03 / Sprint 6).
    std::unordered_set<std::string>               ref_param_names_;
    // Pointer-family params (`*mut`/`*const`/`&`/`&mut`) bound as SSA args. Their
    // arg IS a pointer value, so `&p` is the address of the param's own slot →
    // EAddrOf must spill. (Scalars are caught in EAddrOf by an SSA-type check;
    // aggregate by-value params arrive AS a pointer = the object address and are
    // NOT here, so `&p` returns that address unchanged.) Together these unify the
    // EAddrOf `&p` rule into one condition "the SSA arg holds a value".
    std::unordered_set<std::string>               ptr_family_param_;
    mlir::Type                                    cur_ret_type_;
    TypeRef                              cur_fn_ret_logos_type_ = nullptr;
    bool                                 cur_fn_unit_main_ = false;  // a unit `fn main()`: returns i32 0 to the C entry
    // ADR 0029 S3.1: a closure literal's body function (LProgram::
    // closure_bodies), found by the block it shares with the literal; a
    // literal without one is a compiler defect.
    std::unordered_map<const uint8_t*, lir_view::FunctionView> closure_by_body_;
    lir_view::FunctionView closure_body_fn_(lir_view::EClosureBoxView v) {
        if (closure_by_body_.empty() && prog_)
            for (auto& cf : prog_->closure_bodies)
                if (auto b = cf.body()) closure_by_body_.emplace(b.addr(), cf);
        auto body = v.body();
        auto it = body ? closure_by_body_.find(body.addr()) : closure_by_body_.end();
        if (it == closure_by_body_.end()) {
            std::fprintf(stderr, "internal compiler error: codegen: closure `%s` has no body function\n",
                         std::string(v.closure_id()).c_str());
            std::abort();
        }
        return it->second;
    }
    // While a closure body is generated, the function being lowered is the
    // closure's: its return type, name and package (restored after).
    struct ClosureFnCtx {
        MLIRGenImpl& g;
        TypeRef ret; std::string name, pkg; bool unit_main;
        std::vector<std::string> caps; std::vector<int> reprs;
        ClosureFnCtx(MLIRGenImpl& gi, lir_view::FunctionView cf)
            : g(gi), ret(gi.cur_fn_ret_logos_type_), name(gi.cur_fn_name_), pkg(gi.cur_fn_pkg_),
              unit_main(gi.cur_fn_unit_main_), caps(std::move(gi.cur_env_caps_)),
              reprs(std::move(gi.cur_env_reprs_)) {
            g.cur_fn_ret_logos_type_ = cf.ret_type(g.pool_impl());
            g.cur_fn_name_ = std::string(cf.name());
            g.cur_fn_pkg_ = std::string(cf.package());
            g.cur_fn_unit_main_ = false;
            g.cur_env_caps_.clear(); g.cur_env_reprs_.clear();
            size_t ci = 0;
            for (auto p : cf.closure_captures()) {
                g.cur_env_caps_.push_back(closure_cap_key(ci++));
                g.cur_env_reprs_.push_back(p.capture_repr());
            }
        }
        ~ClosureFnCtx() {
            g.cur_fn_ret_logos_type_ = ret; g.cur_fn_name_ = std::move(name);
            g.cur_fn_pkg_ = std::move(pkg); g.cur_fn_unit_main_ = unit_main;
            g.cur_env_caps_ = std::move(caps); g.cur_env_reprs_ = std::move(reprs);
        }
    };
    std::string                                   cur_fn_name_;
    bool                                          in_llvm_func_ = false;
    // Entry block of the function currently being emitted.  All LLVM::AllocaOp
    // instructions must be inserted here (at the top) so LLVM treats them as
    // *static* allocas — otherwise an alloca inside a loop body grows the
    // stack frame on every iteration and eventually overflows.
    mlir::Block*                                  cur_entry_block_ = nullptr;

    struct LoopBlocks {
        mlir::Block*  cont;
        mlir::Block*  exit;
        mlir::Value   break_slot;  // alloca for break-value; null if loop is void
        std::string   label;       // loop label (e.g. "'outer"), empty = unlabeled
        // Cleanup owed when control LEAVES this loop other than through its own
        // exit block (a `return`, or a `break`/`continue` to an enclosing loop):
        // a by-value array for-each drops the elements it has not handed out.
        std::function<void()> unwind;
    };
    // Run the unwind hooks of every loop above index `keep` (innermost first).
    void unwind_loops_above(size_t keep) {
        for (size_t i = loop_stack_.size(); i-- > keep; )
            if (loop_stack_[i].unwind) loop_stack_[i].unwind();
    }
    std::vector<LoopBlocks> loop_stack_;

    int str_counter_ = 0;
    int promoted_const_counter_ = 0;   // #92 const promotion
    int writ_lit_counter_ = 0;

    // Memoize EWritLit codegen by content. Identical blob bytes resolve to
    // the same rodata global so multiple accesses to the same const-value
    // expression (e.g. an associated constant) preserve pointer identity at
    // -O0, where LLVM's ConstantMerge is not running. Keyed by the final
    // rodata bytes (size prefix included for the static path), value is the
    // emitted global symbol name.
    std::unordered_map<std::string, std::string> writ_lit_global_cache_;
    // ADR 0060 R6 S1: every type document of the unit's Writ literals as its own self-contained image,
    // keyed by its bytes (one registry entry per distinct document); emit_rtti_registry_ emits them.
    std::map<std::string, std::string> rtti_docs_;   // image bytes -> symbol
    void rtti_collect_(std::string_view blob);
    // ADR 0060 R6 S3: t's document in `doc`, with this module's layouts and struct decls; each field type it
    // names is queued, and rtti_collect_ registers it as a document of its own (a field refers to it by uid).
    logos::writ::AnyVal type_doc_(TypeRef t, logos::writ::Writ& doc, std::unordered_map<const void*, uint32_t>& memo);
    std::vector<TypeRef> rtti_fields_;
    std::unordered_set<const void*> rtti_seen_;
    std::string static_blob_global_(const std::string& prefixed);
    // ADR 0060 D7: a `Type` value, the address of t's document (a generic constructor's when t is null).
    mlir::Value type_value_(TypeRef t, std::string_view gname, int64_t arity, TypeRef ret_type);
    std::string type_image_(TypeRef t, std::string_view gname, int64_t arity, int64_t* root_rel);
    void emit_rtti_registry_(mlir::ModuleOp mod);

    // vtable_key → the link names of the vtable's method slots (mono's
    // LProgram::vtables record, ADR 0030 S9 row 8).
    std::unordered_map<std::string, std::vector<std::string>> vtable_slots_;
    // "Trait::Type" → symbol name of the STATIC vtable global (emitted once,
    // `[N x ptr]` of method addresses). A `&dyn` coercion takes its address
    // instead of malloc'ing+filling a fresh vtable per coercion (the recurring
    // per-coercion vtable leak; Rust vtables are static).
    std::unordered_map<std::string, std::string> dyn_vtable_globals_;
    // (vtable global sym → ordered method symbols). build_inline_vtable emits a
    // zero-init `constant [N x ptr]` placeholder global; the real address-of-
    // method initializer is materialised AFTER func→llvm lowering (in
    // lower_and_emit_object, where the methods are `llvm.func` so addressof is
    // valid) → a true `.data.rel.ro`/`.rodata` static vtable. Carried to the
    // pipeline via the `logos.vtable_specs` module attribute set in generate().
    std::vector<std::pair<std::string, std::vector<std::string>>> dyn_vtable_specs_;
    // Trait name → its method names in vtable slot order (the upcast slot index).
    std::unordered_map<std::string, std::vector<std::string>> trait_method_names_;
    // ADR 0057 D4: per trait, per vtable slot, "v" when the slot takes its receiver handle by value.
    std::unordered_map<std::string, std::vector<std::string>> trait_slot_recv_;
    // Trait name → ordered transitive supertraits (LTraitDef.upcast_supertraits,
    // single-sourced by sema). Drives the stored super-vtable-pointer slots that
    // each `dyn Trait` vtable carries after its method slots, and the upcast
    // `&dyn Sub → &dyn Super` index. Empty for a trait with no supertraits (so
    // its vtable layout is unchanged).
    std::unordered_map<std::string, std::vector<std::string>> trait_upcast_supers_;

    // drop_in_place glue: every vtable's slot 0 is a `__drop_in_place__<type>`
    // function that runs the concrete type's FULL drop (Rust-faithful). Maps a
    // vtable type-name key → the emitted glue symbol (dedup; emitted once per
    // concrete type). Empty body for a non-droppable type — harmless no-op.
    std::unordered_map<std::string, std::string> dyn_drop_glue_;
    // Emit (once) the drop_in_place glue fn for concrete type `ty` keyed on
    // `type_name`; returns its symbol (always non-empty so it can fill slot 0).
    std::string emit_drop_in_place_glue(std::string_view type_name, TypeRef ty);
    // ADR 0044 D6: the link symbol of a per-type item mlir_gen synthesizes (`$drop_glue`,
    // `$vtable`): `[<mid>..]<home>$$<key>__<item>`, home = the type's package, or
    // `logos.lang.ptr` (which declares `drop_in_place`) for a type with none. An item
    // starting with `$` is no method's name.
    std::string type_item_symbol_(TypeRef ty, std::string_view key, std::string_view item) const;

    // An FnOnce closure body's once-epilogue: per closure-id, a
    // `__closure_once__<id>(self)` fn that drops each by-value capture field the
    // body did not move out. Deduped per closure-id.
    std::unordered_map<std::string, std::string> closure_drop_glue_;
    std::string emit_closure_drop_glue(
        const std::string& closure_id,
        mlir::Type cap_struct,
        const std::vector<TypeRef>& capture_types,
        // RFC-2229 phase-2: per-capture narrow FIELD type (null = whole-root).
        // Drop-glue drops the FIELD value when set (only the narrow piece the
        // env actually owns), not the root.
        const std::vector<TypeRef>& capture_field_types,
        const std::vector<bool>& capture_drops,
        const char* prefix);

    // ── MLIR helpers ─────────────────────────────────────────────

    static bool is_terminated(mlir::Block* block) noexcept {
        if (!block || block->empty()) return false;
        return block->back().hasTrait<mlir::OpTrait::IsTerminator>();
    }

    mlir::Value i32_zero() {
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, 0, 32);
    }
    mlir::Value i64_one() {
        return builder_.create<mlir::arith::ConstantIntOp>(loc_, 1, 64);
    }
    mlir::LLVM::LLVMPointerType ptr_type() {
        return mlir::LLVM::LLVMPointerType::get(builder_.getContext());
    }

    // Create an LLVM::AllocaOp in the current function's entry block so it
    // is recognised as a static alloca (reused across loop iterations /
    // function calls, never growing the stack dynamically).  Returns the
    // alloca pointer.  The builder's insertion point is restored before
    // returning so the caller can continue emitting at its original site.
    mlir::Value create_entry_alloca(mlir::Type elem_type, int64_t count = 1) {
        if (cur_entry_block_ && cur_entry_block_ == static_init_entry_) return static_init_slot_(elem_type, count);
        if (!cur_entry_block_) {
            // Fallback for callers outside a tracked function body (should
            // not happen in practice; preserve old behaviour just in case).
            auto cnt = builder_.create<mlir::arith::ConstantIntOp>(loc_, count, 64);
            return builder_.create<mlir::LLVM::AllocaOp>(
                loc_, ptr_type(), elem_type, cnt);
        }
        mlir::OpBuilder::InsertionGuard guard(builder_);
        builder_.setInsertionPointToStart(cur_entry_block_);
        auto cnt = builder_.create<mlir::arith::ConstantIntOp>(loc_, count, 64);
        return builder_.create<mlir::LLVM::AllocaOp>(
            loc_, ptr_type(), elem_type, cnt);
    }

    // Spill an aggregate value (struct/enum/array returned by value) to an
    // alloca. Used when passing such a value to a function that expects a
    // pointer.
    // A Call/MethodCall returning a Slice/str now yields the 16-byte {ptr,len}
    // fat pair BY VALUE (slice-return-by-value ABI, A3/A4 leak fix). Every
    // downstream slice consumer (s[i], .len, field stores, arg passing) expects
    // a pointer-to-{ptr,len}. Spill the value back to a stack slot and hand back
    // the slot address so the by-value→by-pointer transition is transparent.
    mlir::Value spill_slice_call_result(mlir::Value v, TypeRef ty) {
        // A by-value 16B fat return (a Slice, or a fat `&mut` zone reference) comes
        // back as an LLVM struct value; spill it to an alloca so the consumer sees
        // the usual ptr-to-{data,meta} pair (repr_data/repr_meta gep). Without this
        // a returned fat ref is a struct value and field access geps it directly.
        if (!v || !ty) return v;
        // The predicate is the RETURN ABI itself, not a list of kinds, so this
        // spill cannot drift from repr_return_type. PROBES.md 2026-09-09h-fatret.
        auto rrk = ref_repr_of(ty);
        bool fat_returnable = rrk != RefReprKind::NotARef &&
                              repr_return_type(rrk) == repr_storage_type(rrk);
        // A tagged/niche enum is RETURNED by value (an aggregate; mlir_gen_fn.cpp),
        // but its value-repr is by-POINTER (logos_to_mlir(Enum) == ptr). Spill the
        // aggregate result to a slot so consumers (method `self`, match scrutinee,
        // field/disc access) see a pointer — otherwise a by-value enum call result
        // is used as if it were a pointer (e.g. `f().method()` → `*(self …)`),
        // emitting `llvm.load(aggregate)`. (This is the niche-enum-byvalue bug.)
        bool enum_returnable = ty.kind() == LogosType::Kind::Enum &&
                               resolve_tagged_enum(std::string(ty.enum_name()), ty) != nullptr;
        if (!fat_returnable && !enum_returnable) return v;
        if (mlir::isa<mlir::LLVM::LLVMStructType>(v.getType()) ||
            mlir::isa<mlir::LLVM::LLVMArrayType>(v.getType()))
            return spill_to_alloca(v);
        return v;
    }

    mlir::Value spill_to_alloca(mlir::Value v) {
        auto t = v.getType();
        if (!mlir::isa<mlir::LLVM::LLVMStructType>(t) &&
            !mlir::isa<mlir::LLVM::LLVMArrayType>(t))
            return v;
        auto alloca = create_entry_alloca(t);
        builder_.create<mlir::LLVM::StoreOp>(loc_, v, alloca);
        return alloca;
    }

    // LOGOS_CENSUS bucket per CALL SITE of a value-changing implicit coercion
    // (ADR 0030 S4.7: the conversions sema left implicit).
    static void coerce_census_(const char* what, const std::source_location& sl) {
        if (!logos::probe::census_armed()) return;
        std::string_view f(sl.file_name());
        if (auto p = f.rfind('/'); p != std::string_view::npos) f.remove_prefix(p + 1);
        logos::probe::census(std::format("mlir.{}.{}:{}", what, f, sl.line()));
    }
    mlir::Value coerce_int(mlir::Value v, mlir::Type to,
                           TypeRef src_lt = nullptr,
                           std::source_location sl = std::source_location::current()) {
        if (!v || !to || v.getType() == to) return v;
        auto fi = mlir::dyn_cast<mlir::IntegerType>(v.getType());
        auto ti = mlir::dyn_cast<mlir::IntegerType>(to);
        if (!fi || !ti) return v;
        if (fi.getWidth() != ti.getWidth()) coerce_census_("coerce_int", sl);
        if (ti.getWidth() > fi.getWidth()) {
            // Pick zero vs sign extend by *source* signedness when known.
            // Bool (i1) is always zero-extended.  Without src_lt, fall back
            // to sign-extend to preserve legacy behavior for signed sources.
            bool src_unsigned = fi.getWidth() == 1 ||
                (src_lt &&
                 LogosType::is_unsigned_repr_kind(TypeRef(src_lt).kind()));
            if (src_unsigned)
                return builder_.create<mlir::arith::ExtUIOp>(loc_, to, v);
            return builder_.create<mlir::arith::ExtSIOp>(loc_, to, v);
        }
        if (ti.getWidth() < fi.getWidth())
            return builder_.create<mlir::arith::TruncIOp>(loc_, to, v);
        return v;
    }

    mlir::Value coerce_float(mlir::Value v, mlir::Type to,
                             std::source_location sl = std::source_location::current()) {
        if (!v || !to || v.getType() == to) return v;
        coerce_census_("coerce_float", sl);
        auto fv = mlir::dyn_cast<mlir::FloatType>(v.getType());
        auto ft = mlir::dyn_cast<mlir::FloatType>(to);
        if (!fv || !ft) return v;
        if (ft.getWidth() < fv.getWidth())
            return builder_.create<mlir::arith::TruncFOp>(loc_, to, v);
        return builder_.create<mlir::arith::ExtFOp>(loc_, to, v);
    }

    // Coerce any numeric value: int→int, float→float, int→float.
    // Does NOT handle float→int (that requires an explicit cast).
    // src_lt: Logos source type — required for correct signed/unsigned int→float conversion.
    mlir::Value coerce_numeric(mlir::Value v, mlir::Type to,
                               TypeRef src_lt = nullptr,
                               std::source_location sl = std::source_location::current()) {
        if (!v || !to || v.getType() == to) return v;
        // int → int
        if (mlir::isa<mlir::IntegerType>(v.getType()) && mlir::isa<mlir::IntegerType>(to))
            return coerce_int(v, to, src_lt, sl);
        // float → float (truncate or extend)
        if (mlir::isa<mlir::FloatType>(v.getType()) && mlir::isa<mlir::FloatType>(to))
            return coerce_float(v, to, sl);
        if (mlir::isa<mlir::IntegerType>(v.getType()) && mlir::isa<mlir::FloatType>(to))
            coerce_census_("coerce_numeric.itof", sl);
        // int → float: use unsigned op for unsigned Logos types.
        //
        // ⚠ THE SAME QUESTION IS DECIDED IN `gen_expr_kind(ECastView, …)`
        // (`src/compiler/mlir_gen_expr.cpp`) AND THE TWO SITES MUST AGREE. Both
        // now ask ONE thing — `is_unsigned_repr_kind` on the SOURCE Logos type,
        // which names `Kind::Bool` so that `uitofp(i1 1) = 1.0` rather than
        // `sitofp(i1 1) = -1.0`. Do NOT "harden" this by adding an
        // `v.getType() == i1` disjunct: that clause stood at the ECast site,
        // was measured mutually redundant with the kind test, and was deleted
        // there on 2026-08-10 — the long comment at that site carries the
        // counts. Two clauses that imply each other are one guard plus a trap.
        //
        // The one thing this site has that the ECast site does not is a NULL
        // source type: the same instrumented run measured 6 calls here with
        // `src_lt == nullptr` (all from `MLIRGenImpl::gen_arr_lit`, bare int
        // literals in `let buf7: [f32; 3] = [1, 2, 3];`,
        // `tests/logos/pass/writ_as_array_variants.logos`) against 0 at the
        // ECast site. Every one of the six was a non-i1 value, and an i1 cannot
        // arrive here at all: sema refuses every implicit bool→float shape —
        // `[f64; 2] = [true, false]`, `S { f: true }` with `f: f64`,
        // `let a: f64 = if c { true } else { false }` and passing a `bool` to an
        // `f64` parameter were each measured refused. A bool reaches a float
        // only through `as`, i.e. through the ECast site, where its type is
        // present.
        if (mlir::isa<mlir::IntegerType>(v.getType()) && mlir::isa<mlir::FloatType>(to)) {
            bool src_unsigned = src_lt &&
                LogosType::is_unsigned_repr_kind(TypeRef(src_lt).kind());
            if (src_unsigned)
                return builder_.create<mlir::arith::UIToFPOp>(loc_, to, v);
            return builder_.create<mlir::arith::SIToFPOp>(loc_, to, v);
        }
        return v;
    }

    // ── Type conversion ──────────────────────────────────────────
    mlir::Type logos_to_mlir(TypeRef tv);

    // ── ADR 0030 S1: the signature ABI (mlir_gen_fn.cpp) ────────────
    // ONE answer per TypeRef per signature position. Every definition
    // (make_fn_type, gen_closure), every call whose callee is not a FuncOp
    // (closure / fn pointer / dyn / tag dispatch) and every return reads it;
    // nothing else may compose a signature.
    //   ret_abi_type   aggregates (struct/tuple/tagged enum) BY VALUE, a C-like
    //                  enum as its backing integer, a reference per RefRepr.
    //   param_abi_type the value repr; arrays by pointer; null = no slot.
    struct FnSig {
        llvm::SmallVector<mlir::Type> args;   // MLIR args, leading slots included
        std::vector<int> arg_of_param;        // Logos param i -> arg index, -1 = none
        std::vector<TypeRef> params;          // the Logos param types
        mlir::Type ret;                       // null = no result
        bool unknown = false;                 // callee type named no signature
        // C-variadic: `args[0, n_fixed)` are the function type's; the rest are
        // this call's variadic arguments, each by its own type.
        bool vararg = false;
        size_t n_fixed = 0;
    };
    mlir::Type ret_abi_type(TypeRef t);
    mlir::Type param_abi_type(TypeRef t);
    // ADR 0056 D5: `()` and a zero-sized struct / tuple / array take no slot (rustc's PassMode::Ignore);
    // the body binds such a param to a local of its own.
    bool zero_width_param_(TypeRef t);
    void bind_zero_width_param_(const std::string& pname, TypeRef ptype, uint32_t slot);
    FnSig fn_sig(const std::vector<TypeRef>& params, TypeRef ret, unsigned leading_ptrs = 0);
    mlir::LLVM::LLVMFunctionType llvm_fn_type(const FnSig& sig);
    // The signature of a value CALLED indirectly, read off its Logos type
    // (Closure / FnPtr / FnItem, through & / &mut / * / Box); the return is
    // `ret` (the call's type) when given. `unknown` when the type names none.
    FnSig callable_sig(TypeRef callee_t, unsigned leading_ptrs, TypeRef ret);
    // Adapt a lowered value to the ABI type of its slot: spill a by-value
    // aggregate for a by-pointer param, load one for a by-value return, widen
    // or narrow a scalar.
    mlir::Value coerce_to_param_abi(mlir::Value v, mlir::Type abi, TypeRef param_t, TypeRef arg_t);
    mlir::Value coerce_to_ret_abi(mlir::Value v, mlir::Type abi, TypeRef val_t);
    mlir::Value emit_indirect_call(mlir::Value fn_ptr, const FnSig& sig,
                                   llvm::ArrayRef<mlir::Value> args);
    // A signature over the arguments' own (post-coercion) Logos types, for an
    // indirect call whose callee type names none (dyn / tag dispatch).
    FnSig sig_from_args(const std::vector<lir_view::ExprRef>& arg_refs, TypeRef ret,
                        unsigned leading_ptrs);
    // The signature of a closure / fn-pointer call: the callee type's, else
    // (an erased or unresolved callee type) the arguments'.
    FnSig indirect_sig(lir_view::ExprRef callee, const std::vector<lir_view::ExprRef>& arg_refs,
                       TypeRef ret, unsigned leading_ptrs);
    // Lower each argument and adapt it to its slot in `sig`; appends to `out`.
    // A slotless (zero-width) argument is evaluated for effect only.
    bool lower_call_args(const std::vector<lir_view::ExprRef>& arg_refs, const FnSig& sig,
                         llvm::SmallVectorImpl<mlir::Value>& out);
    // A `()`-typed call argument: its parameter is zero-width (param_abi_type
    // is null for it), so the direct-call paths evaluate it and push nothing.
    bool is_unit_arg_(lir_view::ExprRef a) { return a && zero_width_param_(a.type(pool_impl())); }

    // ONE resolution of an enum DECLARATION from a TypeRef — bare name first,
    // then the mono instance name, exactly the two steps `resolve_tagged_enum`
    // takes. It has to be both: after mono the generic TEMPLATE is gone and only
    // `GT__i32` is in `enum_types_`, while the TypeRef still spells the base
    // `GT` with its args. A bare-name-only lookup therefore MISSED for every
    // generic enum and fell back to the default i32 discriminant.
    //
    // MEASURED before this existed, with `enum GT<T> : u64 { A, B }`:
    // `sizeof::<GT<i32>>()` = 4 for an eight-byte type, and in
    // `struct Holder<T> { h: GT<T>, k: u8, v: i64 }` the GEP wrote `k` at byte
    // 4 while `offset_of!` — sema, which resolves the TEMPLATE and still saw
    // the backing type — claimed 8. Two numbers for one field, and a `malloc`
    // sized off `sizeof` short by four bytes.
    const lir_view::EnumView* find_enum_decl(std::string_view name, TypeRef type);

    // MLIR type for a C-style enum's discriminant.  Uses the enum's
    // explicit backing type if declared (`enum Foo : u64 {}`), else i32.
    // `type` is the TypeRef the name came from, so a GENERIC enum resolves to
    // its instance; passing none is the non-generic case.
    mlir::Type enum_disc_mlir(const std::string& enum_name,
                              TypeRef type = TypeRef(nullptr)) {
        if (auto* ev = find_enum_decl(enum_name, type))
            if (auto bt = ev->backing_type(pool_impl()))
                if (auto t = logos_to_mlir(bt)) return t;
        return builder_.getI32Type();
    }
    unsigned enum_disc_bits(const std::string& enum_name,
                            TypeRef type = TypeRef(nullptr)) {
        auto t = enum_disc_mlir(enum_name, type);
        if (auto it = mlir::dyn_cast<mlir::IntegerType>(t)) return it.getWidth();
        return 32;
    }

    // ── Struct / enum / class registration ──────────────────────
    // MLIR struct keys carry the package prefix so same-named structs in
    // different packages don't alias at the LLVM struct-type level. The bare
    // `concrete_struct_name(t)` is reused for method-symbol mangling (which
    // is package-agnostic — see mono.cpp's "<Struct>__<method>" pattern) and
    // as a back-compat alias key in struct_types_.
    static std::string qualify_pkg(std::string_view pkg, std::string_view name) {
        // ONE spelling of a type's key, shared with the ledger the early
        // engines record into (layout_law.hpp) — a key that differs by a
        // separator would make every cross-engine entry silently "unmatched".
        return logos::compiler::layout::type_key(pkg, name);
    }
    static std::string_view strip_struct_pkg(std::string_view qualified) {
        // Inverse of qualify_pkg: split at the last '.'. Struct base names
        // never contain '.' in their mangled form, so this is unambiguous.
        auto p = qualified.rfind('.');
        if (p == std::string_view::npos) return qualified;
        return qualified.substr(p + 1);
    }
    std::string mlir_struct_key(TypeRef t) {
        if (!t) return {};
        auto base = concrete_struct_name(t);
        return qualify_pkg(t.pkg_name(), base);
    }
    // A TAGGED ENUM'S IDENTITY — the enum-side twin of `mlir_struct_key`, one
    // registry over. `logos.lang.ops` and `logos.lang.control_flow` both declare
    // `ControlFlow<B, C>`; `ga::Sack` and `gb::Sack` in one module are the
    // reduced case. THE ONE composer for the base is `Mono::enum_instance_name`
    // (what mono's `record_needed_enum` mints), qualified by the package the
    // declaration or the TypeRef carries.
    static std::string tagged_enum_key(std::string_view pkg, std::string_view name) {
        return qualify_pkg(pkg, name);
    }
    // Resolve `struct_types_` for a struct/ZonedStruct TypeRef, PKG-QUALIFIED
    // first (mlir_struct_key), bare name only as a fallback. The bare-name slot
    // is a "first-registered wins" back-compat alias (register_struct), so a
    // bare `concrete_struct_name(t)` lookup silently ALIASES two same-named
    // structs from different packages onto whichever registered first — wrong
    // LLVM aggregate ⇒ wrong element stride / field layout (e.g. a user
    // `struct Item` vs an imported `logos.std.compiler.metaprog.Item`). Any site
    // that has the TypeRef (carrying pkg) in hand and needs the struct's LLVM
    // type for LAYOUT/STRIDE must route through this, not bare-name lookup.
    std::unordered_map<std::string, StructInfo>::iterator
    find_struct_it(TypeRef t) {
        if (!t) return struct_types_.end();
        auto it = struct_types_.find(mlir_struct_key(t));
        if (it != struct_types_.end()) return it;
        return struct_types_.find(concrete_struct_name(t));
    }
    // Same pkg-qualified-first resolution for `all_struct_defs_` (the def→layout
    // registry that drives layout_of / size / dereferenceable / loop-var memcpy).
    // Its bare-name slot is the same "first-registered wins" alias, so a bare
    // lookup mis-sizes a user struct that shares a name with an imported one.
    std::unordered_map<std::string, lir_view::StructView>::iterator
    find_struct_def_it(TypeRef t) {
        if (!t) return all_struct_defs_.end();
        auto it = all_struct_defs_.find(mlir_struct_key(t));
        if (it != all_struct_defs_.end()) return it;
        return all_struct_defs_.find(concrete_struct_name(t));
    }
    // #60 — struct-PATTERN identity. `PatStructView::struct_name()` is a BARE
    // spelling: it carries neither the package nor the `$M<fp>` ambiguous-name
    // fold, so `struct_types_.find(ps.struct_name())` lands in the
    // first-registered-wins bare alias slot installed by register_struct — a
    // user `struct ExprBlob` then binds the IMPORTED homonym's field layout
    // (measured: `match x { ExprBlob{a,b} => .. }` printed empty bindings;
    // fixtures bc_odr_pat_*). The SCRUTINEE TypeRef carries pkg + fold, so
    // narrow it to the struct the pattern names and let find_struct_it /
    // find_struct_def_it resolve QUALIFIED-FIRST. Returns a null TypeRef when
    // the scrutinee is not (a ref/ptr chain to) a struct of exactly that bare
    // name — enum-variant payload patterns, tuple scrutinees, missing type
    // info — and the caller keeps the bare lookup as the LAST resort. That is
    // sema's recorded find_struct_repr_ order (⚠ QUALIFIED KEY FIRST, BARE SLOT
    // LAST): a program declaring its own S still cannot alias a foreign S, and
    // no site that resolved before becomes a miss.
    static TypeRef pat_struct_ty(TypeRef scrut_ty, std::string_view bare) {
        TypeRef t = scrut_ty;
        for (int i = 0; i < 8 && t; ++i) {
            auto k = TypeRef(t).kind();
            if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef ||
                k == LogosType::Kind::Ptr) { t = TypeRef(t).pointee(); continue; }
            break;
        }
        if (!t) return TypeRef{};
        auto k = TypeRef(t).kind();
        if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct)
            return TypeRef{};
        if (TypeRef(t).struct_name() != bare) return TypeRef{};
        return t;
    }
    // Module system (symbol-mangle rewrite, emission boundary): qualified LINK
    // symbol of a def (methods gain `<module>..`; free fns unchanged).
    // ADR 0045 D5: computed once per function (the program is fixed while it is emitted).
    const std::string& link_name(lir_view::FunctionView fn) const {
        auto [it, fresh] = link_name_cache_.try_emplace(fn.self.addr());
        if (fresh) it->second = prog_ ? sym::link_name(fn, prog_->pkg_module_ids) : std::string(fn.name());
        return it->second;
    }
    mutable std::unordered_map<const void*, std::string> link_name_cache_;
    // Qualify a (bare-module) method-CALL callee STRING to its exact link symbol
    // (full signature preserved) — used by the canonical() bridge before its
    // signature-stripping (ambiguous) fallback. Method shape: part before the
    // first `__` carries a `.`; free fns use `$` / already `..` → unchanged.
    // THE callee-resolution chokepoint (defined in mlir_gen_expr.cpp). Resolves
    // a callee symbol to its FuncOp across the bare↔module-qualified and
    // sig-stripped forms the LIR/mono/bridge produce.
    mlir::func::FuncOp find_pkg_func_(mlir::ModuleOp mod, std::string_view pkg, std::string_view base) const;
    mlir::func::FuncOp find_func_op(mlir::ModuleOp mod,
                                    std::string_view name) const;
    // Memoised SUCCESSFUL resolutions (callee string → FuncOp). FuncOp defs are
    // stable once created (the bridge renames call sites, never defs), so caching
    // hits is sound. Amortises the per-call bare-miss→link_name_str→qualified-hit
    // work for popular callees (push/get/deref) on codegen-heavy bodies. Misses
    // are NOT cached (a name may resolve once a later forward-decl is emitted).
    mutable std::unordered_map<std::string, mlir::func::FuncOp> find_func_op_cache_;

    // Direct symbol-name → FuncOp index, built in a dirty-gated pass. Replaces find_func_op's mod.lookupSymbol(name) calls
    // — MLIR's lookupSymbolIn is an O(funcs) LINEAR SCAN reading each sym_name
    // (getInherentAttr). This makes both the direct and qualified lookups O(1).
    mutable std::unordered_map<std::string, mlir::func::FuncOp> ffo_symtab_;
    // base (name up to "__f__"/"__g__") → FIRST FuncOp with that base. Drives
    // walk_prefix (the overload-ambiguous method fallback) in O(1) instead of an
    // O(funcs) find_fn_matching prefix scan. First-wins (matches find_fn_matching
    // returning the first module-order hit); built in the same dirty-gated pass.
    mutable std::unordered_map<std::string, mlir::func::FuncOp> ffo_base_first_;
    // Set true whenever a func::FuncOp is added to the module (mark_funcs_dirty
    // at every create site). ensure_ffo_canon_index rebuilds only when dirty —
    // replacing the per-call O(funcs) staleness recount.
    mutable bool ffo_canon_dirty_ = true;
    void mark_funcs_dirty() const noexcept { ffo_canon_dirty_ = true; }
    void ensure_ffo_canon_index(mlir::ModuleOp mod) const;

    // ADR 0044 D6: each declared fn's name → its link symbol (forward_declare), for a callee spelled by name.
    std::unordered_map<std::string, std::string> link_of_name_;
    std::string link_name_str(const std::string& callee) const {
        if (auto it = link_of_name_.find(callee); it != link_of_name_.end()) return it->second;
        if (!prog_ || callee.find("..") != std::string::npos) return callee;
        // ⚠ SEPARATOR CLASS. The package head used to be "the last `.` BEFORE
        // the first `__`" — but `__` is legal inside a package SEGMENT
        // (`pkg.a__b.w__m`), and that cut then names the package `pkg` and
        // prefixes the wrong module id. `pkg_module_ids` IS the registry of
        // declared packages: take the LONGEST dotted prefix it knows.
        auto known = [&](std::string_view p) {
            return !prog_->pkg_module_ids.get_str(std::string(p)).empty();
        };
        auto pkg_sv = mname::package_prefix(callee, known);
        if (!pkg_sv) return callee;
        std::string_view mid = prog_->pkg_module_ids.get_str(std::string(*pkg_sv));
        if (mid.empty()) return callee;
        return sym::link_symbol(callee, *pkg_sv, mid);
    }
    // AUDIT INSTRUMENT for the retired "first `let` is spelled `__…` ⇒ the
    // block is sema-synthesized" heuristic — the way to find a NEW SBlock
    // producer that forgot to state stmt_keys::TRANSPARENT. Off unless
    // LOGOS_TRANSPARENT_AUDIT=1; it is NOT a gate (it fires on the legal user
    // program `{ let __x = …; … }`, which is exactly the case the flag exists
    // to get right). MEASURED 2026-08-02 over all 5554 registered pass
    // programs: ZERO disagreements. See gen_stmt_kind(SBlockView).
    const bool transparent_audit_ = [] {
        const char* e = std::getenv("LOGOS_TRANSPARENT_AUDIT");
        return e && e[0] && e[0] != '0';
    }();
    // Name a failing sub-expression in an R2 report: for a call, WHICH callee
    // — the difference between a compiler-bug report someone can act on and a
    // shrug. (assertion-as-diagnostic class.)  ONE home, so the `let`, the
    // expression-statement and the `return` guards all report alike.
    static std::string describe_expr(lir_view::ExprRef er) {
        if (!er) return " (no expression)";
        auto ek = er.kind();
        if (ek == lir_schema::expr::Code::Call)
            return std::format(" (call to '{}')",
                               std::string(lir_view::ECallView{er}.callee()));
        if (ek == lir_schema::expr::Code::MethodCall)
            return std::format(" (method call '{}' resolved to '{}')",
                               std::string(lir_view::EMethodCallView{er}.method()),
                               std::string(lir_view::EMethodCallView{er}.resolved_symbol()));
        return std::format(" (expr kind {})", static_cast<int>(ek));
    }
    // A statement whose LIR lacks an operand sema always fills: lowering it as
    // "nothing" would drop the statement silently.
    void lir_missing_(const char* stmt) const {
        bug("{} in '{}' at line {} has a missing operand in its LIR — the "
            "statement would be silently dropped", stmt, cur_fn_name_, cur_stmt_line_);
    }
    // ── R2 sink state (see bug_count() above) ───────────────────────────
    static constexpr size_t kBugLogMax = 64;
    // `mutable` because several lowering helpers that can only report a
    // malfunction (logos_to_mlir, link resolution) are const members. The
    // channel is a property of the COMPILE, not of the object's logical state.
    mutable size_t                   bugs_ = 0;
    mutable std::vector<std::string> bug_log_;
    void bug_raw(std::string msg) const {
        ++bugs_;
        std::fprintf(stderr, "mlir_gen: internal: %s\n", msg.c_str());
        if (bug_log_.size() < kBugLogMax) bug_log_.push_back(std::move(msg));
        // OPT-IN debugging aid for a stack trace. The CHECK is never opt-in.
        if (const char* e = std::getenv("LOGOS_MLIRGEN_ABORT_ON_BUG");
            e && e[0] && e[0] != '0')
            std::abort();
    }
    template <class... A>
    void bug(std::format_string<A...> f, A&&... a) const {
        bug_raw(std::format(f, std::forward<A>(a)...));
    }
    template <class... A>
    std::nullptr_t bug_null(std::format_string<A...> f, A&&... a) const {
        bug_raw(std::format(f, std::forward<A>(a)...));
        return nullptr;
    }
    template <class... A>
    bool bug_false(std::format_string<A...> f, A&&... a) const {
        bug_raw(std::format(f, std::forward<A>(a)...));
        return false;
    }
    template <class... A>
    mlir::Value bug_value(std::format_string<A...> f, A&&... a) const {
        bug_raw(std::format(f, std::forward<A>(a)...));
        return {};
    }
    // ── #103: THE PRINTF ADAPTER ONTO THE SAME SINK ─────────────────────
    // Not a second channel: it formats and calls `bug_raw`, so a message sent
    // here is counted, logged, `internal:`-marked and enforced exactly like one
    // sent through `bug()`. It exists because the 40 raw
    // `std::fprintf(stderr, "mlir_gen: …")` malfunction reports this round
    // converts were written in printf spelling with printf arguments
    // (`%.*s` + int/ptr pairs, `.c_str()` everywhere), and hand-translating 40
    // format strings to `std::format` is 40 chances to change a message, swap
    // two arguments or lose a specifier — in a round whose whole subject is
    // that this channel cannot be trusted. The message text is preserved
    // byte-for-byte; only the prefix and the trailing newline move to the sink.
    __attribute__((format(printf, 2, 3)))
    void bug_printf(const char* fmt, ...) const {
        va_list ap; va_start(ap, fmt);
        va_list ap2; va_copy(ap2, ap);
        int n = std::vsnprintf(nullptr, 0, fmt, ap);
        va_end(ap);
        std::string msg;
        if (n > 0) { msg.resize(size_t(n)); std::vsnprintf(msg.data(), size_t(n) + 1, fmt, ap2); }
        else       { msg = fmt; }
        va_end(ap2);
        bug_raw(std::move(msg));
    }
    __attribute__((format(printf, 2, 3)))
    std::nullptr_t bug_printf_null(const char* fmt, ...) const {
        va_list ap; va_start(ap, fmt);
        va_list ap2; va_copy(ap2, ap);
        int n = std::vsnprintf(nullptr, 0, fmt, ap);
        va_end(ap);
        std::string msg;
        if (n > 0) { msg.resize(size_t(n)); std::vsnprintf(msg.data(), size_t(n) + 1, fmt, ap2); }
        else       { msg = fmt; }
        va_end(ap2);
        bug_raw(std::move(msg));
        return nullptr;
    }
    // ── #103: REGISTRATION FAILURE IS ROUND-AWARE ───────────────────────
    // `register_struct` runs in every metaprog fixpoint round as well as in the
    // final gen. A metaprog round's program is a SNAPSHOT the metaprog has not
    // finished emitting into (#61), and mlir_gen.cpp's caller already DEFERS a
    // failed registration in that case rather than refusing — so the message
    // printed from inside register_struct was describing a decision the caller
    // had already declined to make. MEASURED 2026-08-22 over the four fixtures
    // that emitted this shape (ctr_leaf_family_spelling,
    // ctr_vec_leaf_family_spelling, typeof_container_hand_written_state,
    // typeof_container_field_admit): the FINAL gen — the one whose module
    // becomes the object file — asks the same question over the same types and
    // answers CLEAN, 0 lines, in every one of them. The recoverability is
    // therefore established by re-running the identical check at the point the
    // object is built, not by "the tests still pass".
    // The metaprog-round line is NOT silenced and NOT env-gated: it is printed
    // every time, spelled `warning:` and naming the round, so the channel gets
    // LOUDER here, not quieter. The final gen routes to the R2 sink and fails.
    template <class... A>
    bool struct_reg_fail(std::format_string<A...> f, A&&... a) const {
        if (metaprog_round_) {
            std::fprintf(stderr,
                "mlir_gen: warning: metaprog round — deferred, not refused: %s\n",
                std::format(f, std::forward<A>(a)...).c_str());
            return false;
        }
        return bug_false(f, std::forward<A>(a)...);
    }

    // Is the program being compiled RIGHT NOW listed in the R2 ledger?
    //
    // `LOGOS_MLIRGEN_BUG_LEDGER` names the ledger FILE; it does not grant an
    // excuse. That distinction is the whole point: a boolean env var is a
    // global off-switch, and it also forces the excused set to be hand-listed
    // wherever the variable is set — a second copy of a population that already
    // exists as an artifact. Here the artifact decides, so exporting the
    // variable buys nothing for a program the ledger does not name.
    //
    // Ledger row: `<test-base> <count> <repo-relative path, no .logos>`; `#`
    // starts a comment. Only column 3 is read — the count is re-measured by
    // logos_00_mlir_gen_bug_ledger, which is where a count belongs.
    bool bug_ledgered_here() const {
        const char* lp = std::getenv("LOGOS_MLIRGEN_BUG_LEDGER");
        if (!lp || !lp[0] || main_source_.empty()) return false;
        std::FILE* f = std::fopen(lp, "r");
        if (!f) {
            // A named-but-unreadable ledger is a broken invocation, not a
            // licence: say so and fail closed.
            std::fprintf(stderr,
                "mlir_gen: LOGOS_MLIRGEN_BUG_LEDGER='%s' cannot be opened —"
                " the exclusion is REFUSED\n", lp);
            return false;
        }
        bool hit = false;
        for_each_line(f, [&](std::string_view sv) {
            if (auto h = sv.find('#'); h != std::string_view::npos) sv = sv.substr(0, h);
            // third whitespace-separated column
            size_t col = 0, i = 0;
            std::string_view path;
            while (i < sv.size()) {
                while (i < sv.size() && std::isspace(static_cast<unsigned char>(sv[i]))) ++i;
                size_t b = i;
                while (i < sv.size() && !std::isspace(static_cast<unsigned char>(sv[i]))) ++i;
                if (i > b && ++col == 3) { path = sv.substr(b, i - b); break; }
            }
            if (path.empty()) return true;
            // The ledger stores a repo-relative path with no extension; the
            // compiler is handed whatever the caller typed. Suffix-match on
            // "<path>.logos" so both an absolute and a relative invocation
            // resolve, and a shorter path can never match a longer one by
            // accident (the '/' before the match is required).
            std::string want = std::string(path) + ".logos";
            if (main_source_.size() >= want.size() &&
                main_source_.compare(main_source_.size() - want.size(), want.size(), want) == 0 &&
                (main_source_.size() == want.size() ||
                 main_source_[main_source_.size() - want.size() - 1] == '/'))
                hit = true;
            return !hit;
        });
        std::fclose(f);
        return hit;
    }

    bool register_struct(lir_view::StructView sd);
    void register_tagged_enum(lir_view::EnumView ed);
    uint64_t variant_payload_bytes(lir_view::EnumVariantView v);

    // ── Unified in-memory layout ─────────────────────────────────────────────
    // THE single source of truth for the {size, alignment} of any Logos type,
    // matching the non-packed LLVM aggregate layout codegen emits. sizeof /
    // alignof / enum payload bytes / variant footprint / DST field offsets /
    // inline-copy strides all DERIVE from this — add a type kind to the one
    // switch and every size/align query follows.
public:
    // ONE {size, align} type across the engines — `layout::L` — so a layout
    // crosses an engine boundary without a conversion that could reorder or
    // drop a field. The composition rules that build it live in layout_law.hpp.
    using Layout = logos::compiler::layout::L;
private:
    // TRUE iff the type still carries something mono refuses to instantiate
    // (TypeVar / Error / AssocType / ConstVar / …). Such a type has no instance
    // by construction, so "no definition registered" means something different
    // about it than it does about a concrete one — see `layout_of`'s Struct case.
    bool type_has_unresolved_residue(TypeRef t, int depth = 0);
    bool type_has_failed_projection(TypeRef t, int depth = 0);
    bool type_mentions_never(TypeRef t, int depth = 0);
    // True while lowering a body whose own signature carries unresolved
    // residue (TypeVar / Error / AssocType) — see gen_fn_body. Template
    // residue, not an instance; the R2 silent-drop guards do not apply.
    bool cur_fn_has_residue_ = false;
    uint32_t cur_stmt_line_ = 0;   // source line of the statement being lowered (0 = synthetic)
    Layout layout_of(TypeRef t, std::unordered_set<std::string>& seen);
    Layout layout_of(TypeRef t) { std::unordered_set<std::string> s; return layout_of(t, s); }
    // `layout_of`'s Struct case, keyed by the DEFINITION instead of a TypeRef —
    // so verify_layout_engines can ask the TypeRef engine about a registered
    // struct without synthesising a TypeRef for it.
    Layout struct_def_layout(lir_view::StructView sv,
                             std::unordered_set<std::string>& seen);
    // `layout_of`'s Enum case, split out for the same reason — and so the ONE
    // decision (`layout::enum_layout`) has ONE caller in this engine.
    Layout enum_def_layout(const std::string& ename, TypeRef t);
    // ⚠ WHEN `layout_of` MAY WRITE ITS ANSWER TO THE CROSS-ENGINE LEDGER.
    //
    // sema and mono have FINISHED when they answer, so every answer they give
    // is an answer the compiler acted on. `layout_of` is different: it is asked
    // DURING registration, and Pass 0 registers structs before enums on
    // purpose (`register_tagged_enum` needs the struct table), so a struct field
    // of type `Option<i64>` is sized while `tagged_enums_` is still empty and
    // gets the C-like fallback. That answer is discarded — the enum bodies are
    // set afterwards and the struct bodies rebuilt — but it is still an ANSWER,
    // and a ledger that keeps the first one per key would compare a number the
    // compiler never used and report a disagreement about nothing.
    //
    // So this engine's row is measured at ONE defined moment: inside
    // `verify_layout_engines`, when every registry is complete — which is the
    // same moment, and the same call, the A-vs-C arm has always used.
    bool layout_ledger_open_ = false;
    // THE ENGINE-AGREEMENT GATE. Compares, for every registered struct type,
    // the TypeRef engine (layout_of), the MLIR-type engine (mlir_abi_size) and
    // `llvm::DataLayout` on the mirrored llvm::Type — the layout the object is
    // actually emitted with. A disagreement is a hard compile error naming the
    // type and both answers; it is not allowed to become a wrong program. Runs
    // on every compile. Set `LOGOS_VERIFY_LAYOUT=1` to print what it observed.
    void verify_layout_engines();
    // True iff T is "Freeze" (Rust): NO interior mutability in its own
    // transitively-inline bytes — no `logos.lang.cell.UnsafeCell` reachable
    // through fields/payload/elements WITHOUT crossing a pointer/reference.
    // Pointers STOP the recursion (a `&UnsafeCell`/`*UnsafeCell` field keeps the
    // container Freeze; that is why Arc/Rc stay Freeze). CONSERVATIVE: unknown /
    // unresolvable types return FALSE (not-Freeze) so we never wrongly emit
    // readonly/noalias on `&T`. Sound basis for shared-ref attributes (Slice C).
    bool type_is_freeze(TypeRef t, std::unordered_set<std::string>& seen);
    bool type_is_freeze(TypeRef t) { std::unordered_set<std::string> s; return type_is_freeze(t, s); }
    // {size,align} of a type as an AGGREGATE MEMBER (struct field / tuple
    // element / enum payload field): every member is inline at its by-value
    // layout (layout_of) — a fat pointer (slice, str, closure, dyn, custom-DST
    // reference) as its 16-byte pair, a struct/enum/array/tuple at its full
    // footprint.
    Layout aggregate_member_layout(TypeRef m, std::unordered_set<std::string>& seen);
    // {size, align} of one variant's payload (struct/tuple of its fields) —
    // both the enum's payload_bytes and payload_align derive from this.
    Layout variant_payload_layout(lir_view::EnumVariantView v);
    // Both payload rules over a declaration's variants (layout_law EnumPayload).
    logos::compiler::layout::EnumPayload enum_payload_of(lir_view::EnumView ed,
                                                         std::optional<Layout> backing);
    // Describe ONE enum-variant payload type for `layout::classify_niche`.
    // The engine answers only what is representation-specific (is this a
    // `#[non_null]` 8-byte wrapper? what does its pointee align to?); the
    // eligibility DECISION is the shared law's.
    logos::compiler::layout::ArmDesc niche_arm_desc(TypeRef t);
    // `layout::nonnull_word` over mlir-gen's registry: the offset of a never-null word inside `t`, or -1.
    int nonnull_word_(TypeRef t);
    // The niche of one registered tagged enum (`layout::classify_niche` over its variants).
    void classify_enum_niche_(TaggedEnumInfo& info);
    // Every tagged enum's niche, again, each after the enums its payloads hold by value.
    void finalize_enum_niches_(const LProgram& prog);
    // ADR 0055 D2: the metadata of a pointer to `t`, by the layout law over `struct_tail_`, the last field
    // of the struct instance `t` names (a custom-DST pointer names its pointee's; fields substituted; null: none).
    logos::compiler::layout::Meta pointee_meta_(TypeRef t);
    logos::compiler::layout::Meta dst_ptr_meta_(TypeRef t);
    TypeRef struct_tail_(TypeRef t);
    lir_view::StructView struct_instance_(TypeRef t);   // invalid: none

    // ── RefRepr — reference-representation registry (Phase 0 scaffold) ────────
    // Consolidates the ~50 per-kind switches that hardcode how a reference-like
    // type is laid out (storage) and manipulated (compute). Phase 0 reproduces
    // CURRENT behavior and is NOT YET ROUTED into the codegen sites (dead code);
    // later phases migrate the sites to dispatch through these descriptors.
    // See docs/internals/ref-repr-design.md.
    enum class RefReprKind {
        NotARef,        // not a reference-like type
        ThinPtr,        // *T / &T / &mut T / fn-ptr — 8B thin pointer
        FatDyn,         // &dyn / TraitObject — {data,vtable} 16B
        FatCustomDst,   // `&[T]` / `&str` / `*const [T]` / &CustomDst (ADR 0055 D1) — {data,meta} 16B
        FatZoneMut,     // &mut T for a #[zone_mut] type — {data, zone=*mut WritZone}
                        // 16B, returned by value (like FatCustomDst). The zone (allocator)
                        // rides the &mut so grow methods reach it from &mut self.
        RelOffset,      // self-relative pointer — storage = i64 byte offset from
                        // the slot's own address; compute = absolute thin ptr.
                        // materialize = slot + load_i64(slot); lower = store(slot,
                        // target − slot). The writ / #[rel_ptr] zoned pointer.
    };
    // Classify a reference-like TypeRef into its repr kind (NotARef otherwise).
    RefReprKind ref_repr_of(TypeRef t);
    // A value stored as an inline 16-byte pair in a field, element or slot, whose
    // value is the slot's address: `&[T]`/`&str`, `&dyn`/Box<dyn>, a closure, a
    // custom-DST reference that is not #[self_describing] (ADR 0052 D1).
    bool fat_pair_value_(TypeRef t) {
        switch (ref_repr_of(t)) {
        case RefReprKind::FatDyn: case RefReprKind::FatCustomDst: return true;
        default: return false;
        }
    }
    // An indexed FIELD whose slot holds a POINTER to the elements: a raw
    // `*T`, or a thin `&[T; N]` / `&mut [T; N]` (`h.p[i]` with `p: &mut [i64;
    // 3]` indexed the field's own 8 bytes: garbage read, lost write).
    std::pair<mlir::Value, mlir::Type> field_index_base_(lir_view::EFieldReadView frv, TypeRef field_t, TypeRef elem_t);
    bool field_holds_array_ptr_(TypeRef t) {
        if (!t) return false;
        if (t.kind() == LogosType::Kind::Ptr) return true;
        return (t.kind() == LogosType::Kind::Ref || t.kind() == LogosType::Kind::MutRef) &&
               t.pointee() && TypeRef(t.pointee()).kind() == LogosType::Kind::Array &&
               ref_repr_of(t) == RefReprKind::ThinPtr;
    }
    // The EFFECTIVE repr of a struct field: like ref_repr_of(field_type), but a
    // thin pointer field inside a #[zoned2] struct stores SELF-RELATIVE (RelOffset)
    // — the untagged zoned-reference case (ref-repr-design §6). `owner_key` is the
    // field's containing-struct key (all_struct_defs_ key).
    RefReprKind field_repr(const std::string& owner_key, TypeRef field_type);

    // Recover the tail length of a #[self_describing] DST from its THIN header
    // pointer by calling the struct's `dst_len(*const Self)` with `thin_ptr`.
    // The in-band metadata of a thin self_describing DstRef (whose physical value
    // IS the header pointer); the thin counterpart of repr_meta. Returns an i64.
    // `dstref_t` is the DstRef type (carries the struct name). ref-repr §6.
    mlir::Value emit_dst_len(mlir::Value thin_ptr, TypeRef dstref_t);

    // `ref v` / `ref mut v` pattern-binding classifier — single source for the
    // (formerly three) enum-payload binding loops. Given the SEMA-assigned
    // binding type (payload wrapped in N Ref layers) and the payload's own
    // type, returns true when the binding should bind the slot ADDRESS (a
    // borrow), and sets `added_depth` = indirection layers ADDED by `ref` on
    // top of the payload's own THIN-ref layers. Fat-ref payloads
    // (`&dyn`/`&[T]`/`&str`/closure) return false so their dedicated inline-
    // fat handlers own the 16-byte layout. See mlir_gen_stmt.cpp.
    bool ref_bind_kind(TypeRef binding_type, TypeRef payload_type,
                       int& added_depth);
    // Compute representation (the SSA value type). Today uniformly a thin pointer
    // (the fat pair lives in storage; the value is a pointer to it).
    mlir::Type  repr_value_type(RefReprKind k);
    // Storage representation (the in-field / in-element slot LLVM type).
    mlir::Type  repr_storage_type(RefReprKind k);
    // Storage {size, align}.
    Layout      repr_storage_layout(RefReprKind k);
    // By-VALUE return ABI of a reference. A separate axis from storage_type:
    // dyn/slice fat pairs are returned by value as their 16B storage (the
    // A3/A4 slice/dyn-return-by-value leak fix — a ptr-to-local would dangle),
    // whereas closures and custom-DST refs are returned as their 8B by-pointer
    // value (storage owned by the callee escape path / caller slot, not
    // materialized in the return). Thin refs return their 8B value. NotARef →
    // nullptr (caller falls through to logos_to_mlir for non-reference returns).
    mlir::Type  repr_return_type(RefReprKind k);
    // Extract the data / metadata half of a reference value (compute form).
    // Thin: data = the value itself, no metadata (meta returns null). Fat: load
    // field 0 / field 1 of the {data, meta} pair the value points at (mirrors
    // slice_ptr / slice_len).
    mlir::Value repr_data(RefReprKind k, mlir::Value v);
    mlir::Value repr_meta(RefReprKind k, mlir::Value v);
    // Construct a reference value from its data + metadata halves (from_raw_parts).
    // Thin: the value IS the data pointer. Fat: spill a {data, meta} pair to an
    // alloca and return its address (meta stored as vtable-ptr for FatDyn, else
    // an i64 length). Mirrors slice_lit.
    mlir::Value repr_construct(RefReprKind k, mlir::Value data, mlir::Value meta);

    // STORAGE <-> COMPUTE conversion — the heart of the storage/compute split,
    // made first-class so a future repr (a self-relative `zoned T`, whose
    // conversion is offset±anchor, not identity) plugs in as just a new pair of
    // these. Today every repr's conversion is trivial:
    //   materialize(slot)  — storage slot  -> compute value. Thin: load the 8B
    //     ptr. Fat (always-16B pair): the value IS the storage address (the
    //     by-pointer fat value convention) -> return slot. NOTE: FatDyn shares
    //     the 16B form but some sites carry a dyn value as a by-value aggregate
    //     instead of a slot address; those sites keep their own handling and do
    //     NOT route here (the dyn value-convention is context-dependent).
    //   lower(val, slot)   — compute value -> storage slot. Thin: store the 8B
    //     ptr. Fat: memcpy the 16B pair (val is a ptr to the source pair).
    mlir::Value repr_materialize(RefReprKind k, mlir::Value slot);
    void        repr_lower(RefReprKind k, mlir::Value val, mlir::Value slot);

    // F3 (§8): storage↔compute bridge for a `#[zoned2]` niche enum (the
    // compiler-owned wa_materialize/wa_lower). `slot` is the at-rest word
    // (Ref arm self-relative, anchor = slot); the value is a by-pointer enum
    // (ptr to a fresh alloca holding the word with the Ref arm absolute).
    mlir::Value zoned_enum_materialize(mlir::Value slot);
    void        zoned_enum_lower(mlir::Value val, mlir::Value slot);
    // True iff `t` is a tagged enum carrying the `#[zoned2]` (zoned) marker —
    // i.e. its Ref arm is stored self-relative at-rest. Returns the TaggedEnumInfo
    // (or nullptr) so callers can reuse it.
    const TaggedEnumInfo* zoned_niche_enum_info(TypeRef t);

    // True iff `t` is a DstRef to a #[self_describing] DST — PHYSICALLY THIN (8B,
    // pointer straight to the header; tail length recovered in-band via dst_len).
    // The discriminator routing data/len-extraction + repr/store/access onto the
    // thin path. See docs/internals/self-describing-dst-thin-ref.md.
    bool dstref_pointee_self_describing(TypeRef t);
    bool dst_ptr_(TypeRef t);
    bool fat_dst_(TypeRef t);

    // Enum representation access — the SINGLE chokepoint for the tagged-enum
    // memory layout, so niche-packing (Phase 3.5) becomes a localized change
    // rather than an edit across every construct/match/drop site. Today every
    // tagged enum is `{ i32 disc @field0, payload @field1 }` and these just GEP
    // those fields; a niche-packed enum will instead encode/decode the
    // discriminant in an invalid bit-pattern of the payload here.
    //   enum_payload_ptr — address of the payload area for `enum_addr`.
    //   enum_store_disc  — write the discriminant for variant `disc`.
    //   enum_load_disc   — read the discriminant: i32, or a declared wider tag's own width.
    mlir::Value enum_payload_ptr(mlir::Value enum_addr, const TaggedEnumInfo& info);
    void        enum_store_disc(mlir::Value enum_addr, const TaggedEnumInfo& info,
                                int64_t disc);
    // Store a RUNTIME discriminant value (not a compile-time constant) — used by
    // the "untyped None reassign" paths where the disc is an i32 SSA value. For
    // a niche-packed enum this has no statically-known variant, so it is only
    // valid on a non-niche `{disc,payload}` enum (asserted there).
    void        enum_store_disc_value(mlir::Value enum_addr, const TaggedEnumInfo& info,
                                      mlir::Value disc_val);
    mlir::Value enum_load_disc(mlir::Value enum_addr, const TaggedEnumInfo& info);
    // The address of a null-pointer niche's word: `enum_addr` + `niche.null_off`.
    mlir::Value niche_word_addr_(mlir::Value enum_addr, const TaggedEnumInfo& info);

    // Byte size (= layout_of(t).size). Thin wrapper kept for existing callers.
    uint64_t logos_abi_byte_size(TypeRef t,
                                  std::unordered_set<std::string>& seen) {
        return layout_of(t, seen).size;
    }

    // i64 byte-size CONSTANT of a Logos type, from the unified layout. Use this
    // for value-copy memcpy sizes instead of `mlir::DataLayout::getTypeSize` —
    // at mlir-gen time the module has no target datalayout, so MLIR's DataLayout
    // PACKS aggregates (drops inter-field padding) and under-copies (e.g. an
    // {i32, i64}/enum payload-at-offset-8 copied as 12 bytes loses 4 bytes).
    // THE SLOT-SIZE SENSOR (#80). Every value-copy rebind arm in gen_assign
    // memcpy's N bytes into a local's slot on the ASSUMPTION that the slot was
    // allocated at the value's storage size. That assumption was silently false
    // for every deferred-init fat local (`let v: str;` allocated 8 bytes, the
    // rebind wrote 16) and the overflow landed on the NEXT local — a stack
    // overwrite with no diagnostic. Where the destination is a local alloca we
    // can SEE the allocated type: a slot smaller than the copy is a compiler
    // malfunction, reported as one. Non-alloca destinations (params, GEPs into
    // aggregates, globals) are not decided here and stay silent.
    //
    // MEASURED, and the reporting arm is PINNED. Over the whole fixture corpus
    // (4 473 programs, 399 of them reaching a call site) and a full
    // stdlib+examples build the guard is ASKED 45 494 times — 17 113 + 28 381 —
    // and `have` equalled `want` on every single one, with no struct-key miss
    // anywhere (recipe: a temporary fprintf on this line and at the
    // `struct_types_` lookup in place_slot_type, then the two sweeps). So the
    // report itself is unreachable from correct codegen, which is the point of
    // a sensor and also the thing that makes a "green" here worthless. The arm
    // is executed by `fail/mlirgen_slot_fits_sensor`, through the name-scoped
    // fault injection in `declare_local_place` (a local named
    // `__slotfit_canary*` gets the pre-#80 8-byte handle slot); delete the
    // injection and that fixture goes green-by-silence, which is exactly the
    // failure it exists to make visible.
    void check_slot_fits(mlir::Value slot, uint64_t bytes,
                         std::string_view what, std::string_view name) const {
        if (!slot) return;
        auto al = slot.getDefiningOp<mlir::LLVM::AllocaOp>();
        if (!al) return;
        auto et = al.getElemType();
        if (!et) return;
        uint64_t have = mlir_abi_size(et);
        if (have >= bytes) return;
        bug("assignment to '{}' copies {} bytes of {} into a {}-byte slot — "
            "the slot was allocated from a different type than the value's "
            "storage type", name, bytes, what, have);
    }
    // Fault injection for `place_slot_type`'s two DECLINE arms (the null type
    // and the struct-key miss). Both report a compiler malfunction, so correct
    // codegen cannot reach either — and an unexecutable report is exactly the
    // green nobody ran that `check_slot_fits` was caught being. Set only inside
    // `declare_local_place` for a local whose name starts with
    // `__slotdecline_canary`, and cleared on the next statement; pinned by
    // `fail/mlirgen_place_slot_decline`.
    bool slot_decline_canary_ = false;
    mlir::Value size_const(TypeRef t) {
        return builder_.create<mlir::LLVM::ConstantOp>(
            loc_, builder_.getI64Type(),
            builder_.getI64IntegerAttr((int64_t)layout_of(t).size));
    }

    // Resolve a tagged enum name from the expression type (handles generic enums).
    const TaggedEnumInfo* resolve_tagged_enum(const std::string& name, TypeRef type);

    // Build the LLVM struct type for a variant's payload, using the INLINE
    // aggregate type (not the collapsed `ptr`) for struct/tuple payload fields.
    // The constructor memcpy's aggregate payload fields inline (their full ABI
    // byte size), so the payload struct type used for field GEPs must reserve
    // the same inline footprint — otherwise a field after an aggregate (e.g.
    // the `z` in `C(T2, i64)`) lands at the wrong offset and aliases the
    // aggregate's bytes. Pass `vp.field_types` collapsed for scalar fields.
    mlir::LLVM::LLVMStructType variant_payload_struct(
        const TaggedEnumInfo::VariantPayload& vp);

    // Build the anonymous LLVM struct type for a tuple.
    mlir::Type tuple_llvm_type(TypeRef t);
    // ADR 0053 D1: a closure is the anonymous struct of its captures, an
    // aggregate on the tuple path (its LLVM type is tuple_llvm_type's, its
    // value the address of its storage); its elements are the capture fields.
    static bool tuple_like_(TypeRef t) {
        return t && (t.kind() == LogosType::Kind::Tuple || t.kind() == LogosType::Kind::Closure);
    }
    static std::vector<TypeRef> tuple_like_elems_(TypeRef t) {
        return t.kind() == LogosType::Kind::Closure ? t.closure_captures() : t.tuple_elems();
    }

    // Slice LLVM type: { ptr, i64 }
    mlir::Type slice_llvm_type();

    // Trait-object fat pair: { data_ptr, vtable_ptr }, 16-byte value-repr.
    mlir::Type dyn_llvm_type();

    // ── Vtable / dyn ─────────────────────────────────────────────
    void emit_trait_vtables(mlir::ModuleOp mod, const LProgram& prog);
    void emit_tag_dispatch_tables(mlir::ModuleOp mod, const LProgram& prog);
    // §6.2 statics (S25): emit one llvm.mlir.global per `static [mut]` item
    // and a @__logos_static_init that runs each initializer into its global
    // address at program startup (called from main's prologue, Pass 3).
    void emit_static_globals(mlir::ModuleOp mod, const LProgram& prog);
    bool has_static_init_ = false;  // set by emit_static_globals if any non-
                                    // extern static needs runtime init
    // A static's initializer runs once, in __logos_static_init, and what it
    // borrows lives as long as the static (rustc extends a static initializer's
    // temporaries to 'static): there a slot is a module global, not the frame.
    mlir::Block* static_init_entry_ = nullptr;
    int          static_init_slots_ = 0;
    mlir::Value static_init_slot_(mlir::Type elem_type, int64_t count) {
        auto mod = static_init_entry_->getParentOp()->getParentOfType<mlir::ModuleOp>();
        mlir::Type ty = count == 1 ? elem_type : mlir::LLVM::LLVMArrayType::get(elem_type, count);
        std::string sym = "__logos_static_init$slot" + std::to_string(static_init_slots_++);
        mlir::OpBuilder::InsertionGuard guard(builder_);
        builder_.setInsertionPointToEnd(mod.getBody());
        auto g = builder_.create<mlir::LLVM::GlobalOp>(loc_, ty, /*isConstant=*/false, mlir::LLVM::Linkage::Private,
                                                       sym, mlir::Attribute{}, /*alignment=*/0);
        builder_.setInsertionPointToStart(builder_.createBlock(&g.getInitializerRegion()));
        builder_.create<mlir::LLVM::ReturnOp>(loc_, mlir::ValueRange{builder_.create<mlir::LLVM::ZeroOp>(loc_, ty)});
        builder_.setInsertionPointToStart(static_init_entry_);
        return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), sym);
    }
    // #438: `trait_pkg` is the package of the dispatched trait, taken from the
    // trait-object TYPE (which carries it since step 7). Empty ⇒ the lookup
    // falls back to the bare `<trait>::<type>` key, as an archive without the
    // package does.
    mlir::Value build_inline_vtable(std::string_view trait_name,
                                     std::string_view type_name,
                                     TypeRef concrete_ty = {},
                                     std::string_view trait_pkg = {},
                                     const std::vector<TypeRef>& trait_args = {});
    // Ensure the `[N x ptr]` vtable global for (trait, type) exists (placeholder
    // + recorded spec) and return its symbol; "" if no methods are registered.
    // build_inline_vtable = ensure_vtable_global + AddressOf. Recurses to build
    // each supertrait's vtable global for the stored super-vtable-pointer slots.
    std::string ensure_vtable_global(std::string_view trait_name,
                                     std::string_view type_name,
                                     TypeRef concrete_ty,
                                     std::string_view trait_pkg = {},
                                     const std::vector<TypeRef>& trait_args = {});
    // Build a fat {data,vtable} pair. `heap=false` (default) → stack alloca:
    // used for borrow `&dyn`/`&mut dyn` (value-fat-pair model; no leak). The
    // CONSUMER copies the 16 bytes when it escapes (struct field / array /
    // Vec<&dyn> / by-value return). `heap=true` → malloc(16): used for OWNING
    // `Box<dyn>` and raw `*const/*mut dyn` handles, whose single-word handle is
    // stored/escapes (Vec<Box<dyn>>, persistent NodeARC.p) and survives via the
    // heap slot (Box<dyn>'s drop frees it).
    mlir::Value coerce_to_dyn(mlir::Value data_ptr, std::string_view trait_name,
                               std::string_view src_type_name,
                               TypeRef concrete_ty = {},
                               std::string_view trait_pkg = {},
                               const std::vector<TypeRef>& trait_args = {},
                               std::source_location sl = std::source_location::current());
    // G168-A: unsize-coerce a concrete `Box<Concrete>` / `&Concrete` / struct
    // value into a fat `{data,vtable}` handle when the destination SLOT is a
    // trait object (`dyn`/`Box<dyn>`/`&dyn`) but the VALUE is still concrete —
    // e.g. an enum-variant payload typed `Box<dyn>` constructed from a
    // `Box<Concrete>`. No-op when not applicable or already a trait object.
    mlir::Value coerce_value_to_dyn_if_needed(mlir::Value val, TypeRef slot_lt,
                                              TypeRef val_lt,
                                              std::source_location sl = std::source_location::current());
    mlir::Value gen_dyn_dispatch(lir_view::EMethodCallView v, TypeRef ret_logos_type);
    mlir::Value gen_tagged_dispatch(lir_view::EMethodCallView v, TypeRef ret_logos_type);
    // Normalise a `&dyn Trait` expression to a POINTER to its 16-byte
    // {data,vtable} storage (the receiver-navigation shared by vtable dispatch
    // and the `__dyn_data__` / `__dyn_vtable__` reconstruction intrinsics).
    // Value-fat-pair model: handles a dyn-let / &dyn param (scope_ holds the
    // storage pointer directly), an alloca-backed `&(&dyn)` (load once), and a
    // by-value fat pair (spill). Returns null on failure.
    mlir::Value dyn_storage_ptr(lir_view::ExprRef recv_ref);

    // ── heap (ADR 0056 D3): the `__logos_*` shims, declared as rustc declares `__rust_alloc` ──
    void mark_heap_shim_(mlir::func::FuncOp f);
    void call_dealloc_(mlir::Value ptr, mlir::Value size, mlir::Value align);
    // {size, align} of the pointee `t` under its metadata `meta` (i64; a null `t` is `dyn`): rustc's
    // `size_and_align_of_dst`.
    std::optional<std::pair<mlir::Value, mlir::Value>> size_align_of_val_(TypeRef t, mlir::Value meta, int depth = 0);
    // A Box's block of pointee `t` (`meta`: its length or vtable, if unsized); none when it is zero-sized.
    void free_box_block_(mlir::Value ptr, TypeRef t, mlir::Value meta = {});
    mlir::Value sizeof_struct(mlir::LLVM::LLVMStructType struct_type);

    // Cheap allocation-free replacement for `type_str(t) == "AnyVal"`.
    // The old form materialised an std::string for every check; this fires
    // in hot paths (make_fn_type, logos_to_mlir) where stdlib's 3500+
    // forward_declare calls each do several checks per fn. AnyVal is
    // declared `#[zoned] struct` so its kind is ZonedStruct, not Struct —
    // the type_str-based check matched both because type_str renders the
    // struct_name for both kinds.
    static bool is_anyval(TypeRef t) noexcept {
        if (!t) return false;
        auto k = t.kind();
        if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct)
            return false;
        // pkg-CHECKED, mirroring the sema-side twin (task #99). AnyVal has no
        // declaration in any .logos; the compiler synthesises it un-packaged.
        // A user `struct AnyVal` carries its own package and must NOT be lowered
        // as an i32 — that read its i64 field as garbage, silently.
        return t.struct_name() == "AnyVal" && t.pkg_name().empty();
    }
    // pkg-CHECKED (task #99), the mlir twin of sema's `is_string_view`. The writ
    // capture path treats a StringView as a (ptr,len) pair and EXTRACTS fields 0
    // and 1 out of it; a user `struct StringView` of any other shape would have
    // had two arbitrary words read out of it and handed to writ_ctr_alloc_str.
    // Declared once tree-wide: stdlib/lang/writ/wstatic.logos:36, package
    // `logos.lang.writ.wstatic`.
    static bool is_stdlib_string_view(TypeRef t) noexcept {
        if (!t) return false;
        auto k = t.kind();
        if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct)
            return false;
        return t.struct_name() == "StringView" &&
               t.pkg_name() == "logos.lang.writ.wstatic";
    }

    // ── Function type from LFunction ─────────────────────────────
    mlir::FunctionType make_fn_type(lir_view::FunctionView fn);
    // Stamp type-derived LLVM parameter attributes (noundef/align/dereferenceable
    // on thin references, noalias on &mut) onto a freshly-created FuncOp. Arg
    // indices come from make_fn_type's recorded fn_param_arg_index_. See
    // docs/internals/param-attrs.md for the soundness gates.
    void apply_param_attrs(mlir::func::FuncOp f, lir_view::FunctionView fn);
    // When `is_binary_skip` is true, the FuncOp is created private so the
    // module ends up with a declaration-only entry (no body, matching the
    // archive-resident implementation).
    void forward_declare(mlir::ModuleOp mod, lir_view::FunctionView fn,
                          bool is_binary_skip = false);
    bool gen_function_body(mlir::func::FuncOp func, lir_view::FunctionView fn);
    // Bind one parameter's SSA argument and register its shape (function and
    // closure bodies alike).
    void bind_param(const std::string& pname, TypeRef ptype, mlir::Value arg, uint32_t slot);

    // ── Block ─────────────────────────────────────────────────────
    // Stage 3g.3: BlockRef / StmtRef in signatures so the dispatcher no
    // longer round-trips offset → C++ block ptr → offset via lblock_of.
    void gen_block(lir_view::BlockRef block);

    // ── Statements ────────────────────────────────────────────────
    void gen_stmt(lir_view::StmtRef stmt);

    void gen_stmt_kind(lir_view::SLetView v);
    void gen_stmt_kind(lir_view::SAssignView v);
    void gen_stmt_kind(lir_view::SReturnView v);
    void gen_stmt_kind(lir_view::SIfView v);
    void gen_stmt_kind(lir_view::SLoopView v);
    void gen_stmt_kind(lir_view::SBreakView v);
    void gen_stmt_kind(lir_view::SContinueView v);
    void gen_stmt_kind(lir_view::SFieldWriteView v);
    void gen_stmt_kind(lir_view::STupleWriteView v);
    void gen_stmt_kind(lir_view::SDerefFieldWriteView v);
    void gen_stmt_kind(lir_view::SIndexWriteView v);
    void gen_stmt_kind(lir_view::SFieldIndexWriteView v);
    void gen_stmt_kind(lir_view::SExprStmtView v);
    void gen_stmt_kind(lir_view::SBlockView v);
    void gen_stmt_kind(lir_view::SDropView v);
    // G158-4: recursively drop a value of type `ty` located at `value_ptr`
    // (struct → user drop + fields; tuple → elements; enum → variant-switched
    // payload; array → each element; ref/ptr/scalar → nothing). Handles
    // arbitrary nesting (array-of-struct, struct-with-array-field, …).
    // DROP GLUE IS: RUN `Drop::drop`, THEN DROP THE FIELDS — AT EVERY DEPTH
    // (`@rule intrinsic.drop.owner-drops-fields-after-user-drop`; owner decision
    // 2026-09-08, Rust-canonical). The old `top_level` parameter selected
    // between that and "a nested value's user drop consumes its own fields and
    // the call site stops"; the second reading is retired, because a
    // `Drop::drop` body may not move a sub-value of `self` out at all (E0509).
    // `run_user_drop=false` is NOT that old behaviour: it says the CALLER HAS
    // ALREADY EMITTED this value's user `Drop::drop` and only the field/payload
    // recursion is wanted — the scope-exit arm, which runs `drop_fn` itself.
    // skip_paths (T1-10/B78): dotted paths RELATIVE to this value whose
    // sub-values were moved out — an exact segment match skips that
    // child entirely; a deeper path recurses with the stripped remainder
    // so only the moved leaf is suppressed and its siblings still drop.
    void gen_drop_value(mlir::Value value_ptr, TypeRef ty, bool run_user_drop = true,
                        const std::set<std::string>* skip_paths = nullptr);
    // ADR 0055 D6: drop the place of type `t` at `data` (`meta`: an unsized `t`'s metadata) by its metadata.
    void gen_drop_in_place_(mlir::Value data, TypeRef t, mlir::Value meta, const std::set<std::string>* skips = nullptr);
    bool value_needs_drop_in_place_(TypeRef t);   // whether that drop does anything
    // Codegen-side "does a value of this type own anything droppable" — mirrors
    // sema's has_droppable_fields; gates gen_drop_value recursion to avoid empty
    // GEP/loop emission for non-droppable members.
    bool value_needs_drop(TypeRef ty);
    // Index bounds (Rust's panic on `a[i]` out of range; A13/A7: a trap).
    // `len` is i64; the index is widened by its signedness, compared unsigned,
    // so a negative index traps too. The len sources: a static array type
    // (behind & too), a slice's {ptr, len} pair, an array alloca's LLVM type.
    void index_bounds_check(mlir::Value idx, TypeRef idx_t, mlir::Value len);
    mlir::Value array_len_of_type(TypeRef t, mlir::Value storage = nullptr);
    mlir::Value slice_len_of_pair(mlir::Value pair_ptr);
    mlir::Value array_len_of_alloca(mlir::Value base);
    // #123 — `#[no_auto_drop]` on the struct behind `ty` (see mlir_gen_stmt.cpp).
    bool type_is_no_auto_drop(TypeRef ty);
    void gen_stmt_kind(lir_view::SDerefWriteView v);
    void gen_stmt_kind(lir_view::SLetElseView v);
    void gen_stmt_kind(lir_view::SChainFieldWriteView v);

    void gen_let(lir_view::SLetView v);
    void gen_let_inner(lir_view::SLetView v);
    // -g: emit a DbgDeclare for a memory-backed local. Safe rule — only when the
    // slot is an AllocaOp whose element size == the variable's ABI size (rejects
    // ref aliases / SSA bindings). name's slot read from scope_.
    void emit_local_dbg_declare(std::string_view name, TypeRef ty, uint32_t line);
    // -g: emit DWARF info for a parameter. Aggregate-by-pointer args (struct/
    // enum/array arriving as ptr) → DbgDeclare(arg); scalar/pointer/by-value
    // args → DbgValue(arg). arg_no is 1-based.
    void emit_param_dbg_declare(std::string_view name, TypeRef ty,
                                mlir::Value arg, unsigned arg_no, uint32_t line);
    void gen_assign(lir_view::SAssignView v);
    void gen_return(lir_view::SReturnView v);
    void gen_if(lir_view::SIfView v);
    void gen_loop(lir_view::SLoopView v);
    void gen_break(lir_view::SBreakView v);
    void gen_continue();
    void gen_field_write(lir_view::SFieldWriteView v);
    void gen_deref_field_write(lir_view::SDerefFieldWriteView v);
    void gen_chain_field_write(lir_view::SChainFieldWriteView v);
    void gen_tuple_write(lir_view::STupleWriteView v);
    void gen_index_write(lir_view::SIndexWriteView v);
    void gen_field_index_write(lir_view::SFieldIndexWriteView v);
    // ADR 0030 S3.4: THE match door — every match (a match statement is an
    // expression statement of one, S3.4c); let-else is its one-arm spelling. See
    // mlir_gen_stmt.cpp.
    mlir::Value gen_match_door(lir_view::ExprRef scrut, const std::vector<lir_view::EMatchArmRef>& arms,
                               TypeRef type);
    mlir::Value match_scrut_place(lir_view::ExprRef e, mlir::Value v, TypeRef t);
    // ADR 0030 S3.3b: while a GUARDED arm enumerates its or-pattern
    // alternatives, the alternative each binding Or node stands for.
    std::unordered_map<const void*, size_t> or_choice_;
    void collect_binding_ors(lir_view::PatRef p, std::vector<std::pair<const void*, size_t>>& out);
    // An or-pattern's one storage per name, and the name's registration over it.
    mlir::Value shared_binding_alloca(TypeRef bty);
    void        register_shared_binding(const std::string& nm, mlir::Value slot, TypeRef bty);
    bool        match_arms_cover(const std::vector<lir_view::EMatchArmRef>& arms, TypeRef t);
    mlir::Value store_arm_result(mlir::Value val, mlir::Type rt);

    // ── Expressions ───────────────────────────────────────────────
    mlir::Value gen_expr(lir_view::ExprRef er);
    mlir::Value gen_expr_dispatch_(lir_view::ExprRef er);

    mlir::Value gen_expr_kind(lir_view::ELitIntView v,   TypeRef type);
    mlir::Value gen_expr_kind(lir_view::ELitFloatView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::ELitBoolView v,  TypeRef);
    mlir::Value gen_expr_kind(lir_view::ELitStrView v,   TypeRef);
    mlir::Value gen_expr_kind(lir_view::EVarRefView v, TypeRef type);
    mlir::Value gen_var_named(std::string name, TypeRef type);
    mlir::Value gen_lvalue_addr_named(const std::string& vn);
    // ADR 0029 S3.2 (bridge until R3): the closure body being lowered — its
    // captures' binding names and what each env field holds. An env
    // projection is lowered as the binding it denotes.
    std::vector<std::string> cur_env_caps_;
    // The key a closure body binds its capture i under (not an identifier a
    // program can spell).
    static std::string closure_cap_key(size_t i) { return std::string("\x01") + "cap" + std::to_string(i); }
    std::vector<int>         cur_env_reprs_;
    // The binding a place names: a VarRef's, or the capture an env projection
    // denotes (`EnvField{i}` of a field holding the value, `*EnvField{i}` of
    // one holding a reference). Empty otherwise.
    std::optional<std::string> var_name_of_(lir_view::ExprRef e) const {
        using C = lir_schema::expr::Code;
        if (!e) return std::nullopt;
        if (e.kind() == C::VarRef) return std::string(lir_view::EVarRefView{e}.name());
        if (e.kind() == C::EnvField) {
            const uint32_t i = lir_view::EEnvFieldView{e}.index();
            if (i < cur_env_caps_.size() && cur_env_reprs_[i] == 0) return cur_env_caps_[i];
            return std::nullopt;
        }
        if (e.kind() == C::Deref) {
            auto op = lir_view::EDerefView{e}.operand();
            if (op && op.kind() == C::EnvField) {
                const uint32_t i = lir_view::EEnvFieldView{op}.index();
                if (i < cur_env_caps_.size() && cur_env_reprs_[i] != 0) return cur_env_caps_[i];
            }
        }
        return std::nullopt;
    }
    // `e`'s kind as the place lowering sees it: an env projection that denotes
    // a capture is the binding's VarRef.
    lir_schema::expr::Code place_kind_(lir_view::ExprRef e) const {
        if (var_name_of_(e)) return lir_schema::expr::Code::VarRef;
        return e.kind();
    }
    mlir::Value gen_expr_kind(lir_view::EEnumLitView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EEnumLitDataView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EBinOpView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EUnaryView v, TypeRef);
    void trap_if_(mlir::Value cond);
    mlir::Value gen_expr_kind(lir_view::EAddrOfView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EAddrOfTempView v, TypeRef);
    // #92 const promotion — read-only static storage for `&<const expr>`.
    // Null iff the shape is outside const_promote::is_const_value.
    mlir::Value gen_promoted_const(lir_view::ExprRef e, TypeRef t);
    // An FnOnce closure body: before each return it calls its once-epilogue on
    // `self` — the glue that drops the by-value captures the body did not move
    // out (the consuming caller does not drop it). Empty outside one.
    std::string closure_once_sym_;
    mlir::Value closure_once_env_;
    mlir::Value closure_fnptr_thunk_(TypeRef closure_t);
    // ADR 0053 D3: the body function of a closure type, declared on first
    // use, and a direct call of it.
    mlir::LLVM::LLVMFuncOp closure_body_decl_(TypeRef closure_t, const FnSig& sig);
    mlir::Value call_closure_body_(TypeRef closure_t, const FnSig& sig, llvm::ArrayRef<mlir::Value> args);
    // ADR 0053 D4: a fn item's value is zero-sized (`fn_item_zst_`); its address,
    // where a fn pointer or a call needs it, comes from the item its TYPE names.
    mlir::Value fn_item_addr_(std::string name);
    mlir::Value fn_item_zst_() { return builder_.create<mlir::LLVM::ZeroOp>(loc_, fn_item_llvm_type_()); }
    mlir::Type fn_item_llvm_type_() { return mlir::LLVM::LLVMArrayType::get(builder_.getI8Type(), 0); }
    // ADR 0052 C3a: the Fn-family vtable slot `method` of a closure, fn item or
    // fn pointer (mono names it `$fnshim$<method>`), and the call of an object.
    std::string fn_trait_shim_(TypeRef self_t, std::string_view method);
    std::map<std::string, std::string> fn_shims_;
    mlir::Value gen_fn_object_call_(lir_view::EClosureCallView v, TypeRef type);
    mlir::Value call_fn_object_(mlir::Value pair, TypeRef obj_t, lir_schema::expr::CallMode mode,
                                const FnSig& sig, llvm::SmallVector<mlir::Value>& args);
    void emit_llvm_return_(mlir::ValueRange vals) {
        if (!closure_once_sym_.empty() && closure_once_env_)
            builder_.create<mlir::LLVM::CallOp>(loc_, mlir::TypeRange{},
                mlir::SymbolRefAttr::get(builder_.getContext(), closure_once_sym_),
                mlir::ValueRange{closure_once_env_});
        builder_.create<mlir::LLVM::ReturnOp>(loc_, vals);
    }
    // The static-storage type of a promotable aggregate and its constant value,
    // built inside a global's initializer region (undef + insertvalue).
    mlir::Type  promoted_llvm_type_(lir_view::ExprRef e, TypeRef t);
    std::string decode_str_lit_(std::string raw);
    llvm::APInt promoted_int_(lir_view::ExprRef e, unsigned width);
    std::string str_global_(const std::string& text);
    mlir::Value build_promoted_value_(lir_view::ExprRef e, TypeRef t, mlir::Type lty);
    // An enum value in static storage: its variant's payload built as a constant,
    // laid into a byte image (+ the pointers it holds, by offset), and the enum's
    // blob-typed storage read back out of the image.
    struct PromotedImage { std::vector<uint8_t> bytes; std::map<uint64_t, mlir::Value> ptrs; };
    mlir::Value build_promoted_enum_(lir_view::ExprRef e, TypeRef t, mlir::Type lty);
    bool promoted_image_(mlir::Value v, uint64_t off, PromotedImage& img);
    mlir::Value promoted_from_image_(const PromotedImage& img, uint64_t off, mlir::Type ty);
    mlir::Value promoted_packed_(const PromotedImage& img);
    mlir::Value gen_expr_kind(lir_view::EDerefView v, TypeRef type);
    // True when `*operand` over a `*const/*mut dyn` is a genuine pointer-INTO-
    // storage (a container accessor return, e.g. `HashMap::get → *const Box<dyn>`)
    // and must LOAD the stored handle — as opposed to the default, where the
    // value already IS the dyn handle (the raw fat pointer) and `*p` is a no-op.
    bool deref_operand_is_ptr_to_dyn_handle(lir_view::ExprRef operand);
    mlir::Value gen_expr_kind(lir_view::ECallView v, TypeRef ret_logos_type);
    mlir::Value gen_expr_kind(lir_view::EMethodCallView v, TypeRef ret_logos_type);
    mlir::Value gen_expr_kind(lir_view::EFieldReadView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EIndexReadView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EStructLitView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EArrLitView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::ECastView v, TypeRef type);
    // A lowered value of `op_ty` cast to `type` (the cast's lowering after its operand).
    mlir::Value gen_cast_value_(mlir::Value val, TypeRef op_ty, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EIfExprView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EMatchExprView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::ETupleLitView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::ETupleIndexView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EClosureBoxView v, TypeRef type);
    mlir::Value gen_closure(lir_view::EClosureBoxView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EClosureCallView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::EFnPtrCallView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::ESliceLitView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::ESliceIndexView v, TypeRef type);
    mlir::Value gen_expr_kind(lir_view::ESliceLenView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::ESlicePtrView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EFormatCallView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EPackExpandView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::ESizeOfView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EAlignOfView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::ETypeCodeOfView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EBlockExprView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EWritLitView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EPtrArithView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EPtrDiffView v, TypeRef);
    mlir::Value gen_expr_kind(lir_view::EReflectOfView v, TypeRef);
    // Coerce a Logos runtime value to AnyVal.raw (u32) for writ capture substitution.
    mlir::Value coerce_to_anyval_raw(mlir::Value v, TypeRef t);
    // writ: coerce a scalar capture to an 8-byte value-form WAny word.
    mlir::Value coerce_to_wany_raw(mlir::Value v, TypeRef t);

    // ── Struct helpers ────────────────────────────────────────────
    mlir::Value get_struct_ptr(const std::string& name);
    mlir::Value gep_field(mlir::Value base, const StructInfo& info,
                          const std::string& field_name);
    std::pair<mlir::Value, std::string> gen_recv_struct(lir_view::ExprRef recv);
    std::pair<mlir::Value, std::string> gen_recv_struct_inner(lir_view::ExprRef recv);
    mlir::Value gen_struct_lit(lir_view::EStructLitView v);

    // Bind the payload of a tagged-enum VariantData pattern given a pointer to
    // the enum struct (`enum_ptr`) and its TaggedEnumInfo. Handles scalar,
    // inline-struct, ref-bind, and trait-object payload bindings. Used by the
    // tuple-element recursion in match payload extraction (a tuple whose
    // element is an enum, e.g. `(E::A(x), F::B(y))`); the bound names are
    // appended to `added`. Shared by the statement and expression match paths.
    void bind_enum_payload(mlir::Value enum_ptr,
                           const TaggedEnumInfo* te,
                           lir_view::PatVariantDataView pvd,
                           std::vector<std::string>& added,
                           const std::unordered_map<std::string, mlir::Value>* shared = nullptr);

    // Recursive pattern matcher for arbitrarily nested patterns (a tuple
    // element that is itself a tuple / variant / or-pattern). `slot_ptr` points
    // to the value's storage (for an enum value the slot holds the heap ptr;
    // pat_test/pat_bind load it). pat_test returns a pure i1 (no control flow —
    // an or-pattern is the OR of its alts' tests). pat_bind binds names into
    // scope_; for an or-pattern it dispatches per-alt and binds into the
    // pre-created `shared` allocas (name→alloca) so the join sees one slot.
    mlir::Value pat_test(lir_view::PatRef pat, mlir::Value slot_ptr, TypeRef ty);
    void bind_dyn_slice_elems(lir_view::PatRef pat, mlir::Value sptr, TypeRef slice_ty,
                              const std::unordered_map<std::string, mlir::Value>* shared);
    mlir::Value variant_subs_test(lir_view::PatVariantDataView pvd, mlir::Value enum_ptr,
                                  const TaggedEnumInfo* te);
    // THE SLOT CONVENTION THROUGH A REFERENCE: `slot` holds a value of `ty`;
    // for a thin `&T` that value is T's address, one load away. Every
    // aggregate case (tuple, struct, array/slice, variant) peels here, so an
    // aggregate pattern under a `&Agg` field / element / payload finds its
    // storage. The tuple door had a private Struct-only copy of this peel and
    // the variant and slice positions had none: `((1, y), k)` over
    // `(&(i64, i64), i64)` and `Some(S { x: 1, y })` over `Option<&S>` bound
    // a pointer's bytes as fields.
    void        peel_thin_ref_slots(mlir::Value& slot, TypeRef& ty);
    mlir::func::FuncOp memcmp_fn();
    void        bind_ref_name(const std::string& name, mlir::Value slot_ptr, TypeRef ty,
                              const std::unordered_map<std::string, mlir::Value>* shared = nullptr);
    std::string bind_array_rest(lir_view::PatRef rest, mlir::Type arr_mlir, mlir::Type elem_mlir,
                                mlir::Value aptr, size_t pre, size_t len, bool by_value = false);
    void        pat_bind(lir_view::PatRef pat, mlir::Value slot_ptr, TypeRef ty,
                         const std::unordered_map<std::string, mlir::Value>* shared = nullptr);
    // THE ONE PLACE a pattern's NAME is bound to a place. `n` (a PatWild) and
    // `n @ sub` (a PatAt) name the same place by the same convention, so they
    // must reach the same code.
    void        bind_name_at_slot(const std::string& name, mlir::Value slot_ptr, TypeRef ty,
                                 const std::unordered_map<std::string, mlir::Value>* shared);
    // Collect (name,type) pairs a pattern binds (first-alt for or). Used to
    // pre-create shared allocas for an or-pattern's bindings.
    void collect_pat_bindings(lir_view::PatRef pat, TypeRef ty,
                              std::vector<std::pair<std::string, TypeRef>>& out);
    // D3 (task #50): after a pattern binding stored a THIN ref/ptr-to-struct
    // value into its alloca(ptr) slot, register the plain-let mut-ref protocol
    // (var_struct_ + var_local_ptrs_) so gen_recv_struct/get_struct_ptr LOAD
    // through the slot instead of returning the slot address as the object.
    void register_thin_ref_struct_binding(const std::string& name, TypeRef ty);

    // ── Array helpers ─────────────────────────────────────────────
    mlir::Value get_subscript_ptr(const std::string& name);
    mlir::Type subscript_elem_type(const std::string& name);
    // G163-2: recursively compute the ADDRESS of an lvalue place expression
    // (VarRef / IndexRead / FieldRead / TupleIndex / Deref chain) — the real
    // storage address, not a value copy. Returns null for shapes it can't
    // address (callers must treat null as "not a place"). Used by the general
    // place-write (`a[i][j] = v`, `(*p).0 = v`, deep mixes) and `&mut <place>`.
    mlir::Value gen_lvalue_addr(lir_view::ExprRef e);
    // A GEP base for an aggregate scrutinee: the PLACE's address when the
    // scrutinee is one, a spilled copy only for a genuine rvalue.
    bool        is_place_chain(lir_view::ExprRef e);
    mlir::Value box_heap_ptr(mlir::Value box, TypeRef box_t = {});
    mlir::Value aggregate_scrut_base(lir_view::ExprRef e, mlir::Value v);
    // MLIR slot type for one element/field of a place (struct/tuple inline
    // aggregate type, else logos_to_mlir) — the GEP stride into an aggregate.
    mlir::Type place_slot_type(TypeRef t);
    TypeRef ptr_index_elem_(TypeRef pe, TypeRef result);
    // Declare a LOCAL PLACE for a binding that has no initialiser
    // (`let v: T;`): allocate the slot at the STORAGE type of T and register
    // the shape the read/assign paths resolve `v` through. One site, so the
    // deferred spelling cannot drift from the initialised `let` arms — the two
    // used to decide the slot independently and disagreed for every fat repr
    // (#80: `logos_to_mlir(str)` is the 8-byte HANDLE type, so `v = "abcde"`
    // memcpy'd 16 bytes into an 8-byte slot). Returns the alloca, or null when
    // the type has no representation.
    mlir::Value declare_local_place(const std::string& nm, TypeRef ty);
    mlir::Value gen_arr_lit(lir_view::EArrLitView v, mlir::Type elem_type,
                            TypeRef logos_elem = TypeRef(nullptr));
    // Large-fill fast path: when EVERY element of the array literal is the
    // SAME simple constant (the shape sema's `[v; N]` fill expansion
    // produces) and N >= a small threshold, emit ONE memset (all-zero-bits
    // scalars) or ONE store/memcpy inside a compact index loop into `dst`
    // instead of N unrolled per-element stores. The unrolled form produced
    // O(N) straight-line memops per literal — pathological SelectionDAG /
    // scheduler times on the big fixed-array structs (queue-2 QEnv/RBinds/
    // QRelReg tables surfaced it: minutes-long std-layer builds). Returns
    // true when the fast path was emitted (caller skips the per-element
    // loop); false = not a splat, fall through.
    bool gen_arr_fill_fast(lir_view::EArrLitView v,
                           mlir::LLVM::LLVMArrayType arr_type,
                           mlir::Type elem_type, mlir::Value dst);

    // ── format() built-in ─────────────────────────────────────────
    static int format_type_tag(TypeRef t) noexcept;
};

} // namespace logos::compiler
