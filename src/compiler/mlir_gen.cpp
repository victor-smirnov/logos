// Logos project — https://github.com/victor-smirnov/logos
//
// MLIRGen — lower Logos L-IR to MLIR.
//
// Input: lir::LProgram (typed IR produced by sema_lower()).
// Output: mlir::ModuleOp.
//
// All type information is pre-computed in L-IR — no Writ lookups here.
//
// This file: generate(), struct/array helpers, public mlir_gen() function.
// Method definitions split across mlir_gen_types.cpp, mlir_gen_fn.cpp,
// mlir_gen_stmt.cpp, mlir_gen_expr.cpp, mlir_gen_dyn.cpp.

#include "mlir_gen_impl.hpp"
#include "compile_pipeline.hpp"
#include <mlir/Dialect/DLTI/DLTI.h>
#include <mlir/Target/LLVMIR/Import.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/ADT/StringMap.h>
#include <llvm/ADT/StringSet.h>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <cstdio>
#include <llvm/Support/raw_ostream.h>
#include <cstdlib>
#include <deque>
#include <functional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace logos::compiler {

using namespace lir;

namespace {

// Per-phase timer for `LOGOS_MLIR_PHASE_TIMING=1`. Cheap (steady_clock::now)
// when disabled-once-at-init.
struct MlirPhaseTimer {
    bool enabled;
    std::chrono::steady_clock::time_point t0;
    MlirPhaseTimer() {
        const char* e = std::getenv("LOGOS_MLIR_PHASE_TIMING");
        enabled = e && e[0] && e[0] != '0';
    }
    void reset() { t0 = std::chrono::steady_clock::now(); }
    void tick(const char* phase) {
        if (!enabled) { reset(); return; }
        auto t1 = std::chrono::steady_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
        std::fprintf(stderr, "[mlir-phase] %-32s %6ld us\n", phase, (long)ms);
        t0 = t1;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Target data layout — the ONE answer to "how many bytes does a value occupy"
// ---------------------------------------------------------------------------
//
// An MLIR module with no `dlti.dl_spec` answers every `mlir::DataLayout` query
// from `getDefaultABIAlignment`, whose integer rule is
//     width < 64 ? PowerOf2Ceil(bytes) : 4
// so i64/i128 get ABI ALIGNMENT 4 and `{i32, i64}` sizes as 12, not 16. Every
// value copy sized from that DataLayout (array-literal element memcpy, inline
// struct field memcpy, `[v; N]` fill stride) then dropped the trailing bytes of
// the copied value — a struct whose first field is narrower than 64 bits lost
// the top half of the field after it, silently.
//
// Attaching the BACKEND's data layout makes `mlir::DataLayout` and ISel the same
// oracle. The `llvm.data_layout` string rides along so the translated LLVM
// module carries it too (it used to reach the backend with a triple and no
// layout, i.e. LLVM's default layout, not the target's).
void MLIRGenImpl::attach_target_data_layout(mlir::ModuleOp mod) {
    std::string dl_str = target_data_layout_string(target_cpu_);
    if (dl_str.empty()) return;
    llvm::DataLayout dl(dl_str);
    // The spec attribute is a DLTI attribute — the dialect must be loaded no
    // matter which of mlir_gen's callers built the context.
    builder_.getContext()->getOrLoadDialect<mlir::DLTIDialect>();
    if (auto spec = mlir::translateDataLayout(dl, builder_.getContext())) {
        std::vector<std::pair<std::string, mlir::DataLayoutEntryInterface>> keyed;
        for (mlir::DataLayoutEntryInterface e : spec.getEntries()) {
            std::string key;
            llvm::raw_string_ostream os(key);
            if (auto t = llvm::dyn_cast<mlir::Type>(e.getKey())) t.print(os);
            else llvm::cast<mlir::StringAttr>(e.getKey()).print(os);
            keyed.emplace_back(std::move(key), e);
        }
        std::sort(keyed.begin(), keyed.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<mlir::DataLayoutEntryInterface> entries;
        for (auto& [key, e] : keyed) entries.push_back(e);
        mod->setAttr(mlir::DLTIDialect::kDataLayoutAttrName,
                     mlir::DataLayoutSpecAttr::get(builder_.getContext(), entries));
    }
    mod->setAttr("llvm.data_layout", builder_.getStringAttr(dl_str));
}

// ---------------------------------------------------------------------------
// MLIRGenImpl::generate — top-level lowering pipeline
// ---------------------------------------------------------------------------

mlir::OwningOpRef<mlir::ModuleOp> MLIRGenImpl::generate(const LProgram& prog) {
    MlirPhaseTimer pt;
    pt.reset();

    auto mod = mlir::ModuleOp::create(loc_);
    attach_target_data_layout(mod);

    prog_   = &prog;
    link_name_cache_.clear();
    mirror_ = prog.mirror_table.get();

    // Coexistence: module-qualify type-keyed symbol names (drop glue, vtables,
    // mono insts) consistently with sema/mono so emitted defs match their uses.
    TypeModuleScope _type_module_scope(&prog.pkg_module_ids);
    LangItemsScope _lang_items_scope(&prog.lang_items);
    // Codegen names no region either (Rust erases them before codegen); every
    // name here must match the one mono built. See TypeStrRegionsErased.
    TypeStrRegionsErased _regions_erased;

    // G156-1: consume the carried ambiguous-type-name set (computed ONCE in
    // sema from the full unpruned universe, preserved by mono). Recomputing from
    // prog.structs here would see mono's PRUNED universe → a smaller set → the
    // tag would be dropped at a name sema/mono tagged → definition≠use. Read the
    // carried ObjectMapRef into a local set for the thread_local.

    // Pass 0: build struct lookup table so register_tagged_enum can compute
    // payload sizes from LogosType field trees (logos_abi_byte_size).
    for (auto& sd : prog.structs) {
        std::string sd_name(sd.name()), sd_pkg(sd.pkg());
        std::string key = qualify_pkg(sd_pkg, sd_name);
        all_struct_defs_[key] = sd;
        // Bare alias for legacy paths that haven't been threaded with pkg.
        // First-registered wins on collision (matches the legacy global-
        // namespace behavior; cross-pkg same-name structs surface via the
        // qualified entry).
        if (!sd_pkg.empty() && !all_struct_defs_.count(sd_name))
            all_struct_defs_[sd_name] = sd;
        // Coexistence + G156-1: concrete_struct_name lookups (field access, DST
        // resolve) carry the folded "$M<...>" suffix — "$M<module_id>" for a
        // module type, or the ambiguous-name package fingerprint (stdlib incl.).
        // Register a matching alias so those lookups resolve to THIS package's
        // struct-def (the ambiguous-name distinctness that fixes the ODR class).
        // Generic-instance sd.name already carries the fold (built via
        // concrete_struct_name in mono) → suffix empty, no dup.
        std::string msuffix = type_module_suffix(sd_name, sd_pkg);
        if (!msuffix.empty()) {
            std::string qname = sd_name + msuffix;
            if (!all_struct_defs_.count(qname)) all_struct_defs_[qname] = sd;
            // and pkg-qualified, the spelling a struct_types_ key carries.
            if (std::string pq = qualify_pkg(sd_pkg, qname); !all_struct_defs_.count(pq)) all_struct_defs_[pq] = sd;
        }
    }

    // Pass 0.5: register enum types (needs all_struct_defs_ populated above).
    // Two passes for tagged enums: pre-register all NAMES first (stub
    // TaggedEnumInfo entries) so logos_to_mlir on a nested enum payload
    // (e.g. Option<Option<T>>::Some carrying Option<T>) resolves to
    // ptr_type rather than the discriminant scalar. Then fill in real
    // layouts in the second pass.
    for (auto& ed : prog.enums) {
        std::string ed_name(ed.name());
        // IDENTITY, NOT A LOOKUP KEY. The bare name is not one: two packages may
        // each declare `enum Ordering` (logos.lang.cmp and logos.lang.atomic both
        // do, and both are in the prelude's reach), and a bare-keyed map can hold
        // only one of them. Register the package-QUALIFIED key the way the struct
        // loop above does, and keep the bare entry as a legacy alias for the
        // readers that have only a name. Readers ask QUALIFIED-FIRST.
        enum_types_[qualify_pkg(ed.pkg(), ed_name)] = ed;
        enum_types_[ed_name] = ed;
        if (ed.has_payload()) {
            // SAME DEFECT, ONE REGISTRY OVER. The bare name is not an identity
            // here either: two packages each declaring a PAYLOAD enum of one
            // name shared this slot AND — because `register_tagged_enum` names
            // the identified LLVM struct `"enum." + name` and LLVM uniques
            // identified structs BY NAME — shared one set-once body. Measured on
            // the base binary with `ga::Sack{Nul,One(u8)}` against
            // `gb::Sack{Nul,One(i64)}`: sizeof read 16/16 where the truth is
            // 8/16, and `gb`'s round-trip returned 0 instead of its payload.
            std::string tkey = tagged_enum_key(ed.pkg(), ed_name);
            if (!tagged_enums_.count(tkey)) {
                TaggedEnumInfo stub;
                stub.name = tkey;
                tagged_enums_[tkey] = std::move(stub);
            }
            tagged_enum_alias_.emplace(ed_name, tkey);
        }
    }
    for (auto& ed : prog.enums) {
        if (ed.has_payload()) register_tagged_enum(ed);
    }
    // Enum value-repr: a nested enum payload's inline footprint depends on the
    // nested enum's own payload_bytes, but registration order is not guaranteed
    // inner-first — an outer enum registered before its nested enum sized that
    // payload from a 0-byte stub (under-sized → nested-enum memcpy/layout
    // corruption). Recompute every tagged enum's payload_bytes to a FIXPOINT
    // (sizes only ever grow) and re-set the `enum.NAME` body so all inline
    // footprints are correct regardless of order.
    {
        // Phase 1: recompute payload_bytes to a fixpoint (sizes only grow).
        bool changed = true;
        for (int pass = 0; changed && pass < 64; ++pass) {
            changed = false;
            for (auto& ed : prog.enums) {
                if (!ed.has_payload()) continue;
                auto it = tagged_enums_.find(tagged_enum_key(ed.pkg(), ed.name()));
                if (it == tagged_enums_.end()) continue;
                std::optional<Layout> backing;
                if (auto bt = ed.backing_type(pool_impl()))
                    backing = logos::compiler::layout::backing_layout(TypeRef(bt).kind());
                auto pl = enum_payload_of(ed, backing);
                auto grow = [&](uint64_t& have, uint64_t now) {
                    if (now > have) { have = now; changed = true; }
                };
                grow(it->second.payload_bytes,  pl.payload().size);
                grow(it->second.payload_align,  pl.payload().align);
                grow(it->second.prefixed_bytes, pl.prefixed().size);
                grow(it->second.prefixed_align, pl.prefixed().align);
            }
        }
        // Phase 2: set every tagged enum's identified-struct body ONCE, now
        // that all payload_bytes/_align are final (an identified LLVM struct
        // body is set-once — this is why register_tagged_enum defers it). The
        // payload is an aligned blob `[count x i<align*8>]` (count chosen so
        // count*align ≥ payload_bytes), so LLVM places it after the i32 disc
        // with the necessary padding and gives the enum align = max(4, align) —
        // an align-8 payload (i64/ptr/struct) is no longer mis-positioned at
        // offset 4. Matches layout_of(enum).
        auto i32 = builder_.getI32Type();
        for (auto& [name, info] : tagged_enums_) {
            if (!info.llvm_type) continue;
            // A payload of ZERO bytes is zero bytes. The floor `pb ? pb : 1`
            // that used to sit here gave `Option<ConvertError>` (payload = an
            // EMPTY struct) the body `{i32, [1 x i8]}` = 8 bytes, while
            // `layout_of` sized the same enum from payload_bytes = 0 and said
            // 4. Every read stepped 8 and `size_of` / the Vec stride said 4.
            // Found by verify_layout_engines on the stdlib's own iterators, not
            // by a failing program.
            uint64_t pb = info.prefixed ? info.prefixed_bytes : info.payload_bytes;
            uint64_t pa = info.prefixed ? info.prefixed_align : info.payload_align;
            if (!pa) pa = 1;
            uint64_t count = (pb + pa - 1) / pa;  // round up to whole elements
            auto elem = builder_.getIntegerType((unsigned)(pa * 8));
            auto payload = mlir::LLVM::LLVMArrayType::get(elem, count);
            // The primitive representation: one blob holding the union of the
            // `{ tag, fields... }` variant structs, tag at offset 0.
            // Phase 3.5: a niche-packed enum has NO disc word — its body is just
            // the payload (the niche-bearing pointer), so it is pointer-sized.
            if (info.niche.packed || info.prefixed)
                (void)info.llvm_type.setBody({payload}, false);
            else
                (void)info.llvm_type.setBody({i32, payload}, false);
        }
    }
    pt.tick("pass0 register types");

    // Register struct LLVM types (all_struct_defs_ already built above).
    for (auto& sd : prog.structs)
        if (!register_struct(sd)) {
            // #61: in a METAPROG FIXPOINT ROUND the program is a snapshot taken
            // before the metaprog finished emitting; a struct whose field type
            // does not exist yet is deferred, not refused. The FINAL gen keeps
            // the refusal (metaprog_round_ == false). Uses of the skipped
            // struct in THIS round still fail through the unknown-struct path.
            if (metaprog_round_) {
                if (std::getenv("LOGOS_TRACE_METAROUND_SKIP"))
                    std::fprintf(stderr,
                        "[metaround-skip] struct '%s' not registered this round\n",
                        std::string(sd.name()).c_str());
                continue;
            }
            return nullptr;
        }
    pt.tick("pass0 register_struct");

    for (auto& tav : prog.type_aliases)  // Stage E: TypeAliasView over the Writ mirror
        type_aliases_[std::string(tav.name())] =
            logos_to_mlir(tav.type(prog.type_pool.impl()));

    for (auto& cv : prog.consts) {  // Stage E: ConstView over the Writ mirror
        // G156-1: keyed by sema's identity, so same-name consts coexist.
        std::string cpkg(cv.pkg()), cname(cv.name());
        module_consts_[cpkg.empty() ? cname : cpkg + "::" + cname] = cv;
    }

    pt.tick("pass0 aliases+consts+ensure");

    // Pass 1: forward-declare all functions (structs, free fns).
    // Skip a fn's body emission iff the linker can find it in a binary
    // archive (libstdlib.a et al.) — emitting again would cause multiple-
    // definition link errors.
    //
    // Two distinct cases trigger a skip:
    //   1. fn.from_binary_module — sema lowered this from a `.writ0`
    //      member; the matching `.o` member is right next to it.
    //   2. fn.name is in binary_symbols AND the name carries mono mangling
    //      markers (`$` for type-arg packs, `__` for type-method joins) —
    //      this is a mono-instantiated entry whose template's pre-baked
    //      instance is already in the archive (e.g. user's `Vec_u64__push`
    //      colliding with stdlib's pre-baked one).
    //
    // We deliberately do NOT skip on bare-name match — a user-source fn
    // sharing a bare name with a stdlib symbol (`fn alloc(...)`) must be
    // emitted; the user's `.o` definition wins at link time and the
    // archive's same-named member is left out (lazy archive linking).
    // Body-skip: a fn whose name is in `prog.binary_symbols`: the archives
    // of the dependency graph (main.cpp collect_syms; ADR 0046 R2), keyed by
    // QUALIFIED link name, so a user-source bare-name fn (`fn alloc`) is not
    // shadowed by a stdlib symbol. Generic instantiations from
    // binary-module templates are NOT in the archive and must be
    // compiled, so we use binary_symbols rather than the
    // from_binary_module flag (mono erases the flag during clone).
    // ADR 0044 D2: an `#[inline]` fn the archive defines, whose body sema lowered here: emitted with its body,
    // available_externally (LLVM may inline it; a call it keeps goes to the archive's one definition).
    auto available_externally = [&prog, this](lir_view::FunctionView fn) -> bool {
        namespace dk = lir_schema::decl_keys;
        // ADR 0050 D9: a generic instance too when generics are not shared (-O1+), as rustc.
        return ((fn.fn_hints() & (dk::HintInline | dk::HintAlways)) || (!prog.share_generics && !fn.origin().empty())) &&
               (bool)fn.body() &&
               prog.binary_symbols.has(link_name(fn)) > 0;
    };
    // ADR 0050 D9: with codegen units an available_externally body is kept only in a unit that
    // reaches it from its own functions (a pruned one is a declaration: the call goes to the archive).
    const bool prune_ae = shard_count_ > 1 && shard_index_ >= 0 && !prog.share_generics;
    std::unordered_set<std::string> unit_reach;
    bool unit_reach_ready = false;
    auto is_binary_skip = [&prog, this, &available_externally, &unit_reach, &unit_reach_ready](lir_view::FunctionView fn) -> bool {
        if (fn.is_extern() || (fn.fn_hints() & lir_schema::decl_keys::HintOverWeak)) return false;
        if (unit_reach_ready && available_externally(fn) && !unit_reach.count(std::string(fn.name()))) return true;
        // Codegen units (ADR 0049): a body outside this unit is declared, as a
        // dependency-archive symbol is. The unit is a hash of the link name, so
        // the partition is a function of the program alone. An available_externally
        // body defines no symbol, so every unit keeps it for its own inlining.
        if (shard_count_ > 1 && shard_index_ >= 0 && !available_externally(fn)) {
            std::string ln = link_name(fn);
            uint64_t h = 1469598103934665603ull;           // FNV-1a
            for (unsigned char c : ln) { h ^= c; h *= 1099511628211ull; }
            if (int(h % uint64_t(shard_count_)) != shard_index_) return true;
        }
        if (prog.binary_symbols.empty()) return false;
        // Module system: archive nm carries QUALIFIED link symbols → match on link_name.
        return prog.binary_symbols.has(link_name(fn)) > 0 && !available_externally(fn);
    };

    // Phase 6 (multi-arena IR) item-level lazy reach analysis.
    //
    // For lazy modules (LFunction.from_lazy_module=true), sema lowered the
    // body but we only want to emit it if some non-lazy caller reaches it.
    // Roots: every non-lazy fn + every extern (its body might live in a
    // foreign .a). BFS through direct calls (ECall.callee /
    // EMethodCall.resolved_symbol) and trait/dyn dispatch tables.
    //
    // Coverage: direct calls + method calls. Fn-pointer / closure values
    // pointing at lazy fns are conservatively over-pruned (a real workload
    // that hits this can extend the walker; today's stdlib fixtures don't).
    std::unordered_set<std::string> lazy_emit;
    bool any_lazy = false;
    for (auto& fn : prog.functions) if (fn && fn.from_lazy_module()) { any_lazy = true; break; }
    if (!any_lazy)
        for (auto& sd : prog.structs)
            sd.each_method([&](lir_view::FunctionView m) {
                if (m && m.from_lazy_module()) any_lazy = true;
            });

    if (any_lazy || prune_ae) {
        // Index all fn definitions for cheap callee→fn lookup.
        std::unordered_map<std::string, lir_view::FunctionView> by_name;
        for (auto& fn : prog.functions) if (fn) by_name[std::string(fn.name())] = fn;
        for (auto& sd : prog.structs)
            sd.each_method([&](lir_view::FunctionView m) {
                if (m) by_name[std::string(m.name())] = m;
            });

        std::deque<std::string> worklist;
        std::unordered_set<std::string>* reach_set = &lazy_emit;

        // prog is const; use the const arena() accessor (returns nullptr if
        // the pool was never initialised — in that case there are no bodies
        // to walk, so we early-out below).
        const writ::Arena* walk_arena_p = prog.type_pool.arena();
        std::function<void(lir_view::BlockRef)> walk_block;
        std::function<void(lir_view::StmtRef)>  walk_stmt;
        std::function<void(lir_view::ExprRef)>  walk_expr;

        auto note_callee = [&](std::string_view name) {
            if (name.empty()) return;
            std::string s(name);
            if (by_name.find(s) == by_name.end()) return;
            if (reach_set->insert(s).second) worklist.push_back(std::move(s));
        };

        walk_expr = [&](lir_view::ExprRef e) {
            if (!e) return;
            using C = lir_schema::expr::Code;
            switch (e.kind()) {
            case C::Call: {
                lir_view::ECallView v{e};
                note_callee(v.callee());
                v.each_arg([&](lir_view::ExprRef a) { walk_expr(a); });
                break;
            }
            case C::MethodCall: {
                lir_view::EMethodCallView v{e};
                note_callee(v.resolved_symbol());
                walk_expr(v.receiver());
                v.each_arg([&](lir_view::ExprRef a) { walk_expr(a); });
                break;
            }
            case C::ClosureCall: {
                lir_view::EClosureCallView v{e};
                walk_expr(v.callee());
                v.each_arg([&](lir_view::ExprRef a) { walk_expr(a); });
                break;
            }
            case C::FnPtrCall: {
                lir_view::EFnPtrCallView v{e};
                if (TypeRef ct = v.callee().type(pool_impl()); ct && ct.kind() == LogosType::Kind::FnItem)
                    note_callee(ct.struct_name());   // a call of a fn item calls the item
                walk_expr(v.callee());
                v.each_arg([&](lir_view::ExprRef a) { walk_expr(a); });
                break;
            }
            case C::AddrOf: {
                // `&fn_name` as a fn-pointer reference — keeps fn reachable.
                note_callee(lir_view::EAddrOfView{e}.var_name());
                break;
            }
            case C::GenericRef: {
                // Generic-fn turbofish at value position — name is the fn.
                lir_view::EGenericRefView v{e};
                note_callee(v.name());
                break;
            }
            case C::VarRef:
                note_callee((*var_name_of_(e)));
                break;
            default: {
                // Generic child walk for all other variants: read every
                // sub-expr key that may carry an expression payload. The
                // dedicated cases above cover call shapes; here we just
                // recurse so nested calls inside arithmetic / struct lits /
                // match arms etc. get visited.
                auto recurse_arr = [&](uint8_t key) {
                    auto av = e.mirror()->get(key);
                    if (av.is_null()) return;
                    auto* arr = av.as_ptr<const writ::ObjectArray>();
                    for (uint64_t i = 0; i < arr->size(); ++i) {
                        auto el = arr->get(i);
                        if (!el.is_null())
                            walk_expr(lir_view::detail::make_sub_ref<lir_view::ExprRef>(e, el));
                    }
                };
                auto recurse_sub = [&](uint8_t key) {
                    walk_expr(e.sub_expr(key));
                };
                namespace ek = lir_schema::expr_keys;
                recurse_sub(ek::LHS.code);
                recurse_sub(ek::RHS.code);
                recurse_sub(ek::OPERAND.code);
                recurse_sub(ek::RECEIVER.code);
                recurse_sub(ek::SCRUT.code);
                recurse_sub(ek::INDEX.code);
                recurse_sub(ek::CALLEE.code);
                recurse_sub(ek::FMT.code);
                recurse_arr(ek::ARGS.code);
                recurse_arr(ek::ELEMS.code);
                recurse_arr(ek::FIELD_VALUES.code);
                recurse_arr(ek::PAYLOAD.code);
                // Match arms: each arm has (pat, guard, value).
                {
                    auto av = e.mirror()->get(ek::ARMS.code);
                    if (!av.is_null()) {
                        auto* arr = av.as_ptr<const writ::ObjectArray>();
                        for (uint64_t i = 0; i < arr->size(); ++i) {
                            auto el = arr->get(i);
                            if (el.is_null()) continue;
                            lir_view::EMatchArmRef arm =
                                lir_view::detail::make_sub_ref<lir_view::EMatchArmRef>(e, el);
                            walk_expr(arm.guard());
                            walk_expr(arm.value());
                        }
                    }
                }
                break;
            }
            }
        };

        walk_stmt = [&](lir_view::StmtRef s) {
            if (!s) return;
            using SC = lir_schema::stmt::Code;
            switch (s.kind()) {
            case SC::Let:     walk_expr(lir_view::SLetView{s}.value()); break;
            case SC::Assign:  walk_expr(lir_view::SAssignView{s}.value()); break;
            case SC::Return:  walk_expr(lir_view::SReturnView{s}.value()); break;
            case SC::ExprStmt: walk_expr(lir_view::SExprStmtView{s}.expr()); break;
            case SC::If: {
                lir_view::SIfView v{s};
                walk_expr(v.cond()); walk_block(v.then_block()); walk_block(v.else_block());
                break;
            }
            case SC::Loop:   walk_block(lir_view::SLoopView{s}.body()); break;
            case SC::Block:  walk_block(lir_view::SBlockView{s}.body()); break;
            case SC::FieldWrite:      walk_expr(lir_view::SFieldWriteView{s}.value()); break;
            case SC::DerefFieldWrite: walk_expr(lir_view::SDerefFieldWriteView{s}.value()); break;
            case SC::IndexWrite: {
                lir_view::SIndexWriteView v{s};
                walk_expr(v.index()); walk_expr(v.value());
                break;
            }
            default: break;
            }
        };

        walk_block = [&](lir_view::BlockRef b) {
            if (!b) return;
            b.each_stmt([&](lir_view::StmtRef s) { walk_stmt(s); });
        };

        // Reach from the functions `root` accepts into `set`.
        auto reach = [&](std::unordered_set<std::string>& set, auto root) {
            reach_set = &set;
            auto seed = [&](lir_view::FunctionView fn) {
                if (fn && root(fn) && set.insert(std::string(fn.name())).second) worklist.push_back(std::string(fn.name()));
            };
            for (auto& fn : prog.functions) seed(fn);
            for (auto& sd : prog.structs) sd.each_method(seed);
            while (walk_arena_p && !worklist.empty()) {
                auto name = std::move(worklist.front());
                worklist.pop_front();
                auto it = by_name.find(name);
                if (it == by_name.end()) continue;
                auto fb = it->second.body();
                if (!fb) continue;
                walk_block(fb);
            }
        };
        if (any_lazy) reach(lazy_emit, [](lir_view::FunctionView fn) { return !fn.from_lazy_module(); });
        if (prune_ae) {
            // A drop is called implicitly (scope end, drop glue), not by a call the walk sees: every one is a root.
            std::unordered_set<std::string_view> drops;
            for (auto& [k, d] : prog.drop_symbols) if (!d.empty()) drops.insert(d);
            reach(unit_reach, [&](lir_view::FunctionView fn) {
                return (!is_binary_skip(fn) && !available_externally(fn)) || drops.count(fn.name());
            });
            unit_reach_ready = true;
        }

        if (std::getenv("LOGOS_TRACE_PHASES")) {
            size_t lazy_total = 0, lazy_kept = 0;
            for (auto& fn : prog.functions)
                if (fn && fn.from_lazy_module()) {
                    ++lazy_total;
                    if (lazy_emit.count(std::string(fn.name()))) ++lazy_kept;
                }
            for (auto& sd : prog.structs)
                sd.each_method([&](lir_view::FunctionView m) {
                    if (m && m.from_lazy_module()) {
                        ++lazy_total;
                        if (lazy_emit.count(std::string(m.name()))) ++lazy_kept;
                    }
                });
            std::fprintf(stderr,
                "mlir_gen: lazy reach = %zu/%zu kept (%zu pruned)\n",
                lazy_kept, lazy_total, lazy_total - lazy_kept);
        }
    }

    auto is_lazy_skip = [&](lir_view::FunctionView fn) -> bool {
        if (!any_lazy) return false;
        if (!fn.from_lazy_module()) return false;
        return lazy_emit.find(std::string(fn.name())) == lazy_emit.end();
    };

    if (std::getenv("LOGOS_TRACE_PHASES")) {
        size_t total = 0, skipped = 0;
        for (auto& sd : prog.structs) sd.each_method([&](lir_view::FunctionView m) { ++total; if (is_binary_skip(m)) ++skipped; });
        for (auto& fn : prog.functions) { ++total; if (is_binary_skip(fn)) ++skipped; }
        std::fprintf(stderr, "mlir_gen: %zu functions total, %zu binary-skip\n", total, skipped);
    }

    // Always forward-declare every function so call sites can resolve the
    // signature.  Binary-skip only suppresses body emission — the linker
    // provides the implementation from the archive. Pass is_binary_skip
    // through so forward_declare sets the FuncOp private at creation time
    // — saves the second by-name lookup pass over 3500+ symbols.
    //
    // Phase 6: lazy fns unreached by any non-lazy caller are skipped
    // entirely (no forward-decl, no body) — nothing references them, so
    // there's nothing to link against.
    // The op forward_declare made for `fn`; a module scan (counted) only for
    // a symbol it did not create.
    size_t scan_lookups = 0;
    auto func_of = [&](lir_view::FunctionView fn) {
        const std::string& l = link_name(fn);
        if (auto it = declared_funcs_.find(l); it != declared_funcs_.end()) return it->second;
        ++scan_lookups;
        return mod.lookupSymbol<mlir::func::FuncOp>(l);
    };
    auto declare = [&](lir_view::FunctionView fn) {
        if (is_lazy_skip(fn)) return;
        forward_declare(mod, fn, is_binary_skip(fn));
        if (!fn.is_extern() && available_externally(fn) && !is_binary_skip(fn))
            if (auto f = func_of(fn))
                f->setAttr("llvm.linkage", mlir::LLVM::LinkageAttr::get(builder_.getContext(),
                                                                        mlir::LLVM::Linkage::AvailableExternally));
    };
    for (auto& sd : prog.structs) sd.each_method(declare);
    for (auto& fn : prog.functions) declare(fn);
    pt.tick("pass1 forward_declare");

    // Pass 1b: emit vtable globals for trait impls (&dyn Trait support).
    emit_trait_vtables(mod, prog);
    pt.tick("pass1b vtables");

    // Pass 1c: emit tag-based dispatch tables (one [223 x ptr] per TagSystem×Trait×method).
    emit_tag_dispatch_tables(mod, prog);
    pt.tick("pass1c tag_dispatch");

    // Pass 1d: emit TypeInfo rodata globals for reflect::<T>() and annotated types.
    {
        auto i8 = builder_.getIntegerType(8);
        builder_.setInsertionPointToEnd(mod.getBody());
        for (auto& rg : prog.reflection_globals) {
            std::string rg_symbol(rg.symbol());
            std::string_view rg_blob = rg.blob();
            // Avoid duplicate emission (e.g. stdlib pre-compiled + current TU).
            if (mod.lookupSymbol(rg_symbol)) continue;
            auto arr_type = mlir::LLVM::LLVMArrayType::get(i8, rg_blob.size());
            auto blob_attr = builder_.getStringAttr(
                llvm::StringRef(rg_blob.data(), rg_blob.size()));
            // WeakODR: multiple TUs can emit the same symbol; linker keeps one.
            builder_.create<mlir::LLVM::GlobalOp>(
                loc_, arr_type, /*isConstant=*/true, mlir::LLVM::Linkage::WeakODR,
                rg_symbol, blob_attr);
        }
    }
    pt.tick("pass1d reflection_globals");

    // Pass 1e: §6.2 statics (S25) — emit one llvm.mlir.global per `static`
    // item + the @__logos_static_init runtime initializer.
    emit_static_globals(mod, prog);
    pt.tick("pass1e static_globals");

    // Pass 2: fill function bodies (structs, free fns).
    size_t bodies_emitted = 0;
    size_t method_bodies = 0;
    size_t fn_bodies = 0;
    // Deferred-emission poison guard: a fn whose body still references an
    // UNRESOLVED type (macro-emitted struct not yet materialised — dispatch
    // iter 0) gets a TRAP body: defined (so a stale same-named symbol in a
    // prior build's archive can't be pulled in as its resolution), safe when
    // unreachable, loud if ever executed. The post-emission passes re-clone
    // it with the real body.
    auto emit_trap_body = [&](mlir::func::FuncOp func) {
        if (!func || !func.getBody().empty()) return;
        auto* entry = func.addEntryBlock();
        mlir::OpBuilder::InsertionGuard g(builder_);
        builder_.setInsertionPointToStart(entry);
        builder_.create<mlir::LLVM::Trap>(loc_);
        builder_.create<mlir::LLVM::UnreachableOp>(loc_);
    };
    // One body; false = the body failed to lower.
    // A body the round's JIT reaches whose sema deferred a call: the call is the
    // program's error, reported as the final pass would, and the round fails.
    SemaResult reached_deferred;
    auto emit_body = [&](lir_view::FunctionView fn, bool method) {
        auto func = func_of(fn);
        auto deferred = metaprog_round_ && body_roots_ ? prog.metaprog_deferred_diags.find(link_name(fn))
                                        : prog.metaprog_deferred_diags.end();
        if (deferred != prog.metaprog_deferred_diags.end()) {
            for (const auto& d : deferred->second) reached_deferred.diags.push_back(d);
            emit_trap_body(func);
        } else if (prog.poisoned_fns.count(link_name(fn))) {
            trap_demotion_check(link_name(fn));
            emit_trap_body(func);
        } else if (!gen_function_body(func, fn)) {
            return false;
        }
        ++(method ? method_bodies : fn_bodies); ++bodies_emitted;
        return true;
    };
    auto wants_body = [&](lir_view::FunctionView fn, bool method) {
        return !(method ? false : fn.is_extern()) && !is_binary_skip(fn) && !is_lazy_skip(fn);
    };
    if (!body_roots_) {
        for (auto& sd : prog.structs) {
            bool method_failed = false;
            sd.each_method([&](lir_view::FunctionView m) {
                if (method_failed || !wants_body(m, true)) return;
                if (!emit_body(m, true)) method_failed = true;
            });
            if (method_failed) return nullptr;
        }
        for (auto& fn : prog.functions)
            if (wants_body(fn, false) && !emit_body(fn, false)) return nullptr;
    } else {
        // Only what the roots reach: a body is emitted when an emitted op
        // names it (for_each_symbol_use), and every global's initializer is a
        // root, as in the JIT's LLVM-level closure. A vtable slot is named
        // only in dyn_vtable_specs_ until lowering, so a recorded vtable's
        // slots count as named.
        struct Pending { lir_view::FunctionView fn; bool method; bool queued = false; };
        llvm::StringMap<Pending> pending;
        for (auto& sd : prog.structs)
            sd.each_method([&](lir_view::FunctionView m) {
                if (wants_body(m, true)) pending.try_emplace(link_name(m), Pending{m, true});
            });
        for (auto& fn : prog.functions)
            if (wants_body(fn, false)) pending.try_emplace(link_name(fn), Pending{fn, false});
        std::vector<Pending*> work;
        llvm::StringSet<> named;                              // non-pending symbols named so far
        std::unordered_set<mlir::Operation*> scanned;
        auto name_sym = [&](llvm::StringRef n) {
            auto it = pending.find(n);
            if (it == pending.end()) { named.insert(n); return; }
            if (!it->second.queued) { it->second.queued = true; work.push_back(&it->second); }
        };
        auto scan = [&](mlir::Operation* op) {
            if (scanned.insert(op).second) for_each_symbol_use(op, name_sym);
        };
        for (const auto& r : *body_roots_) {
            if (r.empty()) continue;
            if (auto it = declared_funcs_.find(r); it != declared_funcs_.end()) {
                if (pending.count(r)) name_sym(r);
                else if (!it->second.isExternal()) scan(it->second);
                continue;
            }
            for (auto f : mod.getOps<mlir::func::FuncOp>()) {
                const auto fname = f.getName();
                if (!fname.contains(r) || (f.isExternal() && !pending.count(fname))) continue;
                if (pending.count(fname)) name_sym(fname); else scan(f);
                break;
            }
        }
        size_t specs_seen = 0;
        for (;;) {
            while (!work.empty()) {
                Pending* p = work.back(); work.pop_back();
                if (!emit_body(p->fn, p->method)) return nullptr;
                scan(func_of(p->fn));
            }
            for (; specs_seen < dyn_vtable_specs_.size(); ++specs_seen)
                for (const auto& m : dyn_vtable_specs_[specs_seen].second) name_sym(m);
            // Globals, and the bodies mlir_gen made itself (shims, glue) once named.
            for (auto& op : mod.getBody()->getOperations()) {
                if (mlir::isa<mlir::LLVM::GlobalOp>(op)) { scan(&op); continue; }
                auto f = mlir::dyn_cast<mlir::func::FuncOp>(op);
                if (!f) {
                    auto lf = mlir::dyn_cast<mlir::LLVM::LLVMFuncOp>(op);
                    if (lf && !lf.isExternal() && named.contains(lf.getName())) scan(&op);
                    continue;
                }
                if (!f.isExternal() && named.contains(f.getName())) scan(&op);
            }
            if (work.empty()) break;
        }
        // The bodies no root reaches stay declarations.
        for (auto& [ln, p] : pending) {
            if (p.queued) continue;
            auto f = func_of(p.fn);
            f.setPrivate();
            f->removeAttr("llvm.linkage");
        }
    }
    if (!reached_deferred.diags.empty()) { reached_deferred.print(stderr); return nullptr; }
    pt.tick("pass2 body emit");
    if (pt.enabled) {
        std::fprintf(stderr, "[mlir-phase]   bodies_emitted=%zu (methods=%zu fns=%zu) scan_lookups=%zu\n",
                     bodies_emitted, method_bodies, fn_bodies, scan_lookups);
    }

    // Pass 3: inject dispatch table init calls at the start of main().
    // Each tag system has __logos_tag_dispatch_init__<TagSystem>.  Binary tag
    // systems have this function in the archive; non-binary systems have it in
    // the MLIR module (emitted by emit_tag_dispatch_tables).  We forward-declare
    // and call all of them so the linker resolves the binary ones from the .a.
    if (!prog.dispatch_entries.empty()) {
        auto main_fn = mod.lookupSymbol<mlir::func::FuncOp>("main");
        if (main_fn && !main_fn.empty()) {
            mlir::OpBuilder::InsertionGuard guard(builder_);
            // Collect unique tag systems in stable order.
            std::set<std::string> seen_systems;
            std::vector<std::string> init_fns;
            for (auto& de : prog.dispatch_entries) {
                std::string ts(de.tag_system());
                if (ts.empty()) continue;
                if (!seen_systems.insert(ts).second) continue;
                init_fns.push_back("__logos_tag_dispatch_init__" + ts);
            }
            // Forward-declare any init fn not yet in the module (binary archive provides it).
            auto void_fn_type = mlir::FunctionType::get(builder_.getContext(), {}, {});
            for (auto& fn_name : init_fns) {
                if (!mod.lookupSymbol<mlir::func::FuncOp>(fn_name)) {
                    builder_.setInsertionPointToEnd(mod.getBody());
                    auto decl = builder_.create<mlir::func::FuncOp>(loc_, fn_name, void_fn_type);
                    decl.setPrivate();
                    mark_funcs_dirty();
                }
            }
            // Inject calls at the start of main.
            builder_.setInsertionPointToStart(&main_fn.front());
            for (auto& fn_name : init_fns) {
                auto init_fn = mod.lookupSymbol<mlir::func::FuncOp>(fn_name);
                builder_.create<mlir::func::CallOp>(loc_, init_fn, mlir::ValueRange{});
            }
        }
    }
    pt.tick("pass3 dispatch init");

    // Pass 3b: §6.2 statics (S25) — call @__logos_static_init at main's
    // prologue (before the dispatch-init calls so statics are live for any
    // ctor-ish code). Injected at the very front of main's entry block.
    if (has_static_init_) {
        auto main_fn = mod.lookupSymbol<mlir::func::FuncOp>("main");
        if (main_fn && !main_fn.empty()) {
            mlir::OpBuilder::InsertionGuard guard(builder_);
            auto init_fn = mod.lookupSymbol<mlir::func::FuncOp>("__logos_static_init");
            if (init_fn) {
                builder_.setInsertionPointToStart(&main_fn.front());
                builder_.create<mlir::func::CallOp>(loc_, init_fn, mlir::ValueRange{});
            }
        }
    }
    pt.tick("pass3b static init");

    // §P4 (module system): the canonical() bare↔pkg rename bridge is DELETED.
    // It used to rewrite callees/symbol-refs produced in older bare forms (mono
    // call rewrites, T→Concrete, blanket-impl emit) to the unified pkg-qualified
    // symbols POST-HOC. Now the find_func_op chokepoint binds every call/ref to
    // the exact module-qualified FuncOp AT EMISSION, so the bridge was fully
    // inert (verified: 0 rewrites across 450 pass+imported tests) and only cost 4
    // whole-module walks. If a regression ever reintroduces a bare-callee leak,
    // route that emission site through find_func_op rather than reviving this.

    // Carry the static-vtable specs to the lowering (lower_mlir_to_llvm_dialect):
    // after func→llvm lowering it materialises each placeholder `[N x ptr]`
    // vtable global's initializer with `addressof` of the method symbols (valid
    // only once they are `llvm.func`) → a true .rodata/.data.rel.ro static
    // vtable. Encoded as `logos.vtable_specs` = [[sym, m0, m1, …], …] (an empty
    // method string = object-unsafe sentinel → null slot).
    if (!dyn_vtable_specs_.empty()) {
        llvm::SmallVector<mlir::Attribute> specs;
        for (auto& [vsym, vmethods] : dyn_vtable_specs_) {
            llvm::SmallVector<mlir::Attribute> one;
            one.push_back(builder_.getStringAttr(vsym));
            for (auto& m : vmethods) one.push_back(builder_.getStringAttr(m));
            specs.push_back(builder_.getArrayAttr(one));
        }
        mod->setAttr("logos.vtable_specs", builder_.getArrayAttr(specs));
    }

    // -g: emit the enum pretty-print metadata global (collected during di_type).
    emit_debug_metadata(mod);

    // Every struct type this module will emit is registered by now. Before the
    // module leaves mlir-gen, prove that the three engines that size a value
    // agree with the one the object file is laid out with. A disagreement here
    // is a compile error; a disagreement NOT checked here is a wrong program.
    verify_layout_engines();
    pt.tick("verify layout engines");

    // A call no symbol of the module declares. A metaprog round lowers a
    // SNAPSHOT, and its sema defers "undefined function" (the callee may be
    // one a later round emits), so such a call is deferred to a trap, loudly,
    // as #61/#120 defer a struct or a parameter type: the FINAL pass's sema
    // reports it with its location. In the final gen nothing defers it — it
    // is a call the backend cannot emit, and the R2 sink counts it.
    {
        mlir::SymbolTable syms(mod);
        llvm::SmallVector<mlir::func::CallOp> dangling;
        mod.walk([&](mlir::func::CallOp c) {
            if (!syms.lookup(c.getCallee())) dangling.push_back(c);
        });
        for (auto c : dangling) {
            auto fn = c->getParentOfType<mlir::func::FuncOp>();
            std::string what = std::format("call to undeclared '{}' in fn '{}'", c.getCallee().str(),
                                           fn ? fn.getName().str() : std::string("?"));
            if (!metaprog_round_) { bug_raw(what); continue; }
            std::fprintf(stderr, "mlir_gen: warning: metaprog round — deferred to a trap: %s\n",
                         what.c_str());
            mlir::OpBuilder b(c);
            b.create<mlir::LLVM::Trap>(c.getLoc());
            for (auto r : c.getResults())
                r.replaceAllUsesWith(b.create<mlir::LLVM::PoisonOp>(c.getLoc(), r.getType()).getResult());
            c.erase();
        }
    }

    // ADR 0044 D1: a call to a `noreturn` function ends its block with `unreachable`, as rustc's does; what the
    // emitter wrote after it moves to a block nothing branches to.
    {
        mlir::SymbolTable syms(mod);
        llvm::SmallVector<mlir::func::CallOp> ends;
        mod.walk([&](mlir::func::CallOp c) {
            auto f = syms.lookup<mlir::func::FuncOp>(c.getCallee());
            auto pt = f ? f->getAttrOfType<mlir::ArrayAttr>("passthrough") : nullptr;
            if (!pt || llvm::none_of(pt, [](mlir::Attribute a) {
                    auto s = mlir::dyn_cast<mlir::StringAttr>(a);
                    return s && s.getValue() == "noreturn";
                })) return;
            auto* next = c->getNextNode();
            if (!next || !mlir::isa<mlir::LLVM::UnreachableOp>(next)) ends.push_back(c);
        });
        for (auto c : ends) {
            mlir::Block* b = c->getBlock();
            b->splitBlock(c->getNextNode());
            mlir::OpBuilder ob = mlir::OpBuilder::atBlockEnd(b);
            ob.create<mlir::LLVM::UnreachableOp>(c.getLoc());
        }
    }

    // ── R2 ENFORCED, ONCE ────────────────────────────────────────────────
    // Every `bug*()` call above printed a line marked `internal:` and counted
    // itself. A self-diagnosed malfunction is not a warning: whatever it named
    // is a statement, a store or a call the backend did NOT emit. Returning
    // nullptr propagates to compile_pipeline (`return 1`) → main (`return rc`),
    // so no object file is written and every pass-mode corpus test becomes an
    // oracle for the silent-drop class.
    // The gate's instrument-liveness canary: one injected malfunction must be
    // visible on the same channel the real ones use. Whatever blinds the real
    // measurement blinds this too, because it IS the same measurement.
    if (const char* e = std::getenv("LOGOS_MLIRGEN_CANARY"); e && e[0] && e[0] != '0')
        bug_raw("<fault-injected> canary");
    if (bugs_) {
        std::fprintf(stderr,
            "mlir_gen: %zu self-diagnosed malfunction(s) — COMPILE FAILED\n"
            "  (each line above marked 'internal:' is a statement, store or call\n"
            "   the backend did not emit; the object file is NOT written)\n",
            bugs_);
        for (auto& m : bug_log_) std::fprintf(stderr, "  - %s\n", m.c_str());
        if (bugs_ > bug_log_.size())
            std::fprintf(stderr, "  ... and %zu more\n", bugs_ - bug_log_.size());
        // ── THE ONE EXCLUSION: THE LEDGER DECIDES, NOT THE ENVIRONMENT ────
        // A program listed in tests/logos/mlir_gen_bug.ledger compiles anyway,
        // because the malfunction it trips is REAL and its cause is in another
        // phase (mono never emitted an enum instance; a pattern binding never
        // lowered). The exclusion is only honest because
        // `logos_00_mlir_gen_bug_ledger` re-measures every entry: a program
        // that stops tripping is as red as one that starts. The object file is
        // still written, so the test's own exit/stdout assertion still holds —
        // the ledger suspends the FAIL, never the measurement.
        //
        // ⚠ THE VARIABLE NAMES THE LEDGER; IT DOES NOT GRANT THE EXCUSE. It
        // used to be a boolean, and a boolean is a GLOBAL OFF-SWITCH: one
        // `export LOGOS_MLIRGEN_BUG_LEDGERED=1` in a shell silenced this rule
        // for every program the developer compiled thereafter, which is the
        // shape of a gate that lies. It also forced the excused population to
        // be hand-listed in tests/logos/CMakeLists.txt — a SECOND copy of the
        // ledger, and the copies had already drifted once (a spec-corpus entry
        // stayed red because only one of the two registration loops set the
        // variable). Now the population is DERIVED from the artifact: the
        // caller points at the ledger file, the compiler asks whether the input
        // IT IS COMPILING is listed there, and a program absent from the ledger
        // fails no matter what the environment says.
        if (!bug_ledgered_here()) return nullptr;
        std::fprintf(stderr,
            "mlir_gen: LEDGERED (%s) — compile CONTINUES; the ledger suspends"
            " the failure, never the measurement\n",
            main_source_.c_str());
    }

    if (mlir::failed(mlir::verify(mod))) {
        // The module goes to a FILE, not to stderr. Dumping it inline buries
        // the diagnostics that precede it — a real failure prints its cause on
        // line 1 and then ~12k lines of IR, so the cause is invisible in
        // scrollback and the reader concludes the compiler died silently. It
        // is still written every time: when verification fails the module is
        // exactly what one needs to look at.
        const char* path = "logos-mlir-verify-fail.mlir";
        std::string body;
        {
            llvm::raw_string_ostream os(body);
            mod.print(os);
        }
        std::fprintf(stderr, "mlir_gen: module verification failed\n");
        if (std::FILE* f = std::fopen(path, "w")) {
            std::fwrite(body.data(), 1, body.size(), f);
            std::fclose(f);
            std::fprintf(stderr, "mlir_gen: module written to %s (%zu lines) — "
                                 "the CAUSE is in the diagnostics above, not here\n",
                         path, size_t(std::count(body.begin(), body.end(), '\n')) + 1);
        } else {
            std::fprintf(stderr, "mlir_gen: could not write %s\n", path);
        }
        return nullptr;
    }
    pt.tick("verify");
    return mod;
}

// ---------------------------------------------------------------------------
// Struct helpers
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::get_struct_ptr(const std::string& name) {
    auto it = scope_.find(name);
    if (it == scope_.end()) {
        // A caller that needs the slot has nothing to emit into: a malfunction.
        // (The place probe, gen_lvalue_addr_named, asks scope_ first.)
        bug_printf("undefined '%s' — get_struct_ptr found no slot (in fn %s, line %u)",
                   name.c_str(), cur_fn_name_.c_str(), cur_stmt_line_);
        return nullptr;
    }
    // Mutable raw-pointer locals are stored as alloca(ptr) slots.
    // For struct receivers we need the pointee pointer value, not the slot address.
    if (var_local_ptrs_.count(name) && let_vars_.count(name))
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), it->second);
    // A reference binding whose scope_ entry is a SLOT holding the pointer (a
    // `&Struct` parameter spilled by `&x`): the struct lives at the loaded value.
    if (ref_slot_vars_.count(name) && let_vars_.count(name))
        return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), it->second);
    return it->second;
}

mlir::Value MLIRGenImpl::gep_field(mlir::Value base, const StructInfo& info,
                                    const std::string& field_name) {
    for (auto& f : info.fields) {
        if (f.name == field_name) {
            llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(f.index)};
            return builder_.create<mlir::LLVM::GEPOp>(
                loc_, ptr_type(), info.llvm_type, base, idx);
        }
    }
    bug_printf("struct '%s' has no field '%s' (in fn %s)",
                 info.name.c_str(), field_name.c_str(), cur_fn_name_.c_str());
    return nullptr;
}

// Resolve receiver expr → (object_ptr, type_name).
// A FatZoneMut receiver (`&mut T` of a #[zone_mut] type) is a {data, zone} fat
// pair; the struct's address is the DATA half. The inner resolver returns the
// pointer-to-pair (like any ref value); this wrapper peels it to the data ptr so
// field/method access lands on the object, not the fat-pair storage. Identity for
// every other (thin) receiver.
std::pair<mlir::Value, std::string> MLIRGenImpl::gen_recv_struct(lir_view::ExprRef recv) {
    auto res = gen_recv_struct_inner(recv);
    TypeRef recv_ty = recv.type(pool_impl());
    if (res.first && recv_ty &&
        ref_repr_of(TypeRef(recv_ty)) == RefReprKind::FatZoneMut)
        res.first = repr_data(RefReprKind::FatZoneMut, res.first);
    return res;
}

std::pair<mlir::Value, std::string> MLIRGenImpl::gen_recv_struct_inner(lir_view::ExprRef recv) {
    namespace ec = lir_schema::expr;
    TypeRef recv_ty = recv.type(pool_impl());
    auto recv_ref = recv;
    auto recv_kind = recv_ref ? place_kind_(recv_ref) : ec::Code(0);
    if (recv_kind == ec::Code::VarRef) {
        std::string name((*var_name_of_(recv_ref)));
        auto sit = var_struct_.find(name);
        if (sit != var_struct_.end())
            return {get_struct_ptr(name), sit->second};
        // Local pointer-to-struct/datatype slots already record the concrete
        // LLVM aggregate type.  Use that as a fallback even if recv_ty was
        // not preserved through lowering.
        auto lpit = var_local_ptrs_.find(name);
        if (lpit != var_local_ptrs_.end()) {
            if (auto sc = scope_.find(name); sc != scope_.end()) {
                if (recv_ty && TypeRef(recv_ty).kind() == LogosType::Kind::Ptr &&
                    TypeRef(recv_ty).pointee() &&
                    (TypeRef(recv_ty).pointee().kind() == LogosType::Kind::Struct ||
                     TypeRef(recv_ty).pointee().kind() == LogosType::Kind::ZonedStruct)) {
                    return {sc->second, mlir_struct_key(TypeRef(recv_ty).pointee())};
                }
                // If the receiver type is unavailable, still treat it as a
                // struct/datatype pointer using the recorded aggregate type.
                for (auto& [sname, info] : struct_types_) {
                    if (info.llvm_type == lpit->second)
                        return {sc->second, sname};
                }
            }
        }
        // Last resort: if the receiver is a method parameter/let binding that
        // already lives in scope as a pointer value, trust the caller-side
        // lowering and return it directly.  This covers `self: *const T` and
        // `self: &T` receivers even when the LIR type annotation got dropped.
        if (auto sc = scope_.find(name); sc != scope_.end()) {
            if (recv_ty) {
                TypeRef tv{recv_ty};
                if ((tv.kind() == LogosType::Kind::Ptr ||
                     tv.kind() == LogosType::Kind::Ref ||
                     tv.kind() == LogosType::Kind::MutRef) && tv.pointee() &&
                    (tv.pointee().kind() == LogosType::Kind::Struct ||
                     tv.pointee().kind() == LogosType::Kind::ZonedStruct)) {
                    return {sc->second, mlir_struct_key(tv.pointee())};
                }
            }
            // If this binding is a pointer slot (alloca(ptr)), load the value
            // directly and let later field/method code decide how to use it.
            if (var_local_ptrs_.count(name)) {
                auto ptr_val = builder_.create<mlir::LLVM::LoadOp>(
                    loc_, ptr_type(), sc->second);
                auto it2 = std::find_if(struct_types_.begin(), struct_types_.end(),
                    [&](const auto& kv) { return kv.second.llvm_type == var_local_ptrs_[name]; });
                if (it2 != struct_types_.end())
                    return {ptr_val, it2->first};
                return {ptr_val, {}};
            }
        }
        // Check if this is a pointer-to-struct variable (e.g. *mut Point).
        // The logical type is Ptr/Ref/MutRef with pointee=Struct.
        if (recv_ty) {
            TypeRef tv{recv_ty};
            if (is_anyval(recv_ty)) {
                auto sc = scope_.find(name);
                if (sc != scope_.end())
                    return {sc->second, "AnyVal"};
            }
            if ((tv.kind() == LogosType::Kind::Ptr ||
                 tv.kind() == LogosType::Kind::Ref ||
                 tv.kind() == LogosType::Kind::MutRef) && tv.pointee()) {
                TypeRef inner = tv.pointee();
                if (is_anyval(inner)) {
                    auto sc = scope_.find(name);
                    if (sc != scope_.end())
                        return {sc->second, "AnyVal"};
                }
                if (TypeRef(inner).kind() == LogosType::Kind::Struct ||
                    TypeRef(inner).kind() == LogosType::Kind::ZonedStruct) {
                    auto sc = scope_.find(name);
                    if (sc != scope_.end()) {
                        // Local let-bound pointer variables are stored in an alloca(slot).
                        // Parameters / SSA values already are the pointer value.
                        auto lpit = var_local_ptrs_.find(name);
                        if (lpit != var_local_ptrs_.end()) {
                            auto ptr_val = builder_.create<mlir::LLVM::LoadOp>(
                                loc_, ptr_type(), sc->second);
                            return {ptr_val, mlir_struct_key(inner)};
                        }
                        return {sc->second, mlir_struct_key(inner)};
                    }
                }
            }
        }
        // Fall through to the general receiver path instead of hard-failing.
        // Some pointer-like receivers are lowered as plain values in scope_
        // or through temp SSA values, and gen_expr(recv) can still recover them.
    }
    if (recv_kind == ec::Code::FieldRead) {
        lir_view::EFieldReadView fr{recv_ref};
        if (!fr.receiver()) return {nullptr, {}};
        std::string field(fr.field());
        auto [base_ptr, base_sname] = gen_recv_struct(fr.receiver());
        if (!base_ptr || base_sname.empty()) return {nullptr, {}};
        auto it = struct_types_.find(base_sname);
        if (it == struct_types_.end()) return {nullptr, {}};
        auto& info = it->second;
        auto gep = gep_field(base_ptr, info, field);
        if (!gep) return {nullptr, {}};
        for (auto& f : info.fields) {
            if (f.name == field) {
                if (!f.struct_name.empty()) {
                    // Inline-embedded struct (LLVMStructType) OR a scalar-
                    // represented named type (e.g. AnyVal lowered as i32, RelPtr
                    // as a bare offset): the field lives IN-PLACE, so the GEP is
                    // already its address — return it directly so a chain access
                    // GEPs into the same slot (and &mut self methods mutate the
                    // original, not a copy). Only a genuine POINTER field is a
                    // separate object that must be loaded to descend.
                    if (!mlir::isa<mlir::LLVM::LLVMPointerType>(f.type))
                        return {gep, f.struct_name};
                    // Pointer field: load the pointer.
                    auto obj_ptr = builder_.create<mlir::LLVM::LoadOp>(
                                       loc_, ptr_type(), gep);
                    return {obj_ptr, f.struct_name};
                }
                // struct_name not recorded in the LLVM struct registry: a
                // scalar-represented named type (e.g. AnyVal lowered as i32,
                // RelPtr as a bare offset) tags its field with an EMPTY
                // struct_name. Resolve the field's logical type from the
                // authoritative LIR struct def (same source gen_chain_field_write
                // uses), so a chain access can descend into it. The field lives
                // in-place (scalar) — the GEP is already its address.
                if (auto cdi = all_struct_defs_.find(base_sname);
                    cdi != all_struct_defs_.end()) {
                    const TypePoolImpl* cf_pool = pool_impl();
                    for (auto lf : cdi->second.fields()) {
                        TypeRef lf_type = lf.type(cf_pool);
                        if (lf.name() == field && lf_type) {
                            auto cn = concrete_struct_name(lf_type);
                            if (!cn.empty() && struct_types_.count(cn)) {
                                if (!mlir::isa<mlir::LLVM::LLVMPointerType>(f.type))
                                    return {gep, cn};
                                auto obj_ptr = builder_.create<mlir::LLVM::LoadOp>(
                                                   loc_, ptr_type(), gep);
                                return {obj_ptr, cn};
                            }
                        }
                    }
                }
                bug_printf("field '%s' is not a struct type",
                             field.c_str());
                return {nullptr, {}};
            }
        }
        return {nullptr, {}};
    }
    // Cluster A (K3/N2): a struct-typed element of an array — `r.cells[i]`
    // (array field) or `a[i]` of a struct array, possibly nested
    // (`g.rows[i].cells[j]`). Route through gen_lvalue_addr, which computes
    // the real element ADDRESS with the correct per-element struct stride
    // (place_slot_type). The general gen_expr(recv) path below returned a
    // wrong pointer here → field READ SIGSEGV (K3) and method-self pointing
    // at garbage (N2). The element's struct name comes from recv_ty.
    if (recv_kind == ec::Code::IndexRead || recv_kind == ec::Code::TupleIndex) {
        // Peel a `&`/`&mut`/`*` wrapper: a `&self` method call auto-refs its
        // receiver, so `hs[i]` arrives typed `&Big`. The element address that
        // gen_lvalue_addr computes IS that reference, so treat it as a struct
        // receiver regardless of an outer ref annotation.
        TypeRef st = recv_ty;
        if (st && (TypeRef(st).kind() == LogosType::Kind::Ref ||
                   TypeRef(st).kind() == LogosType::Kind::MutRef ||
                   TypeRef(st).kind() == LogosType::Kind::Ptr) &&
            TypeRef(st).pointee())
            st = TypeRef(st).pointee();
        if (st && (TypeRef(st).kind() == LogosType::Kind::Struct ||
                   TypeRef(st).kind() == LogosType::Kind::ZonedStruct)) {
            if (auto addr = gen_lvalue_addr(recv_ref)) {
                // D3-sibling (bug-tuple-index-fat-recv-read, task #50): when
                // the CONTAINER's declared element type is itself Ref/MutRef/
                // Ptr, the element slot holds an INDIRECTION, not the object —
                // gen_lvalue_addr returns the SLOT address, one load short
                // (`t.0.len()` read the tuple slot as a Vec header; a
                // FatZoneMut element stores a ptr-to-pair, so the one load
                // yields the pair address and gen_recv_struct's repr_data
                // peel completes it). Gate on the container's DECLARED
                // element type, NOT recv_ty: method auto-ref makes inline
                // elements arrive typed `&Big` (a load there would regress
                // the K3/N2 inline-element case this arm exists for).
                TypeRef elem_decl;
                lir_view::ExprRef cont_ref;
                if (recv_kind == ec::Code::TupleIndex) {
                    lir_view::ETupleIndexView tv{recv_ref};
                    cont_ref = tv.receiver();
                    if (cont_ref) {
                        TypeRef ct = cont_ref.type(pool_impl());
                        while (ct && (ct.kind() == LogosType::Kind::Ref ||
                                      ct.kind() == LogosType::Kind::MutRef ||
                                      ct.kind() == LogosType::Kind::Ptr) &&
                               ct.pointee())
                            ct = ct.pointee();
                        if (ct && ct.kind() == LogosType::Kind::Tuple) {
                            auto es = ct.tuple_elems();
                            auto idx = lir_view::ETupleIndexView{recv_ref}.index();
                            if (idx < es.size()) elem_decl = es[idx];
                        }
                    }
                } else {
                    lir_view::EIndexReadView irv{recv_ref};
                    cont_ref = irv.receiver();
                    if (cont_ref) {
                        TypeRef ct = cont_ref.type(pool_impl());
                        while (ct && (ct.kind() == LogosType::Kind::Ref ||
                                      ct.kind() == LogosType::Kind::MutRef ||
                                      ct.kind() == LogosType::Kind::Ptr) &&
                               ct.pointee())
                            ct = ct.pointee();
                        if (ct && (ct.kind() == LogosType::Kind::Array ||
                                   ct.kind() == LogosType::Kind::Slice))
                            elem_decl = ct.elem();
                    }
                }
                if (elem_decl &&
                    (elem_decl.kind() == LogosType::Kind::Ref ||
                     elem_decl.kind() == LogosType::Kind::MutRef ||
                     elem_decl.kind() == LogosType::Kind::Ptr))
                    addr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
                                                               addr);
                return {addr, mlir_struct_key(st)};
            }
        }
    }
    // General case: evaluate expression, derive type name from LExpr.type
    auto ptr = gen_expr(recv);
    if (!ptr) return {nullptr, {}};
    // If the result is an aggregate struct (by-value return), spill to alloca.
    // AnyVal is a scalar-like 4-byte slot, not a by-value aggregate receiver.
    if (mlir::isa<mlir::LLVM::LLVMStructType>(ptr.getType()) &&
        (!recv_ty || !is_anyval(recv_ty)))
        ptr = spill_to_alloca(ptr);
    if (recv_ty) {
        TypeRef t = recv_ty;
        // Strip one level of pointer/reference to get the struct type
        TypeRef tv{t};
        if ((tv.kind() == LogosType::Kind::Ptr ||
             tv.kind() == LogosType::Kind::Ref ||
             tv.kind() == LogosType::Kind::MutRef) && tv.pointee()) t = tv.pointee();
        tv = TypeRef{t};
        if (tv.kind() == LogosType::Kind::Struct ||
            tv.kind() == LogosType::Kind::ZonedStruct)
            return {ptr, mlir_struct_key(t)};
        // A DstRef NAMES A STRUCT, and the strip above cannot reach it: `&Foo` /
        // `*const Foo` over a custom-DST struct is Kind::DstRef, not Ptr/Ref, and
        // a DstRef carries its identity in `struct_name`/`pkg_name` rather than
        // in a pointee. So it fell past this arm into the "not a struct" negative
        // below — which returns null SILENTLY, by design, for receivers that are
        // genuinely not structs. The method call then lowered to nothing.
        //
        // MEASURED: `(*p).m()` where `m` takes `self: *const Foo` and `Foo` is
        // `#[self_describing]`. Sema auto-refs the receiver, so the call arrives
        // with a DstRef-typed receiver and vanished here, taking its enclosing
        // `return` with it (conuco/memoria gendrop_probe; caught only because
        // mlir_gen's own return-dropped guard fired). The `&self` spelling of
        // the same method is unaffected: it reaches mlir_gen as a bare Deref
        // place whose type is the STRUCT, and takes the arm above.
        //
        // ONLY THE THIN (self-describing) FORM IS ANSWERED HERE. For such a DST
        // every reference form is the header pointer itself, so `ptr` already IS
        // the struct base. A plain `[T]`-tail DstRef is an 8B pointer to a
        // 16-byte {data,len} PAIR, where `ptr` addresses the pair and not the
        // object; that shape is left to the report below, so it is a red compile
        // rather than a second silent vanishing.
        if (tv.kind() == LogosType::Kind::DstRef &&
            dstref_pointee_self_describing(t)) {
            auto targs = tv.type_args();
            std::vector<TypeRef> targ_vec(targs.begin(), targs.end());
            std::string dst_pkg(tv.pkg_name());
            std::string concrete = concrete_struct_name_raw(
                std::string(tv.struct_name()), targ_vec, dst_pkg);
            for (const std::string& nm :
                 {qualify_pkg(tv.pkg_name(), concrete), concrete,
                  std::string(tv.struct_name())}) {
                if (!nm.empty() && struct_types_.count(nm)) return {ptr, nm};
            }
        }
    }
    // A receiver whose TYPE says plainly "not a struct" (slice/str, scalar,
    // fn-value, …) is a correct NEGATIVE answer, not a failure: callers probe
    // this helper on the lvalue route and fall back by design (first seen as
    // years of "unsupported receiver kind" noise from fmt's variadic tuples
    // with str elements — the fallback always worked; the print was the bug).
    if (recv_ty) {
        auto k = TypeRef(recv_ty).kind();
        TypeRef pt = TypeRef(recv_ty).pointee()
                   ? TypeRef(TypeRef(recv_ty).pointee())
                   : TypeRef(recv_ty);
        auto pk = pt.kind();
        auto nonstruct = [](LogosType::Kind kk) {
            return kk != LogosType::Kind::Struct
                && kk != LogosType::Kind::ZonedStruct
                && kk != LogosType::Kind::Tuple;
        };
        if (nonstruct(k) && nonstruct(pk))
            return {nullptr, {}};
    }
    // Name the genuinely unexpected offender: WHICH type, in which fn.
    bug_printf(
                 "unsupported receiver kind for struct access "
                 "(recv type '%s', kind %d, in %s)",
                 recv_ty ? std::string(type_str(recv_ty)).c_str() : "<none>",
                 recv_ty ? static_cast<int>(TypeRef(recv_ty).kind()) : -1,
                 cur_fn_name_.empty() ? "<unknown fn>" : cur_fn_name_.c_str());
    return {nullptr, {}};
}

mlir::Value MLIRGenImpl::gen_struct_lit(lir_view::EStructLitView v) {
    namespace ec = lir_schema::expr;
    std::string name(v.name());
    // ── DELETED (task #99): the `if (name == "AnyVal")` arm ────────────────
    // It sat AHEAD of the pkg-qualified `mlir_struct_key` probe three lines
    // below, intercepting the BARE literal name, and its stated purpose was
    // "Writ source still spells it as a struct literal (`AnyVal { raw: ... }`)".
    // MEASURED: `AnyVal {` occurs in ZERO stdlib modules, ZERO of the 6132
    // generated units under build/tests/logos/facts/*/gen/, and exactly one
    // .logos in the tree — tests/logos/ir/param_attrs_freeze_lattice.logos,
    // which DECLARES ITS OWN `struct AnyVal { raw: i64 }`. An instrumented
    // build confirmed the arm's only firing site corpus-wide (7406 files,
    // 5887 compiling) was that user struct's `main`, i.e. the very case it
    // miscompiles: the i64 payload was coerced into an i32 slot and read back
    // as garbage. The arm fired zero times for its stated purpose, so it is
    // deleted rather than shipped guarded, and the qualified key below — which
    // already answers correctly for the synthesised, un-packaged AnyVal — is
    // now the only path.
    // Try the pkg-qualified key first (via the lit's TypeRef), fall back to bare.
    std::string lookup_key;
    if (TypeRef lt = v.self.type(pool_impl());
        lt && (lt.kind() == LogosType::Kind::Struct ||
               lt.kind() == LogosType::Kind::ZonedStruct))
        lookup_key = mlir_struct_key(lt);
    // ── DELETED (task #106): the `: struct_types_.find(name)` bare-name arm ──
    // It was the last path by which a struct LITERAL could bind by bare name,
    // and `struct_types_`'s bare slot is the FIRST-REGISTERED-WINS alias
    // `register_struct` installs (#60) — so the arm's only possible effect was
    // to bind a literal to a same-named struct from ANOTHER package, silently,
    // exactly the wrong answer #99 and #102 closed at their own sites.
    //
    // MEASURED before deleting, with the arm bite-proved live by an
    // unconditional `[slit-any]` twin printed from this very line: across
    // 91,923 struct-literal lowerings — 44,614 from tests/logos (3,055 files,
    // pass + fail + ir, the #99/#102 homonym fixtures included), 35,582 from
    // the stdlib + examples build, 11,727 from tests/imported (3,711 files) —
    // the qualified key resolved EVERY time and this arm fired ZERO times.
    // An arm that fires zero times is deleted, not shipped guarded.
    //
    // A miss is now the `unknown struct` diagnostic below, which already names
    // BOTH the bare name and the qualified key. ⚠ That diagnostic does not, by
    // itself, fail the compile (task #103) — a caller that needs a refusal must
    // still assert an observable VALUE, not rc.
    auto sit = struct_types_.find(lookup_key);
    if (sit == struct_types_.end()) {
        bug_printf("unknown struct '%s' (qualified '%s')",
                     name.c_str(), lookup_key.c_str());
        return nullptr;
    }
    auto& info  = sit->second;
    auto alloca = create_entry_alloca(info.llvm_type);
    bool ok = true;
    v.each_field([&](std::string_view fn_sv, lir_view::ExprRef fval){
        if (!ok) return;
        std::string fname(fn_sv);
        // Find field metadata.
        const FieldInfo* fi = nullptr;
        for (auto& f : info.fields) if (f.name == fname) { fi = &f; break; }

        // A ZERO-WIDTH field (`u: ()`) has NO slot in the LLVM struct, so
        // `gep_field` cannot name one. That is not a failure — there is
        // nothing to store. Before this, `gep_field` returned null, the whole
        // struct literal lowered to nothing, and the `let` that consumed it was
        // DROPPED along with every dependent statement (measured on
        // tests/logos/pass/core_1_adv_unit_field: exit 0, wrong program).
        // The initializer is still evaluated: a void-typed initialiser may
        // carry effects, and dropping those is the same class of defect.
        if (fval) {
            TypeRef zw_ty = fval.type(pool_impl());
            if (zw_ty && !logos_to_mlir(zw_ty) &&
                TypeRef(zw_ty).kind() != LogosType::Kind::Never) {
                gen_expr(fval);   // effects only; there is no value and no slot
                return;
            }
        }

        auto gep = gep_field(alloca, info, fname);
        if (!gep) { ok = false; return; }

        // Special case: if the field is an inline array (LLVMArrayType) and
        // the initialiser is an EArrLit, copy elements one-by-one into the
        // struct field instead of storing a pointer returned by gen_arr_lit.
        auto arr_llvm = fi ? mlir::dyn_cast<mlir::LLVM::LLVMArrayType>(fi->type)
                           : mlir::LLVM::LLVMArrayType{};
        if (arr_llvm && fval.kind() == ec::Code::ArrLit) {
            lir_view::EArrLitView arr_view{fval};
            auto elem_type = arr_llvm.getElementType();
            // Large constant fill ([v; N] expansion) → memset / compact loop
            // straight into the field slot (see gen_arr_fill_fast).
            if (gen_arr_fill_fast(arr_view, arr_llvm, elem_type, gep)) return;
            // Cluster A (K3/N2): an AGGREGATE element (inline struct or nested
            // array) is pointer-represented by gen_expr; storing that 8-byte
            // pointer into the (wider) inline slot left only the pointer bits
            // in the array and 16 bytes of garbage, so reads through the real
            // element stride saw pointer bits as the field value (SIGSEGV /
            // miscompile). MEMCPY the element VALUE into the slot — mirrors
            // gen_arr_lit's struct-element path.
            bool elem_is_agg = elem_type &&
                (mlir::isa<mlir::LLVM::LLVMStructType>(elem_type) ||
                 mlir::isa<mlir::LLVM::LLVMArrayType>(elem_type));
            // `[&dyn Trait; N]` as a struct FIELD is lowered by THIS emitter,
            // not by gen_arr_lit — and it had no unsize, so a thin `&Concrete`
            // element was memcpy'd 16 bytes wide out of an 8-byte object
            // (MEASURED rc=139 on `W { t: [&a, &b] }`, while the same field
            // built from `[&a as &dyn Shape, …]` was green). Same one operation
            // as everywhere else: coerce_value_to_dyn_if_needed.
            TypeRef arr_lt = fval.type(pool_impl());
            TypeRef arr_elem_lt = arr_lt ? TypeRef(arr_lt).elem() : TypeRef(nullptr);
            uint64_t n = arr_view.count();
            for (uint64_t i = 0; i < n; ++i) {
                auto er = arr_view.elem(i);
                if (!er) { ok = false; return; }
                auto val = gen_expr(er);
                if (!val) { ok = false; return; }
                if (arr_elem_lt)
                    val = coerce_value_to_dyn_if_needed(val, arr_elem_lt,
                                                        er.type(pool_impl()));
                llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(i)};
                auto elem_gep = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_type(), arr_llvm, gep, idx);
                if (elem_is_agg && val.getType() == ptr_type()) {
                    auto bytes = (int64_t)mlir_abi_size(elem_type);
                    auto sz = builder_.create<mlir::LLVM::ConstantOp>(
                        loc_, builder_.getI64Type(),
                        builder_.getI64IntegerAttr(bytes));
                    builder_.create<mlir::LLVM::MemcpyOp>(
                        loc_, elem_gep, val, sz, /*isVolatile=*/false);
                } else {
                    val = coerce_numeric(val, elem_type);
                    builder_.create<mlir::LLVM::StoreOp>(loc_, val, elem_gep);
                }
            }
            return;
        }

        if (!fval) { ok = false; return; }
        TypeRef fval_ty = fval.type(pool_impl());
        // An uninhabited (`!`-typed) field — e.g. a PhantomData<!> marker in an
        // iterator struct monomorphised for the never type — has no runtime
        // value. gen_expr of a never-typed initialiser yields a malformed Value
        // whose getType() SIGSEGVs below; the field slot is zero-size anyway, so
        // skip it. (Surfaced by hoisting a generic match-temp scrutinee into an
        // Option<!> instantiation.)
        if (fval_ty && TypeRef(fval_ty).kind() == LogosType::Kind::Never) return;
        auto val = gen_expr(fval);
        if (!val) { ok = false; return; }
        // &dyn Trait field — value may be a concrete `&S` / `&mut S`; build the
        // fat-pointer slot (data+vtable) before storing the handle into the field.
        if (fi && !fi->trait_name.empty() && val.getType() == ptr_type()) {
            TypeRef vt(fval_ty);
            if (vt && vt.kind() != LogosType::Kind::TraitObject) {
                TypeRef pointee = vt;
                if (pointee && (pointee.kind() == LogosType::Kind::Ref ||
                                pointee.kind() == LogosType::Kind::MutRef ||
                                pointee.kind() == LogosType::Kind::Ptr) &&
                    pointee.pointee())
                    pointee = pointee.pointee();
                std::string src_struct;
                if (pointee && (pointee.kind() == LogosType::Kind::Struct ||
                                pointee.kind() == LogosType::Kind::ZonedStruct))
                    src_struct = concrete_struct_name(pointee);
                if (!src_struct.empty()) {
                    if (auto fat = coerce_to_dyn(val, fi->trait_name, src_struct, {},
                                                 fi->trait_pkg))
                        val = fat;
                }
            }
        }
        // Coerce scalar literals to the field's declared type (e.g. IntLit→i64, FloatLit→f32).
        if (fi && fi->type && !mlir::isa<mlir::LLVM::LLVMArrayType>(fi->type)) {
            if (mlir::isa<mlir::LLVM::LLVMStructType>(fi->type) &&
                val.getType() == ptr_type()) {
                // Inline struct field from a pointer-represented source. A
                // BIG aggregate must NOT round-trip through a first-class
                // LLVM struct value: `load %S` + `store %S` of a multi-KB
                // type scalarizes in instruction selection into thousands of
                // per-word movs (the queue-2 Query/QEnv structs made the
                // scheduler grind for minutes). Memcpy pointer→slot instead;
                // small aggregates keep the value form (more optimizable).
                uint64_t fsz = mlir_abi_size(fi->type);
                if (fsz > 64) {
                    auto sz = builder_.create<mlir::LLVM::ConstantOp>(
                        loc_, builder_.getI64Type(),
                        builder_.getI64IntegerAttr((int64_t)fsz));
                    builder_.create<mlir::LLVM::MemcpyOp>(loc_, gep, val, sz,
                                                          /*isVolatile=*/false);
                    return;
                }
                // Inline struct field: load the aggregate value from the alloca pointer.
                val = builder_.create<mlir::LLVM::LoadOp>(loc_, fi->type, val);
            } else {
                val = coerce_numeric(val, fi->type);
            }
        }
        // A field value that coerced to null is an uninhabited / zero-size
        // field (e.g. a PhantomData<!> marker in an iterator struct
        // monomorphised for the never type, or any `!`-typed field): there is
        // no value to materialise, so skip the store. Without this the next
        // `val.getType()` deref SIGSEGVs (surfaced by hoisting a generic
        // match-temp scrutinee into an Option<!> instantiation).
        if (!val) return;
        // Inline array field initialized from a non-ArrLit expression
        // (e.g. local var of type `[T; N]`): val is a *pointer* to the
        // source array, not the array value. Memcpy the data into the
        // field slot instead of storing the pointer bits.
        if (fi && mlir::isa<mlir::LLVM::LLVMArrayType>(fi->type) &&
            val.getType() == ptr_type()) {
            auto arr_t = mlir::cast<mlir::LLVM::LLVMArrayType>(fi->type);
            uint64_t sz = mlir_abi_size(arr_t);
            auto sz_val = builder_.create<mlir::arith::ConstantIntOp>(
                loc_, (int64_t)sz, 64);
            builder_.create<mlir::LLVM::MemcpyOp>(loc_, gep, val, sz_val, false);
            return;
        }
        builder_.create<mlir::LLVM::StoreOp>(loc_, val, gep);
    });
    return ok ? alloca : nullptr;
}

// ---------------------------------------------------------------------------
// Array helpers
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::get_subscript_ptr(const std::string& name) {
    auto it = scope_.find(name);
    if (it == scope_.end()) {
        // A caller that needs the slot has nothing to emit into: a malfunction.
        // (The place probe, gen_lvalue_addr_named, asks scope_ first.)
        bug_printf("undefined '%s' — get_subscript_ptr found no slot (in fn %s, line %u)",
                   name.c_str(), cur_fn_name_.c_str(), cur_stmt_line_);
        return nullptr;
    }
    return it->second;
}

mlir::Type MLIRGenImpl::subscript_elem_type(const std::string& name) {
    auto it = var_elem_types_.find(name);
    if (it != var_elem_types_.end()) return it->second;
    auto sit = var_subscript_.find(name);
    if (sit != var_subscript_.end()) return sit->second;
    return builder_.getI32Type();
}

// Is `v` a CONSTANT SPLAT — every element the same simple literal? Fills
// `all_zero` when the constant's bit pattern is all zeroes (memset-able).
// This is exactly the shape sema's `[v; N]` fill expansion produces (it
// re-lowers the same literal node per slot); explicit literals that happen
// to repeat one constant get the same (semantics-preserving) treatment.
static bool arr_lit_const_splat(lir_view::EArrLitView& v, uint64_t n,
                                bool* all_zero) {
    using EC = lir_schema::expr::Code;
    auto e0 = v.elem(0);
    if (!e0) return false;
    auto k0 = e0.kind();
    int64_t iv = 0;
    uint64_t fbits = 0;
    bool bv = false;
    std::string_view sv;
    bool zero = false;
    switch (k0) {
        case EC::LitInt: {
            lir_view::ELitIntView l{e0};
            if (l.value_hi() != 0) return false;   // 128-bit literals: keep simple
            iv = l.value();
            zero = (iv == 0);
            break;
        }
        case EC::LitFloat: {
            lir_view::ELitFloatView l{e0};
            double d = l.value();
            std::memcpy(&fbits, &d, sizeof fbits);
            zero = (fbits == 0);
            break;
        }
        case EC::LitBool: {
            lir_view::ELitBoolView l{e0};
            bv = l.value();
            zero = !bv;
            break;
        }
        case EC::LitStr: {
            lir_view::ELitStrView l{e0};
            sv = l.value();
            zero = false;   // a str view holds a (non-null) data pointer
            break;
        }
        default: return false;
    }
    for (uint64_t i = 1; i < n; ++i) {
        auto ei = v.elem(i);
        if (!ei || ei.kind() != k0) return false;
        switch (k0) {
            case EC::LitInt: {
                lir_view::ELitIntView l{ei};
                if (l.value() != iv || l.value_hi() != 0) return false;
                break;
            }
            case EC::LitFloat: {
                lir_view::ELitFloatView l{ei};
                double d = l.value();
                uint64_t b = 0;
                std::memcpy(&b, &d, sizeof b);
                if (b != fbits) return false;
                break;
            }
            case EC::LitBool: {
                lir_view::ELitBoolView l{ei};
                if (l.value() != bv) return false;
                break;
            }
            case EC::LitStr: {
                lir_view::ELitStrView l{ei};
                if (l.value() != sv) return false;
                break;
            }
            default: return false;
        }
    }
    *all_zero = zero;
    return true;
}

bool MLIRGenImpl::gen_arr_fill_fast(lir_view::EArrLitView v,
                                    mlir::LLVM::LLVMArrayType arr_type,
                                    mlir::Type elem_type, mlir::Value dst) {
    // Threshold: below this the unrolled form is small AND more optimizable.
    constexpr uint64_t kFillFastMin = 16;
    uint64_t n = arr_type.getNumElements();
    if (n < kFillFastMin) return false;
    bool zero = false;
    if (!arr_lit_const_splat(v, n, &zero)) return false;
    uint64_t esz = mlir_abi_size(elem_type);
    if (esz == 0) return false;
    if (zero) {
        // All-zero-bits scalar splat → ONE memset over the whole array.
        auto len = builder_.create<mlir::LLVM::ConstantOp>(
            loc_, builder_.getI64Type(),
            builder_.getI64IntegerAttr((int64_t)(esz * n)));
        auto z8 = builder_.create<mlir::LLVM::ConstantOp>(
            loc_, builder_.getI8Type(), builder_.getI8IntegerAttr(0));
        builder_.create<mlir::LLVM::MemsetOp>(loc_, dst, z8, len,
                                              /*isVolatile=*/false);
        return true;
    }
    // Non-zero constant splat: materialize the value ONCE ([v; N] evaluates
    // its operand once — Rust semantics), then a compact store loop.
    auto er = v.elem(0);
    if (!er) return false;
    auto val = gen_expr(er);
    if (!val) return false;
    bool agg_src = (mlir::isa<mlir::LLVM::LLVMStructType>(elem_type) ||
                    mlir::isa<mlir::LLVM::LLVMArrayType>(elem_type)) &&
                   val.getType() == ptr_type();
    if (!agg_src) val = coerce_numeric(val, elem_type);
    auto i64t = builder_.getI64Type();
    auto i_alloca = create_entry_alloca(i64t);
    auto c0 = builder_.create<mlir::LLVM::ConstantOp>(
        loc_, i64t, builder_.getI64IntegerAttr(0));
    auto c1 = builder_.create<mlir::LLVM::ConstantOp>(
        loc_, i64t, builder_.getI64IntegerAttr(1));
    auto cn = builder_.create<mlir::LLVM::ConstantOp>(
        loc_, i64t, builder_.getI64IntegerAttr((int64_t)n));
    builder_.create<mlir::LLVM::StoreOp>(loc_, c0, i_alloca);
    auto* region     = builder_.getBlock()->getParent();
    auto* cond_block = new mlir::Block();
    auto* body_block = new mlir::Block();
    auto* exit_block = new mlir::Block();
    region->push_back(cond_block);
    region->push_back(body_block);
    region->push_back(exit_block);
    builder_.create<mlir::cf::BranchOp>(loc_, cond_block);
    builder_.setInsertionPointToStart(cond_block);
    auto iv0 = builder_.create<mlir::LLVM::LoadOp>(loc_, i64t, i_alloca);
    auto cmp = builder_.create<mlir::LLVM::ICmpOp>(
        loc_, mlir::LLVM::ICmpPredicate::slt, iv0, cn);
    builder_.create<mlir::cf::CondBranchOp>(loc_, cmp, body_block, exit_block);
    builder_.setInsertionPointToStart(body_block);
    auto iv1 = builder_.create<mlir::LLVM::LoadOp>(loc_, i64t, i_alloca);
    llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), iv1.getResult()};
    auto gep = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), arr_type, dst, idx);
    if (agg_src) {
        auto sz = builder_.create<mlir::LLVM::ConstantOp>(
            loc_, i64t, builder_.getI64IntegerAttr((int64_t)esz));
        builder_.create<mlir::LLVM::MemcpyOp>(loc_, gep, val, sz,
                                              /*isVolatile=*/false);
    } else {
        builder_.create<mlir::LLVM::StoreOp>(loc_, val, gep);
    }
    auto nxt = builder_.create<mlir::LLVM::AddOp>(loc_, iv1, c1);
    builder_.create<mlir::LLVM::StoreOp>(loc_, nxt, i_alloca);
    builder_.create<mlir::cf::BranchOp>(loc_, cond_block);
    builder_.setInsertionPointToStart(exit_block);
    return true;
}

mlir::Value MLIRGenImpl::gen_arr_lit(lir_view::EArrLitView v, mlir::Type elem_type,
                                     TypeRef logos_elem) {
    uint64_t n = v.count();
    auto arr_type = mlir::LLVM::LLVMArrayType::get(elem_type, n);
    auto alloca   = create_entry_alloca(arr_type);
    // `[(), ()]`: zero-size elements have no value to store; each is evaluated
    // for its effects and the (zero-size) array is the slot itself.
    if (logos_elem && TypeRef(logos_elem).kind() == LogosType::Kind::Void) {
        for (uint64_t i = 0; i < n; ++i)
            if (auto er = v.elem(i)) (void)gen_expr(er);
        return alloca;
    }
    if (gen_arr_fill_fast(v, arr_type, elem_type, alloca)) return alloca;
    bool elem_is_array  = elem_type && mlir::isa<mlir::LLVM::LLVMArrayType>(elem_type);
    bool elem_is_struct = elem_type && mlir::isa<mlir::LLVM::LLVMStructType>(elem_type);
    // N4: `[&dyn Trait; N]` — the array element is a trait object (pointer to a
    // fat {data, vtable} slot). The element source is a concrete `&Concrete`,
    // so each element needs the same unsize coercion gen_struct_lit applies to
    // a `&dyn` field — without it the raw thin `&Concrete` is stored and a
    // later `arr[i].method()` reads a garbage vtable → SIGSEGV.
    TypeRef dyn_trait_elem = logos_elem;
    if (dyn_trait_elem && (TypeRef(dyn_trait_elem).kind() == LogosType::Kind::Ref ||
                           TypeRef(dyn_trait_elem).kind() == LogosType::Kind::MutRef ||
                           TypeRef(dyn_trait_elem).kind() == LogosType::Kind::Ptr) &&
        TypeRef(dyn_trait_elem).pointee())
        dyn_trait_elem = TypeRef(dyn_trait_elem).pointee();
    bool elem_is_dyn = dyn_trait_elem &&
        TypeRef(dyn_trait_elem).kind() == LogosType::Kind::TraitObject;
    for (uint64_t i = 0; i < n; ++i) {
        llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(i)};
        auto gep = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), arr_type, alloca, idx);
        auto er = v.elem(i);
        if (!er) return nullptr;
        TypeRef er_ty = er.type(pool_impl());
        if (elem_is_dyn) {
            auto val = gen_expr(er);
            if (!val) return nullptr;
            // Peel the source `&Concrete` to its struct, build the fat pointer.
            TypeRef vt(er_ty);
            if (vt && vt.kind() != LogosType::Kind::TraitObject) {
                TypeRef pointee = vt;
                if (pointee && (pointee.kind() == LogosType::Kind::Ref ||
                                pointee.kind() == LogosType::Kind::MutRef ||
                                pointee.kind() == LogosType::Kind::Ptr) &&
                    pointee.pointee())
                    pointee = pointee.pointee();
                std::string src_struct;
                if (pointee && (pointee.kind() == LogosType::Kind::Struct ||
                                pointee.kind() == LogosType::Kind::ZonedStruct))
                    src_struct = concrete_struct_name(pointee);
                if (!src_struct.empty() && val.getType() == ptr_type()) {
                    if (auto fat = coerce_to_dyn(
                            val, std::string(TypeRef(dyn_trait_elem).trait_name()),
                            src_struct, {}, TypeRef(dyn_trait_elem).pkg_name()))
                        val = fat;
                }
            }
            // `&dyn` array elements are inline 16-byte {data,vtable} fat pairs
            // (uniform fat model — matches logos_to_mlir([&dyn;N]) = [N x {ptr,
            // ptr}] and layout_of=16). `val` is a pointer to the fat pair, so
            // memcpy the 16 bytes INTO the slot (an 8-byte store would leave the
            // vtable half uninitialised → garbage dispatch).
            // ADR 0047 R3: a field read of a dyn handle carries the pair BY VALUE
            // (EFieldReadView): store it.
            if (mlir::isa<mlir::LLVM::LLVMStructType>(val.getType())) {
                builder_.create<mlir::LLVM::StoreOp>(loc_, val, gep);
                continue;
            }
            auto sz = builder_.create<mlir::LLVM::ConstantOp>(
                loc_, builder_.getI64Type(), builder_.getI64IntegerAttr(16));
            builder_.create<mlir::LLVM::MemcpyOp>(loc_, gep, val, sz, /*isVolatile=*/false);
            continue;
        }
        if (elem_is_struct) {
            // Element is an inline LLVM struct slot. gen_expr may return
            // either a pointer to the source struct (alloca/struct_lit) or
            // the struct value itself (function return). Either way, write
            // sizeof(struct) bytes into the slot so the *value* lives in
            // the array — this is what makes returning [Struct;N] safe.
            auto src = gen_expr(er);
            if (!src) return nullptr;
            if (src.getType() == ptr_type()) {
                auto bytes = (int64_t)mlir_abi_size(elem_type);
                auto sz = builder_.create<mlir::LLVM::ConstantOp>(
                    loc_, builder_.getI64Type(),
                    builder_.getI64IntegerAttr(bytes));
                builder_.create<mlir::LLVM::MemcpyOp>(
                    loc_, gep, src, sz, /*isVolatile=*/false);
            } else {
                builder_.create<mlir::LLVM::StoreOp>(loc_, src, gep);
            }
            continue;
        }
        if (elem_is_array) {
            auto inner_ptr = gen_expr(er);
            if (!inner_ptr) return nullptr;
            auto inner_arr_type = mlir::cast<mlir::LLVM::LLVMArrayType>(elem_type);
            auto inner_elem_type = inner_arr_type.getElementType();
            for (uint64_t j = 0; j < inner_arr_type.getNumElements(); ++j) {
                llvm::SmallVector<mlir::LLVM::GEPArg> inner_idx{int32_t(j)};
                auto src_gep = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_type(), inner_elem_type, inner_ptr, inner_idx);
                auto val = builder_.create<mlir::LLVM::LoadOp>(loc_, inner_elem_type, src_gep);
                auto dst_gep = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_type(), inner_elem_type, gep, inner_idx);
                builder_.create<mlir::LLVM::StoreOp>(loc_, val, dst_gep);
            }
        } else {
            auto val = gen_expr(er);
            if (!val) return nullptr;
            val = coerce_numeric(val, elem_type);
            builder_.create<mlir::LLVM::StoreOp>(loc_, val, gep);
        }
    }
    return alloca;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void for_each_symbol_use(mlir::Operation* op, llvm::function_ref<void(llvm::StringRef)> f) {
    op->walk([&](mlir::Operation* o) {
        o->getAttrDictionary().walk([&](mlir::SymbolRefAttr r) { f(r.getRootReference().getValue()); });
    });
}

mlir::OwningOpRef<mlir::ModuleOp> mlir_gen(mlir::MLIRContext& ctx,
                                            const LProgram& prog,
                                            bool debug_info,
                                            std::string_view main_source,
                                            bool overflow_checks,
                                            bool target_has_bmi2,
                                            std::string_view target_cpu,
                                            int shard_index,
                                            int shard_count,
                                            bool metaprog_round,
                                            const std::vector<std::string>* body_roots) noexcept
{
    auto t0 = std::chrono::steady_clock::now();
    MLIRGenImpl gen(ctx);
    gen.set_metaprog_round(metaprog_round);
    gen.set_body_roots(body_roots);
    gen.set_debug_info(debug_info);
    gen.set_overflow_checks(overflow_checks);
    gen.set_target_bmi2(target_has_bmi2);
    gen.set_target_cpu(target_cpu);
    gen.set_main_source(main_source);
    gen.set_shard(shard_index, shard_count);
    auto t_ctor = std::chrono::steady_clock::now();
    auto mod = gen.generate(prog);
    // #61: this gen round is over — INCLUDING when it bailed before the
    // verifier (a metaprog round whose snapshot does not lower yet returns
    // nullptr from inside generate). Declines recorded from here on belong to
    // the next round's program snapshot, and only the round whose mlir-gen
    // emits the object is the one `verify_layout_engines` can judge against
    // `llvm::DataLayout`. See the note over `layout::Decline`. A codegen unit's
    // round is the module's, ended once by lower_codegen_units.
    if (shard_count <= 1) layout::end_gen_round();
    auto t_gen = std::chrono::steady_clock::now();
    if (const char* e = std::getenv("LOGOS_MLIR_PHASE_TIMING"); e && e[0] && e[0] != '0') {
        auto ctor_us = std::chrono::duration_cast<std::chrono::microseconds>(t_ctor - t0).count();
        auto gen_us  = std::chrono::duration_cast<std::chrono::microseconds>(t_gen - t_ctor).count();
        std::fprintf(stderr, "[mlir-outer] ctor=%ldus generate=%ldus\n",
                     (long)ctor_us, (long)gen_us);
    }
    return mod;
}

} // namespace logos::compiler
