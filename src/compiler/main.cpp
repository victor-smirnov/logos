// Logos project — https://github.com/victor-smirnov/logos
//
// logosc — Logos compiler driver (iteration 1).
//
// Pipeline: .logos file → PEG parser → Writ AST → MLIR → LLVM IR → .o file.

#include "idl_describe.hpp"
#include "logos/compiler/version.hpp"
#include "emit_module.hpp"
#include "line_reader.hpp"
#include "metaprog_dispatch.hpp"
#include "mlir_gen.hpp"
#include "compile_pipeline.hpp"
#include "jobserver.hpp"
#include "llvm_compat.hpp"
#include "module_manifest.hpp"
#include <format>
#include <atomic>
#include <chrono>
#include <map>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#include <csetjmp>
#include <csignal>
#include <iterator>
#include "module_loader.hpp"
#include <logos/compiler/borrow_check.hpp>
#include <logos/compiler/unit_graph.hpp>
#include <logos/compiler/sema.hpp>
#include <logos/compiler/ast.hpp>
#include <logos/compiler/ast_antiquote.hpp>
#include <logos/compiler/lir.hpp>
#include <logos/compiler/lir_mirror.hpp>  // lir_mirror_macro_arg_get (metacall shim)
#include <logos/compiler/rule_ir.hpp>    // logos_rule_ir (compiler-parsed rule IR handoff)
#include <logos/compiler/mono.hpp>
#include <logos/writ/schema_evo.hpp>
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
#include <logos/compiler/ast.hpp>

// MLIR
#include <mlir/IR/MLIRContext.h>
#include <mlir/IR/BuiltinOps.h>
#include <mlir/Dialect/Func/IR/FuncOps.h>
#include <mlir/Dialect/Arith/IR/Arith.h>
#include <mlir/Dialect/SCF/IR/SCF.h>
#include <mlir/Dialect/ControlFlow/IR/ControlFlowOps.h>
#include <mlir/Dialect/LLVMIR/LLVMDialect.h>
#include <mlir/Pass/Pass.h>
#include <mlir/Pass/PassManager.h>
#include <mlir/Conversion/FuncToLLVM/ConvertFuncToLLVMPass.h>
#include <mlir/Conversion/ArithToLLVM/ArithToLLVM.h>
#include <mlir/Conversion/SCFToControlFlow/SCFToControlFlow.h>
#include <mlir/Conversion/ControlFlowToLLVM/ControlFlowToLLVM.h>
#include <mlir/Conversion/ReconcileUnrealizedCasts/ReconcileUnrealizedCasts.h>
#include <mlir/Target/LLVMIR/Dialect/LLVMIR/LLVMToLLVMIRTranslation.h>
#include <mlir/Target/LLVMIR/Dialect/Builtin/BuiltinToLLVMIRTranslation.h>
#include <mlir/Target/LLVMIR/Export.h>

// LLVM
#include <llvm/IR/Module.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/IR/InstrTypes.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/Config/llvm-config.h>
// LLVM new pass manager (optimization pipeline)
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Analysis/TargetLibraryInfo.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Transforms/IPO/Internalize.h>
#include <llvm/Transforms/IPO/GlobalDCE.h>
#include <llvm/IR/PassManager.h>

// JIT (Phase 4)
#include <logos/jit/jit.hpp>

// Generated parser (for runtime parse of metaprog-emitted source).
#include "logos_parser.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <vector>

// Phase 7 slice 1+2: AST-emit seam for metaprog hooks.
//
// `logos_emit_source(src)` parses a chunk of Logos text via the
// in-process parser and appends the resulting AST as a fresh entry
// in `asts`. Sema's next iteration sees it as if it were another
// source file. Host-side dedup by source-text means a naive
// always-emit hook still converges in 2 iters: iter 0 parses +
// appends + flags any_emitted; iter 1 hits the existing entry and
// the loop breaks.
//
// Splicing whole documents (vs in-place mutation of asts[0]) reuses
// the parser, sidesteps cross-arena pointer concerns, and stays
// trivially compactable via per-document writ::clone().
namespace {
std::set<std::string>*               g_emit_seen   = nullptr;
bool*                                g_any_emitted = nullptr;
std::vector<logos::writ::Writ>*  g_asts        = nullptr;
std::vector<std::string>*            g_filenames   = nullptr;
std::vector<bool>*                   g_from_binary = nullptr;
// Module system: per-AST owning-module id, parallel to g_from_binary. New
// asts appended by metaprog hooks belong to the module being compiled, so
// they're stamped with g_self_module_id (empty for a plain user program).
std::vector<std::string>*            g_module_ids  = nullptr;
std::string                          g_self_module_id;
// UnitGraph §1.2: per-AST compile-unit key, parallel to g_filenames. The FIFTH
// parallel array. An emitter that knows which family it is producing declares
// that key here (see logos_emit_item_blob_subst_in); everything else pushes ""
// and keys on its filename. This is the MECHANISM by which a generated chunk's
// owner is known — the `Hs<hex>` tag in the mangled symbol is the CANARY that
// checks it (LOGOS_VERIFY_UNITS=1), never the source of truth.
std::vector<std::string>*            g_ast_unit_key = nullptr;
// The key the CURRENT emit declares. Set either for the duration of one
// `_subst_in` call, or across a whole generation run by the unit SCOPE below.
std::string                          g_emit_unit_key;
// The scope stack behind logos_emit_unit_push/pop. A generator emits its family
// from dozens of call sites spread across a call tree
// (stdlib/lcm/canon/container_item.logos has 36); making each one carry the key
// means each one can FORGET it, and a forgotten key is a silently mis-scheduled
// object rather than an error. Declaring the family ONCE around the run cannot
// be forgotten site-by-site.
//
// The stack is nested (a generator may drive another generator) and the
// dispatcher CLEARS it around every hook/thunk invocation, so an unbalanced
// push — a metaprogram that returns early — cannot leak a family key onto the
// NEXT metaprogram's items. That bound is what makes the non-RAII API safe.
std::vector<std::string>             g_emit_unit_stack;

// UnitGraph §1.2 — append this emit's unit key, keeping the fifth array in
// lockstep with the other four.
//
// It RE-SYNCS before pushing, and that is not defensive padding: `logos_emit_
// source` is also called from main()'s own scope (the factory drain chunk),
// where g_ast_unit_key is null because run_metaprog_dispatch restored it on
// exit. Such an append grows `filenames` and not this array, and every
// subsequent push would then land one index EARLY — silently attributing one
// family's items to the document before it. Index-parallel arrays with two
// writers need the invariant enforced at the write, not assumed.
static void push_ast_unit_key() {
    if (!g_ast_unit_key || !g_filenames) return;
    if (g_filenames->empty()) return;
    g_ast_unit_key->resize(g_filenames->size() - 1);
    g_ast_unit_key->push_back(g_emit_unit_key);
}
size_t                               g_user_root_idx = 0;
// Phase 7 diagnostics: hooks call logos_metaprog_error(msg) to push
// a structured error. The driver drains this after each hook and
// fails compilation if non-empty. Spans/locations TBD when hook
// arg-passing lands (an emitted node ref will carry source info).
std::vector<std::string>*            g_metaprog_diags = nullptr;
const char*                          g_current_hook_name = nullptr;
// Function-style macros (slice 1.3b): the metacall driver-invoke loop
// points this at the active LProgram::macro_arg_blobs so the host shim
// `logos_macro_arg(site_id, arg_idx)` can resolve each thunk's args.
// Each blob is laid out as `[u64 size][bytes]`; the shim returns
// `&blob[8]` (past the size prefix) to match the ExprBlob/WritStatic ABI.
const logos::compiler::lir_view::ObjectMapRef* g_macro_args = nullptr;

// ADR 0059 D5: an ExprBlob's FRAGMENT KIND rides the top byte of its `[u64 size]` prefix: 0
// untagged, 1 an expression (parse_expr / parse_block / quote_expr! / quote_block!), 2 a type
// (parse_type / quote_type!). The producer sets it; a splice refuses a fragment its
// placeholder's position cannot take. Every reader of the prefix masks it.
constexpr uint64_t kBlobSizeMask = (uint64_t(1) << 56) - 1;
constexpr uint8_t  kFragExpr = 1, kFragType = 2;
static uint64_t blob_size_(const uint8_t* p) { uint64_t s = 0; std::memcpy(&s, p - 8, 8); return s & kBlobSizeMask; }
static uint8_t  blob_frag_(const uint8_t* p) { uint64_t s = 0; std::memcpy(&s, p - 8, 8); return uint8_t(s >> 56); }
static uint64_t blob_prefix_(uint64_t size, uint8_t frag) { return size | (uint64_t(frag) << 56); }
// Why a fragment of kind `frag` cannot fill a placeholder node of code `code`; empty when it can.
// An antiquote in an expression parses as VAR_REF, in a type as TYPE_REF.
static std::string frag_misfit_(uint8_t frag, int32_t code) {
    namespace la = logos::compiler::ast;
    if (frag == kFragType && code == la::VAR_REF.code)
        return "a type fragment (parse_type / quote_type!) is spliced where an expression goes";
    if (frag == kFragExpr && code == la::TYPE_REF.code)
        return "an expression fragment (parse_expr / parse_block / quote_expr! / quote_block!) is spliced where a type goes";
    return {};
}

// `--dump-metaprog` provenance tracking. When the metaprog driver is
// about to invoke a hook or metacall thunk, it sets g_current_emit_ctx
// (file:line of the trigger / metacall + callee name + iteration). Any
// document appended to g_asts during that invocation inherits the
// context, recorded by index into g_ast_provenance (sparse — entries
// stay nullopt for non-metaprog-emitted docs).
//
// Provenance is doc-level rather than item-level because the splice
// path (logos_emit_item_blob / _subst, logos_emit_source) appends a
// whole new Writ document per emission; per-item stamping would
// require threading the context deeper into sema, which gives no
// extra information for the dump UX (file-level granularity is what
// users select on).
// EmitProvenance struct is exposed in metaprog_dispatch.hpp (shared
// between main.cpp and emit_module.cpp). Locally we just keep the
// runtime state.
using logos::compiler::EmitProvenance;
EmitProvenance                       g_current_emit_ctx;
bool                                 g_current_emit_ctx_valid = false;
std::vector<std::optional<EmitProvenance>>* g_ast_provenance = nullptr;

// Record provenance for the most recently appended ast (call AFTER
// g_asts->push_back). No-op if the dump driver hasn't allocated a
// provenance vector or the context is invalid.
void record_emit_provenance() {
    if (!g_ast_provenance || !g_current_emit_ctx_valid || !g_asts) return;
    while (g_ast_provenance->size() < g_asts->size())
        g_ast_provenance->emplace_back(std::nullopt);
    g_ast_provenance->back() = g_current_emit_ctx;
}

// ── --gen-dir: generated sources as REAL files (human + debugger) ─────────
//
// Every quote-emitted synth module is rendered to
// `<gen-dir>/<pkg>.<seq>[.<target>].gen.logos`, then the rendered text is
// REPARSED and the reparse REPLACES the in-memory synth doc — the chunk's AST
// is literally the parse of the dump file, so sema diagnostics and DWARF
// line info agree with what a human (or gdb/lldb) reads BY CONSTRUCTION.
// A renderer fidelity gap surfaces here as a loud parse/shape failure and
// falls back to the in-memory doc + the "<metaprog-blob-subst>" pseudo-name.
//
// The `.gen.logos` suffix is a CONTRACT: sema's metaprog-discovery body-stub
// gate (sema_decl.cpp is_synth_blob) and the --expand readback recognise
// synth chunks by it once the pseudo-name is replaced.
std::string g_gen_dir;   // empty = disabled
bool        g_gen_debug_info = false;   // -g: only then is the reparse-SWAP
                                        // performed (aligning DWARF with the
                                        // dump); without -g dumps are
                                        // display-only and the in-memory doc
                                        // stays authoritative.
int         g_gen_seq = 0;

// The module's items, junk-filtered the way gen_item_census filters them.
std::vector<const uint8_t*> gen_items(logos::writ::Writ& doc) {
    namespace la = logos::compiler::ast;
    using logos::writ::WritAccess;
    using logos::writ::arena_offset_t;
    std::vector<const uint8_t*> out;
    if (!doc.root().is_ref()) return out;
    auto root = logos::writ::as_tinymap(doc.root(), doc.holder());
    if (!root.has_key(la::ITEMS.code)) return out;
    auto iav = root.get(la::ITEMS.code);
    if (iav.is_null() || !iav.is_pointer()) return out;
    auto arr = logos::writ::as_array(iav, doc.holder());
    for (uint64_t i = 0; i < arr.size(); ++i) {
        auto e = arr.get(i);
        if (e.is_null() || !e.is_pointer()) continue;
        if (logos::writ::TypeTag::read_before(e.resolve()).type_code()
                != logos::writ::type_hash::TinyObjectMap) continue;
        auto t = logos::writ::as_tinymap(e, doc.holder());
        if (!t.has_key(la::CODE.code)) continue;
        auto cav = t.get(la::CODE.code);
        if (cav.is_value() && cav.as_value<int32_t>() == la::USE.code) continue;
        out.push_back(e.resolve());
    }
    return out;
}

// Top-level item-kind census of a module doc (junk-filtered) — the shape
// gate for the render→reparse round-trip.
void gen_item_census(logos::writ::Writ& doc, std::map<int32_t, int>& out) {
    namespace la = logos::compiler::ast;
    using logos::writ::WritAccess;
    using logos::writ::arena_offset_t;
    // The root by pointer: a reparse that outgrew its head chunk puts it where
    // a head-relative offset cannot reach.
    if (!doc.root().is_ref()) return;
    auto root = logos::writ::as_tinymap(doc.root(), doc.holder());
    if (!root.has_key(la::ITEMS.code)) return;
    auto iav = root.get(la::ITEMS.code);
    if (iav.is_null() || !iav.is_pointer()) return;
    auto arr = logos::writ::as_array(iav, doc.holder());
    for (uint64_t i = 0; i < arr.size(); ++i) {
        auto e = arr.get(i);
        if (e.is_null() || !e.is_pointer()) continue;
        if (logos::writ::TypeTag::read_before(e.resolve()).type_code()
                != logos::writ::type_hash::TinyObjectMap) continue;
        auto t = logos::writ::as_tinymap(e, doc.holder());
        if (!t.has_key(la::CODE.code)) continue;
        auto cav = t.get(la::CODE.code);
        if (cav.is_null() || !cav.is_value()) continue;
        int32_t c = cav.as_value<int32_t>();
        if (c == la::FN.code || c == la::EXTERN_FN.code || c == la::STRUCT.code
            || c == la::ENUM.code || c == la::TRAIT_DEF.code
            || c == la::IMPL_BLOCK.code || c == la::CONST_DEF.code
            || c == la::STATIC_DEF.code || c == la::TYPE_ALIAS.code)
            out[c]++;
    }
}

// Structural equality of two module ASTs, positions aside (ADR 0030 R0, census
// site D1). The item census below sees only top-level kinds, so a render that
// loses something INSIDE a body (a `while` guard, a `for`'s `mut`, a label)
// reparsed into a different program and was compiled under -g. Positions
// (SRC_LINE, SRC_SPAN; RAW_LINE / RAW_OFF on a RAW_TEXT node) are what the swap
// is FOR, so they may differ; nothing else may. `where` names the first
// difference.
// A short description of one AST value, for the D1 mismatch message.
static std::string gen_ast_show(logos::writ::AnyVal v) {
    namespace la = logos::compiler::ast;
    namespace lh = logos::writ;
    if (v.is_null()) return "null";
    if (!v.is_pointer()) return "value " + std::to_string(v.raw());
    const uint8_t* p = v.resolve();
    uint64_t c = lh::TypeTag::read_before(p).type_code();
    if (c == lh::type_hash::WritString)
        return "\"" + std::string(reinterpret_cast<const lh::ArenaString*>(p)->view()) + "\"";
    if (c == lh::type_hash::Array)
        return "list of " + std::to_string(reinterpret_cast<const lh::ObjectArray*>(p)->size());
    if (c == lh::type_hash::TinyObjectMap) {
        auto* m = reinterpret_cast<const lh::TinyObjectMap*>(p);
        auto k = m->has_key(la::CODE.code) ? m->get(la::CODE.code) : lh::AnyVal{};
        if (k.is_value()) return "node " + std::to_string(k.as_value<int32_t>());
        std::string keys = "map{";
        for (uint8_t q = 0; q < lh::TinyObjectMap::MAX_KEYS; ++q)
            if (m->bitmap() & (1ULL << q)) keys += std::to_string(q) + ",";
        return keys + "}";
    }
    return "type " + std::to_string(c);
}

static bool gen_ast_equal(const uint8_t* a, const uint8_t* b, std::string& where, int depth = 0) {
    namespace la = logos::compiler::ast;
    namespace lh = logos::writ;
    if (depth > 4000) { where = "depth"; return false; }
    // `( … )` is grouping only: the renderer adds it wherever precedence asks.
    auto unparen = [&](const uint8_t* p) {
        while (lh::TypeTag::read_before(p).type_code() == lh::type_hash::TinyObjectMap) {
            auto* m = reinterpret_cast<const lh::TinyObjectMap*>(p);
            if (!m->has_key(la::CODE.code) || !m->has_key(la::VALUE.code)) break;
            auto c = m->get(la::CODE.code), v = m->get(la::VALUE.code);
            if (!c.is_value() || c.as_value<int32_t>() != la::PAREN_EXPR.code || !v.is_pointer()) break;
            p = v.resolve();
        }
        return p;
    };
    a = unparen(a);
    b = unparen(b);
    // A WritStatic literal spliced at expression position arrives wrapped
    // (LIT_WSTATIC {VALUE}); the same text parses bare. Sema unwraps it.
    auto unwstatic = [&](const uint8_t* p) {
        if (lh::TypeTag::read_before(p).type_code() != lh::type_hash::TinyObjectMap) return p;
        auto* m = reinterpret_cast<const lh::TinyObjectMap*>(p);
        if (!m->has_key(la::CODE.code) || !m->has_key(la::VALUE.code)) return p;
        auto c = m->get(la::CODE.code), v = m->get(la::VALUE.code);
        if (!c.is_value() || c.as_value<int32_t>() != la::LIT_WSTATIC.code || !v.is_pointer()) return p;
        return v.resolve();
    };
    a = unwstatic(a);
    b = unwstatic(b);
    // A block in statement position: the parser makes BLOCK_STMT{BODY}, a
    // spliced block expression arrives as EXPR_STMT / TAIL_EXPR {VALUE}.
    auto stmt_block = [&](const uint8_t* p) -> const uint8_t* {
        if (lh::TypeTag::read_before(p).type_code() != lh::type_hash::TinyObjectMap) return nullptr;
        auto* m = reinterpret_cast<const lh::TinyObjectMap*>(p);
        if (!m->has_key(la::CODE.code)) return nullptr;
        auto c = m->get(la::CODE.code);
        if (!c.is_value()) return nullptr;
        int32_t code = c.as_value<int32_t>();
        uint8_t slot = code == la::BLOCK_STMT.code ? la::BODY.code
                     : code == la::EXPR_STMT.code || code == la::TAIL_EXPR.code ? la::VALUE.code : 0;
        if (!slot || !m->has_key(slot)) return nullptr;
        auto v = m->get(slot);
        if (!v.is_pointer()) return nullptr;
        auto* inner = reinterpret_cast<const lh::TinyObjectMap*>(v.resolve());
        if (lh::TypeTag::read_before(v.resolve()).type_code() != lh::type_hash::TinyObjectMap ||
            !inner->has_key(la::CODE.code) || !inner->get(la::CODE.code).is_value() ||
            inner->get(la::CODE.code).as_value<int32_t>() != la::BLOCK.code) return nullptr;
        return v.resolve();
    };
    if (auto *ba = stmt_block(a), *bb = stmt_block(b); ba && bb) return gen_ast_equal(ba, bb, where, depth + 1);
    // An absent key, a null and an empty list say the same thing.
    // A list is an array or a `{ITEMS: array}` wrapper.
    auto empty_list = [&](lh::AnyVal v) {
        if (v.is_null()) return true;
        if (!v.is_pointer()) return false;
        uint64_t c = lh::TypeTag::read_before(v.resolve()).type_code();
        if (c == lh::type_hash::TinyObjectMap) {
            auto* m = reinterpret_cast<const lh::TinyObjectMap*>(v.resolve());
            uint64_t pos = (1ULL << la::SRC_LINE.code) | (1ULL << la::SRC_SPAN.code);
            if ((m->bitmap() & ~pos) != (1ULL << la::ITEMS.code)) return false;
            v = m->get(la::ITEMS.code);
            if (v.is_null()) return true;
            if (!v.is_pointer()) return false;
            c = lh::TypeTag::read_before(v.resolve()).type_code();
        }
        return c == lh::type_hash::Array &&
               reinterpret_cast<const lh::ObjectArray*>(v.resolve())->size() == 0;
    };
    auto ta = lh::TypeTag::read_before(a), tb = lh::TypeTag::read_before(b);
    if (ta.type_code() != tb.type_code()) { where = "kind"; return false; }
    // `E::V(args)`: a quote with a computed variant builds ENUM_LIT_DATA
    // {NAME, FIELD, ARGS}; the same text parses as STATIC_CALL {RECEIVER,
    // NAME, ARGS}. Sema lowers both alike.
    if (ta.type_code() == lh::type_hash::TinyObjectMap) {
        auto code = [](const lh::TinyObjectMap* m) {
            return m->has_key(la::CODE.code) && m->get(la::CODE.code).is_value()
                   ? m->get(la::CODE.code).as_value<int32_t>() : -1;
        };
        auto str = [](const lh::TinyObjectMap* m, uint8_t k) -> std::string_view {
            if (!m->has_key(k) || !m->get(k).is_pointer() ||
                lh::TypeTag::read_before(m->get(k).resolve()).type_code() != lh::type_hash::WritString) return {};
            return reinterpret_cast<const lh::ArenaString*>(m->get(k).resolve())->view();
        };
        auto list = [](lh::AnyVal v) -> lh::AnyVal {   // `{ITEMS: [..]}` -> [..]
            if (v.is_pointer() && lh::TypeTag::read_before(v.resolve()).type_code() == lh::type_hash::TinyObjectMap) {
                auto* m = reinterpret_cast<const lh::TinyObjectMap*>(v.resolve());
                if (!m->has_key(la::CODE.code) && m->has_key(la::ITEMS.code)) return m->get(la::ITEMS.code);
            }
            return v;
        };
        auto* ma = reinterpret_cast<const lh::TinyObjectMap*>(a);
        auto* mb = reinterpret_cast<const lh::TinyObjectMap*>(b);
        // `<type:T>` resolved where the literal stood ({NAME: canonical,
        // VALUE: spelling}) against the parsed {TYPE: T}: equal when canonical,
        // spelling and the parsed type's spelling are one text built of bare
        // names and tuples, so the reparse resolves the same type.
        {
            auto* r = ma; auto* t = mb;
            if (code(r) == la::WRIT_TYPE_LIT.code && r->has_key(la::TYPE.code)) std::swap(r, t);
            if (code(r) == la::WRIT_TYPE_LIT.code && code(t) == la::WRIT_TYPE_LIT.code &&
                !r->has_key(la::TYPE.code) && t->has_key(la::TYPE.code) && t->get(la::TYPE.code).is_pointer()) {
                auto* tn = reinterpret_cast<const lh::TinyObjectMap*>(t->get(la::TYPE.code).resolve());
                auto sp = str(r, la::VALUE.code);
                std::function<std::string(const lh::TinyObjectMap*)> spell = [&](const lh::TinyObjectMap* n) -> std::string {
                    if (code(n) == la::TYPE_REF.code && !n->has_key(la::QUAL_PARTS.code)) return std::string(str(n, la::NAME.code));
                    if (code(n) != la::TUPLE_TYPE.code || n->has_key(la::IS_VARIADIC.code)) return {};
                    auto iv = list(n->get(la::ITEMS.code));
                    if (!iv.is_pointer() || lh::TypeTag::read_before(iv.resolve()).type_code() != lh::type_hash::Array) return {};
                    auto* items = reinterpret_cast<const lh::ObjectArray*>(iv.resolve());
                    std::string s = "(";
                    for (uint64_t i = 0; i < items->size(); ++i) {
                        auto e = items->get(i);
                        std::string es = e.is_pointer() && lh::TypeTag::read_before(e.resolve()).type_code() == lh::type_hash::TinyObjectMap
                            ? spell(reinterpret_cast<const lh::TinyObjectMap*>(e.resolve())) : std::string();
                        if (es.empty()) return {};
                        s += (i ? ", " : "") + es;
                    }
                    return s + (items->size() == 1 ? ",)" : ")");
                };
                if (!sp.empty() && sp == str(r, la::NAME.code) && sp == spell(tn))
                    return true;
                where = "n" + std::to_string(la::WRIT_TYPE_LIT.code) + " `<type:" + std::string(sp) + ">` (resolved) vs its parse";
                return false;
            }
        }
        if (code(mb) == la::ENUM_LIT_DATA.code) std::swap(ma, mb);
        if (code(ma) == la::ENUM_LIT_DATA.code && code(mb) == la::STATIC_CALL.code &&
            !ma->has_key(la::TYPE_PARAMS.code) && !mb->has_key(la::TYPE_PARAMS.code) &&
            !mb->has_key(la::QUAL_PARTS.code) && !str(ma, la::NAME.code).empty() &&
            str(ma, la::NAME.code) == str(mb, la::RECEIVER.code) &&
            str(ma, la::FIELD.code) == str(mb, la::NAME.code)) {
            lh::AnyVal xa = list(ma->get(la::ARGS.code)), xb = list(mb->get(la::ARGS.code));
            if (xa.is_null() && xb.is_null()) return true;
            if (xa.is_pointer() && xb.is_pointer() && gen_ast_equal(xa.resolve(), xb.resolve(), where, depth + 1))
                return true;
            where = "n" + std::to_string(la::ENUM_LIT_DATA.code) + " args/" + where;
            return false;
        }
    }
    if (ta.type_code() == lh::type_hash::TinyObjectMap) {
        auto* ma = reinterpret_cast<const lh::TinyObjectMap*>(a);
        auto* mb = reinterpret_cast<const lh::TinyObjectMap*>(b);
        bool raw = ma->has_key(la::RAW_TEXT.code);
        auto code_a = ma->has_key(la::CODE.code) ? ma->get(la::CODE.code) : lh::AnyVal{};
        std::string at = code_a.is_value() ? "n" + std::to_string(code_a.as_value<int32_t>()) + ":" : "";
        struct Prefix {
            std::string& w; const std::string& p; bool ok = false;
            ~Prefix() { if (!ok) w = p + w; }
        } prefix{where, at};
        auto skip = [&](uint8_t k) {
            return k == la::SRC_LINE.code || k == la::SRC_SPAN.code ||
                   (raw && (k == la::RAW_LINE.code || k == la::RAW_OFF.code));
        };
        uint64_t ba = ma->bitmap(), bb = mb->bitmap();
        for (uint8_t k = 0; k < lh::TinyObjectMap::MAX_KEYS; ++k) {
            if (skip(k)) continue;
            bool ha = ba & (1ULL << k), hb = bb & (1ULL << k);
            if ((!ha || empty_list(ma->get(k))) && (!hb || empty_list(mb->get(k)))) continue;
            if (ha != hb) {
                where = "key " + std::to_string(k) + (ha ? " (only emitted: " : " (only reparsed: ") +
                        gen_ast_show(ha ? ma->get(k) : mb->get(k)) + ")";
                return false;
            }
            if (!ha) continue;
            lh::AnyVal va = ma->get(k), vb = mb->get(k);
            if (va.is_pointer() != vb.is_pointer()) {
                where = "key " + std::to_string(k) + " (" + gen_ast_show(va) + " vs " + gen_ast_show(vb) + ")";
                return false;
            }
            if (!va.is_pointer()) {
                if (va.raw() != vb.raw()) {
                    where = "key " + std::to_string(k) + " (" + std::to_string(va.as_value<int64_t>()) +
                            " vs " + std::to_string(vb.as_value<int64_t>()) + ")";
                    return false;
                }
                continue;
            }
            // A string literal's text: the parser keeps the quotes, a `##name`
            // antiquote stores the bare name (no escapes) — the same literal.
            if (k == la::VALUE.code && code_a.is_value() && code_a.as_value<int32_t>() == la::LIT_STR.code &&
                lh::TypeTag::read_before(va.resolve()).type_code() == lh::type_hash::WritString &&
                lh::TypeTag::read_before(vb.resolve()).type_code() == lh::type_hash::WritString) {
                auto sa = reinterpret_cast<const lh::ArenaString*>(va.resolve())->view();
                auto sb = reinterpret_cast<const lh::ArenaString*>(vb.resolve())->view();
                auto bare = [](std::string_view q, std::string_view x) {
                    return q.size() == x.size() + 2 && q.front() == '"' && q.back() == '"' &&
                           q.substr(1, x.size()) == x && x.find_first_of("\\\"") == std::string_view::npos;
                };
                if (sa == sb || bare(sa, sb) || bare(sb, sa)) continue;
            }
            if (!gen_ast_equal(va.resolve(), vb.resolve(), where, depth + 1)) {
                where = std::to_string(k) + "/" + where;
                return false;
            }
        }
        prefix.ok = true;
        return true;
    }
    if (ta.type_code() == lh::type_hash::Array) {
        auto* xa = reinterpret_cast<const lh::ObjectArray*>(a);
        auto* xb = reinterpret_cast<const lh::ObjectArray*>(b);
        // A null or empty-list element (an antiquote that expanded to nothing)
        // says nothing: the renderer and sema skip it. Compare the rest in order.
        auto has_null = [&](const lh::ObjectArray* x) {
            for (uint64_t i = 0; i < x->size(); ++i) if (empty_list(x->get(i))) return true;
            return false;
        };
        if (has_null(xa) || has_null(xb)) {
            std::vector<lh::AnyVal> ea, eb;
            for (uint64_t i = 0; i < xa->size(); ++i) if (!empty_list(xa->get(i))) ea.push_back(xa->get(i));
            for (uint64_t i = 0; i < xb->size(); ++i) if (!empty_list(xb->get(i))) eb.push_back(xb->get(i));
            if (ea.size() == eb.size()) {
                for (size_t i = 0; i < ea.size(); ++i) {
                    if (ea[i].is_pointer() != eb[i].is_pointer() ||
                        (!ea[i].is_pointer() && ea[i].raw() != eb[i].raw())) { where = "[" + std::to_string(i) + "]"; return false; }
                    if (ea[i].is_pointer() && !gen_ast_equal(ea[i].resolve(), eb[i].resolve(), where, depth + 1)) {
                        where = "[" + std::to_string(i) + "]/" + where;
                        return false;
                    }
                }
                return true;
            }
        }
        if (xa->size() != xb->size()) {
            // The element codes on both sides: which entry the renderer lost.
            auto codes = [&](const lh::ObjectArray* x) {
                std::string s;
                for (uint64_t i = 0; i < x->size(); ++i) {
                    lh::AnyVal v = x->get(i);
                    std::string c = gen_ast_show(v);
                    if (v.is_pointer() && lh::TypeTag::read_before(v.resolve()).type_code() == lh::type_hash::TinyObjectMap) {
                        auto* m = reinterpret_cast<const lh::TinyObjectMap*>(v.resolve());
                        if (m->has_key(la::CODE.code) && m->get(la::CODE.code).is_value())
                            c = std::to_string(m->get(la::CODE.code).as_value<int32_t>());
                    }
                    s += (i ? " " : "") + c;
                }
                return s;
            };
            where = "length (" + std::to_string(xa->size()) + " vs " + std::to_string(xb->size()) + ": [" +
                    codes(xa) + "] vs [" + codes(xb) + "])";
            return false;
        }
        for (uint64_t i = 0; i < xa->size(); ++i) {
            lh::AnyVal va = xa->get(i), vb = xb->get(i);
            if (va.is_pointer() != vb.is_pointer()) { where = "[" + std::to_string(i) + "]"; return false; }
            if (!va.is_pointer()) {
                if (va.raw() != vb.raw()) { where = "[" + std::to_string(i) + "]"; return false; }
                continue;
            }
            if (!gen_ast_equal(va.resolve(), vb.resolve(), where, depth + 1)) {
                where = "[" + std::to_string(i) + "]/" + where;
                return false;
            }
        }
        return true;
    }
    // A leaf: a string, or a boxed wide scalar. Anything else is not an AST leaf.
    if (ta.type_code() == lh::type_hash::WritString) {
        if (reinterpret_cast<const lh::ArenaString*>(a)->view() !=
            reinterpret_cast<const lh::ArenaString*>(b)->view()) {
            where = "string (\"" + std::string(reinterpret_cast<const lh::ArenaString*>(a)->view()) + "\" vs \"" +
                    std::string(reinterpret_cast<const lh::ArenaString*>(b)->view()) + "\")";
            return false;
        }
        return true;
    }
    namespace tc = lh::tc;
    const uint64_t c = ta.type_code();
    size_t n = (c == tc::I64 || c == tc::U64 || c == tc::F64) ? 8 : c == tc::F32 ? 4 : 0;
    if (!n) { where = "leaf code " + std::to_string(c); return false; }
    if (std::memcmp(a, b, n) != 0) { where = "value"; return false; }
    return true;
}

// Renders + dumps + reparses `doc`. On success returns {reparsed doc, path};
// on any failure warns and returns nullopt (caller keeps the original doc).
std::optional<std::pair<logos::writ::Writ, std::string>>
try_gen_dump(logos::writ::Writ& doc) {
    namespace fs = std::filesystem;
    namespace la = logos::compiler::ast;
    using logos::writ::WritAccess;
    using logos::writ::arena_offset_t;

    auto root_off = WritAccess::root_offset(doc);
    std::string body = logos::compiler::render_module_source_for_dump(
        doc.holder(), root_off);
    if (body.empty()) {
        std::fprintf(stderr, "logosc: --gen-dir: render produced no text; "
                             "keeping in-memory synth doc\n");
        return std::nullopt;
    }

    // Provenance header (plain `//` comments — lexer trivia).
    std::string text = "// GENERATED by metaprog — DO NOT EDIT. (--gen-dir dump.)\n";
    if (g_gen_debug_info)
        text +=
            "// Compiled WITH -g: the compiler reparses THIS file as the "
            "emitted module,\n"
            "// so the line numbers here ARE the debug-info lines.\n";
    if (g_current_emit_ctx_valid) {
        const auto& c = g_current_emit_ctx;
        text += "// emitted by: " + c.callee_name;
        if (!c.trigger.empty())
            text += "  (trigger '" + c.trigger + "' on '" + c.target_name + "')";
        text += "\n";
        if (!c.src_file.empty())
            text += "// site:       " + c.src_file + ":"
                  + std::to_string(c.src_line) + "\n";
    }
    text += "\n";
    text += body;
    if (text.back() != '\n') text.push_back('\n');

    // File name: <pkg>.<seq>[.<target>].gen.logos
    std::string pkg;
    {
        auto root = logos::writ::TinyMapView(arena_offset_t(root_off.value()),
                                             doc.holder());
        if (root.has_key(la::NAME.code)) {
            auto nm = root.get(la::NAME.code);
            if (!nm.is_null() && nm.is_pointer())
                pkg = std::string(logos::writ::StringView(nm, doc.holder()).view());
        }
        if (root.has_key(la::mod::PATH_PARTS.code)) {
            auto pp = root.get(la::mod::PATH_PARTS.code);
            if (!pp.is_null() && pp.is_pointer()) {
                auto arr = logos::writ::as_array(pp, doc.holder());
                for (uint64_t i = 0; i < arr.size(); ++i) {
                    auto e = arr.get(i);
                    if (e.is_null() || !e.is_pointer()) continue;
                    auto t = logos::writ::as_tinymap(e, doc.holder());
                    if (t.is_null() || !t.has_key(la::NAME.code)) continue;
                    auto sn = t.get(la::NAME.code);
                    if (sn.is_null() || !sn.is_pointer()) continue;
                    pkg += ".";
                    pkg += std::string(
                        logos::writ::StringView(sn, doc.holder()).view());
                }
            }
        }
    }
    if (pkg.empty()) pkg = "anon";
    auto sanitize = [](std::string s) {
        for (auto& ch : s)
            if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '.'
                  || ch == '_')) ch = '_';
        return s;
    };
    // Name: <pkg>[.<trigger-file-stem>].<seq>[.<target>].gen.logos — the
    // trigger file discriminates same-package modules from different compiles
    // sharing one gen dir (e.g. every lforge test is `package test`).
    std::string stem = sanitize(pkg);
    if (g_current_emit_ctx_valid && !g_current_emit_ctx.src_file.empty()
        && g_current_emit_ctx.src_file[0] != '<') {
        std::string base = fs::path(g_current_emit_ctx.src_file).stem().string();
        if (!base.empty() && base != pkg) stem += "." + sanitize(base);
    } else {
        // Pseudo-site trigger (a harvested decl chunk, src_file "<metaprog>"):
        // the file stem can't discriminate, and the per-process seq collides
        // across compiles sharing one gen dir. Use the first item's NAME
        // (e.g. Gen$G1$u64Leaf) — unique per generated family blob set.
        auto root = logos::writ::TinyMapView(arena_offset_t(root_off.value()),
                                             doc.holder());
        if (root.has_key(la::ITEMS.code)) {
            auto iav = root.get(la::ITEMS.code);
            if (!iav.is_null() && iav.is_pointer()) {
                auto arr = logos::writ::as_array(iav, doc.holder());
                for (uint64_t i = 0; i < arr.size(); ++i) {
                    auto e = arr.get(i);
                    if (e.is_null() || !e.is_pointer()) continue;
                    auto t = logos::writ::as_tinymap(e, doc.holder());
                    if (t.is_null()) continue;
                    // Item NAME; an inherent impl has none — use its
                    // receiver type's name instead.
                    auto read_nm = [&](logos::writ::TinyMapView m) {
                        std::string r;
                        if (!m.is_null() && m.has_key(la::NAME.code)) {
                            auto nv = m.get(la::NAME.code);
                            if (!nv.is_null() && nv.is_pointer())
                                r = std::string(logos::writ::StringView(
                                        nv, doc.holder()).view());
                        }
                        return r;
                    };
                    std::string nm = read_nm(t);
                    if (nm.empty() && t.has_key(la::TYPE.code)) {
                        auto tv2 = t.get(la::TYPE.code);
                        if (!tv2.is_null() && tv2.is_pointer())
                            nm = read_nm(logos::writ::as_tinymap(
                                     tv2, doc.holder()));
                    }
                    if (!nm.empty()) { stem += "." + sanitize(nm); break; }
                }
            }
        }
    }
    // ADR 0021 C3: a metaclass FACTORY family (ADR 0021 §3) is emitted as many
    // separate blobs (leaf/branch/tree/CoW-handle structs + BtLeaf/BtBranch/Ctr/
    // CtrFamily impls); the stem above picks each blob's FIRST item name, which
    // for an impl is its TRAIT ("BtBranch", "Ctr", …) — colliding across every
    // family. Every family member's name carries the `@hs` tag `Hs<016x>`
    // (member struct names, impl receiver types). Scan the items for that tag and
    // fold it into the stem so families are distinguishable at scale. (Non-family
    // dumps carry no such token → no change.)
    {
        auto extract_family_tag = [](std::string_view s) -> std::string {
            // `Hs` + 16 lowercase-hex — the identifier-safe @hs family spelling.
            for (size_t i = 0; i + 18 <= s.size(); ++i) {
                if (s[i] != 'H' || s[i + 1] != 's') continue;
                bool ok = true;
                for (int j = 0; j < 16; ++j)
                    if (!std::isxdigit(static_cast<unsigned char>(s[i + 2 + j]))) {
                        ok = false; break;
                    }
                if (ok) return std::string(s.substr(i, 18));
            }
            return "";
        };
        std::string fam_tag;
        auto root = logos::writ::TinyMapView(arena_offset_t(root_off.value()),
                                             doc.holder());
        if (root.has_key(la::ITEMS.code)) {
            auto iav = root.get(la::ITEMS.code);
            if (!iav.is_null() && iav.is_pointer()) {
                auto arr = logos::writ::as_array(iav, doc.holder());
                auto name_of = [&](logos::writ::TinyMapView m) -> std::string {
                    if (m.is_null() || !m.has_key(la::NAME.code)) return "";
                    auto nv = m.get(la::NAME.code);
                    if (nv.is_null() || !nv.is_pointer()) return "";
                    return std::string(
                        logos::writ::StringView(nv, doc.holder()).view());
                };
                for (uint64_t i = 0; i < arr.size() && fam_tag.empty(); ++i) {
                    auto e = arr.get(i);
                    if (e.is_null() || !e.is_pointer()) continue;
                    auto t = logos::writ::as_tinymap(e, doc.holder());
                    if (t.is_null()) continue;
                    fam_tag = extract_family_tag(name_of(t));   // struct/fn NAME
                    if (fam_tag.empty() && t.has_key(la::TYPE.code)) {
                        auto tv = t.get(la::TYPE.code);          // impl receiver
                        if (!tv.is_null() && tv.is_pointer())
                            fam_tag = extract_family_tag(
                                name_of(logos::writ::as_tinymap(tv, doc.holder())));
                    }
                }
            }
        }
        if (!fam_tag.empty() && stem.find(fam_tag) == std::string::npos)
            stem += "." + fam_tag;
    }
    stem += "." + std::to_string(++g_gen_seq);
    if (g_current_emit_ctx_valid && !g_current_emit_ctx.target_name.empty())
        stem += "." + sanitize(g_current_emit_ctx.target_name);
    std::error_code ec;
    fs::create_directories(g_gen_dir, ec);
    fs::path out_path = fs::absolute(fs::path(g_gen_dir) / (stem + ".gen.logos"));
    {
        std::ofstream f(out_path);
        if (!f) {
            std::fprintf(stderr, "logosc: --gen-dir: cannot write '%s'\n",
                         out_path.c_str());
            return std::nullopt;
        }
        f << text;
    }

    // Without -g the dump is display-only: no DWARF will reference it, so
    // the reparse-swap buys nothing and the in-memory doc stays authoritative
    // (user request: swap only when debug info is asked for).
    if (!g_gen_debug_info) return std::nullopt;

    // Reparse the dump; the round-trip is the fidelity gate.
    logos::compiler::LogosParser parser(text);
    logos::writ::Writ ndoc = parser.parse_module();
    if (ndoc.is_null() || !parser.at_eof()) {
        std::fprintf(stderr,
            "logosc: --gen-dir: '%s' does not reparse (renderer fidelity gap) "
            "— keeping in-memory synth doc\n", out_path.c_str());
        return std::nullopt;
    }
    std::map<int32_t, int> a, b;
    gen_item_census(doc, a);
    gen_item_census(ndoc, b);
    if (a != b) {
        std::fprintf(stderr,
            "logosc: --gen-dir: '%s' reparse changes the item census "
            "(renderer fidelity gap) — keeping in-memory synth doc\n",
            out_path.c_str());
        return std::nullopt;
    }
    std::string where;
    auto items_a = gen_items(doc), items_b = gen_items(ndoc);
    bool same = items_a.size() == items_b.size();
    if (!same) {
        auto codes = [](const std::vector<const uint8_t*>& v) {
            namespace la = logos::compiler::ast;
            std::string s;
            for (auto* p : v) {
                auto* m = reinterpret_cast<const logos::writ::TinyObjectMap*>(p);
                s += (s.empty() ? "" : " ") + std::to_string(m->get(la::CODE.code).as_value<int32_t>());
            }
            return s;
        };
        where = "item count (" + std::to_string(items_a.size()) + " vs " + std::to_string(items_b.size()) +
                ": [" + codes(items_a) + "] vs [" + codes(items_b) + "])";
    }
    for (size_t i = 0; same && i < items_a.size(); ++i)
        if (!gen_ast_equal(items_a[i], items_b[i], where))
            same = false, where = "item " + std::to_string(i) + "/" + where;
    if (!same) {
        std::fprintf(stderr,
            "logosc: --gen-dir: '%s' reparse differs from the emitted AST at "
            "%s (renderer fidelity gap) — keeping in-memory synth doc\n",
            out_path.c_str(), where.c_str());
        return std::nullopt;
    }
    return std::make_pair(std::move(ndoc), out_path.string());
}
}

// Phase 7 slice 3a: read-only AST view for metaprog hooks.
//
// Returns base+size of the user's entry-file document into the
// caller's out-params. The module loader walks dependencies in
// post-order, so the entry file is at index `g_user_root_idx`
// (recorded right after load_modules, before any metaprog splice).
// Logos-side wraps the pair in `WritView<'a>` — non-owning
// fat-borrow whose 'a is the hook frame's lifetime. OView
// (RC-owning view) is the eventual API; the borrow is sound
// because the root doc outlives every hook invocation.
extern "C" void logos_get_module_ast(const uint8_t** out_base,
                                     uint64_t*       out_size) {
    if (!g_asts || g_asts->size() <= g_user_root_idx
        || !out_base || !out_size) {
        if (out_base) *out_base = nullptr;
        if (out_size) *out_size = 0;
        return;
    }
    auto* h = (*g_asts)[g_user_root_idx].holder();
    *out_base = h->base();
    *out_size = static_cast<uint64_t>(h->arena().head().used);
}

// Phase 7 slice 7: owning-view bindings.
//
// `logos_get_module_ast_oview` is the OView ctor's host-side: it fills
// (holder, base, size) from the user's entry-file document and bumps
// the holder's refcount by one. The Logos OView takes ownership of
// that ref and releases it via Drop -> logos_holder_release.
//
// The C++ MemHolder layout (atomic ref + Arena) does not match the
// stdlib `std.writ.mem_holder.MemHolder` POD, so OView treats the
// holder as opaque (`*mut u8`) and only ever passes it back to host
// fns — base/size are cached in OView itself at ctor time.
extern "C" void logos_get_module_ast_oview(void**           out_holder,
                                           const uint8_t**  out_base,
                                           uint64_t*        out_size) {
    if (!g_asts || g_asts->size() <= g_user_root_idx
        || !out_holder || !out_base || !out_size) {
        if (out_holder) *out_holder = nullptr;
        if (out_base)   *out_base   = nullptr;
        if (out_size)   *out_size   = 0;
        return;
    }
    auto* h = (*g_asts)[g_user_root_idx].holder();
    h->ref();
    *out_holder = h;
    *out_base   = h->base();
    *out_size   = static_cast<uint64_t>(h->arena().head().used);
}

extern "C" void logos_holder_release(void* h) {
    if (!h) return;
    static_cast<logos::writ::MemHolder*>(h)->unref();
}

// Phase 7 diagnostics: structured error from a metaprog hook.
// Copies the string (caller's buffer is hook-frame-scoped) and
// records the originating hook for the driver's report. No-op
// outside a hook frame (defensive — host accidents shouldn't crash).
extern "C" void logos_metaprog_error(const char* msg) {
    if (!g_metaprog_diags || !msg) return;
    std::string out;
    // A metacall/token-macro thunk is running: the driver computed the site's
    // file + SRC_LINE into g_current_emit_ctx before invoking it. Prefixing
    // here gives EVERY handler/walker `error()` a real location — the deem
    // pipeline's ~50 diagnostics acquire spans without touching one of them.
    if (g_current_emit_ctx_valid && !g_current_emit_ctx.src_file.empty()) {
        out.append(g_current_emit_ctx.src_file);
        out.append(":");
        out.append(std::to_string(g_current_emit_ctx.src_line));
        out.append(": ");
    }
    if (g_current_hook_name) {
        out.append("metaprog hook '");
        out.append(g_current_hook_name);
        out.append("': ");
    }
    out.append(msg);
    g_metaprog_diags->push_back(std::move(out));
}

// Phase 7 slice 13: error with span. `target_offset` is an offset
// into the user-root Writ doc; host reads SRC_LINE from the node
// there and prefixes the diag with `<file>:<line>:`. offset==0 (no
// span) falls back to the un-spanned form.
// Like logos_metaprog_error, but WITHOUT the site prefix: the caller already
// located the message itself, more precisely than the site can. The site's
// file:line is a fallback for handlers that do not know where they are; a
// reporter that DOES know must win, or every located diagnostic reads its
// position twice (ADR 0024 S0 — Deem locates against the query's own source).
extern "C" void logos_metaprog_error_located(const char* msg) {
    if (!g_metaprog_diags || !msg) return;
    std::string out;
    if (g_current_hook_name) {
        out.append("metaprog hook '");
        out.append(g_current_hook_name);
        out.append("': ");
    }
    out.append(msg);
    g_metaprog_diags->push_back(std::move(out));
}

extern "C" void logos_metaprog_error_at(uint32_t target_offset,
                                         const char* msg) {
    if (!g_metaprog_diags || !msg) return;
    std::string out;
    if (target_offset != 0
        && g_asts && g_asts->size() > g_user_root_idx
        && g_filenames && g_filenames->size() > g_user_root_idx) {
        auto tom = logos::writ::TinyMapView(
            logos::writ::arena_offset_t(target_offset),
            (*g_asts)[g_user_root_idx].holder());
        // SRC_LINE = key 24, u32 inline.
        auto line_av = tom.get(24);
        uint32_t line = (!line_av.is_null() && line_av.is_value())
                        ? line_av.as_value<uint32_t>() : 0;
        out.append((*g_filenames)[g_user_root_idx]);
        out.append(":");
        out.append(std::to_string(line));
        out.append(": ");
    }
    if (g_current_hook_name) {
        out.append("metaprog hook '");
        out.append(g_current_hook_name);
        out.append("': ");
    }
    out.append(msg);
    g_metaprog_diags->push_back(std::move(out));
}

// Shared emit_source core. The FILENAME is the channel tag: "<metaprog>" =
// user-facing generated items (harvested into module .wr0 archives so
// consumers resolve them); "<metaprog-thunk>" = metacall/item thunk sources
// (JIT-only, never archived — their use-lists carry thunk-frame package
// aliases like `std.lang.text` that a consumer's module loader cannot
// resolve).
static int32_t emit_source_tagged(const char* src, const char* filename) {
    if (!g_emit_seen || !g_any_emitted || !g_asts || !g_filenames
        || !g_from_binary || !src) return 0;
    std::string s(src);
    if (!g_emit_seen->insert(s).second) return 0;  // already emitted
    if (::getenv("LOGOS_TRACE_EMIT"))
        std::fprintf(stderr, "[emit_source]---\n%s\n---[/emit_source]\n", s.c_str());
    // --gen-dir: the emit_source channel is ALREADY source text — dump it
    // verbatim for human inspection. The chunk KEEPS its "<metaprog>"
    // pseudo-name: renaming would flip sema's is_synth_blob gate (these
    // chunks must JIT-compile during discovery, unlike blob-subst modules).
    // This channel is legacy (quotes replace it); dump-only is deliberate.
    if (!g_gen_dir.empty() && std::string_view(filename) == "<metaprog>") {
        namespace fs = std::filesystem;
        std::string text =
            "// GENERATED by metaprog (emit_source) — DO NOT EDIT. "
            "(--gen-dir dump; display-only,\n"
            "// this channel keeps its in-memory identity.)\n";
        if (g_current_emit_ctx_valid) {
            const auto& c = g_current_emit_ctx;
            text += "// emitted by: " + c.callee_name;
            if (!c.trigger.empty())
                text += "  (trigger '" + c.trigger + "' on '"
                      + c.target_name + "')";
            text += "\n";
            if (!c.src_file.empty())
                text += "// site:       " + c.src_file + ":"
                      + std::to_string(c.src_line) + "\n";
        }
        text += "\n";
        text += s;
        std::error_code ec;
        fs::create_directories(g_gen_dir, ec);
        fs::path p = fs::absolute(
            fs::path(g_gen_dir)
            / ("emit." + std::to_string(++g_gen_seq) + ".gen.logos"));
        std::ofstream f(p);
        if (f) f << text;
    }
    logos::compiler::LogosParser parser(s);
    auto ast = parser.parse_module();
    if (ast.is_null() || !parser.at_eof()) {
        std::fprintf(stderr, "logos_emit_source: parse failed near line %u\n",
                     parser.next_line());
        g_emit_seen->erase(s);  // allow caller to retry with corrected text
        return 0;
    }
    g_asts->push_back(std::move(ast));
    g_filenames->emplace_back(filename);
    g_from_binary->push_back(false);
    if (g_module_ids) g_module_ids->push_back(g_self_module_id);
    push_ast_unit_key();  // UnitGraph §1.2 — fifth array, RE-SYNCED then pushed
    *g_any_emitted = true;
    record_emit_provenance();
    return 1;
}

extern "C" int32_t logos_emit_source(const char* src) {
    return emit_source_tagged(src, "<metaprog>");
}

// (plan, family) pairs already instantiated. One compile per process, and the
// two drain sites live in different functions — the driver's post-mono loop and
// the dispatch's own early drain — so the set is shared here rather than
// threaded twice.
static std::set<std::string> g_deem_plan_seen;
// CFG hashes already drained, shared by every drain site.
static std::unordered_set<uint64_t> g_early_drained_hashes;

// Escape a string for a Logos string literal (the table render_ctfe_lit's
// str case uses). Shared by every chunk renderer that splices text through a
// metacall argument.
static std::string esc_lit(std::string_view in) {
    std::string out;
    out.reserve(in.size() + 16);
    for (char c : in) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        case '\0': out += "\\0";  break;
        default:   out += c;      break;
        }
    }
    return out;
}

// The CFG documents the factory reads, keyed by content hash: compacted Writ
// docs (root LIT_WSTATIC) from sema's wstatic_cfgs, registered by
// factory_chunk as each demand is drained (ADR 0030 R0 M6: the document is
// handed over as AST, not as rendered text the factory re-parsed).
static std::unordered_map<uint64_t, std::string> g_wstatic_cfgs;

// The ONE factory chunk: `metacall __container_factory("<hex>");` for the
// demand of CFG `hash`. Empty when sema captured no document for it (the
// caller owns that diagnostic). The chunk carries only the hash; the factory
// fetches the document with logos_wstatic_cfg.
// The `"home"` entry of a CFG document (as wstatic_cfg_doc_ packs it: header
// word → LIT_WSTATIC root, VALUE → the map node, ITEMS → its entries), unquoted;
// empty when absent. ADR 0059 D5a: Canon sets it to the declaring package when
// the document names a user type, so the family is emitted where that name
// resolves as written; a document without it stays shared in logos.gen.
static std::string cfg_home(const std::string& doc) {
    namespace la = logos::compiler::ast;
    namespace lh = logos::writ;
    if (doc.size() < sizeof(int64_t)) return {};
    const uint8_t* base = reinterpret_cast<const uint8_t*>(doc.data());
    int64_t w;
    std::memcpy(&w, base, sizeof w);
    if (w == 0 || (w & 1)) return {};
    auto ptr = [](lh::AnyVal v) { return v.is_pointer() ? v.resolve() : nullptr; };
    auto map = [](const uint8_t* p) -> const lh::TinyObjectMap* {
        return p && lh::TypeTag::read_before(p).type_code() == lh::type_hash::TinyObjectMap
            ? reinterpret_cast<const lh::TinyObjectMap*>(p) : nullptr;
    };
    auto text = [](const uint8_t* p) -> std::string_view {
        if (!p || lh::TypeTag::read_before(p).type_code() != lh::type_hash::WritString) return {};
        std::string_view s = reinterpret_cast<const lh::ArenaString*>(p)->view();
        return s.size() >= 2 && s.front() == '"' && s.back() == '"' ? s.substr(1, s.size() - 2) : s;
    };
    const lh::TinyObjectMap* root = map(base + w);
    const lh::TinyObjectMap* top = root ? map(ptr(root->get(la::VALUE.code))) : nullptr;
    const uint8_t* items = top ? ptr(top->get(la::ITEMS.code)) : nullptr;
    if (!items || lh::TypeTag::read_before(items).type_code() != lh::type_hash::Array) return {};
    auto* arr = reinterpret_cast<const lh::ObjectArray*>(items);
    for (uint64_t i = 0; i < arr->size(); ++i) {
        const lh::TinyObjectMap* e = map(ptr(arr->get(i)));
        if (!e || text(ptr(e->get(la::KEY.code))) != "home") continue;
        const lh::TinyObjectMap* v = map(ptr(e->get(la::VALUE.code)));
        return v ? std::string(text(ptr(v->get(la::VALUE.code)))) : std::string{};
    }
    return {};
}

static std::string factory_chunk(const logos::compiler::lir::LProgram& prog, uint64_t hash) {
    auto it = prog.wstatic_cfgs.find(hash);
    if (it == prog.wstatic_cfgs.end() || it->second.empty()) return {};
    g_wstatic_cfgs.emplace(hash, it->second);
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)hash);
    std::string home = cfg_home(it->second);
    std::string chunk;
    chunk += "package " + (home.empty() ? std::string("logos.gen") : home) + ";\n";
    chunk += "use logos.lcm.canon.container_item;\n";
    // The factory's family blobs splice INTO THIS CHUNK's unit, and a
    // generated `impl BtLeaf/BtBranch/Ctr` is trait-checked at COLLECT time
    // against the DECLARING unit's imports (a blob-emitted `use` resolves
    // names too late for that check) — the declaring unit of a drained family
    // is this chunk itself, so it must import the trait hub. The module is
    // loaded transitively (container_item → bt.ops → bt.map) whenever the
    // factory is available, and this `use` rides the chunk from parse time.
    chunk += "use logos.mem.bt.map;\n";
    chunk += "metacall __container_factory(\"";
    chunk += hex;
    chunk += "\");\n";
    return chunk;
}

// The CFG document of `hash_hex` (16 hex digits) as an ExprBlob-ABI buffer:
// `[u64 size][doc bytes]`, the pointer past the prefix (logos_parse_as's ABI),
// so the factory splices it where it splices a parsed fragment. A hash no
// drained demand registered is an ICE: the factory has nothing to build from.
extern "C" const uint8_t* logos_wstatic_cfg(const uint8_t* hash_hex, uint64_t len) {
    std::string hx(reinterpret_cast<const char*>(hash_hex), len);
    auto it = g_wstatic_cfgs.find(std::strtoull(hx.c_str(), nullptr, 16));
    if (it == g_wstatic_cfgs.end()) {
        std::fprintf(stderr, "logos_wstatic_cfg: no CFG document for @hs_%s\n", hx.c_str());
        std::abort();
    }
    uint8_t* buf = static_cast<uint8_t*>(std::malloc(8 + it->second.size()));
    if (!buf) std::abort();
    uint64_t sz = it->second.size();
    std::memcpy(buf, &sz, 8);
    std::memcpy(buf + 8, it->second.data(), it->second.size());
    return buf + 8;
}

// Emit one factory chunk per undrained factory demand. Factored out of the
// driver's post-mono drain loop so the SAME rendering serves every point a
// demand can be discovered — the producer is called where the demand appears,
// not at one privileged phase. Returns the number of chunks emitted;
// `drained` deduplicates by CFG hash.
static int render_factory_chunks(const logos::compiler::lir::LProgram& prog,
                                 std::unordered_set<uint64_t>& drained) {
    bool factory_available = false;
    for (const auto& f : prog.functions)
        if (f && logos::compiler::bare_fn_name(f.name()) == "__container_factory")
            { factory_available = true; break; }
    if (!factory_available) return 0;
    int emitted = 0;
    for (const auto& fd : prog.factory_demands) {
        if (drained.count(fd.cfg_hash)) continue;
        std::string chunk = factory_chunk(prog, fd.cfg_hash);
        if (chunk.empty()) continue;
        if (logos_emit_source(chunk.c_str())) ++emitted;
        drained.insert(fd.cfg_hash);
    }
    return emitted;
}

// ── a deem PLAN meets a generated family ────────────────────────────────────
// A `deem` whose source binds a container CLASS (`map: Map<K, V>`) is recorded
// as a plan rather than compiled at its declaration: which code it becomes is a
// question about the class TOGETHER WITH its type arguments, and that pair only
// exists where the factory generates a family. Here is that place.
//
// The plan is INSTANTIATED, not interpreted: the class parameter is re-spelled
// to the handle the factory just generated and the item is handed to the
// ORDINARY deem pipeline. One query name yields one overload per family, so the
// call site keeps writing the name it wrote — the generated type never appears
// in user source, which was the whole point of binding a class.
//
// Returns the number of chunks emitted; `seen` deduplicates (plan, family)
// across drain rounds and across the two drain sites.
static int render_deem_plan_chunks(const logos::compiler::lir::LProgram& prog,
                                   std::set<std::string>& seen) {
    int emitted = 0;
    for (const auto& inst : prog.deem_plan_insts) {
        const logos::compiler::lir::LProgram::DeemPlan* pp = nullptr;
        for (const auto& q : prog.deem_plans)
            if (q.name == inst.name && q.package == inst.package) { pp = &q; break; }
        if (!pp) continue;
        const auto& p = *pp;
        const std::string& family = inst.family;
        std::string key = p.package + "::" + p.name + "@" + family;
        if (!seen.insert(key).second) continue;
        // Re-spell the class parameter; every other parameter rides verbatim.
        std::string params;
        for (const auto& [nm, ty] : p.params) {
            if (!params.empty()) params += ", ";
            params += nm;
            params += ": ";
            params += nm == p.param_name ? "&" + family : ty;
        }
        // The binding is DECIDED in Logos, not here, and by DEEM, not by
        // Canon. Which container operations a query should use is a join of its
        // demands with the class's capabilities, and neither is readable from
        // C++: the wql AST has no node constants on this side, and Canon's
        // verdicts are computed in the handler. So this renders a metacall to
        // the query compiler and hands over the pieces — the query, the family
        // it runs against, and the class declaration whose facts the verdicts
        // come from. Canon supplies those facts; it does not own the binding.
        std::string chunk;
        chunk += "package logos.gen;\n";
        chunk += "use logos.std.wql.deem_bind;\n";
        chunk += "metacall __deem_bind(\"";
        chunk += esc_lit(p.is_pub ? p.name : ("-" + p.name));
        chunk += "\", \"";
        chunk += esc_lit(params);
        chunk += "\", \"";
        chunk += esc_lit(p.query_text);
        chunk += "\", \"";
        chunk += esc_lit(family);
        // The deem declaration's own package: the item it lowers to lives there
        // (Rust: a macro-emitted item belongs where it was declared), not in
        // this chunk's logos.gen.
        chunk += "\", \"";
        chunk += esc_lit(p.package);
        chunk += "\", \"";
        chunk += esc_lit(p.class_path);
        chunk += "\");\n";
        if (logos_emit_source(chunk.c_str())) ++emitted;
    }
    return emitted;
}

// C++-side thunk staging (metacall sites, item thunks).
static int32_t logos_emit_source_thunk(const char* src) {
    return emit_source_tagged(src, "<metaprog-thunk>");
}

// Slice 3 of metaprog-quote (~/.claude/plans/metaprog-quote.md): item-level
// splice via Writ-bytes. The blob is a complete arena snapshot of a one-
// module Writ document (same shape as parser output). Host reconstructs
// it via from_bytes_copy and pushes onto the asts vector — sema's next
// iteration sees it like any other source file. Slice 4 will produce these
// bytes from quote_item! literals; for now Slice 3 has a test fixture that
// parses a string and hands its bytes back, just to exercise the seam.
//
// Dedup: hash (size, content) so a handler that always emits the same
// blob converges in 2 iters (mirrors logos_emit_source's string dedup).
// --stats: time the compiler spends inside the callbacks a running
// metaprogram makes (parsing a piece of source, splicing an emitted item).
// They run NESTED in a JIT run, so no phase timer sees them on their own.
struct CallbackStat { std::atomic<int64_t> ns{0}; std::atomic<int64_t> calls{0}; };
static CallbackStat g_cb_parse_as, g_cb_emit_item;
struct CallbackTimer {
    CallbackStat& s;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    explicit CallbackTimer(CallbackStat& st) : s(st) {}
    ~CallbackTimer() {
        s.ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - t0).count();
        s.calls += 1;
    }
};

// The FILENAME is the channel tag, as for emit_source_tagged: a metacall thunk
// built as a blob (sema's THUNK_BLOB) is "<metaprog-thunk>", JIT-only and never
// archived, exactly like a thunk source; "<metaprog-blob>" is a generated item.
static int32_t emit_item_blob_tagged(const uint8_t* data, uint64_t size, const char* tag);
extern "C" int32_t logos_emit_item_blob(const uint8_t* data, uint64_t size) {
    return emit_item_blob_tagged(data, size, "<metaprog-blob>");
}
static int32_t emit_thunk_blob(const std::string& b) {
    return emit_item_blob_tagged(reinterpret_cast<const uint8_t*>(b.data()), b.size(),
                                 "<metaprog-thunk>");
}
static int32_t emit_item_blob_tagged(const uint8_t* data, uint64_t size, const char* tag) {
    CallbackTimer _cbt{g_cb_emit_item};
    if (!g_any_emitted || !g_asts || !g_filenames || !g_from_binary
        || !data || size == 0) return 0;
    static std::set<std::string> blob_seen;
    std::string key(reinterpret_cast<const char*>(data), size);
    if (!blob_seen.insert(key).second) return 0;
    auto doc = logos::writ::from_bytes_copy(data, size);
    if (!doc) {
        std::fprintf(stderr, "logos_emit_item_blob: from_bytes_copy failed\n");
        blob_seen.erase(key);
        return 0;
    }
    g_asts->push_back(std::move(doc).get());
    g_filenames->emplace_back(tag);
    g_from_binary->push_back(false);
    if (g_module_ids) g_module_ids->push_back(g_self_module_id);
    push_ast_unit_key();  // UnitGraph §1.2 — fifth array, RE-SYNCED then pushed
    *g_any_emitted = true;
    record_emit_provenance();
    return 1;
}

// Slice 5a.1 of metaprog-quote: substitution variant of emit_item_blob.
// Reads a `QuoteItemBlob` POD struct from `blob_ptr`, snapshots the
// template into a fresh arena, walks the document's ITEMS array, and
// for every item-TOM that carries a `NAME_VAR` placeholder (an integer
// index, written by `lower_quote_item` in phase 3) replaces it with a
// freshly-allocated NAME string drawn from `idents[idx]`. Then forwards
// to the same `g_asts->push_back` path as `logos_emit_item_blob`.
//
// Layout of QuoteItemBlob (mirrors stdlib/std/compiler/metaprog/ast.logos):
//   { template_ptr: *const u8, template_size: u64, idents_blob: *const u8 }
// `idents_blob` is null or an owned heap allocation laid out as:
//   [u64 N] [N × IdentPod{ptr,len}] [packed bytes...]
// IdentPod.ptr is absolute and points into the same blob's byte section.
// Built by `qib_pack_idents` in the metaprog stdlib; lifetime owned by
// the calling thunk (freed via `qib_free_idents` after splice).
// UnitGraph §1.2 — declare the compile UNIT that every item emitted until the
// matching pop belongs to. `stdlib/lcm/canon/container_item.logos` computes
// exactly this string (`fam.push_str("Hs"); fam.push_str(hash_hex)`) and used
// to throw it away; passing it here is what lets one container FAMILY become
// one object file, cacheable on its own content hash.

extern "C" void logos_emit_unit_push(const char* key) {
    g_emit_unit_stack.push_back(g_emit_unit_key);
    g_emit_unit_key = (key && *key) ? std::string(key) : std::string();
}
extern "C" void logos_emit_unit_pop() {
    // A pop with nothing pushed is a metaprogram bug, not a reason to crash the
    // compiler: the dispatcher re-clears the stack per invocation anyway, so
    // the blast radius is one hook.
    if (g_emit_unit_stack.empty()) { g_emit_unit_key.clear(); return; }
    g_emit_unit_key = std::move(g_emit_unit_stack.back());
    g_emit_unit_stack.pop_back();
}

// Where an antiquoted identifier lands, by the node carrying it: the slot the
// same text parses to. One table for the three substitutions (an item quote's
// scalar and repeat paths, an expression quote).
//   LIT_STR `##name`, REL_BIND `rel r = #fn` -> VALUE; STATIC_CALL `#T::m()` ->
//   RECEIVER; FIELD_READ `x.#f` -> FIELD; CALL `#f(args)` -> CALLEE (its ARGS
//   then a bare list, see unwrap_call_args); `E::#v` (variant pattern or
//   literal carrying NAME) -> FIELD; anything else -> NAME.
// A Writ string literal's VALUE: the text quoted and escaped.
static std::string writ_str_quoted_(std::string_view t) {
    std::string q = "\"";
    for (char c : t)
        q += c == '"' ? "\\\"" : c == '\\' ? "\\\\" : c == '\n' ? "\\n" : c == '\t' ? "\\t"
           : c == '\r' ? "\\r" : c == '\0' ? "\\0" : std::string(1, c);
    return q + '"';
}
// An Ident at a Writ value (`#( "k": #names ),*` in a quote, ADR 0059 gaps d/e)
// is the Writ string of its text: VALUE quoted, the node a WRIT_STR.
static bool writ_ident_string_(logos::writ::Writ& doc, uint32_t off, std::string_view text) {
    namespace la = logos::compiler::ast;
    auto se = doc.make_string(writ_str_quoted_(text));
    if (!se) return false;
    auto t = logos::writ::TinyMapView(logos::writ::arena_offset_t(off), doc.holder());
    (void)t.put(la::VALUE.code, logos::writ::AnyVal::from_offset(logos::writ::WritAccess::base(doc), se->offset()));
    t = logos::writ::TinyMapView(logos::writ::arena_offset_t(off), doc.holder());
    (void)t.put(la::CODE.code, logos::writ::AnyVal::from_value<int32_t>(la::WRIT_STR.code));
    t = logos::writ::TinyMapView(logos::writ::arena_offset_t(off), doc.holder());
    t.remove(la::NAME_VAR.code);
    return true;
}
static uint8_t antiquote_ident_slot(int32_t nc, bool has_name, bool has_qual) {
    namespace la = logos::compiler::ast;
    if (nc == la::LIT_STR.code || nc == la::REL_BIND.code || nc == la::WRIT_ANTIQUOT.code) return la::VALUE.code;
    if (nc == la::STATIC_CALL.code) return la::RECEIVER.code;
    if (nc == la::FIELD_READ.code) return la::FIELD.code;
    if (nc == la::CALL.code && !has_qual) return la::CALLEE.code;
    if ((nc == la::PAT_VARIANT.code || nc == la::PAT_VARIANT_DATA.code ||
         nc == la::ENUM_LIT.code || nc == la::ENUM_LIT_DATA.code) && has_name)
        return la::FIELD.code;
    return la::NAME.code;
}
// A CALL whose callee became CALLEE: its ARGS as `f(args)` parses — the bare
// list, not the `{ITEMS}` wrapper the quote grammar builds.
static void unwrap_call_args(logos::writ::Writ& doc, uint32_t off) {
    namespace la = logos::compiler::ast;
    namespace lh = logos::writ;
    auto tom = lh::TinyMapView(lh::arena_offset_t(off), doc.holder());
    if (!tom.has_key(la::ARGS.code)) return;
    lh::AnyVal w = tom.get(la::ARGS.code);
    if (!w.is_pointer() || lh::TypeTag::read_before(w.resolve()).type_code() != lh::type_hash::TinyObjectMap) return;
    auto wm = lh::as_tinymap(w, doc.holder());
    lh::AnyVal it = wm.has_key(la::CODE.code) ? lh::AnyVal{} : wm.get(la::ITEMS.code);
    if (it.is_pointer())
        (void)tom.put(la::ARGS.code, lh::AnyVal::from_offset(lh::WritAccess::base(doc),
                                                              it.to_offset(lh::WritAccess::base(doc))));
}

// ADR 0059 R2: a value antiquote — a TypeH (its index), bool, string or integer
// (its bits, sign-extended by width) — read from the value's own memory.
struct AqValue { uint8_t tag = 0; unsigned __int128 bits = 0; std::string text; };
static AqValue aq_read_(const uint8_t* p, uint8_t tag) {
    namespace lc = logos::compiler;
    AqValue v{tag};
    if (!p) return v;
    if (tag == lc::kAqTypeH) { uint32_t x; std::memcpy(&x, p, 4); v.bits = x; }
    else if (tag == lc::kAqBool) v.bits = *p & 1;
    else if (tag == lc::kAqStr) {   // &str {ptr, len}; String {data, nbytes, cap}
        struct { const char* ptr; uint64_t len; } s;
        std::memcpy(&s, p, sizeof s);
        if (s.ptr && s.len) v.text.assign(s.ptr, s.len);
    } else if (tag >= lc::kAqInt0 && tag - lc::kAqInt0 < std::size(lc::kAqIntKinds)) {
        const auto& ik = lc::kAqIntKinds[tag - lc::kAqInt0];
        std::memcpy(&v.bits, p, ik.bytes);
        if (ik.is_signed && ik.bytes < 16 && (p[ik.bytes - 1] & 0x80))
            v.bits |= ~((static_cast<unsigned __int128>(1) << (8 * ik.bytes)) - 1);
    }
    return v;
}
// ADR 0059 gap (b): `x.#i` with an unsigned integer is a tuple index (as Rust's
// `syn::Index`): its decimal text, the node's FIELD under TUPLE_INDEX.
static bool aq_tuple_index_(const AqValue& v, std::string& dec, std::string& why) {
    namespace lc = logos::compiler;
    const unsigned ki = unsigned(v.tag - lc::kAqInt0);
    if (v.tag < lc::kAqInt0 || ki >= std::size(lc::kAqIntKinds) || lc::kAqIntKinds[ki].is_signed) {
        why = "a field selector `x.#i` takes an Ident or an unsigned integer (a tuple index)";
        return false;
    }
    unsigned __int128 m = v.bits;
    dec.clear();
    do { dec.insert(dec.begin(), char('0' + int(m % 10))); m /= 10; } while (m);
    return true;
}
// The node a value becomes; 0 with `why` on a refusal. `params`: the generic
// parameters declared around the splice (null: some are antiquoted — unknown).
static uint32_t aq_node_(logos::writ::Writ& doc, const AqValue& v, const std::vector<std::string>* params,
                         std::string& why, bool writ, bool tyarg = false);

// UnitGraph §1.2 — the DECLARING form. `unit_key` names the compile unit the
// emitted items belong to; an emitter that already computed a family identity
// (stdlib/lcm/canon/container_item.logos builds exactly this string) passes it
// instead of throwing it away and letting a later pass re-derive the partition
// by parsing mangled symbols. Empty/null → the items are unattributed and land
// in Common, which is the pre-existing behaviour.
extern "C" int32_t logos_emit_item_blob_subst_in(const void* blob_ptr,
                                                 const char* unit_key);
// The historical symbol, kept verbatim so stdlib callers that do not know
// their unit keep working: _subst(b) == _subst_in(b, "").
extern "C" int32_t logos_emit_item_blob_subst(const void* blob_ptr) {
    return logos_emit_item_blob_subst_in(blob_ptr, nullptr);
}

// The PACKAGE a spliced quote lands in. Empty: the metacall site's (the
// originating user module's), which is what every emitter wanted until one did
// not — `logos.std.wql.deem_bind` renders its metacall into a `package
// logos.gen;` chunk while the item it emits has to live in the package the
// container CLASS was declared in, or the call site cannot see the overload.
// Set only for the duration of `logos_emit_item_blob_subst_pkg`.
static std::string g_emit_pkg_override;

// `_subst`, landing the item in package `pkg` (dotted, NUL-terminated) instead
// of the metacall site's. Null/empty `pkg` = `_subst`.
extern "C" int32_t logos_emit_item_blob_subst_pkg(const void* blob_ptr, const char* pkg) {
    std::string prev = std::move(g_emit_pkg_override);
    g_emit_pkg_override = (pkg && *pkg) ? std::string(pkg) : std::string();
    int32_t r = logos_emit_item_blob_subst_in(blob_ptr, nullptr);
    g_emit_pkg_override = std::move(prev);
    return r;
}

extern "C" int32_t logos_emit_item_blob_subst_in(const void* blob_ptr,
                                                 const char* unit_key) {
    CallbackTimer _cbt{g_cb_emit_item};
    if (!g_any_emitted || !g_asts || !g_filenames || !g_from_binary
        || !blob_ptr) return 0;
    // Scoped so every `return 0;` below restores it — a leaked key would stamp
    // the NEXT emitter's items with this family and silently mis-partition them.
    //
    // A NULL/empty `unit_key` means "inherit the ambient scope", NOT "clear it".
    // The difference is load-bearing: the historical `_subst` symbol forwards
    // here with no key, and clearing on that path cancelled every declaration
    // made by logos_emit_unit_push — measured as 0 of 415 documents attributed
    // while the emitter was demonstrably calling push. An override has to be
    // something the caller asked for.
    struct UnitKeyScope {
        std::string prev;
        bool        active;
        explicit UnitKeyScope(const char* k)
            : prev(g_emit_unit_key), active(k && *k) {
            if (active) g_emit_unit_key = std::string(k);
        }
        ~UnitKeyScope() { if (active) g_emit_unit_key = std::move(prev); }
    } _uk_scope{unit_key};

    namespace la = logos::compiler::ast;
    using logos::writ::AnyVal;
    using logos::writ::ArenaString;
    using logos::writ::WritAccess;
    using logos::writ::ObjectArray;
    using logos::writ::TinyObjectMap;
    using logos::writ::TinyMapView;
    using logos::writ::ArrayView;
    using logos::writ::MapView;
    using logos::writ::as_tinymap;
    using logos::writ::as_array;
    using logos::writ::arena_offset_t;
    using logos::writ::copy_object_into;

    struct IdentPod { const uint8_t* ptr; uint64_t len; };
    struct BlobEntry { uint64_t offset; uint64_t size; };
    // T2-30 nested repeat: `inner_counts_offset==0` → flat depth-1 cursor
    // (`count` pods at `pods_offset`). Nonzero → ragged depth-2 cursor:
    // `count` = OUTER count O; `count` u64 sub-lengths live at
    // inner_counts_offset; pods_offset holds the FLATTENED inner idents
    // (CSR). Inner ident [o][n] = pods[prefix_sum(inner_counts,o)+n].
    struct CursorHdr { uint64_t count; uint64_t pods_offset; uint64_t inner_counts_offset; uint64_t typeh; };
    struct BlobPod {
        const uint8_t* template_ptr;
        uint64_t template_size;
        const uint8_t* idents_blob;
        const uint8_t* blobs_blob;
        const uint8_t* cursors_blob;
        const uint8_t* values_blob;   // logos_qib_pack_values
    };
    const auto* blob = reinterpret_cast<const BlobPod*>(blob_ptr);
    if (!blob->template_ptr || blob->template_size == 0) return 0;

    uint64_t idents_count = 0;
    const IdentPod* idents = nullptr;
    if (blob->idents_blob) {
        idents_count = *reinterpret_cast<const uint64_t*>(blob->idents_blob);
        idents = reinterpret_cast<const IdentPod*>(blob->idents_blob + 8);
    }
    uint64_t blobs_count = 0;
    const BlobEntry* blob_entries = nullptr;
    if (blob->blobs_blob) {
        blobs_count = *reinterpret_cast<const uint64_t*>(blob->blobs_blob);
        blob_entries =
            reinterpret_cast<const BlobEntry*>(blob->blobs_blob + 8);
    }
    uint64_t cursors_count = 0;
    const CursorHdr* cursor_hdrs = nullptr;
    const uint8_t* cursors_base = nullptr;
    if (blob->cursors_blob) {
        cursors_count = *reinterpret_cast<const uint64_t*>(blob->cursors_blob);
        cursor_hdrs = reinterpret_cast<const CursorHdr*>(blob->cursors_blob + 8);
        cursors_base = blob->cursors_blob;
    }

    // Dedupe across iterations: hash template bytes plus each ident's
    // bytes plus each blob's body. Two calls that produce identical
    // output converge in 2 iters.
    static std::set<std::string> blob_seen;
    std::string key(reinterpret_cast<const char*>(blob->template_ptr),
                    blob->template_size);
    for (uint64_t i = 0; i < idents_count; ++i) {
        const auto& idp = idents[i];
        key.push_back('\x1f');  // unit-separator, can't appear in idents
        if (idp.ptr && idp.len) {
            key.append(reinterpret_cast<const char*>(idp.ptr), idp.len);
        }
    }
    for (uint64_t i = 0; i < blobs_count; ++i) {
        key.push_back('\x1e');
        const auto& be = blob_entries[i];
        if (be.size > 0) {
            key.append(reinterpret_cast<const char*>(blob->blobs_blob + be.offset),
                       be.size);
        }
    }
    for (uint64_t i = 0; i < cursors_count; ++i) {
        key.push_back('\x1d');
        const auto& ch = cursor_hdrs[i];
        const auto* pods = reinterpret_cast<const IdentPod*>(
            cursors_base + ch.pods_offset);
        // Total pod count: flat (depth-1) = count; ragged (depth-2) = Σ
        // inner_counts (count = OUTER count there). Both layouts store all
        // idents contiguously at pods_offset, so one linear sweep keys them.
        uint64_t total_pods = ch.count;
        if (ch.inner_counts_offset != 0) {
            const auto* ic = reinterpret_cast<const uint64_t*>(
                cursors_base + ch.inner_counts_offset);
            total_pods = 0;
            for (uint64_t o = 0; o < ch.count; ++o) total_pods += ic[o];
        }
        for (uint64_t j = 0; j < total_pods; ++j) {
            key.push_back('\x1c');
            if (pods[j].ptr && pods[j].len > 0) {
                key.append(reinterpret_cast<const char*>(pods[j].ptr),
                           pods[j].len);
            }
        }
    }
    // [u64 n][u64 total][n × {tag, lo, hi, off, len}][bytes] (logos_qib_pack_values)
    std::vector<AqValue> values;
    uint64_t values_bytes = 0;
    if (blob->values_blob) {
        const auto* h = reinterpret_cast<const uint64_t*>(blob->values_blob);
        values_bytes = h[1];
        for (uint64_t i = 0; i < h[0]; ++i) {
            const uint64_t* r = h + 2 + 5 * i;
            AqValue v{uint8_t(r[0]), static_cast<unsigned __int128>(r[2]) << 64 | r[1]};
            v.text.assign(reinterpret_cast<const char*>(blob->values_blob + r[3]), r[4]);
            values.push_back(std::move(v));
        }
        key.push_back('\x1a');
        key.append(reinterpret_cast<const char*>(blob->values_blob), values_bytes);
    }
    if (!g_emit_pkg_override.empty()) {
        // the same quote landed in two packages is two items
        key.push_back('\x1b');
        key.append(g_emit_pkg_override);
    }
    if (!blob_seen.insert(key).second) {
        return 0;
    }

    auto doc_e = logos::writ::from_bytes_copy(blob->template_ptr,
                                                blob->template_size);
    if (!doc_e) {
        std::fprintf(stderr,
            "logos_emit_item_blob_subst: from_bytes_copy failed\n");
        blob_seen.erase(key);
        return 0;
    }
    auto doc = std::move(doc_e).get();

    // `doc` is a GrowableSingleChunk arena: an allocation that reallocs it
    // FREES the old chunk, dangling the raw pointers deep_copy_object /
    // expand_cursor_in_subtree hold into it mid-operation. Front-load a
    // single realloc NOW (nothing points into doc yet) to a size that bounds
    // the whole expansion, so no later allocation reallocs. Each repeat
    // iteration copies a body ≤ template_size, and total iterations across
    // all levels ≤ 2 × Σ(cursor pods); plus the substituted ident bytes.
    {
        uint64_t total_idents = 0, total_str = 0, typeh_pods = 0;
        for (uint64_t i = 0; i < cursors_count; ++i) {
            const auto& ch = cursor_hdrs[i];
            uint64_t tp = ch.count;
            if (ch.inner_counts_offset != 0) {
                const auto* ic = reinterpret_cast<const uint64_t*>(
                    cursors_base + ch.inner_counts_offset);
                tp = 0;
                for (uint64_t o = 0; o < ch.count; ++o) tp += ic[o];
            }
            const auto* pods = reinterpret_cast<const IdentPod*>(
                cursors_base + ch.pods_offset);
            total_idents += tp;
            typeh_pods += ch.typeh ? tp : 0;   // each one a type tree, sized as a value antiquote
            for (uint64_t j = 0; j < tp; ++j) total_str += pods[j].len;
        }
        // total_str doubles as the blob-cursor byte budget: each pod is a
        // serialized doc spliced (copied in) exactly once, and the copied-in
        // object graph is bounded by ~its serialized size; 2× covers slack.
        //
        // ⚠ AND THE PLAIN `#(blob)` SPLICES HAVE TO BE IN THE BOUND TOO. Every
        // entry of `blobs_blob` is a serialized doc that `try_blob_splice` /
        // `try_inline_stmt_blobs` copies into `doc`, and its bytes are NOT part
        // of `template_size` — the template holds a placeholder. Omitting them
        // made the bound a function of the TEMPLATE only, so a quote whose
        // fragments are large (a join body of a few hundred statements) reallocd
        // the chunk mid-walk, dangled every raw pointer the walk holds, and
        // emitted an AST whose BODY offset points at freed memory: sema then
        // segfaulted in `map_of`, or — just under the threshold — reported "not
        // all paths return a value" about a body that plainly does. The
        // `--gen-dir` render of the same doc came out correct, which is what made
        // it read as a front-end bug rather than an arena one.
        uint64_t total_blob_bytes = 0;
        for (uint64_t i = 0; i < blobs_count; ++i) total_blob_bytes += blob_entries[i].size;
        size_t bound = static_cast<size_t>(blob->template_size)
                         * (2 * total_idents + 2)
                     + static_cast<size_t>(total_str) * 2
                     + static_cast<size_t>(total_blob_bytes) * 4 + 65536
                     + static_cast<size_t>(values_bytes) * 8 + (values.size() + typeh_pods) * 16384;
        if (!WritAccess::arena(doc).reserve(bound)) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: reserve(%zu) failed — the quote's "
                "expansion does not fit\n", bound);
            blob_seen.erase(key);
            return 0;
        }
    }
    // The bound above is the ONLY thing standing between the walk and a realloc,
    // so it is CHECKED rather than trusted. What must not happen is the head chunk
    // MOVING: `doc` is GrowableSingleChunk, so growth reallocates the one chunk in
    // place of adding a second — `chunk_count()` stays 1 either way and says
    // nothing. The base pointer is the fact that matters, and if it changed then
    // every raw pointer the walk held was already freed.
    const uint8_t* doc_base_before = WritAccess::base(doc);

    // Substitute placeholders. Root is MODULE TOM with ITEMS array.
    auto root_off = WritAccess::root_offset(doc);
    auto root_ptr = [&]() {
        return TinyMapView(arena_offset_t(root_off.value()), doc.holder());
    };
    // Recursive walker: every TOM with NAME_VAR(int idx) gets the slot
    // replaced by NAME(string) drawn from idents[idx]. Mirrors the dst
    // walker in lower_quote_item, so placeholders at any nesting depth
    // (struct field name, fn arg name, type ref name, …) are resolved.
    namespace lh = logos::writ;
    bool subst_failed = false;
    // A failed substitution drops the whole item; that is an ERROR of the
    // emitting hook, never a log line (a dropped impl surfaced only at a
    // consumer as a missing method). `subst_why` names the first cause.
    std::string subst_why;
    struct SubstFailReport {
        const bool& failed; const std::string& why;
        ~SubstFailReport() {
            if (!failed) return;
            std::string m = "quote_item!: " + (why.empty() ? std::string("substitution failed") : why)
                          + "; the quoted item is not emitted";
            logos_metaprog_error(m.c_str());
        }
    } subst_fail_report{subst_failed, subst_why};
    // The generic parameters the items around the walk declare (impl → item → fn),
    // for a spliced type parameter; unknown once any is antiquoted (sema decides).
    std::vector<std::string> aq_params;
    int aq_params_unknown = 0;

    // Splice helper: if `child_off` is a TOM placeholder with NAME_VAR(neg
    // idx), deep-copy the corresponding ExprBlob's root expr into `doc`
    // and call `replace_in_parent(new_off)` to point the parent's slot at
    // the spliced subtree. Returns true iff a splice was attempted (caller
    // skips recursion). Sets `subst_failed` on any internal error.
    auto try_blob_splice = [&](uint32_t child_off,
                               std::function<void(uint32_t)> replace_in_parent)
            -> bool {
        auto ctom = logos::writ::TinyMapView(arena_offset_t(child_off), doc.holder());
        if (!la::has_name_var(ctom)) return false;
        AnyVal nv = ctom.get(la::NAME_VAR.code);
        if (!nv.is_value()) return false;
        int32_t enc = nv.as_value<int32_t>();
        if (enc >= 0 && (enc & 0x1000000)) {   // ADR 0059 R2: a value antiquote
            const uint32_t vi = uint32_t(enc & 0xFFFFFF);
            if (vi < values.size() && ctom.get(la::CODE.code).as_value<int32_t>() == la::FIELD_READ.code) {
                std::string dec;
                if (!aq_tuple_index_(values[vi], dec, subst_why)) { subst_failed = true; return true; }
                auto se = doc.make_string(dec);
                if (!se) { subst_failed = true; return true; }
                auto t = logos::writ::TinyMapView(arena_offset_t(child_off), doc.holder());
                (void)t.put(la::FIELD.code, AnyVal::from_offset(WritAccess::base(doc), se->offset()));
                t = logos::writ::TinyMapView(arena_offset_t(child_off), doc.holder());
                (void)t.put(la::CODE.code, AnyVal::from_value<int32_t>(la::TUPLE_INDEX.code));
                t.remove(la::NAME_VAR.code);
                return false;   // the receiver is substituted as any child
            }
            const uint32_t n = vi < values.size()
                ? aq_node_(doc, values[vi], aq_params_unknown ? nullptr : &aq_params, subst_why,
                           ctom.get(la::CODE.code).as_value<int32_t>() == la::WRIT_ANTIQUOT.code,
                           ctom.get(la::CODE.code).as_value<int32_t>() == la::TYPE_REF.code) : 0;
            if (!n) { subst_failed = true; return true; }
            replace_in_parent(n);
            return true;
        }
        if (enc >= 0 || blobs_count == 0) return false;
        uint64_t bidx = static_cast<uint64_t>(-enc - 1);
        if (bidx >= blobs_count) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: blob idx %llu out of range (count=%llu)\n",
                (unsigned long long)bidx,
                (unsigned long long)blobs_count);
            subst_failed = true; return true;
        }
        const auto& be = blob_entries[bidx];
        if (be.size == 0) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: blob[%llu] empty\n",
                (unsigned long long)bidx);
            subst_why = std::format("spliced blob #{} is empty (its parse failed)", bidx);
            subst_failed = true; return true;
        }
        if (AnyVal cv = ctom.get(la::CODE.code); cv.is_value()) {
            subst_why = frag_misfit_(blob_frag_(blob->blobs_blob + be.offset), cv.as_value<int32_t>());
            if (!subst_why.empty()) { subst_failed = true; return true; }
        }
        auto inner_e = logos::writ::from_bytes_copy(
            blob->blobs_blob + be.offset, be.size);
        if (!inner_e) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: blob[%llu] from_bytes_copy failed\n",
                (unsigned long long)bidx);
            subst_failed = true; return true;
        }
        auto inner_doc = std::move(inner_e).get();
        const uint8_t* ib = WritAccess::base(inner_doc);
        auto inner_root_off = WritAccess::root_offset(inner_doc).value();
        const void* inner_root = ib + inner_root_off;
        auto cp_e = copy_object_into(inner_root, ib, doc);
        if (!cp_e) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: copy_object_into failed\n");
            subst_failed = true; return true;
        }
        void* dst_obj = cp_e.get();
        uint32_t dst_off = static_cast<uint32_t>(
            reinterpret_cast<uint8_t*>(dst_obj) - WritAccess::base(doc));
        replace_in_parent(dst_off);
        return true;
    };

    // Blob-cursor splice (Vec<ExprBlob> cursor, encoding bit 0x800000): if
    // the TOM at `noff` is a blob-cursor placeholder whose pod resolves at
    // repeat iteration `iter`, deep-copy that pod's serialized expr into
    // `doc` and return the copy's offset (caller repoints the parent slot).
    // Returns 0 when `noff` is not a blob-cursor placeholder or the pod is
    // out of range; sets subst_failed on a real error.
    // The pod a cursor names at repeat iteration `iter`: depth 1 by `iter`; depth 2 by
    // (pin - 1, iter) once pinned by the outer expansion; -1 when none (unpinned, out of range).
    auto cursor_pod = [&](const CursorHdr& ch, int32_t pin, uint64_t iter) -> int64_t {
        if (ch.inner_counts_offset == 0) return iter < ch.count ? int64_t(iter) : -1;
        const auto* ic = reinterpret_cast<const uint64_t*>(cursors_base + ch.inner_counts_offset);
        const uint64_t o = uint64_t(pin - 1);
        if (pin == 0 || o >= ch.count || iter >= ic[o]) return -1;
        uint64_t base = 0;
        for (uint64_t t = 0; t < o; ++t) base += ic[t];
        return int64_t(base + iter);
    };
    auto try_cursor_blob_splice = [&](uint32_t noff, uint64_t iter) -> uint32_t {
        if (cursors_count == 0) return 0;
        auto ntom = logos::writ::TinyMapView(arena_offset_t(noff), doc.holder());
        if (!la::has_name_var(ntom)) return 0;
        AnyVal nv = ntom.get(la::NAME_VAR.code);
        if (!nv.is_value()) return 0;
        int32_t enc = nv.as_value<int32_t>();
        if (enc < 0 || (enc & 0x400000) == 0) return 0;
        int32_t cidx = enc & 0xFF;
        if (static_cast<uint64_t>(cidx) >= cursors_count) return 0;
        const auto& ch = cursor_hdrs[cidx];
        const auto* pods = reinterpret_cast<const IdentPod*>(
            cursors_base + ch.pods_offset);
        if (ch.typeh) {   // ADR 0059 R2b: a TypeH cursor splices its element's type tree, as `#ty` does
            const int64_t pi = cursor_pod(ch, (enc >> 8) & 0x3FFF, iter);
            if (pi < 0) return 0;   // a depth-2 cursor before its pin: expand_cursor_in_subtree pins it
            const uint32_t n = aq_node_(doc, aq_read_(pods[pi].ptr, logos::compiler::kAqTypeH),
                                        aq_params_unknown ? nullptr : &aq_params, subst_why, false);
            if (!n) subst_failed = true;
            return n;
        }
        if ((enc & 0x800000) == 0 || iter >= ch.count) return 0;
        const auto& pod = pods[iter];
        if (!pod.ptr || pod.len == 0) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: blob cursor %d pod %llu empty\n",
                cidx, (unsigned long long)iter);
            subst_failed = true; return 0;
        }
        if (AnyVal cv = ntom.get(la::CODE.code); cv.is_value()) {
            subst_why = frag_misfit_(blob_frag_(pod.ptr), cv.as_value<int32_t>());
            if (!subst_why.empty()) { subst_failed = true; return 0; }
        }
        auto inner_e = logos::writ::from_bytes_copy(pod.ptr, pod.len);
        if (!inner_e) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: blob cursor from_bytes_copy failed\n");
            subst_failed = true; return 0;
        }
        auto inner_doc = std::move(inner_e).get();
        const uint8_t* ib = WritAccess::base(inner_doc);
        auto inner_root_off = WritAccess::root_offset(inner_doc).value();
        auto cp_e = copy_object_into(ib + inner_root_off, ib, doc);
        if (!cp_e) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: blob cursor copy_object_into failed\n");
            subst_failed = true; return 0;
        }
        return static_cast<uint32_t>(
            reinterpret_cast<uint8_t*>(cp_e.get()) - WritAccess::base(doc));
    };

    // Cursor expansion (item-level REPEAT_GROUP): substitutes
    // NAME_VAR(int with bit 30 set) → NAME(cursor_hdrs[idx].pods[iter])
    // throughout a freshly cloned subtree. Cursor placeholders only —
    // ident/blob placeholders in the body remain for the outer subst_walk.
    // Blob-cursor placeholders (bit 0x800000) are spliced from the PARENT
    // side (slot replacement) via try_cursor_blob_splice.
    std::function<void(uint32_t, uint64_t)> expand_cursor_in_subtree;
    expand_cursor_in_subtree = [&](uint32_t off, uint64_t iter) {
        uint8_t* dbase = WritAccess::base(doc);
        auto tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
        if (la::has_name_var(tom)) {
            AnyVal nv = tom.get(la::NAME_VAR.code);
            if (nv.is_value()) {
                int32_t enc = nv.as_value<int32_t>();
                if (enc >= 0 && (enc & 0x400000) != 0
                    && (enc & 0x800000) == 0) {
                    // Encoding: bit 22 = is-cursor, bit 23 = blob cursor
                    // (spliced by the parent, skipped here), bits 0-7 =
                    // cursor index, bits 8-21 = pinned-outer-index + 1
                    // (0 = unpinned).
                    // T2-30: a depth-2 cursor (inner_counts_offset != 0) seen
                    // unpinned during OUTER expansion records its outer index
                    // (iter) into bits 8-21 and stays a placeholder; the inner
                    // REPEAT_GROUP it sits in is expanded later by subst_walk,
                    // at which point the pin selects the right inner sublist.
                    int32_t cidx = enc & 0xFF;
                    int32_t pin  = (enc >> 8) & 0x3FFF;   // 0 = unpinned
                    int64_t pod_idx = -1;
                    if (static_cast<uint64_t>(cidx) < cursors_count) {
                        const auto& chh = cursor_hdrs[cidx];
                        if (chh.inner_counts_offset != 0 && pin == 0) {
                            // depth-2, outer phase: pin outer = iter, keep node.
                            if (iter + 1 <= 0x3FFF) {
                                int32_t pinned = enc | (int32_t)((iter + 1) << 8);
                                (void)tom.put(la::NAME_VAR.code,
                                    AnyVal::from_value<int32_t>(pinned));
                            }
                            // fall through: no substitution this phase.
                        } else if (!chh.typeh) {   // a TypeH cursor is spliced by the parent
                            pod_idx = cursor_pod(chh, pin, iter);
                        }
                    }
                    if (pod_idx >= 0) {
                        const auto& ch = cursor_hdrs[cidx];
                        {
                            const auto* pods = reinterpret_cast<const IdentPod*>(
                                cursors_base + ch.pods_offset);
                            const auto& pod = pods[pod_idx];
                            auto str_e = doc.make_string(
                                std::string_view(
                                    reinterpret_cast<const char*>(pod.ptr),
                                    pod.len));
                            if (str_e) {
                                uint32_t name_off = str_e->offset().value();
                                dbase = WritAccess::base(doc);
                                tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                                // LIT_STR placeholder (`##field`) → ident text
                                // into VALUE (str label); VAR_REF → NAME.
                                // (T2-22 str-position antiquot, repeat path.)
                                // `E::#v` variant pattern → FIELD (the
                                // scalar path's routing, repeat twin).
                                int32_t nc = 0;
                                if (tom.has_key(la::CODE.code) && tom.get(la::CODE.code).is_value())
                                    nc = tom.get(la::CODE.code).as_value<int32_t>();
                                const uint8_t slot = antiquote_ident_slot(nc, tom.has_key(la::NAME.code),
                                                                          tom.has_key(la::QUAL_PARTS.code));
                                if (nc == la::WRIT_ANTIQUOT.code) {
                                    if (!writ_ident_string_(doc, off, std::string_view(
                                            reinterpret_cast<const char*>(pod.ptr), pod.len))) subst_failed = true;
                                    dbase = WritAccess::base(doc);
                                    tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                                    return;
                                }
                                if (slot == la::CALLEE.code) {
                                    unwrap_call_args(doc, off);
                                    dbase = WritAccess::base(doc);
                                    tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                                }
                                (void)tom.put(slot,
                                    AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(name_off)));
                                dbase = WritAccess::base(doc);
                                tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                                tom.remove(la::NAME_VAR.code);
                                // A lifetime (`'a`, a derive's `#( #lparams ),*`) in a type-param
                                // or type-arg slot is a LIFETIME_PARAM node, as the grammar
                                // parses `<'a>` — not a type named `'a`.
                                if (slot == la::NAME.code && pod.len > 1 && pod.ptr[0] == '\'' &&
                                    tom.has_key(la::CODE.code)) {
                                    AnyVal cv = tom.get(la::CODE.code);
                                    int32_t nc = cv.is_value() ? cv.as_value<int32_t>() : 0;
                                    if (nc == la::TYPE_PARAM.code || nc == la::TYPE_REF.code) {
                                        (void)tom.put(la::CODE.code, AnyVal::from_value(int32_t(la::LIFETIME_PARAM.code)));
                                        dbase = WritAccess::base(doc);
                                        tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        // Snapshot children before recursion (puts may have rebased). Keys
        // (for TOM children) and indices (for array elements) ride along so
        // a blob-cursor splice can repoint the parent slot in place.
        struct Child { bool is_arr; uint8_t key; uint32_t off; };
        std::vector<Child> children;
        dbase = WritAccess::base(doc);
        tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
        uint64_t bm = tom.bitmap();
        for (uint8_t key = 0; key < TinyObjectMap::MAX_KEYS; ++key) {
            if (!(bm & (1ULL << key))) continue;
            if (key == la::NAME_VAR.code && la::has_name_var(tom)) continue;
            AnyVal av = tom.get(key);
            if (av.is_null() || !av.is_pointer()) continue;
            uint32_t coff = static_cast<uint32_t>(av.to_offset(WritAccess::base(doc)).value());
            const uint8_t* pointee = dbase + coff;
            lh::TypeTag tag = lh::TypeTag::read_before(pointee);
            if (tag.type_code() == lh::type_hash::TinyObjectMap)
                children.push_back({false, key, coff});
            else if (tag.type_code() == lh::type_hash::Array)
                children.push_back({true, key, coff});
        }
        for (auto [is_arr, key, coff] : children) {
            if (subst_failed) return;
            if (!is_arr) {
                uint32_t sp = try_cursor_blob_splice(coff, iter);
                if (subst_failed) return;
                if (sp != 0) {
                    auto ptom = logos::writ::TinyMapView(
                        arena_offset_t(off), doc.holder());
                    (void)ptom.put(key, AnyVal::from_offset(
                        WritAccess::base(doc), arena_offset_t(sp)));
                    continue;
                }
                expand_cursor_in_subtree(coff, iter);
                continue;
            }
            uint8_t* db2 = WritAccess::base(doc);
            auto arr = logos::writ::ArrayView(arena_offset_t(coff), doc.holder());
            std::vector<std::pair<uint64_t, uint32_t>> elems;
            for (uint64_t i = 0; i < arr.size(); ++i) {
                AnyVal e = arr.get(i);
                if (e.is_null() || !e.is_pointer()) continue;
                uint32_t eoff = static_cast<uint32_t>(e.to_offset(WritAccess::base(doc)).value());
                const uint8_t* ep = db2 + eoff;
                lh::TypeTag etag = lh::TypeTag::read_before(ep);
                if (etag.type_code() == lh::type_hash::TinyObjectMap)
                    elems.push_back({i, eoff});
            }
            for (auto [ei, eoff] : elems) {
                uint32_t sp = try_cursor_blob_splice(eoff, iter);
                if (subst_failed) return;
                if (sp != 0) {
                    auto parr = logos::writ::ArrayView(
                        arena_offset_t(coff), doc.holder());
                    parr.set(ei, AnyVal::from_offset(
                        WritAccess::base(doc), arena_offset_t(sp)));
                    continue;
                }
                expand_cursor_in_subtree(eoff, iter);
            }
        }
    };

    // Find the cursor count to expand a REPEAT_GROUP body to. Walks the
    // body looking for any cursor-encoded NAME_VAR; uses cursor_hdrs[idx].count.
    // Errors if no cursor found (caller validated this at sema time).
    std::function<uint64_t(uint32_t)> find_cursor_count_in_body;
    find_cursor_count_in_body = [&](uint32_t off) -> uint64_t {
        uint8_t* dbase = WritAccess::base(doc);
        auto tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
        if (la::has_name_var(tom)) {
            AnyVal nv = tom.get(la::NAME_VAR.code);
            if (nv.is_value()) {
                int32_t enc = nv.as_value<int32_t>();
                if (enc >= 0 && (enc & 0x400000) != 0) {
                    int32_t cidx = enc & 0xFF;
                    int32_t pin  = (enc >> 8) & 0x3FFF;
                    if (static_cast<uint64_t>(cidx) < cursors_count) {
                        const auto& ch = cursor_hdrs[cidx];
                        // T2-30: a PINNED depth-2 cursor drives the INNER
                        // repeat count = its outer sublist length; otherwise
                        // (depth-1, or depth-2 at the outer level) the count
                        // is the cursor's outer dimension.
                        if (ch.inner_counts_offset != 0 && pin != 0) {
                            const auto* ic = reinterpret_cast<const uint64_t*>(
                                cursors_base + ch.inner_counts_offset);
                            uint64_t o = (uint64_t)(pin - 1);
                            if (o < ch.count) return ic[o];
                        }
                        return ch.count;
                    }
                }
            }
        }
        uint64_t bm = tom.bitmap();
        for (uint8_t key = 0; key < TinyObjectMap::MAX_KEYS; ++key) {
            if (!(bm & (1ULL << key))) continue;
            if (key == la::NAME_VAR.code && la::has_name_var(tom)) continue;
            AnyVal av = tom.get(key);
            if (av.is_null() || !av.is_pointer()) continue;
            uint32_t coff = static_cast<uint32_t>(av.to_offset(WritAccess::base(doc)).value());
            const uint8_t* pointee = dbase + coff;
            lh::TypeTag tag = lh::TypeTag::read_before(pointee);
            if (tag.type_code() == lh::type_hash::TinyObjectMap) {
                uint64_t n = find_cursor_count_in_body(coff);
                if (n != static_cast<uint64_t>(-1)) return n;
            } else if (tag.type_code() == lh::type_hash::Array) {
                auto arr = ArrayView(arena_offset_t(coff), doc.holder());
                for (uint64_t i = 0; i < arr.size(); ++i) {
                    AnyVal e = arr.get(i);
                    if (!e.is_pointer()) continue;
                    uint32_t eoff = static_cast<uint32_t>(e.to_offset(WritAccess::base(doc)).value());
                    const uint8_t* ep = WritAccess::base(doc) + eoff;
                    lh::TypeTag etag = lh::TypeTag::read_before(ep);
                    if (etag.type_code() == lh::type_hash::TinyObjectMap) {
                        uint64_t n = find_cursor_count_in_body(eoff);
                        if (n != static_cast<uint64_t>(-1)) return n;
                    }
                }
            }
        }
        return static_cast<uint64_t>(-1);
    };

    // A `#(...)*` group's repeat count from EVERY cursor that drives it: one
    // at the group's own level (a pinned depth-2 cursor there gives its inner
    // length), or an unpinned depth-2 cursor inside a nested group (its outer
    // length). They must agree, as macro_rules' "meta-variable `a` repeats 2
    // times, but `b` repeats 3 times": the first one's count alone silently
    // dropped the longer cursor's tail, or left a cursor unexpanded (ICE).
    // No cursor at this level: -1 (the caller keeps the first-found count).
    struct GroupCursor { int32_t cidx; uint64_t count; };
    std::function<void(uint32_t, bool, std::vector<GroupCursor>&)> group_cursors;
    group_cursors = [&](uint32_t off, bool nested, std::vector<GroupCursor>& out) {
        auto tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
        int32_t cd = 0;
        if (tom.has_key(la::CODE.code)) {
            AnyVal cav = tom.get(la::CODE.code);
            if (!cav.is_null() && !cav.is_pointer()) cd = cav.as_value<int32_t>();
        }
        if (cd == la::REPEAT_GROUP.code) nested = true;
        if (AnyVal nv = tom.get(la::NAME_VAR.code); la::has_name_var(tom) && nv.is_value()) {
            int32_t enc = nv.as_value<int32_t>();
            if (enc >= 0 && (enc & 0x400000) != 0 && static_cast<uint64_t>(enc & 0xFF) < cursors_count) {
                int32_t cidx = enc & 0xFF, pin = (enc >> 8) & 0x3FFF;
                const auto& ch = cursor_hdrs[cidx];
                bool deep = ch.inner_counts_offset != 0;
                if (!nested) {
                    uint64_t c = ch.count;
                    if (deep && pin != 0 && static_cast<uint64_t>(pin - 1) < ch.count)
                        c = reinterpret_cast<const uint64_t*>(cursors_base + ch.inner_counts_offset)[pin - 1];
                    out.push_back({cidx, c});
                } else if (deep && pin == 0) {
                    out.push_back({cidx, ch.count});
                }
            }
        }
        uint64_t bm = tom.bitmap();
        for (uint8_t key = 0; key < TinyObjectMap::MAX_KEYS; ++key) {
            if (!(bm & (1ULL << key)) || (key == la::NAME_VAR.code && la::has_name_var(tom))) continue;
            AnyVal av = tom.get(key);
            if (av.is_null() || !av.is_pointer()) continue;
            uint32_t coff = static_cast<uint32_t>(av.to_offset(WritAccess::base(doc)).value());
            lh::TypeTag tag = lh::TypeTag::read_before(WritAccess::base(doc) + coff);
            if (tag.type_code() == lh::type_hash::TinyObjectMap) { group_cursors(coff, nested, out); continue; }
            if (tag.type_code() != lh::type_hash::Array) continue;
            auto arr = ArrayView(arena_offset_t(coff), doc.holder());
            for (uint64_t i = 0; i < arr.size(); ++i) {
                AnyVal e = arr.get(i);
                if (!e.is_pointer()) continue;
                uint32_t eoff = static_cast<uint32_t>(e.to_offset(WritAccess::base(doc)).value());
                if (lh::TypeTag::read_before(WritAccess::base(doc) + eoff).type_code() == lh::type_hash::TinyObjectMap)
                    group_cursors(eoff, nested, out);
            }
        }
    };
    // A cursor's elements for a diagnostic: `[x, y]` (an ident cursor), else its length.
    auto cursor_shown = [&](const GroupCursor& g) -> std::string {
        const auto& ch = cursor_hdrs[g.cidx];
        std::string r = std::format("{} time{}", g.count, g.count == 1 ? "" : "s");
        if (ch.typeh != 0 || ch.inner_counts_offset != 0 || ch.pods_offset == 0) return r;
        const auto* pods = reinterpret_cast<const IdentPod*>(cursors_base + ch.pods_offset);
        r += " ([";
        for (uint64_t i = 0; i < ch.count && i < 4; ++i) {
            if (i) r += ", ";
            r += pods[i].ptr ? std::string(reinterpret_cast<const char*>(pods[i].ptr), pods[i].len) : std::string("?");
        }
        if (ch.count > 4) r += ", ...";
        return r + "])";
    };
    auto group_cursor_count = [&](const std::vector<uint32_t>& bodies) -> uint64_t {
        std::vector<GroupCursor> gs;
        for (uint32_t b : bodies) group_cursors(b, false, gs);
        for (const auto& g : gs) {
            if (g.count == gs[0].count) continue;
            subst_why = std::format("a `#(...)*` group repeats one cursor {}, but another {}: every cursor "
                                    "of one repetition must have the same length", cursor_shown(gs[0]), cursor_shown(g));
            subst_failed = true;
            return static_cast<uint64_t>(-1);
        }
        return gs.empty() ? static_cast<uint64_t>(-1) : gs[0].count;
    };

    // Detects whether the array at `arr_off` contains any REPEAT_GROUP
    // element with sep ∈ {0, 1}. If so, builds a new ObjectArray with each
    // REPEAT_GROUP expanded N times (via deep-copy + cursor substitution)
    // and returns the new array's offset; otherwise returns 0.
    auto expand_array_repeats_once = [&](uint32_t arr_off) -> uint32_t {
        auto arr = logos::writ::ArrayView(arena_offset_t(arr_off), doc.holder());
        bool any_repeat = false;
        uint64_t n_src = arr.size();
        for (uint64_t i = 0; i < n_src; ++i) {
            AnyVal e = arr.get(i);
            if (!e.is_pointer()) continue;
            uint32_t eoff = static_cast<uint32_t>(e.to_offset(WritAccess::base(doc)).value());
            auto etom = logos::writ::TinyMapView(arena_offset_t(eoff), doc.holder());
            int32_t cd = 0;
            if (etom.has_key(la::CODE.code)) {
                AnyVal cav = etom.get(la::CODE.code);
                if (!cav.is_null() && !cav.is_pointer())
                    cd = cav.as_value<int32_t>();
            }
            if (cd == la::REPEAT_GROUP.code) {
                int32_t sep = -1;
                if (etom.has_key(la::OP.code)) {
                    AnyVal sav = etom.get(la::OP.code);
                    if (!sav.is_null() && !sav.is_pointer())
                        sep = sav.as_value<int32_t>();
                }
                if (sep == 0 || sep == 1) { any_repeat = true; break; }
            }
        }
        if (!any_repeat) return 0;
        // Snapshot all source element offsets.
        struct SrcEl { bool is_rep; uint32_t off; std::vector<uint32_t> bodies; };
        std::vector<SrcEl> src_els;
        std::vector<AnyVal> src_nonptr;
        for (uint64_t i = 0; i < n_src; ++i) {
            AnyVal e = arr.get(i);
            if (!e.is_pointer()) {
                src_els.push_back({false, 0, {}});
                src_nonptr.push_back(e);
                continue;
            }
            src_nonptr.push_back(AnyVal{});
            uint32_t eoff = static_cast<uint32_t>(e.to_offset(WritAccess::base(doc)).value());
            auto etom = logos::writ::TinyMapView(arena_offset_t(eoff), doc.holder());
            int32_t cd = 0;
            if (etom.has_key(la::CODE.code)) {
                AnyVal cav = etom.get(la::CODE.code);
                if (!cav.is_null() && !cav.is_pointer())
                    cd = cav.as_value<int32_t>();
            }
            if (cd == la::REPEAT_GROUP.code) {
                // The body is VALUE (one element) or ITEMS (a sequence, which
                // every iteration emits whole and in order, as Rust's quote!).
                std::vector<uint32_t> bodies;
                AnyVal bav = etom.get(la::VALUE.code);
                if (bav.is_pointer())
                    bodies.push_back(static_cast<uint32_t>(bav.to_offset(WritAccess::base(doc)).value()));
                else if (AnyVal iav = etom.get(la::ITEMS.code); iav.is_pointer()) {
                    auto ia = ArrayView(iav.to_offset(WritAccess::base(doc)), doc.holder());
                    for (uint64_t k = 0; k < ia.size(); ++k)
                        if (AnyVal b = ia.get(k); b.is_pointer())
                            bodies.push_back(static_cast<uint32_t>(b.to_offset(WritAccess::base(doc)).value()));
                }
                if (bodies.empty()) { subst_failed = true; return 0; }
                src_els.push_back({true, 0, std::move(bodies)});
            } else {
                src_els.push_back({false, eoff, {}});
            }
        }
        auto new_arr_e = doc.make_array( std::max<uint64_t>(4, n_src));
        if (!new_arr_e) { subst_failed = true; return 0; }
        uint32_t new_arr_off = static_cast<uint32_t>(
            new_arr_e->offset().value());
        for (uint64_t i = 0; i < src_els.size(); ++i) {
            auto na = ArrayView(arena_offset_t(new_arr_off), doc.holder());
            if (!src_els[i].is_rep) {
                if (src_els[i].off == 0) {
                    (void)na.push_back(src_nonptr[i]);
                } else {
                    (void)na.push_back(
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(src_els[i].off))
                        );
                }
                continue;
            }
            uint64_t n = group_cursor_count(src_els[i].bodies);
            if (subst_failed) return 0;
            for (uint32_t b : src_els[i].bodies)
                if (n == static_cast<uint64_t>(-1)) n = find_cursor_count_in_body(b);
            if (n == static_cast<uint64_t>(-1)) {
                std::fprintf(stderr,
                    "logos_emit_item_blob_subst: REPEAT_GROUP body has no cursor\n");
                subst_failed = true; return 0;
            }
            for (uint64_t j = 0; j < n; ++j)
            for (uint32_t body_off : src_els[i].bodies) {
                const uint8_t* base = WritAccess::base(doc);
                const void* src_obj = base + body_off;
                auto cp_e = copy_object_into(src_obj, base, doc);
                if (!cp_e) { subst_failed = true; return 0; }
                void* dst_obj = cp_e.get();
                uint32_t copy_off = static_cast<uint32_t>(
                    reinterpret_cast<uint8_t*>(dst_obj) - WritAccess::base(doc));
                // Body root that IS a bare blob-cursor placeholder
                // (`#( #frags )*`): splice replaces the whole copy.
                uint32_t sp = try_cursor_blob_splice(copy_off, j);
                if (subst_failed) return 0;
                if (sp != 0) copy_off = sp;
                else expand_cursor_in_subtree(copy_off, j);
                if (subst_failed) return 0;
                auto na2 = ArrayView(arena_offset_t(new_arr_off), doc.holder());
                (void)na2.push_back(
                    AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(copy_off)));
            }
        }
        return new_arr_off;
    };
    // To a fixed point: a group whose body IS a group (`#( #( s )* )*` in a
    // statement, argument or element list) expands into copies of the inner
    // group, pinned to their outer index, that sit in the SAME array — one
    // pass left them for subst_walk, which read the cursor as an ident index.
    auto try_expand_array_repeats = [&](uint32_t arr_off) -> uint32_t {
        uint32_t out = 0;
        while (uint32_t next = expand_array_repeats_once(out ? out : arr_off)) {
            if (subst_failed) return 0;
            out = next;
        }
        return subst_failed ? 0 : out;
    };

    // Statement-list INLINE splice — the quote_item! twin of the rule in
    // logos_quote_expr_subst. `#(frag);` at statement position is an EXPR_STMT
    // whose VALUE is a blob placeholder; when the blob is BLOCK-rooted its
    // statements belong to THIS array, not to a nested block, so a run can
    // export the bindings the runs after it read.
    //
    // ⚠ This exists so the two quote flavours MEAN THE SAME THING. Without it
    // an emitter that moved a body from `quote_block!` into a `quote_item!`
    // template would silently gain a scope, and the failure surfaces far away
    // as "undefined variable" inside generated source.
    //
    // Returns a NEW array offset when anything was inlined, 0 otherwise. The
    // blob's statements are copied RAW (they were already substituted when the
    // fragment was built), matching try_blob_splice, which the caller skips
    // recursion for on the same grounds.
    auto try_inline_stmt_blobs = [&](uint32_t arr_off) -> uint32_t {
        if (blobs_count == 0) return 0;
        // `el` qualifies → returns the blob index, else -1.
        auto stmt_blob_idx = [&](uint32_t eoff) -> int64_t {
            auto etom = logos::writ::TinyMapView(arena_offset_t(eoff), doc.holder());
            int32_t cd = 0;
            if (etom.has_key(la::CODE.code)) {
                AnyVal cav = etom.get(la::CODE.code);
                if (!cav.is_null() && !cav.is_pointer()) cd = cav.as_value<int32_t>();
            }
            if (cd != la::EXPR_STMT.code) return -1;
            if (!etom.has_key(la::VALUE.code)) return -1;
            AnyVal vav = etom.get(la::VALUE.code);
            if (vav.is_null() || !vav.is_pointer()) return -1;
            uint32_t voff = static_cast<uint32_t>(
                vav.to_offset(WritAccess::base(doc)).value());
            auto vtom = logos::writ::TinyMapView(arena_offset_t(voff), doc.holder());
            if (!la::has_name_var(vtom)) return -1;
            AnyVal nv = vtom.get(la::NAME_VAR.code);
            if (!nv.is_value()) return -1;
            int32_t enc = nv.as_value<int32_t>();
            if (enc >= 0) return -1;
            uint64_t bidx = static_cast<uint64_t>(-enc - 1);
            if (bidx >= blobs_count) return -1;
            return static_cast<int64_t>(bidx);
        };
        auto arr0 = logos::writ::ArrayView(arena_offset_t(arr_off), doc.holder());
        uint64_t n_src = arr0.size();
        std::vector<std::pair<AnyVal, int64_t>> els;   // (elem, blob idx or -1)
        bool any = false;
        for (uint64_t i = 0; i < n_src; ++i) {
            AnyVal e = arr0.get(i);
            if (!e.is_pointer()) { els.push_back({e, -1}); continue; }
            uint32_t eoff = static_cast<uint32_t>(
                e.to_offset(WritAccess::base(doc)).value());
            int64_t bi = stmt_blob_idx(eoff);
            els.push_back({e, bi});
            if (bi >= 0) any = true;
        }
        if (!any) return 0;
        auto new_arr_e = doc.make_array(std::max<uint64_t>(4, n_src));
        if (!new_arr_e) { subst_failed = true; return 0; }
        uint32_t new_arr_off = static_cast<uint32_t>(new_arr_e->offset().value());
        for (auto& [el, bi] : els) {
            auto na = [&]() {
                return ArrayView(arena_offset_t(new_arr_off), doc.holder());
            };
            if (bi < 0) { (void)na().push_back(el); continue; }
            const auto& be = blob_entries[bi];
            if (be.size == 0) {
                std::fprintf(stderr,
                    "logos_emit_item_blob_subst: blob[%lld] empty\n",
                    (long long)bi);
                subst_why = std::format("spliced blob #{} is empty (its parse failed)", bi);
                subst_failed = true; return 0;
            }
            auto inner_e = logos::writ::from_bytes_copy(
                blob->blobs_blob + be.offset, be.size);
            if (!inner_e) {
                std::fprintf(stderr,
                    "logos_emit_item_blob_subst: blob[%lld] from_bytes_copy failed\n",
                    (long long)bi);
                subst_failed = true; return 0;
            }
            auto inner_doc = std::move(inner_e).get();
            const uint8_t* ib = WritAccess::base(inner_doc);
            uint32_t inner_root = static_cast<uint32_t>(
                WritAccess::root_offset(inner_doc).value());
            auto rt = logos::writ::TinyMapView(
                arena_offset_t(inner_root), inner_doc.holder());
            int32_t rcd = 0;
            if (rt.has_key(la::CODE.code)) {
                AnyVal cav = rt.get(la::CODE.code);
                if (!cav.is_null() && !cav.is_pointer()) rcd = cav.as_value<int32_t>();
            }
            if (rcd != la::BLOCK.code) {
                // Not a statement list — leave the placeholder for the
                // ordinary blob path, which splices the root in place.
                (void)na().push_back(el);
                continue;
            }
            if (!rt.has_key(la::ITEMS.code)) continue;   // `{}` — nothing
            AnyVal iav = rt.get(la::ITEMS.code);
            if (iav.is_null() || !iav.is_pointer()) continue;
            uint32_t items_off = static_cast<uint32_t>(iav.to_offset(ib).value());
            auto items = logos::writ::ArrayView(
                arena_offset_t(items_off), inner_doc.holder());
            uint64_t n_items = items.size();
            for (uint64_t j = 0; j < n_items; ++j) {
                AnyVal se = items.get(j);
                if (se.is_null() || !se.is_pointer()) continue;
                uint32_t so = static_cast<uint32_t>(se.to_offset(ib).value());
                auto cp_e = copy_object_into(ib + so, ib, doc);
                if (!cp_e) {
                    std::fprintf(stderr,
                        "logos_emit_item_blob_subst: stmt-list copy failed\n");
                    subst_failed = true; return 0;
                }
                uint32_t co = static_cast<uint32_t>(
                    reinterpret_cast<uint8_t*>(cp_e.get()) - WritAccess::base(doc));
                (void)na().push_back(
                    AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(co)));
            }
        }
        return new_arr_off;
    };

    // `pub(#v)` visibility antiquote: a VIS sub-node carrying an int-encoded
    // Ident placeholder. Resolved from the CHILD LOOP of subst_walk (the only
    // place that knows the parent item) — works at any depth (top-level items,
    // impl/trait methods). The generic walk can't handle it: it errors on
    // empty idents and would route the text into VIS.NAME verbatim. Semantics
    // (the ident IS the visibility syntax):
    //   ""       → private   (IS_PUB←0; sema reads IS_PUB by VALUE)
    //   "pub"    → plain pub (VIS left NAME-less)
    //   anything → VIS.NAME  (sema `read_vis`: "crate" / "super" / "self" / "in <path>")
    auto resolve_vis_child = [&](uint32_t item_off, uint32_t vis_off) {
        auto vis = [&]() {
            return logos::writ::TinyMapView(arena_offset_t(vis_off), doc.holder());
        };
        if (!la::has_name_var(vis())) return;
        AnyVal idx_av = vis().get(la::NAME_VAR.code);
        if (!idx_av.is_value()) return;
        int32_t idx = idx_av.as_value<int32_t>();
        if (idx < 0 || (idx & 0x400000)
            || static_cast<uint64_t>(idx) >= idents_count) {
            std::fprintf(stderr,
                "logos_emit_item_blob_subst: vis placeholder idx %d invalid\n",
                idx);
            subst_failed = true; return;
        }
        const auto& idp = idents[idx];
        std::string w;
        if (idp.ptr && idp.len > 0)
            w.assign(reinterpret_cast<const char*>(idp.ptr), idp.len);
        vis().remove(la::NAME_VAR.code);
        if (w.empty()) {
            // Private: no IS_PUB and no VIS — a const / static / extern fn reads
            // a VIS node alone as `pub`.
            auto item = logos::writ::TinyMapView(arena_offset_t(item_off), doc.holder());
            item.remove(la::IS_PUB.code);
            item.remove(la::VIS.code);
            return;
        }
        if (w == "pub") return;
        // "in <path>" (`.` or `::` segments) takes the grammar's shape of
        // `pub(in path)`: NAME "in", VALUE the first segment, ITEMS the rest.
        std::vector<std::string> segs{w};
        if (w.starts_with("in ")) {
            segs = {"in"};
            for (size_t b = 3, e; b <= w.size(); b = e + (w.compare(e, 2, "::") == 0 ? 2 : 1)) {
                e = std::min(w.find('.', b), w.find("::", b));
                if (e == std::string::npos) e = w.size();
                segs.push_back(w.substr(b, e - b));
            }
        }
        std::vector<uint32_t> offs;   // segs' strings, then (path) the ITEMS nodes and array
        for (auto& s : segs) {
            auto str_e = doc.make_string(std::string_view(s));
            if (!str_e) { subst_failed = true; return; }
            offs.push_back(static_cast<uint32_t>(str_e->offset().value()));
        }
        auto at = [&](uint32_t o) { return AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(o)); };
        if (segs.size() < 2) {
            (void)vis().put(la::NAME.code, at(offs[0]));
            return;
        }
        // A fresh VIS node: the placeholder's is sized for one key.
        auto nv_e = doc.make_tiny_map_view(4);
        auto arr_e = doc.make_array(segs.size());
        if (!nv_e || !arr_e) { subst_failed = true; return; }
        const uint32_t nv_off = static_cast<uint32_t>(nv_e->offset().value());
        const uint32_t arr_off = static_cast<uint32_t>(arr_e->offset().value());
        for (size_t i = 2; i < segs.size(); ++i) {
            auto pe = doc.make_tiny_map_view(2);
            if (!pe) { subst_failed = true; return; }
            const uint32_t p_off = static_cast<uint32_t>(pe->offset().value());
            if (!logos::writ::TinyMapView(arena_offset_t(p_off), doc.holder()).put(la::NAME.code, at(offs[i])) ||
                !logos::writ::ArrayView(arena_offset_t(arr_off), doc.holder()).push_back(at(p_off))) {
                subst_failed = true; return;
            }
        }
        auto nv = logos::writ::TinyMapView(arena_offset_t(nv_off), doc.holder());
        auto item = logos::writ::TinyMapView(arena_offset_t(item_off), doc.holder());
        if (!nv.put(la::NAME.code, at(offs[0])) || !nv.put(la::VALUE.code, at(offs[1])) ||
            !nv.put(la::ITEMS.code, at(arr_off)) || !item.put(la::VIS.code, at(nv_off)))
            subst_failed = true;
    };

    std::function<void(uint32_t)> subst_walk = [&](uint32_t off) {
        if (subst_failed) return;
        uint8_t* dbase = WritAccess::base(doc);
        auto tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
        struct ParamScope {
            std::vector<std::string>& v; int& unknown; size_t n; int u;
            ~ParamScope() { v.resize(n); unknown = u; }
        } param_scope{aq_params, aq_params_unknown, aq_params.size(), aq_params_unknown};
        for (uint8_t pk : {la::TYPE_PARAMS.code, la::IMPL_TYPE_PARAMS.code}) {
            auto pl = lh::as_tinymap(tom.get(pk), doc.holder());
            if (!pl) continue;
            aq_params_unknown += la::has_name_var(pl);
            AnyVal pa = pl.get(la::ITEMS.code);
            ArrayView ps = as_array(pa, doc.holder());
            for (uint64_t i = 0; pa.is_pointer() && i < ps.size(); ++i) {
                auto p = lh::as_tinymap(ps.get(i), doc.holder());
                if (!p) continue;
                if (la::has_name_var(p) || !p.has_key(la::NAME.code)) aq_params_unknown += p.has_key(la::CODE.code);
                else aq_params.emplace_back(lh::StringView(p.get(la::NAME.code), doc.holder()).view());
            }
        }
        if (la::has_name_var(tom)) {
            AnyVal idx_av = tom.get(la::NAME_VAR.code);
            if (idx_av.is_value()) {
                int32_t idx = idx_av.as_value<int32_t>();
                if (idx < 0) {
                    // Blob placeholder; expected to be spliced at parent
                    // level. Reaching it directly means it sits at a
                    // position where blob splice doesn't apply.
                    std::fprintf(stderr,
                        "logos_emit_item_blob_subst: stray blob placeholder (idx=%d)\n",
                        idx);
                    subst_failed = true; return;
                }
                if (idx & 0x400000) {
                    std::fprintf(stderr,
                        "logos_emit_item_blob_subst: ICE: repeat cursor %d (pin %d) "
                        "survived its `#(...)*` expansion\n", idx & 0xFF, (idx >> 8) & 0x3FFF);
                    subst_failed = true; return;
                }
                if (static_cast<uint64_t>(idx) >= idents_count) {
                    std::fprintf(stderr,
                        "logos_emit_item_blob_subst: ident idx %d out of range (count=%llu)\n",
                        idx, (unsigned long long)idents_count);
                    subst_failed = true; return;
                }
                const auto& idp = idents[idx];
                if (!idp.ptr || idp.len == 0) {
                    std::fprintf(stderr,
                        "logos_emit_item_blob_subst: ident[%d] is empty\n", idx);
                    subst_failed = true; return;
                }
                auto str_e = doc.make_string(
                    std::string_view(reinterpret_cast<const char*>(idp.ptr),
                                     idp.len));
                if (!str_e) {
                    std::fprintf(stderr,
                        "logos_emit_item_blob_subst: ArenaString alloc failed\n");
                    subst_failed = true; return;
                }
                uint32_t name_off = static_cast<uint32_t>(
                    str_e->offset().value());
                dbase = WritAccess::base(doc);
                tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                // Where the substituted ident text lands depends on the node:
                //   • LIT_STR (`##name`) → VALUE (a string-literal label);
                //   • STATIC_CALL (`#T::method(args)`) → RECEIVER (the receiver
                //     TYPE — NAME already holds the literal method name);
                //   • everything else (VAR_REF `#name`, struct/fn/type NAME_VAR) → NAME.
                int32_t nc = 0;
                if (tom.has_key(la::CODE.code) && tom.get(la::CODE.code).is_value())
                    nc = tom.get(la::CODE.code).as_value<int32_t>();
                const uint8_t target_slot = antiquote_ident_slot(nc, tom.has_key(la::NAME.code),
                                                                 tom.has_key(la::QUAL_PARTS.code));
                if (nc == la::WRIT_ANTIQUOT.code) {
                    if (!writ_ident_string_(doc, off, std::string_view(
                            reinterpret_cast<const char*>(idp.ptr), idp.len))) { subst_failed = true; return; }
                    dbase = WritAccess::base(doc);
                    tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                } else {
                if (target_slot == la::CALLEE.code) {
                    unwrap_call_args(doc, off);
                    dbase = WritAccess::base(doc);
                    tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                }
                (void)tom.put(target_slot,
                    AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(name_off)));
                dbase = WritAccess::base(doc);
                tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                tom.remove(la::NAME_VAR.code);
                }
            }
        }
        // `pub(#v)` visibility antiquote — consume BEFORE walking children.
        // The parser's `$...` collector ALIASES the pub_vis node into this
        // node's ITEMS array (systemic junk; consumers skip CODE-less
        // entries), and ITEMS' key (2) sorts before VIS (10) — the generic
        // walk would reach the alias first and put the ident into VIS.NAME
        // verbatim (→ `pub(pub)`). Resolving here empties the node's
        // NAME_VAR, so both later reachings (VIS slot + ITEMS alias) no-op.
        // Discriminator vs ELSE (same slot 10): a VIS node is a CODE-less
        // TOM holding an ident placeholder (idx ≥ 0); an else-branch is a
        // BLOCK/IF (has CODE).
        dbase = WritAccess::base(doc);
        tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
        if (tom.has_key(la::VIS.code)) {
            AnyVal vav = tom.get(la::VIS.code);
            if (!vav.is_null() && vav.is_pointer()) {
                uint32_t vis_off = static_cast<uint32_t>(
                    vav.to_offset(WritAccess::base(doc)).value());
                lh::TypeTag vtag = lh::TypeTag::read_before(dbase + vis_off);
                if (vtag.type_code() == lh::type_hash::TinyObjectMap) {
                    auto vtom = logos::writ::TinyMapView(
                        arena_offset_t(vis_off), doc.holder());
                    if (!vtom.has_key(la::CODE.code)
                        && la::has_name_var(vtom)) {
                        AnyVal iv = vtom.get(la::NAME_VAR.code);
                        if (iv.is_value() && iv.as_value<int32_t>() >= 0) {
                            resolve_vis_child(off, vis_off);
                            if (subst_failed) return;
                        }
                    }
                }
            }
        }
        // Snapshot children before recursion (puts above may have rebased).
        // Track key for TOM children and elem-index for array children so
        // blob splice can rewrite the parent's slot.
        struct ChildRef { bool is_arr; uint8_t key; uint32_t coff; };
        std::vector<ChildRef> children;
        dbase = WritAccess::base(doc);
        tom = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
        uint64_t bm = tom.bitmap();
        for (uint8_t key = 0; key < TinyObjectMap::MAX_KEYS; ++key) {
            if (!(bm & (1ULL << key))) continue;
            if (key == la::NAME_VAR.code && la::has_name_var(tom)) continue;
            AnyVal av = tom.get(key);
            if (av.is_null() || !av.is_pointer()) continue;
            uint32_t coff = static_cast<uint32_t>(av.to_offset(WritAccess::base(doc)).value());
            const uint8_t* pointee = dbase + coff;
            lh::TypeTag tag = lh::TypeTag::read_before(pointee);
            if (tag.type_code() == lh::type_hash::TinyObjectMap)
                children.push_back({false, key, coff});
            else if (tag.type_code() == lh::type_hash::Array)
                children.push_back({true, key, coff});
        }
        for (auto& cref : children) {
            if (subst_failed) return;
            if (!cref.is_arr) {
                uint8_t key = cref.key;
                bool spliced = try_blob_splice(cref.coff,
                    [&](uint32_t new_off) {
                        auto t = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                        (void)t.put(key,
                            AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(new_off)));
                    });
                if (!spliced) subst_walk(cref.coff);
                continue;
            }
            // Array child: pre-expand any REPEAT_GROUP elements (cursor
            // splice), then iterate elements as placeholders / sub-trees.
            uint32_t arr_off = cref.coff;
            if (cursors_count > 0) {
                uint32_t expanded = try_expand_array_repeats(arr_off);
                if (subst_failed) return;
                if (expanded != 0) {
                    // Replace parent's slot with the new array.
                    auto t = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                    (void)t.put(cref.key,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(expanded)));
                    arr_off = expanded;
                }
            }
            // …then flatten any `#(frag);` whose fragment is a statement LIST.
            // After the repeat expansion, so a `#( #(f); )*` fold flattens too.
            {
                uint32_t inlined = try_inline_stmt_blobs(arr_off);
                if (subst_failed) return;
                if (inlined != 0) {
                    auto t = logos::writ::TinyMapView(arena_offset_t(off), doc.holder());
                    (void)t.put(cref.key,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(inlined)));
                    arr_off = inlined;
                }
            }
            uint8_t* dbase2 = WritAccess::base(doc);
            auto arr = logos::writ::ArrayView(arena_offset_t(arr_off), doc.holder());
            std::vector<std::pair<uint64_t, uint32_t>> elems;
            for (uint64_t i = 0; i < arr.size(); ++i) {
                AnyVal e = arr.get(i);
                if (e.is_null() || !e.is_pointer()) continue;
                uint32_t eoff = static_cast<uint32_t>(e.to_offset(WritAccess::base(doc)).value());
                const uint8_t* ep = dbase2 + eoff;
                lh::TypeTag etag = lh::TypeTag::read_before(ep);
                if (etag.type_code() == lh::type_hash::TinyObjectMap)
                    elems.push_back({i, eoff});
            }
            for (auto [ei, eoff] : elems) {
                if (subst_failed) return;
                bool spliced = try_blob_splice(eoff,
                    [&](uint32_t new_off) {
                        auto a = logos::writ::ArrayView(arena_offset_t(arr_off), doc.holder());
                        a.set(ei,
                               AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(new_off))
                               );
                    });
                if (!spliced) subst_walk(eoff);
            }
        }
    };
    if (root_ptr().has_key(la::ITEMS.code)) {
        AnyVal items_av = root_ptr().get(la::ITEMS.code);
        if (!items_av.is_null()) {
            auto items_off = items_av.to_offset(WritAccess::base(doc));
            // `#( item+ )*` — the item list's own groups (quote_item_member).
            if (cursors_count > 0) {
                uint32_t expanded = try_expand_array_repeats(static_cast<uint32_t>(items_off.value()));
                if (subst_failed) { blob_seen.erase(key); return 0; }
                if (expanded != 0) {
                    (void)root_ptr().put(la::ITEMS.code,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(expanded)));
                    items_off = arena_offset_t(expanded);
                }
            }
            auto items_ptr = [&]() {
                return ArrayView(arena_offset_t(items_off.value()), doc.holder());
            };
            uint64_t n = items_ptr().size();
            for (uint64_t i = 0; i < n; ++i) {
                AnyVal it_av = items_ptr().get(i);
                if (it_av.is_null() || !it_av.is_pointer()) continue;
                subst_walk(static_cast<uint32_t>(it_av.to_offset(WritAccess::base(doc)).value()));
                if (subst_failed) {
                    blob_seen.erase(key); return 0;
                }
            }
        }
    }

    // Synth USES pass. subst_walk above covers ITEMS only, but a quote body may
    // carry a dynamic import `use #pkg;` (USE with a NAME_VAR placeholder). Walk
    // the synth USES array to (a) substitute those placeholders NAME_VAR→NAME
    // like any other, and (b) DROP an optional import `use #pkg?;` whose package
    // ident is empty (IS_OPTIONAL marker) — the mechanism that lets an emitter
    // carry a conditional import without a blob-variant per present/absent case.
    // Runs BEFORE the user-USES merge below so dedup sees resolved names.
    {
        AnyVal uav = root_ptr().get(la::USES.code);
        if (!uav.is_null() && uav.is_pointer()) {
            uint32_t uarr_off = static_cast<uint32_t>(
                uav.to_offset(WritAccess::base(doc)).value());
            // `#( use #us; )*` — a RUNTIME-SIZED import list. USES is the
            // module root's own array, so it is not reached by the child walk
            // that expands repeats inside items; expand it here, or the group
            // survives as a CODE-less node that build_import_scope skips and
            // the whole list vanishes without a diagnostic.
            if (cursors_count > 0) {
                uint32_t expanded = try_expand_array_repeats(uarr_off);
                if (subst_failed) { blob_seen.erase(key); return 0; }
                if (expanded != 0) {
                    (void)root_ptr().put(la::USES.code,
                        AnyVal::from_offset(WritAccess::base(doc),
                                            arena_offset_t(expanded)));
                    uarr_off = expanded;
                }
            }
            uint64_t un0 = ArrayView(arena_offset_t(uarr_off), doc.holder()).size();
            std::vector<uint32_t> survivors;
            bool dropped = false;
            for (uint64_t i = 0; i < un0; ++i) {
                AnyVal e = ArrayView(arena_offset_t(uarr_off), doc.holder()).get(i);
                if (e.is_null() || !e.is_pointer()) continue;
                uint32_t eoff = static_cast<uint32_t>(
                    e.to_offset(WritAccess::base(doc)).value());
                auto etom = logos::writ::TinyMapView(arena_offset_t(eoff), doc.holder());
                if (la::has_name_var(etom)) {
                    AnyVal nvav = etom.get(la::NAME_VAR.code);
                    if (!nvav.is_value()) {
                        // An UNINDEXED placeholder: `lower_quote_item` failed
                        // to number this node, so nothing can substitute it.
                        // ⚠ This used to DROP the node on the theory that the
                        // same use was aliased into ITEMS and indexed there —
                        // it is not (`quote_item_expr` captures USES and ITEMS
                        // as two disjoint arrays, no `$...`), so the theory
                        // silently deleted every antiquoted import. Fail loudly
                        // instead: a missing import surfaces as an unresolved
                        // name in generated code, which names neither.
                        std::fprintf(stderr,
                            "logos_emit_item_blob_subst: `use #pkg;` with no "
                            "placeholder index (quote lowering did not number "
                            "the module's USES)\n");
                        blob_seen.erase(key);
                        return 0;
                    }
                    int32_t nidx = nvav.as_value<int32_t>();
                    bool optional = etom.has_key(la::IS_OPTIONAL.code);
                    if (optional && nidx >= 0
                        && static_cast<uint64_t>(nidx) < idents_count
                        && (!idents[nidx].ptr || idents[nidx].len == 0)) {
                        dropped = true;   // `use #pkg?;` with empty pkg → omit
                        continue;
                    }
                    subst_walk(eoff);         // NAME_VAR → NAME (dotted path)
                    if (subst_failed) { blob_seen.erase(key); return 0; }
                }
                survivors.push_back(eoff);
            }
            if (dropped) {
                auto na_e = doc.make_array(std::max<uint64_t>(1, survivors.size()));
                if (na_e) {
                    uint32_t na_off = static_cast<uint32_t>(na_e->offset().value());
                    for (uint32_t so : survivors) {
                        (void)ArrayView(arena_offset_t(na_off), doc.holder()).push_back(
                            AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(so)));
                    }
                    (void)root_ptr().put(la::USES.code,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(na_off)));
                }
            }
        }
    }

    // Inherit the originating user module's package name + PATH_PARTS
    // onto the synth module's MODULE root. Without this, sema_collect
    // registers emitted items under the empty package, and any non-entry
    // ast (e.g. emit_module's other stdlib files referencing the derived
    // type) fails to resolve them — find_struct_by_name iterates
    // cur_package_ + imports + reexports and never visits "". The
    // single-file pipeline tolerated empty-package because only the
    // entry ast was in play and bare-key lookups happened to fall
    // through. emit_module bundles surface this bug.
    if (!g_emit_pkg_override.empty()) {
        // The caller named the package: NAME is its first component and
        // PATH_PARTS one `{NAME}` node per further component, the parser's
        // own shape for `package a.b.c;`.
        std::vector<std::string> comps;
        {
            std::string cur;
            for (char ch : g_emit_pkg_override) {
                if (ch == '.') { comps.push_back(cur); cur.clear(); }
                else cur.push_back(ch);
            }
            comps.push_back(cur);
        }
        auto nm_e = doc.make_string(std::string_view(comps[0]));
        if (nm_e) {
            auto nm_off = static_cast<uint32_t>(nm_e->offset().value());
            (void)root_ptr().put(la::NAME.code,
                AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(nm_off)));
        }
        auto a_e = doc.make_array(std::max<uint64_t>(1, comps.size()));
        if (a_e) {
            auto pp_off = static_cast<uint32_t>(a_e->offset().value());
            for (size_t i = 1; i < comps.size(); ++i) {
                auto pe = doc.make_tiny_map_view(2);
                auto se = doc.make_string(std::string_view(comps[i]));
                if (!pe || !se) continue;
                auto p_off = static_cast<uint32_t>(pe->offset().value());
                auto s_off = static_cast<uint32_t>(se->offset().value());
                (void)TinyMapView(arena_offset_t(p_off), doc.holder()).put(la::NAME.code,
                    AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(s_off)));
                (void)ArrayView(arena_offset_t(pp_off), doc.holder()).push_back(
                    AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(p_off)));
            }
            (void)root_ptr().put(la::mod::PATH_PARTS.code,
                AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(pp_off)));
        }
    } else if (g_user_root_idx < g_asts->size()) {
        auto& user_ast_pkg = (*g_asts)[g_user_root_idx];
        auto user_root_pkg = user_ast_pkg.root_object().as_tiny_map();
        auto* user_holder_pkg = user_ast_pkg.holder();
        auto* user_base_pkg = user_holder_pkg->base();
        // Always overwrite — quote_item!/parse-stub assigns its own NAME
        // (e.g. "main" or "<metaprog>") which is wrong for the user's pkg.
        if (user_root_pkg.has_key(la::NAME.code)) {
            AnyVal nm_av = user_root_pkg.get(la::NAME.code);
            if (!nm_av.is_null() && nm_av.is_pointer()) {
                auto user_name = logos::writ::StringView(
                    nm_av, user_holder_pkg).view();
                auto sv_e = doc.make_string( std::string_view(user_name));
                if (sv_e) {
                    auto sv_off = static_cast<uint32_t>(
                        sv_e->offset().value());
                    (void)root_ptr().put(la::NAME.code,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(sv_off))
                        );
                }
            }
        }
        // PATH_PARTS — array of part objects; always overwrite.
        if (user_root_pkg.has_key(la::mod::PATH_PARTS.code)) {
            AnyVal pp_av = user_root_pkg.get(la::mod::PATH_PARTS.code);
            if (!pp_av.is_null() && pp_av.is_pointer()) {
                auto user_pp = as_array(pp_av, user_holder_pkg);
                uint64_t pn = user_pp.size();
                auto a_e = doc.make_array( std::max<uint64_t>(1, pn));
                if (a_e) {
                    auto pp_off = static_cast<uint32_t>(
                        a_e->offset().value());
                    auto pp_arr_ptr = [&]() {
                        return ArrayView(arena_offset_t(pp_off), doc.holder());
                    };
                    for (uint64_t i = 0; i < pn; ++i) {
                        AnyVal part_av = user_pp.get(i);
                        if (!part_av.is_pointer()) continue;
                        const void* part_obj = part_av.resolve();
                        auto cp_e = copy_object_into(part_obj, user_base_pkg, doc);
                        if (!cp_e) continue;
                        uint32_t cp_off = static_cast<uint32_t>(
                            reinterpret_cast<uint8_t*>(cp_e.get()) - WritAccess::base(doc));
                        (void)pp_arr_ptr().push_back(
                            AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(cp_off))
                            );
                    }
                    (void)root_ptr().put(la::mod::PATH_PARTS.code,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(pp_off))
                        );
                }
            }
        }
    }

    // Inherit the originating user module's imports into the synth
    // module's USES array. Without this, derive-emitted items can only
    // reference types from the handler's own use-list — even though
    // the user clearly imported the right packages for the leaf the
    // annotation sat on. Resolves debt #13.
    if (g_user_root_idx < g_asts->size()) {
        auto& user_ast = (*g_asts)[g_user_root_idx];
        auto user_root = user_ast.root_object().as_tiny_map();
        if (user_root.has_key(la::USES.code)) {
            AnyVal user_uses_av = user_root.get(la::USES.code);
            if (!user_uses_av.is_null() && user_uses_av.is_pointer()) {
                auto* user_holder = user_ast.holder();
                auto user_uses = as_array(user_uses_av, user_holder);
                uint64_t un = user_uses.size();
                // Locate (or create) the synth module's USES array.
                AnyVal synth_uses_av = root_ptr().get(la::USES.code);
                uint32_t synth_uses_off = 0;
                if (synth_uses_av.is_null() || !synth_uses_av.is_pointer()) {
                    auto a_e = doc.make_array( std::max<uint64_t>(4, un));
                    if (!a_e) {
                        blob_seen.erase(key); return 0;
                    }
                    synth_uses_off = static_cast<uint32_t>(
                        a_e->offset().value());
                    (void)root_ptr().put(la::USES.code,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(synth_uses_off))
                        );
                } else {
                    synth_uses_off = static_cast<uint32_t>(
                        synth_uses_av.to_offset(WritAccess::base(doc)).value());
                }
                // The FULL dotted package a USE node names.
                //
                // ⚠ A `use` has TWO spellings in the AST and they are not
                // interchangeable. One the PARSER produces — head in NAME, the
                // rest in PATH_PARTS, so `use logos.mem.string;` is NAME
                // "logos" + PATH_PARTS ["mem","string"]. One THIS code produces
                // below — the whole dotted string in NAME, no PATH_PARTS. Both
                // land in the same synth USES array (a quote carries its own
                // imports, parsed; this pass appends the user's, synthesized),
                // so anything comparing them must read both fields. The dedup
                // below used to read NAME alone: every parsed import compared
                // as "logos", never matched, and got appended a second time —
                // one spurious `duplicate 'use …;' in module` warning per
                // import per emitted item, on code the user did not write.
                auto dotted_of = [](AnyVal eav, logos::writ::MemHolder* holder) -> std::string {
                    if (!eav.is_pointer()) return std::string();
                    auto node = as_tinymap(eav, holder);
                    std::string dotted;
                    if (node.has_key(la::NAME.code)) {
                        AnyVal nm_av = node.get(la::NAME.code);
                        if (!nm_av.is_null() && nm_av.is_pointer()) {
                            dotted = std::string(logos::writ::StringView(
                                nm_av, holder).view());
                        }
                    }
                    if (node.has_key(la::mod::PATH_PARTS.code)) {
                        AnyVal pp_av = node.get(la::mod::PATH_PARTS.code);
                        if (!pp_av.is_null() && pp_av.is_pointer()) {
                            auto parts = as_array(pp_av, holder);
                            for (uint64_t pi = 0; pi < parts.size(); ++pi) {
                                AnyVal pav = parts.get(pi);
                                if (!pav.is_pointer()) continue;
                                auto part = as_tinymap(pav, holder);
                                if (!part.has_key(la::NAME.code)) continue;
                                AnyVal nv = part.get(la::NAME.code);
                                if (nv.is_null() || !nv.is_pointer()) continue;
                                if (!dotted.empty()) dotted += '.';
                                dotted += std::string(logos::writ::StringView(
                                    nv, holder).view());
                            }
                        }
                    }
                    return dotted;
                };
                // An import is its path AND its form: `use p as A;`, the group
                // `use a.{b, c};` and the variant list `use E.{V};` name
                // different things than `use p;`. The user's node is copied
                // whole (a path-only copy turned two `use …Snapshot as …;` of
                // different packages into one name bound twice).
                auto form_of = [&](AnyVal eav, logos::writ::MemHolder* holder) -> std::string {
                    std::string k = dotted_of(eav, holder);
                    if (k.empty() || !eav.is_pointer()) return k;
                    auto node = as_tinymap(eav, holder);
                    for (auto key : {la::mod::ALIAS.code, la::TYPE_NAME.code}) {
                        if (!node.has_key(key)) continue;
                        AnyVal v = node.get(key);
                        if (!v.is_null() && v.is_pointer())
                            k += "|" + std::string(logos::writ::StringView(v, holder).view());
                    }
                    if (node.has_key(la::CODE.code) && !node.get(la::CODE.code).is_pointer())
                        k += "#" + std::to_string(node.get(la::CODE.code).as_value<int32_t>());
                    return k;
                };
                for (uint64_t i = 0; i < un; ++i) {
                    AnyVal uav = user_uses.get(i);
                    std::string form = form_of(uav, user_holder);
                    if (form.empty() || !uav.is_pointer()) continue;
                    // Dedup: skip if already present in synth USES (synth
                    // already has handler's imports + own self-use baked in).
                    // ⚠ Read the synth node with the SYNTH doc's holder — the
                    // user's is a different arena.
                    bool already = false;
                    auto synth_uses_ptr = ArrayView(arena_offset_t(synth_uses_off), doc.holder());
                    for (uint64_t si = 0; si < synth_uses_ptr.size(); ++si) {
                        if (form_of(synth_uses_ptr.get(si), doc.holder()) == form) {
                            already = true; break;
                        }
                    }
                    if (already) continue;
                    auto cp_e = copy_object_into(uav.resolve(), nullptr, doc);
                    if (!cp_e) { blob_seen.erase(key); return 0; }
                    uint32_t cp_off = static_cast<uint32_t>(
                        reinterpret_cast<uint8_t*>(cp_e.get()) - WritAccess::base(doc));
                    auto sa = ArrayView(arena_offset_t(synth_uses_off), doc.holder());
                    (void)sa.push_back(
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(cp_off))
                        );
                }
            }
        }
    }

    // Final USES dedup — the synth module's import list is assembled from
    // THREE independent sources and none of them can see the others: the
    // quote's own `use` decls, the enclosing handler module's imports baked
    // into the blob at lowering time, and the originating user module's
    // imports merged above. An emitter that names `logos.mem.string` in its
    // quote has no way to know the handler already imports it, and should not
    // have to: an import list is a SET.
    //
    // ⚠ Without this the module carries the intersection twice and
    // sema_collect warns once per duplicate per emitted item — a warning
    // written for hand-written copy-paste, fired at generated code the user
    // cannot edit. Deem's move to quotes took that from 103 to 819 per full
    // build, which is how a diagnostic channel becomes noise.
    //
    // ⚠ AND THE DUMP HID IT: `render_module_source_for_dump` prints each
    // package once, so `--gen-dir` / `--dump-metaprog` output looked clean
    // while sema saw the duplicates. Read the ARRAY, not the render.
    {
        AnyVal duav = root_ptr().get(la::USES.code);
        if (!duav.is_null() && duav.is_pointer()) {
            uint32_t duoff = static_cast<uint32_t>(
                duav.to_offset(WritAccess::base(doc)).value());
            // A use's dotted package: NAME plus PATH_PARTS. Both spellings
            // occur here — the parser emits head-in-NAME + rest-in-PATH_PARTS,
            // the merge above emits the whole dotted string in NAME — so a
            // comparison that reads NAME alone sees "logos" for every parsed
            // import and matches nothing.
            auto dotted_at = [&](AnyVal eav) -> std::string {
                if (!eav.is_pointer()) return std::string();
                auto node = as_tinymap(eav, doc.holder());
                std::string d;
                if (node.has_key(la::NAME.code)) {
                    AnyVal nm = node.get(la::NAME.code);
                    if (!nm.is_null() && nm.is_pointer())
                        d = std::string(
                            logos::writ::StringView(nm, doc.holder()).view());
                }
                if (node.has_key(la::mod::PATH_PARTS.code)) {
                    AnyVal pp = node.get(la::mod::PATH_PARTS.code);
                    if (!pp.is_null() && pp.is_pointer()) {
                        auto parts = as_array(pp, doc.holder());
                        for (uint64_t pi = 0; pi < parts.size(); ++pi) {
                            AnyVal pav = parts.get(pi);
                            if (!pav.is_pointer()) continue;
                            auto part = as_tinymap(pav, doc.holder());
                            if (!part.has_key(la::NAME.code)) continue;
                            AnyVal nv = part.get(la::NAME.code);
                            if (nv.is_null() || !nv.is_pointer()) continue;
                            if (!d.empty()) d += '.';
                            d += std::string(
                                logos::writ::StringView(nv, doc.holder()).view());
                        }
                    }
                }
                // The import's form is part of its identity (`as A`, a group
                // or variant list): only an identical import is a duplicate.
                if (d.empty()) return d;
                for (auto key : {la::mod::ALIAS.code, la::TYPE_NAME.code}) {
                    if (!node.has_key(key)) continue;
                    AnyVal v = node.get(key);
                    if (!v.is_null() && v.is_pointer())
                        d += "|" + std::string(logos::writ::StringView(v, doc.holder()).view());
                }
                if (node.has_key(la::CODE.code) && !node.get(la::CODE.code).is_pointer())
                    d += "#" + std::to_string(node.get(la::CODE.code).as_value<int32_t>());
                return d;
            };
            uint64_t dn = ArrayView(arena_offset_t(duoff), doc.holder()).size();
            std::vector<uint32_t> keep;
            std::set<std::string> seen_pkgs;
            bool any_dup = false;
            for (uint64_t i = 0; i < dn; ++i) {
                AnyVal e = ArrayView(arena_offset_t(duoff), doc.holder()).get(i);
                if (e.is_null() || !e.is_pointer()) continue;
                uint32_t eoff = static_cast<uint32_t>(
                    e.to_offset(WritAccess::base(doc)).value());
                std::string d = dotted_at(e);
                // An entry with no readable package (alias/wildcard forms that
                // carry their meaning elsewhere) is kept verbatim — dedup only
                // what it can NAME.
                if (!d.empty()) {
                    if (!seen_pkgs.insert(d).second) { any_dup = true; continue; }
                }
                keep.push_back(eoff);
            }
            if (any_dup) {
                auto na_e = doc.make_array(std::max<uint64_t>(1, keep.size()));
                if (na_e) {
                    uint32_t na_off = static_cast<uint32_t>(na_e->offset().value());
                    for (uint32_t so : keep) {
                        (void)ArrayView(arena_offset_t(na_off), doc.holder()).push_back(
                            AnyVal::from_offset(WritAccess::base(doc),
                                                arena_offset_t(so)));
                    }
                    (void)root_ptr().put(la::USES.code,
                        AnyVal::from_offset(WritAccess::base(doc),
                                            arena_offset_t(na_off)));
                }
            }
        }
    }

    if (WritAccess::base(doc) != doc_base_before) {
        std::fprintf(stderr,
            "logos_emit_item_blob_subst: the substitution arena moved during the "
            "walk — the pre-reserve bound was too small, so every raw pointer the "
            "walk held was freed and the emitted AST would be corrupt (a quote "
            "whose spliced fragments are large; see the reserve bound above)\n");
        blob_seen.erase(key);
        return 0;
    }

    // --gen-dir: dump the synth module as a real .logos file and swap the
    // doc for the dump's reparse (filename + SRC_LINEs then agree with the
    // file a human/debugger reads). Falls back to the in-memory doc.
    std::string synth_name = "<metaprog-blob-subst>";
    if (!g_gen_dir.empty()) {
        if (auto swapped = try_gen_dump(doc)) {
            doc        = std::move(swapped->first);
            synth_name = std::move(swapped->second);
        }
    }
    // ADR 0056 D3 for an expansion's item: a module-level `#[global_allocator] static G` the quote
    // produced gets the shims module_loader writes for one in the source, as rustc expands the
    // attribute wherever the static comes from. Its doc has no source text, so a guarded one
    // (`#[cfg]` / `#[cfg_attr(p, global_allocator)]`) or a block-local one stays refused by sema.
    std::vector<std::pair<std::string, uint32_t>> expanded_allocs;
    std::string alloc_pkg;   // the doc's package (root NAME + PATH_PARTS): the shims live beside the static
    // The root of the doc as it stands (`--gen-dir` may have swapped it for its reparse).
    if (auto rv = doc.root_object().as_tiny_map(); rv.has_key(la::ITEMS.code) && rv.get(la::ITEMS.code).is_pointer()) {
        auto str_at = [&](TinyMapView n) {
            AnyVal v = n.has_key(la::NAME.code) ? n.get(la::NAME.code) : AnyVal{};
            return v.is_pointer() ? std::string(logos::writ::StringView(v, doc.holder()).view()) : std::string();
        };
        alloc_pkg = str_at(rv);
        if (rv.has_key(la::mod::PATH_PARTS.code) && rv.get(la::mod::PATH_PARTS.code).is_pointer()) {
            auto pp = ArrayView(rv.get(la::mod::PATH_PARTS.code), doc.holder());
            for (uint64_t i = 0; i < pp.size(); ++i)
                if (pp.get(i).is_pointer()) alloc_pkg += "." + str_at(TinyMapView(pp.get(i), doc.holder()));
        }
        auto items = ArrayView(rv.get(la::ITEMS.code), doc.holder());
        bool ga = false, guarded = false;
        for (uint64_t i = 0; i < items.size(); ++i) {
            if (items.get(i).is_null() || !items.get(i).is_pointer()) continue;
            auto n = TinyMapView(items.get(i), doc.holder());
            const int32_t c = n.has_key(la::CODE.code) && !n.get(la::CODE.code).is_pointer()
                ? n.get(la::CODE.code).as_value<int32_t>() : -1;
            auto name = [&] {
                AnyVal v = n.has_key(la::NAME.code) ? n.get(la::NAME.code) : AnyVal{};
                return v.is_pointer() ? std::string(logos::writ::StringView(v, doc.holder()).view()) : std::string();
            };
            if (c == la::ANNOTATION.code) {
                const std::string an = name();
                ga |= an == "global_allocator";
                guarded |= an == "cfg" || an == "cfg_attr";
                continue;
            }
            if (c == la::DOC_LINE_LIT.code || c == la::DOC_BLOCK_LIT.code) continue;
            if (ga && !guarded && c == la::STATIC_DEF.code && n.has_key(la::VALUE.code)) {
                AnyVal lv = n.has_key(la::SRC_LINE.code) ? n.get(la::SRC_LINE.code) : AnyVal{};
                expanded_allocs.emplace_back(name(), lv.is_null() || lv.is_pointer() ? 0u : lv.as_value<uint32_t>());
            }
            ga = guarded = false;
        }
    }
    g_asts->push_back(std::move(doc));
    g_filenames->emplace_back(std::move(synth_name));
    g_from_binary->push_back(false);
    if (g_module_ids) g_module_ids->push_back(g_self_module_id);
    push_ast_unit_key();  // UnitGraph §1.2 — fifth array, RE-SYNCED then pushed
    *g_any_emitted = true;
    record_emit_provenance();
    for (auto& [g, line] : expanded_allocs) {
        auto set = logos::compiler::global_allocator_expansion_shims(g, line);
        if (!set || set->empty()) continue;
        const std::string shims = (alloc_pkg.empty() ? std::string() : "package " + alloc_pkg + ";\n") + *set;
        if (!emit_source_tagged(shims.c_str(), "<metaprog>") && g_metaprog_diags)
            // Never a static marked expanded without its shims: the program would run on the default allocator.
            g_metaprog_diags->push_back(std::format(
                "the `#[global_allocator]` shims of the expanded static `{}` did not parse in package `{}`", g, alloc_pkg));
    }
    return 1;
}

// Function-style macros (slice 1.3b): host shim returning the bytes
// pointer for the (site_id, arg_idx)-th ARG of a `name!(...)` call.
// The driver populates `g_macro_args` before invoking each metacall
// thunk; the thunk constructs `ExprBlob { ptr: logos_macro_arg(N, i) }`
// which the splice path then decodes via lower_writ_blob.
//
// Returns ptr past the 8-byte `[u64 size]` prefix so the result is
// directly usable as an `ExprBlob.ptr` / `WritStatic.ptr`. Aborts on
// out-of-range indices — that would indicate a sema/driver mismatch.
extern "C" const uint8_t* logos_macro_arg(uint64_t site_id, uint64_t arg_idx) {
    if (!g_macro_args) {
        std::fprintf(stderr,
            "logos_macro_arg: invoked outside metacall driver (site=%llu)\n",
            static_cast<unsigned long long>(site_id));
        std::abort();
    }
    const uint8_t* p = logos::compiler::lir_mirror_macro_arg_get(*g_macro_args, site_id, arg_idx);
    if (!p) {
        std::fprintf(stderr,
            "logos_macro_arg: no arg at site %llu idx %llu\n",
            static_cast<unsigned long long>(site_id),
            static_cast<unsigned long long>(arg_idx));
        std::abort();
    }
    return p;
}

// The RULE-IR handoff. Where `logos_macro_arg` returns a byte range that the
// thunk turns into a `str`, this returns a pointer INTO the compiler's own Writ
// arena — the root of an RQProgram the compiler already parsed. The handler
// wraps it as `WAny::ref_to(ptr)` and walks it in place; nothing is copied and
// nothing is deserialised. Same shape as `logos_get_module_ast_oview`.
//
// The doc is a never-move MultiChunk arena kept alive by rule_ir's table for the
// whole dispatch loop, so the pointer cannot dangle under the handler.
extern "C" const uint8_t* logos_rule_ir(uint64_t site_id) {
    const uint8_t* p = logos::compiler::rule_ir::root_ptr(site_id);
    if (!p) {
        std::fprintf(stderr, "logos_rule_ir: no parsed rule IR at site %llu\n",
                     static_cast<unsigned long long>(site_id));
        std::abort();
    }
    return p;
}

// Pack a stack-local `[*const Ident; N]` (one entry per `#name` site
// inside `quote_item!`) into a single owned heap allocation suitable for
// storing in a QuoteItemBlob that will be returned/moved across stack
// frames. Layout:
//   [u64 N] [N × IdentPod{ptr,len}] [packed bytes...]
// IdentPod.ptr is absolute and points into the same blob's byte section.
// `logos_emit_item_blob_subst` reads this layout directly. Returns null
// if alloc fails. Even N=0 returns a non-null 8-byte header so callers
// can treat the field uniformly.
extern "C" const uint8_t* logos_qib_pack_idents(
        const void* const* arr, uint64_t n) {
    struct IdentPod { const uint8_t* ptr; uint64_t len; };
    uint64_t pod_bytes = 8 + n * sizeof(IdentPod);
    uint64_t total_str = 0;
    for (uint64_t i = 0; i < n; ++i) {
        const auto* p = reinterpret_cast<const IdentPod*>(arr[i]);
        if (p) total_str += p->len;
    }
    uint64_t total = pod_bytes + total_str;
    auto* buf = static_cast<uint8_t*>(std::malloc(total));
    if (!buf) return nullptr;
    *reinterpret_cast<uint64_t*>(buf) = n;
    auto* pods = reinterpret_cast<IdentPod*>(buf + 8);
    uint64_t byte_off = pod_bytes;
    for (uint64_t i = 0; i < n; ++i) {
        const auto* p = reinterpret_cast<const IdentPod*>(arr[i]);
        uint64_t l = (p ? p->len : 0);
        pods[i].len = l;
        pods[i].ptr = buf + byte_off;
        if (p && l > 0) {
            std::memcpy(buf + byte_off, p->ptr, l);
            byte_off += l;
        }
    }
    return buf;
}

extern "C" void logos_qib_free_idents(const uint8_t* blob) {
    if (blob) std::free(const_cast<uint8_t*>(blob));
}

// Pack a stack-local `[*const u8; N]` (one entry per `#(expr)` ExprBlob site
// inside `quote_item!`) into a single owned heap allocation. Each input
// pointer is an `ExprBlob.ptr` value: it points past an 8-byte length
// prefix into the Writ bytes. We snapshot bytes (size = *(p-8)) so the
// resulting blob owns its lifetime. Layout:
//   [u64 N] [N × BlobEntry{offset:u64, size:u64}] [concatenated bodies]
// `offset` is absolute-from-buffer-start; the splice shim reads
// `(buf+offset, size)` directly. Even N=0 returns a non-null 8-byte header.
extern "C" const uint8_t* logos_qib_pack_blobs(
        const uint8_t* const* arr, uint64_t n) {
    struct BlobEntry { uint64_t offset; uint64_t size; };
    uint64_t hdr_bytes = 8 + n * sizeof(BlobEntry);
    uint64_t total_body = 0;
    std::vector<uint64_t> sizes(n, 0);
    for (uint64_t i = 0; i < n; ++i) {
        const uint8_t* p = arr[i];
        if (p) {
            sizes[i] = blob_size_(p);
            total_body += 8 + sizes[i];   // the prefix too: it carries the fragment kind
        }
    }
    uint64_t total = hdr_bytes + total_body;
    auto* buf = static_cast<uint8_t*>(std::malloc(total));
    if (!buf) return nullptr;
    *reinterpret_cast<uint64_t*>(buf) = n;
    auto* entries = reinterpret_cast<BlobEntry*>(buf + 8);
    uint64_t byte_off = hdr_bytes;
    for (uint64_t i = 0; i < n; ++i) {
        entries[i].offset = byte_off;
        entries[i].size   = sizes[i];
        if (arr[i] && sizes[i] > 0) {
            std::memcpy(buf + byte_off, arr[i] - 8, 8 + sizes[i]);
            entries[i].offset = byte_off + 8;
            byte_off += 8 + sizes[i];
        }
    }
    return buf;
}

extern "C" void logos_qib_free_blobs(const uint8_t* blob) {
    if (blob) std::free(const_cast<uint8_t*>(blob));
}

// ADR 0059 R2: snapshot `n` value antiquotes (address + tag each) into an owned
// blob: [u64 n][u64 total][n × {tag, lo, hi, off, len}][string bytes]. Freed by
// logos_qib_free_blobs.
extern "C" const uint8_t* logos_qib_pack_values(const uint8_t* const* arr, const uint8_t* tags, uint64_t n) {
    std::vector<AqValue> vs;
    uint64_t total = 16 + n * 40;
    for (uint64_t i = 0; i < n; ++i) total += vs.emplace_back(aq_read_(arr[i], tags[i])).text.size();
    auto* buf = static_cast<uint8_t*>(std::malloc(total));
    if (!buf) return nullptr;
    auto* h = reinterpret_cast<uint64_t*>(buf);
    h[0] = n; h[1] = total;
    uint64_t off = 16 + n * 40;
    for (uint64_t i = 0; i < n; ++i) {
        uint64_t* r = h + 2 + 5 * i;
        r[0] = vs[i].tag; r[1] = uint64_t(vs[i].bits); r[2] = uint64_t(vs[i].bits >> 64);
        r[3] = off; r[4] = vs[i].text.size();
        std::memcpy(buf + off, vs[i].text.data(), r[4]);
        off += r[4];
    }
    return buf;
}

// Pack `[*const Vec<Ident>; N]` into an owned heap blob. Vec<Ident>
// layout in Logos: { ptr: *const Ident, len: u64, cap: u64 } — we read
// only ptr+len. Each Ident is { ptr: *const u8, len: u64 }; we snapshot
// the bytes too so the QIB owns its lifetime. Layout:
//   [u64 N_cursors]
//   [N_cursors × {count: u64, pods_offset: u64}]
//   [pods + ident bytes...]
// `pods_offset` is absolute-from-buffer-start.
// `depths[i]` is the nesting depth of cursor i: 1 → arr[i] is
// `*const Vec<Ident>`; 2 → `*const Vec<Vec<Ident>>` (ragged, T2-30). A null
// `depths` means all depth-1 (legacy callers). The packed blob keeps all
// idents contiguous at pods_offset; depth-2 cursors additionally store O
// sub-lengths at inner_counts_offset (CSR).
extern "C" const uint8_t* logos_qib_pack_cursors(
        const void* const* arr, const uint8_t* depths, uint64_t n) {
    struct IdentPod  { const uint8_t* ptr; uint64_t len; };
    struct CursorHdr { uint64_t count; uint64_t pods_offset; uint64_t inner_counts_offset; uint64_t typeh; };
    struct VecPod    { const IdentPod* ptr; uint64_t len; uint64_t cap; };
    struct VecVecPod { const VecPod*  ptr; uint64_t len; uint64_t cap; };
    // Depth 3 = Vec<ExprBlob> splice cursor. ExprBlob is a bare pointer to
    // WritStatic-shaped bytes whose size sits 8 bytes BEFORE the pointer
    // (same convention logos_qib_pack_blobs reads). Packed as IdentPods
    // whose bytes are the serialized doc — the subst side tells them apart
    // by the 0x800000 bit in the placeholder encoding, not by layout.
    struct BlobRefPod  { const uint8_t* ptr; };
    struct VecBlobPod  { const BlobRefPod* ptr; uint64_t len; uint64_t cap; };
    auto depth_of = [&](uint64_t i) -> uint8_t {
        return depths ? depths[i] : 1;
    };
    auto blob_size_of = [](const BlobRefPod& b) -> uint64_t { return b.ptr ? blob_size_(b.ptr) : 0; };

    uint64_t hdr_bytes = 8 + n * sizeof(CursorHdr);
    // First pass: per-cursor OUTER count, total pods, total inner_counts
    // entries (= Σ outer counts of depth-2 cursors), and total ident bytes.
    std::vector<uint64_t> outer_counts(n, 0);
    uint64_t total_pods = 0, total_str = 0, total_ic = 0;
    // ADR 0059 R2b: depth 4 = Vec<TypeH>, 5 = Vec<Vec<TypeH>>; each TypeH is a 4-byte pod (`typeh` = 1).
    struct RawVec { const uint8_t* ptr; uint64_t len; uint64_t cap; };
    for (uint64_t i = 0; i < n; ++i) {
        if (const auto* v = reinterpret_cast<const RawVec*>(arr[i]); v && depth_of(i) >= 4) {
            outer_counts[i] = v->len;
            const auto* vv = reinterpret_cast<const RawVec*>(v->ptr);
            uint64_t tp = v->len;
            if (depth_of(i) == 5) { total_ic += v->len; tp = 0; for (uint64_t o = 0; o < v->len; ++o) tp += vv[o].len; }
            total_pods += tp;
            total_str += 4 * tp;
        } else if (depth_of(i) == 3) {
            const auto* v = reinterpret_cast<const VecBlobPod*>(arr[i]);
            if (!v) continue;
            outer_counts[i] = v->len;
            total_pods += v->len;
            for (uint64_t j = 0; j < v->len; ++j)
                total_str += 8 + blob_size_of(v->ptr[j]);
        } else if (depth_of(i) == 2) {
            const auto* vv = reinterpret_cast<const VecVecPod*>(arr[i]);
            if (!vv) continue;
            outer_counts[i] = vv->len;
            total_ic += vv->len;
            for (uint64_t o = 0; o < vv->len; ++o) {
                const VecPod& inner = vv->ptr[o];
                total_pods += inner.len;
                for (uint64_t k = 0; k < inner.len; ++k)
                    total_str += inner.ptr[k].len;
            }
        } else {
            const auto* v = reinterpret_cast<const VecPod*>(arr[i]);
            if (!v) continue;
            outer_counts[i] = v->len;
            total_pods += v->len;
            for (uint64_t j = 0; j < v->len; ++j) total_str += v->ptr[j].len;
        }
    }
    uint64_t ic_bytes = total_ic * sizeof(uint64_t);
    uint64_t total = hdr_bytes + ic_bytes
                   + total_pods * sizeof(IdentPod) + total_str;
    auto* buf = static_cast<uint8_t*>(std::malloc(total));
    if (!buf) return nullptr;
    *reinterpret_cast<uint64_t*>(buf) = n;
    auto* hdrs = reinterpret_cast<CursorHdr*>(buf + 8);
    uint64_t ic_off  = hdr_bytes;
    uint64_t pod_off = hdr_bytes + ic_bytes;
    uint64_t str_off = pod_off + total_pods * sizeof(IdentPod);
    auto emit_pod = [&](IdentPod* pods, uint64_t idx, const IdentPod& src) {
        pods[idx].len = src.len;
        if (src.len > 0 && src.ptr) {
            std::memcpy(buf + str_off, src.ptr, src.len);
            pods[idx].ptr = buf + str_off;
            str_off += src.len;
        } else {
            pods[idx].ptr = nullptr;
        }
    };
    for (uint64_t i = 0; i < n; ++i) {
        hdrs[i].count              = outer_counts[i];
        hdrs[i].pods_offset        = pod_off;
        hdrs[i].inner_counts_offset = 0;
        hdrs[i].typeh = depth_of(i) >= 4;
        auto* pods = reinterpret_cast<IdentPod*>(buf + pod_off);
        if (const auto* v = reinterpret_cast<const RawVec*>(arr[i]); v && depth_of(i) >= 4) {
            uint64_t flat = 0;
            auto put = [&](const RawVec& r) {
                for (uint64_t k = 0; k < r.len; ++k) emit_pod(pods, flat++, IdentPod{r.ptr + 4 * k, 4});
            };
            if (depth_of(i) == 4) put(*v);
            else {
                hdrs[i].inner_counts_offset = ic_off;
                auto* ic = reinterpret_cast<uint64_t*>(buf + ic_off);
                const auto* vv = reinterpret_cast<const RawVec*>(v->ptr);
                for (uint64_t o = 0; o < v->len; ++o) { ic[o] = vv[o].len; put(vv[o]); }
                ic_off += v->len * sizeof(uint64_t);
            }
            pod_off += flat * sizeof(IdentPod);
        } else if (depth_of(i) == 3) {
            const auto* v = reinterpret_cast<const VecBlobPod*>(arr[i]);
            if (!v) continue;
            for (uint64_t j = 0; j < v->len; ++j) {
                // the prefix rides along (its top byte is the fragment kind): the pod points past it
                const uint8_t* p = v->ptr[j].ptr;
                const uint64_t sz = blob_size_of(v->ptr[j]);
                pods[j].len = sz;
                pods[j].ptr = nullptr;
                if (p && sz > 0) {
                    std::memcpy(buf + str_off, p - 8, 8 + sz);
                    pods[j].ptr = buf + str_off + 8;
                    str_off += 8 + sz;
                }
            }
            pod_off += v->len * sizeof(IdentPod);
        } else if (depth_of(i) >= 2) {
            const auto* vv = reinterpret_cast<const VecVecPod*>(arr[i]);
            if (!vv) continue;
            hdrs[i].inner_counts_offset = ic_off;
            auto* ic = reinterpret_cast<uint64_t*>(buf + ic_off);
            uint64_t flat = 0;
            for (uint64_t o = 0; o < vv->len; ++o) {
                const VecPod& inner = vv->ptr[o];
                ic[o] = inner.len;
                for (uint64_t k = 0; k < inner.len; ++k)
                    emit_pod(pods, flat++, inner.ptr[k]);
            }
            ic_off  += vv->len * sizeof(uint64_t);
            pod_off += flat * sizeof(IdentPod);
        } else {
            const auto* v = reinterpret_cast<const VecPod*>(arr[i]);
            if (!v) continue;
            for (uint64_t j = 0; j < v->len; ++j) emit_pod(pods, j, v->ptr[j]);
            pod_off += v->len * sizeof(IdentPod);
        }
    }
    return buf;
}

extern "C" void logos_qib_free_cursors(const uint8_t* blob) {
    if (blob) std::free(const_cast<uint8_t*>(blob));
}

// Hygiene gensym: returns pointer to a fresh ident byte sequence
// `<prefix>__hyg_<N>`, with `*out_len` set to its length. Bytes live
// for the rest of the compilation (host owns them in a global vector
// of unique_ptr<string> so addresses stay stable across pushes).
// Counter is process-global; uniqueness across the whole compile.
// (trait identity, target name) of an impl a derive handler is synthesizing
// (#723): has_trait holds before the impl is lowered.
static std::set<std::pair<std::string, std::string>> g_mp_pending_impls;
// The module a metaprogram's name queries resolve in: a hook's, or a running metacall's own (its site's file).
static size_t g_mp_metacall_ast = SIZE_MAX;
static size_t mp_hook_ast_() { return g_mp_metacall_ast != SIZE_MAX ? g_mp_metacall_ast : g_user_root_idx; }
static logos::writ::MemHolder* mp_hook_file_() {
    return g_asts && g_asts->size() > mp_hook_ast_() ? (*g_asts)[mp_hook_ast_()].holder() : nullptr;
}
static std::string mp_hook_pkg_() {
    auto* f = mp_hook_file_();
    if (!f || !(*g_asts)[mp_hook_ast_()].root().is_ref()) return {};
    return logos::compiler::module_package_name(logos::writ::as_tinymap((*g_asts)[mp_hook_ast_()].root(), f), f);
}
static std::unique_ptr<logos::compiler::SemaResolver> g_mp_resolver;   // the round's sema (ADR 0059 R1c), until it ends
// The declaration (`pkg::Name`) the path `key` names in the hook module, as written code there names it
// (ADR 0059 R1c); "" after reporting.
static std::string mp_decl_key_(const char* q, const uint8_t* p, uint64_t len, bool value = false) {
    namespace la = logos::compiler::ast;
    std::string_view key(reinterpret_cast<const char*>(p), len);
    std::vector<std::string> errs;
    std::string k;
    logos::compiler::LogosParser parser(key);
    logos::writ::Writ doc = parser.parse_type_ref();
    auto root = doc.is_null() ? logos::writ::TinyMapView{} : logos::writ::as_tinymap(doc.root(), doc.holder());
    auto code = root.is_null() ? logos::writ::AnyVal{} : root.get(la::CODE.code);
    if (!parser.at_eof() || !code.is_value() || code.as_value<int32_t>() != la::TYPE_REF.code || !root.has_key(la::NAME.code))
        errs.push_back(std::format("expects a path, got `{}`", key));
    else if (!g_mp_resolver || !mp_hook_file_())
        errs.push_back("name queries run only in a metaprogram hook");
    else
        k = g_mp_resolver->item_at(root, mp_hook_file_(), value, errs);
    for (auto& e : errs) logos_metaprog_error(std::format("{}: `{}`: {}", q, key, e).c_str());
    return errs.empty() ? k : std::string();
}
// "Declared somewhere" for a bare value name (value_name_known): the predicate a
// handler asks of a name its own scope does not bind; false is a legitimate answer.
static std::set<std::string> g_metaprog_value_names;
// Declared TYPES of consts/statics and of struct fields, in source spelling as
// written (`&'static str` stays `&'static str`, as rustc spells it).
static std::map<std::string, std::string> g_metaprog_value_types;   // pkg::Name -> type
static std::string metaprog_type_spelling(logos::compiler::TypeRef t) {
    return logos::compiler::type_str(t, true);
}
static std::map<std::string, std::vector<std::pair<std::string, std::string>>> g_metaprog_structs;   // pkg::Name -> fields
// Name-keyed DECLARATION KIND for metaprog (`type_decl_kind`). The codes are the
// TYPE_DECL_* constants of stdlib metaprog/ast.logos.
enum MetaprogTypeDeclKind : int32_t {
    kTdkStruct = 1, kTdkTupleStruct = 2, kTdkUnitStruct = 3, kTdkEnum = 4,
    kTdkUnion = 5, kTdkAlias = 6, kTdkTrait = 7, kTdkBuiltin = 8,
};
static std::map<std::string, int32_t> g_metaprog_type_kinds;   // pkg::Name -> kind
// A NON-GENERIC alias's target, in source spelling (keyed as the kinds). A
// generic alias (`type W<T> = T`) has no single target and is not recorded.
static std::map<std::string, std::string> g_metaprog_alias_targets;
static std::string_view metaprog_simple_name_(std::string_view n) {
    size_t cut = n.find_last_of(".:");
    return cut == std::string_view::npos ? n : n.substr(cut + 1);
}
static void note_metaprog_type_kind_(std::string_view pkg, std::string_view n, int32_t k) {
    n = metaprog_simple_name_(n);
    if (n.empty() || n.find('$') != std::string_view::npos) return;   // an instance, not a declaration
    g_metaprog_type_kinds.try_emplace(std::string(pkg) + "::" + std::string(n), k);
}
static void note_metaprog_impl_facts(const logos::compiler::lir::LProgram& prog) {
    for (auto& sd : prog.structs) {
        std::string_view n = sd.name();
        if (n.empty() || n.find('$') != std::string_view::npos) continue;   // an instance, not a declaration
        auto fs = sd.fields();
        note_metaprog_type_kind_(sd.pkg(), n,
            sd.is_union() ? kTdkUnion
            : fs.begin() == fs.end() ? kTdkUnitStruct
            : (*fs.begin()).name() == "0" ? kTdkTupleStruct : kTdkStruct);
        std::vector<std::pair<std::string, std::string>> f;
        for (auto& fv : sd.fields()) {
            auto t = fv.type(prog.type_pool.impl());
            f.emplace_back(std::string(fv.name()), t ? metaprog_type_spelling(t) : std::string());
        }
        g_metaprog_structs.try_emplace(std::string(sd.pkg()) + "::" + std::string(metaprog_simple_name_(n)), std::move(f));
    }
    for (auto& ed : prog.enums) note_metaprog_type_kind_(ed.pkg(), ed.name(), kTdkEnum);
    for (auto& tr : prog.traits) note_metaprog_type_kind_(tr.pkg(), tr.name(), kTdkTrait);
    for (auto& ta : prog.type_aliases) {
        note_metaprog_type_kind_(ta.pkg(), ta.name(), kTdkAlias);
        auto t = ta.type(prog.type_pool.impl());
        if (!t || logos::compiler::type_contains_typevar(t)) continue;
        g_metaprog_alias_targets.try_emplace(std::string(ta.pkg()) + "::" + std::string(metaprog_simple_name_(ta.name())),
                                             metaprog_type_spelling(t));
    }
    for (const auto& c : prog.consts) {
        std::string_view n = metaprog_simple_name_(c.name());
        if (n.empty()) continue;
        g_metaprog_value_names.emplace(n);
        auto t = c.type(prog.type_pool.impl());
        if (t) g_metaprog_value_types.try_emplace(std::string(c.pkg()) + "::" + std::string(n), metaprog_type_spelling(t));
    }
    for (const auto& f : prog.pending_trait_facts) g_mp_pending_impls.insert(f);
}
extern "C" int32_t logos_metaprog_value_known(const uint8_t* name, uint64_t len) {
    return g_metaprog_value_names.count(std::string(reinterpret_cast<const char*>(name), len)) ? 1 : 0;
}
static const uint8_t* metaprog_answer_(const std::string* s, uint64_t* out_len) {
    *out_len = s ? s->size() : 0;
    return s ? reinterpret_cast<const uint8_t*>(s->data()) : reinterpret_cast<const uint8_t*>("");
}
// The declared type of a const/static (source spelling).
extern "C" const uint8_t* logos_metaprog_value_type(const uint8_t* name, uint64_t len,
                                                   uint64_t* out_len) {
    std::string k = mp_decl_key_("value_type", name, len, true);
    auto it = g_metaprog_value_types.find(k);
    return metaprog_answer_(it == g_metaprog_value_types.end() ? nullptr : &it->second, out_len);
}
// The fields of the struct `ty` names; null for a declared non-struct (a
// builtin, an enum, an alias), and after reporting an unresolved key.
static const std::vector<std::pair<std::string, std::string>>* metaprog_struct_(const char* query, const uint8_t* ty,
                                                                                 uint64_t len, bool* known) {
    *known = logos::compiler::is_builtin_type_name(std::string_view(reinterpret_cast<const char*>(ty), len));
    if (*known) return nullptr;
    std::string k = mp_decl_key_(query, ty, len);
    *known = !k.empty();
    auto it = g_metaprog_structs.find(k);
    return it == g_metaprog_structs.end() ? nullptr : &it->second;
}
extern "C" const uint8_t* logos_metaprog_field_type(const uint8_t* ty, uint64_t ty_len,
                                                   const uint8_t* field, uint64_t field_len,
                                                   uint64_t* out_len) {
    bool known = false;
    std::string_view want(reinterpret_cast<const char*>(field), field_len);
    if (auto* s = metaprog_struct_("field_type", ty, ty_len, &known))
        for (auto& [fname, ftype] : *s)
            if (fname == want) return metaprog_answer_(&ftype, out_len);
    if (known)
        logos_metaprog_error(std::format("field_type: `{}` has no field `{}`",
                                         std::string_view(reinterpret_cast<const char*>(ty), ty_len), want).c_str());
    return metaprog_answer_(nullptr, out_len);
}
// A declared type that is no struct has no fields: 0.
extern "C" int64_t logos_metaprog_struct_field_count(const uint8_t* ty, uint64_t ty_len) {
    bool known = false;
    auto* s = metaprog_struct_("struct_field_count", ty, ty_len, &known);
    return s ? static_cast<int64_t>(s->size()) : 0;
}
extern "C" int32_t logos_metaprog_type_decl_kind(const uint8_t* ty, uint64_t ty_len) {
    if (logos::compiler::is_builtin_type_name(std::string_view(reinterpret_cast<const char*>(ty), ty_len))) return kTdkBuiltin;
    auto it = g_metaprog_type_kinds.find(mp_decl_key_("type_decl_kind", ty, ty_len));
    return it == g_metaprog_type_kinds.end() ? 0 : it->second;
}
// "" for a declared name that is no non-generic alias.
extern "C" const uint8_t* logos_metaprog_type_alias_target(const uint8_t* ty, uint64_t ty_len, uint64_t* out_len) {
    if (logos::compiler::is_builtin_type_name(std::string_view(reinterpret_cast<const char*>(ty), ty_len)))
        return metaprog_answer_(nullptr, out_len);
    auto it = g_metaprog_alias_targets.find(mp_decl_key_("type_alias_target", ty, ty_len));
    return metaprog_answer_(it == g_metaprog_alias_targets.end() ? nullptr : &it->second, out_len);
}
extern "C" const uint8_t* logos_metaprog_struct_field_name(const uint8_t* ty, uint64_t ty_len,
                                                          int64_t i, uint64_t* out_len) {
    bool known = false;
    auto* s = metaprog_struct_("struct_field_name", ty, ty_len, &known);
    if (s && i >= 0 && static_cast<size_t>(i) < s->size()) return metaprog_answer_(&(*s)[static_cast<size_t>(i)].first, out_len);
    if (known)
        logos_metaprog_error(std::format("struct_field_name: `{}` has no field {}",
                                         std::string_view(reinterpret_cast<const char*>(ty), ty_len), i).c_str());
    return metaprog_answer_(nullptr, out_len);
}
// ── ADR 0059 R1a: type handles (stdlib metaprog `TypeH`) ───────────────────
// A handle is a dense index into one append-only table for the whole compile.
// Its type is a deep copy into the host's own pool (a round's pool may not
// outlive the round), so equal handles are equal types. A type that mentions
// type parameters also records the item declaring them (`owner`): `T` of S and
// `T` of Q are two handles. Queries that need definitions, impls, substitution
// or layout ask the round's mono (MonoTypeOracle), lent the round's program.
namespace lc = logos::compiler;
struct MpType { lc::TypeRef t; std::string owner; };
static lc::TypePool g_mp_pool;
static std::vector<MpType> g_mp_types(1);   // 0: no handle (a query after a reported error)
static std::unordered_map<std::string, uint32_t> g_mp_type_ix;
static std::unique_ptr<lc::MonoTypeOracle> g_mp_oracle;   // this round's
static lc::lir::LProgram* g_mp_prog = nullptr;             // its output, while its hooks run
// The item a running hook or item thunk (a container, a deem query) is attached
// to: its node in the module at g_user_root_idx, and its name.
struct MpTarget { bool valid = false; uint32_t offset = 0; std::string name; };
static MpTarget g_mp_target;
struct MpTargetScope {
    explicit MpTargetScope(uint32_t off) {
        namespace w = logos::writ;
        g_mp_target = {};
        if (!g_asts || g_asts->size() <= g_user_root_idx) return;
        auto* hd = (*g_asts)[g_user_root_idx].holder();
        auto node = w::TinyMapView(w::arena_offset_t(off), hd);
        g_mp_target.valid = true;
        g_mp_target.offset = off;
        if (auto av = node.get(lc::ast::NAME.code); !av.is_null() && av.is_pointer())
            g_mp_target.name = std::string(w::StringView(av, hd).view());
    }
    ~MpTargetScope() { g_mp_target = {}; }
};
using MpParams = std::vector<std::pair<std::string, std::vector<std::string>>>;
// Owners whose parameters no declaration view answers: a fn signature (`fn:pkg::name`), ADR 0059 R3.
static std::unordered_map<std::string, MpParams> g_mp_owner_params;
static MpParams mp_params_(lc::MonoTypeOracle* o, const std::string& owner);
static std::string mp_target_path_();
static std::set<std::string> g_mp_texts;                   // answers' bytes, host-owned
// ADR 0059 R1b: the type sema resolved for each TYPE node of the round's ASTs (by node address;
// adopted into the host pool; null: it did not resolve). hir_lower shares written type nodes, so
// a node's address in the hook's AST is the one sema resolved. Cleared at the round's end.
static std::unordered_map<const void*, lc::TypeRef> g_mp_node_types;

static lc::TypeRef mp_adopt_(lc::TypeRef t) {
    if (!t) return t;
    lc::LogosTypeBuilder b = t.to_builder();
    for (lc::TypeRef* r : {&b.pointee, &b.elem, &b.assoc_base, &b.closure_ret}) *r = mp_adopt_(*r);
    for (auto* v : {&b.type_args, &b.tuple_elems, &b.closure_params, &b.closure_captures, &b.gat_args})
        for (auto& r : *v) r = mp_adopt_(r);
    return g_mp_pool.alloc(std::move(b));
}
static uint32_t mp_handle_(lc::TypeRef t, std::string_view owner) {
    if (!t) return 0;
    lc::TypeRef a = mp_adopt_(t);
    // A handle is the type itself, keyed by its interned node: the uid ignores regions (as TypeId does), and a
    // `&str` keyed by it answered for the `&'static str` a hook had asked first (its spelling leaked into code).
    const void* node = a.addr();
    std::string key(reinterpret_cast<const char*>(&node), sizeof node);
    const bool tv = lc::type_contains_typevar(a);
    if (tv) { key += '\0'; key += owner; }
    auto [it, fresh] = g_mp_type_ix.try_emplace(std::move(key), static_cast<uint32_t>(g_mp_types.size()));
    if (fresh) g_mp_types.push_back({a, tv ? std::string(owner) : std::string()});
    return it->second;
}
static const uint8_t* mp_text_(std::string s, uint64_t* out_len) {
    return metaprog_answer_(&*g_mp_texts.insert(std::move(s)).first, out_len);
}
static lc::MonoTypeOracle* mp_oracle_(const char* q) {
    if (g_mp_oracle && g_mp_prog) return g_mp_oracle.get();
    logos_metaprog_error(std::format("{}: type queries run only in a metaprogram hook", q).c_str());
    return nullptr;
}
// The declaration path of a nominal type, `pkg::Name`; empty for any other.
static std::string mp_decl_path_(lc::TypeRef t) {
    using K = lc::LogosType::Kind;
    if (t.kind() == K::Struct || t.kind() == K::ZonedStruct) return std::string(t.pkg_name()) + "::" + std::string(metaprog_simple_name_(t.struct_name()));
    if (t.kind() == K::Enum) return std::string(t.pkg_name()) + "::" + std::string(metaprog_simple_name_(t.enum_name()));
    return {};
}
// The type parameter names of the struct or enum `path` declares, in order.
static std::vector<std::string> mp_decl_params_(lc::MonoTypeOracle* o, const std::string& path) {
    std::vector<std::string> out;
    if (auto sd = o->struct_decl(path); sd.valid())
        sd.each_type_param([&](lc::lir_view::FnTParamView tp) { out.emplace_back(tp.name()); });
    else if (auto ed = o->enum_decl(path); ed.self.addr())
        ed.each_type_param([&](lc::lir_view::EnumTParamView tp) { out.emplace_back(tp.name()); });
    return out;
}
// The declaration's own type: its parameters as type variables (D1a).
static lc::TypeRef mp_decl_type_(lc::MonoTypeOracle* o, const std::string& path) {
    using K = lc::LogosType::Kind;
    lc::LogosTypeBuilder b;
    std::string_view name = metaprog_simple_name_(path);
    if (auto sd = o->struct_decl(path); sd.valid()) {
        b.kind = sd.is_zoned() ? K::ZonedStruct : K::Struct;
        b.struct_name = std::string(name);
        b.pkg_name = std::string(sd.pkg());
    } else if (auto ed = o->enum_decl(path); ed.self.addr()) {
        b.kind = K::Enum;
        b.enum_name = std::string(name);
        b.pkg_name = std::string(ed.pkg());
    } else {
        return nullptr;
    }
    for (auto& p : mp_decl_params_(o, path)) {
        lc::LogosTypeBuilder v;
        v.kind = K::TypeVar;
        v.type_var_name = p;
        b.type_args.push_back(g_mp_pool.alloc(std::move(v)));
    }
    return g_mp_pool.alloc(std::move(b));
}
// A declaration member's type `m` at the instance `h`: the declaration's
// parameters replaced by h's arguments.
static uint32_t mp_member_(lc::MonoTypeOracle* o, const MpType& h, lc::TypeRef m) {
    auto ps = mp_decl_params_(o, mp_decl_path_(h.t));
    auto as = h.t.type_args();
    std::vector<std::pair<std::string, lc::TypeRef>> s;
    for (size_t i = 0; i < ps.size() && i < as.size(); ++i) s.emplace_back(ps[i], as[i]);
    return mp_handle_(s.empty() ? m : o->subst(*g_mp_prog, m, s), h.owner);
}
// The identity (`pkg::Name`) of the trait `path` names in the hook module (ADR 0059 R1c); "" after reporting.
static std::string mp_trait_(const char* q, std::string_view path, size_t* arity = nullptr) {
    std::vector<std::string> errs;
    std::string id = g_mp_resolver ? g_mp_resolver->trait_at(path, mp_hook_file_(), errs, arity) : std::string();
    if (!g_mp_resolver) errs.push_back("type queries run only in a metaprogram hook");
    for (auto& e : errs) logos_metaprog_error(std::format("{}: `{}`: {}", q, path, e).c_str());
    return errs.empty() ? id : std::string();
}
// The hook target's type parameters from its AST (an item LIR keeps no
// declaration for: a container, a deem query), each with its inline and
// where-clause bounds resolved in the hook module's scope (c3).
static MpParams mp_target_ast_params_() {
    namespace la = lc::ast;
    namespace w = logos::writ;
    MpParams out;
    if (!g_mp_target.valid || !g_asts || g_asts->size() <= g_user_root_idx) return out;
    auto* hd = (*g_asts)[g_user_root_idx].holder();
    auto node = w::TinyMapView(w::arena_offset_t(g_mp_target.offset), hd);
    auto items = [&](w::TinyMapView n) {
        std::vector<w::TinyMapView> v;
        if (!n.has_key(la::ITEMS.code)) return v;
        auto av = n.get(la::ITEMS.code);
        if (av.is_null() || !av.is_pointer()) return v;
        auto arr = w::as_array(av, hd);
        for (uint64_t i = 0; i < arr.size(); ++i)
            if (auto e = arr.get(i); !e.is_null() && e.is_pointer()) v.push_back(w::as_tinymap(e, hd));
        return v;
    };
    auto code = [](w::TinyMapView n) { auto c = n.get(la::CODE.code); return c.is_value() ? c.as_value<int32_t>() : -1; };
    auto text = [&](w::TinyMapView n) { return std::string(w::StringView(n.get(la::NAME.code), hd).view()); };
    auto bounds = [&](w::TinyMapView tp, std::vector<std::string>& bs) {
        for (auto b : items(tp)) {
            if (code(b) != la::TRAIT_BOUND.code) continue;
            std::string path = text(b);
            if (b.has_key(la::QUAL_PARTS.code) && b.get(la::QUAL_PARTS.code).is_pointer()) {
                auto parts = w::as_array(b.get(la::QUAL_PARTS.code), hd);
                for (uint64_t i = 0; i < parts.size(); ++i)
                    path += (i + 1 == parts.size() ? "::" : ".") + text(w::as_tinymap(parts.get(i), hd));
            }
            if (std::string k = mp_trait_("has_trait", path); !k.empty()) bs.push_back(std::move(k));
        }
    };
    for (auto key : {la::TYPE_PARAMS.code, la::WHERE.code}) {
        if (!node.has_key(key) || !node.get(key).is_pointer()) continue;
        for (auto tp : items(w::as_tinymap(node.get(key), hd))) {
            if (code(tp) != la::TYPE_PARAM.code || !tp.has_key(la::NAME.code)) continue;
            std::string n = text(tp);
            auto it = std::find_if(out.begin(), out.end(), [&](auto& p) { return p.first == n; });
            if (it == out.end()) {
                if (key == la::WHERE.code) continue;   // a where-clause on no parameter of the item
                it = out.insert(out.end(), {n, {}});
            }
            bounds(tp, it->second);
        }
    }
    return out;
}
static std::string mp_target_path_() {
    return g_mp_target.name.empty() ? std::string() : mp_hook_pkg_() + "::" + g_mp_target.name;
}
// The type parameters `owner` declares, in order, with their bounds (trait identities).
static MpParams mp_params_(lc::MonoTypeOracle* o, const std::string& owner) {
    MpParams out;
    auto id = [](lc::lir_view::FnTraitBoundView b) {
        return std::string(b.identity_trait().empty() ? b.trait_name() : b.identity_trait());
    };
    if (auto sd = o->struct_decl(owner); sd.valid())
        sd.each_type_param([&](lc::lir_view::FnTParamView tp) {
            auto& p = out.emplace_back(std::string(tp.name()), std::vector<std::string>{});
            tp.each_bound([&](lc::lir_view::FnTraitBoundView b) { p.second.push_back(id(b)); });
        });
    else if (auto ed = o->enum_decl(owner); ed.self.addr())
        ed.each_type_param([&](lc::lir_view::EnumTParamView tp) {
            auto& p = out.emplace_back(std::string(tp.name()), std::vector<std::string>{});
            lc::lir_view::each_enum_tparam_bound(tp, [&](lc::lir_view::FnTraitBoundView b) { p.second.push_back(id(b)); });
        });
    else if (owner == mp_target_path_())
        out = mp_target_ast_params_();
    else if (auto it = g_mp_owner_params.find(owner); it != g_mp_owner_params.end())
        out = it->second;
    return out;
}
// `t: trait` (a resolved identity) for a handle's type, its parameters bound by their owner's declaration.
// `args` empty: the trait at any arguments (has_trait); else exactly those (has_trait_args).
static bool mp_has_trait_(lc::MonoTypeOracle* o, const MpType& h, const std::string& trait,
                          const std::vector<lc::TypeRef>& args = {}) {
    for (auto& [tr, target] : g_mp_pending_impls)
        if (tr == trait && (target == lc::type_str(h.t, true) || target == metaprog_simple_name_(mp_decl_path_(h.t)))) {
            if (args.empty()) return true;
            // A derive's promise names no arguments: answering would be a guess.
            logos_metaprog_error(std::format("has_trait_args: `{}: {}` is a derive pending in this round; "
                                             "its arguments are not known yet", lc::type_str(h.t, true), trait).c_str());
            return false;
        }
    std::map<std::string, std::vector<std::string>> bounds;
    if (!h.owner.empty())
        for (auto& [n, bs] : mp_params_(o, h.owner)) bounds[n] = bs;
    return o->holds(*g_mp_prog, h.t, trait, bounds, args);
}
static const MpType* mp_get_(const char* q, uint32_t h) {
    if (h == 0) return nullptr;   // the error that produced it is reported
    if (h < g_mp_types.size()) return &g_mp_types[h];
    logos_metaprog_error(std::format("{}: {} is no type handle", q, h).c_str());
    return nullptr;
}

// ── ADR 0059 R2 (D5): the node a value antiquote becomes ─────────────────────
// Nodes in the parser's own shapes, so a --gen-dir render reparses to the same tree.
struct MpNodes {
    logos::writ::Writ& doc;
    logos::writ::AnyVal at(uint32_t o) {
        return logos::writ::AnyVal::from_offset(logos::writ::WritAccess::base(doc), logos::writ::arena_offset_t(o));
    }
    uint32_t s(std::string_view v) {
        auto e = doc.make_string(v);
        return e ? uint32_t(e->offset().value()) : 0;
    }
    uint32_t mk(int32_t code, std::vector<std::pair<uint8_t, uint32_t>> kids,
                std::vector<std::pair<uint8_t, logos::writ::AnyVal>> vals = {}) {
        auto e = doc.make_tiny_map_view(kids.size() + vals.size() + 2);
        if (!e) return 0;
        const uint32_t o = uint32_t(e->offset().value());
        auto m = [&] { return logos::writ::TinyMapView(logos::writ::arena_offset_t(o), doc.holder()); };
        if (code) {
            (void)m().put(lc::ast::CODE.code, logos::writ::AnyVal::from_value<int32_t>(code));
            m().set_schema_type_code(logos::writ::schema::ast(code));
        }
        for (auto& [k, v] : kids) if (v) (void)m().put(k, at(v));
        for (auto& [k, v] : vals) (void)m().put(k, v);
        return o;
    }
    uint32_t arr(const std::vector<uint32_t>& xs) {
        auto e = doc.make_array(std::max<uint64_t>(1, xs.size()));
        if (!e) return 0;
        const uint32_t o = uint32_t(e->offset().value());
        for (uint32_t x : xs) (void)logos::writ::ArrayView(logos::writ::arena_offset_t(o), doc.holder()).push_back(at(x));
        return o;
    }
};

// A TypeH as TOKENS (D5): an absolute path rooted at the declaring package, so the
// quote stays serializable and re-resolves to exactly the handle's type.
static uint32_t mp_type_tree_(logos::writ::Writ& doc, lc::TypeRef t, const std::vector<std::string>* params,
                              std::string& why) {
    namespace la = lc::ast;
    using K = lc::LogosType::Kind;
    MpNodes b{doc};
    auto sub = [&](lc::TypeRef x) { return mp_type_tree_(doc, x, params, why); };
    auto subs = [&](const std::vector<lc::TypeRef>& xs, std::vector<uint32_t>& out) {
        for (lc::TypeRef x : xs) if (!out.emplace_back(sub(x))) return false;
        return true;
    };
    auto flag = [](bool v) { return logos::writ::AnyVal::from_value(uint8_t(v)); };
    // `a.b.c` + `Name`: NAME the first segment, QUAL_PARTS the rest as `seg` nodes.
    auto path = [&](std::string_view pkg, std::string_view nm, int32_t seg, std::vector<std::pair<uint8_t, uint32_t>>& kv) {
        std::vector<uint32_t> parts;
        const size_t dot = pkg.find('.');
        for (size_t i = dot; i != std::string_view::npos;) {
            const size_t j = pkg.find('.', i + 1);
            parts.push_back(b.mk(seg, {{la::NAME.code, b.s(pkg.substr(i + 1, j == std::string_view::npos ? j : j - i - 1))}}));
            i = j;
        }
        if (!nm.empty()) parts.push_back(b.mk(seg, {{la::NAME.code, b.s(nm)}}));
        kv.push_back({la::NAME.code, b.s(pkg.substr(0, dot))});
        if (!parts.empty()) kv.push_back({la::QUAL_PARTS.code, b.arr(parts)});
    };
    auto nominal = [&](std::string_view pkg, std::string_view nm, const std::vector<uint32_t>& as) -> uint32_t {
        if (pkg.empty()) {
            why = std::format("#ty: internal error: type `{}` has no declaring package (unreachable from "
                              "source: `package` is required)", lc::type_str(t, true));
            return 0;
        }
        std::vector<std::pair<uint8_t, uint32_t>> kv;
        path(pkg, as.empty() ? nm : std::string_view{}, 0, kv);
        if (as.empty()) return b.mk(la::TYPE_REF.code, kv);
        kv.push_back({la::TYPE.code, b.mk(la::GENERIC_INST.code, {{la::NAME.code, b.s(nm)}, {la::ITEMS.code, b.arr(as)}})});
        return b.mk(la::QUAL_TYPE.code, kv);
    };
    auto nominal_of = [&](std::string_view pkg, std::string_view nm) -> uint32_t {
        std::vector<uint32_t> as;
        return subs(t.type_args(), as) ? nominal(pkg, metaprog_simple_name_(nm), as) : 0;
    };
    // `&T` / `&mut T` / `*const T` / `*mut T` (an owning pointer is the Box / Rc / Arc struct).
    auto handle = [&](bool raw, bool mut, uint32_t p) -> uint32_t {
        if (!p) return 0;
        if (raw) return b.mk(la::PTR_TYPE.code, {{la::POINTEE.code, p}}, {{la::MUTPTR.code, flag(mut)}});
        return b.mk(mut ? la::MUT_REF_TYPE.code : la::REF_TYPE.code,
                    {{la::POINTEE.code, p}, {la::LIFETIME.code, t.lifetime() == "'static" ? b.s("'static") : 0}});
    };
    const K k = t.kind();
    if (lc::is_primitive_scalar_kind(k) || k == K::Never) return b.mk(la::TYPE_REF.code, {{la::NAME.code, b.s(lc::type_str(t))}});
    // `dyn Tr<A..>`, bare or behind `&` / `&mut` / `*const` / `*mut` (the HandleKind reading); no assoc bindings.
    if (const auto hk = t.handle_kind(); hk && !hk.smart && !hk.owning() && hk.object.gat_args().empty()
                                         && hk.fn == lc::TypeRef::FnFamily::Unstated) {
        const lc::TypeRef o = hk.object;
        std::vector<uint32_t> as;
        if (!subs(o.type_args(), as)) return 0;
        std::vector<std::pair<uint8_t, uint32_t>> kv{{la::ITEMS.code, as.empty() ? 0 : b.arr(as)}};
        const std::string_view pkg = o.pkg_name().view(), tn = metaprog_simple_name_(o.trait_name().view());
        if (pkg.empty()) kv.push_back({la::NAME.code, b.s(tn)});
        else path(pkg, tn, la::TRAIT_QUAL_SEG.code, kv);
        const bool by_ref = hk.borrowed();
        std::vector<std::pair<uint8_t, logos::writ::AnyVal>> fl;
        if (by_ref) fl.push_back({la::IS_REF.code, flag(true)});
        if (by_ref && hk.mut) fl.push_back({la::IS_MUT.code, flag(true)});
        const uint32_t d = b.mk(la::DYN_TYPE.code, kv, fl);
        return hk.form == lc::HandleKind::Form::Raw ? handle(true, hk.mut, d) : d;
    }
    switch (k) {
    case K::TypeVar: {
        const std::string n(t.type_var_name().view());
        if (params && n != "Self" && std::find(params->begin(), params->end(), n) == params->end()) {
            why = std::format("#ty: type parameter `{}` is not declared by the generated item", n);
            return 0;
        }
        return b.mk(la::TYPE_REF.code, {{la::NAME.code, b.s(n)}});
    }
    case K::Void: return b.mk(la::TUPLE_TYPE.code, {});
    case K::Tuple: {
        std::vector<uint32_t> es;
        return subs(t.tuple_elems(), es) ? b.mk(la::TUPLE_TYPE.code, {{la::ITEMS.code, b.arr(es)}}) : 0;
    }
    case K::Ref: case K::MutRef: return handle(false, k == K::MutRef, sub(t.pointee()));
    case K::Ptr:
        if (t.zoned_ptr()) break;
        return handle(true, t.mut_ptr(), sub(t.pointee()));
    case K::Str: return b.mk(la::TYPE_REF.code, {{la::NAME.code, b.s("str")}});
    case K::UnsizedSlice: {   // `[T]`
        const uint32_t e = sub(t.elem());
        return e ? b.mk(la::UNSIZED_SLICE_TYPE.code, {{la::TYPE.code, e}}) : 0;
    }
    case K::Array: {
        if (!t.arr_size_var().view().empty()) break;
        const uint32_t e = sub(t.elem());
        return e ? b.mk(la::ARR_TYPE.code, {{la::TYPE.code, e},
                        {la::SIZE.code, b.mk(la::ARR_LEN.code, {{la::SIZE.code, b.s(std::to_string(t.arr_size()))}})}}) : 0;
    }
    case K::Struct: case K::ZonedStruct: return nominal_of(t.pkg_name().view(), t.struct_name().view());
    case K::Enum: return nominal_of(t.pkg_name().view(), t.enum_name().view());
    case K::FnPtr: {   // `[unsafe] [extern "ABI"] fn(A..) -> R`
        if (!t.enum_name().view().empty()) break;   // C-variadic
        std::vector<uint32_t> ps;
        if (!subs(t.closure_params(), ps)) return 0;
        const bool unit = t.closure_ret().kind() == K::Void;
        const uint32_t r = unit ? 0 : sub(t.closure_ret());
        if (!unit && !r) return 0;
        std::vector<std::pair<uint8_t, logos::writ::AnyVal>> vals;
        if (t.mut_ptr()) vals.push_back({la::IS_UNSAFE.code, logos::writ::AnyVal::from_value(uint8_t(1))});
        const std::string abi(t.struct_name().view());
        return b.mk(la::FN_PTR_TYPE.code, {{la::PARAMS.code, b.mk(0, {{la::ITEMS.code, ps.empty() ? 0 : b.arr(ps)}})},
                                           {la::RET_TYPE.code, r}, {la::VALUE.code, abi.empty() ? 0 : b.s("\"" + abi + "\"")}},
                    vals);
    }
    case K::IntLit:   // a const-generic argument (`V<2>`)
        if (!t.const_val()) break;
        return b.mk(la::LIT_INT.code, {{la::VALUE.code, b.s(std::to_string(*t.const_val()))}});
    default: break;
    }
    const char* what = k == K::Closure ? "a closure type" : k == K::ImplTrait ? "an opaque type"
                     : k == K::Error ? "an error type" : k == K::InferredType ? "an inference variable"
                     : "a type with no spelling of its own";
    why = std::format("#ty: `{}` is {}: it has no spelling to splice", lc::type_str(t, true), what);
    return 0;
}

static uint32_t aq_node_(logos::writ::Writ& doc, const AqValue& v, const std::vector<std::string>* params,
                         std::string& why, bool writ, bool tyarg) {
    namespace la = lc::ast;
    MpNodes b{doc};
    if (v.tag == lc::kAqTypeH) {
        const MpType* m = mp_get_("#ty", uint32_t(v.bits));
        if (!m) why = "#ty: no type handle";
        uint32_t t = m ? mp_type_tree_(doc, m->t, params, why) : 0;
        if (!t || !writ) return t;
        // `<type:a.b.T>` would reparse as a CFG slot path: a qualified name goes in parentheses.
        if (logos::writ::TinyMapView(logos::writ::arena_offset_t(t), doc.holder()).has_key(la::QUAL_PARTS.code))
            t = b.mk(la::PAREN_TYPE.code, {{la::TYPE.code, t}});
        return b.mk(la::WRIT_TYPE_LIT.code, {{la::TYPE.code, t}});
    }
    if (v.tag == lc::kAqBool)
        return b.mk(writ ? la::WRIT_BOOL.code : la::LIT_BOOL.code, {}, {{la::VALUE.code, logos::writ::AnyVal::from_value(uint8_t(v.bits != 0))}});
    if (v.tag == lc::kAqStr)
        return b.mk(writ ? la::WRIT_STR.code : la::LIT_STR.code, {{la::VALUE.code, b.s(writ_str_quoted_(v.text))}});
    const auto& ik = lc::kAqIntKinds[v.tag - lc::kAqInt0];
    const bool neg = ik.is_signed && (v.bits >> 127);
    unsigned __int128 mag = neg ? ~v.bits + 1 : v.bits;
    std::string dec;
    do { dec.insert(dec.begin(), char('0' + int(mag % 10))); mag /= 10; } while (mag);
    if (writ) return b.mk(neg ? la::WRIT_NEG_INT.code : la::WRIT_INT.code, {{la::VALUE.code, b.s(dec)}});   // no width
    // A const generic argument: unsuffixed, as the parser reads `f::<2>` / `f::<-2>`.
    if (tyarg) return neg ? b.mk(la::LIT_INT.code, {{la::VALUE.code, b.s(dec)}}, {{la::LO_NEG.code, logos::writ::AnyVal::from_value(uint8_t(1))}})
                          : b.mk(la::LIT_INT.code, {{la::VALUE.code, b.s(dec)}});
    return b.mk(la::LIT_INT.code, {{la::VALUE.code, b.s((neg ? "-" : "") + dec + ik.suffix)}});
}

extern "C" uint32_t logos_metaprog_target_type() {
    auto* o = mp_oracle_("target_type");
    if (!o) return 0;
    std::string path = mp_target_path_();
    if (path.empty()) {
        logos_metaprog_error("target_type: no hook target (a metacall has none)");
        return 0;
    }
    if (lc::TypeRef t = mp_decl_type_(o, path)) return mp_handle_(t, path);
    logos_metaprog_error(std::format("target_type: the hook's target `{}` is no struct or enum", g_mp_target.name).c_str());
    return 0;
}
// ADR 0059 R1b: the type sema resolved for the TYPE node at `node` of the hook's AST.
extern "C" uint32_t logos_metaprog_type_of_node(uint32_t node) {
    if (!mp_oracle_("type_of_node")) return 0;
    if (!g_asts || g_asts->size() <= g_user_root_idx) return 0;
    const void* at = (*g_asts)[g_user_root_idx].holder()->base() + node;
    auto it = g_mp_node_types.find(at);
    if (it == g_mp_node_types.end()) {
        logos_metaprog_error("type_of_node: the node is no type node sema resolved (a type is asked of a type node only)");
        return 0;
    }
    if (!it->second) {
        logos_metaprog_error("type_of_node: the type node did not resolve");
        return 0;
    }
    return mp_handle_(it->second, lc::type_contains_typevar(it->second) ? mp_target_path_() : "");
}
// ── ADR 0059 R3: container declaration documents (stdlib metaprog container_decl) ──
// What sema checked at each container declaration this compile, its column and
// codec types adopted as handles' types. Kept for the whole compile: a deem plan
// asks for its class's declaration rounds after the item ran.
static std::vector<lc::ContainerDeclRec> g_mp_ctrs;
static std::unordered_map<std::string, uint32_t> g_mp_ctr_ix;   // pkg::Name -> 1 + index
static void mp_note_container_(const lc::ContainerDeclRec& r) {
    lc::ContainerDeclRec a = r;
    for (auto& c : a.cols) c.ty = mp_adopt_(c.ty);
    a.codec_ty = mp_adopt_(a.codec_ty);
    auto [it, fresh] = g_mp_ctr_ix.try_emplace(a.pkg + "::" + a.name, uint32_t(g_mp_ctrs.size() + 1));
    if (fresh) g_mp_ctrs.push_back(std::move(a)); else g_mp_ctrs[it->second - 1] = std::move(a);
}
// ADR 0060: the type of every `<type:..>` slot of a WritStatic value AST, by document uid, adopted at once
// (the factory reads the packed AST rounds later). stdlib metaprog cfg_slot_type.
static std::unordered_map<uint64_t, lc::TypeRef> g_mp_slot_types;
static void mp_note_slot_type_(uint64_t uid, lc::TypeRef t) { g_mp_slot_types[uid] = mp_adopt_(t); }
extern "C" uint32_t logos_metaprog_slot_type(uint64_t uid) {
    if (!mp_oracle_("cfg_slot_type")) return 0;
    auto it = g_mp_slot_types.find(uid);
    if (it == g_mp_slot_types.end()) {
        logos_metaprog_error(std::format("cfg_slot_type: no `<type:..>` slot of uid {} was lowered in this compile", uid).c_str());
        return 0;
    }
    return mp_handle_(it->second, std::string());
}
// ── ADR 0059 R3: fn signatures (stdlib metaprog fn_sig / method_sig) ──
static std::vector<std::pair<lc::FnSigRec, std::string>> g_mp_fns;   // the record, its parameters' owner
static uint32_t mp_fn_open_(const char* q, const std::string& path, lc::TypeRef self) {
    if (!mp_oracle_(q)) return 0;
    if (!g_mp_resolver) { logos_metaprog_error(std::format("{}: runs only in a metaprogram hook", q).c_str()); return 0; }
    lc::FnSigRec r;
    std::vector<std::string> errs;
    if (!g_mp_resolver->fn_sig(path, self, r, errs)) {
        for (auto& e : errs) logos_metaprog_error(e.c_str());
        if (errs.empty()) logos_metaprog_error(std::format("{}: `{}` did not resolve", q, path).c_str());
        return 0;
    }
    for (auto& t : r.params) t = mp_adopt_(t);
    r.ret = mp_adopt_(r.ret);
    for (auto& w : r.where) w.first = mp_adopt_(w.first);
    std::string owner = "fn:" + r.pkg + "::" + (self ? lc::type_str(self) + "::" : std::string()) + r.name;
    g_mp_owner_params[owner] = r.generics;
    g_mp_fns.emplace_back(std::move(r), std::move(owner));
    return uint32_t(g_mp_fns.size());
}
// `path`: `pkg::name`, or a bare name of the hook's package.
extern "C" uint32_t logos_metaprog_fn_open(const uint8_t* p, uint64_t len) {
    std::string path(reinterpret_cast<const char*>(p), len);
    if (path.find("::") == std::string::npos) path = mp_hook_pkg_() + "::" + path;
    return mp_fn_open_("fn_sig", path, nullptr);
}
extern "C" uint32_t logos_metaprog_method_open(uint32_t h, const uint8_t* p, uint64_t len) {
    const MpType* m = mp_get_("method_sig", h);
    return m ? mp_fn_open_("method_sig", std::string(reinterpret_cast<const char*>(p), len), m->t) : 0;
}
extern "C" int64_t logos_metaprog_fn_query(uint32_t rec, uint32_t op, uint64_t i) {
    if (rec == 0 || rec > g_mp_fns.size()) return 0;
    const auto& [r, owner] = g_mp_fns[rec - 1];
    auto h = [&, &owner = owner](lc::TypeRef t) -> int64_t {
        return t ? mp_handle_(t, lc::type_contains_typevar(t) ? owner : std::string()) : 0;
    };
    auto loud = [&](const char* what) -> int64_t {
        logos_metaprog_error(std::format("fn_sig: {} {} is out of range", what, i).c_str());
        return 0;
    };
    switch (op) {
    case 0: return int64_t(r.params.size());
    case 1: return i < r.params.size() ? h(r.params[i]) : loud("parameter");
    case 2: return h(r.ret);
    case 3: return r.is_method;
    case 4: return int64_t(r.generics.size());
    case 5: return i < r.generics.size() ? int64_t(r.generics[i].second.size()) : loud("generic");
    case 6: return int64_t(r.where.size());
    case 7: return i < r.where.size() ? h(r.where[i].first) : loud("where-clause");
    }
    return 0;
}
// Text answers: 0 name, 1 pkg, 2 generic i's name, 3 generic i's bound j (trait identity), 4 where-clause i's trait.
extern "C" const uint8_t* logos_metaprog_fn_text(uint32_t rec, uint32_t op, uint64_t i, uint64_t j, uint64_t* out_len) {
    static const std::string none;
    if (rec == 0 || rec > g_mp_fns.size()) return metaprog_answer_(&none, out_len);
    const auto& r = g_mp_fns[rec - 1].first;
    const std::string* s = &none;
    switch (op) {
    case 0: s = &r.name; break;
    case 1: s = &r.pkg; break;
    case 2: if (i < r.generics.size()) s = &r.generics[i].first; break;
    case 3: if (i < r.generics.size() && j < r.generics[i].second.size()) s = &r.generics[i].second[j]; break;
    case 4: if (i < r.where.size()) s = &r.where[i].second; break;
    }
    return metaprog_answer_(s, out_len);
}
// "" = the container item running now; else `pkg::Name`. 0 after reporting a miss.
extern "C" uint32_t logos_metaprog_ctr_open(const uint8_t* p, uint64_t len) {
    std::string k = len ? std::string(reinterpret_cast<const char*>(p), len) : mp_target_path_();
    if (auto it = g_mp_ctr_ix.find(k); it != g_mp_ctr_ix.end()) return it->second;
    if (len && g_mp_resolver) {   // ADR 0060 Q4: an import's container, its record built on demand
        lc::ContainerDeclRec r;
        std::vector<std::string> errs;
        if (g_mp_resolver->container_decl(k, r, errs)) {
            mp_note_container_(r);
            if (auto it = g_mp_ctr_ix.find(k); it != g_mp_ctr_ix.end()) return it->second;
        }
        for (auto& e : errs) logos_metaprog_error(std::format("container_decl_named: {}", e).c_str());
        if (!errs.empty()) return 0;
    }
    logos_metaprog_error(len ? std::format("container_decl_named: no container `{}` was declared in this compile", k).c_str()
                             : "container_decl: no container declaration (only a container item has one)");
    return 0;
}
extern "C" int64_t logos_metaprog_ctr_query(uint32_t rec, uint32_t op, uint64_t i) {
    if (rec == 0 || rec > g_mp_ctrs.size()) return 0;
    const auto& r = g_mp_ctrs[rec - 1];
    auto col = [&]() -> const lc::ContainerDeclRec::Col* { return i < r.cols.size() ? &r.cols[i] : nullptr; };
    switch (op) {
    case 0: return r.is_pub;
    case 1: return int64_t(r.cols.size());
    case 2: return col() && col()->param;
    case 3: return col() ? mp_handle_(col()->ty, lc::type_contains_typevar(col()->ty) ? r.pkg + "::" + r.name : "") : 0;
    case 4: return int64_t(r.measures.size());
    case 5: return int64_t(r.ops.size());
    case 6: return int64_t(r.streams.size());
    case 7: return int64_t(r.statistics.size());
    case 8: return int64_t(r.gnames.size());
    case 9: return r.codec_ty ? mp_handle_(r.codec_ty, {}) : 0;
    case 11: return int64_t(r.parts.size());
    case 10: { auto it = g_mp_ctr_ix.find(mp_target_path_()); return it != g_mp_ctr_ix.end() && it->second == rec ? g_mp_target.offset : 0; }
    }
    return 0;
}
extern "C" const uint8_t* logos_metaprog_ctr_text(uint32_t rec, uint32_t op, uint64_t i, uint64_t* out_len) {
    static const std::string none;
    if (rec == 0 || rec > g_mp_ctrs.size()) return metaprog_answer_(&none, out_len);
    const auto& r = g_mp_ctrs[rec - 1];
    auto at = [&](const auto& v, auto f) -> const std::string* { return i < v.size() ? &f(v[i]) : &none; };
    const std::string* s = &none;
    switch (op) {
    case 0: s = &r.name; break;      case 1: s = &r.pkg; break;     case 2: s = &r.kind; break;
    case 3: s = &r.generics; break;  case 4: s = &r.value; break;   case 5: s = &r.codec; break;
    case 6: s = &r.alphabet; break;
    case 7: s = at(r.gnames, [](auto& x) -> auto& { return x; }); break;
    case 8: s = at(r.statistics, [](auto& x) -> auto& { return x; }); break;
    case 9: s = at(r.streams, [](auto& x) -> auto& { return x; }); break;
    case 10: s = at(r.cols, [](auto& x) -> auto& { return x.stream; }); break;
    case 11: s = at(r.cols, [](auto& x) -> auto& { return x.name; }); break;
    case 12: s = at(r.measures, [](auto& x) -> auto& { return x.stream; }); break;
    case 13: s = at(r.measures, [](auto& x) -> auto& { return x.mfn; }); break;
    case 14: s = at(r.measures, [](auto& x) -> auto& { return x.arg; }); break;
    case 15: s = at(r.ops, [](auto& x) -> auto& { return x.stream; }); break;
    case 16: s = at(r.ops, [](auto& x) -> auto& { return x.verb; }); break;
    case 17: s = at(r.ops, [](auto& x) -> auto& { return x.ahead; }); break;
    case 18: s = at(r.ops, [](auto& x) -> auto& { return x.ainner; }); break;
    case 19: s = at(r.parts, [](auto& x) -> auto& { return x.first; }); break;
    case 20: s = at(r.parts, [](auto& x) -> auto& { return x.second; }); break;
    }
    return metaprog_answer_(s, out_len);
}
// ── ADR 0059 R3: the relations a source type offers (stdlib metaprog source_rels) ──
static std::vector<std::vector<lc::SourceRelRec>> g_mp_srcs(1);   // 0: after a reported error
extern "C" uint32_t logos_metaprog_src_open(uint32_t h) {
    if (h == 0 || h >= g_mp_types.size()) return 0;
    std::vector<std::string> errs, refused;
    if (!g_mp_resolver) errs.push_back("type queries run only in a metaprogram hook");
    auto rels = g_mp_resolver ? g_mp_resolver->source_rels(g_mp_types[h].t, errs, refused) : std::vector<lc::SourceRelRec>{};
    // A refused declaration is left out of a record that stays sound: the plan goes on, the compile fails.
    for (auto& e : refused) logos_metaprog_error(std::format("source_rels: {}", e).c_str());
    for (auto& e : errs) logos_metaprog_error(std::format("source_rels: {}", e).c_str());
    if (!errs.empty()) return 0;
    g_mp_srcs.push_back(std::move(rels));
    return uint32_t(g_mp_srcs.size() - 1);
}
// A reporter slot: 0 materialiser, 1 size, 2 estimate, 3 op i, 4 distinct i, 5 agg i.
static const lc::SourceRelRec::Fn* mp_src_fn_(const lc::SourceRelRec& r, uint32_t slot, uint64_t i) {
    switch (slot) {
    case 0: return &r.mat;  case 1: return &r.size;  case 2: return &r.est;
    case 3: return i < r.ops.size() ? &r.ops[i].f : nullptr;
    case 4: return i < r.ndv.size() ? &r.ndv[i].f : nullptr;
    case 5: return i < r.aggs.size() ? &r.aggs[i].f : nullptr;
    }
    return nullptr;
}
extern "C" int64_t logos_metaprog_src_query(uint32_t rec, uint32_t op, uint64_t rel, uint64_t i) {
    if (rec == 0 || rec >= g_mp_srcs.size()) return 0;
    const auto& rs = g_mp_srcs[rec];
    if (op == 0) return int64_t(rs.size());
    if (rel >= rs.size()) return 0;
    const auto& r = rs[rel];
    if (op >= 20 && op < 26) { auto* f = mp_src_fn_(r, op - 20, i); return f ? mp_handle_(f->ret, {}) : 0; }
    if (op >= 30 && op < 36) { auto* f = mp_src_fn_(r, op - 30, i); return f ? (f->iter ? 1 : 0) | (f->batch ? 2 : 0) : 0; }
    switch (op) {
    case 1: return int64_t(r.cols.size());
    case 2: return i < r.cols.size() ? mp_handle_(r.cols[i].ty, {}) : 0;
    case 3: return int64_t(r.ops.size());
    case 4: return int64_t(r.uniq.size());
    case 5: return int64_t(r.ndv.size());
    case 6: return int64_t(r.aggs.size());
    case 7: return int64_t(r.est_cols.size());
    case 8: return (r.ordered ? 1 : 0) | (r.bidir ? 2 : 0) | (r.randacc ? 4 : 0) | (r.rowmajor ? 8 : 0);
    case 9: return i < r.ops.size() && r.ops[i].exact;
    }
    return 0;
}
extern "C" const uint8_t* logos_metaprog_src_text(uint32_t rec, uint32_t op, uint64_t rel, uint64_t i, uint64_t* out_len) {
    static const std::string none;
    if (rec == 0 || rec >= g_mp_srcs.size() || rel >= g_mp_srcs[rec].size()) return metaprog_answer_(&none, out_len);
    const auto& r = g_mp_srcs[rec][rel];
    auto at = [&](const auto& v, auto f) -> const std::string* { return i < v.size() ? &f(v[i]) : &none; };
    const std::string* s = &none;
    if (op >= 20 && op < 26) { auto* f = mp_src_fn_(r, op - 20, i); return metaprog_answer_(f ? &f->fn : &none, out_len); }
    switch (op) {
    case 0: s = &r.rel; break;  case 1: s = &r.trait; break;  case 2: s = &r.module; break;  case 3: s = &r.ord; break;
    case 4: s = at(r.cols, [](auto& x) -> auto& { return x.name; }); break;
    case 5: s = at(r.ops, [](auto& x) -> auto& { return x.col; }); break;
    case 6: s = at(r.ops, [](auto& x) -> auto& { return x.cmp; }); break;
    case 7: s = at(r.uniq, [](auto& x) -> auto& { return x; }); break;
    case 8: s = at(r.est_cols, [](auto& x) -> auto& { return x; }); break;
    case 9: s = at(r.ndv, [](auto& x) -> auto& { return x.col; }); break;
    case 10: s = at(r.aggs, [](auto& x) -> auto& { return x.col; }); break;
    }
    return metaprog_answer_(s, out_len);
}
// What a type text may not name, "" when nothing: `typeof` (D6) anywhere; at scope 0 a path head
// that is neither qualified nor a language type.
static std::string mp_text_refusal_(logos::writ::AnyVal v, logos::writ::MemHolder* h, bool scope0, bool qual_head) {
    namespace w = logos::writ;
    namespace la = lc::ast;
    if (v.is_null() || !v.is_pointer()) return {};
    const auto tc = w::TypeTag::read_before(v.resolve()).type_code();
    if (tc == w::type_hash::Array) {
        auto a = w::as_array(v, h);
        for (uint64_t i = 0; i < a.size(); ++i)
            if (auto r = mp_text_refusal_(a.get(i), h, scope0, false); !r.empty()) return r;
        return {};
    }
    if (tc != w::type_hash::TinyObjectMap) return {};
    auto m = w::as_tinymap(v, h);
    auto cv = m.get(la::CODE.code);
    const int32_t c = cv.is_value() ? cv.as_value<int32_t>() : -1;
    if (c == la::TYPEOF_TYPE.code) return "`typeof` names no path (ADR 0059 D6)";
    if (scope0 && !qual_head && m.has_key(la::NAME.code) && m.get(la::NAME.code).is_pointer() &&
        ((c == la::TYPE_REF.code && !m.has_key(la::QUAL_PARTS.code)) || c == la::GENERIC_INST.code))
        if (auto n = w::StringView(m.get(la::NAME.code), h).view(); !lc::is_builtin_type_name(n))
            return std::format("a bare name at scope 0; spell the full path (`pkg.{}`)", n);
    for (uint8_t k = 0; k < 52; ++k)
        if (m.has_key(k) && k != la::CODE.code)
            if (auto r = mp_text_refusal_(m.get(k), h, scope0, c == la::QUAL_TYPE.code && k == la::TYPE.code); !r.empty())
                return r;
    return {};
}
// The node at offset `off` is `v` or lies under it.
static bool mp_holds_node_(logos::writ::AnyVal v, logos::writ::MemHolder* h, uint32_t off) {
    namespace w = logos::writ;
    if (v.is_null() || !v.is_pointer()) return false;
    if (uint32_t(v.resolve() - h->base()) == off) return true;
    const auto tc = w::TypeTag::read_before(v.resolve()).type_code();
    if (tc == w::type_hash::Array) {
        auto a = w::as_array(v, h);
        for (uint64_t i = 0; i < a.size(); ++i)
            if (mp_holds_node_(a.get(i), h, off)) return true;
    } else if (tc == w::type_hash::TinyObjectMap) {
        auto m = w::as_tinymap(v, h);
        for (uint8_t k = 0; k < 52; ++k)
            if (m.has_key(k) && mp_holds_node_(m.get(k), h, off)) return true;
    }
    return false;
}
// `text`, parsed as one type by the parser, resolved by the round's sema as written code at `scope`
// resolves it (ADR 0059 R1c): a node of the hook's module, whose file scope it takes and, at the
// target's subtree, the target's type parameters; 0 is the root scope (pub items, no imports).
// A bare generic struct or enum is its declaration over its parameters (D1a). 0 after reporting.
static uint32_t mp_type_text_(const char* q, std::string_view text, uint32_t scope) {
    if (lc::is_builtin_type_name(text)) return mp_handle_(lc::builtin_type_named(g_mp_pool, text), {});
    auto loud = [&](std::string_view why) {
        logos_metaprog_error(std::format("{}: `{}`: {}", q, text, why).c_str());
        return 0u;
    };
    auto* o = mp_oracle_(q);
    auto* file = mp_hook_file_();
    if (!o) return 0;
    if (!g_mp_resolver || !file) return loud("type queries run only in a metaprogram hook");
    if (scope >= file->arena().head().used) return loud(std::format("{} is no node of the hook's module", scope));
    lc::LogosParser parser(text);
    logos::writ::Writ doc = parser.parse_type_ref();
    if (doc.is_null() || !parser.at_eof()) return loud("does not parse as one type");
    if (auto r = mp_text_refusal_(doc.root(), doc.holder(), scope == 0, false); !r.empty()) return loud(r);
    bool in_target = scope && g_mp_target.valid && scope == g_mp_target.offset;
    if (auto m = logos::writ::TinyMapView(logos::writ::arena_offset_t(g_mp_target.offset), file); scope && g_mp_target.valid)
        for (uint8_t k = 0; k < 52 && !in_target; ++k)
            in_target = m.has_key(k) && mp_holds_node_(m.get(k), file, scope);
    const std::string owner = in_target ? mp_target_path_() : std::string();
    std::vector<std::string> tps, errs;
    if (!owner.empty())
        for (auto& [n, bs] : mp_params_(o, owner)) tps.push_back(n);
    lc::TypeRef t = g_mp_resolver->type_at(logos::writ::as_tinymap(doc.root(), doc.holder()), scope ? file : nullptr, tps,
                                           &g_mp_prog->lang_items, errs);
    for (auto& e : errs) loud(e);
    if (!errs.empty()) return 0;
    if (!t || t.kind() == lc::LogosType::Kind::Error) return loud("names no type");
    if (std::string d = mp_decl_path_(t); !d.empty() && t.type_args().empty() && !mp_decl_params_(o, d).empty())
        return mp_handle_(mp_decl_type_(o, d), d);
    return mp_handle_(t, lc::type_contains_typevar(t) ? owner : std::string());
}
// `scope_node` is a node of the hook's module (or 0); `path` is any type as written there.
extern "C" uint32_t logos_metaprog_type_named(const uint8_t* p, uint64_t len, uint32_t scope_node) {
    return mp_type_text_("type_named", std::string_view(reinterpret_cast<const char*>(p), len), scope_node);
}
extern "C" int32_t logos_metaprog_type_has_trait(uint32_t h, const uint8_t* p, uint64_t len) {
    const MpType* m = mp_get_("has_trait", h);
    auto* o = m ? mp_oracle_("has_trait") : nullptr;
    if (!o) return 0;
    std::string k = mp_trait_("has_trait", std::string_view(reinterpret_cast<const char*>(p), len));
    return !k.empty() && mp_has_trait_(o, *m, k) ? 1 : 0;
}
// `h: Trait<args..>`: every type argument given, none read as "any" (ADR 0059 has_trait_args).
extern "C" int32_t logos_metaprog_type_has_trait_args(uint32_t h, const uint8_t* p, uint64_t len,
                                                     const uint32_t* args, uint64_t n) {
    const MpType* m = mp_get_("has_trait_args", h);
    auto* o = m ? mp_oracle_("has_trait_args") : nullptr;
    if (!o) return 0;
    std::string_view path(reinterpret_cast<const char*>(p), len);
    size_t arity = 0;
    std::string k = mp_trait_("has_trait_args", path, &arity);
    if (k.empty()) return 0;
    if (n != arity) {
        logos_metaprog_error(std::format("has_trait_args: `{}` takes {} type argument(s), {} given", path, arity, n).c_str());
        return 0;
    }
    std::vector<lc::TypeRef> ts;
    for (uint64_t i = 0; i < n; ++i) {
        const MpType* a = mp_get_("has_trait_args", args[i]);
        if (!a) return 0;
        ts.push_back(a->t);
    }
    if (ts.empty()) return mp_has_trait_(o, *m, k) ? 1 : 0;
    return mp_has_trait_(o, *m, k, ts) ? 1 : 0;
}
// Integer answers of a handle (ops: TYPE_Q_* of stdlib metaprog/typeh.logos); a
// handle answer is a handle index.
extern "C" int64_t logos_metaprog_type_query(uint32_t op, uint32_t h, uint64_t i, uint64_t j) {
    using K = lc::LogosType::Kind;
    static constexpr const char* kName[] = {
        "kind", "size", "align", "is_signed", "is_integer", "is_float", "is_unsized", "tuple_len",
        "tuple_elem", "array_elem", "array_len", "ref_pointee", "ref_mut", "generic_head", "arg_count",
        "arg", "field_count", "field_type", "field_vis", "field_visible_from", "variant_count",
        "variant_disc", "variant_payload_count", "variant_payload", "param_index", "param_bound_count",
        "stable_id", "doc_uid", "doc_elem_count", "doc_elem", "doc_arg_count", "doc_arg", "doc_sized",
        "needs_path"};
    const char* q = op < std::size(kName) ? kName[op] : "type query";
    const MpType* m = mp_get_(q, h);
    if (!m) return 0;
    lc::TypeRef t = m->t;
    const K k = t.kind();
    auto loud = [&](std::string why) {
        logos_metaprog_error(std::format("{}: `{}` {}", q, lc::type_str(t, true), why).c_str());
        return int64_t(0);
    };
    auto nominal = k == K::Struct || k == K::ZonedStruct || k == K::Enum;
    auto is_unsized = [&](lc::TypeRef x) {
        auto* o = mp_oracle_(q);
        return o && o->is_unsized(*g_mp_prog, x);
    };
    auto fields = [&]() -> std::vector<lc::lir_view::LFieldView> {
        auto* o = mp_oracle_(q);
        if (!o) return {};
        if (k != K::Struct && k != K::ZonedStruct) { loud("is no struct"); return {}; }
        return o->struct_decl(mp_decl_path_(t)).fields();
    };
    auto variants = [&]() -> std::vector<lc::lir_view::EnumVariantView> {
        std::vector<lc::lir_view::EnumVariantView> out;
        auto* o = mp_oracle_(q);
        if (!o) return out;
        if (k != K::Enum) { loud("is no enum"); return out; }
        o->enum_decl(mp_decl_path_(t)).each_variant([&](lc::lir_view::EnumVariantView v) { out.push_back(v); });
        return out;
    };
    auto at = [&]<class V>(const std::vector<V>& v, uint64_t n) -> const V* {
        if (n < v.size()) return &v[n];
        if (!v.empty() || op == 17 || op == 18 || op == 19) loud(std::format("has no member {}", n));
        return nullptr;
    };
    switch (op) {
    case 0: return static_cast<int64_t>(k);
    case 1: case 2: {
        if (lc::type_contains_typevar(t)) return loud("depends on a type parameter: it has no layout");
        if (is_unsized(t)) return loud("is unsized: it has no static size");
        auto* o = mp_oracle_(q);
        auto l = o ? o->layout(*g_mp_prog, t) : std::nullopt;
        if (!l) return o ? loud("has no layout the compiler can compute") : 0;
        return static_cast<int64_t>(op == 1 ? l->first : l->second);
    }
    case 3: return lc::LogosType::is_signed_int_kind(k);
    case 4: return lc::LogosType::is_signed_int_kind(k) || lc::LogosType::is_unsigned_int_kind(k);
    case 5: return k == K::F32 || k == K::F64;
    case 6: return is_unsized(t);
    case 7: case 8: {
        if (k != K::Tuple) return loud("is no tuple");
        auto es = t.tuple_elems();
        if (op == 7) return static_cast<int64_t>(es.size());
        auto* e = at(es, i);
        return e ? mp_handle_(*e, m->owner) : 0;
    }
    case 9: case 10: {
        const bool slice = k == K::UnsizedSlice;   // `[T]` (not `str`): an element, no static length
        if (slice ? op == 10 : k != K::Array) return loud(slice ? "is a slice: it has no static length" : "is no array");
        if (op == 9) return mp_handle_(t.elem(), m->owner);
        if (!t.arr_size_var().empty()) return loud("has a length that depends on a parameter");
        return static_cast<int64_t>(t.arr_size());
    }
    case 11: case 12:
        if (k != K::Ref && k != K::MutRef && k != K::Ptr) return loud("is no reference or pointer");
        if (op == 12) return k == K::MutRef || (k == K::Ptr && t.mut_ptr());
        return mp_handle_(t.pointee(), m->owner);
    case 13: {
        auto* o = mp_oracle_(q);
        if (!o) return 0;
        if (!nominal || t.type_args().empty()) return loud("is no generic instance");
        std::string path = mp_decl_path_(t);
        return mp_handle_(mp_decl_type_(o, path), path);
    }
    case 14: case 15: {
        auto as = t.type_args();
        if (op == 14) return nominal ? static_cast<int64_t>(as.size()) : loud("is no struct or enum");
        auto* a = at(as, i);
        return a ? mp_handle_(*a, m->owner) : 0;
    }
    case 16: return static_cast<int64_t>(fields().size());
    case 17: case 18: case 19: {
        auto fs = fields();
        auto* f = at(fs, i);
        if (!f) return 0;
        if (op == 17) return mp_member_(g_mp_oracle.get(), *m, f->type(g_mp_prog->type_pool.impl()));
        std::string_view def_pkg = t.pkg_name();
        if (op == 18)
            return !f->vis_restricted() ? 0 : f->vis_scope().empty() ? 1 : f->vis_scope() == def_pkg ? 3 : 2;
        const lc::Visibility v{!f->vis_restricted(), std::string(f->vis_scope())};
        const std::string from = mp_hook_pkg_();
        auto& mods = g_mp_prog->pkg_module_ids;
        return lc::is_accessible_from(v, mods.get_str(def_pkg), from, mods.get_str(from));
    }
    case 20: return static_cast<int64_t>(variants().size());
    case 21: case 22: case 23: {
        auto vs = variants();
        auto* v = at(vs, i);
        if (!v) return 0;
        if (op == 21) return v->disc();
        auto ps = v->payload_types(g_mp_prog->type_pool.impl());
        if (op == 22) return static_cast<int64_t>(ps.size());
        auto* p = at(ps, j);
        return p ? mp_member_(g_mp_oracle.get(), *m, *p) : 0;
    }
    case 24: case 25: {
        if (k != K::TypeVar) return loud("is no type parameter");
        auto* o = mp_oracle_(q);
        if (!o) return 0;
        auto ps = mp_params_(o, m->owner);
        // A container named by path (container_decl_named, ADR 0060 R3): its record has the
        // parameters' names, not their bounds.
        if (ps.empty())
            if (auto ci = g_mp_ctr_ix.find(m->owner); ci != g_mp_ctr_ix.end()) {
                const auto& gn = g_mp_ctrs[ci->second - 1].gnames;
                auto gi = std::find(gn.begin(), gn.end(), t.type_var_name());
                if (gi == gn.end()) return loud(std::format("is no parameter of `{}`", m->owner));
                if (op == 25) return loud(std::format("bounds of a parameter of container `{}` named by path are not recorded", m->owner));
                return gi - gn.begin();
            }
        auto it = std::find_if(ps.begin(), ps.end(), [&](auto& p) { return p.first == t.type_var_name(); });
        if (it == ps.end()) return loud(std::format("is no parameter of `{}`", m->owner));
        return op == 24 ? it - ps.begin() : static_cast<int64_t>(it->second.size());
    }
    // ADR 0060 R2: the parts of t's document (type_doc), by the run-time document's rules.
    case 26:   // stable_id: the same uid (R8 folded its second producer, MonoTypeOracle::stable_id)
    case 27: return int64_t(i ? lc::type_doc_uid_hi(t) : lc::type_doc_uid(t));   // the TypeId uid, low half (i = 0) or high (R8)
    case 28: return int64_t(lc::type_doc_elems(t).size());
    case 29: { auto es = lc::type_doc_elems(t); return i < es.size() ? mp_handle_(es[i], m->owner) : loud(std::format("has no element {}", i)); }
    case 30: return int64_t(t.type_args().size());
    case 31: { auto as = t.type_args(); return i < as.size() ? mp_handle_(as[i], m->owner) : loud(std::format("has no argument {}", i)); }
    case 32: return lc::type_doc_sized(t, is_unsized);
    case 33: {
        // Does a struct or enum need its package path where node `i` of the hook's module stands?
        // Its bare name, resolved there as written code resolves it, names some other declaration or
        // none. At scope 0 (no file) every bare name does.
        if (!nominal) return 0;
        auto* file = mp_hook_file_();
        if (!g_mp_resolver || !file) return loud("is asked outside a metaprogram hook");
        if (i >= file->arena().head().used) return loud(std::format("{} is no node of the hook's module", i));
        if (i == 0) return 1;
        const std::string decl = mp_decl_path_(t);
        const std::string bare(metaprog_simple_name_(decl));
        lc::LogosParser parser(bare);
        logos::writ::Writ doc = parser.parse_type_ref();
        if (doc.is_null() || !parser.at_eof()) return 1;
        std::vector<std::string> errs;
        lc::TypeRef b = g_mp_resolver->type_at(logos::writ::as_tinymap(doc.root(), doc.holder()), file, {},
                                               &g_mp_prog->lang_items, errs);
        return !errs.empty() || !b || mp_decl_path_(b) != decl;
    }
    }
    logos_metaprog_error(std::format("type query: unknown op {}", op).c_str());
    return 0;
}
// Text answers of a handle (ops: TYPE_T_* of stdlib metaprog/typeh.logos).
extern "C" const uint8_t* logos_metaprog_type_text(uint32_t op, uint32_t h, uint64_t i, uint64_t j,
                                                   uint64_t* out_len) {
    using K = lc::LogosType::Kind;
    static constexpr const char* kName[] = {"spelling", "decl_path", "field_name", "field_vis_scope",
                                            "variant_name", "variant_field_name", "param_owner", "param_bound",
                                            "doc_name", "annotations", "schema"};
    const char* q = op < std::size(kName) ? kName[op] : "type text";
    const MpType* m = mp_get_(q, h);
    if (!m) return metaprog_answer_(nullptr, out_len);
    lc::TypeRef t = m->t;
    auto loud = [&](std::string why) {
        logos_metaprog_error(std::format("{}: `{}` {}", q, lc::type_str(t, true), why).c_str());
        return metaprog_answer_(nullptr, out_len);
    };
    switch (op) {
    case 0: return mp_text_(lc::type_str(t, true), out_len);
    case 1: return mp_text_(mp_decl_path_(t), out_len);
    case 8: return mp_text_(lc::type_doc_name(t), out_len);   // a type document's name (ADR 0060 D1)
    case 9: {   // a struct's annotations, its type document's key 9, as a Writ image; empty when it has none (R6 S3)
        auto* o = mp_oracle_(q);
        if (!o) return metaprog_answer_(nullptr, out_len);
        if (t.kind() != K::Struct && t.kind() != K::ZonedStruct) return loud("is no struct");
        auto doc = logos::writ::make_doc_single_chunk().get();
        const logos::writ::AnyVal root = lc::type_doc_annotations(doc, o->struct_decl(mp_decl_path_(t)));
        if (root.is_null()) return mp_text_(std::string(), out_len);
        logos::writ::WritAccess::set_root_offset(doc, root);
        auto packed = compactify(doc).get();
        auto& ar = logos::writ::WritAccess::arena(packed);
        return mp_text_(std::string(reinterpret_cast<const char*>(ar.head().data()), ar.total_used()), out_len);
    }
    case 10: {   // a schema's type document key 11 at this instance, as a Writ image; empty for no schema (ADR 0065 W6)
        auto* o = mp_oracle_(q);
        if (!o) return metaprog_answer_(nullptr, out_len);
        if (t.kind() != K::Struct) return mp_text_(std::string(), out_len);
        const std::string path = mp_decl_path_(t);
        auto sd = o->struct_decl(path);
        if (!sd || !sd.is_schema()) return mp_text_(std::string(), out_len);
        auto ps = mp_decl_params_(o, path);
        auto as = t.type_args();
        std::vector<std::pair<std::string, lc::TypeRef>> s;
        for (size_t k = 0; k < ps.size() && k < as.size(); ++k) s.emplace_back(ps[k], as[k]);
        const auto* pool = g_mp_prog->type_pool.impl();
        auto doc = logos::writ::make_doc_single_chunk().get();
        const logos::writ::AnyVal root = lc::type_doc_schema(
            doc, sd, lc::schema_instance_code_of(t, sd.schema_code(), sd.pkg()),
            [&](lc::lir_view::SchemaFieldView f) {
                lc::TypeRef ft = f.type(pool);
                return s.empty() ? ft : o->subst(*g_mp_prog, ft, s);
            });
        logos::writ::WritAccess::set_root_offset(doc, root);
        auto packed = compactify(doc).get();
        auto& ar = logos::writ::WritAccess::arena(packed);
        return mp_text_(std::string(reinterpret_cast<const char*>(ar.head().data()), ar.total_used()), out_len);
    }
    case 2: case 3: {
        auto* o = mp_oracle_(q);
        if (!o) return metaprog_answer_(nullptr, out_len);
        if (t.kind() != K::Struct && t.kind() != K::ZonedStruct) return loud("is no struct");
        auto fs = o->struct_decl(mp_decl_path_(t)).fields();
        if (i >= fs.size()) return loud(std::format("has no field {}", i));
        return mp_text_(std::string(op == 2 ? fs[i].name() : fs[i].vis_scope()), out_len);
    }
    case 4: case 5: {
        auto* o = mp_oracle_(q);
        if (!o) return metaprog_answer_(nullptr, out_len);
        if (t.kind() != K::Enum) return loud("is no enum");
        std::vector<lc::lir_view::EnumVariantView> vs;
        o->enum_decl(mp_decl_path_(t)).each_variant([&](lc::lir_view::EnumVariantView v) { vs.push_back(v); });
        if (i >= vs.size()) return loud(std::format("has no variant {}", i));
        if (op == 4) return mp_text_(std::string(vs[i].name()), out_len);
        auto ns = vs[i].field_names();
        auto np = vs[i].payload_types(g_mp_prog->type_pool.impl()).size();
        if (j >= np) return loud(std::format("variant `{}` has no payload {}", vs[i].name(), j));
        return mp_text_(ns.empty() ? std::to_string(j) : std::string(ns[j]), out_len);
    }
    case 6: case 7: {
        if (t.kind() != K::TypeVar) return loud("is no type parameter");
        if (op == 6) return mp_text_(m->owner, out_len);
        auto* o = mp_oracle_(q);
        if (!o) return metaprog_answer_(nullptr, out_len);
        std::vector<std::string> bs;
        for (auto& [n, b] : mp_params_(o, m->owner)) if (n == t.type_var_name()) bs = b;
        if (i >= bs.size()) return loud(std::format("has no bound {}", i));
        return mp_text_(bs[i], out_len);
    }
    }
    logos_metaprog_error(std::format("type text: unknown op {}", op).c_str());
    return metaprog_answer_(nullptr, out_len);
}
// The node a hook's type text resolves at: the hook target (its type parameters in scope, the module's
// imports), else the hook module's root; 0 outside a hook. ADR 0059 D2 (stdlib metaprog target_scope).
extern "C" uint32_t logos_metaprog_target_scope() {
    uint32_t at = g_mp_target.valid ? g_mp_target.offset : 0;
    if (auto* f = mp_hook_file_(); !at && f && (*g_asts)[g_user_root_idx].root().is_ref())
        at = uint32_t((*g_asts)[g_user_root_idx].root().resolve() - f->base());
    return at;
}

static std::vector<std::unique_ptr<std::string>> g_gensym_buf;
static uint64_t                                  g_gensym_counter = 0;
extern "C" const uint8_t* logos_metaprog_gensym(const uint8_t* pref,
                                                uint64_t pref_len,
                                                uint64_t* out_len) {
    auto s = std::make_unique<std::string>();
    s->reserve(pref_len + 16);
    if (pref && pref_len > 0)
        s->append(reinterpret_cast<const char*>(pref), pref_len);
    s->append("__hyg_");
    s->append(std::to_string(g_gensym_counter++));
    *out_len = s->size();
    const uint8_t* p = reinterpret_cast<const uint8_t*>(s->data());
    g_gensym_buf.emplace_back(std::move(s));
    return p;
}

// writ metacall freeze: the Writ-returning thunk passes the Rc<Writ>'s
// root as a VALUE-FORM WAny word; deep-copy the reachable tree into a compact
// single-segment blob and return a malloc'd [u64 size][bytes] buffer (ptr past
// the prefix — the same wire shape as WritStatic; driver reads *(ptr-8)).
extern "C" const uint8_t* logos_metacall_freeze2(uint64_t root_word) {
    using logos::writ::AnyVal;
    // The Logos side passes the VALUE-form word (Pod tagged / ABSOLUTE pointer).
    // C++ AnyVal is the AT-REST form (self-relative Ref) — from_raw(absolute)
    // would resolve relative to the stack slot. Re-anchor Refs via set_ref.
    AnyVal root;
    if (root_word & 1) {
        root = AnyVal::from_raw(static_cast<int64_t>(root_word));   // Pod: verbatim
    } else if (root_word != 0) {
        root.set_ref(reinterpret_cast<const void*>(root_word));     // Ref: re-anchor
    }
    auto packed_r = logos::writ::compactify_root(root);
    if (!packed_r) return nullptr;
    auto& arena = packed_r->arena();
    const uint8_t* data = arena.head().data();
    uint64_t size = arena.total_used();
    auto* buf = static_cast<uint8_t*>(std::malloc(8 + size));
    if (!buf) return nullptr;
    std::memcpy(buf, &size, 8);
    std::memcpy(buf + 8, data, size);
    return buf + 8;
}

// A2 metacall of a pointer-free aggregate: the thunk passes the value's address and
// size; copy the bytes into a malloc'd [u64 size][bytes] buffer (ptr past the prefix,
// the WritStatic wire shape) before the value goes out of scope.
extern "C" const uint8_t* logos_metacall_bytes(const uint8_t* p, uint64_t n) {
    auto* buf = static_cast<uint8_t*>(std::malloc(8 + n));
    if (!buf) return nullptr;
    std::memcpy(buf, &n, 8);
    if (n) std::memcpy(buf + 8, p, n);
    return buf + 8;
}

// A2 relocation (sema frozen_ptr_words_, its `plan`): the value's bytes, then each pointee its
// references reach and each fn pointer's symbol ([u64 len][name][u64 k][k type-argument UIDs of
// 32 bytes]: a generic instance as its template's symbol and arguments), and for a `&dyn` the
// pointee (the vtable's size, walked by its type document's uid) and a list [n][size][uid lo][uid hi]
// [walked][n symbol offsets] of its first method slots' symbols, appended word-aligned; the
// word in the copy is rewritten to the appended copy's offset (UINT64_MAX: a fn pointer to code
// no fn of the metacall program is). The run reads the live value while the JIT still holds it.
// ── Compile-time code that traps ───────────────────────────────────────────
// A metaprogram or a const's compile-time run (metacall) that panics, fails a bounds check, overflows
// its stack, … traps; armed, the trap returns to the site loop (siglongjmp to `jb`), which reports an
// error of that evaluation (rustc E0080) instead of the compiler dying of the signal. Handlers run on
// their own stack (a stack overflow has none left).
struct CtTrap {
    sigjmp_buf jb;
    static inline CtTrap* armed = nullptr;
    static inline volatile sig_atomic_t sig = 0;
    static constexpr int kSigs[] = {SIGILL, SIGTRAP, SIGSEGV, SIGBUS, SIGFPE, SIGABRT};
    struct sigaction old[std::size(kSigs)];
    CtTrap* prev = nullptr;
    static void on_signal(int s) {
        if (CtTrap* t = armed) { sig = s; armed = t->prev; siglongjmp(t->jb, 1); }
        ::signal(s, SIG_DFL);
        ::raise(s);
    }
    // After sigsetjmp(jb, 1) returned 0.
    void arm() {
        static std::vector<char> alt(1 << 16);
        static bool alt_set = [] {
            stack_t ss{};
            ss.ss_sp = alt.data();
            ss.ss_size = alt.size();
            return ::sigaltstack(&ss, nullptr) == 0;
        }();
        (void)alt_set;
        struct sigaction sa{};
        sa.sa_handler = &CtTrap::on_signal;
        sa.sa_flags = SA_ONSTACK | SA_NODEFER;
        sigemptyset(&sa.sa_mask);
        for (size_t i = 0; i < std::size(kSigs); ++i) ::sigaction(kSigs[i], &sa, &old[i]);
        prev = armed;
        armed = this;
    }
    void disarm() {
        if (armed != this) return;
        armed = prev;
        for (size_t i = 0; i < std::size(kSigs); ++i) ::sigaction(kSigs[i], &old[i], nullptr);
    }
    ~CtTrap() { disarm(); }
    static const char* what(int s) {
        switch (s) {
        case SIGILL: case SIGTRAP: return "a panic or a failed check (an index out of bounds, an arithmetic overflow, "
                                          "an `unwrap` of `None`, …)";
        case SIGSEGV: case SIGBUS: return "an invalid memory access or a stack overflow";
        case SIGFPE: return "a division by zero";
        case SIGABRT: return "a panic (abort)";
        default: return "a signal";
        }
    }
};

// `file:line` of the node at `off` in `asts[idx]` (its SRC_LINE), for a compile-time site's diagnostics.
template <class Asts>
static std::string ct_site_where(const Asts& asts, const std::vector<std::string>& filenames, size_t idx, uint64_t off) {
    int line = 0;
    if (idx < asts.size()) {
        auto tom = logos::writ::TinyMapView(logos::writ::arena_offset_t(off), asts[idx].holder());
        auto av = tom.get(logos::compiler::ast::SRC_LINE.code);
        if (!av.is_null() && av.is_value()) line = static_cast<int>(av.as_value<uint32_t>());
    }
    return std::format("{}:{}", idx < filenames.size() ? filenames[idx] : std::string("<unknown>"), line);
}

static std::unordered_map<uint64_t, std::string> g_mc_fn_names;   // address -> symbol, this JIT's
namespace {
struct McReloc {
    std::string out;
    const char* pc;
    const char* end;
    // The open `r` / `s` blocks, outermost first: each body and its unit (pointee size / stride). `R` / `S`
    // re-enter block K over a new frame with the stack as it was when K was written (cut to K + 1).
    struct Blk { const char* body; uint64_t unit; };
    std::vector<Blk> blocks;
    void reenter(uint64_t k, const uint8_t* p, uint64_t at) {
        if (k >= blocks.size()) return;
        const char* resume = pc;
        std::vector<Blk> outer(blocks.begin() + k + 1, blocks.end());
        blocks.resize(k + 1);
        pc = blocks[k].body;
        run(p, at);
        blocks.insert(blocks.end(), outer.begin(), outer.end());
        pc = resume;
    }
    void ws() { while (pc < end && *pc == ' ') ++pc; }
    uint64_t num() { ws(); uint64_t v = 0; while (pc < end && *pc >= '0' && *pc <= '9') v = v * 10 + uint64_t(*pc++ - '0'); return v; }
    void open() { ws(); if (pc < end && *pc == '{') ++pc; }
    void skip() {   // past the block just opened
        for (int d = 1; pc < end && d; ++pc) d += *pc == '{' ? 1 : *pc == '}' ? -1 : 0;
    }
    static uint64_t rd(const uint8_t* p, uint64_t n) { uint64_t v = 0; std::memcpy(&v, p, n); return v; }
    void wr(uint64_t at, uint64_t v) { std::memcpy(out.data() + at, &v, 8); }
    uint64_t append(const void* p, uint64_t n) {
        out.resize((out.size() + 7) & ~uint64_t(7), '\0');
        const uint64_t at = out.size();
        if (n) out.append(static_cast<const char*>(p), n);
        out.resize((out.size() + 7) & ~uint64_t(7), '\0');
        return at;
    }
    // The symbol of the fn at `addr`, appended ([len][name][k][k type-argument UIDs]; a generic
    // instance as its template and arguments, a closure of one as `<closure> <template>` and the
    // instance's arguments); UINT64_MAX when no fn of the metacall program is there.
    uint64_t fn_chunk(uint64_t addr) {
        auto it = g_mc_fn_names.find(addr);
        if (it == g_mc_fn_names.end()) return UINT64_MAX;
        const auto* org = g_mp_oracle && g_mp_prog ? g_mp_oracle->fn_instance_origin(it->second) : nullptr;
        std::string name = org ? org->first : it->second;
        // A closure cloned into a generic instance: `<closure symbol> <owner's template>`, the owner's arguments.
        // A method instance has no origin: `<closure symbol> <owner>`, no arguments.
        if (const std::string* own = !org && g_mp_oracle && g_mp_prog ? g_mp_oracle->closure_instance_owner(it->second) : nullptr)
            name = it->second + " " + ((org = g_mp_oracle->fn_instance_origin(*own)) ? org->first : *own);
        const uint64_t len = name.size(), k = org ? org->second.size() : 0;
        const uint64_t at = append(&len, 8);
        append(name.data(), len);
        append(&k, 8);
        for (uint64_t i = 0; i < k; ++i) {
            const auto uid = g_mp_prog->type_pool.uid_of(org->second[i]);
            append(uid.bytes, sizeof(uid.bytes));
        }
        return at;
    }
    // The block at pc over the live frame `src`, whose copy is at `dst`; returns past its `}`.
    void run(const uint8_t* src, uint64_t dst) {
        for (;;) {
            ws();
            if (pc >= end) return;
            const char c = *pc++;
            if (c == '}') return;
            const uint64_t off = num();
            switch (c) {
            case 'r': {
                const uint64_t size = num();
                open();
                const auto* p = reinterpret_cast<const uint8_t*>(rd(src + off, 8));
                const uint64_t at = append(p, size);
                wr(dst + off, at);
                blocks.push_back({pc, size});
                run(p, at);
                blocks.pop_back();
                break;
            }
            case 's': {
                const uint64_t stride = num();
                open();
                const auto* p = reinterpret_cast<const uint8_t*>(rd(src + off, 8));
                const uint64_t len = rd(src + off + 8, 8);
                const uint64_t at = append(p, len * stride);
                wr(dst + off, at);
                const char* body = pc;
                blocks.push_back({body, stride});
                if (!len) skip();
                for (uint64_t i = 0; i < len; ++i) { pc = body; run(p + i * stride, at + i * stride); }
                blocks.pop_back();
                break;
            }
            case 'R': case 'S': {   // back to the K-th open block (a recursive type)
                const uint64_t k = num();
                if (k >= blocks.size()) return;
                const uint64_t unit = blocks[k].unit;
                const auto* p = reinterpret_cast<const uint8_t*>(rd(src + off, 8));
                const uint64_t len = c == 'R' ? 1 : rd(src + off + 8, 8);
                const uint64_t at = append(p, len * unit);
                wr(dst + off, at);
                for (uint64_t i = 0; i < len; ++i) reenter(k, p + i * unit, at + i * unit);
                break;
            }
            case 'f':
                wr(dst + off, fn_chunk(rd(src + off, 8)));
                break;
            case 'd': {   // `&dyn Tr`: [data, vtable]; the vtable's address point is [drop, size, align, methods…]
                const uint64_t n = num();
                const auto* data = reinterpret_cast<const uint8_t*>(rd(src + off, 8));
                const auto* vt = reinterpret_cast<const uint64_t*>(rd(src + off + 8, 8));
                if (!vt || vt[2] > 8) { wr(dst + off, UINT64_MAX); open(); skip(); break; }   // over-aligned: no word-aligned copy
                const uint64_t size = vt[1];
                const uint64_t dat = append(data, size);
                wr(dst + off, dat);
                // Slot -1: the type document (ADR 0060 R7; null under `-C rtti=off`), its uid keys 1 and 10.
                const auto* doc = reinterpret_cast<const logos::writ::TinyObjectMap*>(vt[-1]);
                auto key = [&](uint8_t k) {
                    return doc ? logos::writ::Object(doc->get(k), nullptr).as_u64().value_or(0) : uint64_t(0);
                };
                const uint64_t lo = key(1), hi = key(10);
                uint64_t walked = 0;
                open();
                for (;;) {   // the walk of the pointee's type, chosen by its uid
                    ws();
                    if (pc >= end) break;
                    if (*pc == '}') { ++pc; break; }
                    const uint64_t u = num(), v = num();
                    open();
                    if (!walked && doc && u == lo && v == hi) { run(data, dat); walked = 1; }
                    else skip();
                }
                std::vector<uint64_t> list(5 + n, 0);
                list[0] = n;
                list[1] = size;
                list[2] = lo;
                list[3] = hi;
                list[4] = walked;
                const uint64_t at = append(list.data(), 8 * list.size());
                for (uint64_t i = 0; i < n; ++i) wr(at + 40 + 8 * i, fn_chunk(vt[3 + i]));
                wr(dst + off + 8, at);
                break;
            }
            case 't': case 'n': case 'z': case 'l': case 'h': {
                bool on;
                if (c == 't') { const uint64_t w = num(), v = num(); on = rd(src + off, w) == v; }
                else {
                    const uint64_t v = rd(src + off, 8);
                    on = c == 'n' ? v != 0 : c == 'z' ? v == 0 : c == 'l' ? !(v & 1) : (v & 1);
                }
                open();
                if (on) run(src, dst); else skip();
                break;
            }
            default: return;
            }
        }
    }
};
}  // namespace
extern "C" const uint8_t* logos_metacall_bytes_reloc(const uint8_t* p, uint64_t n, const uint8_t* plan, uint64_t plan_n) {
    McReloc r{{}, reinterpret_cast<const char*>(plan), reinterpret_cast<const char*>(plan) + plan_n};
    r.append(p, n);
    r.run(p, 0);
    auto* buf = static_cast<uint8_t*>(std::malloc(8 + r.out.size()));
    if (!buf) return nullptr;
    const uint64_t sz = r.out.size();
    std::memcpy(buf, &sz, 8);
    if (sz) std::memcpy(buf + 8, r.out.data(), sz);
    return buf + 8;
}

// Slice 5c+8 of metaprog-quote: substitution + repetition shim for
// `quote_expr!`. lower_quote_expr packs a wrapper Writ doc whose
// root TOM has VALUE=expr_offset and ITEMS=placeholder-offsets array.
// Each placeholder is a VAR_REF TOM with NAME_VAR holding an int idx
// into the caller-supplied IdentSpan array. Spans are { ptr, count };
// scalar Ident has count=1, cursor [Ident; M] has count=M.
//
// Steps:
//   1. from_bytes_copy the template;
//   2. recursive copy of the root expr into a builder doc, applying:
//      - VAR_REF with NAME_VAR(int idx): substitute NAME (using
//        idents[idx].ptr[0] for scalars; idents[idx].ptr[i] for the
//        i-th iteration when inside a REPEAT_GROUP);
//      - REPEAT_GROUP with OP=2 (`&&*`): expand body N times (N = the
//        cursor count for any cursor `#x` inside body, all cursors
//        share count) and combine via left-leaning BinOp("&&");
//   3. set_root_offset to the rebuilt expr;
//   4. clone (compacts);
//   5. malloc'd WritStatic-shaped buffer: [u64 size][bytes], return
//      ptr+8 to match ExprBlob ABI.
extern "C" const uint8_t* logos_quote_expr_subst(
        const uint8_t* tpl, uint64_t tpl_size,
        const void* idents_ptr, uint64_t idents_count) {
    namespace la = logos::compiler::ast;
    using logos::writ::AnyVal;
    using logos::writ::ArenaString;
    using logos::writ::WritAccess;
    using logos::writ::ObjectArray;
    using logos::writ::TinyObjectMap;
    using logos::writ::TinyMapView;
    using logos::writ::ArrayView;
    using logos::writ::MapView;
    using logos::writ::as_tinymap;
    using logos::writ::as_array;
    using logos::writ::arena_offset_t;
    using logos::writ::clone;
    using logos::writ::make_doc;

    if (!tpl || tpl_size == 0) return nullptr;

    struct IdentPod { const uint8_t* ptr; uint64_t len; };
    // SpanView reads from the Logos IdentSpan { ptr: *const Ident,
    // count: u64, kind: u64 }. Inside, `ptr` points at an inline
    // IdentPod array (1 slot for scalar, M slots for cursor). We step
    // sizeof(IdentPod) per element.
    struct SpanView {
        const IdentPod* slots;         // inline array of IdentPods
        uint64_t count;
        uint64_t kind;                 // 0=ident, 1=expr_blob, 2=Vec<ExprBlob>, 3=value, 4=Vec<TypeH>, 5=Ident cursor
        const IdentPod* at(uint64_t i) const { return &slots[i]; }
    };
    // `[IdentSpan; N]` lays out inline as `[N x %IdentSpan]`.
    struct SpanRaw { const void* ptr; uint64_t count; uint64_t kind; };
    const auto* span_arr = reinterpret_cast<const SpanRaw*>(idents_ptr);
    auto get_span = [&](uint64_t i) -> SpanView {
        const SpanRaw* sr = &span_arr[i];
        return SpanView{
            reinterpret_cast<const IdentPod*>(sr->ptr),
            sr->count,
            sr->kind,
        };
    };

    auto src_e = logos::writ::from_bytes_copy(tpl, tpl_size);
    if (!src_e) {
        std::fprintf(stderr,
            "logos_quote_expr_subst: from_bytes_copy failed\n");
        return nullptr;
    }
    auto src_doc = std::move(src_e).get();
    const uint8_t* src_base = WritAccess::base(src_doc);

    auto wrapper_off = WritAccess::root_offset(src_doc);
    auto wrapper = logos::writ::TinyMapView(arena_offset_t(wrapper_off.value()), src_doc.holder());
    if (!wrapper.has_key(la::VALUE.code)) {
        std::fprintf(stderr,
            "logos_quote_expr_subst: malformed wrapper TOM\n");
        return nullptr;
    }
    AnyVal expr_av = wrapper.get(la::VALUE.code);
    if (!expr_av.is_pointer()) {
        std::fprintf(stderr,
            "logos_quote_expr_subst: wrapper VALUE not pointer\n");
        return nullptr;
    }
    const uint8_t out_frag = wrapper.get(la::OP.code).is_value()
        ? uint8_t(wrapper.get(la::OP.code).as_value<int32_t>()) : 0;   // lower_quote_expr's fragment kind
    uint32_t src_root_off =
        static_cast<uint32_t>(expr_av.to_offset(src_base).value());

    // DST is GrowableSingleChunk (one segment): the substitution below addresses it
    // by base(doc)+off; a MultiChunk doc would scatter that across chunks once the
    // expansion outgrows the first chunk. Pre-size past any realloc (lazy-zero → cheap).
    auto dst_e = make_doc(std::max<size_t>(tpl_size + 256, size_t(8) * 1024 * 1024),
                          logos::writ::ArenaMode::GrowableSingleChunk);
    if (!dst_e) return nullptr;
    auto dst_doc = std::move(dst_e).get();

    // Cursor index when inside a REPEAT_GROUP iteration (-1 outside).
    int64_t cursor_i = -1;

    auto str_for_ident = [&](const IdentPod* idp) -> uint32_t {
        if (!idp || !idp->ptr || idp->len == 0) return 0;
        auto str_e = dst_doc.make_string(
            std::string_view(reinterpret_cast<const char*>(idp->ptr),
                             idp->len));
        if (!str_e) return 0;
        return static_cast<uint32_t>(
            str_e->offset().value());
    };

    // Forward decl.
    std::function<uint32_t(uint32_t)> copy_expr;
    // Forward decl: copy a src ObjectArray into a fresh dst ObjectArray,
    // expanding REPEAT_GROUP elements with sep=0 (`*`) or sep=1 (`,*`)
    // into N substituted siblings spliced inline.
    std::function<uint32_t(uint32_t)> copy_array;

    // Generic cursor-count discovery: walk a body tree (TOM/ObjectArray/string)
    // looking for any NAME_VAR(int idx) placeholder bound to a cursor span
    // (count > 1 OR kind != 1 ExprBlob). Recurses through every TOM-typed key
    // and every ObjectArray element. Stops at the first cursor it finds.
    // Used by REPEAT_GROUP body to determine N before expansion.
    std::function<uint64_t(uint32_t)> find_cursor_count;
    find_cursor_count = [&](uint32_t off) -> uint64_t {
        auto tag0 = logos::writ::TypeTag::read_before(src_base + off);
        uint64_t tc0 = tag0.type_code();
        if (tc0 == 100) {
            auto arr = logos::writ::ArrayView(arena_offset_t(off), src_doc.holder());
            uint64_t n = arr.size();
            for (uint64_t i = 0; i < n; ++i) {
                AnyVal el = arr.get(i);
                if (el.is_null() || !el.is_pointer()) continue;
                uint64_t r = find_cursor_count(
                    static_cast<uint32_t>(el.to_offset(src_base).value()));
                if (r != static_cast<uint64_t>(-1)) return r;
            }
            return static_cast<uint64_t>(-1);
        }
        if (tc0 == 130) return static_cast<uint64_t>(-1);
        // Treat as TOM. Check for NAME_VAR(int idx) on this node.
        auto tt = logos::writ::TinyMapView(arena_offset_t(off), src_doc.holder());
        if (la::has_name_var(tt)) {
            AnyVal iv = tt.get(la::NAME_VAR.code);
            if (!iv.is_null() && !iv.is_pointer()) {
                int32_t idx = iv.as_value<int32_t>();
                if (idx >= 0
                    && static_cast<uint64_t>(idx) < idents_count) {
                    auto sp = get_span(idx);
                    // kind=1 (scalar ExprBlob) — never a cursor.
                    // kind=2 (Vec<ExprBlob>) — a cursor BY KIND: count 1 and
                    //   even 0 are legitimate fold lengths (the -1 sentinel
                    //   below distinguishes "no cursor found").
                    // kind=5 (an Ident cursor, [Ident; N] or Vec<Ident>) — by
                    //   kind too: a 0/1-length one is an optional (gaps d/e).
                    //   kind=0 is a scalar Ident.
                    if (sp.kind == 2 || sp.kind == 4 || sp.kind == 5) return sp.count;
                }
            }
        }
        // Recurse into every TOM-typed pointer key and every array key.
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k) {
            if (!tt.has_key(k)) continue;
            AnyVal av = tt.get(k);
            if (av.is_null() || !av.is_pointer()) continue;
            uint32_t coff = static_cast<uint32_t>(av.to_offset(src_base).value());
            uint64_t r = find_cursor_count(coff);
            if (r != static_cast<uint64_t>(-1)) return r;
        }
        return static_cast<uint64_t>(-1);
    };

    // Every cursor count in a `#(...)*` body (find_cursor_count's walk, not
    // stopping at the first): they must agree, as macro_rules' "meta-variable
    // `a` repeats 2 times, but `b` repeats 3 times". A run-time length (a
    // Vec cursor) is only known here; fixed arrays are refused by sema.
    // A one-element Vec packs as a scalar ident (count 1) and is not seen.
    std::function<void(uint32_t, std::vector<uint64_t>&)> all_cursor_counts;
    all_cursor_counts = [&](uint32_t off, std::vector<uint64_t>& out) {
        uint64_t tc0 = logos::writ::TypeTag::read_before(src_base + off).type_code();
        if (tc0 == 130) return;
        if (tc0 == 100) {
            auto arr = logos::writ::ArrayView(arena_offset_t(off), src_doc.holder());
            for (uint64_t i = 0; i < arr.size(); ++i)
                if (AnyVal el = arr.get(i); !el.is_null() && el.is_pointer())
                    all_cursor_counts(static_cast<uint32_t>(el.to_offset(src_base).value()), out);
            return;
        }
        auto tt = logos::writ::TinyMapView(arena_offset_t(off), src_doc.holder());
        if (AnyVal iv = tt.get(la::NAME_VAR.code); la::has_name_var(tt) && !iv.is_null() && !iv.is_pointer()) {
            int32_t idx = iv.as_value<int32_t>();
            if (idx >= 0 && static_cast<uint64_t>(idx) < idents_count) {
                auto sp = get_span(idx);
                if (sp.kind == 2 || sp.kind == 4 || sp.kind == 5) out.push_back(sp.count);
            }
        }
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k) {
            if (!tt.has_key(k)) continue;
            AnyVal av = tt.get(k);
            if (av.is_null() || !av.is_pointer()) continue;
            all_cursor_counts(static_cast<uint32_t>(av.to_offset(src_base).value()), out);
        }
    };

    // Step 5c Option B: deep-copy any Writ node tree (TOM + ObjectArray
    // + ArenaString) from an arbitrary source base into dst_doc, with no
    // antiquot substitution. Used to splice the body of a captured
    // ExprBlob into the outer template at a `#name` placeholder.
    std::function<uint32_t(logos::writ::MemHolder*, uint32_t)> copy_node_raw;
    copy_node_raw = [&](logos::writ::MemHolder* sh, uint32_t off) -> uint32_t {
        const uint8_t* sb = sh->base();
        auto tag = logos::writ::TypeTag::read_before(sb + off);
        uint64_t tc = tag.type_code();
        if (tc == 130) {
            auto se = dst_doc.make_string(
                logos::writ::StringView(arena_offset_t(off), sh).view());
            if (!se) return 0;
            return static_cast<uint32_t>(
                se->offset().value());
        }
        if (tc == 100) {
            auto arr = logos::writ::ArrayView(arena_offset_t(off), sh);
            uint64_t n = arr.size();
            auto dst_e = dst_doc.make_array( std::max<uint64_t>(4, n));
            if (!dst_e) return 0;
            uint32_t dst_off = static_cast<uint32_t>(
                dst_e->offset().value());
            auto dst_arr = [&]() {
                return logos::writ::ArrayView(arena_offset_t(dst_off), dst_doc.holder());
            };
            for (uint64_t i = 0; i < n; ++i) {
                AnyVal el = arr.get(i);
                if (!el.is_pointer()) {
                    (void)dst_arr().push_back(el);
                    continue;
                }
                uint32_t no = copy_node_raw(sh,
                    static_cast<uint32_t>(el.to_offset(sb).value()));
                if (no == 0) return 0;
                (void)dst_arr().push_back(
                    AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(no)));
            }
            return dst_off;
        }
        // TOM (tag 98 or untagged AST node).
        auto tom = logos::writ::TinyMapView(arena_offset_t(off), sh);
        uint8_t cap = static_cast<uint8_t>(tom.capacity());
        if (cap < 4) cap = 4;
        auto dst_e = dst_doc.make_tiny_map_view( cap);
        if (!dst_e) return 0;
        uint32_t dst_off = static_cast<uint32_t>(
            dst_e->offset().value());
        auto dst_tom = [&]() {
            return logos::writ::TinyMapView(arena_offset_t(dst_off), dst_doc.holder());
        };
        if (tom.schema_type_code() != 0) {
            dst_tom().set_schema_type_code(tom.schema_type_code());
        }
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k) {
            if (!tom.has_key(k)) continue;
            AnyVal av = tom.get(k);
            if (av.is_null() || !av.is_pointer()) {
                (void)dst_tom().put(k, av);
                continue;
            }
            uint32_t no = copy_node_raw(sh,
                static_cast<uint32_t>(av.to_offset(sb).value()));
            if (no == 0) return 0;
            (void)dst_tom().put(k,
                AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(no)));
        }
        return dst_off;
    };

    // Inner ExprBlob docs deserialised at splice time must outlive the
    // copy_node_raw recursion (their bytes back the src_base pointer).
    std::vector<logos::writ::Writ> inner_blob_docs;

    // Expand REPEAT_GROUP body into a left-leaning BinOp tree of `op`
    // ("&&" for `&&*`, "||" for `||*`, gap c).
    // For N==0 returns 0 (caller treats as null). For N==1 returns the
    // single substituted body. For N>=2 builds (((b0 op b1) op b2)...).
    auto expand_andand = [&](uint32_t body_off, uint64_t n, std::string_view op) -> uint32_t {
        if (n == 0) return 0;
        cursor_i = 0;
        uint32_t acc = copy_expr(body_off);
        for (uint64_t i = 1; i < n; ++i) {
            cursor_i = static_cast<int64_t>(i);
            uint32_t rhs = copy_expr(body_off);
            // Build BinOp { CODE: BINOP, OP: "&&", LHS: acc, RHS: rhs }.
            auto bin_e = dst_doc.make_tiny_map_view( 4);
            if (!bin_e) return 0;
            uint32_t bin_off = static_cast<uint32_t>(
                bin_e->offset().value());
            auto bin = [&]() {
                return logos::writ::TinyMapView(arena_offset_t(bin_off), dst_doc.holder());
            };
            (void)bin().put(la::CODE.code,
                AnyVal::from_value<int32_t>(la::BINOP.code));
            auto op_e = dst_doc.make_string(op);
            if (!op_e) return 0;
            uint32_t op_off = static_cast<uint32_t>(
                op_e->offset().value());
            (void)bin().put(la::OP.code,
                AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(op_off)));
            (void)bin().put(la::LHS.code,
                AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(acc)));
            (void)bin().put(la::RHS.code,
                AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(rhs)));
            bin().set_schema_type_code(
                logos::writ::schema::ast(la::BINOP.code));
            acc = bin_off;
        }
        cursor_i = -1;
        return acc;
    };

    // Recursive copy: src_off (in src_doc) → fresh dst offset (in dst_doc),
    // applying placeholder substitution and REPEAT_GROUP expansion.
    copy_expr = [&](uint32_t src_off) -> uint32_t {
        auto src_tom = logos::writ::TinyMapView(arena_offset_t(src_off), src_doc.holder());
        std::string tuple_idx;   // `x.#i` with an unsigned integer: the index's text (gap b)
        bool writ_str_set = false;   // an Ident at a Writ value became its string (gaps d/e)
        int32_t cd = 0;
        if (src_tom.has_key(la::CODE.code)) {
            AnyVal cav = src_tom.get(la::CODE.code);
            if (!cav.is_null() && !cav.is_pointer())
                cd = cav.as_value<int32_t>();
        }

        // REPEAT_GROUP: expand here. Caller is the expr edge in parent.
        if (cd == la::REPEAT_GROUP.code) {
            int32_t sep = 0;
            if (src_tom.has_key(la::OP.code)) {
                AnyVal sav = src_tom.get(la::OP.code);
                if (!sav.is_null() && !sav.is_pointer())
                    sep = sav.as_value<int32_t>();
            }
            if (sep != 2 && sep != 3) {
                std::fprintf(stderr,
                    "logos_quote_expr_subst: REPEAT_GROUP sep %d not implemented\n",
                    sep);
                return 0;
            }
            AnyVal bav = src_tom.get(la::VALUE.code);
            if (!bav.is_pointer()) return 0;
            uint32_t body_off =
                static_cast<uint32_t>(bav.to_offset(src_base).value());
            uint64_t n = find_cursor_count(body_off);
            if (n == static_cast<uint64_t>(-1) || n == 0) {
                // an empty `&&*`-fold has no value to yield — count 0 is as
                // fatal here as a missing cursor
                std::fprintf(stderr,
                    "logos_quote_expr_subst: REPEAT_GROUP has no cursor "
                    "or an empty one in value position\n");
                return 0;
            }
            return expand_andand(body_off, n, sep == 3 ? std::string_view("||") : std::string_view("&&"));
        }

        // 5c Option B: ExprBlob splice. Detect placeholders whose span kind=1
        // BEFORE allocating a TOM — we replace the entire node with a deep
        // copy of the blob's root.
        // Slice 1.6: kind=2 is the Vec<ExprBlob> cursor flavor — slots
        // is a contiguous *const u8 array (8-byte stride), and we pick
        // the cursor_i-th element per `#(...)*` iteration.
        //
        // ⚠ Gated on the SPAN KIND, not on the node's CODE. It used to demand
        // VAR_REF, which silently excluded every antiquote the grammar puts on
        // some other node — `#(ty)` in a type slot parses as TYPE_REF{NAME_VAR}
        // — so a fragment spliced into a type fell through to the Ident path,
        // read the blob pointer as an IdentPod and produced an EMPTY blob with
        // no diagnostic at all. A kind-0 (Ident) span still falls through here,
        // which is what keeps `#name` working on any node.
        if (la::has_name_var(src_tom)) {
            AnyVal iv0 = src_tom.get(la::NAME_VAR.code);
            if (!iv0.is_null() && !iv0.is_pointer()) {
                int32_t idx0 = iv0.as_value<int32_t>();
                if (idx0 >= 0
                    && static_cast<uint64_t>(idx0) < idents_count) {
                    SpanView sp0 = get_span(idx0);
                    // ADR 0059 R2: a value antiquote (3); R2b: a Vec<TypeH> cursor (4), its element at cursor_i.
                    if (sp0.kind == 3 && cd == la::FIELD_READ.code) {   // `x.#i`: a tuple index (gap b)
                        std::string why;
                        if (!aq_tuple_index_(aq_read_(reinterpret_cast<const uint8_t*>(sp0.slots), uint8_t(sp0.count)),
                                             tuple_idx, why)) {
                            logos_metaprog_error(("quote_expr!: " + why).c_str());
                            return 0;
                        }
                    } else if (sp0.kind == 3 || sp0.kind == 4) {
                        std::string why;
                        const auto* p = reinterpret_cast<const uint8_t*>(sp0.slots);
                        const uint64_t i = cursor_i >= 0 ? uint64_t(cursor_i) : 0;
                        if (sp0.kind == 4 && i >= sp0.count) return 0;
                        uint32_t n = aq_node_(dst_doc, sp0.kind == 3 ? aq_read_(p, uint8_t(sp0.count))
                                                                     : aq_read_(p + 4 * i, logos::compiler::kAqTypeH),
                                              nullptr, why, cd == la::WRIT_ANTIQUOT.code);
                        if (!n) logos_metaprog_error(("quote_expr!: " + why).c_str());
                        return n;
                    }
                    if (sp0.kind == 1 || sp0.kind == 2) {
                        const uint8_t* blob_data = nullptr;
                        if (sp0.kind == 1) {
                            blob_data = reinterpret_cast<const uint8_t*>(sp0.slots);
                        } else {
                            uint64_t i = (sp0.count == 1) ? 0
                                : (cursor_i >= 0
                                   ? static_cast<uint64_t>(cursor_i) : 0);
                            if (i >= sp0.count) {
                                std::fprintf(stderr,
                                    "logos_quote_expr_subst: ExprBlob cursor "
                                    "i=%llu out of range (count=%llu)\n",
                                    (unsigned long long)i,
                                    (unsigned long long)sp0.count);
                                return 0;
                            }
                            const uint8_t* const* arr =
                                reinterpret_cast<const uint8_t* const*>(sp0.slots);
                            blob_data = arr[i];
                        }
                        if (!blob_data) {
                            std::fprintf(stderr,
                                "logos_quote_expr_subst: ExprBlob splice — null ptr\n");
                            return 0;
                        }
                        if (std::string why = frag_misfit_(blob_frag_(blob_data), cd); !why.empty()) {
                            logos_metaprog_error(("quote_expr!: " + why).c_str());
                            return 0;
                        }
                        uint64_t blob_size = blob_size_(blob_data);
                        auto inner_e = logos::writ::from_bytes_copy(
                            blob_data, blob_size);
                        if (!inner_e) {
                            std::fprintf(stderr,
                                "logos_quote_expr_subst: ExprBlob splice — from_bytes_copy failed\n");
                            return 0;
                        }
                        inner_blob_docs.push_back(std::move(inner_e).get());
                        auto& inner_doc = inner_blob_docs.back();
                        uint32_t inner_root = static_cast<uint32_t>(
                            WritAccess::root_offset(inner_doc).value());
                        return copy_node_raw(inner_doc.holder(), inner_root);
                    }
                }
            }
        }

        // Allocate a fresh dst TOM for this node; copy keys.
        uint8_t cap = src_tom.capacity();
        if (cap < 4) cap = 4;
        auto dst_e = dst_doc.make_tiny_map_view( cap);
        if (!dst_e) return 0;
        uint32_t dst_off = static_cast<uint32_t>(
            dst_e->offset().value());
        auto dst_tom = [&]() {
            return logos::writ::TinyMapView(arena_offset_t(dst_off), dst_doc.holder());
        };
        if (src_tom.schema_type_code() != 0) {
            dst_tom().set_schema_type_code(src_tom.schema_type_code());
        }

        // VAR_REF with NAME_VAR(int idx) → emit NAME(string_from_ident).
        if (cd == la::VAR_REF.code && la::has_name_var(src_tom)) {
            AnyVal iv = src_tom.get(la::NAME_VAR.code);
            if (iv.is_null() || iv.is_pointer()) {
                std::fprintf(stderr,
                    "logos_quote_expr_subst: NAME_VAR not int idx\n");
                return 0;
            }
            int32_t idx = iv.as_value<int32_t>();
            if (idx < 0
                || static_cast<uint64_t>(idx) >= idents_count) {
                std::fprintf(stderr,
                    "logos_quote_expr_subst: ident idx %d out of range\n",
                    idx);
                return 0;
            }
            SpanView sp = get_span(idx);
            uint64_t i = (sp.count == 1) ? 0
                : (cursor_i >= 0 ? static_cast<uint64_t>(cursor_i) : 0);
            if (i >= sp.count) return 0;
            const IdentPod* idp = sp.at(i);
            uint32_t name_off = str_for_ident(idp);
            if (name_off == 0) return 0;
            (void)dst_tom().put(la::CODE.code,
                AnyVal::from_value<int32_t>(la::VAR_REF.code));
            (void)dst_tom().put(la::NAME.code,
                AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(name_off)));
            // No position: see the template-node copy below.
            return dst_off;
        }

        // Generic: copy each key. We dispatch by the child's TypeTag
        // (written as the byte immediately preceding the object) so the
        // shim handles arbitrary AST shapes uniformly:
        //   - 28  (WritString): deep-copy bytes via ArenaString::create
        //   - 100 (ObjectArray):  copy_array (handles REPEAT_GROUP splice)
        //   - else (98 TOM or untagged AST node): recurse copy_expr
        bool callee_set = false;
        // `( #(#xs),* )` (paren_expr's TUPLE_LIT, OP 1): Rust's `( $($x),* )` —
        // `()` for no item, the item for one, a tuple for two or more.
        bool paren_rep = false;
        if (cd == la::TUPLE_LIT.code && src_tom.has_key(la::OP.code)) {
            AnyVal pv = src_tom.get(la::OP.code);
            paren_rep = !pv.is_null() && !pv.is_pointer() && pv.as_value<int32_t>() == 1;
        }
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k) {
            if (!src_tom.has_key(k)) continue;
            if (paren_rep && k == la::OP.code) continue;
            // A TEMPLATE node's position is a line of the macro's own file,
            // which the expansion is not in; it takes the invocation's (sema
            // inherits the enclosing line inside a fragment), as rustc points
            // an error in a macro's tokens at the call. A spliced argument
            // (`#a`, copy_node_raw) keeps the caller's own position.
            if (k == la::SRC_LINE.code || k == la::SRC_SPAN.code) continue;
            AnyVal av = src_tom.get(k);
            // NAME_VAR(int idx) on any non-VAR_REF node (e.g. FIELD_INIT
            // for `#(field):val` antiquot) → resolve and emit NAME(string).
            // VAR_REF is short-circuited above; here we cover FIELD_INIT and
            // any future node that adopts the same antiquot convention.
            if (k == la::NAME_VAR.code && la::has_name_var(src_tom) && !tuple_idx.empty()) {
                auto se = dst_doc.make_string(tuple_idx);
                if (!se) return 0;
                (void)dst_tom().put(la::FIELD.code, AnyVal::from_offset(WritAccess::base(dst_doc), se->offset()));
                continue;
            }
            if (k == la::NAME_VAR.code && la::has_name_var(src_tom) && !av.is_null() && !av.is_pointer()) {
                int32_t idx = av.as_value<int32_t>();
                if (idx < 0
                    || static_cast<uint64_t>(idx) >= idents_count) {
                    std::fprintf(stderr,
                        "logos_quote_expr_subst: NAME_VAR idx %d out of range\n",
                        idx);
                    return 0;
                }
                SpanView sp = get_span(idx);
                uint64_t i = (sp.count == 1) ? 0
                    : (cursor_i >= 0 ? static_cast<uint64_t>(cursor_i) : 0);
                if (i >= sp.count) return 0;
                if (cd == la::WRIT_ANTIQUOT.code) {   // an Ident at a Writ value: its text as a Writ string
                    auto se = dst_doc.make_string(writ_str_quoted_(std::string_view(
                        reinterpret_cast<const char*>(sp.at(i)->ptr), sp.at(i)->len)));
                    if (!se) return 0;
                    (void)dst_tom().put(la::VALUE.code, AnyVal::from_offset(WritAccess::base(dst_doc), se->offset()));
                    writ_str_set = true;
                    continue;
                }
                uint32_t name_off = str_for_ident(sp.at(i));
                if (name_off == 0) return 0;
                // Where the substituted text lands: antiquote_ident_slot, the
                // table the item quote's paths share.
                const uint8_t out_key = antiquote_ident_slot(cd, src_tom.has_key(la::NAME.code),
                                                             src_tom.has_key(la::QUAL_PARTS.code));
                callee_set = out_key == la::CALLEE.code;
                (void)dst_tom().put(out_key,
                    AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(name_off)));
                continue;
            }
            if (av.is_null()) {
                (void)dst_tom().put(k, av);
                continue;
            }
            if (!av.is_pointer()) {
                (void)dst_tom().put(k, av);
                continue;
            }
            uint32_t child_off =
                static_cast<uint32_t>(av.to_offset(src_base).value());
            auto tag = logos::writ::TypeTag::read_before(
                src_base + child_off);
            uint64_t tc = tag.type_code();

            if (tc == 130) {
                auto se = dst_doc.make_string(logos::writ::StringView(arena_offset_t(child_off), src_doc.holder()).view());
                if (!se) return 0;
                uint32_t s_off = static_cast<uint32_t>(
                    se->offset().value());
                (void)dst_tom().put(k,
                    AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(s_off)));
            } else if (tc == 100) {
                uint32_t new_off = copy_array(child_off);
                if (new_off == 0) return 0;
                if (paren_rep && k == la::ITEMS.code) {
                    auto items = ArrayView(arena_offset_t(new_off), dst_doc.holder());
                    if (items.size() == 0) continue;   // `()`: the unit literal has no ITEMS
                    if (items.size() == 1) {
                        AnyVal e0 = items.get(0);
                        if (!e0.is_pointer()) return 0;
                        return static_cast<uint32_t>(e0.to_offset(WritAccess::base(dst_doc)).value());
                    }
                }
                (void)dst_tom().put(k,
                    AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(new_off)));
            } else {
                uint32_t new_off = copy_expr(child_off);
                if (new_off == 0) return 0;
                (void)dst_tom().put(k,
                    AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(new_off)));
            }
        }
        if (!tuple_idx.empty())
            (void)dst_tom().put(la::CODE.code, AnyVal::from_value<int32_t>(la::TUPLE_INDEX.code));
        if (writ_str_set)
            (void)dst_tom().put(la::CODE.code, AnyVal::from_value<int32_t>(la::WRIT_STR.code));
        if (callee_set) unwrap_call_args(dst_doc, dst_off);
        return dst_off;
    };

    // ObjectArray copy with REPEAT_GROUP splice. Elements that are
    // REPEAT_GROUP TOMs with sep=0 (`*`) or sep=1 (`,*`) expand into N
    // substituted bodies spliced inline as siblings; sep=2 (`&&*`) collapses
    // to a single BinOp tree (handled by copy_expr).
    // Statement-list INLINE splice (ADR 0024 S5).
    //
    // `#frag;` at statement position parses as EXPR_STMT{VALUE: VAR_REF#frag}.
    // When the blob behind the placeholder is BLOCK-rooted — what `quote_block!`
    // and `parse_block` produce — its statements belong to the array being
    // copied, NOT to a nested block: an emitter composes a body out of
    // runtime-many statement RUNS, and a run that opens its own scope cannot
    // export the bindings the run after it reads (`let __rel_X` in a prelude,
    // `let mut __hm{k}` in a join build phase).
    //
    // ⚠ Scoping is not lost, it is spelled: `{ #frag; }` still nests, because
    // the braces are then the template's own BLOCK. The inline is the primitive
    // and the scope is the wrapper, which is the way round that composes.
    //
    // A non-BLOCK blob (an expression fragment) is untouched — it stays an
    // expression statement. Returns 1 = inlined, 0 = not applicable (caller
    // copies the element normally), -1 = hard error.
    //
    // ⚠ `copy_node_raw` never pushes to `inner_blob_docs`, so the reference to
    // the doc we just deserialised stays valid across the whole item loop; a
    // copier that DID push would have to re-resolve it every turn.
    auto try_inline_stmt_block =
        [&](uint32_t el_off, const std::function<bool(uint32_t)>& push) -> int {
        auto code_of_node = [&](uint32_t off) -> int32_t {
            auto t = logos::writ::TinyMapView(arena_offset_t(off), src_doc.holder());
            if (!t.has_key(la::CODE.code)) return 0;
            AnyVal cav = t.get(la::CODE.code);
            if (cav.is_null() || cav.is_pointer()) return 0;
            return cav.as_value<int32_t>();
        };
        if (code_of_node(el_off) != la::EXPR_STMT.code) return 0;
        auto el_tom = logos::writ::TinyMapView(arena_offset_t(el_off), src_doc.holder());
        if (!el_tom.has_key(la::VALUE.code)) return 0;
        AnyVal vav = el_tom.get(la::VALUE.code);
        if (vav.is_null() || !vav.is_pointer()) return 0;
        uint32_t v_off = static_cast<uint32_t>(vav.to_offset(src_base).value());
        if (code_of_node(v_off) != la::VAR_REF.code) return 0;
        auto v_tom = logos::writ::TinyMapView(arena_offset_t(v_off), src_doc.holder());
        if (!la::has_name_var(v_tom)) return 0;
        AnyVal iv = v_tom.get(la::NAME_VAR.code);
        if (iv.is_null() || iv.is_pointer()) return 0;
        int32_t idx = iv.as_value<int32_t>();
        if (idx < 0 || static_cast<uint64_t>(idx) >= idents_count) return 0;
        SpanView sp = get_span(idx);
        const uint8_t* blob_data = nullptr;
        if (sp.kind == 1) {
            blob_data = reinterpret_cast<const uint8_t*>(sp.slots);
        } else if (sp.kind == 2) {
            uint64_t i = (sp.count == 1) ? 0
                : (cursor_i >= 0 ? static_cast<uint64_t>(cursor_i) : 0);
            if (i >= sp.count) {
                std::fprintf(stderr,
                    "logos_quote_expr_subst: stmt-list splice — cursor i=%llu "
                    "out of range (count=%llu)\n",
                    (unsigned long long)i, (unsigned long long)sp.count);
                return -1;
            }
            blob_data = reinterpret_cast<const uint8_t* const*>(sp.slots)[i];
        } else {
            return 0;   // an Ident placeholder — not a fragment at all
        }
        if (!blob_data) {
            std::fprintf(stderr,
                "logos_quote_expr_subst: stmt-list splice — null ptr\n");
            return -1;
        }
        uint64_t blob_size = blob_size_(blob_data);
        auto inner_e = logos::writ::from_bytes_copy(blob_data, blob_size);
        if (!inner_e) {
            std::fprintf(stderr,
                "logos_quote_expr_subst: stmt-list splice — from_bytes_copy failed\n");
            return -1;
        }
        inner_blob_docs.push_back(std::move(inner_e).get());
        auto& inner_doc = inner_blob_docs.back();
        auto* ih = inner_doc.holder();
        uint32_t inner_root = static_cast<uint32_t>(
            WritAccess::root_offset(inner_doc).value());
        auto rt = logos::writ::TinyMapView(arena_offset_t(inner_root), ih);
        int32_t rcd = 0;
        if (rt.has_key(la::CODE.code)) {
            AnyVal cav = rt.get(la::CODE.code);
            if (!cav.is_null() && !cav.is_pointer()) rcd = cav.as_value<int32_t>();
        }
        if (rcd != la::BLOCK.code) {
            // Not a statement list — hand it back to the ordinary blob path,
            // which splices the root expression in place of the placeholder.
            inner_blob_docs.pop_back();
            return 0;
        }
        if (!rt.has_key(la::ITEMS.code)) return 1;   // `{}` — splice nothing
        AnyVal iav = rt.get(la::ITEMS.code);
        if (iav.is_null() || !iav.is_pointer()) return 1;
        uint32_t items_off = static_cast<uint32_t>(iav.to_offset(ih->base()).value());
        auto items = logos::writ::ArrayView(arena_offset_t(items_off), ih);
        uint64_t n_items = items.size();
        for (uint64_t j = 0; j < n_items; ++j) {
            AnyVal e = items.get(j);
            if (e.is_null() || !e.is_pointer()) continue;
            uint32_t so = static_cast<uint32_t>(e.to_offset(ih->base()).value());
            uint32_t no = copy_node_raw(ih, so);
            if (no == 0) return -1;
            if (!push(no)) return -1;
        }
        return 1;
    };

    copy_array = [&](uint32_t src_off) -> uint32_t {
        auto src_arr = logos::writ::ArrayView(arena_offset_t(src_off), src_doc.holder());
        uint64_t n_src = src_arr.size();
        auto dst_e = dst_doc.make_array( std::max<uint64_t>(4, n_src));
        if (!dst_e) return 0;
        uint32_t dst_off = static_cast<uint32_t>(
            dst_e->offset().value());
        auto dst_arr = [&]() {
            return logos::writ::ArrayView(arena_offset_t(dst_off), dst_doc.holder());
        };
        std::function<bool(uint32_t)> push_off = [&](uint32_t o) -> bool {
            (void)dst_arr().push_back(
                AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(o)));
            return true;
        };
        for (uint64_t i = 0; i < n_src; ++i) {
            AnyVal el = src_arr.get(i);
            if (!el.is_pointer()) {
                (void)dst_arr().push_back(el);
                continue;
            }
            uint32_t el_off =
                static_cast<uint32_t>(el.to_offset(src_base).value());
            auto el_tom = logos::writ::TinyMapView(arena_offset_t(el_off), src_doc.holder());
            int32_t el_cd = 0;
            if (el_tom.has_key(la::CODE.code)) {
                AnyVal cav = el_tom.get(la::CODE.code);
                if (!cav.is_null() && !cav.is_pointer())
                    el_cd = cav.as_value<int32_t>();
            }
            int32_t sep = -1;
            if (el_cd == la::REPEAT_GROUP.code
                && el_tom.has_key(la::OP.code)) {
                AnyVal sav = el_tom.get(la::OP.code);
                if (!sav.is_null() && !sav.is_pointer())
                    sep = sav.as_value<int32_t>();
            }
            if (el_cd == la::REPEAT_GROUP.code
                && (sep == 0 || sep == 1)) {
                // Splice: expand the body N times, push each element as a
                // sibling. The body is VALUE, or ITEMS for a sequence.
                std::vector<uint32_t> bodies;
                AnyVal bav = el_tom.get(la::VALUE.code);
                if (bav.is_pointer())
                    bodies.push_back(static_cast<uint32_t>(bav.to_offset(src_base).value()));
                else if (AnyVal iav = el_tom.get(la::ITEMS.code); iav.is_pointer()) {
                    auto ia = logos::writ::ArrayView(iav.to_offset(src_base), src_doc.holder());
                    for (uint64_t k = 0; k < ia.size(); ++k)
                        if (AnyVal b = ia.get(k); b.is_pointer())
                            bodies.push_back(static_cast<uint32_t>(b.to_offset(src_base).value()));
                }
                if (bodies.empty()) return 0;
                std::vector<uint64_t> counts;
                for (uint32_t b : bodies) all_cursor_counts(b, counts);
                for (uint64_t c : counts)
                    if (c != counts[0]) {
                        logos_metaprog_error(std::format(
                            "quote_expr!: a `#(...)*` group repeats one cursor {} times, but another {} times: "
                            "every cursor of one repetition must have the same length", counts[0], c).c_str());
                        return 0;
                    }
                uint64_t n = static_cast<uint64_t>(-1);
                for (uint32_t b : bodies)
                    if (n == static_cast<uint64_t>(-1)) n = find_cursor_count(b);
                if (n == static_cast<uint64_t>(-1)) {
                    std::fprintf(stderr,
                        "logos_quote_expr_subst: REPEAT_GROUP body has no cursor\n");
                    return 0;
                }
                // n == 0: a legitimately EMPTY fold — splice nothing.
                int64_t saved = cursor_i;
                for (uint64_t j = 0; j < n; ++j)
                for (uint32_t body_off : bodies) {
                    cursor_i = static_cast<int64_t>(j);
                    // `#( #frags; )*` over a Vec<ExprBlob> of statement lists:
                    // each turn contributes its RUN of statements, flat.
                    int inl = try_inline_stmt_block(body_off, push_off);
                    if (inl < 0) { cursor_i = saved; return 0; }
                    if (inl == 1) continue;
                    uint32_t copy_off = copy_expr(body_off);
                    if (copy_off == 0) {
                        cursor_i = saved;
                        return 0;
                    }
                    (void)dst_arr().push_back(
                        AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(copy_off)));
                }
                cursor_i = saved;
            } else {
                int inl = try_inline_stmt_block(el_off, push_off);
                if (inl < 0) return 0;
                if (inl == 1) continue;
                uint32_t copy_off = copy_expr(el_off);
                if (copy_off == 0) return 0;
                (void)dst_arr().push_back(
                    AnyVal::from_offset(WritAccess::base(dst_doc), arena_offset_t(copy_off)));
            }
        }
        return dst_off;
    };

    uint32_t new_root = copy_expr(src_root_off);
    if (new_root == 0) return nullptr;
    WritAccess::set_root_offset(dst_doc, arena_offset_t(new_root));

    auto packed_e = compactify(dst_doc);
    if (!packed_e) {
        std::fprintf(stderr,
            "logos_quote_expr_subst: clone failed\n");
        return nullptr;
    }
    auto packed = std::move(packed_e).get();
    auto& packed_arena = WritAccess::arena(packed);
    const uint8_t* data = packed_arena.head().data();
    size_t used = packed_arena.total_used();

    uint8_t* buf = static_cast<uint8_t*>(std::malloc(8 + used));
    if (!buf) return nullptr;
    uint64_t sz = blob_prefix_(used, out_frag);
    std::memcpy(buf, &sz, 8);
    std::memcpy(buf + 8, data, used);
    return buf + 8;
}

// parse_as — reify a runtime STRING into a spliceable AST fragment. Parses `s`
// as one of a small curated set of exported grammar nonterminals (rule_id) and
// returns an ExprBlob-ABI buffer: `[u64 size][serialized fragment-doc bytes]`,
// pointer returned PAST the 8-byte size prefix (identical ABI to
// logos_quote_expr_subst). The fragment splices into a quote_item! template at
// the matching position through the EXISTING `#(exprblob)` path — try_blob_splice
// copies the subtree verbatim and is agnostic to node kind, so a `type_param_list`
// or `type_ref` node drops straight into the generics / receiver-type slot.
//
// This is the general "runtime string → AST" primitive that lets emitters keep
// building fragments as strings (their strength) while splicing them HYGIENICALLY
// into a structured quote template — instead of raw push_text for the whole item.
//
//   rule_id 0 = type_param_list  ("<T: Ord + CanonCol>")
//   rule_id 1 = type_ref         ("VecCtr<T>", "i64", "&[u8]")
//
// The WHOLE string must parse and be consumed (trailing input → error → null).
// Buffer is malloc'd; ownership transfers to the caller (freed via
// logos_qib_free_blobs after splice, like any runtime ExprBlob).
extern "C" const uint8_t* logos_parse_as(const uint8_t* s, uint64_t len,
                                         uint32_t rule_id) {
    CallbackTimer _cbt{g_cb_parse_as};
    namespace la = logos::compiler::ast;
    using logos::writ::WritAccess;
    using logos::writ::arena_offset_t;
    using logos::writ::AnyVal;
    using logos::writ::TinyMapView;
    logos::writ::Writ doc;

    // rule 0 (type_param_list) with empty / whitespace-only input yields an
    // EMPTY list `{ITEMS: []}` — a concrete container's absent generics. Spliced
    // at an impl/fn header it renders no `<...>`, so a from-string emitter needs
    // no separate no-generics variant (and the antiquot-fn grammar, which always
    // expects a type_param_list, stays satisfied).
    bool empty_tpl = (rule_id == 0);
    for (uint64_t i = 0; empty_tpl && i < len; ++i)
        if (s && s[i] != ' ' && s[i] != '\t') empty_tpl = false;

    if (rule_id == 6) {
        // rule 6 (raw group) — the text of a RAW_GROUP_BRACE, unparsed: the
        // string the parser stores for a `deem`'s body (between the braces,
        // without them). Splices at `deem #n(…) #(body)` (ADR 0024 S5): the
        // body is query text the query compiler parses, not Logos.
        if (!s) return nullptr;
        auto de = logos::writ::make_doc(4096 + len);
        if (!de) return nullptr;
        doc = std::move(de).get();
        auto se = doc.make_string(std::string_view(reinterpret_cast<const char*>(s), len));
        if (!se) return nullptr;
        doc.set_root(AnyVal::from_offset(WritAccess::base(doc),
                                         arena_offset_t(se->offset().value())));
    } else if (empty_tpl) {
        auto de = logos::writ::make_doc(4096);
        if (!de) return nullptr;
        doc = std::move(de).get();
        auto ae = doc.make_array(1);
        if (!ae) return nullptr;
        uint32_t aoff = static_cast<uint32_t>(ae->offset().value());
        auto te = doc.make_tiny_map_view(2);
        if (!te) return nullptr;
        uint32_t toff = static_cast<uint32_t>(te->offset().value());
        (void)TinyMapView(arena_offset_t(toff), doc.holder()).put(
            la::ITEMS.code,
            AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(aoff)));
        doc.set_root(AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(toff)));
    } else {
        if (!s || len == 0) return nullptr;
        logos::compiler::LogosParser parser(
            std::string_view(reinterpret_cast<const char*>(s), len));
        switch (rule_id) {
            case 0: doc = parser.parse_type_param_list(); break;
            case 1: doc = parser.parse_type_ref();        break;
            case 2: doc = parser.parse_expr();            break;
            case 3: doc = parser.parse_wstatic_lit_type(); break;
            // rule 4 (block) — a BRACED STATEMENT LIST. This is the rule the
            // emitters need: they build a loop nest whose DEPTH is a runtime
            // value (a join chain of N steps), which no fixed quote template can
            // express and no `#( … )*` repeat can either, since a repeat
            // produces a flat sequence and a nest is not flat. Reifying the
            // built text as a block lets the emitter keep doing what it is good
            // at — assembling the body — while the ITEM around it becomes a real
            // quote instead of raw push_text (ADR 0024 S5).
            case 4: doc = parser.parse_block();           break;
            // rule 5 (param_list) — `a: &Foo, b: i64`. The other half of what a
            // quoted emitted FN needs: an emitter builds its signature's
            // parameters as text, verbatim from the query's own param list.
            case 5: doc = parser.parse_param_list();      break;
            default:
                std::fprintf(stderr, "logos_parse_as: unknown rule_id %u\n", rule_id);
                return nullptr;
        }
        static constexpr const char* kRuleName[] = {
            "parse_type_params", "parse_type", "parse_expr", "parse_wstatic_type",
            "parse_block", "parse_params"};
        std::string_view text(reinterpret_cast<const char*>(s), std::min<uint64_t>(len, 80));
        if (doc.is_null()) {
            logos_metaprog_error(std::format("{}: `{}` does not parse", kRuleName[rule_id], text).c_str());
            return nullptr;
        }
        if (!parser.at_eof()) {
            logos_metaprog_error(std::format("{}: `{}` has trailing input after the {} (near line {})",
                kRuleName[rule_id], text, rule_id == 2 ? "expression" : "parsed prefix",
                parser.next_line()).c_str());
            return nullptr;
        }
    }
    auto packed_e = compactify(doc);
    if (!packed_e) {
        std::fprintf(stderr, "logos_parse_as: compactify failed\n");
        return nullptr;
    }
    auto packed = std::move(packed_e).get();
    auto& packed_arena = logos::writ::WritAccess::arena(packed);
    const uint8_t* data = packed_arena.head().data();
    size_t used = packed_arena.total_used();
    uint8_t* buf = static_cast<uint8_t*>(std::malloc(8 + used));
    if (!buf) return nullptr;
    uint64_t sz = blob_prefix_(used, rule_id == 1 ? kFragType : rule_id == 2 || rule_id == 4 ? kFragExpr : 0);
    std::memcpy(buf, &sz, 8);
    std::memcpy(buf + 8, data, used);
    return buf + 8;
}

// Slice 3 test fixture: parses an inline source string and exposes the
// resulting Writ arena bytes through out-params. The handler then calls
// logos_emit_item_blob with those bytes. Goes away once Slice 4's
// quote_item! lands and produces the same shape from in-Logos code.
namespace {
std::vector<logos::writ::Writ> g_test_blob_keepalive;
}
extern "C" int32_t logos_metaprog_test_module_blob(
        const char* src, uint64_t src_len,
        const uint8_t** out_data, uint64_t* out_size) {
    if (!src || !out_data || !out_size) return 0;
    *out_data = nullptr;
    *out_size = 0;
    std::string s(src, src_len);
    logos::compiler::LogosParser parser(s);
    auto ast = parser.parse_module();
    if (ast.is_null() || !parser.at_eof()) {
        std::fprintf(stderr,
            "logos_metaprog_test_module_blob: parse failed near line %u\n",
            parser.next_line());
        return 0;
    }
    auto* h = ast.holder();
    *out_data = h->base();
    *out_size = static_cast<uint64_t>(h->arena().head().used);
    g_test_blob_keepalive.push_back(std::move(ast));
    return 1;
}

// Slice 7 of metaprog-quote: hand-built BIN_OP{LIT_INT(1), "+", LIT_INT(2)}
// blob fixture used to derisk position-aware WRIT_BLOB lowering before the
// real `quote_expr! { ... }` grammar lands. ABI matches WritStatic /
// ExprBlob (returns ptr past an 8-byte size prefix). The buffer is leaked
// intentionally — single-shot per metacall, lifetime is the compile run.
extern "C" const uint8_t* logos_test_make_bin_op_blob() {
    using logos::writ::WritAccess;
    using logos::writ::ArenaString;
    using logos::writ::AnyVal;
    using logos::writ::TinyObjectMap;
    using logos::writ::TinyMapView;
    using logos::writ::ArrayView;
    using logos::writ::arena_offset_t;
    using logos::writ::clone;
    namespace la = logos::compiler::ast;

    // GrowableSingleChunk (single segment for base(doc)+off addressing), pre-sized
    // past any realloc — lazy-zero keeps the reserve cheap.
    auto doc_e = logos::writ::make_doc(size_t(8) * 1024 * 1024,
                                          logos::writ::ArenaMode::GrowableSingleChunk);
    if (!doc_e) return nullptr;
    auto doc = std::move(doc_e).get();

    auto build_lit_int = [&](int64_t v) -> uint32_t {
        auto tm_e = doc.make_tiny_map_view( 4);
        if (!tm_e) return 0;
        uint32_t tm_off = uint32_t(tm_e->offset().value());
        auto str_e = doc.make_string( std::to_string(v));
        if (!str_e) return 0;
        uint32_t str_off = uint32_t(str_e->offset().value());
        auto tm = [&]() {
            return TinyMapView(arena_offset_t(tm_off), doc.holder());
        };
        (void)tm().put(la::CODE.code,
                        AnyVal::from_value<int32_t>(la::LIT_INT.code));
        (void)tm().put(la::VALUE.code,
                        AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(str_off)));
        (void)tm().put(la::SRC_LINE.code,
                        AnyVal::from_value<int32_t>(1));
        tm().set_schema_type_code(
            logos::writ::schema::ast(la::LIT_INT.code));
        return tm_off;
    };

    uint32_t lhs_off = build_lit_int(1);
    uint32_t rhs_off = build_lit_int(2);
    if (!lhs_off || !rhs_off) return nullptr;

    auto op_e = doc.make_string( std::string_view("+"));
    if (!op_e) return nullptr;
    uint32_t op_off = uint32_t(op_e->offset().value());

    auto root_e = doc.make_tiny_map_view( 8);
    if (!root_e) return nullptr;
    uint32_t root_off = uint32_t(root_e->offset().value());
    auto root = [&]() {
        return TinyMapView(arena_offset_t(root_off), doc.holder());
    };
    (void)root().put(la::CODE.code,
                      AnyVal::from_value<int32_t>(la::BINOP.code));
    (void)root().put(la::OP.code,
                      AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(op_off)));
    (void)root().put(la::LHS.code,
                      AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(lhs_off)));
    (void)root().put(la::RHS.code,
                      AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(rhs_off)));
    (void)root().put(la::SRC_LINE.code,
                      AnyVal::from_value<int32_t>(1));
    root().set_schema_type_code(
        logos::writ::schema::ast(la::BINOP.code));

    WritAccess::set_root_offset(doc, arena_offset_t(root_off));

    auto packed_e = compactify(doc);
    if (!packed_e) return nullptr;
    auto packed = std::move(packed_e).get();
    auto& parena = WritAccess::arena(packed);
    const uint8_t* data = parena.head().data();
    uint64_t used = parena.total_used();

    auto* buf = static_cast<uint8_t*>(std::malloc(8 + used));
    if (!buf) return nullptr;
    std::memcpy(buf, &used, 8);
    std::memcpy(buf + 8, data, used);
    return buf + 8;
}

// The ONE canonical host-extern surface for every metaprog JIT — the
// iteration-loop meta_jit AND the compile-mode metacall mc_jit. The two used
// to bind hand-maintained SUBSETS; once archived stdlib code that references
// metaprog externs can enter a thunk module (the std.canon deem items pull
// the wql cone, whose plan lowering references logos_rule_ir), a missing
// binding fails WHOLE-UNIT materialization even when the thunk never calls
// the extern. Binding the full set in both JITs removes the drift class.
// UnitGraph §1.2: the unit scope is per-INVOCATION. Clearing it before every
// hook/thunk bounds an unbalanced push (a metaprogram that returned early) to
// the metaprogram that made it — it can mis-attribute its OWN items, never the
// next one's. This is what lets the push/pop pair be an ordinary extern instead
// of needing RAII inside Logos.
namespace {
struct UnitScopeReset {
    UnitScopeReset()  { g_emit_unit_key.clear(); g_emit_unit_stack.clear(); }
    ~UnitScopeReset() { g_emit_unit_key.clear(); g_emit_unit_stack.clear(); }
};
} // namespace

static bool bind_metaprog_host_externs(logos::jit::Jit& jit, const char* who) {
    auto bind = [&](const char* name, void* fn) -> bool {
        if (jit.define_symbol(name, fn)) return true;
        std::fprintf(stderr, "logosc: bind %s (%s): %s\n", name, who,
                     jit.error_str().c_str());
        return false;
    };
    return bind("logos_emit_source",               reinterpret_cast<void*>(&logos_emit_source))
        && bind("logos_emit_item_blob",            reinterpret_cast<void*>(&logos_emit_item_blob))
        && bind("logos_emit_item_blob_subst",      reinterpret_cast<void*>(&logos_emit_item_blob_subst))
        && bind("logos_emit_item_blob_subst_in",   reinterpret_cast<void*>(&logos_emit_item_blob_subst_in))
        && bind("logos_emit_item_blob_subst_pkg",  reinterpret_cast<void*>(&logos_emit_item_blob_subst_pkg))
        && bind("logos_emit_unit_push",            reinterpret_cast<void*>(&logos_emit_unit_push))
        && bind("logos_emit_unit_pop",             reinterpret_cast<void*>(&logos_emit_unit_pop))
        && bind("logos_parse_as",                  reinterpret_cast<void*>(&logos_parse_as))
        && bind("logos_qib_pack_idents",           reinterpret_cast<void*>(&logos_qib_pack_idents))
        && bind("logos_qib_free_idents",           reinterpret_cast<void*>(&logos_qib_free_idents))
        && bind("logos_qib_pack_blobs",            reinterpret_cast<void*>(&logos_qib_pack_blobs))
        && bind("logos_qib_free_blobs",            reinterpret_cast<void*>(&logos_qib_free_blobs))
        && bind("logos_qib_pack_cursors",          reinterpret_cast<void*>(&logos_qib_pack_cursors))
        && bind("logos_qib_pack_values",           reinterpret_cast<void*>(&logos_qib_pack_values))
        && bind("logos_qib_free_cursors",          reinterpret_cast<void*>(&logos_qib_free_cursors))
        && bind("logos_metaprog_gensym",           reinterpret_cast<void*>(&logos_metaprog_gensym))
        && bind("logos_metaprog_value_known",      reinterpret_cast<void*>(&logos_metaprog_value_known))
        && bind("logos_metaprog_value_type",       reinterpret_cast<void*>(&logos_metaprog_value_type))
        && bind("logos_metaprog_field_type",       reinterpret_cast<void*>(&logos_metaprog_field_type))
        && bind("logos_metaprog_struct_field_count", reinterpret_cast<void*>(&logos_metaprog_struct_field_count))
        && bind("logos_metaprog_struct_field_name", reinterpret_cast<void*>(&logos_metaprog_struct_field_name))
        && bind("logos_metaprog_type_decl_kind",   reinterpret_cast<void*>(&logos_metaprog_type_decl_kind))
        && bind("logos_metaprog_type_alias_target", reinterpret_cast<void*>(&logos_metaprog_type_alias_target))
        && bind("logos_metaprog_target_type",      reinterpret_cast<void*>(&logos_metaprog_target_type))
        && bind("logos_metaprog_type_of_node",     reinterpret_cast<void*>(&logos_metaprog_type_of_node))
        && bind("logos_metaprog_type_named",       reinterpret_cast<void*>(&logos_metaprog_type_named))
        && bind("logos_metaprog_target_scope",     reinterpret_cast<void*>(&logos_metaprog_target_scope))
        && bind("logos_metaprog_slot_type",        reinterpret_cast<void*>(&logos_metaprog_slot_type))
        && bind("logos_metaprog_fn_open",          reinterpret_cast<void*>(&logos_metaprog_fn_open))
        && bind("logos_metaprog_method_open",      reinterpret_cast<void*>(&logos_metaprog_method_open))
        && bind("logos_metaprog_fn_query",         reinterpret_cast<void*>(&logos_metaprog_fn_query))
        && bind("logos_metaprog_fn_text",          reinterpret_cast<void*>(&logos_metaprog_fn_text))
        && bind("logos_metaprog_type_has_trait",   reinterpret_cast<void*>(&logos_metaprog_type_has_trait))
        && bind("logos_metaprog_type_has_trait_args", reinterpret_cast<void*>(&logos_metaprog_type_has_trait_args))
        && bind("logos_metaprog_type_query",       reinterpret_cast<void*>(&logos_metaprog_type_query))
        && bind("logos_metaprog_type_text",        reinterpret_cast<void*>(&logos_metaprog_type_text))
        && bind("logos_metaprog_ctr_open",         reinterpret_cast<void*>(&logos_metaprog_ctr_open))
        && bind("logos_metaprog_ctr_query",        reinterpret_cast<void*>(&logos_metaprog_ctr_query))
        && bind("logos_metaprog_ctr_text",         reinterpret_cast<void*>(&logos_metaprog_ctr_text))
        && bind("logos_metaprog_src_open",         reinterpret_cast<void*>(&logos_metaprog_src_open))
        && bind("logos_metaprog_src_query",        reinterpret_cast<void*>(&logos_metaprog_src_query))
        && bind("logos_metaprog_src_text",         reinterpret_cast<void*>(&logos_metaprog_src_text))
        && bind("logos_metacall_freeze2",          reinterpret_cast<void*>(&logos_metacall_freeze2))
        && bind("logos_metacall_bytes",            reinterpret_cast<void*>(&logos_metacall_bytes))
        && bind("logos_metacall_bytes_reloc",      reinterpret_cast<void*>(&logos_metacall_bytes_reloc))
        && bind("logos_metaprog_test_module_blob", reinterpret_cast<void*>(&logos_metaprog_test_module_blob))
        && bind("logos_test_make_bin_op_blob",     reinterpret_cast<void*>(&logos_test_make_bin_op_blob))
        && bind("logos_quote_expr_subst",          reinterpret_cast<void*>(&logos_quote_expr_subst))
        && bind("logos_get_module_ast",            reinterpret_cast<void*>(&logos_get_module_ast))
        && bind("logos_get_module_ast_oview",      reinterpret_cast<void*>(&logos_get_module_ast_oview))
        && bind("logos_holder_release",            reinterpret_cast<void*>(&logos_holder_release))
        && bind("logos_metaprog_error",            reinterpret_cast<void*>(&logos_metaprog_error))
        && bind("logos_metaprog_error_at",         reinterpret_cast<void*>(&logos_metaprog_error_at))
        && bind("logos_metaprog_error_located",    reinterpret_cast<void*>(&logos_metaprog_error_located))
        && bind("logos_macro_arg",                 reinterpret_cast<void*>(&logos_macro_arg))
        && bind("logos_rule_ir",                   reinterpret_cast<void*>(&logos_rule_ir))
        && bind("logos_wstatic_cfg",               reinterpret_cast<void*>(&logos_wstatic_cfg));
}

// Round-trip a stack-built LLVM module through textual IR into a fresh
// heap-owned LLVMContext, then hand it to a new logos::jit::Jit. Returns
// the fully initialized Jit or nullptr on failure (errors printed).
// The round-trip is needed because LLJIT::addIRModule wants a
// unique_ptr<LLVMContext>; sites that already own a stack context
// can't move it. Acceptable cost for current module sizes; revisit
// when feeding metaprog-sized programs.
static std::unique_ptr<logos::jit::Jit>
build_jit_from_module(const llvm::Module& src_module, const char* who,
                      bool with_process_symbols = false,
                      const std::vector<std::string>* archives = nullptr) {
    auto jit = std::make_unique<logos::jit::Jit>();
    if (!jit->init()) {
        std::fprintf(stderr, "%s: jit init: %s\n", who, jit->error_str().c_str());
        return nullptr;
    }
    if (with_process_symbols && !jit->enable_process_symbols()) {
        std::fprintf(stderr, "%s: enable_process_symbols: %s\n", who,
                     jit->error_str().c_str());
        return nullptr;
    }
    // M.1 Stage 2 (Mode B): register linked .a archives so metacall callees
    // whose body lives only in compiled form can be resolved by ORC.
    // Registration is unconditional (cheap when unused); no Mode B test
    // exercises this path yet — see ADR M.1 for the deferred coverage.
    if (archives) {
        for (const auto& p : *archives) {
            if (!jit->add_static_archive(p)) {
                std::fprintf(stderr, "%s: add_static_archive(%s): %s\n",
                             who, p.c_str(), jit->error_str().c_str());
                // Non-fatal — Mode A path may still resolve everything.
            }
        }
    }
    auto ctx = std::make_unique<llvm::LLVMContext>();
    std::string ir;
    {
        llvm::raw_string_ostream os(ir);
        src_module.print(os, nullptr);
    }
    llvm::SMDiagnostic diag;
    auto buf = llvm::MemoryBuffer::getMemBuffer(ir);
    auto reparsed = llvm::parseIR(*buf, diag, *ctx);
    if (!reparsed) {
        std::fprintf(stderr, "%s: jit reparse: %s\n", who,
                     diag.getMessage().str().c_str());
        return nullptr;
    }
    if (!jit->add_module(std::move(reparsed), std::move(ctx))) {
        std::fprintf(stderr, "%s: jit add_module: %s\n", who,
                     jit->error_str().c_str());
        return nullptr;
    }
    return jit;
}

// Structured exit codes. lforge depends on these to classify failure
// kinds without parsing diagnostic text.
//
//   0  EXIT_OK             — success
//   1  EXIT_USER_ERROR     — sema / lir / borrow-check / mono error in user code
//   2  EXIT_USAGE          — bad CLI args, manifest-parse failure, missing file
//   3  EXIT_CODEGEN        — mlir-gen / lowering / LLVM IR translation failure
//                            (treated as compiler-internal but triggered by user code)
//   4  EXIT_LINK_IO        — output write / module load / archive read failure
//   5  EXIT_ICE            — internal consistency check / unexpected state
//
// Tests previously relied on `return 1` for any non-success; that still
// holds for sema failures (the 99% case) so `EXIT_USER_ERROR == 1` keeps
// the existing test surface intact.
constexpr int EXIT_OK         = 0;
[[maybe_unused]] constexpr int EXIT_USER_ERROR = 1;
constexpr int EXIT_USAGE      = 2;
[[maybe_unused]] constexpr int EXIT_CODEGEN    = 3;
constexpr int EXIT_LINK_IO    = 4;
[[maybe_unused]] constexpr int EXIT_ICE        = 5;

namespace logos::compiler {

// Shared metaprog discovery loop. Runs sema_lower in metaprog_mode,
// JIT-fires #[derive_*]/handler triggers, processes item-position
// metacalls, splices synthesised items into `asts`, iterates until
// no new emissions. Used by main() (user-code path) and by
// emit_module's compile_to_object (stdlib build path — closes
// debt #21).
//
// Sets g_asts/g_filenames/g_from_binary/g_user_root_idx/g_emit_seen/
// g_any_emitted/g_metaprog_diags/g_ast_provenance from the args;
// restores prior values on exit.
int run_metaprog_dispatch(
    std::vector<writ::Writ>& asts,
    std::vector<std::string>&    filenames,
    std::vector<bool>&           from_binary,
    std::size_t                  entry_ast_idx,
    const MetaprogDispatchOpts&  opts)
{
    constexpr int kMaxMetaprogIters = 16;

    // Save and reset host-side globals on exit so nested or repeated
    // calls don't leak state.
    auto* prev_emit_seen      = g_emit_seen;
    auto* prev_asts           = g_asts;
    auto* prev_filenames      = g_filenames;
    auto* prev_from_binary    = g_from_binary;
    auto  prev_user_root_idx  = g_user_root_idx;
    auto* prev_metaprog_diags = g_metaprog_diags;
    auto* prev_ast_provenance = g_ast_provenance;
    auto* prev_any_emitted    = g_any_emitted;
    struct ScopedRestore {
        std::set<std::string>**             es;
        std::vector<writ::Writ>**       a;
        std::vector<std::string>**          fn;
        std::vector<bool>**                 fb;
        size_t*                             uri;
        std::vector<std::string>**          md;
        std::vector<std::optional<EmitProvenance>>** ap;
        bool**                              ae;
        std::set<std::string>*              p_es;
        std::vector<writ::Writ>*        p_a;
        std::vector<std::string>*           p_fn;
        std::vector<bool>*                  p_fb;
        size_t                              p_uri;
        std::vector<std::string>*           p_md;
        std::vector<std::optional<EmitProvenance>>* p_ap;
        bool*                               p_ae;
        ~ScopedRestore() {
            *es = p_es; *a = p_a; *fn = p_fn; *fb = p_fb;
            *uri = p_uri; *md = p_md; *ap = p_ap; *ae = p_ae;
        }
    } _restore{
        &g_emit_seen, &g_asts, &g_filenames, &g_from_binary,
        &g_user_root_idx, &g_metaprog_diags, &g_ast_provenance,
        &g_any_emitted,
        prev_emit_seen, prev_asts, prev_filenames, prev_from_binary,
        prev_user_root_idx, prev_metaprog_diags, prev_ast_provenance,
        prev_any_emitted,
    };

    std::set<std::string> emit_seen;
    g_emit_seen     = &emit_seen;
    std::set<std::tuple<size_t, uint32_t, std::string>> own_fired_targets;
    auto& fired_targets = opts.fired_targets ? *opts.fired_targets : own_fired_targets;
    g_asts          = &asts;
    g_filenames     = &filenames;
    g_from_binary   = &from_binary;
    g_user_root_idx = entry_ast_idx;
    // Module system: point the append-time globals at the caller's module_ids
    // vector + own id, restored on exit so nested dispatches don't leak state.
    struct ModIdRestore {
        std::vector<std::string>* prev_mids;
        std::string               prev_self;
        std::vector<std::string>* prev_uk;
        std::string               prev_emit_uk;
        ~ModIdRestore() {
            g_module_ids = prev_mids; g_self_module_id = std::move(prev_self);
            g_ast_unit_key = prev_uk; g_emit_unit_key = std::move(prev_emit_uk);
        }
    } _mid_restore{ g_module_ids, g_self_module_id, g_ast_unit_key, g_emit_unit_key };
    g_module_ids     = opts.module_ids;
    g_self_module_id = opts.self_module_id;
    // UnitGraph §1.2 — the fifth parallel array, restored on exit alongside the
    // other four so a nested dispatch cannot leak a family key.
    g_ast_unit_key   = opts.ast_unit_key;
    g_emit_unit_key.clear();
    // logos_emit_source()/_blob() push NEW asts onto this vector from INSIDE a
    // metaprog handler running mid-sema_lower — which holds a `Writ&` into `asts`.
    // A vector realloc there moves that element (Writ move nulls the source), so the
    // in-flight reference would see a moved-from doc (holder_=header_=0). Reserve up
    // front (no reference held yet) so emit-driven growth never reallocs. (legacy's
    // copyable handle masked this; writ's move-on-realloc exposes it.)
    asts.reserve(asts.size() + 65536);
    filenames.reserve(filenames.size() + 65536);
    // Provenance vector: caller-provided when --dump-metaprog is on
    // (so they can read it post-dispatch); otherwise local & discarded.
    std::vector<std::optional<EmitProvenance>> local_provenance;
    auto* prov = opts.provenance_out ? opts.provenance_out : &local_provenance;
    // Wire when EITHER the dump driver wants it OR a caller passed a sink
    // (emit_module uses it to attribute synth chunks to their source file in
    // per-file mode — see the --only-file filter in emit_module.cpp).
    if (!opts.dump_dir.empty() || opts.provenance_out) g_ast_provenance = prov;

    auto report = [&](const char* label) {
        if (!opts.trace && !std::getenv("LOGOS_TRACE_DISPATCH")) return;
        std::fprintf(stderr, "[metaprog dispatch] %s\n", label);
    };
    auto* stats = opts.stats_out;
    auto stat_step = [&](std::chrono::steady_clock::time_point& t,
                         const char* label, int iter_idx) {
        auto now = std::chrono::steady_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - t).count();
        if (stats) stats->add(label, ms, iter_idx);
        t = now;
    };

    SemaOptions meta_opts;
    meta_opts.metaprog_mode = true;
    meta_opts.entry_ast_idx = entry_ast_idx;
    // Phase 2-4: propagate cfg flags into the sema_lower calls inside
    // this dispatcher. cfg_flags come from MetaprogDispatchOpts (the
    // caller — main() — populates them from argv).
    meta_opts.cfg_flags = opts.cfg_flags;
    // M5: same cache pointer is reused by every sema_lower we drive.
    meta_opts.cache     = opts.sema_cache;
    // Skeleton-skip gate: from_binary fns already in a linked archive .o.
    meta_opts.binary_symbols = opts.binary_symbols;
    meta_opts.opt_level      = opts.opt_level;
    // Default-on implicit prelude: discovery-pass sema must resolve unqualified
    // prelude names too (the final pass below does the real type resolution,
    // but metaprog handlers may reference Option/Result/String/etc.).
    meta_opts.implicit_prelude = opts.implicit_prelude;
    meta_opts.module_name_to_id = opts.module_name_to_id;  // §B-coex: `use … from` in discovery
    meta_opts.module_prelude = opts.module_prelude;
    meta_opts.resolver_out = &g_mp_resolver;   // ADR 0059 R1c: the round's type queries

    // M6.1: enable incremental dispatch. Cache preserves user-AST state
    // across iters; each iter's sema_lower is given a delta_start_idx so
    // it only processes the NEW asts appended since the previous call.
    // At end of dispatch, reset_user_state() invalidates the user portion
    // of the cache so the *next* sema_lower (final user sema) sees a
    // clean state.
    if (opts.sema_cache) opts.sema_cache->set_keep_user_state(true);
    struct ResetUserStateGuard {
        logos::compiler::SemaCache* c;
        ~ResetUserStateGuard() { if (c) c->reset_user_state(); }
    } _reset_guard{opts.sema_cache};
    struct ResolverGuard { ~ResolverGuard() { g_mp_resolver.reset(); } } _resolver_guard;   // before the reset above
    // delta_start_idx for the NEXT sema_lower call. Updated to asts.size()
    // right before each sema_lower invocation so the call after it skips
    // everything up through the current asts vector.
    size_t next_delta_start = 0;

    // M6.2: previous iter's mono output, passed to next iter's mono_pass
    // so already-cloned instances + passed-through non-generics are
    // preserved (done_/struct_done_/enum_done_ seeded from this).
    lir::LProgram m6_prev_mono_out;

    // M6.3: persistent metaprog JIT across iters. Iter 0 creates +
    // binds externs + adds its module. Iter N+1 only adds the delta
    // module to the same JIT (which already has iter 0's bodies +
    // bound externs, so unresolved references in the delta module
    // resolve via ORC's existing JITDylib).
    std::unique_ptr<logos::jit::Jit> m6_meta_jit;
    // M6.3: function names emitted by mlir_gen in prior iters of this
    // dispatch loop. Extended into meta_prog.binary_symbols for the
    // current iter's mlir_gen so it forward-declares these names
    // (without re-emitting the body), then accumulated as new
    // emissions are observed.
    StrSet m6_prev_emitted_fns;
    // M6.3 for globals: a strong global defined by an earlier round is
    // declared, not redefined (a `static mut` in every round's module).
    StrSet m6_prev_jit_globals;
    // ⚠ THE OTHER HALF OF M6.3, without which it silently returns wrong output.
    //
    // m6_prev_emitted_fns says "a function of this LINK NAME was emitted into
    // the shared meta-JIT by an earlier round, so this round's mlir_gen may
    // forward-declare it and skip the body". That is true for a function whose
    // body was FINAL when it was emitted. It is false for a metaprog STUB: the
    // discovery pass lowers a body-less placeholder (poisoned to a trap), the
    // name is recorded exactly like a real one, and when a LATER round lowers
    // the same function for real, the real body is skipped and every call in
    // the meta-JIT still lands on round N's placeholder.
    //
    // MEASURED (the fixture is tests/logos/unit_chain): a metafunction emitting
    // a call to a metafunction that was stubbed in round 0 compiled with exit 0,
    // no diagnostic, and the emitted item simply ABSENT from the archive — the
    // placeholder returned an empty ItemList and "nothing was emitted" is
    // indistinguishable from "the metaprogram chose to emit nothing". Under the
    // metajit closure prune the same program fails loudly instead (the
    // placeholder body is deleted, so the symbol is missing) — an unrelated
    // optimisation was the only thing standing between this and silence.
    //
    // So the stub-emitted names are tracked APART, and a round that lowers one
    // of them for real and is about to CALL it refuses. See the check below.
    StrSet m6_prev_stub_fns;

    lir::LProgram prog;
    // ADR 0020 wave-0: the previous iteration DEFERRED a language-item site
    // (deem over a pending container's backing). Delta-sema would skip the
    // deferring module entirely — re-run a FULL fresh sema this iteration so
    // the deferred item is revisited (the M6.1 cache-bypass precedent).
    bool retry_deferred = false;
    // Factory configs drained by the EARLY drain below (one chunk per CFG
    // hash); main()'s post-mono drain re-fires them structurally and finds
    // the chunk already emitted, so the two loops never double-generate.
    std::unordered_set<uint64_t>& early_drained_hashes = g_early_drained_hashes;
    bool any_deferral_seen = false;
    for (int iter = 0; ; ++iter) {
        auto _t = std::chrono::steady_clock::now();
        auto opts_iter = meta_opts;
        // M6.1: delta only when we have a cache to provide skipped asts'
        // state. emit_module's dispatch runs without a cache — skipping
        // asts there would lose their symbol-table + LIR contributions
        // (no install_snapshot + no bundle splice to compensate).
        if (opts.sema_cache) {
            if (retry_deferred) {
                opts_iter.cache = nullptr;
                opts_iter.delta_start_idx = 0;
                // ⚠ #62: next_delta_start is NOT advanced across this round.
                // A cache=nullptr round takes no snapshot (SemaChecker::run
                // only calls take_snapshot under `if (cache_)`), so every
                // registration this round collects — including emitted
                // `logos.gen` chunks' structs — is DISCARDED at its end.
                // Advancing next_delta_start here made the next CACHED round
                // skip those asts while installing a snapshot from BEFORE
                // this round, violating M6.1's invariant (skipped asts'
                // contributions "already in prog via keep_user_state" —
                // false for asts whose only walk was uncached). MEASURED:
                // a late-emitted chunk holding an emitted struct as a FIELD
                // froze the field as Kind::Error in the next delta round and
                // sema_abi_layout recorded {8,8} for a 72-byte struct
                // (LOGOS_VERIFY_LAYOUT abort). Leaving next_delta_start at
                // its pre-round value makes the next cached round re-walk
                // (as delta) every ast whose only walk was uncached; the
                // collect walk's ODR-equal dedup (first_struct +
                // items_equal) admits the re-walk.
                // Fresh TypePool — the previous iter's mono output holds
                // handles into the cached arena; threading it would dangle.
                m6_prev_mono_out = lir::LProgram{};
            } else {
                opts_iter.delta_start_idx = next_delta_start;
                next_delta_start = asts.size();
            }
        }
        retry_deferred = false;
        // Phase 6: metaprog dispatch loop doesn't currently thread is_lazy
        // through (no use case yet — metaprog handlers + their callees stay
        // eager regardless). Pass {} to keep the existing behaviour.
        // UnitGraph §1.2: refreshed per call, NOT copied once into meta_opts —
        // hooks append asts (and keys) between iterations, so a stale snapshot
        // would leave the newest generated chunks unattributed.
        if (opts.ast_unit_key) opts_iter.ast_unit_key = *opts.ast_unit_key;
        if (opts.ast_home) opts_iter.ast_home = *opts.ast_home;
        g_mp_node_types.clear();
        lc::g_type_slot_sink = mp_note_slot_type_;
        lc::g_type_node_sink = [&asts](const void* n, lc::TypeRef t) {
            auto* p = static_cast<const uint8_t*>(n);
            for (const auto& a : asts)
                if (auto* h = a.holder(); h && p >= h->base() && p < h->base() + h->arena().head().used) {
                    lc::TypeRef& slot = g_mp_node_types[n];
                    if (!slot || t.kind() != lc::LogosType::Kind::Error)
                        slot = t.kind() == lc::LogosType::Kind::Error ? lc::TypeRef{} : mp_adopt_(t);
                    return;
                }
        };
        lc::g_container_decl_sink = mp_note_container_;
        prog = sema_lower(asts, filenames, from_binary, opts_iter, {},
                          opts.module_ids ? *opts.module_ids : std::vector<std::string>{});
        lc::g_type_node_sink = nullptr;
        lc::g_container_decl_sink = nullptr;
        // UnitGraph §1.4: note the round's edge sources BEFORE the loop drains
        // them. This is the only program in which this round's metacall sites
        // are visible; the next sema sees the spliced items instead.
        if (opts.order_facts) opts.order_facts->note_program(prog);
        note_metaprog_impl_facts(prog);
        stat_step(_t, "sema_lower", iter);
        retry_deferred = retry_deferred || prog.has_pending() || prog.deferred_plan_work;
        report(iter == 0 ? "sema+lower" : "sema+lower (re-run)");

        // ── DRAIN FIRST, JUDGE WHAT IS LEFT ─────────────────────────────
        // The one rule, expressed by the ORDER rather than by a flag at each
        // gate: a round a producer can still advance is not judged. Everything
        // downstream of a thing that has not been produced yet is a cascade,
        // and printing it buries the real story under its consequences — which
        // is exactly what happened when the plan loop was judged mid-flight.
        // The drain below is hash-deduped, so it can only fire finitely often;
        // when it stops producing, the gate underneath speaks.
        //
        // The other gates in this file sit OUTSIDE the fixpoint (runner
        // synthesis, borrow check, the terminal re-sema after a drain round has
        // already had its turn), where no producer owes anything, so they judge
        // immediately and should.

        // ── ADR 0021: EARLY factory drain ───────────────────────────────
        // sema records a factory demand the moment anything NAMES
        // `CtrClass<CFG>` (defer_factory_backed). Historically only MONO's
        // demands were drained, in main()'s post-mono loop — so the generated
        // family landed after the last round that could have consumed it, and
        // an ITEM waiting on the family (a `deem` whose source is a family
        // handle; a signature naming one) could never resolve however many
        // times it re-lowered.
        //
        // When a site actually deferred this round, drain the pending demands
        // HERE, inside the fixpoint that discovered them: the chunk is the
        // same one main()'s drain renders, the metacall runs on the next
        // iteration through the ordinary item seam, and the waiting item
        // re-lowers with the family present. Gated on a recorded PENDING
        // so a program with nothing waiting keeps the established ordering
        // exactly; hash-deduped so main()'s later drain is a no-op for
        // anything satisfied here.
        // Sticky: once a site has deferred in THIS dispatch, keep draining
        // demands as they appear — the waiting item may need a family whose
        // demand only surfaces a round later.
        if (prog.has_pending() || prog.deferred_plan_work) any_deferral_seen = true;
        if (any_deferral_seen && !prog.factory_demands.empty()) {
            bool factory_available = false;
            for (const auto& f : prog.functions)
                if (f && logos::compiler::bare_fn_name(f.name())
                         == "__container_factory") { factory_available = true; break; }
            bool drained_now = false;
            bool drain_emitted = false;
            g_any_emitted = &drain_emitted;
            if (factory_available) {
                for (const auto& fd : prog.factory_demands) {
                    if (early_drained_hashes.count(fd.cfg_hash)) continue;
                    // No captured CFG document → leave it to main()'s drain,
                    // which owns that diagnostic.
                    std::string chunk = factory_chunk(prog, fd.cfg_hash);
                    if (chunk.empty()) continue;
                    char hex[17];
                    std::snprintf(hex, sizeof hex, "%016llx",
                                  (unsigned long long)fd.cfg_hash);
                    if (logos_emit_source(chunk.c_str())) drained_now = true;
                    early_drained_hashes.insert(fd.cfg_hash);
                    if (opts.trace || std::getenv("LOGOS_TRACE_DISPATCH"))
                        std::fprintf(stderr,
                            "metaclass: factory drained EARLY @hs_%s\n", hex);
                }
            }
            g_any_emitted = nullptr;
            // The chunk is a fresh ast: its metacall site is only visible to
            // the NEXT sema, so force another round rather than falling into
            // the break below.
            if (drained_now) continue;
        }

        // ⚠ THE DIAGNOSTIC MUST NAME THE CAUSE, NOT THE CASUALTY.
        //
        // Every fixpoint round requires the WHOLE program to type-check. So a
        // consumer of an item that needs TWO metaprogram rounds hard-errors
        // here, in round 0, before round 0's own emitted metacall has been
        // dispatched — and the error it prints is about the consumer:
        //
        //     chain.logos:32: error [fn use_beta]: unknown struct 'Beta'
        //
        // which is true and useless. `Beta` is unknown because `emit_beta!{}`
        // has not run, and nothing in that message says a metacall is pending.
        // The reader is pointed at the one item in the file that is CORRECT.
        //
        // The round's own worklist is right here, so the note is derivable, not
        // guessed. It is attached to the FAILURE only — a round that succeeds
        // says nothing, and the pending sites are the normal state mid-fixpoint.
        auto report_unexpanded = [&](const lir::LProgram& p) {
            using RT = lir::MetacallRetTag;
            size_t n = 0;
            for (const auto& s : p.metacall_sites) {
                if (s.ret_tag() != RT::ItemBlob) continue;
                if (n == 0)
                    std::fprintf(stderr,
                        "note: the errors above were produced while %d metaprogram "
                        "round(s) had already run and the program still holds "
                        "UNEXPANDED item-position metacalls. An item one of these "
                        "would emit does not exist yet, so a use of it reads as an "
                        "unknown name. The pending call is the cause; the error "
                        "names its consumer.\n", iter + 1);
                ++n;
                std::string file = s.ast_idx() < filenames.size()
                                 ? filenames[s.ast_idx()] : std::string("<unknown>");
                std::fprintf(stderr, "note:   unexpanded: %s!{...} in %s\n",
                             std::string(s.callee_name()).c_str(), file.c_str());
                if (n >= 20) {
                    std::fprintf(stderr, "note:   … and more\n");
                    break;
                }
            }
        };
        prog.print_diags(stderr);
        if (!prog.ok()) {
            // A demand this round deferred (an item-signature type no one declared: `front:
            // Option<NoSuchType>`) is the CAUSE of what it then reports — a field typed by
            // nothing reads as `_::Item` at every use. The round stops here and no later
            // round re-collects the item, so the demand is said now, not after a fixpoint
            // that never comes; without it the root error was not printed at all.
            for (const auto& pd : prog.pending)
                std::fprintf(stderr,
                    "%s:%d: error: %s is still waiting for %s — %s never produced it\n",
                    pd.file.c_str(), pd.line, pd.where.empty() ? "this program" : pd.where.c_str(),
                    pd.what.c_str(), pd.who.c_str());
            report_unexpanded(prog);
            return 1;
        }

        bool has_pending_item_mc = false;
        {
            using RT = lir::MetacallRetTag;
            for (const auto& s : prog.metacall_sites) {
                if (s.ret_tag() == RT::ItemBlob) { has_pending_item_mc = true; break; }
            }
        }
        // A target fires once: a round that re-collected an ast already
        // dispatched (fired_targets) does not run its handlers again.
        std::vector<lir_view::MetaprogTargetView> unfired_targets;
        for (const auto& t : prog.metaprog_targets)
            if (!fired_targets.count({static_cast<size_t>(t.ast_idx()),
                                      static_cast<uint32_t>(t.item_offset()), std::string(t.trigger())}))
                unfired_targets.push_back(t);
        if (unfired_targets.empty() && !has_pending_item_mc) { g_mp_resolver.reset(); break; }

        if (opts.trace || std::getenv("LOGOS_TRACE_DISPATCH")) {
            std::fprintf(stderr, "[metaprog iter %d] %zu target(s):\n",
                         iter, unfired_targets.size());
            for (auto& t : unfired_targets)
                std::fprintf(stderr, "                 - %s\n",
                             std::string(t.trigger()).c_str());
        }

        // The cursors left two UNTIMED gaps in this loop, and a gap is where a
        // cost hides from the person reading the table: `--stats` looked
        // complete while 68% of a stdlib build sat outside every label.
        stat_step(_t, "drain+site scan", iter);
        auto _t2 = std::chrono::steady_clock::now();
        // Reuse the `prog` we already lowered at the top of this iter:
        // the second sema_lower below would do identical work (same asts,
        // same opts, no global state changes between them). The dispatcher
        // loop at line ~2360 still needs metaprog_targets / handlers /
        // functions, but mono_pass consumes meta_prog and drops those
        // fields. So snapshot them now, then move-construct meta_prog
        // from prog.
        // The target/handler/site mirrors are VIEWS into the current
        // program's LIR arena. The item-macro path below REPLACES
        // meta_prog via a fresh sema_lower; without a sema cache keeping
        // the old arena alive (emit_module's stdlib build runs cache-
        // less) that reassignment frees the arena and every saved view
        // dangles — the dispatch then reads empty/garbage names. Deep-
        // copy the fields the dispatch needs into OWNED structs before
        // anything can invalidate them.
        struct OwnedHandler  { std::string trigger, hook_fn; };
        struct OwnedTarget   { size_t ast_idx; uint32_t item_offset;
                               std::string trigger, home; };
        struct OwnedItemSite { std::string thunk_source, thunk_blob, callee_name, thunk_name;
                               size_t ast_idx; uint64_t expr_offset; };
        std::vector<OwnedTarget>  saved_targets;
        std::vector<OwnedHandler> saved_handlers;
        for (const auto& t : unfired_targets) {
            saved_targets.push_back({static_cast<size_t>(t.ast_idx()),
                                     static_cast<uint32_t>(t.item_offset()),
                                     std::string(t.trigger()), std::string(t.home())});
            fired_targets.insert({saved_targets.back().ast_idx, saved_targets.back().item_offset,
                                  saved_targets.back().trigger});
        }
        unfired_targets.clear();
        for (const auto& h : prog.metaprog_handlers)
            saved_handlers.push_back({std::string(h.trigger()),
                                      std::string(h.hook_fn())});
        prog.metaprog_targets.clear();
        prog.metaprog_handlers.clear();
        auto meta_prog      = std::move(prog);
        stat_step(_t2, "meta_sema_lower", iter);
        if (!meta_prog.ok()) {
            meta_prog.print_diags(stderr);
            report_unexpanded(meta_prog);   // name the cause, not the casualty
            return 1;
        }

        std::vector<OwnedItemSite> meta_item_sites;
        {
            using RT = lir::MetacallRetTag;
            for (const auto& s : meta_prog.metacall_sites) {
                if (s.ret_tag() == RT::ItemBlob)
                    meta_item_sites.push_back({std::string(s.thunk_source()),
                                               std::string(s.thunk_blob()),
                                               std::string(s.callee_name()),
                                               std::string(s.thunk_name()),
                                               static_cast<size_t>(s.ast_idx()),
                                               static_cast<uint64_t>(s.expr_offset())});
            }
        }
        if (!meta_item_sites.empty()) {
            bool tmp_emitted = false;
            bool* prev_any = g_any_emitted;
            g_any_emitted = &tmp_emitted;
            for (const auto& s : meta_item_sites) {
                if (!s.thunk_blob.empty())
                    emit_thunk_blob(s.thunk_blob);
                else if (!s.thunk_source.empty())
                    logos_emit_source_thunk(s.thunk_source.c_str());
            }
            g_any_emitted = prev_any;
            auto resema_opts = meta_opts;
            for (const auto& s : meta_item_sites) {
                if (!s.callee_name.empty())
                    resema_opts.metaprog_keep_fns.push_back(s.callee_name);
            }
            // M6.1: bypass the cache for this re-sema. The cache snapshot
            // captured the iter-top sema where the callee bodies were
            // stubbed (not in metaprog_keep_fns); this re-sema lowers them
            // REAL. Installing the cached state would carry the stubs over
            // and cause duplicate-symbol clashes. cache=nullptr makes this
            // a full fresh sema (slow but correct). next_delta_start stays
            // at its iter-top value so the *next* iter's sema picks up
            // where iter-top left off.
            if (opts.sema_cache) {
                resema_opts.cache = nullptr;
                resema_opts.delta_start_idx = 0;
            }
            if (opts.ast_unit_key) resema_opts.ast_unit_key = *opts.ast_unit_key;  // §1.2
            if (opts.ast_home) resema_opts.ast_home = *opts.ast_home;
            meta_prog = sema_lower(asts, filenames, from_binary, resema_opts, {},
                                   opts.module_ids ? *opts.module_ids : std::vector<std::string>{});
            // §1.4 — the re-sema lowers the callee bodies REAL, so its sites
            // carry a def_source_file the stubbed iter-top sema could not.
            if (opts.order_facts) opts.order_facts->note_program(meta_prog);
            if (!meta_prog.ok()) {
                meta_prog.print_diags(stderr);
                report_unexpanded(meta_prog);   // name the cause, not the casualty
                return 1;
            }
            retry_deferred = retry_deferred || meta_prog.has_pending();
        }
        // WQL/Trama raw-text item macros: a #[token_macro] `(str) -> ItemList`
        // item callee's thunk reads its block bytes via logos_macro_arg(site,0).
        // mono_pass (below) discards macro_arg_blobs, so snapshot the handle now
        // — it stays valid because the underlying arena lives in `asts`. We
        // install g_macro_args from this snapshot around the item-thunk loop.
        auto m6_saved_macro_args = meta_prog.macro_arg_blobs;
        // Metaprog stubs (bodies the discovery pass skipped). A CONCRETE stub
        // is kept and POISONED — mlir_gen gives it a trap body — instead of
        // being dropped: dropping it dangles any caller that WAS lowered in
        // this pass, and callers exist. A `deem` item's query fn is emitted as
        // SOURCE (so it is lowered, and Canon's own compile-time queries need
        // it to be) while the container family it reads arrives as item BLOBS
        // (so it is stubbed) — the call between them has to land on a symbol.
        // A trap body is the honest one: nothing at compile time calls a
        // generated container's materializer, and if anything ever did, it
        // would abort rather than silently do nothing.
        // GENERIC stubs still go: mono instantiates from the body, and an
        // empty one has nothing to clone.
        // ── M6.3 SOUNDNESS CHECK (see m6_prev_stub_fns) ────────────────────
        // Before this round trusts "already emitted", ask the only question
        // that matters: is the compiler about to CALL a function whose body the
        // meta-JIT holds only as an earlier round's placeholder?
        //
        // Scoped to the callees actually being invoked — the item-site callees
        // and the handler hooks — deliberately. A stub that nothing calls is
        // harmless and common (a stdlib round stubs hundreds); refusing on
        // those would report a defect where there is none. What must never
        // happen is calling one.
        {
            StrSet about_to_call;
            for (const auto& s : meta_item_sites)
                if (!s.callee_name.empty()) about_to_call.insert(s.callee_name);
            for (const auto& h : saved_handlers)
                if (!h.hook_fn.empty()) about_to_call.insert(h.hook_fn);
            for (auto& f : meta_prog.functions) {
                if (!f || f.is_metaprog_stub()) continue;
                auto ln = sym::link_name(f, meta_prog.pkg_module_ids);
                if (!m6_prev_stub_fns.count(ln)) continue;
                if (!about_to_call.count(std::string(bare_fn_name(f.name())))) continue;
                std::fprintf(stderr,
                    "logosc: metaprog round %d lowered '%s' with a real body, but an "
                    "earlier round emitted it into the shared metaprog JIT as a "
                    "PLACEHOLDER (its body was skipped by discovery) and a JITDylib "
                    "cannot redefine a symbol. Calling it now would run the "
                    "placeholder — which returns nothing — and the items this "
                    "metafunction emits would be MISSING from the output with no "
                    "diagnostic.\n"
                    "  link name: %s\n"
                    "  This is the metafunction-emits-a-metacall chain (a provider "
                    "reached only in a later round). It is not supported yet; the "
                    "compile is refused rather than silently producing different "
                    "output. Define the provider so the FIRST round that lowers it "
                    "sees a use of it (e.g. call it from source), or split it into "
                    "its own module built first.\n",
                    iter, std::string(bare_fn_name(f.name())).c_str(), ln.c_str());
                return 1;
            }
        }
        for (auto& f : meta_prog.functions)
            if (f && f.is_metaprog_stub() && f.type_params().empty())
                meta_prog.poisoned_fns.insert(
                    sym::link_name(f, meta_prog.pkg_module_ids));
        // Sema's deferred calls by decl, to the link names mlir_gen's closure sees.
        auto key_deferred = [&](lir_view::FunctionView f) {
            auto it = meta_prog.metaprog_deferred_by_decl.find(f.self.addr());
            if (f && it != meta_prog.metaprog_deferred_by_decl.end())
                meta_prog.metaprog_deferred_diags[sym::link_name(f, meta_prog.pkg_module_ids)] = it->second;
        };
        for (auto& f : meta_prog.functions) key_deferred(f);
        for (auto& sd : meta_prog.structs) sd.each_method(key_deferred);
        // Record the placeholders THIS round is about to publish, so a later
        // round can tell "already emitted, body final" from "already emitted,
        // body was a placeholder". Recorded here, at the poisoning site, rather
        // than after mono: post-mono clones do not carry IS_METAPROG_STUB, so
        // reading it there would find nothing and the check would be a no-op
        // that looks like a pass.
        for (const auto& n : meta_prog.poisoned_fns) m6_prev_stub_fns.insert(n);
        meta_prog.functions.erase(
            std::remove_if(meta_prog.functions.begin(), meta_prog.functions.end(),
                [](const auto& f) {
                    return f.is_metaprog_stub() && !f.type_params().empty();
                }),
            meta_prog.functions.end());
        // Pass binary_symbols through so the metaprog JIT's mlir_gen skips
        // body emission for fns already provided by the JIT's archive
        // generators (resolved via build_jit_from_module's archive_paths).
        meta_prog.binary_symbols = opts.binary_symbols;
        // M6.3: extend binary_symbols with the names already emitted by
        // prior iters' mlir_gen. mlir_gen will forward-declare these but
        // skip body emission — the bodies live in m6_meta_jit (from those
        // prior iters' addModule calls) and resolve through ORC's
        // existing JITDylib at link time.
        for (auto& n : m6_prev_emitted_fns) meta_prog.binary_symbols.emplace(n);
        stat_step(_t2, "meta item-sites + re-sema", iter);
        auto _t3 = std::chrono::steady_clock::now();
        {
            // M6.2: thread prev iter's mono output for incremental clone.
            // ONLY when the sema cache provides shared TypePool + pools
            // across iters — without that (emit_module's stdlib build runs
            // without a cache), each iter's prog has a fresh TypePool and
            // prev_out's mirror_ptr_ values reference iter N-1's now-
            // dead arena.
            MonoOpts mopts_iter;
            mopts_iter.metaprog_round = true;
            mopts_iter.oracle_out = &g_mp_oracle;   // ADR 0059 R1a: the round's type queries
            if (opts.sema_cache) {
                mopts_iter.prev_out = std::move(m6_prev_mono_out);
            }
            meta_prog = mono_pass(std::move(meta_prog), std::move(mopts_iter));
        }
        stat_step(_t3, "mono", iter);
        if (!meta_prog.ok()) { meta_prog.print_diags(stderr); return 1; }

        mlir::MLIRContext meta_mlir_ctx(logos::compiler::mlir_multithreading()
                                            ? mlir::MLIRContext::Threading::ENABLED
                                            : mlir::MLIRContext::Threading::DISABLED);
        meta_mlir_ctx.getOrLoadDialect<mlir::func::FuncDialect>();
        meta_mlir_ctx.getOrLoadDialect<mlir::arith::ArithDialect>();
        meta_mlir_ctx.getOrLoadDialect<mlir::scf::SCFDialect>();
        meta_mlir_ctx.getOrLoadDialect<mlir::cf::ControlFlowDialect>();
        meta_mlir_ctx.getOrLoadDialect<mlir::LLVM::LLVMDialect>();
        // #61: metaprog_round = true — this JIT gen sees a SNAPSHOT of the program
        // taken before the metaprog has finished emitting items, so a user struct
        // whose field type is still an unresolved projection is deferred to a
        // later round rather than refused. The FINAL gen (compile_pipeline.cpp)
        // passes false and refuses exactly as before.
        // The roots of the JIT closure below: mlir_gen emits only the bodies
        // they reach, so the closure has nothing left to delete.
        // A hook is named bare; its root is the link name of the function the
        // hook loop below looks up (the first whose bare name matches).
        std::vector<std::string> jit_roots;
        for (const auto& site : meta_item_sites) jit_roots.push_back(site.thunk_name);
        for (const auto& mh : saved_handlers) {
            std::string root = mh.hook_fn;
            for (const auto& f : meta_prog.functions)
                if (f && bare_fn_name(f.name()) == mh.hook_fn) {
                    root = sym::link_name(f, meta_prog.pkg_module_ids);
                    break;
                }
            jit_roots.push_back(std::move(root));
        }
        const bool no_prune = [] {
            const char* off = std::getenv("LOGOS_METAJIT_NO_PRUNE");
            return off && off[0] && off[0] != '0';
        }();
        auto meta_mlir = mlir_gen(meta_mlir_ctx, meta_prog, false, {}, true, false, {}, -1, 1,
                                  /*metaprog_round=*/true, no_prune ? nullptr : &jit_roots);
        stat_step(_t3, "mlir_gen", iter);
        // Borrow check, before anything runs. A body the JIT will run is checked
        // here; any other is left to the final check, which checks it in the
        // program it ships in: a declared function (not a mono instance) of a
        // file the final pass compiles. The rest are checked here too.
        {
            StrSet emitted;
            if (meta_mlir)
                for (auto f : meta_mlir->getOps<mlir::func::FuncOp>())
                    if (!f.isExternal()) emitted.insert(f.getName().str());
            const auto& pkg_ids = meta_prog.pkg_module_ids;
            auto defer = [&](lir_view::FunctionView fn) {
                return meta_mlir && fn.origin().empty() &&
                       !opts.round_only_files.count(std::string(fn.source_file())) &&
                       !emitted.count(sym::link_name(fn, pkg_ids));
            };
            meta_prog = borrow_check(std::move(meta_prog), false, defer);
            stat_step(_t3, "borrow", iter);
            if (!meta_prog.ok()) { meta_prog.print_diags(stderr); return 1; }
        }
        if (!meta_mlir) { std::fprintf(stderr, "logosc: metaprog MLIR gen failed\n"); return 1; }
        // M6.3: record functions emitted by THIS iter's mlir_gen so the
        // next iter's binary_symbols extension covers them. "Emitted"
        // means name is in prog.functions / struct.methods AND NOT in
        // the current binary_symbols set (which already excludes them).
        // Module system: track the QUALIFIED LINK names (the same form mlir_gen
        // emits + is_binary_skip checks) via the single shared sym::link_name —
        // else methods (qualified at emission) desync from the bare tracking and
        // get re-emitted across iters → ORC duplicate-definition.
        for (auto& fp : meta_prog.functions) {
            if (!fp) continue;
            auto ln = sym::link_name(fp, meta_prog.pkg_module_ids);
            if (!meta_prog.binary_symbols.has(ln))
                m6_prev_emitted_fns.insert(std::move(ln));
        }
        for (auto& sd : meta_prog.structs) {
            sd.each_method([&](lir_view::FunctionView m) {
                if (!m) return;
                auto ln = sym::link_name(m, meta_prog.pkg_module_ids);
                if (!meta_prog.binary_symbols.has(ln))
                    m6_prev_emitted_fns.insert(std::move(ln));
            });
        }
        if (!lower_mlir_to_llvm_dialect(*meta_mlir)) {
            std::fprintf(stderr, "logosc: metaprog MLIR lowering failed\n"); return 1;
        }
        stat_step(_t3, "mlir->llvm", iter);
        mlir::registerBuiltinDialectTranslation(meta_mlir_ctx);
        mlir::registerLLVMDialectTranslation(meta_mlir_ctx);
        // M6.3: heap-allocated LLVMContext so we can move ownership into
        // m6_meta_jit's ORC ThreadSafeModule without round-tripping the IR
        // through textual form (as build_jit_from_module does for the
        // const& Module case).
        auto meta_llvm_ctx_ptr = std::make_unique<llvm::LLVMContext>();
        auto meta_llvm = mlir::translateModuleToLLVMIR(*meta_mlir, *meta_llvm_ctx_ptr);
        if (!meta_llvm) { std::fprintf(stderr, "logosc: metaprog LLVM IR translate failed\n"); return 1; }
        stat_step(_t3, "llvm_ir", iter);
        logos::compat::set_default_target_triple(*meta_llvm);
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();   // inline asm (asm!) is parsed by the object streamer

        // M6.3: build JIT on first iter (bind externs + add module), reuse
        // on subsequent iters (just add module). The delta module's forward-
        // declared symbols resolve against prior iters' modules via ORC.
        if (!m6_meta_jit) {
            m6_meta_jit = std::make_unique<logos::jit::Jit>();
            if (!m6_meta_jit->init()) {
                std::fprintf(stderr, "logosc-metaprog: jit init: %s\n",
                             m6_meta_jit->error_str().c_str());
                return 1;
            }
            if (!m6_meta_jit->enable_process_symbols()) {
                std::fprintf(stderr, "logosc-metaprog: enable_process_symbols: %s\n",
                             m6_meta_jit->error_str().c_str());
                return 1;
            }
            for (const auto& p : opts.archive_paths) {
                if (!m6_meta_jit->add_static_archive(p)) {
                    std::fprintf(stderr, "logosc-metaprog: add_static_archive(%s): %s\n",
                                 p.c_str(), m6_meta_jit->error_str().c_str());
                    // Non-fatal (matches build_jit_from_module).
                }
            }
            // The canonical extern set (shared with the compile-mode
            // metacall JIT — see bind_metaprog_host_externs). Includes the
            // per-site macro-arg accessor for #[token_macro] item thunks
            // (g_macro_args is set around the item-thunk loop below) and
            // the rule-IR handoff.
            if (!bind_metaprog_host_externs(*m6_meta_jit, "meta_jit")) return 1;
        }
        // ── ONLY WHAT THE METAPROGRAMS CAN REACH ─────────────────────────
        // MEASURED: of 5 758 defined functions in this module, the thunks and
        // hooks can reach 473 — 8.2%. ORC compiles a module as ONE unit, so
        // "lazy" here means "once, but all of it": the other 91.8% were compiled
        // to machine code that nothing could ever call, and that was 68% of the
        // whole stdlib `mem` build. It is also why the JIT's symbol set matched
        // the AOT archive's exactly — both were handed the same program, because
        // neither was ever narrowed.
        //
        // The closure is deliberately an OVER-approximation. Direct calls, any
        // Function appearing as an instruction operand (fn pointers, trait
        // objects), and any Function reachable through a GLOBAL INITIALIZER —
        // that last one is what a vtable looks like at this level, and missing
        // it would turn a dispatch into "symbol not found" at run time. An
        // over-approximation costs compile time; an under-approximation is a
        // failure, so the bias is not symmetric and neither is the rule.
        {
            std::unordered_set<const llvm::Function*> reach;
            std::vector<const llvm::Function*> work;
            std::function<void(const llvm::Constant*)> scan_const =
                [&](const llvm::Constant* C) {
                    if (!C) return;
                    if (auto* F = llvm::dyn_cast<llvm::Function>(C)) {
                        if (!F->isDeclaration() && reach.insert(F).second) work.push_back(F);
                        return;
                    }
                    for (const llvm::Use& U : C->operands())
                        if (auto* K = llvm::dyn_cast<llvm::Constant>(U.get())) scan_const(K);
                };
            auto push_named = [&](const std::string& n) {
                if (n.empty()) return;
                if (auto* F = meta_llvm->getFunction(n)) { scan_const(F); return; }
                for (auto& F : *meta_llvm)
                    if (!F.isDeclaration() && F.getName().contains(n)) { scan_const(&F); return; }
            };
            for (const auto& n : jit_roots) push_named(n);
            const int64_t roots = (int64_t)reach.size();
            // Every global's initializer is scanned up front: a vtable entry is
            // reachable the moment the global is, and proving WHICH globals the
            // closure touches costs more than scanning them all.
            for (auto& G : meta_llvm->globals())
                if (G.hasInitializer()) scan_const(G.getInitializer());
            while (!work.empty()) {
                const llvm::Function* F = work.back(); work.pop_back();
                for (auto& BB : *F)
                    for (auto& I : BB)
                        for (auto& Op : I.operands())
                            if (auto* K = llvm::dyn_cast<llvm::Constant>(Op.get())) scan_const(K);
            }
            int64_t defined = 0, pruned = 0;
            for (auto& F : *meta_llvm) if (!F.isDeclaration()) ++defined;
            // Drop the BODY, keep the declaration. If the closure were ever
            // wrong, the failure is a loud "symbol not found" at lookup, not a
            // silently different answer — the honest direction for a guess.
            if (!no_prune) {
                for (auto& F : *meta_llvm)
                    if (!F.isDeclaration() && !reach.count(&F)) { F.deleteBody(); ++pruned; }
            }
            if (stats) {
                stats->add_count("  metajit: defined fns", defined, iter);
                stats->add_count("  metajit: REACHABLE", (int64_t)reach.size(), iter);
                stats->add_count("  metajit: roots", roots, iter);
                stats->add_count("  metajit: PRUNED bodies", pruned, iter);
            }
        }
        // WHAT is about to be compiled. ORC's LLJIT adds a module as ONE
        // materialization unit, so the first lookup of ANY symbol compiles the
        // WHOLE module — single-threaded, because LLJITBuilder is created with
        // defaults and nothing calls setNumCompileThreads. These two counts say
        // whether the 4 minutes are "a huge module" or "a small module compiled
        // pathologically", and those have opposite fixes.
        if (stats) {
            int64_t fns = 0, defs = 0, bbs = 0;
            for (auto& F : *meta_llvm) {
                ++fns;
                if (!F.isDeclaration()) { ++defs; bbs += (int64_t)F.size(); }
            }
            stats->add_count("  meta module: fns", fns, iter);
            stats->add_count("  meta module: DEFINED fns", defs, iter);
            stats->add_count("  meta module: basic blocks", bbs, iter);
        }
        for (auto& G : meta_llvm->globals()) {
            if (G.isDeclaration() || !G.hasExternalLinkage()) continue;
            std::string gn = G.getName().str();
            if (m6_prev_jit_globals.count(gn)) {
                G.setInitializer(nullptr);
                G.setComdat(nullptr);
            } else {
                m6_prev_jit_globals.insert(std::move(gn));
            }
        }
        if (!m6_meta_jit->add_module(std::move(meta_llvm), std::move(meta_llvm_ctx_ptr))) {
            std::fprintf(stderr, "logosc-metaprog: jit add_module: %s\n",
                         m6_meta_jit->error_str().c_str());
            return 1;
        }
        stat_step(_t3, "jit_build", iter);

        report("metaprog jit");

        bool any_emitted = false;
        g_any_emitted = &any_emitted;
        std::vector<std::string> hook_diags;
        g_metaprog_diags = &hook_diags;
        // M6.3: alias to keep downstream lookups (meta_jit->lookup) reading
        // from the persistent jit.
        auto& meta_jit = m6_meta_jit;
        // ADR 0059 R1a: the round's type queries read this program until the round ends.
        struct MpRoundGuard {
            ~MpRoundGuard() { g_mp_prog = nullptr; g_mp_oracle.reset(); g_mp_resolver.reset(); g_mp_node_types.clear(); }
        } _mp_round;
        g_mp_prog = &meta_prog;

        // Use the saved targets/handlers (snapshotted from prog above)
        // because mono_pass dropped them from meta_prog. meta_prog.functions
        // is preserved through mono (names match prog's pre-mono names for
        // free fns; mono just renames mangled instances).
        for (const auto& tgt : saved_targets) {
            // Route oview_module_ast at this trigger's ast (handler may
            // be in a sibling module — emit_module case dispatches across
            // multiple non-binary asts in one pass). Restored after the
            // inner per-handler loop.
            auto saved_root = g_user_root_idx;
            g_user_root_idx = tgt.ast_idx;
            bool any_handler = false;
            std::string tgt_trigger(tgt.trigger);
            for (const auto& mh : saved_handlers) {
                if (mh.trigger != tgt_trigger) continue;
                any_handler = true;
                std::string mh_hook_fn(mh.hook_fn);
                std::string lookup_name = mh_hook_fn;
                for (const auto& f : meta_prog.functions) {
                    if (bare_fn_name(f.name()) == mh_hook_fn) {
                        lookup_name = std::string(f.name());
                        break;
                    }
                }
                auto* sym = meta_jit->lookup(lookup_name);
                if (!sym) {
                    std::fprintf(stderr, "logosc: metaprog hook lookup '%s': %s\n",
                                 lookup_name.c_str(), meta_jit->error_str().c_str());
                    g_user_root_idx = saved_root;
                    return 1;
                }
                g_current_hook_name = mh_hook_fn.c_str();
                UnitScopeReset _unit_scope;   // UnitGraph §1.2
                {
                    int line = 0;
                    std::string target_name;
                    if (tgt.ast_idx < asts.size()) {
                        auto* h    = asts[tgt.ast_idx].holder();
                        auto tom   = writ::TinyMapView(
                                        writ::arena_offset_t(tgt.item_offset), h);
                        auto av = tom.get(ast::SRC_LINE.code);
                        if (!av.is_null() && av.is_value())
                            line = static_cast<int>(av.as_value<uint32_t>());
                        auto nm_av = tom.get(ast::NAME.code);
                        if (!nm_av.is_null()) {
                            auto sv = writ::StringView(
                                nm_av, h).view();
                            target_name = std::string(sv);
                        }
                    }
                    g_current_emit_ctx = EmitProvenance{
                        tgt.ast_idx < filenames.size() ? filenames[tgt.ast_idx] : std::string{},
                        line, mh_hook_fn, tgt_trigger, target_name, iter,
                    };
                    g_current_emit_ctx_valid = true;
                }
                const size_t emitted_from = asts.size();
                {
                    MpTargetScope _mp_target(tgt.item_offset);
                    const std::string where = ct_site_where(asts, filenames, tgt.ast_idx, tgt.item_offset);
                    CtTrap trap;
                    if (sigsetjmp(trap.jb, 1)) {
                        std::fprintf(stderr, "%s: error: the metaprogram hook `%s` stopped on %s (signal %d)\n",
                                     where.c_str(), mh_hook_fn.c_str(), CtTrap::what(CtTrap::sig), int(CtTrap::sig));
                        g_user_root_idx = saved_root;
                        return 1;
                    }
                    trap.arm();
                    reinterpret_cast<void (*)(uint32_t)>(sym)(tgt.item_offset);
                }
                // What a block-local target's handler emits belongs to its block.
                if (opts.ast_home && !tgt.home.empty() && asts.size() > emitted_from) {
                    opts.ast_home->resize(asts.size());
                    for (size_t i = emitted_from; i < asts.size(); ++i) (*opts.ast_home)[i] = tgt.home;
                }
                g_current_emit_ctx_valid = false;
                g_current_hook_name = nullptr;
            }
            g_user_root_idx = saved_root;
            if (!any_handler) {
                std::fprintf(stderr,
                    "logosc: internal: no handler for trigger '%s'\n",
                    tgt_trigger.c_str());
                return 1;
            }
        }
        if (!hook_diags.empty()) {
            for (const auto& d : hook_diags)
                std::fprintf(stderr, "error: %s\n", d.c_str());
            return 1;
        }

        // Publish this iter's per-site arg-blob table so raw-text item macro
        // thunks (#[token_macro] `(str) -> ItemList`) can resolve their block
        // bytes via logos_macro_arg(site, 0). Cleared right after the loop.
        g_macro_args = &m6_saved_macro_args;
        struct M6MacroArgsGuard {
            // The rule-IR docs are handed to handlers as raw pointers; they die with
            // the dispatch loop, exactly like the macro-arg blobs.
            ~M6MacroArgsGuard() { g_macro_args = nullptr; logos::compiler::rule_ir::clear(); }
        } m6_macro_args_guard;
        // ⚠ THE LAST UNTIMED STRETCH, and it holds most of the build. Each ITEM
        // site is a container / mapping / fn-macro declaration; the lookup below
        // is what MATERIALIZES its thunk in the ORC JIT — compilation there is
        // LAZY, so `jit_build` measuring 8 ms says nothing about the cost of
        // actually running these, and measuring the constructor measured
        // nothing while looking convincing. Timed as one phase PLUS a site
        // count, because "many sites" and "slow sites" are different problems
        // with different fixes and a duration alone cannot tell them apart.
        auto _t_items = std::chrono::steady_clock::now();
        int64_t _n_item_sites = 0;
        for (const auto& site : meta_item_sites) {
            ++_n_item_sites;
            if (site.thunk_source.empty() && site.thunk_blob.empty()) continue;
            if (site.ast_idx >= asts.size()) continue;
            // Split the two halves: ORC materialization (compiling whatever the
            // thunk transitively reaches, which for a stdlib-spanning metaprog
            // module can be almost everything) versus the metaprogram's own
            // execution. They are adjacent and were being reported as one
            // number, and they have completely different fixes — one is a
            // caching/scoping problem, the other is generated-code speed.
            auto _t_lookup = std::chrono::steady_clock::now();
            auto* sym = meta_jit->lookup(std::string(site.thunk_name));
            if (stats)
                stats->add(std::string("    lookup: ") + std::string(site.callee_name),
                           std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - _t_lookup).count(), iter);
            auto _t_run = std::chrono::steady_clock::now();
            UnitScopeReset _unit_scope;   // UnitGraph §1.2
            struct RunTimer {
                logos::compiler::CompileStats* st; std::string label; int it;
                std::chrono::steady_clock::time_point t0;
                ~RunTimer() {
                    if (!st) return;
                    st->add(label, std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - t0).count(), it);
                }
            } _run_timer{stats, std::string("    run:    ") + std::string(site.callee_name),
                         iter, _t_run};
            if (!sym) {
                // Sites are re-collected by THIS iteration's sema, so the
                // thunk must be in this iteration's JIT module — a lookup
                // miss is a materialization failure. Silently skipping it
                // leaves the item un-flipped forever: the loop exits on
                // !any_emitted with the item still pending and every fn of
                // its module demoted to a trap stub in the final program.
                std::fprintf(stderr,
                    "logosc: metaprog item-thunk lookup '%s' (%s): %s\n",
                    std::string(site.thunk_name).c_str(),
                    std::string(site.callee_name).c_str(),
                    meta_jit->error_str().c_str());
                return 1;
            }
            // Route oview_module_ast at the TRIGGER module's ast for the
            // handler run (mirrors the derive dispatch above). Single-
            // program builds got this for free (entry idx == the one user
            // module); emit_module passes the -1 sentinel, which reads as
            // a null OView inside the hook and crashes reflection.
            auto saved_root = g_user_root_idx;
            g_user_root_idx = site.ast_idx;
            // Site provenance for the thunk run: handler/walker `error()`
            // calls (the whole deem diagnostic surface) prefix `<file>:<line>`
            // from this — the item's own SRC_LINE, not whatever fn sema last
            // visited.
            {
                int line = 0;
                auto* ph = asts[site.ast_idx].holder();
                auto ptom = logos::writ::TinyMapView(
                    logos::writ::arena_offset_t(site.expr_offset), ph);
                auto av = ptom.get(logos::compiler::ast::SRC_LINE.code);
                if (!av.is_null() && av.is_value())
                    line = static_cast<int>(av.as_value<uint32_t>());
                g_current_emit_ctx = EmitProvenance{
                    site.ast_idx < filenames.size() ? filenames[site.ast_idx]
                                                    : std::string{},
                    line, site.callee_name, std::string{}, std::string{}, iter,
                };
                g_current_emit_ctx_valid = true;
            }
            {
                MpTargetScope _mp_target(site.expr_offset);
                const std::string where = ct_site_where(asts, filenames, site.ast_idx, site.expr_offset);
                CtTrap trap;
                if (sigsetjmp(trap.jb, 1)) {
                    std::fprintf(stderr, "%s: error: the compile-time run of `%s` stopped on %s (signal %d)\n",
                                 where.c_str(), std::string(site.callee_name).c_str(), CtTrap::what(CtTrap::sig),
                                 int(CtTrap::sig));
                    g_user_root_idx = saved_root;
                    return 1;
                }
                trap.arm();
                reinterpret_cast<void (*)()>(sym)();
            }
            g_current_emit_ctx_valid = false;
            g_user_root_idx = saved_root;
            auto& doc = asts[site.ast_idx];
            auto* h    = doc.holder();
            auto tom  = logos::writ::TinyMapView(logos::writ::arena_offset_t(site.expr_offset), h);
            // Same DONE-marker selection as the compile-mode loop: a consumed
            // MAPPING keeps its identity (MAPPING_DEF_DONE) so a consumer
            // compiling against this archive can register its rules for
            // cross-module fusion (ADR 0016).
            int32_t done_code2 = ast::METACALL_ITEM_DONE.code;
            {
                auto cav = tom.get(ast::CODE.code);
                if (!cav.is_null() && cav.is_value()) {
                    int32_t cur = cav.as_value<int32_t>();
                    if (cur == ast::FN_MACRO_CALL_ITEM.code
                        || cur == ast::DEEM_DEF.code)
                        done_code2 = ast::FN_MACRO_CALL_ITEM_DONE.code;
                    if (cur == ast::MAPPING_DEF.code)
                        done_code2 = ast::MAPPING_DEF_DONE.code;
                    if (cur == ast::CONTAINER_DEF.code)
                        done_code2 = ast::CONTAINER_DEF_DONE.code;
                }
            }
            if (auto r = tom.put(
                    ast::CODE.code,
                    writ::AnyVal::from_value<int32_t>(done_code2)
                    ); !r) {
                std::fprintf(stderr,
                    "logosc: metacall item-splice (loop): CODE put failed\n");
                return 1;
            }
        }
        stat_step(_t_items, "item-site JIT+run", iter);
        if (stats) stats->add_count("  (item-site COUNT)", _n_item_sites, iter);
        // Raw-text item-macro thunks (#[token_macro] — wql!/trama!) report
        // diagnostics through the same `error()` channel as metaprog hooks;
        // hook_diags was drained (and required empty) after the hook loop
        // above, so anything here came from THESE thunks. Fail the compile.
        if (!hook_diags.empty()) {
            for (const auto& d : hook_diags)
                std::fprintf(stderr, "error: %s\n", d.c_str());
            return 1;
        }

        if (!any_emitted) break;
        if (iter + 1 >= kMaxMetaprogIters) {
            std::fprintf(stderr,
                "logosc: metaprog loop did not converge in %d iterations\n",
                kMaxMetaprogIters);
            return 1;
        }
        // M6.2: save mono output for next iter's incremental mono. Done
        // at end of iter (after hook dispatch read meta_prog.functions
        // for the JIT lookup). Move is safe: meta_prog/JIT are torn down
        // when this iter scope exits anyway.
        m6_prev_mono_out = std::move(meta_prog);
    }
    return 0;
}

} // namespace logos::compiler

// ADR 0045 R6: each line of the `suffix` members of every `*.a` in `dirs`, then of `files`.
static void for_each_abi_line(const std::vector<std::string>& dirs, const std::vector<std::string>& files,
                              const std::string& suffix, const std::function<void(std::string_view)>& on_line) {
    std::vector<std::string> archives;
    for (const auto& d : dirs) {
        std::vector<std::string> in;
        std::error_code ec;
        for (auto& e : std::filesystem::directory_iterator(d, ec))
            if (e.path().extension() == ".a") in.push_back(e.path().string());
        std::sort(in.begin(), in.end());
        archives.insert(archives.end(), in.begin(), in.end());
    }
    archives.insert(archives.end(), files.begin(), files.end());
    for (const auto& a : archives)
        for (std::string_view m : logos::compiler::archive_abi_members(a, suffix))
            while (!m.empty()) {
                const size_t nl = m.find('\n');
                if (nl != 0) on_line(m.substr(0, nl));
                m.remove_prefix(nl == m.npos ? m.size() : nl + 1);
            }
}

// ── ABI spec emitter (`--emit-abi`) ──────────────────────────────────────────
// Emit the compiler's binary-ABI surface as a canonical, one-record-per-line,
// lexically-sorted spec so its git history IS the ABI changelog and a semantic
// differ (abi-analyze) can pair records by key. Record = "<cat>\t<key>[\t<detail>]".
// Categories grow incrementally; v1 covers:
//   schema <name> <ver>   serialization-format versions (compiled-in)   [cat 5]
//   sym    <mangled>      stdlib exported symbol (mangling encodes sig)  [cat 1]
// A removed `sym` line = ABI break (consumer can't link it); an added one is
// compatible. Type layouts (cat 2) + vtables (cat 3) + C++ boundary structs
// (cat 4) are appended in later steps.
static int emit_abi_spec(const std::vector<std::string>& lib_dirs,
                         const std::vector<std::string>& lib_files,
                         const std::string& out_path) {
    std::set<std::string> records;
    // cat 5: serialization-format versions (single source: these constants).
    records.insert("schema\twrit0_format\t3");
    records.insert("schema\tlir_arena_root\t"
        + std::to_string(logos::writ::lir_arena_root::CURRENT_VERSION));

    // cat 4: layout of the Writ types the compiler bakes into binary artifacts
    // (the .writ0 / LIR-blob / arena format). A size/alignment change to any of
    // these breaks every previously-written blob — record sizeof+alignof so the
    // analyzer flags it. logosc links Writ, so it emits these directly (no
    // separate offsetof tool). "everything from Writ the compiler uses" = the
    // value encodings, headers, in-arena container headers, and table entries that
    // define the on-disk format.
    {
#define LOGOS_ABI_TYPE(T) records.insert("type\t" #T "\tsize=" \
        + std::to_string(sizeof(T)) + " align=" + std::to_string(alignof(T)))
        LOGOS_ABI_TYPE(logos::writ::AnyVal);          // the 8-byte tagged value word
        LOGOS_ABI_TYPE(logos::writ::ExternalRef);     // decoded cross-arena (arena_id, obj_id)
        LOGOS_ABI_TYPE(logos::writ::TypeTag);         // per-object in-arena tag
        LOGOS_ABI_TYPE(logos::writ::DocumentHeader);  // blob root header
        LOGOS_ABI_TYPE(logos::writ::Chunk);           // arena chunk header
        LOGOS_ABI_TYPE(logos::writ::ArenaString);     // in-arena string header
        LOGOS_ABI_TYPE(logos::writ::ObjectArray);     // in-arena array header
        LOGOS_ABI_TYPE(logos::writ::ObjectMap);       // in-arena map header
        LOGOS_ABI_TYPE(logos::writ::TinyObjectMap);   // in-arena tiny-map (schema objects)
        LOGOS_ABI_TYPE(logos::writ::MapEntry);        // map slot layout
        LOGOS_ABI_TYPE(logos::writ::ImportEntry);     // .imp table entry
#undef LOGOS_ABI_TYPE
        // Field offsets for the public-field format structs — a reorder at
        // constant size (invisible to size/align) is caught here. The container
        // headers (AnyVal/ObjectMap/…) have private members so offsetof can't
        // reach them; their size/align above is their load-bearing invariant.
        auto off_rec = [&](const char* name, const std::string& fields) {
            records.insert("type\t" + std::string(name) + "::offsets\t[" + fields + "]");
        };
        off_rec("logos::writ::ExternalRef",
            "aid@" + std::to_string(offsetof(logos::writ::ExternalRef, aid)) +
            ",oid@" + std::to_string(offsetof(logos::writ::ExternalRef, oid)));
        off_rec("logos::writ::DocumentHeader",
            "root@" + std::to_string(offsetof(logos::writ::DocumentHeader, root)));
        off_rec("logos::writ::MapEntry",
            "key@" + std::to_string(offsetof(logos::writ::MapEntry, key)) +
            ",val@" + std::to_string(offsetof(logos::writ::MapEntry, val)));
    }

    // Public-symbol allowlist: emit_module wrote a `.abi-pub` member into
    // each stdlib archive listing the mangled link-symbol of every PUBLIC item
    // (pub fn / pub method + their monomorphised instances), named by the SAME
    // canonical mangler (sym::link_name) that codegen uses — so these match `nm`
    // byte-for-byte. We SCOPE the `sym` records to this set: module-PRIVATE fns
    // get EXTERNAL linkage in Logos, so without this filter the spec tracks
    // internal helpers and a private-helper refactor reads as an ABI break.
    // Layouts/vtables/writ-types/schemas (cat 2/3/4/5) are already curated —
    // untouched. If no member is found (e.g. an old build tree), the set stays
    // empty and we fall back to recording ALL external symbols (fail-open: never
    // silently drop a public symbol because a member is missing).
    std::set<std::string> pub_syms;
    for_each_abi_line(lib_dirs, lib_files, ".abi-pub", [&](std::string_view sv) { pub_syms.emplace(sv); });
    const bool have_pub_allowlist = !pub_syms.empty();

    // cat 1: stdlib exported symbols. nm -p (no sort — we sort canonically via
    // the set). The mangled name encodes the signature, so a removal/signature
    // change surfaces as a dropped line. Scoped to the PUBLIC allowlist above.
    auto add_syms = [&](const std::string& cmd) {
        FILE* pipe = ::popen(cmd.c_str(), "r");
        if (!pipe) return;
        logos::compiler::for_each_line(pipe, [&](std::string_view sv) {
            while (!sv.empty() && (sv.back()==' '||sv.back()=='\t')) sv.remove_suffix(1);
            // Skip archive/path lines and assembler-local labels (.L.str, .Ltmp):
            // the ABI surface is the EXTERNAL defined symbols a consumer links.
            // Also skip `_binary_*` ld embedding markers (start/end/size for the
            // embedded .writ0): their names encode the /tmp emit PATH, so they
            // are build-location-dependent — not a portable ABI record.
            if (sv.empty() || sv.front() == '/' || sv.front() == '.'
                || sv.rfind("_binary_", 0) == 0)
                return true;
            // Public-scope filter: keep only symbols on the pub allowlist. When
            // no allowlist was found, keep everything (fail-open).
            if (have_pub_allowlist && !pub_syms.count(std::string(sv)))
                return true;
            records.insert("sym\t" + std::string(sv));
            return true;
        });
        ::pclose(pipe);
    };
    // --extern-only: external (global) defined symbols = the link-time ABI.
    // Scope to liblogos-*.a (the Logos stdlib). The liblstdlib_* support libs
    // (rt/fibers — runtime) belong to cat 4 (C++ boundary, handled separately)
    // and vendored liburing is a dep's ABI, not Logos's — both excluded here.
    for (const auto& d : lib_dirs)
        add_syms("nm --defined-only --extern-only -p -j " + d + "/liblogos-*.a 2>/dev/null");
    for (const auto& f : lib_files)
        add_syms("nm --defined-only --extern-only -p -j " + f + " 2>/dev/null");

    // cat 2 (Logos type layouts) + cat 3 (vtables): merge the `.abi-layout`
    // members emit_module wrote into the stdlib archives (it has the decl
    // views post-sema; --emit-abi does not). Each line is already a canonical
    // record, so just fold it into the set.
    for_each_abi_line(lib_dirs, {}, ".abi-layout", [&](std::string_view sv) { records.emplace(sv); });

    FILE* out = out_path.empty() ? stdout : std::fopen(out_path.c_str(), "w");
    if (!out) {
        std::fprintf(stderr, "logosc: --emit-abi: cannot open '%s'\n", out_path.c_str());
        return 1;
    }
    std::fprintf(out, "# Logos ABI spec — generated by `logosc --emit-abi`; DO NOT EDIT.\n");
    std::fprintf(out, "# git history of this file IS the ABI changelog; analyze with abi-analyze.\n");
    std::fprintf(out, "# record = <category>\\t<key>[\\t<detail>], one per line, lexically sorted.\n");
    for (const auto& r : records) std::fprintf(out, "%s\n", r.c_str());
    if (out != stdout) std::fclose(out);
    return 0;
}

// ── ABI closure check (`--abi-closure [--abi-exempt <file>]`) ────────────────
// THE DEFECT: the recorded set is not CLOSED. `logos.mem.deem.QEnv` is recorded
// with `f_ptrs:[fn(&[RtVal]) -> RtVal; 8]`, but `RtVal` — a `pub enum`, the
// entire UDF/UDA registration surface — has no record, because the deem policy
// admits five names by ALLOWLIST and nothing checks that an admitted type only
// names admitted types. Consequence, measured: building an extra arm into
// `RtVal` produced a byte-identical spec and `--abi-diff` answered
// ABI-PRESERVING. A recorded type may name an unrecorded one and the spec's own
// gate cannot see it.
//
// The check is DERIVED, not listed. emit_module walks the structured TypeRefs
// each record was built from and writes `ref`/`decl` lines to a `.abi-closure`
// member; here they are merged — exactly as `--emit-abi` merges `.abi-layout`,
// and for the same reason: only the merged view knows every record, so only it
// can say a referenced type has none. Every unrecorded referent is a violation
// unless an exemption names it AND states the reason the emitter computed. An
// exemption whose reason no longer matches, or that matches no violation at
// all, FAILS — so an exemption cannot outlive its cause, and a walk that
// silently stops reaching (the way this check would otherwise lie) turns every
// exemption stale and fails loudly instead of passing green.
//
// Exit 0 = closed (modulo live exemptions), 1 = violations, 2 = usage/IO error.
static int abi_closure(const std::vector<std::string>& lib_dirs,
                       const std::vector<std::string>& lib_files,
                       const std::string& exempt_path) {
    struct Ref { std::string referrer, site, target; };
    std::set<std::string> records;                    // keys with a type/vtable record
    std::map<std::string, std::string> decl_reason;   // pkg.name -> emitter's reason
    std::set<std::string> ref_keys;                   // dedup: referrer\tsite\ttarget
    std::vector<Ref> refs;

    // Record KEYS come from the same `.abi-layout` members --emit-abi merges,
    // so "has a record" here means exactly "appears in abi/logos.abi".
    auto load_layout = [&] {
        for_each_abi_line(lib_dirs, lib_files, ".abi-layout", [&](std::string_view sv) {
            size_t t1 = sv.find('\t');
            if (t1 == std::string_view::npos) return;
            std::string_view cat = sv.substr(0, t1);
            if (cat != "type" && cat != "vtable") return;
            size_t t2 = sv.find('\t', t1 + 1);
            records.insert(std::string(sv.substr(t1 + 1, t2 == std::string_view::npos
                                                          ? std::string_view::npos
                                                          : t2 - t1 - 1)));
        });
    };
    auto load_closure = [&] {
        for_each_abi_line(lib_dirs, lib_files, ".abi-closure", [&](std::string_view sv) {
            size_t t1 = sv.find('\t');
            if (t1 == std::string_view::npos) return;
            std::string_view cat = sv.substr(0, t1);
            std::string_view rest = sv.substr(t1 + 1);
            if (cat == "decl") {
                size_t t2 = rest.find('\t');
                if (t2 == std::string_view::npos) return;
                std::string key(rest.substr(0, t2));
                std::string reason(rest.substr(t2 + 1));
                // A type declared in several compiles must not flip reason by
                // scheduling. "recorded" wins — if ANY module recorded it, the
                // spec has it; that is the fact the closure asks about.
                auto it = decl_reason.find(key);
                if (it == decl_reason.end()) decl_reason.emplace(std::move(key), std::move(reason));
                else if (reason == "recorded") it->second = reason;
            } else if (cat == "ref") {
                size_t t2 = rest.find('\t');
                if (t2 == std::string_view::npos) return;
                size_t t3 = rest.find('\t', t2 + 1);
                if (t3 == std::string_view::npos) return;
                std::string k(rest);
                if (!ref_keys.insert(k).second) return;
                refs.push_back({std::string(rest.substr(0, t2)),
                                std::string(rest.substr(t2 + 1, t3 - t2 - 1)),
                                std::string(rest.substr(t3 + 1))});
            }
        });
    };
    load_layout();
    load_closure();

    if (records.empty()) {
        std::fprintf(stderr, "logosc: --abi-closure: no .abi-layout members found "
                             "(point -L at a built lib dir)\n");
        return 2;
    }
    if (refs.empty()) {
        // A green run and an unreachable walk print the same "0 violations".
        // They must not: no refs at all means the emitter never walked.
        std::fprintf(stderr, "logosc: --abi-closure: %zu record(s) but ZERO reference edges — "
                             "the closure walk did not run (archives without .abi-closure members?)\n",
                     records.size());
        return 2;
    }

    // exemptions: "<pkg.name>\t<reason>" (# comments, blank lines ignored)
    std::map<std::string, std::string> exempt;
    std::set<std::string> exempt_used;
    if (!exempt_path.empty()) {
        FILE* f = std::fopen(exempt_path.c_str(), "r");
        if (!f) {
            std::fprintf(stderr, "logosc: --abi-closure: cannot open exemption file '%s'\n",
                         exempt_path.c_str());
            return 2;
        }
        bool malformed = false;
        logos::compiler::for_each_line(f, [&](std::string_view sv) {
            if (sv.empty() || sv.front() == '#') return true;
            size_t t = sv.find('\t');
            if (t == std::string_view::npos) {
                std::fprintf(stderr, "logosc: --abi-closure: malformed exemption line: %.*s\n",
                             (int)sv.size(), sv.data());
                malformed = true;
                return false;
            }
            exempt.emplace(std::string(sv.substr(0, t)), std::string(sv.substr(t + 1)));
            return true;
        });
        std::fclose(f);
        if (malformed) return 2;
    }

    std::map<std::string, std::set<std::string>> violations;   // target -> referrers
    std::map<std::string, std::string> viol_reason;            // target -> emitter reason
    std::set<std::string> reason_mismatch;
    std::map<std::string, std::set<std::string>> unqualified;  // bare target -> referrers
    // A `not-pub` type is exemptible only where NO edge to it is by value: a
    // private type embedded by value fixes a public record's SIZE, and there the
    // absent record is a real hole. Derived from the edges, so the narrowing
    // cannot be asserted by an exemption — it has to be true.
    std::set<std::string> reached_byval;
    for (const auto& r : refs)
        if (r.site.size() >= 6 && r.site.compare(r.site.size() - 6, 6, "-byval") == 0)
            reached_byval.insert(r.target);
    for (const auto& r : refs) {
        if (records.count(r.target)) continue;
        // ⚠ NO LAST-COMPONENT FALLBACK. A target the emitter could not qualify
        // cannot be compared against fully-qualified record keys, and matching
        // on the short name would re-admit the ambiguity (Weak, Ordering, Ident,
        // Error, DirEntry, ControlFlow, Bytes are each shared across records) —
        // i.e. the checker would answer about a type it cannot name. Say so.
        if (r.target.find('.') == std::string::npos) {
            unqualified[r.target].insert(r.referrer + " (" + r.site + ")");
            continue;
        }
        auto dr = decl_reason.find(r.target);
        std::string reason = dr == decl_reason.end() ? std::string("unknown-origin") : dr->second;
        if (reason == "not-pub" && !reached_byval.count(r.target))
            reason = "not-pub-behind-indirection";
        auto ex = exempt.find(r.target);
        if (ex != exempt.end()) {
            exempt_used.insert(r.target);
            if (ex->second != reason) reason_mismatch.insert(r.target + "\t" + ex->second + "\t" + reason);
            continue;
        }
        violations[r.target].insert(r.referrer + " (" + r.site + ")");
        viol_reason[r.target] = reason;
    }

    std::printf("abi-closure: %zu record(s), %zu reference edge(s), %zu exemption(s)\n",
                records.size(), refs.size(), exempt.size());
    int rc = 0;
    for (const auto& [target, referrers] : violations) {
        std::printf("VIOLATION\t%s\treason=%s\treferrers=", target.c_str(),
                    viol_reason[target].c_str());
        bool first = true;
        for (const auto& rr : referrers) { std::printf("%s%s", first ? "" : ",", rr.c_str()); first = false; }
        std::printf("\n");
        rc = 1;
    }
    for (const auto& [target, referrers] : unqualified) {
        std::printf("UNQUALIFIED-REF\t%s\treferrers=", target.c_str());
        bool first = true;
        for (const auto& rr : referrers) { std::printf("%s%s", first ? "" : ",", rr.c_str()); first = false; }
        std::printf("\t(no package on the referenced type — cannot be checked against the records)\n");
        rc = 1;
    }
    for (const auto& m : reason_mismatch) {
        std::printf("EXEMPTION-REASON-CHANGED\t%s\n", m.c_str());
        rc = 1;
    }
    for (const auto& [target, reason] : exempt) {
        if (exempt_used.count(target)) continue;
        std::printf("EXEMPTION-STALE\t%s\treason=%s\t(no unrecorded reference to it)\n",
                    target.c_str(), reason.c_str());
        rc = 1;
    }
    if (rc == 0) std::printf("abi-closure: CLOSED (every referenced type has a record or a live exemption)\n");
    return rc;
}

// ── ABI semantic differ (`--abi-diff <old.abi> <new.abi>`) ───────────────────
// Qualify the change between two ABI specs as ABI-preserving (patchset) or
// ABI-breaking (minor bump). NOT a raw line diff: pairs records by (category,
// key) and applies per-category compatibility rules. Exit 0 = preserving,
// 1 = breaking (the minor-bump CI gate), 2 = usage/IO error.
//   git usage: logosc --abi-diff <(git show v0.1:abi/logos.abi) abi/logos.abi
static int abi_diff(const std::string& old_path, const std::string& new_path) {
    // `#[repr(transparent)]` UnsafeCell<X> has the EXACT ABI of X. Normalize it
    // away in BOTH specs before comparing so that wrapping/unwrapping a field in
    // UnsafeCell (interior-mutability marking) is never read as an ABI change —
    // and so a spec emitted by an older logosc (which printed `UnsafeCell<X>`)
    // compares equal to one emitted by a newer logosc (which unwraps it). Handles
    // nesting / multiple occurrences via matched-angle-bracket removal.
    auto strip_transparent = [](std::string s) {
        const std::string pfx = "UnsafeCell<";
        size_t p;
        while ((p = s.find(pfx)) != std::string::npos) {
            size_t open = p + pfx.size() - 1;          // index of '<'
            int depth = 0; size_t i = open;
            for (; i < s.size(); ++i) {
                if (s[i] == '<') ++depth;
                else if (s[i] == '>' && --depth == 0) break;
            }
            if (i >= s.size()) break;                  // malformed — leave as-is
            s = s.substr(0, p) + s.substr(open + 1, i - open - 1) + s.substr(i + 1);
        }
        return s;
    };
    // Parse a spec into (category,key) -> detail. Records are "<cat>\t<key>[\t<detail>]".
    auto load = [&strip_transparent](const std::string& p,
                   std::map<std::pair<std::string,std::string>, std::string>& out) -> bool {
        FILE* f = std::fopen(p.c_str(), "r");
        if (!f) { std::fprintf(stderr, "logosc: --abi-diff: cannot open '%s'\n", p.c_str()); return false; }
        logos::compiler::for_each_line(f, [&](std::string_view sv) {
            if (sv.empty() || sv.front() == '#') return true;
            auto t1 = sv.find('\t');
            if (t1 == std::string_view::npos) return true;
            std::string cat(sv.substr(0, t1));
            std::string_view rest = sv.substr(t1 + 1);
            auto t2 = rest.find('\t');
            std::string key(t2 == std::string_view::npos ? rest : rest.substr(0, t2));
            std::string det(t2 == std::string_view::npos ? std::string_view{} : rest.substr(t2 + 1));
            out[{cat, key}] = strip_transparent(det);
            return true;
        });
        std::fclose(f);
        return true;
    };
    std::map<std::pair<std::string,std::string>, std::string> a, b;
    if (!load(old_path, a) || !load(new_path, b)) return 2;

    // Per-category verdict for a record that was removed or whose detail changed.
    // Returns true if the change BREAKS ABI.
    auto removal_breaks = [](const std::string& cat) {
        // sym: a dropped external symbol can't be linked → break.
        // schema: a dropped format version → break.
        // (future cats type/vtable: removal/incompatible-change → break.)
        return cat == "sym" || cat == "schema" || cat == "type" || cat == "vtable" || cat == "wschema";
    };
    // ADR 0065 W6: a `wschema` record's detail, `code=N|name@key:presence:type|..`, as a SchemaShape.
    auto wschema_shape = [](const std::string& d) {
        logos::writ::SchemaShape s;
        size_t p = 0;
        auto next = [&]() {
            size_t q = d.find('|', p);
            std::string part = d.substr(p, q == std::string::npos ? std::string::npos : q - p);
            p = q == std::string::npos ? d.size() + 1 : q + 1;
            return part;
        };
        std::string head = next();
        if (head.rfind("code=", 0) != 0) return s;
        s.valid = true;
        s.code = std::strtoull(head.c_str() + 5, nullptr, 10);
        while (p <= d.size()) {
            std::string f = next();
            size_t at = f.find('@'), c1 = f.find(':', at), c2 = f.find(':', c1 + 1);
            if (at == std::string::npos || c1 == std::string::npos || c2 == std::string::npos) { s.valid = false; return s; }
            s.fields.push_back({f.substr(0, at), uint8_t(std::strtoul(f.c_str() + at + 1, nullptr, 10)),
                                uint32_t(std::strtoul(f.c_str() + c1 + 1, nullptr, 10)), f.substr(c2 + 1)});
        }
        return s;
    };
    auto change_breaks = [](const std::string& cat, const std::string& oldd, const std::string& newd) {
        if (cat == "schema") {
            // Forward-readable by design: a version INCREASE is compatible (newer
            // compiler reads older artifacts); a decrease breaks.
            long ov = std::strtol(oldd.c_str(), nullptr, 10);
            long nv = std::strtol(newd.c_str(), nullptr, 10);
            return nv < ov;
        }
        // sym has no detail (key is the whole symbol). type/vtable layout change → break.
        return true;
    };

    std::vector<std::string> removed, changed_break, changed_compat, added;
    for (const auto& [k, det] : a) {
        auto it = b.find(k);
        if (it == b.end()) {
            std::string rec = k.first + " " + k.second;
            removed.push_back(rec + (removal_breaks(k.first) ? "  [BREAKING]" : ""));
            continue;
        }
        if (it->second != det) {
            std::string rec = k.first + " " + k.second + "  (" + det + " -> " + it->second + ")";
            if (k.first == "wschema") {   // ADR 0065 W6: an evolution, judged by its rules
                auto why = logos::writ::schema_evolves(wschema_shape(det), wschema_shape(it->second));
                for (auto& w : why) rec += "\n      " + w;
                (why.empty() ? changed_compat : changed_break).push_back(rec);
                continue;
            }
            (change_breaks(k.first, det, it->second) ? changed_break : changed_compat).push_back(rec);
        }
    }
    for (const auto& [k, det] : b)
        if (!a.count(k)) added.push_back(k.first + " " + k.second);

    size_t n_break = 0;
    for (const auto& r : removed) if (r.find("[BREAKING]") != std::string::npos) ++n_break;
    n_break += changed_break.size();

    auto dump = [](const char* title, const std::vector<std::string>& v) {
        if (v.empty()) return;
        std::printf("%s (%zu):\n", title, v.size());
        for (const auto& r : v) std::printf("  %s\n", r.c_str());
    };
    std::printf("ABI diff: %s -> %s\n", old_path.c_str(), new_path.c_str());
    dump("REMOVED", removed);
    dump("CHANGED (breaking)", changed_break);
    dump("CHANGED (compatible)", changed_compat);
    std::printf("ADDED: %zu record(s)\n", added.size());
    if (n_break) {
        std::printf("VERDICT: ABI-BREAKING — minor bump required (%zu breaking change(s))\n", n_break);
        return 1;
    }
    std::printf("VERDICT: ABI-PRESERVING — additive only, patchset OK\n");
    return 0;
}

static void print_usage(std::FILE* out) {
    std::fprintf(out,
"usage: logosc <input.logos> [options]\n"
"\n"
"Compile a Logos source file to a native object (default), or run/inspect it.\n"
"\n"
"Output:\n"
"  -o <file>              output path (default: output.o)\n"
"  -O0 | -O1 | -O2 | -O3  optimization level (default: -O0)\n"
"  -C overflow-checks=off integer +/-/* wrap silently instead of trapping (default: on)\n"
"  -C rtti=off            no run-time type registry entries or vtable type documents (default: on)\n"
"  -C target-cpu=CPU      backend CPU (default: native = the host; generic = portable x86-64)\n"
"  -C codegen-units=N     --emit-module at -O1+: N units (over LOGOS_EMIT_SHARDS; default: physical cores)\n"
"  -g, --debug            emit DWARF debug info\n"
"  --emit-mlir            emit MLIR instead of an object\n"
"  --emit-llvm            emit LLVM IR (PRE-optimization) instead of an object\n"
"  --emit-llvm-opt        emit LLVM IR AFTER the opt pipeline (honors -O) instead of an object\n"
"\n"
"Modules & libraries:\n"
"  -L, --libs <dir>       add a binary-module search directory\n"
"  -l, --lib <file>       link a specific binary-module archive (.a)\n"
"  --extern <name>=<path> the archive of dependency <name>; never searched for\n"
"  -I <dir>               source-include dir (only with --emit-module)\n"
"  --no-system            don't append the system stdlib search path\n"
"  --emit-module <man>    build a module archive from a .module manifest\n"
"  --pipeline <meta>      (with --emit-module) write the metadata archive <meta> before\n"
"                         codegen, then finish in a detached child (ADR 0049 R3)\n"
"  --notify               (with --pipeline <meta>) no child: print `logosc: artifact\n"
"                         metadata <meta>` once it is written, then finish (ADR 0051)\n"
"  --wait-archive <a.a>   (with --pipeline <meta>) wait for that child; its result\n"
"  --only-file <file>     (with --emit-module) compile just one source file\n"
"  --seal-archive <a.a>   add the .symx index and .dig record to an archive of\n"
"                         --only-file outputs (as --emit-module writes them)\n"
"\n"
"Metaprogramming:\n"
"  --expand               expand metaprograms and stop\n"
"  --gen-dir <dir>        write metaprog-emitted modules as real .gen.logos\n"
"                         files (reparsed back in: sources ARE the debug info)\n"
"  --dump-metaprog[=dir]  dump metaprog-emitted ASTs as Logos source\n"
"  --dump-metaprog-filter[=sel]  filter which metacalls are dumped\n"
"  --cfg <feature>        enable a cfg feature (repeatable)\n"
"\n"
"Diagnostics & info:\n"
"  --diag-format=text|json   diagnostic output format (default: text)\n"
"  --stats                print phase timing stats\n"
"  -V, --version          print version\n"
"  --print-prefix         print this version's tree root\n"
"  --print-lib-dir        print this version's stdlib dir\n"
"  --print-metadata       print version/slot/prefix/lib_dir (Writ doc)\n"
"  -h, --help             show this help\n"
"\n"
"ABI tracking:\n"
"  --emit-abi             dump the stdlib binary-ABI surface\n"
"  --emit-idl             the description document of the program's interface exports\n"
"                         (ADR 0064 I3; as `logos-idl`): its text without -o, its image with -o\n"
"  --cxx                  with --emit-idl: the C++ header the description maps to (I4)\n"
"  --abi-diff <old> <new> qualify an ABI change (preserving vs breaking)\n");
}

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(stderr);
        return EXIT_USAGE;
    }
    // ADR 0051 D8.0: `logosc --jobserver -jN -- <cmd>` serves a token pool to <cmd>.
    if (std::strcmp(argv[1], "--jobserver") == 0) return logos::compiler::jobserver::serve(argc, argv, 2);

    // Initialize Writ TypeOps registry; the @-literal builder uses
    // clone() which dispatches per-type via this registry.
    logos::writ::writ_init();

    const char* input_path = nullptr;
    const char* output_path = "output.o";
    bool emit_mlir = false;
    bool emit_llvm = false;
    bool emit_llvm_opt = false;                  // --emit-llvm-opt: LLVM IR AFTER the opt pipeline (honors -O)
    bool debug_g   = false;                      // -g / --debug: emit DWARF debug info (line tables, subprograms, locals, types) for gdb/lldb
    bool expand_only = false;                    // --expand: run metaprog dispatch over input + render result back to Logos source (no codegen). Avoids stdlib build's circular-dep when derives reference each other (debt #22 alt B).
    bool test_mode   = false;                    // --test: build a test binary (synthesise main() that runs every `#[test]` fn under panic-recovery and prints a Rust-style summary).
    bool stats_flag  = false;                    // --stats: print per-phase compile-time summary at end (also turns on inline phase trace).
    const char* emit_module_manifest = nullptr;  // --emit-module <manifest>
    std::string pipeline_meta, wait_archive_path;   // --pipeline <meta>, --wait-archive <a.a> (ADR 0049 R3)
    bool pipeline_notify = false;                   // --notify (ADR 0051 D5 a)
    bool        emit_abi_flag = false;            // --emit-abi: dump ABI surface spec
    // ADR 0064 I3: --emit-idl (or run as `logos-idl`): the description document of the
    // program's `export`s instead of an object; its text on stdout without -o.
    bool        emit_idl_flag = false;
    bool        emit_idl_cxx_flag = false;   // ADR 0064 I4: --cxx, the C++ backend over the description
    bool        emit_docs_flag = false;           // --emit-docs: modifier on --emit-module; also writes <out>.docwr doc facts (ADR 0014)
    bool        emit_units_flag = false;          // --emit-units: writes the UnitGraph sidecar (Writ-SDN)
    std::string emit_units_path;                  // --emit-units=<path>; empty + flag → "<output>.units"
    bool        print_prefix  = false;            // --print-prefix:  this version's tree root
    bool        print_lib_dir = false;            // --print-lib-dir: this version's stdlib dir
    bool        print_metadata = false;           // --print-metadata: all of the above as a Writ doc
    const char* abi_diff_old = nullptr;           // --abi-diff <old> <new>: qualify ABI change
    const char* abi_diff_new = nullptr;
    bool        abi_closure_flag = false;         // --abi-closure: is the recorded set closed under reachability?
    std::string abi_exempt_path;                  // --abi-exempt <file>: exemptions, "<pkg.name>\t<reason>"
    std::string only_file;                       // --only-file <path>: per-file emit (B1.7)
    std::string seal_archive_path;               // --seal-archive <a.a>: ADR 0046 R0c record for lforge
    std::string dump_metaprog_dir;                // --dump-metaprog <dir>: write metafn-emitted ASTs as Logos source under <dir>/<callee>__<file>_<line>/post_quote.logos
    std::string dump_metaprog_filter;             // --dump-metaprog-filter <pat>: comma-separated patterns (`*` / callee substring / `file:line`); empty or `*` = match all
    std::vector<std::string> cfg_flags;            // --cfg flag=val | --cfg flag — Phase 2-4 cfg/feature flags
    std::vector<std::string> search_paths;
    // ADR 0046 R4: search_paths without -I. They resolve an archive by name and
    // are never listed (only --emit-abi / --abi-closure list a directory).
    std::vector<std::string> lib_dirs;
    // Single-archive flags `-l FILE` / `--lib FILE`. These also feed
    // body-skip (user-explicit linkage intent) and are passed to the
    // module loader as additional binary modules.
    std::vector<std::string> explicit_lib_files;
    // ADR 0046 R5: `--extern NAME=PATH`, a direct dependency named explicitly, as
    // Cargo invokes rustc; PATH is opened, never searched for.
    std::vector<std::pair<std::string, std::string>> externs;
    int opt_level = 0;
    bool overflow_checks = true;   // -C overflow-checks=off → wrapping int arith
    int  debug_assertions = -1;    // -C debug-assertions=on|off; unset = on at -O0 (rustc)
    bool rtti = true;              // -C rtti=off → ADR 0060 R9
    int codegen_units = 0;               // -C codegen-units=N (ADR 0051 Rn+1)
    std::string target_cpu = "native";   // -C target-cpu=generic → portable x86-64
    bool no_system = false;
    bool print_system_libdir = false;
    bool print_version = false;

    // System module library discovery — argv[0]-relative with env override.
    //
    //   priority (highest first):
    //     1. CLI -L / -l       (user explicit; -L pushes here, -l later)
    //     2. LOGOS_LIB_DIR env (override on system path)
    //     3. argv[0]-relative LOGOS_LIB_RELDIR (default; baked at build)
    //
    // The result is appended to `search_paths` after CLI parsing so user
    // -L flags still take precedence over the system path during module
    // resolution.
    // Directory holding this binary, resolved through /proc/self/exe (follows
    // the alternatives/versioned symlink chain to the real file in the tree).
    auto exe_dir = []() -> std::string {
        char exe[PATH_MAX];
        ssize_t n = ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if (n <= 0) return {};
        exe[n] = '\0';
        std::string d(exe);
        if (auto slash = d.rfind('/'); slash != std::string::npos) d.resize(slash);
        return d;
    };
    auto resolve_system_lib_dir = [&exe_dir]() -> std::string {
        if (const char* env = std::getenv("LOGOS_LIB_DIR")) return env;
        std::string dir = exe_dir();
        if (dir.empty()) return {};
        // Candidate stdlib dirs by layout, each validated by the presence of a
        // stdlib archive so a bare dir (e.g. build/lib) is never mistaken for it:
        //   ../lib        — installed tree: binary at <tree>/bin, stdlib at <tree>/lib
        //   ../lib/logos  — flat build tree: build/bin/logosc, build/lib/logos
        for (const char* suffix : {"/../lib", "/../lib/logos"}) {
            char real[PATH_MAX];
            std::string cand = dir + suffix;
            if (::realpath(cand.c_str(), real)) {
                std::string probe = std::string(real) + "/liblogos-lang.a";
                if (::access(probe.c_str(), F_OK) == 0) return real;
            }
        }
        return {};
    };

    // Seed search paths from LOGOS_MODULE_PATH (colon-separated).
    if (const char* module_path_env = std::getenv("LOGOS_MODULE_PATH")) {
        std::string env_val(module_path_env);
        size_t start = 0;
        while (start < env_val.size()) {
            auto colon = env_val.find(':', start);
            if (colon == std::string::npos) colon = env_val.size();
            if (colon > start) search_paths.push_back(env_val.substr(start, colon - start));
            if (colon > start) lib_dirs.push_back(search_paths.back());
            start = colon + 1;
        }
    }

    std::vector<std::string> dashI_paths;  // for compile-mode rejection
    // ADR 0064 D1: `logos-idl` is this driver under another name.
    if (std::string_view a0 = argv[0]; a0.substr(a0.rfind('/') == std::string_view::npos ? 0 : a0.rfind('/') + 1) == "logos-idl")
        emit_idl_flag = true;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-o" && i + 1 < argc) { output_path = argv[++i]; }
        else if (arg == "-I" && i + 1 < argc) {
            dashI_paths.push_back(argv[++i]);
            search_paths.push_back(dashI_paths.back());
        }
        else if ((arg == "-L" || arg == "--libs") && i + 1 < argc) {
            search_paths.push_back(argv[i+1]);
            lib_dirs.push_back(argv[i+1]);
            ++i;
        }
        else if ((arg == "-l" || arg == "--lib") && i + 1 < argc) {
            explicit_lib_files.push_back(argv[++i]);
        }
        else if (arg == "--extern" && i + 1 < argc) {
            const std::string spec = argv[++i];
            const size_t eq = spec.find('=');
            if (eq == 0 || eq == std::string::npos || eq + 1 == spec.size()) {
                std::fprintf(stderr, "logosc: error: --extern takes NAME=PATH, got '%s'\n", spec.c_str());
                return EXIT_USAGE;
            }
            externs.emplace_back(spec.substr(0, eq), spec.substr(eq + 1));
        }
        else if (arg == "--no-system") { no_system = true; }
        else if (arg == "--print-system-libdir") { print_system_libdir = true; }
        else if (arg == "--version" || arg == "-V") { print_version = true; }
        else if (arg == "--help" || arg == "-h") { print_usage(stdout); return 0; }
        else if (arg.rfind("--diag-format=", 0) == 0) {
            std::string_view fmt = arg;
            fmt.remove_prefix(14);
            if (fmt == "text") {
                logos::compiler::diag_format_global() = logos::compiler::DiagFormat::Text;
            } else if (fmt == "json") {
                logos::compiler::diag_format_global() = logos::compiler::DiagFormat::Json;
            } else {
                std::fprintf(stderr, "logosc: --diag-format must be 'text' or 'json'\n");
                return EXIT_USAGE;
            }
        }
        else if (arg == "--diag-format" && i + 1 < argc) {
            std::string_view fmt = argv[++i];
            if (fmt == "text") {
                logos::compiler::diag_format_global() = logos::compiler::DiagFormat::Text;
            } else if (fmt == "json") {
                logos::compiler::diag_format_global() = logos::compiler::DiagFormat::Json;
            } else {
                std::fprintf(stderr, "logosc: --diag-format must be 'text' or 'json'\n");
                return EXIT_USAGE;
            }
        }
        else if (arg == "--stats") { stats_flag = true; }
        else if (arg == "--emit-mlir") { emit_mlir = true; }
        else if (arg == "--emit-llvm") { emit_llvm = true; }
        else if (arg == "--emit-llvm-opt") { emit_llvm_opt = true; }
        else if (arg == "-g" || arg == "--debug") { debug_g = true; g_gen_debug_info = true; }
        else if (arg == "--expand") { expand_only = true; }
        else if (arg == "--emit-module" && i + 1 < argc) { emit_module_manifest = argv[++i]; }
        else if (arg == "--pipeline" && i + 1 < argc) { pipeline_meta = argv[++i]; }
        else if (arg == "--notify") { pipeline_notify = true; }
        else if (arg == "--wait-archive" && i + 1 < argc) { wait_archive_path = argv[++i]; }
        else if (arg == "--seal-archive" && i + 1 < argc) { seal_archive_path = argv[++i]; }
        else if (arg == "--emit-abi") { emit_abi_flag = true; }
        else if (arg == "--emit-idl") { emit_idl_flag = true; }
        else if (arg == "--cxx") { emit_idl_cxx_flag = true; }
        else if (arg == "--gen-dir" && i + 1 < argc) { g_gen_dir = argv[++i]; }
        else if (arg.rfind("--gen-dir=", 0) == 0) {
            g_gen_dir = std::string(arg.substr(std::string("--gen-dir=").size()));
        }
        else if (arg == "--emit-docs") { emit_docs_flag = true; }
        else if (arg == "--emit-units") { emit_units_flag = true; }
        else if (arg.rfind("--emit-units=", 0) == 0) {
            emit_units_flag = true;
            emit_units_path = std::string(arg.substr(std::string_view("--emit-units=").size()));
        }
        else if (arg == "--print-prefix")  { print_prefix  = true; }
        else if (arg == "--print-lib-dir") { print_lib_dir = true; }
        else if (arg == "--print-metadata") { print_metadata = true; }
        else if (arg == "--abi-diff" && i + 2 < argc) { abi_diff_old = argv[++i]; abi_diff_new = argv[++i]; }
        else if (arg == "--abi-closure") { abi_closure_flag = true; }
        else if (arg == "--abi-exempt" && i + 1 < argc) { abi_exempt_path = argv[++i]; }
        else if (arg.rfind("--dump-metaprog=", 0) == 0) {
            std::string_view v = arg;
            v.remove_prefix(16);
            dump_metaprog_dir = std::string(v);
        }
        else if (arg == "--dump-metaprog" && i + 1 < argc) {
            dump_metaprog_dir = argv[++i];
        }
        else if (arg.rfind("--dump-metaprog-filter=", 0) == 0) {
            std::string_view v = arg;
            v.remove_prefix(23);
            dump_metaprog_filter = std::string(v);
        }
        else if (arg == "--dump-metaprog-filter" && i + 1 < argc) {
            dump_metaprog_filter = argv[++i];
        }
        else if (arg.rfind("--only-file=", 0) == 0) {
            std::string_view v = arg;
            v.remove_prefix(12);
            only_file = std::string(v);
        }
        else if (arg == "--only-file" && i + 1 < argc) {
            only_file = argv[++i];
        }
        else if (arg == "-O0") { opt_level = 0; }
        else if (arg == "-O1") { opt_level = 1; }
        else if (arg == "-O2") { opt_level = 2; }
        else if (arg == "-O3") { opt_level = 3; }
        // Overflow-check policy (rustc-style). Default ON (Logos safety-first).
        // `-C overflow-checks=off` (two-token, like rustc) or the convenience
        // `--overflow-checks=off` lowers int +/-/* to wrapping arith (no trap),
        // which vectorizes — at the cost of silent wraparound. `=on` is the default.
        else if (arg == "-C" && i + 1 < argc &&
                 std::string_view(argv[i + 1]).substr(0, 16) == "overflow-checks=") {
            std::string_view v = std::string_view(argv[++i]).substr(16);
            overflow_checks = !(v == "off" || v == "no" || v == "0" || v == "false");
        }
        // `-C debug-assertions=on|off`, rustc's flag and default: on iff -O0 when
        // unset. Sets the bare cfg `debug_assertions` (`cfg!(debug_assertions)`).
        else if (arg == "-C" && i + 1 < argc &&
                 std::string_view(argv[i + 1]).substr(0, 17) == "debug-assertions=") {
            std::string_view v = std::string_view(argv[++i]).substr(17);
            debug_assertions = !(v == "off" || v == "no" || v == "0" || v == "false");
        }
        // `-C rtti=off` (ADR 0060 R9; precedent C++ -fno-rtti, per unit): no registry entries, no vtable documents.
        else if (arg == "-C" && i + 1 < argc && std::string_view(argv[i + 1]).substr(0, 5) == "rtti=") {
            std::string_view v = std::string_view(argv[++i]).substr(5);
            rtti = !(v == "off" || v == "no" || v == "0" || v == "false");
        }
        else if (std::string_view(arg).substr(0, 18) == "--overflow-checks=") {
            std::string_view v = std::string_view(arg).substr(18);
            overflow_checks = !(v == "off" || v == "no" || v == "0" || v == "false");
        }
        // Backend target CPU (rustc-style). `-C target-cpu=native` (two-token) or
        // `--target-cpu=native` → host CPU (enables AVX/AVX2/AVX-512; non-portable).
        // Default "native"; "generic" = the portable x86-64 baseline.
        else if (arg == "-C" && i + 1 < argc &&
                 std::string_view(argv[i + 1]).substr(0, 11) == "target-cpu=") {
            target_cpu = std::string(std::string_view(argv[++i]).substr(11));
        }
        else if ((arg == "-C" && i + 1 < argc && std::string_view(argv[i + 1]).substr(0, 14) == "codegen-units=") ||
                 std::string_view(arg).substr(0, 16) == "--codegen-units=") {
            codegen_units = std::atoi(arg == "-C" ? argv[++i] + 14 : arg.c_str() + 16);
            if (codegen_units < 1) { std::fprintf(stderr, "logosc: error: codegen-units must be >= 1\n"); return 1; }
        }
        else if (std::string_view(arg).substr(0, 13) == "--target-cpu=") {
            target_cpu = std::string(std::string_view(arg).substr(13));
        }
        // Phase 2-4: cfg feature flags. `--cfg feature=foo` sets feature
        // `foo`; multiple flags accumulate. Also accepts bare flag form
        // `--cfg bare_name`, which sets that cfg name (as rustc; target keys
        // like `unix` still come from compile-target metadata). The
        // form `--cfg key=value` (non-feature) is reserved for future
        // use (e.g. `--cfg target_pointer_width=32` cross-compilation).
        else if (arg == "--cfg" && i + 1 < argc) {
            cfg_flags.push_back(argv[++i]);
        }
        else if (arg.rfind("--cfg=", 0) == 0) {
            cfg_flags.push_back(std::string(arg).substr(6));
        }
        else if (arg == "--test") { test_mode = true; }
        else if (arg[0] != '-' && !input_path) { input_path = argv[i]; }
        else if (arg[0] != '-') {   // as rustc: one input file, never a silently dropped second
            std::fprintf(stderr, "logosc: error: multiple input files provided: '%s' and '%s'\n",
                         input_path, argv[i]);
            return EXIT_USAGE;
        }
    }

    if (debug_assertions < 0 ? opt_level == 0 : debug_assertions != 0)
        cfg_flags.push_back("debug_assertions");

    if (print_system_libdir) {
        auto sys = resolve_system_lib_dir();
        std::printf("%s\n", sys.c_str());
        return 0;
    }

    // Resource locator (foundation for per-version docs/resources for AI agents):
    //   --print-lib-dir  this version's stdlib dir (linker/consumer search path;
    //                     alias of --print-system-libdir)
    //   --print-prefix   this version's tree root  (<...>/lib/logos/<SLOT>)
    // The binary self-locates via /proc/self/exe, so these answer "where are this
    // exact version's files" regardless of how it was invoked (versioned symlink,
    // alternatives, or the build tree).
    if (print_lib_dir) {
        std::string d = resolve_system_lib_dir();
        if (d.empty()) { std::fprintf(stderr, "logosc: --print-lib-dir: stdlib not found\n"); return 1; }
        std::printf("%s\n", d.c_str());
        return 0;
    }
    if (print_prefix) {
        char real[PATH_MAX];
        std::string root = exe_dir() + "/..";   // <tree>/bin/.. = <tree>
        if (!::realpath(root.c_str(), real)) { std::fprintf(stderr, "logosc: --print-prefix: cannot resolve\n"); return 1; }
        std::printf("%s\n", real);
        return 0;
    }
    // The general "give me all your metadata" query: a Writ-SDN document (the
    // same text form lforge parses for lforge.writ). lforge queries this once
    // — especially when driving a DIFFERENT-version logosc, where it cannot assume
    // the layout. Extensible: add fields without breaking parsers.
    if (print_metadata) {
        std::string lib = resolve_system_lib_dir();
        char real[PATH_MAX];
        std::string prefix = ::realpath((exe_dir() + "/..").c_str(), real) ? std::string(real) : std::string{};
        auto esc = [](const std::string& s) {
            std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o;
        };
        const char* ver = logos::compiler::logos_version_full();
        const char* slot = logos::compiler::logos_version_slot();
        std::printf("{\n");
        std::printf("    version: \"%s\",\n", esc(ver).c_str());
        std::printf("    slot:    \"%s\",\n", esc(slot).c_str());
        std::printf("    prefix:  \"%s\",\n", esc(prefix).c_str());
        std::printf("    lib_dir: \"%s\"\n",  esc(lib).c_str());
        std::printf("}\n");
        return 0;
    }

    if (print_version) {
        // Version is baked from CMake (version.cpp.in = X.Y.Z[-pre][+disc]),
        // the single source of truth. lforge's `requires_logos` floor (B5)
        // compares against this segment-by-segment (the -pre tail is ignored
        // by its numeric cmp_tags).
        std::printf("logosc %s\n", logos::compiler::logos_version_full());
        return 0;
    }

    // -I is only valid alongside --emit-module (where it drives source-file
    // discovery for the manifest). In normal compile mode source-level
    // imports don't exist; -L/-l carry binary modules instead.
    if (!emit_module_manifest && !dashI_paths.empty()) {
        std::fprintf(stderr,
            "logosc: error: -I '%s' is not allowed in compile mode "
            "(no source-level imports in Logos);\n"
            "  use -L DIR for binary module directories or -l FILE "
            "for a specific archive.\n"
            "  -I is only available with --emit-module.\n",
            dashI_paths.front().c_str());
        return 2;
    }

    // Append system module library to search_paths after CLI flags so
    // user-provided -L wins (search runs front-to-back). --no-system opts
    // out for hermetic / cross-compiling builds.
    if (!no_system) {
        auto sys = resolve_system_lib_dir();
        if (!sys.empty()) search_paths.push_back(sys);
        if (!sys.empty()) lib_dirs.push_back(sys);
    }
    for (const auto& [name, path] : externs) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            std::fprintf(stderr, "logosc: error: --extern %s=%s: no such file\n", name.c_str(), path.c_str());
            return EXIT_LINK_IO;
        }
        if (auto m = logos::compiler::archive_module_name(path); !m.empty() && m != name) {
            std::fprintf(stderr, "logosc: error: --extern %s=%s: the archive is module `%s`\n",
                         name.c_str(), path.c_str(), m.c_str());
            return EXIT_LINK_IO;
        }
    }
    logos::compiler::set_extern_libraries(externs);

    if (!wait_archive_path.empty()) return logos::compiler::wait_archive(wait_archive_path, pipeline_meta);
    if (!seal_archive_path.empty()) {
        std::error_code ec;
        const auto dir = std::filesystem::temp_directory_path(ec) /
                         ("logos-seal-" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir, ec);
        // The `.symx`/`.dig` take the archive's one stem, as `--emit-module` names them:
        // an existing `.symx`'s (a re-seal, which `ar r` replaces in place), else the
        // single `.wr0`'s, else the file's (several `.wr0`: a per-file lib).
        std::string stem = std::filesystem::path(seal_archive_path).stem().string(), symx, wr0;
        int n_wr0 = 0;
        if (FILE* p = ::popen(("ar t '" + seal_archive_path + "' 2>/dev/null").c_str(), "r")) {
            char line[512];
            while (std::fgets(line, sizeof line, p)) {
                std::string m(line);
                while (!m.empty() && (m.back() == '\n' || m.back() == '/')) m.pop_back();
                if (m.ends_with(".symx")) symx = m.substr(0, m.size() - 5);
                if (m.ends_with(".wr0")) { wr0 = m.substr(0, m.size() - 4); ++n_wr0; }
            }
            ::pclose(p);
        }
        if (!symx.empty()) stem = symx;
        else if (n_wr0 == 1) stem = wr0;
        const bool ok = !ec && logos::compiler::seal_archive(seal_archive_path, (dir / stem).string());
        std::filesystem::remove_all(dir, ec);
        if (!ok)
            std::fprintf(stderr, "logosc: error: --seal-archive %s: not an archive with a `.wr0` member, or "
                         "`ar`/`objcopy` failed\n", seal_archive_path.c_str());
        return ok ? 0 : EXIT_LINK_IO;
    }

    // ── emit-abi mode ───────────────────────────────────────────────
    // Dump the binary-ABI surface of the stdlib on the search path (point -L at
    // a build/install lib dir, or rely on the resolved system path). Writes to
    // -o or stdout.
    if (emit_abi_flag) {
        // Default output_path "output.o" means "no -o given" → stdout.
        std::string abi_out = (std::string(output_path) == "output.o") ? std::string{}
                                                                       : std::string(output_path);
        return emit_abi_spec(search_paths, explicit_lib_files, abi_out);
    }
    if (abi_closure_flag)
        return abi_closure(search_paths, explicit_lib_files, abi_exempt_path);
    if (abi_diff_old && abi_diff_new)
        return abi_diff(abi_diff_old, abi_diff_new);

    // ── emit-module mode ────────────────────────────────────────────
    if (emit_module_manifest) {
        std::string err;
        auto manifest = logos::compiler::parse_module_manifest(emit_module_manifest, err);
        if (!manifest) {
            std::fprintf(stderr, "logosc: %s\n", err.c_str());
            return EXIT_USAGE;
        }
        logos::compiler::EmitModuleOptions mopts;
        mopts.extra_search_paths = dashI_paths;
        mopts.lib_dirs = lib_dirs;
        mopts.externs = externs;
        mopts.emit_mlir = emit_mlir;
        mopts.emit_llvm = emit_llvm;
        mopts.emit_docs = emit_docs_flag;
        mopts.emit_units = emit_units_flag;
        mopts.emit_units_path = emit_units_path;
        mopts.only_file = only_file;
        mopts.stats = stats_flag;
        mopts.extra_lib_files = explicit_lib_files;
        mopts.opt_level = opt_level;
        mopts.overflow_checks = overflow_checks;
        mopts.rtti = rtti;
        mopts.target_cpu = target_cpu;
        mopts.pipeline_meta = pipeline_meta;
        mopts.pipeline_notify = pipeline_notify;
        mopts.codegen_units = codegen_units;
        const bool ok = logos::compiler::emit_module(*manifest, output_path, mopts);
        logos::compiler::pipeline_finish(ok);
        return ok ? 0 : 1;
    }

    // No input file (e.g. only unknown/typo'd flags, or a flag with no source):
    // print usage instead of feeding nullptr into the loader. Unknown dash-args
    // are otherwise silently ignored by the parse loop above.
    if (!input_path) {
        print_usage(stderr);
        return EXIT_USAGE;
    }

    const bool trace = std::getenv("LOGOS_TRACE_PHASES") != nullptr;
    logos::compiler::CompileStats top_stats;
    auto t_start = std::chrono::steady_clock::now();
    auto t_compile_start = t_start;
    auto report = [&](const char* label) {
        auto now = std::chrono::steady_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - t_start).count();
        if (stats_flag) top_stats.add(label, ms, -1);
        if (trace) std::fprintf(stderr, "[trace %6lldms] %s\n", (long long)ms, label);
        t_start = now;
    };
    // Default-on implicit prelude. A normal compile injects `use
    // logos.std.prelude;` (transitively re-exporting the lang + mem preludes:
    // Option/Result/Some/None/Box/String/Vec + the core traits) into every
    // non-binary user file that doesn't opt out with `#![no_implicit_prelude]`.
    // `--no-system` (freestanding, no stdlib on the search path) disables it,
    // since the prelude package wouldn't be resolvable. Per-tier prelude
    // selection (lang/mem vs std) via a module manifest is a follow-up; the
    // stdlib's own library build runs through emit_module, which never sets
    // this, so it stays opted out and free of import cycles.
    std::string implicit_prelude_pkg = no_system ? std::string{} : "logos.std.prelude";

    // ── Step 1-2: Load and parse all modules ────────────────────
    bool loader_had_error = false;
    // A program depends on the std tier, as a Rust crate on std; then its -l files.
    std::vector<std::string> program_archives;
    if (!no_system)
        for (const auto& lib : logos::compiler::tier_libraries(""))
            for (auto& [n, f] : logos::compiler::resolve_library(lib, lib_dirs))
                if (!f.empty()) program_archives.push_back(f);
    for (const auto& e : externs)
        for (auto& [n, f] : logos::compiler::resolve_library(e.first, lib_dirs)) program_archives.push_back(f);
    program_archives.insert(program_archives.end(), explicit_lib_files.begin(), explicit_lib_files.end());
    auto modules = logos::compiler::load_modules(input_path, {}, lib_dirs, &loader_had_error, program_archives, implicit_prelude_pkg);
    report("load+parse");
    if (modules.empty()) {
        std::fprintf(stderr, "logosc: no modules loaded\n");
        return EXIT_LINK_IO;
    }
    if (loader_had_error) {
        // B-mv-03/04: `use <pkg>;` referencing a missing package is fatal.
        // The loader already emitted "module_loader: cannot find package 'X'".
        return EXIT_LINK_IO;
    }

    // Collect ASTs and source paths.
    std::vector<logos::writ::Writ> asts;
    std::vector<std::string> filenames;
    std::vector<bool> from_binary;
    std::vector<bool> is_lazy;
    std::vector<std::string> module_ids;   // parallel to asts (owning-module mangle key)
    // §3: module canonical NAME → mangle id, for resolving `use pkg from <name>`.
    std::unordered_map<std::string, std::string> module_name_to_id;
    std::unordered_map<std::string, std::string> module_prelude;   // archive's @prelude, by module id
    logos::compiler::StrSet binary_archives_seen;
    logos::compiler::SharedStrSet binary_symbols;
    for (auto& m : modules) {
        filenames.push_back(m.path);
        // Phase 6 (multi-arena IR): lazy modules came from a binary archive
        // (no source dir scan) but ship parsed AST only — no .o text, no
        // LIR blob. Treat them as non-binary for sema so bodies get
        // lowered locally into the consumer's LProgram (same path as
        // user-authored code). Stamp is_lazy[] in parallel so sema can
        // tag LFunction.from_lazy_module for post-mono reach filtering.
        from_binary.push_back(m.from_binary_module && !m.is_lazy);
        is_lazy.push_back(m.is_lazy);
        module_ids.push_back(m.module_id);   // empty for the user program's own files; set for binary modules
        if (!m.module_name.empty() && !m.module_id.empty())
            module_name_to_id.emplace(m.module_name, m.module_id);  // §3: name→id
        if (m.from_binary_module && !m.module_id.empty())
            module_prelude.emplace(m.module_id, m.prelude);
        asts.push_back(std::move(m.ast));
    }
    // Collect symbol tables from binary archives on the search path.
    // M.1 Stage 2 (Mode B): also collect the archive paths themselves so the
    // metaprog JIT can register them via StaticLibraryDefinitionGenerator.
    std::vector<std::string> archive_paths;
    // archive_paths spans every search dir (incl. system) plus -l files
    // so the metacall ORC JIT can resolve every available symbol at
    // compile time. Native fiber-context archives carry TLS relocations
    // that ORC's RuntimeDyld can't handle (R_X86_64_GOTTPOFF), so we
    // filter `*_fibers.a` here. Those symbols are still resolved at
    // user-link time — the JIT just doesn't need them, since metaprog
    // handlers run in the host's main thread, not in a Logos fiber.
    auto is_jit_unsafe_archive = [](std::string_view sv) {
        auto last = sv.rfind('/');
        std::string_view base = (last == std::string_view::npos) ? sv : sv.substr(last + 1);
        // Native fiber-context archive carries TLS relocations ORC's
        // RuntimeDyld can't handle (R_X86_64_GOTTPOFF). Metaprog hooks run on
        // the host main thread, not a Logos fiber, so the JIT doesn't need it.
        if (base.find("_fibers.a") != std::string_view::npos) return true;
        // Modular stdlib: each layer's .o now carries ONLY its own codegen
        // (the layer-dedup in emit_module forward-declares whatever a `depends`
        // archive already defines). So the three layers are DISJOINT — the
        // metacall JIT loads all of liblogos-{lang,mem,std}.a and ORC resolves
        // cross-layer refs without duplicate-definition conflicts. (Previously
        // std.a was self-contained and the lower layers were filtered as
        // redundant duplicates.)
        return false;
    };
    if (auto ga = logos::compiler::global_allocator_conflict(); !ga.empty()) {
        std::fprintf(stderr, "error: %s\n", ga.c_str());
        return 1;
    }
    // ADR 0046 R4: the stdlib dir (the implicit tier and its native runtime
    // archives), then the archives the loader read: no -L directory is listed.
    const std::string stdlib_dir = no_system ? std::string() : resolve_system_lib_dir();
    std::vector<std::string> compile_archives;
    {
        std::set<std::string> seen;
        std::vector<std::string> in_stdlib;
        std::error_code ec;
        if (!stdlib_dir.empty())
            for (auto& e : std::filesystem::directory_iterator(stdlib_dir, ec))
                if (e.path().extension() == ".a") in_stdlib.push_back(std::filesystem::weakly_canonical(e.path(), ec).string());
        std::sort(in_stdlib.begin(), in_stdlib.end());
        for (const auto& a : in_stdlib) if (seen.insert(a).second) compile_archives.push_back(a);
        for (const auto& a : logos::compiler::loaded_archive_population())
            if (seen.insert(a).second) compile_archives.push_back(a);
    }
    for (const auto& a : compile_archives)
        if (!is_jit_unsafe_archive(a)) archive_paths.push_back(a);

    // M3 step 3: merge .writ0 v3 exports trailers from every archive on
    // the link path. The result is name-only stdlib template catalog; future
    // M3 steps extend the trailer with mirror offsets so mono can short-
    // circuit indexing/instantiation work. Only traces read it, on demand.
    const logos::compiler::LazyStdlibExports stdlib_exports(archive_paths);
    if (std::getenv("LOGOS_TRACE_PHASES")) {
        const auto& ex = stdlib_exports.get();
        std::fprintf(stderr,
            "[trace] stdlib_exports: %zu struct, %zu enum, %zu fn templates, %zu blanket, %zu concrete impls from %zu archive(s)\n",
            ex.struct_templates.size(),
            ex.enum_templates.size(),
            ex.fn_templates.size(),
            ex.blanket_impls.size(),
            ex.concrete_impls.size(),
            archive_paths.size());
    }

    // binary_symbols: the symbols mlir_gen, mono and sema may link from an
    // archive instead of emitting or lowering a body. Candidates: the stdlib
    // dir and the archives the loader read (ADR 0046 R4; no -L dir is listed).
    // ADR 0046 R2: only those in the dependency graph count (the
    // loader bound them, the stdlib dir, or native), as Rust shares upstream
    // monomorphizations only from crates it depends on; each is looked up in
    // its own index, in place.
    auto collect_syms = [&](const std::string& archive) {
        if (logos::compiler::archive_in_dependency_graph(archive, stdlib_dir))
            binary_symbols.add_archive(logos::compiler::archive_symbol_index(archive));
    };
    for (const auto& a : compile_archives) collect_syms(a);
    if (trace)
        std::fprintf(stderr, "[trace] binary_symbols: %zu from %zu archive(s)\n",
                     binary_symbols.size(), binary_archives_seen.size());

    // ── Step 2a.5: --test pre-scan ─────────────────────────────────────
    // Walk the user-provided asts to capture #[test] / #[should_panic] /
    // #[ignore] annotations + validate user_has_main + capture entry_pkg.
    // Runner synthesis is DEFERRED until after the metacall splice loop
    // converges — that's the only way to pick up #[test] fns emitted by
    // item-position macros (`int_module!{...}`). The post-sema augment
    // pass below walks prog.functions for is_test and merges with the
    // ast-level list (de-duped by name).
    struct TestEntry {
        std::string name;
        bool        should_panic = false;
        bool        ignored      = false;
        // TH-th-02: `#[should_panic(expected = "msg")]`. Empty when no
        // expected arg supplied — matches Rust semantics (any panic
        // accepted). For ast-level tests this is captured at parse from
        // the annotation args; for post-sema-discovered tests it comes
        // from LFunction::should_panic_expected_msg.
        std::string expected_msg;
    };
    std::vector<TestEntry> tests;
    std::string entry_pkg;
    bool user_has_main = false;

    if (test_mode) {
        namespace la = logos::compiler::ast;
        using logos::writ::AnyVal;
        using logos::writ::TinyMapView;
        using logos::writ::ArrayView;
        using logos::writ::StringView;

        auto entry_idx = asts.empty() ? 0 : asts.size() - 1;
        // Helper: compute the dotted package name of a parsed module AST.
        auto pkg_of = [&](size_t i) -> std::string {
            if (from_binary[i]) return {};
            auto* holder = asts[i].holder();
            if (!holder) return {};
            auto root = asts[i].root_object().as_tiny_map();
            auto code_v = root.get(la::CODE.code);
            int32_t rcode = code_v.is_null() ? -1 : code_v.as_value<int32_t>();
            if (rcode != la::MODULE.code) return {};
            std::string pkg;
            if (root.has_key(la::NAME)) {
                auto nm_av = root.get(la::NAME.code);
                if (!nm_av.is_null())
                    pkg = std::string(StringView(nm_av, holder).view());
            }
            if (root.has_key(la::mod::PATH_PARTS)) {
                auto parts_av = root.get(la::mod::PATH_PARTS.code);
                if (!parts_av.is_null()) {
                    ArrayView parts(parts_av, holder);
                    for (uint64_t k = 0; k < parts.size(); ++k) {
                        TinyMapView p(parts.get(k), holder);
                        if (!p.has_key(la::NAME)) continue;
                        auto pn = p.get(la::NAME.code);
                        if (pn.is_null()) continue;
                        if (!pkg.empty()) pkg.push_back('.');
                        pkg += std::string(StringView(pn, holder).view());
                    }
                }
            }
            return pkg;
        };
        // Pass 1: resolve entry package from the entry file.
        entry_pkg = pkg_of(entry_idx);
        // Pass 2: collect #[test] fns from every file whose package matches.
        // TH-th-01: previously restricted to the entry file; now any module
        // in the same dotted package counts as part of the test surface.
        for (size_t i = 0; i < asts.size(); ++i) {
            if (from_binary[i]) continue;
            auto* holder = asts[i].holder();
            if (!holder) continue;
            auto root = asts[i].root_object().as_tiny_map();
            auto code_v = root.get(la::CODE.code);
            int32_t rcode = code_v.is_null() ? -1 : code_v.as_value<int32_t>();
            if (rcode != la::MODULE.code) continue;
            std::string pkg = pkg_of(i);
            bool same_pkg = (!entry_pkg.empty() && pkg == entry_pkg);
            if (!root.has_key(la::ITEMS)) continue;
            ArrayView items(root.get(la::ITEMS.code), holder);
            bool pending_test = false, pending_sp = false, pending_ig = false;
            std::string pending_expected;
            for (uint64_t j = 0; j < items.size(); ++j) {
                TinyMapView item(items.get(j), holder);
                auto cv = item.get(la::CODE.code);
                int32_t ic = cv.is_null() ? -1 : cv.as_value<int32_t>();
                if (ic == la::ANNOTATION.code) {
                    if (item.has_key(la::NAME)) {
                        auto nv = item.get(la::NAME.code);
                        std::string_view nm = nv.is_null()
                            ? std::string_view{}
                            : StringView(nv, holder).view();
                        if      (nm == "test")         pending_test = true;
                        else if (nm == "should_panic") {
                            pending_sp = true;
                            // TH-th-02: extract `expected = "..."` named arg
                            // if present (annotation grammar puts it in
                            // ARGS as an ANNOT_KV with NAME=expected,
                            // VALUE=LIT_STR).
                            if (item.has_key(la::ARGS)) {
                                auto args_av = item.get(la::ARGS.code);
                                if (!args_av.is_null()) {
                                    TinyMapView args_map(args_av, holder);
                                    if (args_map.has_key(la::ITEMS)) {
                                        ArrayView items_arr(
                                            args_map.get(la::ITEMS.code),
                                            holder);
                                        for (uint64_t k = 0; k < items_arr.size(); ++k) {
                                            TinyMapView a(items_arr.get(k), holder);
                                            auto ac = a.get(la::CODE.code);
                                            if (ac.is_null()) continue;
                                            if (ac.as_value<int32_t>() != la::ANNOT_KV.code)
                                                continue;
                                            if (!a.has_key(la::NAME) || !a.has_key(la::VALUE))
                                                continue;
                                            auto kn = a.get(la::NAME.code);
                                            std::string_view kname = kn.is_null()
                                                ? std::string_view{}
                                                : StringView(kn, holder).view();
                                            if (kname != "expected") continue;
                                            TinyMapView v(a.get(la::VALUE.code),
                                                          holder);
                                            auto vc = v.get(la::CODE.code);
                                            if (vc.is_null()) continue;
                                            if (vc.as_value<int32_t>() != la::LIT_STR.code)
                                                continue;
                                            auto raw_av = v.get(la::VALUE.code);
                                            if (raw_av.is_null()) continue;
                                            std::string_view raw = StringView(
                                                raw_av, holder).view();
                                            // raw is "..." — strip surrounding quotes.
                                            if (raw.size() >= 2
                                                && raw.front() == '"'
                                                && raw.back() == '"') {
                                                pending_expected.assign(
                                                    raw.substr(1, raw.size() - 2));
                                            }
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                        else if (nm == "ignore")       pending_ig   = true;
                    }
                    continue;
                }
                if (ic == la::DOC_LINE_LIT.code || ic == la::INNER_DOC_LIT.code)
                    continue;
                if ((ic == la::FN.code || ic == la::EXTERN_FN.code) &&
                    item.has_key(la::NAME)) {
                    auto nv = item.get(la::NAME.code);
                    std::string nm = nv.is_null()
                        ? std::string{}
                        : std::string(StringView(nv, holder).view());
                    if (nm == "main" && same_pkg) user_has_main = true;
                    if (pending_test && same_pkg) {
                        tests.push_back({nm, pending_sp, pending_ig,
                                         std::move(pending_expected)});
                    }
                }
                pending_test = pending_sp = pending_ig = false;
                pending_expected.clear();
            }
        }

        if (user_has_main) {
            std::fprintf(stderr,
                "logosc: --test: user `fn main()` conflicts with the synthesised "
                "test runner; remove it or compile without --test\n");
            return 1;
        }
        if (entry_pkg.empty()) {
            std::fprintf(stderr,
                "logosc: --test: entry file has no `package` declaration\n");
            return 1;
        }
        // Runner synthesis is DEFERRED to after the metacall splice loop
        // converges — see the post-sema augment + synth block below.
        // The "no tests found" check moves there too: tests emitted by
        // item-position macros (`int_module!{...}` etc.) only appear in
        // prog.functions, not in the pre-sema AST.
    }

    // ── Step 2b: Semantic analysis + L-IR lowering, with metaprog loop ──
    //
    // Discovery loop body lives in run_metaprog_dispatch (shared with
    // emit_module's stdlib-build path, debt #21 closure). Globals it
    // needs (g_asts, g_filenames, etc.) are set inside that function
    // and restored on return; we re-set them below for the post-loop
    // metacall-splice phase that still runs in main()'s scope.
    std::vector<std::optional<EmitProvenance>> ast_provenance;
    // Capture entry idx BEFORE dispatch — synth docs append to asts so
    // `asts.size()-1` no longer points at the user's input file after
    // dispatch returns.
    // --test mode used to splice the runner here too, so the
    // `<test_main_synth>` filename appeared at asts.back(); runner
    // synthesis is now deferred until after the metacall splice loop
    // converges so item-position macro-emitted `#[test]` fns are
    // visible. No back-step needed.
    size_t pre_dispatch_entry_idx = asts.empty() ? 0 : asts.size() - 1;

    // UnitGraph §1.2: the FIFTH parallel array (asts / filenames / from_binary /
    // module_ids / ast_unit_key). Empty entries mean "key on the filename";
    // metaprog emitters that know which family they are producing declare it.
    std::vector<std::string> ast_unit_key(asts.size());
    std::vector<std::string> ast_home;   // SemaOptions::ast_home, grown by the dispatcher
    // UnitGraph §1.4: the ORDER-edge source. metacall_sites is a worklist that
    // BOTH the dispatch loop and the drain loop below empty, so the facts have
    // to be collected as each round's program is produced. Declared next to
    // ast_unit_key because it has the same lifetime and the same job: carry a
    // fact from where it exists to where it is needed.
    logos::compiler::UnitOrderFacts unit_order_facts;

    // M5: one SemaCache shared by every sema_lower invocation in this
    // compile session. Holds the TypePool alive across the 5+ calls so
    // cached TypeRefs (Step 3b+) stay valid.
    logos::compiler::SemaCache sema_cache;

    // ONE dispatch configuration. Every point that re-enters the discovery
    // loop needs the same one, and it was written out three times identically
    // — a field added to one and not the others is a silent divergence between
    // phases that have to agree.
    std::set<std::tuple<size_t, uint32_t, std::string>> fired_targets;   // across every dispatch below
    auto dispatch_opts = [&] {
        logos::compiler::MetaprogDispatchOpts o;
        o.fired_targets  = &fired_targets;
        o.trace          = trace;
        o.dump_dir       = dump_metaprog_dir;
        o.dump_filter    = dump_metaprog_filter;
        o.archive_paths  = archive_paths;
        o.provenance_out = &ast_provenance;
        o.cfg_flags      = cfg_flags;                 // Phase 2-4
        o.binary_symbols = binary_symbols;
        o.opt_level      = opt_level;
        o.stats_out      = stats_flag ? &top_stats : nullptr;
        o.sema_cache     = &sema_cache;
        o.implicit_prelude = implicit_prelude_pkg;
        o.module_ids     = &module_ids;  // module system: parallel to asts; grows with it
        o.ast_unit_key   = &ast_unit_key; // UnitGraph §1.2: fifth parallel array
        o.ast_home       = &ast_home;
        o.order_facts    = &unit_order_facts; // §1.4: edge source, per round
        o.self_module_id = "";           // a plain user program is in the global module (no id)
        o.module_name_to_id = module_name_to_id;      // §B-coex: `use … from` in discovery
        o.module_prelude = module_prelude;
        return o;
    };

    {
        auto mopts = dispatch_opts();
        if (logos::compiler::run_metaprog_dispatch(
                asts, filenames, from_binary, pre_dispatch_entry_idx, mopts) != 0)
            return 1;

        // ADR 0021 Phase 4b: the generic-container HARVEST is retired.
        // Its whole job — auto-generating a concrete b+tree family per
        // (K,V) for a `container Map<K,V>` used at a site — is now the
        // mono factory-demand seam (CtrClass<CFG> → __container_factory,
        // keyed by @hs(CFG)). Proven dead: pending_container_srcs was filled
        // ZERO times across the full 6647-test suite.
    }

    // --expand mode: render the entry-file AST + any synth docs that
    // were appended during dispatch as a single Logos source file
    // (debt #22 alt B — pre-expansion). Skips sema/mono/mlir-gen/link
    // entirely. Output goes to `output_path` (-o flag, default "output.o"
    // — typically overridden to "<file>.expanded.logos" by the caller).
    if (expand_only) {
        size_t entry_idx = pre_dispatch_entry_idx;
        // Collect registered metaprog-handler trigger names so we can
        // strip the originating `#[trigger]` annotations from rendered
        // output — they've been consumed by dispatch and re-firing them
        // on the next compile would duplicate emitted items.
        std::set<std::string> consumed_triggers;
        {
            auto post_prog = logos::compiler::sema_lower(asts, filenames, from_binary,
                                                          logos::compiler::SemaOptions{}, is_lazy, module_ids);
            for (auto& mh : post_prog.metaprog_handlers) {
                if (mh.trigger() != "<missing>")
                    consumed_triggers.insert(std::string(mh.trigger()));
            }
        }
        // Helper: split a rendered module string into:
        //   header  — `package ...;` line
        //   uses    — vector of `use ...;` lines (no semicolon stripping)
        //   body    — everything else (items)
        auto split_rendered = [](const std::string& s, std::string& header,
                                  std::vector<std::string>& uses,
                                  std::string& body) {
            header.clear(); uses.clear(); body.clear();
            std::string_view v = s;
            size_t pos = 0;
            bool body_started = false;
            while (pos < v.size()) {
                size_t nl = v.find('\n', pos);
                size_t end = (nl == std::string_view::npos) ? v.size() : nl;
                std::string_view line = v.substr(pos, end - pos);
                auto first = line.find_first_not_of(" \t");
                bool blank = first == std::string_view::npos;
                bool is_pkg = !blank && line.substr(first).rfind("package ", 0) == 0;
                bool is_use = !blank && line.substr(first).rfind("use ", 0) == 0;
                if (!body_started) {
                    if (is_pkg) {
                        header.assign(v.data() + pos, end - pos);
                    } else if (is_use) {
                        uses.emplace_back(v.data() + pos, end - pos);
                    } else if (!blank) {
                        body_started = true;
                        body.append(v.data() + pos, v.size() - pos);
                        break;
                    }
                }
                if (nl == std::string_view::npos) break;
                pos = nl + 1;
            }
        };
        auto strip_consumed_annots = [&](std::string& body) {
            std::string out;
            std::string_view v = body;
            size_t pos = 0;
            while (pos < v.size()) {
                size_t nl = v.find('\n', pos);
                size_t end = (nl == std::string_view::npos) ? v.size() : nl;
                std::string_view line = v.substr(pos, end - pos);
                auto first = line.find_first_not_of(" \t");
                bool drop = false;
                if (first != std::string_view::npos &&
                    line.size() >= first + 2 &&
                    line[first] == '#' && line[first + 1] == '[') {
                    auto name_start = first + 2;
                    size_t name_end = name_start;
                    while (name_end < line.size()) {
                        char c = line[name_end];
                        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                              (c >= '0' && c <= '9') || c == '_')) break;
                        ++name_end;
                    }
                    std::string name(line.substr(name_start, name_end - name_start));
                    if (consumed_triggers.count(name)) drop = true;
                }
                if (!drop) {
                    out.append(v.data() + pos, end - pos);
                    if (nl != std::string_view::npos) out.push_back('\n');
                }
                if (nl == std::string_view::npos) break;
                pos = nl + 1;
            }
            body = std::move(out);
        };

        // Combine entry + synth docs. Header from entry; merged-deduped
        // USES from entry + every synth doc; bodies concatenated.
        std::string entry_header;
        std::vector<std::string> entry_uses;
        std::string entry_body;
        if (entry_idx < asts.size()) {
            auto* h = asts[entry_idx].holder();
            auto root_off = logos::writ::WritAccess::root_offset(asts[entry_idx]);
            std::string r = logos::compiler::render_module_source_for_dump(h, root_off);
            split_rendered(r, entry_header, entry_uses, entry_body);
            strip_consumed_annots(entry_body);
        }

        std::vector<std::string> all_uses = entry_uses;
        std::set<std::string> uses_seen(all_uses.begin(), all_uses.end());
        std::string synth_bodies;
        for (size_t i = 0; i < asts.size(); ++i) {
            if (i == entry_idx) continue;
            if (i >= filenames.size()) continue;
            const std::string& fn = filenames[i];
            if (fn != "<metaprog-blob-subst>" && fn != "<metaprog>" &&
                fn != "<metaprog-thunk>" && !fn.ends_with(".gen.logos"))
                continue;
            auto* h = asts[i].holder();
            auto root_off = logos::writ::WritAccess::root_offset(asts[i]);
            std::string r = logos::compiler::render_module_source_for_dump(h, root_off);
            std::string s_hdr, s_body;
            std::vector<std::string> s_uses;
            split_rendered(r, s_hdr, s_uses, s_body);
            for (auto& u : s_uses) {
                if (uses_seen.insert(u).second) all_uses.push_back(u);
            }
            synth_bodies += "\n// ── derive-expansion (was synth doc) ──\n";
            synth_bodies += s_body;
        }

        std::string out;
        if (!entry_header.empty()) { out += entry_header; out += "\n\n"; }
        for (auto& u : all_uses) { out += u; out += "\n"; }
        if (!all_uses.empty()) out += "\n";
        out += entry_body;
        out += synth_bodies;

        FILE* f = std::fopen(output_path, "w");
        if (!f) {
            std::fprintf(stderr, "logosc: --expand: cannot write %s\n", output_path);
            return EXIT_LINK_IO;
        }
        std::fwrite(out.data(), 1, out.size(), f);
        std::fclose(f);
        return EXIT_OK;
    }
    // Globals were restored on dispatch exit; re-establish them for
    // the post-loop metacall splice + dump-metaprog readback below.
    std::set<std::string> emit_seen;
    g_emit_seen     = &emit_seen;
    g_asts          = &asts;
    g_filenames     = &filenames;
    g_from_binary   = &from_binary;
    g_user_root_idx = asts.empty() ? 0 : asts.size() - 1;
    if (!dump_metaprog_dir.empty()) g_ast_provenance = &ast_provenance;
    logos::compiler::lir::LProgram prog;
    // Phase 7 slice 17: final, non-metaprog sema pass. Discovery loop ran in
    // metaprog_mode which skips entry-file fn bodies; here we lower them
    // for real, now that all hook-synthesized items are present.
    //
    // M.1 Stage 2: this sema pass is also where metacall sites are first
    // discovered (metaprog_mode skipped fn bodies, so METACALL was never
    // visited in the loop above). Sites carry synthesised thunk source;
    // we run a small inner loop here to compile + invoke + splice the
    // thunks, then re-run sema until no METACALL remains.
    // Phase 2-4: build a default SemaOptions carrying cfg_flags, shared
    // across the remaining sema_lower call sites in main().
    logos::compiler::SemaOptions default_opts;
    default_opts.cfg_flags      = cfg_flags;
    default_opts.test_harness   = test_mode;
    default_opts.cache          = &sema_cache;  // M5
    default_opts.binary_symbols = binary_symbols;  // skeleton-skip gate
    default_opts.opt_level      = opt_level;       // ADR 0044 D7
    default_opts.implicit_prelude = implicit_prelude_pkg;  // default-on prelude
    default_opts.module_name_to_id = module_name_to_id;    // §3: resolve `use … from <name>`
    default_opts.module_prelude = module_prelude;
    default_opts.ast_unit_key = ast_unit_key;   // UnitGraph §1.2 — refreshed; the array GROWS
    default_opts.ast_home = ast_home;
    default_opts.resolver_out = &g_mp_resolver;   // a metacall's name queries resolve through this sema
    struct McResolverGuard { ~McResolverGuard() { g_mp_resolver.reset(); } } _mc_resolver_guard;   // every exit
    prog = logos::compiler::sema_lower(asts, filenames, from_binary, default_opts, is_lazy, module_ids);
    // UnitGraph §1.4 — every program the driver lowers is noted, because
    // metacall_sites is a WORKLIST the loops below drain: a site is visible in
    // exactly the round that dispatches it. Noting only the last program finds
    // an emptied worklist and calls it "no dependencies".
    unit_order_facts.note_program(prog);

    // ── deem PLANS meet their families ──────────────────────────────────────
    // A `deem` whose source binds a container CLASS is not a function but a
    // plan: which code it becomes depends on the class TOGETHER WITH its type
    // arguments, and that pair first exists at a CALL — the argument's type is
    // the family the class became. Sema recorded those pairs; instantiate each
    // into an ordinary deem over the family handle and re-run.
    //
    // This sits before the diagnostics gate on purpose: until a plan is
    // instantiated the query fn does not exist, so the call to it and
    // everything downstream is a cascade, not a finding. The loop ends when
    // nothing new is emitted — and THEN the diagnostics are the truth.
    {
        constexpr int kMaxPlanIters = 8;
        bool plan_any_emitted = false;
        auto* saved_any = g_any_emitted;
        g_any_emitted = &plan_any_emitted;
        // ONE drain step, and the rules that make it correct live here rather
        // than at each caller:
        //
        //   · at most ONE kind of producer advances per step. The plan is
        //     written against the family handle, so the family must already be
        //     in the program when the plan's deem is lowered; rendering both in
        //     one step lowers that deem before the factory metacall has run.
        //   · what a producer emits is an ORDINARY item, so it is consumed by
        //     the metaprog dispatch — the window every user-level deem and
        //     metacall passes through. Re-enter it, then re-lower.
        //   · the dispatch restores its own emit globals on exit, so they are
        //     re-wired here, once, instead of at each caller that forgets.
        //
        // 1 = something was produced, 0 = nothing left to do, -1 = the
        // dispatch failed.
        auto drain_step = [&]() -> int {
            int n = render_factory_chunks(prog, g_early_drained_hashes);
            if (n == 0) n = render_deem_plan_chunks(prog, g_deem_plan_seen);
            if (n == 0) return 0;
            auto popts = dispatch_opts();
            if (logos::compiler::run_metaprog_dispatch(
                    asts, filenames, from_binary, pre_dispatch_entry_idx, popts) != 0)
                return -1;
            g_emit_seen = &emit_seen;
            g_asts = &asts; g_filenames = &filenames; g_from_binary = &from_binary;
            g_any_emitted = &plan_any_emitted;
            default_opts.ast_unit_key = ast_unit_key;   // UnitGraph §1.2 — refreshed; the array GROWS
            default_opts.ast_home = ast_home;
            prog = logos::compiler::sema_lower(asts, filenames, from_binary,
                                               default_opts, is_lazy, module_ids);
            return 1;
        };
        // Runs to the worklist's IMMOBILITY — a step that produces nothing
        // ends it. The count is a backstop, not the termination rule.
        for (int pi = 0; pi < kMaxPlanIters; ++pi) {
            if (prog.deem_plan_insts.empty()) break;
            int r = drain_step();
            if (r < 0) return 1;
            if (r == 0) break;
        }
        g_any_emitted = saved_any;
    }
    prog.print_diags(stderr);
    if (!prog.ok()) return 1;

    {
        // logos_emit_source requires g_any_emitted alive; the metaprog loop's
        // local has gone out of scope by now, so wire up a fresh one for the
        // metacall splice phase.
        bool mc_any_emitted = false;
        g_any_emitted = &mc_any_emitted;
        constexpr int kMaxMetacallIters = 16;
        // Per-iteration timing helper (same shape as the metaprog dispatch
        // loop). Labels prefixed with "mc_" so the --stats summary keeps
        // metacall slices distinct from metaprog ones.
        auto mc_stat_step = [&](std::chrono::steady_clock::time_point& t,
                                const char* label, int iter_idx) {
            auto now = std::chrono::steady_clock::now();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - t).count();
            if (stats_flag) top_stats.add(std::string("mc_") + label, ms, iter_idx);
            t = now;
        };
        for (int mi = 0; !prog.metacall_sites.empty(); ++mi) {
            if (mi >= kMaxMetacallIters) {
                std::fprintf(stderr,
                    "logosc: metacall loop did not converge in %d iterations\n",
                    kMaxMetacallIters);
                return 1;
            }
            // Step 1: emit thunk sources for new sites (dedup via emit_seen).
            bool emitted_any_thunk = false;
            for (const auto& site : prog.metacall_sites) {
                if (!site.thunk_blob().empty()) {
                    if (emit_thunk_blob(std::string(site.thunk_blob())))
                        emitted_any_thunk = true;
                    continue;
                }
                if (site.thunk_source().empty()) continue;
                if (logos_emit_source_thunk(std::string(site.thunk_source()).c_str()))
                    emitted_any_thunk = true;
            }
            if (emitted_any_thunk) {
                // Re-sema so the JIT module below picks up the new thunks.
                auto _t_resema = std::chrono::steady_clock::now();
                default_opts.ast_unit_key = ast_unit_key;   // UnitGraph §1.2 — refreshed; the array GROWS
                default_opts.ast_home = ast_home;
                prog = logos::compiler::sema_lower(asts, filenames, from_binary, default_opts, is_lazy, module_ids);
                unit_order_facts.note_program(prog);   // §1.4
                mc_stat_step(_t_resema, "resema_after_emit", mi);
                prog.print_diags(stderr);
                if (!prog.ok()) return 1;
            }

            // Step 2: full pipeline through JIT for the metacall thunks.
            // Same trick as in the metaprog dispatcher: a fresh sema_lower
            // here would duplicate work already done above. Snapshot the
            // fields mono_pass discards (metacall_sites + macro_arg_blobs
            // are used later in this iter), then move-construct mc_prog
            // from `prog`.
            auto _mc_t = std::chrono::steady_clock::now();
            auto saved_metacall_sites = prog.metacall_sites;
            // Stage E: macro_arg_blobs is an arena-backed ObjectMap handle —
            // copy the handle (the map lives in prog.type_pool, whose arena is
            // PIMPL-stable across the move below) and reset prog's so the next
            // re-sema iter builds a fresh map.
            auto saved_macro_args     = prog.macro_arg_blobs;
            prog.macro_arg_blobs      = logos::compiler::lir_view::ObjectMapRef{};
            auto mc_prog = std::move(prog);
            mc_stat_step(_mc_t, "sema_lower", mi);
            if (!mc_prog.ok()) { mc_prog.print_diags(stderr); return 1; }
            // Same skip-already-compiled-stdlib trick as the metaprog JIT
            // and the final user-compile path. The metacall JIT registers
            // archive_paths via build_jit_from_module, so binary_symbols
            // covers everything mlir_gen would otherwise re-emit.
            mc_prog.binary_symbols = binary_symbols;
            // Reachability prune: the metacall JIT only executes the thunks,
            // so monomorphize from those roots only. Without this, mono clones
            // the whole user program (test fns + their iterator
            // monomorphizations) the JIT never calls, and mlir_gen pays to
            // lower every dead body. The GlobalDCE below then drops them at the
            // LLVM level — far too late. Entry points = the `__metacall_thunk_*`
            // names; mono's scan cascade pulls in their (all-metaprog) closure.
            {
                // Prune only when EVERY site is an AST-returning macro
                // (ExprBlob/ItemBlob): those thunks call metaprog that
                // manipulates syntax trees, a self-contained closure we can
                // monomorphize from the thunk roots. A value-returning
                // expression metacall (`metacall build_cfg()` → WritStatic,
                // …) instead JIT-executes arbitrary USER runtime code whose
                // dynamic-dispatch deps (vtables, Writ TypeCode tag tables)
                // a static call-graph can't see — pruning there drops a
                // dispatch target and the JIT jumps to 0x0. Leave those eager.
                using MCRetTag = logos::compiler::lir::MetacallRetTag;
                bool all_macro = !saved_metacall_sites.empty();
                for (const auto& site : saved_metacall_sites)
                    if (site.ret_tag() != MCRetTag::ExprBlob &&
                        site.ret_tag() != MCRetTag::ItemBlob) { all_macro = false; break; }
                logos::compiler::MonoOpts mc_mopts;
                mc_mopts.metaprog_round = true;
                // ADR 0059 D2: a metacall's type queries read the type oracle over ITS program, the one
                // mono builds for a hook's round (one oracle per program, never a metacall-only one).
                mc_mopts.oracle_out = &g_mp_oracle;
                if (all_macro && !std::getenv("LOGOS_NO_MC_PRUNE"))
                    for (const auto& site : saved_metacall_sites)
                        if (!site.thunk_name().empty())
                            mc_mopts.entry_points.insert(std::string(site.thunk_name()));
                mc_prog = logos::compiler::mono_pass(std::move(mc_prog), std::move(mc_mopts));
            }
            mc_stat_step(_mc_t, "mono", mi);
            if (!mc_prog.ok()) { mc_prog.print_diags(stderr); return 1; }
            mc_prog = logos::compiler::borrow_check(std::move(mc_prog));
            mc_stat_step(_mc_t, "borrow", mi);
            if (!mc_prog.ok()) { mc_prog.print_diags(stderr); return 1; }
            // The thunks below run with this program and its oracle lent, as a hook runs with its round's;
            // both end with this iteration (the next one re-lowers and re-monos).
            struct McOracleGuard { ~McOracleGuard() { g_mp_prog = nullptr; g_mp_oracle.reset(); } } _mc_oracle;
            g_mp_prog = g_mp_oracle ? &mc_prog : nullptr;

            mlir::MLIRContext mc_ctx(logos::compiler::mlir_multithreading()
                                         ? mlir::MLIRContext::Threading::ENABLED
                                         : mlir::MLIRContext::Threading::DISABLED);
            mc_ctx.getOrLoadDialect<mlir::func::FuncDialect>();
            mc_ctx.getOrLoadDialect<mlir::arith::ArithDialect>();
            mc_ctx.getOrLoadDialect<mlir::scf::SCFDialect>();
            mc_ctx.getOrLoadDialect<mlir::cf::ControlFlowDialect>();
            mc_ctx.getOrLoadDialect<mlir::LLVM::LLVMDialect>();
            auto mc_mlir = logos::compiler::mlir_gen(mc_ctx, mc_prog, false, {}, true, false, {},
                                                     -1, 1, /*metaprog_round=*/true);  // #61
            if (!mc_mlir) { std::fprintf(stderr, "logosc: metacall MLIR gen failed\n"); return 1; }
            mc_stat_step(_mc_t, "mlir_gen", mi);
            if (!logos::compiler::lower_mlir_to_llvm_dialect(*mc_mlir)) {
                std::fprintf(stderr, "logosc: metacall MLIR lowering failed\n"); return 1;
            }
            mc_stat_step(_mc_t, "mlir->llvm", mi);
            mlir::registerBuiltinDialectTranslation(mc_ctx);
            mlir::registerLLVMDialectTranslation(mc_ctx);
            llvm::LLVMContext mc_llvm_ctx;
            auto mc_llvm = mlir::translateModuleToLLVMIR(*mc_mlir, mc_llvm_ctx);
            if (!mc_llvm) { std::fprintf(stderr, "logosc: metacall LLVM IR translate failed\n"); return 1; }
            mc_stat_step(_mc_t, "llvm_ir", mi);
            logos::compat::set_default_target_triple(*mc_llvm);
            llvm::InitializeNativeTarget();
            llvm::InitializeNativeTargetAsmPrinter();
            llvm::InitializeNativeTargetAsmParser();   // inline asm (asm!) is parsed by the object streamer

            // Trim the meta-jit module to thunks + transitive deps. Without
            // this, ORC tries to materialize user main (and its stdlib
            // closure: fibers/TLS getters) which RuntimeDyld can't relocate.
            // Internalize everything except __metacall_thunk_*, then run
            // GlobalDCE to drop the now-dead user main and unrelated stdlib.
            // A2 relocation: a frozen fn pointer is named by the fn it addresses. Only a fn whose
            // address is taken can be one; their {address, name} table survives internalizing.
            uint64_t mc_fn_rows = 0;
            if (mc_llvm->getFunction("logos_metacall_bytes_reloc")) {
                auto& lc = mc_llvm->getContext();
                auto* pty = llvm::PointerType::getUnqual(lc);
                auto* row = llvm::StructType::get(lc, {pty, pty, llvm::Type::getInt64Ty(lc)});
                std::vector<llvm::Constant*> rows;
                for (auto& F : *mc_llvm) {
                    if (F.isIntrinsic() || !F.hasAddressTaken()) continue;
                    auto name = F.getName();
                    auto* str = new llvm::GlobalVariable(*mc_llvm, llvm::ArrayType::get(llvm::Type::getInt8Ty(lc), name.size()),
                                                         true, llvm::GlobalValue::PrivateLinkage,
                                                         llvm::ConstantDataArray::getString(lc, name, false));
                    rows.push_back(llvm::ConstantStruct::get(row, {&F, str,
                        llvm::ConstantInt::get(llvm::Type::getInt64Ty(lc), name.size())}));
                }
                mc_fn_rows = rows.size();
                auto* aty = llvm::ArrayType::get(row, rows.size());
                new llvm::GlobalVariable(*mc_llvm, aty, true, llvm::GlobalValue::ExternalLinkage,
                                         llvm::ConstantArray::get(aty, rows), "__logos_mc_fn_table");
            }
            llvm::internalizeModule(*mc_llvm, [](const llvm::GlobalValue& gv) {
                return gv.getName().starts_with("__metacall_thunk_") || gv.getName() == "__logos_mc_fn_table";
            });
            {
                llvm::ModulePassManager mpm;
                mpm.addPass(llvm::GlobalDCEPass());
                llvm::ModuleAnalysisManager mam;
                llvm::PassBuilder pb;
                pb.registerModuleAnalyses(mam);
                mpm.run(*mc_llvm, mam);
            }

            auto mc_jit = build_jit_from_module(*mc_llvm, "logosc-metacall",
                                                /*with_process_symbols=*/true,
                                                &archive_paths);
            if (!mc_jit) return 1;
            mc_stat_step(_mc_t, "jit_build", mi);

            // The canonical metaprog extern set, shared with the
            // iteration-loop meta_jit (bind_metaprog_host_externs): thunk
            // modules can carry archived stdlib code referencing ANY of the
            // metaprog externs (whole-unit ORC materialization), so the two
            // JITs must expose an identical surface.
            if (!bind_metaprog_host_externs(*mc_jit, "mc_jit")) return 1;
            g_mc_fn_names.clear();
            if (mc_fn_rows) {
                struct Row { uint64_t addr; const char* name; uint64_t len; };
                if (auto* tab = static_cast<const Row*>(mc_jit->lookup("__logos_mc_fn_table")))
                    for (uint64_t i = 0; i < mc_fn_rows; ++i)
                        g_mc_fn_names.emplace(tab[i].addr, std::string(tab[i].name, tab[i].len));
            }

            // Function-style macros (slice 1.3b): publish the per-site
            // arg-blob table so `logos_macro_arg(site, idx)` can resolve
            // bytes for each fn-macro thunk we are about to invoke.
            // Cleared right after the loop — the bytes live in the
            // snapshot we took before move-constructing mc_prog.
            g_macro_args = &saved_macro_args;
            struct MacroArgsGuard {
                ~MacroArgsGuard() { g_macro_args = nullptr; }
            } macro_args_guard;

            // Metaprog diagnostics channel for the metacall/token-macro thunk
            // path: `error()` from a #[token_macro] handler (wql!/trama!) or
            // any metacall callee pushes here; a non-empty set after the
            // invoke loop FAILS the compile — the same contract the
            // #[metaprog_handler] hook loop enforces. (Previously this path
            // left g_metaprog_diags null, silently swallowing `error()`.)
            std::vector<std::string> mc_diags;
            auto* prev_mc_diags = g_metaprog_diags;
            g_metaprog_diags = &mc_diags;

            // Step 3: invoke each thunk and splice the result into the AST.
            using RT = logos::compiler::lir::MetacallRetTag;
            bool any_spliced = false;
            for (const auto& site : saved_metacall_sites) {
                if (site.thunk_source().empty() && site.thunk_blob().empty()) continue;
                if (site.ast_idx() >= asts.size()) continue;
                auto* sym = mc_jit->lookup(std::string(site.thunk_name()));
                UnitScopeReset _unit_scope;   // UnitGraph §1.2
                g_mp_metacall_ast = site.ast_idx();
                struct McScope { ~McScope() { g_mp_metacall_ast = SIZE_MAX; } } _mc_scope;
                if (!sym) {
                    std::fprintf(stderr, "logosc: metacall thunk lookup '%s': %s\n",
                                 std::string(site.thunk_name()).c_str(), mc_jit->error_str().c_str());
                    return 1;
                }
                // The site's compile-time run (and its splice) under a trap: a panic is an error of the
                // evaluation (rustc E0080), never the compiler's death.
                const std::string where = ct_site_where(asts, filenames, site.ast_idx(), site.expr_offset());
                CtTrap trap;
                if (sigsetjmp(trap.jb, 1)) {
                    const std::string callee(site.callee_name());   // empty: a const's implicit metacall
                    std::fprintf(stderr, "%s: error: the compile-time evaluation%s stopped on %s (signal %d) "
                                         "(E0080)\n",
                                 where.c_str(), callee.empty() ? "" : std::format(" of `{}`", callee).c_str(),
                                 CtTrap::what(CtTrap::sig), int(CtTrap::sig));
                    return 1;
                }
                trap.arm();

                // MC1.2: item-position metacall. Thunk is `unsafe fn() -> ()`
                // that internally calls `logos_emit_item_blob_subst(&blob)`,
                // which appends a fresh AST to g_asts. After invoke, mark the
                // METACALL_ITEM AST node consumed (CODE = METACALL_ITEM_DONE)
                // so the next sema pass skips it.
                if (site.ret_tag() == RT::ItemBlob) {
                    // Provenance for --dump-metaprog: file:line + callee at
                    // the original `metacall foo();` site. Read SRC_LINE
                    // from the METACALL_ITEM TOM before splice.
                    {
                        int line = 0;
                        if (site.ast_idx() < asts.size()) {
                            auto* h    = asts[site.ast_idx()].holder();
                            auto tom  = logos::writ::TinyMapView(logos::writ::arena_offset_t(site.expr_offset()), h);
                            auto av = tom.get(logos::compiler::ast::SRC_LINE.code);
                            if (!av.is_null() && av.is_value())
                                line = static_cast<int>(av.as_value<uint32_t>());
                        }
                        g_current_emit_ctx = EmitProvenance{
                            site.ast_idx() < filenames.size() ? filenames[site.ast_idx()] : std::string{},
                            line, std::string(site.callee_name()), std::string{}, std::string{}, mi,
                        };
                        g_current_emit_ctx_valid = true;
                    }
                    reinterpret_cast<void (*)()>(sym)();
                    g_current_emit_ctx_valid = false;
                    auto& doc = asts[site.ast_idx()];
                    auto* h   = doc.holder();
                    auto tom = logos::writ::TinyMapView(logos::writ::arena_offset_t(site.expr_offset()), h);
                    // Determine the DONE marker from the current CODE
                    // — metacall_item and fn_macro_call_item share the
                    // ItemBlob splice path but have distinct grammar
                    // node codes and matching DONE markers.
                    int32_t done_code = logos::compiler::ast::METACALL_ITEM_DONE.code;
                    {
                        auto cav = tom.get(logos::compiler::ast::CODE.code);
                        if (!cav.is_null() && cav.is_value()) {
                            int32_t cur = cav.as_value<int32_t>();
                            // MAPPING_DEF (ADR 0016) rides the same token-macro
                            // item seam — consumed sites get the same marker.
                            if (cur == logos::compiler::ast::FN_MACRO_CALL_ITEM.code
                                || cur == logos::compiler::ast::DEEM_DEF.code)
                                done_code = logos::compiler::ast::FN_MACRO_CALL_ITEM_DONE.code;
                            // A consumed mapping keeps its identity: a consumer
                            // compiling against the archive re-registers it for
                            // cross-module fusion (ADR 0016).
                            if (cur == logos::compiler::ast::MAPPING_DEF.code)
                                done_code = logos::compiler::ast::MAPPING_DEF_DONE.code;
                            // A consumed CONTAINER likewise keeps its identity
                            // (ADR 0020): archive consumers re-register the
                            // declaration for cross-module Canon reasoning.
                            if (cur == logos::compiler::ast::CONTAINER_DEF.code)
                                done_code = logos::compiler::ast::CONTAINER_DEF_DONE.code;
                        }
                    }
                    if (auto r = tom.put(
                            logos::compiler::ast::CODE.code,
                            logos::writ::AnyVal::from_value<int32_t>(done_code)
                            ); !r) {
                        std::fprintf(stderr,
                            "logosc: metacall item-splice: CODE put failed\n");
                        return 1;
                    }
                    any_spliced = true;
                    continue;
                }

                // A2: a pointer-free aggregate comes back as its bytes. The node keeps its
                // code and children (sema lowers them for the type) and gets FROZEN = bytes;
                // sema reads the value from them at every read.
                if (site.ret_tag() == RT::Bytes) {
                    auto blob_ptr = reinterpret_cast<const uint8_t* (*)()>(sym)();
                    if (!blob_ptr) {
                        if (mc_diags.empty())
                            std::fprintf(stderr, "logosc: metacall value thunk returned null\n");
                        for (const auto& d : mc_diags) std::fprintf(stderr, "error: %s\n", d.c_str());
                        g_metaprog_diags = prev_mc_diags;
                        return 1;
                    }
                    auto& doc = asts[site.ast_idx()];
                    auto str_exp = doc.make_string(std::string(reinterpret_cast<const char*>(blob_ptr),
                                                               blob_size_(blob_ptr)));
                    if (!str_exp) {
                        std::fprintf(stderr, "logosc: metacall splice: make_string OOM\n");
                        return 1;
                    }
                    auto tom = logos::writ::TinyMapView(logos::writ::arena_offset_t(site.expr_offset()),
                                                        doc.holder());
                    if (auto r = tom.put(logos::compiler::ast::FROZEN.code, str_exp->to_anyval()); !r) {
                        std::fprintf(stderr, "logosc: metacall splice: FROZEN put failed\n");
                        return 1;
                    }
                    any_spliced = true;
                    continue;
                }

                int64_t  i_val = 0;
                uint64_t u_val = 0;
                double   f_val = 0.0;
                bool     b_val = false;
                std::string s_val;
                std::string blob_bytes;  // for WritStatic ret
                bool is_float = false, is_bool = false, is_str = false, is_unsigned = false;
                bool is_writ_blob = false;
                switch (site.ret_tag()) {
                case RT::Bool:  b_val = reinterpret_cast<bool   (*)()>(sym)(); is_bool = true; break;
                case RT::I8:    i_val = reinterpret_cast<int8_t (*)()>(sym)(); break;
                case RT::I16:   i_val = reinterpret_cast<int16_t(*)()>(sym)(); break;
                case RT::I24:
                case RT::I32:   i_val = reinterpret_cast<int32_t(*)()>(sym)(); break;
                case RT::I56:
                case RT::I64:   i_val = reinterpret_cast<int64_t(*)()>(sym)(); break;
                case RT::U8:    u_val = reinterpret_cast<uint8_t (*)()>(sym)(); is_unsigned = true; break;
                case RT::U16:   u_val = reinterpret_cast<uint16_t(*)()>(sym)(); is_unsigned = true; break;
                case RT::U24:
                case RT::U32:   u_val = reinterpret_cast<uint32_t(*)()>(sym)(); is_unsigned = true; break;
                case RT::U56:
                case RT::U64:   u_val = reinterpret_cast<uint64_t(*)()>(sym)(); is_unsigned = true; break;
                case RT::F32:   f_val = reinterpret_cast<float (*)()>(sym)(); is_float = true; break;
                case RT::F64:   f_val = reinterpret_cast<double(*)()>(sym)(); is_float = true; break;
                case RT::Str: {
                    struct StrFat { const char* p; uint64_t n; };
                    auto sf = reinterpret_cast<StrFat(*)()>(sym)();
                    s_val.assign(sf.p ? sf.p : "", sf.n);
                    is_str = true; break;
                }
                case RT::WritStatic:
                case RT::ExprBlob: {
                    // WritStatic = { ptr: *const u8 }, DataPlain ≤ 16B, returned in rax.
                    // ExprBlob: identical ABI; nominal-only marker for AST-fragment payload.
                    // Layout in meta-jit rodata: [u64 size_le][bytes]; ptr points past the prefix.
                    auto blob_ptr = reinterpret_cast<const uint8_t* (*)()>(sym)();
                    if (!blob_ptr) {
                        // The callee's `error()` explains the null (a refused quote); say it.
                        if (mc_diags.empty())
                            std::fprintf(stderr, "logosc: metacall WritStatic/ExprBlob thunk returned null\n");
                        for (const auto& d : mc_diags) std::fprintf(stderr, "error: %s\n", d.c_str());
                        g_metaprog_diags = prev_mc_diags;
                        return 1;
                    }
                    uint64_t size = blob_size_(blob_ptr);
                    blob_bytes.assign(reinterpret_cast<const char*>(blob_ptr), size);
                    is_writ_blob = true;
                    break;
                }
                case RT::Writ: {
                    // Writ-returning thunk wraps callee in __metacall_freeze, which
                    // mallocs [u64 size][bytes] and returns ptr past prefix — same ABI
                    // as WritStatic from this side.
                    auto blob_ptr = reinterpret_cast<const uint8_t* (*)()>(sym)();
                    if (!blob_ptr) {
                        if (mc_diags.empty())
                            std::fprintf(stderr, "logosc: metacall Writ thunk returned null\n");
                        for (const auto& d : mc_diags) std::fprintf(stderr, "error: %s\n", d.c_str());
                        g_metaprog_diags = prev_mc_diags;
                        return 1;
                    }
                    uint64_t size = blob_size_(blob_ptr);
                    blob_bytes.assign(reinterpret_cast<const char*>(blob_ptr), size);
                    is_writ_blob = true;
                    break;
                }
                case RT::Bytes:
                case RT::ItemBlob:
                    // Handled above via early-continue; unreachable here.
                    std::fprintf(stderr, "logosc: internal: ItemBlob fell through\n");
                    return 1;
                }

                std::string lit_text;
                int32_t new_code = logos::compiler::ast::LIT_INT;
                if (is_bool) { lit_text = b_val ? "true" : "false"; new_code = logos::compiler::ast::LIT_BOOL; }
                else if (is_writ_blob) { lit_text = blob_bytes; new_code = logos::compiler::ast::WRIT_BLOB; }
                else if (is_str) {
                    // LIT_STR AST VALUE is SOURCE form (parser convention:
                    // surrounding quotes, escapes undecoded) — render the
                    // JIT-returned VALUE back to source so the re-sema/codegen
                    // decode sees the same shape as parsed text. Same escape
                    // table as render_ctfe_lit / ctfe eval_lit_str.
                    lit_text = "\"";
                    for (char c : s_val) {
                        switch (c) {
                        case '\\': lit_text += "\\\\"; break;
                        case '"':  lit_text += "\\\""; break;
                        case '\n': lit_text += "\\n";  break;
                        case '\r': lit_text += "\\r";  break;
                        case '\t': lit_text += "\\t";  break;
                        case '\0': lit_text += "\\0";  break;
                        default:   lit_text += c;      break;
                        }
                    }
                    lit_text += "\"";
                    new_code = logos::compiler::ast::LIT_STR;
                }
                else if (is_float) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "%.17g", f_val);
                    lit_text = buf;
                    if (lit_text.find('.') == std::string::npos
                        && lit_text.find('e') == std::string::npos
                        && lit_text.find('n') == std::string::npos
                        && lit_text.find('i') == std::string::npos)
                        lit_text += ".0";
                    new_code = logos::compiler::ast::LIT_FLOAT;
                }
                else if (is_unsigned) { lit_text = std::to_string(u_val); }
                else { lit_text = std::to_string(i_val); }

                auto& doc = asts[site.ast_idx()];
                auto* h = doc.holder();
                auto tom = logos::writ::TinyMapView(logos::writ::arena_offset_t(site.expr_offset()), h);

                logos::writ::AnyVal value_av;
                if (is_bool) {
                    value_av = logos::writ::AnyVal::from_value<uint8_t>(b_val ? 1 : 0);
                } else {
                    auto str_exp = doc.make_string(lit_text);
                    if (!str_exp) {
                        std::fprintf(stderr, "logosc: metacall splice: make_string OOM\n");
                        return 1;
                    }
                    value_av = str_exp->to_anyval();
                    tom = logos::writ::TinyMapView(logos::writ::arena_offset_t(site.expr_offset()), h);
                }

                if (auto r = tom.put(logos::compiler::ast::CODE.code,
                                      logos::writ::AnyVal::from_value<int32_t>(new_code)
                                      ); !r) {
                    std::fprintf(stderr, "logosc: metacall splice: CODE put failed\n");
                    return 1;
                }
                tom = logos::writ::TinyMapView(logos::writ::arena_offset_t(site.expr_offset()), h);
                tom.set_schema_type_code(
                    logos::writ::schema::ast(static_cast<int32_t>(new_code)));
                if (auto r = tom.put(logos::compiler::ast::VALUE.code, value_av); !r) {
                    std::fprintf(stderr, "logosc: metacall splice: VALUE put failed\n");
                    return 1;
                }
                any_spliced = true;
            }

            // Drain the thunk diag channel: any `error()` reported during the
            // invoke loop fails the compile with the reported messages.
            g_metaprog_diags = prev_mc_diags;
            if (!mc_diags.empty()) {
                for (const auto& d : mc_diags)
                    std::fprintf(stderr, "error: %s\n", d.c_str());
                return 1;
            }

            // Step 4: re-run sema. Sites should disappear (METACALL→LIT_INT).
            // Loop continues only if new sites somehow appeared.
            (void)any_spliced;
            auto _mc_t_resema = std::chrono::steady_clock::now();
            default_opts.ast_unit_key = ast_unit_key;   // UnitGraph §1.2 — refreshed; the array GROWS
            default_opts.ast_home = ast_home;
            prog = logos::compiler::sema_lower(asts, filenames, from_binary, default_opts, is_lazy, module_ids);
            unit_order_facts.note_program(prog);   // §1.4
            mc_stat_step(_mc_t_resema, "resema_after_splice", mi);
            prog.print_diags(stderr);
            if (!prog.ok()) return 1;
        }
    }
    default_opts.resolver_out = nullptr;
    g_mp_resolver.reset();
    report("sema+lower (final)");

    // ── --test post-sema runner synthesis ──────────────────────────────
    // Augment the ast-level test list with `#[test]` fns that surfaced
    // only after metacall expansion (item-position macros like
    // `int_module!{...}` emit their test fns during sema). Then build
    // the runner source from the unified list, parse it, append, and
    // re-run sema one final time so the runner's `main()` is part of
    // the program before mono/mlir-gen.
    if (test_mode) {
        // Dedup pre-sema discovered tests by name so they can be
        // matched against the post-sema scan.
        std::set<std::string> seen_names;
        for (const auto& t : tests) seen_names.insert(t.name);
        for (const auto& fp : prog.functions) {
            if (!fp) continue;
            if (!fp.is_test()) continue;
            // Filter to user-package fns only — stdlib modules also
            // contain `#[test]` fns (placeholders, internal smoke
            // tests) that would otherwise leak into the runner.
            if (fp.from_binary_module()) continue;
            if (!entry_pkg.empty() && fp.package() != entry_pkg) continue;
            // The runner calls test fns by their source name. fp->name
            // carries the post-collect mangled form (`pkg$base__f__sig`);
            // use the shared bare_fn_name helper to recover the base.
            std::string nm(logos::compiler::bare_fn_name(fp.name()));
            if (seen_names.insert(nm).second) {
                tests.push_back({nm, fp.should_panic(), fp.ignored(),
                                 std::string(fp.should_panic_expected_msg())});
            }
        }
        if (tests.empty()) {
            std::fprintf(stderr, "logosc: --test: no `#[test]` functions found\n");
            return 1;
        }
        // Synthesise the runner source. Same shape as the pre-sema
        // synth used to be — package matches entry_pkg so bare-name
        // calls resolve to the user-visible test fns.
        std::string s;
        s  = "package " + entry_pkg + ";\n";
        s += "extern fn logos_run_with_recovery(fn_ptr: fn()) -> i32;\n";
        s += "extern fn logos_test_print_start(name: *const u8, n: usize);\n";
        s += "extern fn logos_test_print_ok();\n";
        s += "extern fn logos_test_print_failed();\n";
        s += "extern fn logos_test_print_failed_no_panic();\n";
        s += "extern fn logos_test_print_failed_expected_mismatch(p: *const u8, n: usize);\n";
        s += "extern fn logos_panic_msg_contains(p: *const u8, n: usize) -> i32;\n";
        s += "extern fn logos_test_print_ignored();\n";
        s += "extern fn logos_test_print_summary(p: i32, f: i32, i: i32) -> i32;\n";
        s += "pub fn main() -> i32 { unsafe {\n";
        s += "    let mut passed: i32 = 0 as i32;\n";
        s += "    let mut failed: i32 = 0 as i32;\n";
        s += "    let mut ignored: i32 = 0 as i32;\n";
        for (const auto& t : tests) {
            std::string nm_lit = "\"" + t.name + "\"";
            s += "    {\n";
            s += "        let nm: &str = " + nm_lit + ";\n";
            s += "        logos_test_print_start(nm.as_ptr(), nm.len());\n";
            if (t.ignored) {
                s += "        logos_test_print_ignored();\n";
                s += "        ignored = ignored + (1 as i32);\n";
            } else {
                s += "        let rv: i32 = logos_run_with_recovery(" + t.name + ");\n";
                if (t.should_panic) {
                    if (!t.expected_msg.empty()) {
                        std::string esc;
                        esc.reserve(t.expected_msg.size() + 2);
                        for (char c : t.expected_msg) {
                            if (c == '\\' || c == '"') esc.push_back('\\');
                            esc.push_back(c);
                        }
                        std::string lit = "\"" + esc + "\"";
                        s += "        if rv != (0 as i32) {\n";
                        s += "            let exp: &str = " + lit + ";\n";
                        s += "            let ok: i32 = logos_panic_msg_contains(exp.as_ptr(), exp.len());\n";
                        s += "            if ok != (0 as i32) {\n";
                        s += "                logos_test_print_ok();\n";
                        s += "                passed = passed + (1 as i32);\n";
                        s += "            } else {\n";
                        s += "                logos_test_print_failed_expected_mismatch(exp.as_ptr(), exp.len());\n";
                        s += "                failed = failed + (1 as i32);\n";
                        s += "            }\n";
                        s += "        } else {\n";
                        s += "            logos_test_print_failed_no_panic();\n";
                        s += "            failed = failed + (1 as i32);\n";
                        s += "        }\n";
                    } else {
                        s += "        if rv != (0 as i32) {\n";
                        s += "            logos_test_print_ok();\n";
                        s += "            passed = passed + (1 as i32);\n";
                        s += "        } else {\n";
                        s += "            logos_test_print_failed_no_panic();\n";
                        s += "            failed = failed + (1 as i32);\n";
                        s += "        }\n";
                    }
                } else {
                    s += "        if rv == (0 as i32) {\n";
                    s += "            logos_test_print_ok();\n";
                    s += "            passed = passed + (1 as i32);\n";
                    s += "        } else {\n";
                    s += "            logos_test_print_failed();\n";
                    s += "            failed = failed + (1 as i32);\n";
                    s += "        }\n";
                }
            }
            s += "    }\n";
        }
        s += "    return logos_test_print_summary(passed, failed, ignored);\n";
        s += "} }\n";

        logos::compiler::LogosParser parser(s);
        auto runner_ast = parser.parse_module();
        if (runner_ast.is_null()) {
            std::fprintf(stderr,
                "logosc: --test: failed to parse synthesised main:\n%s\n", s.c_str());
            return 1;
        }
        filenames.push_back("<test_main_synth>");
        from_binary.push_back(false);
        asts.push_back(std::move(runner_ast));
        if (trace) {
            std::fprintf(stderr,
                "[trace] --test: synthesised main calling %zu test fn(s)\n",
                tests.size());
        }
        // Re-run sema with the runner included. The metacall splice loop
        // has already converged so this should be a single straight pass
        // (no new metacall_sites). g_user_root_idx points to the runner
        // file by convention (asts.back()).
        //
        // Use fresh SemaOptions (no shared cache) — the cache's persisted
        // user-fn tables would re-flag every already-collected fn as
        // duplicate when this sema pass walks the asts vector again.
        g_user_root_idx = asts.size() - 1;
        logos::compiler::SemaOptions runner_opts;
        runner_opts.cfg_flags = cfg_flags;
        runner_opts.test_harness = test_mode;
        // Cache-less, but NOT scope-less: a name still resolves in the prelude
        // and the modules it was written against (#438).
        runner_opts.implicit_prelude = implicit_prelude_pkg;
        runner_opts.module_name_to_id = module_name_to_id;
        runner_opts.module_prelude = module_prelude;
        runner_opts.ast_unit_key = ast_unit_key;   // UnitGraph §1.2 — refreshed; the array GROWS
        runner_opts.ast_home = ast_home;
        prog = logos::compiler::sema_lower(asts, filenames, from_binary, runner_opts, is_lazy, module_ids);
        unit_order_facts.note_program(prog);   // §1.4
        prog.print_diags(stderr);
        if (!prog.ok()) return 1;
        if (!prog.metacall_sites.empty()) {
            std::fprintf(stderr,
                "logosc: --test: synthesised runner introduced new metacall sites; "
                "this isn't supported. Avoid macros that emit metacall in the test "
                "harness path.\n");
            return 1;
        }
        report("sema+lower (test runner)");
    }

    // ── --dump-metaprog: write metafn-emitted ASTs as Logos source ──────────
    // Iterates ast_provenance (parallel to asts, sparse — only emit-tracked
    // docs have entries). Per emitted doc, builds a directory whose name
    // identifies the producing metacall by callee + file:line, and writes
    // `post_quote.logos` with the full module rendered through Stage 2 of
    // the AST pretty-printer + `post_mono_index.txt` listing fn names that
    // grep into the global post-mono MLIR / post-mlirgen LLVM IR snapshots
    // (written further down, after mlir_gen and translateModuleToLLVMIR).
    //
    // Per-metacall MLIR slicing isn't done yet — would need ast_idx threaded
    // through LFunction + mono_clone, which mono drops today. Pragmatic v1.5
    // is grep-driven: navigate from post_quote → fn names → global IR files.
    std::vector<std::pair<size_t, std::string>> per_metacall_dirs;  // (ast_idx, dir)
    if (!dump_metaprog_dir.empty()) {
        // mkdir -p the root.
        auto mkdir_p = [](const std::string& path) {
            for (size_t i = 1; i <= path.size(); ++i) {
                if (i == path.size() || path[i] == '/') {
                    std::string seg = path.substr(0, i);
                    if (seg.empty()) continue;
                    ::mkdir(seg.c_str(), 0755);  // EEXIST tolerated
                }
            }
        };
        auto sanitize = [](std::string s) {
            for (auto& c : s) {
                if (c == '/' || c == '\\' || c == ':' || c == ' ' || c == '<' || c == '>' || c == '"' || c == '\'')
                    c = '_';
            }
            return s;
        };
        auto basename_no_ext = [](std::string_view p) -> std::string {
            auto slash = p.find_last_of('/');
            std::string_view bn = (slash == std::string::npos) ? p : p.substr(slash + 1);
            auto dot = bn.find_last_of('.');
            if (dot != std::string_view::npos) bn = bn.substr(0, dot);
            return std::string(bn);
        };
        auto write_file = [](const std::string& path, const std::string& content) {
            FILE* f = std::fopen(path.c_str(), "w");
            if (!f) {
                std::fprintf(stderr, "logosc: --dump-metaprog: cannot write %s\n", path.c_str());
                return;
            }
            std::fwrite(content.data(), 1, content.size(), f);
            std::fclose(f);
        };

        mkdir_p(dump_metaprog_dir);

        // Parse comma-separated filter patterns. Empty / "*" = match all.
        // Per pattern, match if it equals "*" OR appears as a substring of
        // ctx.callee_name / ctx.trigger / "<basename>:<line>" /
        // "<basename>" — covers the common selector forms (callee name,
        // trigger annotation, file:line, file). OR'd across all patterns.
        std::vector<std::string> filter_pats;
        {
            std::string_view f = dump_metaprog_filter;
            while (!f.empty()) {
                auto comma = f.find(',');
                std::string_view part = (comma == std::string_view::npos) ? f : f.substr(0, comma);
                while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
                while (!part.empty() && part.back()  == ' ') part.remove_suffix(1);
                if (!part.empty()) filter_pats.emplace_back(part);
                if (comma == std::string_view::npos) break;
                f.remove_prefix(comma + 1);
            }
        }
        auto matches_filter = [&](const EmitProvenance& ctx) {
            if (filter_pats.empty()) return true;  // no filter = all
            std::string base_noext = std::string(basename_no_ext(ctx.src_file));
            // Basename WITH extension — for `<file.logos>:<line>` selectors.
            std::string base_full;
            {
                auto slash = ctx.src_file.find_last_of('/');
                base_full = (slash == std::string::npos) ? ctx.src_file : ctx.src_file.substr(slash + 1);
            }
            std::string line_str = std::to_string(ctx.src_line);
            std::string fl_noext = base_noext + ":" + line_str;
            std::string fl_full  = base_full  + ":" + line_str;
            std::string fl_path  = ctx.src_file + ":" + line_str;
            for (const auto& pat : filter_pats) {
                if (pat == "*") return true;
                if (ctx.callee_name.find(pat) != std::string::npos) return true;
                if (!ctx.trigger.empty() && ctx.trigger.find(pat) != std::string::npos) return true;
                if (!ctx.target_name.empty() && ctx.target_name.find(pat) != std::string::npos) return true;
                if (fl_noext.find(pat) != std::string::npos) return true;
                if (fl_full.find(pat)  != std::string::npos) return true;
                if (fl_path.find(pat)  != std::string::npos) return true;
                if (ctx.src_file.find(pat) != std::string::npos) return true;
            }
            return false;
        };

        // Render each emit-tracked doc. The provenance vector parallels
        // g_asts; entries left as nullopt are docs the user wrote, not
        // metafn output.
        for (size_t i = 0; i < ast_provenance.size(); ++i) {
            if (!ast_provenance[i]) continue;
            if (i >= asts.size()) continue;
            const auto& ctx = *ast_provenance[i];
            if (!matches_filter(ctx)) continue;
            std::string base_file = basename_no_ext(ctx.src_file);
            if (base_file.empty()) base_file = "unknown";
            std::string label = ctx.callee_name.empty()
                ? (ctx.trigger.empty() ? std::string{"emit"} : ctx.trigger)
                : ctx.callee_name;
            std::string slot = sanitize(label) + "__" + sanitize(base_file)
                + "_" + std::to_string(ctx.src_line);
            // Disambiguate when the same trigger fires N times on the same line.
            std::string dir = dump_metaprog_dir + "/" + slot;
            int suffix = 0;
            std::string trial = dir;
            while (::mkdir(trial.c_str(), 0755) != 0) {
                if (errno != EEXIST) break;
                trial = dir + "_" + std::to_string(++suffix);
            }
            dir = trial;
            mkdir_p(dir);

            auto* h = asts[i].holder();
            auto root_off = logos::writ::WritAccess::root_offset(asts[i]);
            std::string body =
                logos::compiler::render_module_source_for_dump(h, root_off);
            auto fn_names =
                logos::compiler::collect_fn_names_for_dump(h, root_off);

            std::string header;
            header += "// Auto-generated by logosc --dump-metaprog\n";
            header += "// metacall callee: " + ctx.callee_name + "\n";
            if (!ctx.trigger.empty()) header += "// trigger:          #[" + ctx.trigger + "]\n";
            if (!ctx.target_name.empty()) header += "// target:           " + ctx.target_name + "\n";
            header += "// site:             " + ctx.src_file + ":" + std::to_string(ctx.src_line) + "\n";
            header += "// metaprog iter:    " + std::to_string(ctx.iter_seq) + "\n";
            header += "// ast index:        " + std::to_string(i) + "\n";
            if (!fn_names.empty()) {
                header += "// post-mono / post-mlirgen: see ../_global_post_mono.mlir\n";
                header += "//                          and ../_global_post_mlirgen.ll;\n";
                header += "//                          grep names in ./post_mono_index.txt\n";
            }
            header += "\n";
            write_file(dir + "/post_quote.logos", header + body);

            // Per-metacall index: navigable fn names to grep in global IR
            // snapshots. Names are pre-mangling — sema may prefix `pkg$` or
            // `pkg.Type__`, mono may suffix `__T1__T2`; substring-match is
            // robust to both. Empty for emit docs that produced no fns
            // (rare — usually annotations or const_defs).
            if (!fn_names.empty()) {
                std::string idx;
                idx += "# Bare fn names defined by this metacall's emitted AST.\n";
                idx += "# Sema/mono may prefix pkg/type qualifiers and suffix mono\n";
                idx += "# args; substring-grep `<name>` in:\n";
                idx += "#   - ../_global_post_mono.mlir   (post-mono MLIR module)\n";
                idx += "#   - ../_global_post_mlirgen.ll  (post-mlirgen LLVM IR)\n";
                idx += "#\n";
                for (const auto& n : fn_names) idx += n + "\n";
                write_file(dir + "/post_mono_index.txt", idx);
            }

            per_metacall_dirs.emplace_back(i, dir);
        }
    }

    // ── ADR 0021 §3 (Phase 2b): mono → metaclass-factory demand drain ────
    // The terminal tail below (hook strip → reflection → pre-mono borrow →
    // mono) runs in a bounded loop. When the terminal mono surfaces factory
    // demands (`CtrClass<CFG>` instantiations recorded by CFG content
    // hash), the driver renders one
    //   `metacall __container_factory("<016x hash>", "<CFG doc source>");`
    // chunk per demand into the fresh `logos.gen` package, feeds it through
    // logos_emit_source, re-enters the metaprog dispatch (which JIT-invokes
    // the factory through the ordinary metacall-item thunk and splices/emits
    // its items), re-runs the terminal sema, and loops so the tail re-checks
    // the enlarged program.
    //
    // Driver-side dedup is load-bearing: mono's factory_demand_hashes_ is
    // per-Mono-instance, so each fresh mono pass re-fires demands for configs
    // whose satisfaction is not yet consulted. Re-fires of a drained hash are
    // STRUCTURAL and expected — the CtrClass<CFG> marker struct itself
    // re-instantiates every round (the demand hook fires on marker
    // instantiation, not on an unresolved impl). The satisfaction signal
    // (Phase 4a) is therefore a program-content probe, not the re-fire: after
    // a drained round the program must actually CONTAIN the generated family
    // (any `Hs<hex>`-named function — handle statics, node methods, the
    // CtrFamily impl fns all carry the hash-derived family name). Absence
    // after a drain round = the factory ran but produced nothing for that
    // config → hard error instead of a silent create_ctr resolution failure.
    std::unordered_set<uint64_t>& drained_factory_hashes = g_early_drained_hashes;
    constexpr int kMaxFactoryDrainRounds = 3;
    // UnitGraph §1.4 phase A. Rebuilt from the post-sema program at the top of
    // EVERY drain round, because a round emits new families and the graph must
    // see them; the last round's build is the one the backend would consume.
    // Built here rather than after mono because metacall_sites — the Metacall
    // edges — do not survive mono.
    logos::compiler::UnitGraph unit_graph =
        logos::compiler::UnitGraph::build(prog, filenames, ast_unit_key, from_binary,
                                          unit_order_facts);
    for (int drain_round = 0; ; ++drain_round) {
    // §1.4: the accumulated facts, not this program's metacall_sites — the
    // drain loops above emptied those, which is why the graph used to report
    // every unit independent on a module built entirely out of case-1 edges.
    unit_order_facts.note_program(prog);
    unit_graph = logos::compiler::UnitGraph::build(prog, filenames, ast_unit_key,
                                                   from_binary, unit_order_facts);
    if (std::getenv("LOGOS_TRACE_PHASES")) {
        size_t declared_asts = 0;
        for (auto& k : ast_unit_key) if (!k.empty()) ++declared_asts;
        auto _ugc = unit_graph.census();
        std::fprintf(stderr,
            "unit_graph: asts=%zu unit_key_array=%zu emitter-DECLARED=%zu | "
            "order=%s rounds=%zu facts=%zu edges=%zu unresolved=%zu external=%zu\n",
            asts.size(), ast_unit_key.size(), declared_asts,
            _ugc.order_established ? "DERIVED" : "TOTAL-ORDER-FALLBACK",
            _ugc.order_rounds, _ugc.order_facts, _ugc.edges,
            _ugc.unresolved_providers, _ugc.external_providers);
    }

    // Factory availability, probed on the post-sema (pre-mono/prune) program:
    // an emitted `use` cannot LOAD a module, so the drain chunk's
    // `use logos.lcm.canon.container_item;` resolves only when the program
    // already pulled the handler module in (any unit declaring containers
    // does; plain CtrClass users must import it explicitly). Mirrors
    // lower_container_def's func_overloads_ gate, at driver level: the
    // factory's bare name must be present among the program's functions.
    bool factory_available = false;
    for (const auto& f : prog.functions) {
        if (f && logos::compiler::bare_fn_name(f.name()) == "__container_factory") {
            factory_available = true;
            break;
        }
    }

    // Phase 7 slice 19: strip metaprog hook fns from the FINAL prog. Their
    // bodies reference host-only symbols (logos_emit_source, etc.) that the
    // user's compiled artifact has no business carrying — they're purely
    // compile-time machinery. Hooks are still validated (sema lowered them)
    // but won't reach mono / MLIR / linker.
    {
        std::set<std::string> hook_names;
        for (const auto& mh : prog.metaprog_handlers) hook_names.insert(std::string(mh.hook_fn()));
        prog.functions.erase(
            std::remove_if(prog.functions.begin(), prog.functions.end(),
                [&](const auto& f) {
                    return hook_names.count(std::string(logos::compiler::bare_fn_name(f.name()))) > 0;
                }),
            prog.functions.end());
    }

    prog.binary_symbols = binary_symbols;

    // ── Step 2b++: PRE-mono borrow check (P2-10) ─────────────────
    // Monomorphization drops generic templates (replacing them with concrete
    // specializations), so a generic fn that is NEVER instantiated would never
    // be borrow-checked. Run the borrow checker on the pre-mono program too so
    // generic bodies are checked directly (Rust parity); move tracking is
    // imprecise on TypeVars so this runs exclusivity-only — concrete moves are
    // checked on the monomorphized specializations by the post-mono pass.
    prog = logos::compiler::borrow_check(std::move(prog), /*generic_templates_only=*/true);
    prog.print_diags(stderr);
    if (!prog.ok()) return 1;

    // ADR 0064 I3: the IDL driver ends here, the program checked: sema closed the exports.
    if (emit_idl_flag)
        return logos::compiler::emit_idl_description(
            prog, std::string(output_path) == "output.o" ? std::string() : std::string(output_path),
            emit_idl_cxx_flag ? logos::compiler::IdlTarget::Cxx : logos::compiler::IdlTarget::Description,
            std::filesystem::path(input_path).filename().string());

    // ── Step 2c: Monomorphization (also emits L-IR Writ mirror) ─
    {
        logos::compiler::MonoOpts mopts;
        mopts.stdlib_exports = &stdlib_exports;
        mopts.defer_trait_item_misses = true;   // reported below, when the drain ends
        // ADR 0045 D3. LOGOS_MONO_ALL_ROOTS=1: every function a root (the layout gate, A/B).
        mopts.program_roots = !std::getenv("LOGOS_MONO_ALL_ROOTS");
        prog.share_generics = opt_level == 0 || std::getenv("LOGOS_SHARE_GENERICS");  // ADR 0050 D9; env = the A/B
        prog = logos::compiler::mono_pass(std::move(prog), std::move(mopts));
    }
    prog.print_diags(stderr);
    if (!prog.ok()) return 1;
    report("mono");

    // ── UnitGraph §1.3 phase B ───────────────────────────────────
    // fn → unit over the post-mono program. Re-filled each round for the same
    // reason phase A is rebuilt; the final round leaves the graph the backend
    // would use. Slice 1 consumes it for NOTHING — it is measured and written.
    unit_graph.assign_ownership(prog);
    // `--emit-units` with no explicit path derives one from -o, resolved HERE
    // because -o may be parsed after the flag.
    const std::string units_out =
        !emit_units_flag ? std::string{}
        : emit_units_path.empty() ? std::string(output_path) + ".units"
                                  : emit_units_path;
    if (!units_out.empty()) unit_graph.write_sidecar(units_out, {});
    if (!units_out.empty() || std::getenv("LOGOS_TRACE_PHASES")) {
        auto c = unit_graph.census();
        // Same fields, same order, same spelling as emit_module's line: two
        // drivers printing "the same" census two ways is how the two answers
        // start disagreeing without anyone noticing.
        std::fprintf(stderr,
            "unit_graph: units=%zu edges=%zu levels=%zu max_level_width=%zu "
            "bootstrap_cycles=%zu | order=%s (rounds=%zu facts=%zu unresolved=%zu "
            "external=%zu) | "
            "fns=%zu dep=%zu module=%zu | declared=%zu derived=%zu unreferenced=%zu | "
            "non_common=%zu of module (%.1f%%) largest_unit=%zu\n",
            c.units, c.edges, c.levels, c.max_level_width, c.bootstrap_cycles,
            c.order_established ? "DERIVED" : "TOTAL-ORDER-FALLBACK",
            c.order_rounds, c.order_facts, c.unresolved_providers,
            c.external_providers,
            c.fns_total, c.fns_dependency, c.fns_module(),
            c.fns_declared, c.fns_derived, c.fns_unreferenced,
            c.fns_non_common,
            c.fns_module() ? 100.0 * (double)c.fns_non_common / (double)c.fns_module() : 0.0,
            c.largest_unit_fns);
        // The bound, next to the attribution rate — see the emit_module copy.
        std::fprintf(stderr,
            "unit_graph: parallel bound = %.2fx  (largest unit %zu fns of %zu "
            "total; Common holds %zu = %.1f%%)\n",
            c.parallel_bound(), c.largest_unit_fns, c.fns_total, c.fns_common(),
            c.fns_total ? 100.0 * (double)c.fns_common() / (double)c.fns_total : 0.0);
        std::fprintf(stderr,
            "unit_graph: derivation reach — bodies=%zu callee_hits=%zu callee_misses=%zu\n",
            c.bodies_walked, c.callee_hits, c.callee_misses);
    }

    if (const char* v = std::getenv("LOGOS_VERIFY_UNITS"); v && v[0] && v[0] != '0') {
        std::vector<std::string> msgs;
        auto vr = unit_graph.verify_against_mangled_tags(prog, msgs);
        for (auto& m : msgs) std::fprintf(stderr, "%s\n", m.c_str());
        std::fprintf(stderr,
            "unit-verify: tags=%zu tagged_fns=%zu in_common=%zu split=%zu merged=%zu\n",
            vr.tags_seen, vr.fns_tagged, vr.tagged_in_common,
                vr.split_families, vr.merged_units);
        if (vr.bad()) {
            std::fprintf(stderr,
                "logosc: LOGOS_VERIFY_UNITS: the DECLARED unit partition and the "
                "family tag in the mangled link names disagree. One of the two is "
                "wrong and both are used; refusing to continue.\n");
            return 1;
        }
    }
    // ── Drain decision ───────────────────────────────────────────
    // A trait item mono found no impl for is a malfunction once no further
    // round can add impls (ADR 0030 S8 row 6: nothing composes a name for it).
    auto report_trait_item_misses = [&]() -> bool {
        for (auto& m : prog.trait_item_misses) std::fprintf(stderr, "mono: internal: %s\n", m.c_str());
        return prog.trait_item_misses.empty();
    };
    if (prog.factory_demands.empty()) {
        if (!report_trait_item_misses()) return 1;
        break;
    }

    // Deep-copy the fresh (not-yet-drained) demands: `prog` is replaced by
    // the re-sema below while the chunk loop still reads them.
    std::vector<logos::compiler::lir::LProgram::FactoryDemand> fresh_demands;
    for (const auto& fd : prog.factory_demands)
        if (!drained_factory_hashes.count(fd.cfg_hash)) fresh_demands.push_back(fd);

    // ── Satisfaction probe (Phase 4a) ────────────────────────────────────
    // Every re-fired already-drained demand must be backed by its generated
    // family in THIS program. Probe: any function whose (bare or mangled)
    // name contains the hash-derived family name `Hs<016x>` — create/open/
    // insert/get_or/size and the node methods all carry it. Cheap: runs only
    // for hashes that survived a drain round, and the 16-hex-digit needle
    // cannot false-positive.
    for (const auto& fd : prog.factory_demands) {
        if (!drained_factory_hashes.count(fd.cfg_hash)) continue;
        char hex[17];
        std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)fd.cfg_hash);
        std::string fam = std::string("Hs") + hex;
        bool present = false;
        for (const auto& f : prog.functions) {
            if (f && std::string_view(f.name()).find(fam) != std::string_view::npos) {
                present = true;
                break;
            }
        }
        if (!present) {
            std::fprintf(stderr,
                "logosc: metaclass: factory failed to produce the family for "
                "@hs_%s (demand %s<@hs_%s>, %s — drained, but no %s* function "
                "exists after the drain round)\n",
                hex, fd.base.c_str(), hex, fd.cname.c_str(), fam.c_str());
            return 1;
        }
    }

    if (fresh_demands.empty()) {
        // Steady state: every demand drained + family present. But a demand
        // sema (re-)marked REQUIRED in THIS round means the post-drain
        // re-sema still had to defer a diagnostic against the marker — the
        // factory produced the family yet not the impl the use site needs.
        for (const auto& fd : prog.factory_demands) {
            if (!fd.required) continue;
            std::fprintf(stderr,
                "logosc: metaclass: factory did not satisfy the deferred "
                "trait obligation for %s<@hs_%016llx> (%s) — the CtrFamily "
                "impl is missing after the drain round\n",
                fd.base.c_str(), (unsigned long long)fd.cfg_hash, fd.cname.c_str());
            return 1;
        }
        if (!report_trait_item_misses()) return 1;
        break;
    }

    if (!factory_available) {
        // A REQUIRED demand (sema deferred a create_ctr-style diagnostic
        // against it) cannot proceed without the factory — hard error, with
        // the fix spelled out. Purely structural demands stay a note: the
        // CtrClass marker template instantiates fine on its own
        // (metaclass identity is meaningful without the family).
        for (const auto& fd : fresh_demands) {
            if (!fd.required) continue;
            std::fprintf(stderr,
                "logosc: metaclass: %s<@hs_%016llx> (%s) requires the "
                "container factory, but logos.lcm.canon.container_item is "
                "not loaded — add `use logos.lcm.canon.container_item;` to "
                "the declaring unit (ADR 0021 Phase 4a)\n",
                fd.base.c_str(), (unsigned long long)fd.cfg_hash, fd.cname.c_str());
            return 1;
        }
        std::fprintf(stderr,
            "metaclass: %zu factory demand(s) pending but "
            "logos.lcm.canon.container_item is not loaded — drain skipped "
            "(import the handler module to run the factory; ADR 0021 Phase 2b)\n",
            fresh_demands.size());
        break;
    }
    if (drain_round + 1 >= kMaxFactoryDrainRounds) {
        std::fprintf(stderr,
            "logosc: metaclass factory drain did not converge in %d rounds "
            "(%zu demand(s) still fresh)\n",
            kMaxFactoryDrainRounds, fresh_demands.size());
        return 1;
    }

    // Render + emit one metacall chunk per fresh demand. The emit globals
    // (g_asts/g_filenames/…) are still wired from the splice phase above;
    // g_any_emitted pointed at a splice-loop local that is gone — rewire.
    bool drain_any_emitted = false;
    g_any_emitted = &drain_any_emitted;
    bool emitted_chunk = false;
    for (const auto& fd : fresh_demands) {
        std::string chunk = factory_chunk(prog, fd.cfg_hash);
        if (chunk.empty()) {
            std::fprintf(stderr,
                "logosc: metaclass: demand %s<@hs_%016llx> (%s) has no captured "
                "CFG document (sema wstatic_cfgs gap)\n",
                fd.base.c_str(), (unsigned long long)fd.cfg_hash, fd.cname.c_str());
            return 1;
        }
        char hex[17];
        std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)fd.cfg_hash);
        if (logos_emit_source(chunk.c_str())) emitted_chunk = true;
        drained_factory_hashes.insert(fd.cfg_hash);
        std::fprintf(stderr, "metaclass: factory drained @hs_%s\n", hex);
    }
    if (!emitted_chunk) break;  // defensive: emit-seen dedup swallowed everything

    // Re-enter the metaprog dispatch: it discovers the chunks' METACALL_ITEM
    // sites, JIT-compiles + invokes the factory thunks (splicing/emitting the
    // factory's items) and marks the sites DONE. Options mirror the Step 2b
    // discovery-loop wiring.
    {
        auto dopts = dispatch_opts();
        if (logos::compiler::run_metaprog_dispatch(
                asts, filenames, from_binary, pre_dispatch_entry_idx, dopts) != 0)
            return 1;
    }

    // Terminal re-sema so the factory-emitted items join the program; the
    // loop then re-runs the tail (hook strip, reflection, borrow, mono) on
    // the enlarged program. --test mode re-semas with cache-less options for
    // the same reason the runner synthesis does (the shared cache's persisted
    // user-fn tables re-flag re-walked fns as duplicates).
    {
        logos::compiler::SemaOptions drain_opts = default_opts;
        if (test_mode) {
            drain_opts = logos::compiler::SemaOptions{};
            drain_opts.cfg_flags = cfg_flags;
            drain_opts.implicit_prelude = implicit_prelude_pkg;   // scope survives (#438)
            drain_opts.module_name_to_id = module_name_to_id;
            drain_opts.module_prelude = module_prelude;
        }
        drain_opts.ast_unit_key = ast_unit_key;   // UnitGraph §1.2 — refreshed; the array GROWS
        drain_opts.ast_home = ast_home;
        prog = logos::compiler::sema_lower(asts, filenames, from_binary,
                                           drain_opts, is_lazy, module_ids);
        unit_order_facts.note_program(prog);   // §1.4
    }
    prog.print_diags(stderr);
    if (!prog.ok()) return 1;
    if (!prog.metacall_sites.empty()) {
        std::fprintf(stderr,
            "logosc: metaclass factory drain surfaced new metacall sites; "
            "unsupported inside the drain loop (ADR 0021 Phase 2b)\n");
        return 1;
    }

    }  // factory drain loop

    // ── the fixpoint stopped moving: what did it never get? ──────
    // Every producer has now had its last chance — the metaprog rounds, the
    // plan instantiations, and the post-mono factory drain are all behind us.
    // A demand still standing here was never satisfied, and saying so is the
    // whole reason a deferral records WHO it waits for: without this the same
    // situation surfaces as a cascade somewhere downstream (an "undefined
    // function" at a call site, an "unknown type" inside generated code) with
    // nothing pointing back at the thing that never got produced.
    if (prog.has_pending()) {
        for (const auto& p : prog.pending)
            std::fprintf(stderr,
                "%s:%d: error: %s is still waiting for %s — %s never produced "
                "it\n",
                p.file.c_str(), p.line,
                p.where.empty() ? "this program" : p.where.c_str(),
                p.what.c_str(), p.who.c_str());
        return 1;
    }

    // ── Step 2d: Borrow checking ─────────────────────────────────
    prog = logos::compiler::borrow_check(std::move(prog));
    prog.print_diags(stderr);
    if (!prog.ok()) return 1;
    report("borrow");

    // MC1.2: drop synthesised metacall thunks before final codegen — their
    // bodies reference JIT-only host shims (logos_emit_item_blob_subst,
    // logos_quote_expr_subst, …) which aren't defined in the user binary.
    prog.functions.erase(
        std::remove_if(prog.functions.begin(), prog.functions.end(),
            [](const auto& f) {
                return f && logos::compiler::sym::is_metacall_thunk(f.name());
            }),
        prog.functions.end());

    // ── Steps 3-6: shared MLIR/LLVM lowering tail (compile_pipeline.cpp).
    // Handles mlir_gen → MLIR→LLVM lowering → opt pipeline → object emission.
    // Honors the --emit-mlir / --emit-llvm short-circuits internally.
    {
        logos::compiler::LowerEmitOpts lopts;
        lopts.opt_level         = opt_level;
        lopts.function_sections = true;
        lopts.emit_mlir         = emit_mlir;
        lopts.emit_llvm         = emit_llvm;
        lopts.emit_llvm_opt     = emit_llvm_opt;
        lopts.overflow_checks   = overflow_checks;
        lopts.rtti              = rtti;
        lopts.target_cpu        = target_cpu;
        lopts.debug_info        = debug_g;
        lopts.source_path       = input_path ? input_path : "";
        lopts.dump_metaprog_dir = dump_metaprog_dir;
        int rc = logos::compiler::lower_and_emit_object(prog, output_path, lopts);
        if (rc != 0) return rc;
        report("codegen+write");
        if (emit_mlir || emit_llvm || emit_llvm_opt) return 0;
    }

    std::fprintf(stderr, "logosc: wrote %s\n", output_path);

    // LOGOS_TEXT_SIZE=1 — invoke `nm --print-size --size-sort --radix=d` on
    // the freshly-written object, dump top symbols by .text size to stderr.
    // Counterpart to LOGOS_MONO_STATS for measuring how monomorphization
    // decisions translate into actual emitted code size.
    if (const char* e = std::getenv("LOGOS_TEXT_SIZE"); e && e[0] != '0' && e[0] != '\0') {
        size_t top = 20;
        if (const char* n = std::getenv("LOGOS_TEXT_SIZE_TOP"))
            if (size_t v = std::strtoul(n, nullptr, 10); v > 0) top = v;
        // `nm --print-size --size-sort --radix=d <file>` lists symbols with
        // non-zero size, ascending. Pipe through `tail -N` for top-N.
        std::string cmd = "nm --print-size --size-sort --radix=d ";
        cmd += output_path;
        cmd += " 2>/dev/null | awk '$3 ~ /^[Tt]$/ {print}' | tail -";
        cmd += std::to_string(top);
        std::fprintf(stderr, "[text-size] top %zu .text symbols in %s by size:\n",
                     top, output_path);
        std::fflush(stderr);
        std::system(cmd.c_str());
        // Also dump total .text size via `size`.
        std::string sz = "size --format=sysv ";
        sz += output_path;
        sz += " 2>/dev/null | awk '$1==\".text\" {printf \"[text-size] .text total=%s bytes\\n\", $2}'";
        std::system(sz.c_str());
    }

    // --stats: print a per-phase breakdown of compile time. Top-level phases
    // are wall-clock-disjoint (sum to wall-clock); metaprog/metacall iters'
    // sub-phases are NESTED inside the top-level "sema+lower (final)" sample,
    // so we report them separately and label them as a subset.
    if (stats_flag) {
        auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t_compile_start).count();
        // Three buckets: top-level (iter<0), metaprog iters (iter>=0, label
        // unprefixed), metacall iters (iter>=0, label starts with "mc_").
        std::map<std::string, int64_t> top_by_label;
        std::map<std::string, int>     top_count;
        std::map<std::string, int64_t> mp_by_label;
        std::map<std::string, int>     mp_count;
        std::map<std::string, int64_t> mc_by_label;
        std::map<std::string, int>     mc_count;
        int64_t mp_total = 0, mc_total = 0;
        int     mp_iters = 0,  mc_iters = 0;
        std::set<std::string> count_rows;   // labels whose value is a count, not ms
        for (auto& s : top_stats.samples) {
            if (s.count) count_rows.insert(s.label.rfind("mc_", 0) == 0 ? s.label.substr(3) : s.label);
            if (s.iter < 0) {
                top_by_label[s.label] += s.ms;
                top_count[s.label]    += 1;
            } else if (s.label.rfind("mc_", 0) == 0) {
                std::string short_label = s.label.substr(3);
                mc_by_label[short_label] += s.ms;
                mc_count[short_label]    += 1;
                if (s.label.substr(3, 1) != " ") mc_total += s.ms;   // an indented label is a COUNT row
                if (s.iter + 1 > mc_iters) mc_iters = s.iter + 1;
            } else {
                mp_by_label[s.label] += s.ms;
                mp_count[s.label]    += 1;
                if (s.label.substr(0, 1) != " ") mp_total += s.ms;   // an indented label is a COUNT row
                if (s.iter + 1 > mp_iters) mp_iters = s.iter + 1;
            }
        }
        auto rule = "─────────────────────────────────────────────";
        std::fprintf(stderr, "%s\n", rule);
        std::fprintf(stderr, "  --stats : phase timings (ms)\n");
        std::fprintf(stderr, "%s\n", rule);
        std::fprintf(stderr, "  Top-level pipeline   (sums to wall-clock)\n");
        for (auto& [label, ms] : top_by_label) {
            std::fprintf(stderr, "    %-26s %8lld  (×%d)\n",
                         label.c_str(), (long long)ms, top_count[label]);
        }
        if (!mp_by_label.empty()) {
            std::fprintf(stderr, "%s\n", rule);
            std::fprintf(stderr, "  Metaprog dispatch iters  (NESTED in sema+lower)\n");
            std::fprintf(stderr, "  iterations: %d\n", mp_iters);
            for (auto& [label, ms] : mp_by_label) {
                std::fprintf(stderr, "    %-26s %8lld  (×%d)%s\n", label.c_str(), (long long)ms,
                             mp_count[label], count_rows.count(label) ? " count" : "");
            }
            std::fprintf(stderr, "    %-26s %8lld\n",
                         "subtotal", (long long)mp_total);
        }
        if (!mc_by_label.empty()) {
            std::fprintf(stderr, "%s\n", rule);
            std::fprintf(stderr, "  Metacall thunk iters     (NESTED in sema+lower)\n");
            std::fprintf(stderr, "  iterations: %d\n", mc_iters);
            for (auto& [label, ms] : mc_by_label) {
                std::fprintf(stderr, "    %-26s %8lld  (×%d)%s\n", label.c_str(), (long long)ms,
                             mc_count[label], count_rows.count(label) ? " count" : "");
            }
            std::fprintf(stderr, "    %-26s %8lld\n",
                         "subtotal", (long long)mc_total);
        }
        if (g_cb_parse_as.calls || g_cb_emit_item.calls) {
            std::fprintf(stderr, "%s\n", rule);
            std::fprintf(stderr, "  Metaprogram callbacks    (NESTED in JIT runs)\n");
            for (auto [label, st] : {std::pair<const char*, CallbackStat*>{"parse_as", &g_cb_parse_as},
                                     std::pair<const char*, CallbackStat*>{"emit item (splice)", &g_cb_emit_item}})
                std::fprintf(stderr, "    %-26s %8lld  (×%lld)\n", label,
                             (long long)(st->ns / 1000000), (long long)st->calls.load());
        }
        int64_t top_sum = 0;
        for (auto& [label, ms] : top_by_label) top_sum += ms;
        std::fprintf(stderr, "%s\n", rule);
        std::fprintf(stderr, "  %-28s %8lld\n", "top-level unaccounted", (long long)(total_ms - top_sum));
        std::fprintf(stderr, "  %-28s %8lld\n", "wall-clock total", (long long)total_ms);
        std::fprintf(stderr, "%s\n", rule);
    }

    // Exit without unwinding main's frame: freeing the sema cache, the program
    // and the binary-symbol set one node at a time is work the OS does at once.
    std::fflush(nullptr);
    std::exit(0);
}
