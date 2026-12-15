// Logos project — https://github.com/victor-smirnov/logos
//
// mlir_gen_dyn.cpp — Vtable emission, &dyn Trait coercion, dyn dispatch, closures.

#include "mlir_gen_impl.hpp"
#include "mangled_name.hpp"
#include "mono_impl.hpp"
#include <logos/compiler/const_promote.hpp>
#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <unordered_set>

namespace logos::compiler {

using namespace lir;

// ---------------------------------------------------------------------------
// emit_tier2_lookup — binary-search lookup for tier-2 type codes.
//
// Emits a func.func @<lookup_name>(type_code: i64) -> ptr that performs
// binary search over the sorted @<codes_name> array and returns the
// corresponding entry from @<fns_name>, or null if not found.
// ---------------------------------------------------------------------------

static void emit_tier2_lookup(
    mlir::OpBuilder& builder, mlir::Location loc,
    mlir::ModuleOp mod,
    const std::string& lookup_name,
    const std::string& codes_name,
    const std::string& fns_name,
    mlir::LLVM::LLVMArrayType codes_arr_type,
    mlir::LLVM::LLVMArrayType fns_arr_type,
    int64_t n)
{
    auto* ctx  = builder.getContext();
    auto  ptr_t = mlir::LLVM::LLVMPointerType::get(ctx);
    auto  i64_t = builder.getI64Type();

    // func @lookup(type_code: i64) -> ptr
    auto fn_type = mlir::FunctionType::get(ctx, {i64_t}, {ptr_t});
    builder.setInsertionPointToEnd(mod.getBody());
    auto fn = builder.create<mlir::func::FuncOp>(loc, lookup_name, fn_type);
    fn->setAttr("sym_visibility", mlir::StringAttr::get(ctx, "private"));
    auto* entry_block = fn.addEntryBlock();
    builder.setInsertionPointToStart(entry_block);

    mlir::Value type_code = entry_block->getArgument(0);

    // Allocas for loop variables: lo, hi, mid.
    mlir::Value alloca_one = builder.create<mlir::arith::ConstantIntOp>(loc, 1LL, 64);
    auto lo_alloca  = builder.create<mlir::LLVM::AllocaOp>(loc, ptr_t, i64_t, alloca_one);
    auto hi_alloca  = builder.create<mlir::LLVM::AllocaOp>(loc, ptr_t, i64_t, alloca_one);
    auto mid_alloca = builder.create<mlir::LLVM::AllocaOp>(loc, ptr_t, i64_t, alloca_one);

    auto zero64   = builder.create<mlir::arith::ConstantIntOp>(loc, 0LL, 64);
    auto nminus1  = builder.create<mlir::arith::ConstantIntOp>(loc, n - 1, 64);
    builder.create<mlir::LLVM::StoreOp>(loc, zero64,  lo_alloca);
    builder.create<mlir::LLVM::StoreOp>(loc, nminus1, hi_alloca);

    // Addresses of the sorted codes and fns globals.
    auto codes_addr = builder.create<mlir::LLVM::AddressOfOp>(loc, ptr_t, codes_name);
    auto fns_addr   = builder.create<mlir::LLVM::AddressOfOp>(loc, ptr_t, fns_name);

    // Create CFG blocks.
    auto* region       = builder.getBlock()->getParent();
    auto* cond_block   = new mlir::Block();
    auto* body_block   = new mlir::Block();
    auto* neq_block    = new mlir::Block();
    auto* lo_upd_block = new mlir::Block();
    auto* hi_upd_block = new mlir::Block();
    auto* found_block  = new mlir::Block();
    auto* exit_block   = new mlir::Block();
    region->push_back(cond_block);
    region->push_back(body_block);
    region->push_back(neq_block);
    region->push_back(lo_upd_block);
    region->push_back(hi_upd_block);
    region->push_back(found_block);
    region->push_back(exit_block);

    // entry → cond
    builder.create<mlir::cf::BranchOp>(loc, cond_block);

    // cond_block: loop while lo <= hi (signed; indices are non-negative).
    builder.setInsertionPointToStart(cond_block);
    {
        auto lo  = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, lo_alloca);
        auto hi  = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, hi_alloca);
        auto cmp = builder.create<mlir::arith::CmpIOp>(
            loc, mlir::arith::CmpIPredicate::sle, lo, hi);
        builder.create<mlir::cf::CondBranchOp>(loc, cmp, body_block, exit_block);
    }

    // body_block: compute mid, load codes[mid], compare.
    builder.setInsertionPointToStart(body_block);
    {
        auto lo2  = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, lo_alloca);
        auto hi2  = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, hi_alloca);
        auto sum  = builder.create<mlir::arith::AddIOp>(loc, lo2, hi2);
        auto two  = builder.create<mlir::arith::ConstantIntOp>(loc, 2LL, 64);
        mlir::Value mid = builder.create<mlir::arith::DivSIOp>(loc, sum, two);
        builder.create<mlir::LLVM::StoreOp>(loc, mid, mid_alloca);

        llvm::SmallVector<mlir::LLVM::GEPArg> gep;
        gep.push_back(int32_t(0));
        gep.push_back(mid);  // dynamic index (mlir::Value)
        auto code_slot = builder.create<mlir::LLVM::GEPOp>(
            loc, ptr_t, codes_arr_type, codes_addr, gep);
        auto code_mid = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, code_slot);

        auto eq = builder.create<mlir::arith::CmpIOp>(
            loc, mlir::arith::CmpIPredicate::eq, code_mid, type_code);
        builder.create<mlir::cf::CondBranchOp>(loc, eq, found_block, neq_block);
    }

    // neq_block: decide whether to go lo or hi.
    // Re-read codes[mid] to get code_mid (mid was stored to alloca by body_block).
    builder.setInsertionPointToStart(neq_block);
    {
        mlir::Value mid3 = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, mid_alloca);
        llvm::SmallVector<mlir::LLVM::GEPArg> gep;
        gep.push_back(int32_t(0));
        gep.push_back(mid3);
        auto code_slot = builder.create<mlir::LLVM::GEPOp>(
            loc, ptr_t, codes_arr_type, codes_addr, gep);
        auto code_mid2 = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, code_slot);
        // Use unsigned comparison: type_codes are logically u64.
        auto lt = builder.create<mlir::arith::CmpIOp>(
            loc, mlir::arith::CmpIPredicate::ult, code_mid2, type_code);
        builder.create<mlir::cf::CondBranchOp>(loc, lt, lo_upd_block, hi_upd_block);
    }

    // lo_upd_block: lo = mid + 1
    builder.setInsertionPointToStart(lo_upd_block);
    {
        auto mid4   = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, mid_alloca);
        auto one    = builder.create<mlir::arith::ConstantIntOp>(loc, 1LL, 64);
        auto new_lo = builder.create<mlir::arith::AddIOp>(loc, mid4, one);
        builder.create<mlir::LLVM::StoreOp>(loc, new_lo, lo_alloca);
        builder.create<mlir::cf::BranchOp>(loc, cond_block);
    }

    // hi_upd_block: hi = mid - 1
    builder.setInsertionPointToStart(hi_upd_block);
    {
        auto mid5   = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, mid_alloca);
        auto one    = builder.create<mlir::arith::ConstantIntOp>(loc, 1LL, 64);
        auto new_hi = builder.create<mlir::arith::SubIOp>(loc, mid5, one);
        builder.create<mlir::LLVM::StoreOp>(loc, new_hi, hi_alloca);
        builder.create<mlir::cf::BranchOp>(loc, cond_block);
    }

    // found_block: return fns[mid].
    builder.setInsertionPointToStart(found_block);
    {
        mlir::Value mid6 = builder.create<mlir::LLVM::LoadOp>(loc, i64_t, mid_alloca);
        llvm::SmallVector<mlir::LLVM::GEPArg> gep;
        gep.push_back(int32_t(0));
        gep.push_back(mid6);
        auto fn_slot = builder.create<mlir::LLVM::GEPOp>(
            loc, ptr_t, fns_arr_type, fns_addr, gep);
        auto fn_ptr = builder.create<mlir::LLVM::LoadOp>(loc, ptr_t, fn_slot);
        builder.create<mlir::func::ReturnOp>(loc, mlir::ValueRange{fn_ptr});
    }

    // exit_block: return null (type_code not found — programmer error).
    builder.setInsertionPointToStart(exit_block);
    {
        auto null_ptr = builder.create<mlir::LLVM::ZeroOp>(loc, ptr_t);
        builder.create<mlir::func::ReturnOp>(loc, mlir::ValueRange{null_ptr});
    }

    builder.setInsertionPointToEnd(mod.getBody());
}

// ---------------------------------------------------------------------------
// Trait vtable info (Pass 1b)
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Tag-dispatch tables (Pass 1c)
// ---------------------------------------------------------------------------
// Tier-1 (type_code 1-222): [223 x ptr] global array, O(1) direct index.
// Tier-2 (type_code 223+): sorted [N x i64] codes + [N x ptr] fns arrays;
//   a per-table binary-search lookup function (@__logos_tier2_*_lookup) is
//   emitted.  Both tiers are filled at program startup by the generated
//   @__logos_tag_dispatch_init function (injected at the top of main() in
//   mlir_gen.cpp Pass 3).
//
// Collision detection (Pass A):
//   For each (tag_system, trait, type_code) registration the compiler emits:
//     @__logos_tagdispatch_<ts>_<trait>_<XXXXXXXXXXXXXXXX> = global i8 1
//   with External linkage.  If two object files register the same tuple the
//   linker sees a multiply-defined symbol and aborts with an error.
//   The sentinel value (1) is arbitrary — only the symbol identity matters.

// Build the collision-detection symbol name.
// Format: __logos_tagdispatch_<ts>_<trait>_<type_code_hex16>
// '::' and other non-identifier chars in names are replaced with '_'.
static std::string collision_sym_name(const std::string& ts,
                                       const std::string& trait,
                                       uint64_t type_code)
{
    // Sanitize: replace chars invalid in LLVM symbol names.
    auto sanitize = [](const std::string& s) {
        std::string r; r.reserve(s.size());
        for (char c : s) r.push_back((c == ':' || c == '<' || c == '>') ? '_' : c);
        return r;
    };
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)type_code);
    // Use "__" (double underscore) as field separator so names that contain a
    // single underscore (e.g. "My_System" or "My_Trait") do not produce the
    // same symbol as a different (ts, trait) combination.
    return "__logos_tagdispatch__" + sanitize(ts) + "__" + sanitize(trait) + "__" + hex;
}

void MLIRGenImpl::emit_tag_dispatch_tables(mlir::ModuleOp mod, const LProgram& prog) {
    if (prog.dispatch_entries.empty()) return;

    // Compute which tag systems are fully covered by the binary archive.
    // For those systems we emit only external declarations (so gen_tagged_dispatch
    // can reference the tables) but no initialiser/body — the archive provides them.
    std::set<std::string> binary_tag_systems;
    if (!prog.binary_symbols.empty()) {
        std::map<std::string, bool> sys_all_binary;
        for (auto& de : prog.dispatch_entries) {
            std::string ts(de.tag_system());
            if (ts.empty() || de.type_code() == 0) continue;
            auto it = sys_all_binary.find(ts);
            if (it == sys_all_binary.end())
                sys_all_binary[ts] = true;
            if (!prog.binary_symbols.has(link_name_str(std::string(de.fn_symbol()))))
                sys_all_binary[ts] = false;
        }
        for (auto& [sys, all_bin] : sys_all_binary)
            if (all_bin) binary_tag_systems.insert(sys);
    }

    auto ptr_t = ptr_type();
    constexpr int kTier1Size = 256;
    auto arr_type_t1 = mlir::LLVM::LLVMArrayType::get(ptr_t, kTier1Size);

    // For binary tag systems emit External declarations so gen_tagged_dispatch
    // can emit AddressOf / call — the linker resolves them to the archive.
    if (!binary_tag_systems.empty()) {
        auto i64_t = builder_.getI64Type();
        std::set<std::string> decl_emitted;
        for (auto& de : prog.dispatch_entries) {
            std::string ts(de.tag_system());
            if (!binary_tag_systems.count(ts)) continue;
            if (de.type_code() == 0) continue;
            auto base = ts + "__" + std::string(de.trait_name()) + "__" + std::string(de.method_name());
            if (de.type_code() < static_cast<uint64_t>(kTier1Size)) {
                auto tname = "__logos_tag_dispatch__" + base;
                if (decl_emitted.insert(tname).second && !mod.lookupSymbol(tname)) {
                    builder_.setInsertionPointToEnd(mod.getBody());
                    builder_.create<mlir::LLVM::GlobalOp>(
                        loc_, arr_type_t1, false, mlir::LLVM::Linkage::External,
                        tname, mlir::Attribute{}, 0);
                }
            } else {
                auto t2key = "__logos_tier2__" + base;
                // forward-declare _codes, _fns as external (size unknown here, use i8 array of 0)
                for (auto& suffix : {std::string("_codes"), std::string("_fns")}) {
                    auto gname = t2key + suffix;
                    if (decl_emitted.insert(gname).second && !mod.lookupSymbol(gname)) {
                        builder_.setInsertionPointToEnd(mod.getBody());
                        auto arr0 = mlir::LLVM::LLVMArrayType::get(i64_t, 0);
                        builder_.create<mlir::LLVM::GlobalOp>(
                            loc_, arr0, false, mlir::LLVM::Linkage::External,
                            gname, mlir::Attribute{}, 0);
                    }
                }
                // forward-declare _lookup function
                auto lkp_name = t2key + "_lookup";
                if (decl_emitted.insert(lkp_name).second && !mod.lookupSymbol(lkp_name)) {
                    builder_.setInsertionPointToEnd(mod.getBody());
                    auto fn_type = builder_.getFunctionType(
                        {builder_.getI64Type()}, {ptr_t});
                    auto decl = builder_.create<mlir::func::FuncOp>(loc_, lkp_name, fn_type);
                    decl.setPrivate();
                }
            }
        }
    }

    // If every tag system is binary, declarations are enough — no definitions.
    if (!binary_tag_systems.empty()) {
        bool all_binary = true;
        for (auto& de : prog.dispatch_entries)
            if (!de.tag_system().empty() && !binary_tag_systems.count(std::string(de.tag_system())))
                { all_binary = false; break; }
        if (all_binary) return;
    }
    auto i64_t = builder_.getI64Type();

    struct Entry { uint64_t type_code; std::string fn_symbol; };
    // SEPARATOR CLASS — the table key is the THREE PARTS, carried. It used to
    // be the joined string `<sys>__<trait>__<method>`, and every consumer
    // recovered `sys` by cutting at the first `__` — which for a tag system
    // named `Sys_` yields `Sys`. The emitted ctor was then named
    // `__logos_tag_dispatch_init__Sys` while the reference stayed
    // `…__Sys_`, so the failure was DEFERRED TO THE LINKER (measured:
    // undefined symbol). With two systems `A` and `A_`, the split also MERGED
    // them into one `std::set` element and one system's ctor vanished.
    struct TableKey {
        std::string sys, trait, method;
        auto operator<=>(const TableKey&) const = default;
        std::string join()  const { return sys + "__" + trait + "__" + method; }
        std::string t1sym() const { return "__logos_tag_dispatch__" + join(); }
        std::string t2sym() const { return "__logos_tier2__" + join(); }
    };
    std::map<TableKey, std::vector<Entry>> tier1_tables;
    std::map<TableKey, std::vector<Entry>> tier2_tables;
    // Bug fix: store valid tier-2 entries for Pass D to avoid size mismatch.
    std::map<TableKey, std::vector<Entry>> tier2_valid_entries;

    for (auto& de : prog.dispatch_entries) {
        std::string ts(de.tag_system());
        // Skip dispatch entries from fully-binary tag systems.
        if (binary_tag_systems.count(ts)) continue;
        // type_code == 0 is unset (no impl registered yet); skip.
        // Codes 1-127 are valid for inline AnyVal slots; 128-255 for tier-1 zone types.
        if (de.type_code() == 0) continue;
        TableKey key{ts, std::string(de.trait_name()), std::string(de.method_name())};
        // Module system: dispatch entry stores a bare-module method symbol;
        // qualify it to the emitted link name so the table references resolve.
        auto fsym = link_name_str(std::string(de.fn_symbol()));
        if (de.type_code() < static_cast<uint64_t>(kTier1Size)) {
            tier1_tables[key].push_back({de.type_code(), fsym});
        } else {
            tier2_tables[key].push_back({de.type_code(), fsym});
        }
    }
    if (tier1_tables.empty() && tier2_tables.empty()) return;

    // ── Pass A: emit link-time collision detection sentinels ──────────────
    // One i8 global per unique (tag_system, trait_name, type_code) triple.
    // Deduplication: use a set to avoid emitting twice when a trait has
    // multiple methods (each method produces one LDispatchEntry for the same
    // type_code, but we only need one sentinel per type registration).
    {
        auto i8_t = builder_.getIntegerType(8);
        auto one_attr = mlir::IntegerAttr::get(i8_t, 1);
        std::set<std::string> emitted;
        for (auto& de : prog.dispatch_entries) {
            if (de.type_code() == 0) continue;
            if (binary_tag_systems.count(std::string(de.tag_system()))) continue;
            auto sym = collision_sym_name(std::string(de.tag_system()),
                                          std::string(de.trait_name()), de.type_code());
            if (!emitted.insert(sym).second) continue;    // already emitted this triple
            // Type-check the existing symbol: only skip if it is already the
            // expected i8 sentinel.  Any other symbol with the same name
            // (e.g. a user function) is a naming conflict — warn and skip.
            if (auto existing = mod.lookupSymbol(sym)) {
                if (!llvm::isa<mlir::LLVM::GlobalOp>(existing))
                    std::fprintf(stderr,
                        "warning: collision-sentinel name '%s' shadowed by "
                        "a non-global symbol; dispatch collision detection "
                        "for type_code 0x%llx may be suppressed\n",
                        sym.c_str(), (unsigned long long)de.type_code());
                continue;
            }
            builder_.setInsertionPointToEnd(mod.getBody());
            builder_.create<mlir::LLVM::GlobalOp>(
                loc_, i8_t, /*isConstant=*/true,
                mlir::LLVM::Linkage::External, sym, one_attr);
        }
    }

    // ── Pass B: emit zero-initialized [223 x ptr] globals for tier-1 ─────
    // Use Weak linkage when the table already exists in a binary archive so the
    // linker deduplicates rather than flagging a duplicate-definition error.
    for (auto& [t1key, _entries] : tier1_tables) {
        const std::string table_name = t1key.t1sym();
        if (mod.lookupSymbol(table_name)) continue;
        bool in_binary = prog.binary_symbols.has(table_name) > 0;
        auto linkage = in_binary ? mlir::LLVM::Linkage::Weak
                                 : mlir::LLVM::Linkage::External;
        builder_.setInsertionPointToEnd(mod.getBody());
        auto glob = builder_.create<mlir::LLVM::GlobalOp>(
            loc_, arr_type_t1, false, linkage, table_name, mlir::Attribute{}, 0);
        auto& ir = glob.getInitializerRegion();
        builder_.setInsertionPointToStart(builder_.createBlock(&ir));
        builder_.create<mlir::LLVM::ReturnOp>(
            loc_, builder_.create<mlir::LLVM::ZeroOp>(loc_, arr_type_t1));
        builder_.setInsertionPointToEnd(mod.getBody());
    }

    // ── Pass C: emit tier-2 data globals + binary-search lookup functions ─
    for (auto& [t2k, entries] : tier2_tables) {
        const std::string t2key = t2k.t2sym();
        // Bug fix: filter entries to only include those with valid callees.
        // This avoids creating sparse arrays with zeros that break binary search.
        std::vector<Entry> valid_entries;
        for (auto& e : entries) {
            if (mod.lookupSymbol<mlir::func::FuncOp>(e.fn_symbol)) {
                valid_entries.push_back(e);
            }
        }
        if (valid_entries.empty()) continue;  // skip tier-2 table if no valid entries
        std::sort(valid_entries.begin(), valid_entries.end(),
                  [](const Entry& a, const Entry& b){ return a.type_code < b.type_code; });

        // Bug fix: store valid_entries for Pass D to use.
        tier2_valid_entries[t2k] = valid_entries;
        int64_t n = static_cast<int64_t>(valid_entries.size());

        bool t2_in_binary = prog.binary_symbols.has(t2key + "_codes") > 0;
        auto t2_linkage = t2_in_binary ? mlir::LLVM::Linkage::Weak
                                       : mlir::LLVM::Linkage::External;

        auto codes_arr_type = mlir::LLVM::LLVMArrayType::get(i64_t, n);
        auto codes_name = t2key + "_codes";
        if (!mod.lookupSymbol(codes_name)) {
            builder_.setInsertionPointToEnd(mod.getBody());
            auto g = builder_.create<mlir::LLVM::GlobalOp>(
                loc_, codes_arr_type, false,
                t2_linkage, codes_name, mlir::Attribute{}, 0);
            auto& ir = g.getInitializerRegion();
            builder_.setInsertionPointToStart(builder_.createBlock(&ir));
            builder_.create<mlir::LLVM::ReturnOp>(
                loc_, builder_.create<mlir::LLVM::ZeroOp>(loc_, codes_arr_type));
            builder_.setInsertionPointToEnd(mod.getBody());
        }

        auto fns_arr_type = mlir::LLVM::LLVMArrayType::get(ptr_t, n);
        auto fns_name = t2key + "_fns";
        if (!mod.lookupSymbol(fns_name)) {
            builder_.setInsertionPointToEnd(mod.getBody());
            auto g = builder_.create<mlir::LLVM::GlobalOp>(
                loc_, fns_arr_type, false,
                t2_linkage, fns_name, mlir::Attribute{}, 0);
            auto& ir = g.getInitializerRegion();
            builder_.setInsertionPointToStart(builder_.createBlock(&ir));
            builder_.create<mlir::LLVM::ReturnOp>(
                loc_, builder_.create<mlir::LLVM::ZeroOp>(loc_, fns_arr_type));
            builder_.setInsertionPointToEnd(mod.getBody());
        }

        auto lookup_name = t2key + "_lookup";
        if (!mod.lookupSymbol<mlir::func::FuncOp>(lookup_name)) {
            emit_tier2_lookup(builder_, loc_, mod,
                              lookup_name, codes_name, fns_name,
                              codes_arr_type, fns_arr_type, n);
        }
    }

    // ── Pass D: emit per-tag-system __logos_tag_dispatch_init__<TagSystem> ──
    // One init function per non-binary tag system avoids symbol clashes when
    // the stdlib archive already provides its own init function.
    // Collect tag systems that have tables to initialize.
    std::set<std::string> active_systems;
    for (auto& [k, _] : tier1_tables)       active_systems.insert(k.sys);
    for (auto& [k, _] : tier2_valid_entries) active_systems.insert(k.sys);

    for (const auto& sys : active_systems) {
        auto ctor_name = "__logos_tag_dispatch_init__" + sys;
        if (mod.lookupSymbol<mlir::func::FuncOp>(ctor_name)) continue;
        auto ctor_type = mlir::FunctionType::get(builder_.getContext(), {}, {});
        builder_.setInsertionPointToEnd(mod.getBody());
        auto ctor_fn = builder_.create<mlir::func::FuncOp>(loc_, ctor_name, ctor_type);
        ctor_fn->setAttr("sym_visibility",
                         mlir::StringAttr::get(builder_.getContext(), "private"));
        auto* ctor_block = ctor_fn.addEntryBlock();
        builder_.setInsertionPointToStart(ctor_block);

        // Fill tier-1 tables for this tag system.
        for (auto& [t1key, entries] : tier1_tables) {
            if (t1key.sys != sys) continue;      // a FIELD comparison, not a split
            const std::string table_name = t1key.t1sym();
            auto table_addr = builder_.create<mlir::LLVM::AddressOfOp>(
                loc_, ptr_t, table_name);
            for (auto& e : entries) {
                auto callee = mod.lookupSymbol<mlir::func::FuncOp>(e.fn_symbol);
                if (!callee) continue;
                auto fn_ref = builder_.create<mlir::func::ConstantOp>(
                    loc_, callee.getFunctionType(), e.fn_symbol);
                auto fn_ptr = builder_.create<mlir::UnrealizedConversionCastOp>(
                    loc_, ptr_t, mlir::ValueRange{fn_ref}).getResult(0);
                mlir::Value idx = builder_.create<mlir::arith::ConstantIntOp>(
                    loc_, static_cast<int64_t>(e.type_code), 64);
                llvm::SmallVector<mlir::LLVM::GEPArg> gi;
                gi.push_back(int32_t(0));
                gi.push_back(idx);
                auto slot = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_t, arr_type_t1, table_addr, gi);
                builder_.create<mlir::LLVM::StoreOp>(loc_, fn_ptr, slot);
            }
        }

        // Fill tier-2 for this tag system.
        for (auto& [t2k, entries] : tier2_valid_entries) {
            if (t2k.sys != sys) continue;        // a FIELD comparison, not a split
            const std::string t2key = t2k.t2sym();
            int64_t n = static_cast<int64_t>(entries.size());
            auto codes_arr_type = mlir::LLVM::LLVMArrayType::get(i64_t, n);
            auto fns_arr_type   = mlir::LLVM::LLVMArrayType::get(ptr_t, n);
            auto codes_addr = builder_.create<mlir::LLVM::AddressOfOp>(
                loc_, ptr_t, t2key + "_codes");
            auto fns_addr = builder_.create<mlir::LLVM::AddressOfOp>(
                loc_, ptr_t, t2key + "_fns");
            for (int64_t i = 0; i < n; ++i) {
                auto callee = mod.lookupSymbol<mlir::func::FuncOp>(entries[i].fn_symbol);
                if (!callee) continue;
                mlir::Value idx = builder_.create<mlir::arith::ConstantIntOp>(loc_, i, 64);
                llvm::SmallVector<mlir::LLVM::GEPArg> gi;
                gi.push_back(int32_t(0));
                gi.push_back(idx);
                mlir::Value code_val = builder_.create<mlir::arith::ConstantIntOp>(
                    loc_, static_cast<int64_t>(entries[i].type_code), 64);
                auto code_slot = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_t, codes_arr_type, codes_addr, gi);
                builder_.create<mlir::LLVM::StoreOp>(loc_, code_val, code_slot);
                auto fn_ref = builder_.create<mlir::func::ConstantOp>(
                    loc_, callee.getFunctionType(), entries[i].fn_symbol);
                auto fn_ptr = builder_.create<mlir::UnrealizedConversionCastOp>(
                    loc_, ptr_t, mlir::ValueRange{fn_ref}).getResult(0);
                auto fn_slot = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_t, fns_arr_type, fns_addr, gi);
                builder_.create<mlir::LLVM::StoreOp>(loc_, fn_ptr, fn_slot);
            }
        }

        builder_.create<mlir::func::ReturnOp>(loc_);
        builder_.setInsertionPointToEnd(mod.getBody());
    }

    // Note: the constructor is a func.func, not a llvm.func. We cannot use
    // llvm.mlir.global_ctors here because its verifier requires llvm.func
    // symbols (which only exist after ConvertFuncToLLVM runs, after codegen).
    // Instead, mlir_gen.cpp injects a call to @__logos_tag_dispatch_init at
    // the start of main() after all function bodies are generated (Pass 3).

    // ── Pass E: emit public lookup wrappers for registry access ──────────
    // For each (TagSystem, trait, method) triple, generate:
    //   fn __logos_dispatch_lookup__<TS>__<trait>__<method>(code: u64) -> *const u8
    //
    // The wrapper checks tier-1 (if present) and falls back to tier-2 (if
    // present). Returns null when neither table has an entry. stdlib can
    // call this to expose `writ_fn_<trait>_<method>(code)` as a registry API
    // for reflection / deferred invocation.
    {
        std::set<TableKey> all_keys;
        for (auto& [k, _] : tier1_tables)        all_keys.insert(k);
        for (auto& [k, _] : tier2_valid_entries) all_keys.insert(k);

        auto lookup_ret_type = ptr_t;
        auto lookup_fn_type = mlir::FunctionType::get(
            builder_.getContext(), {i64_t}, {lookup_ret_type});

        for (auto& key : all_keys) {
            const std::string base = key.join();
            // A PUBLIC symbol, written by its callers with the declared names:
            // the tag system's package fold (ADR 0030 S9b) is not part of it.
            auto lookup_sym = "__logos_dispatch_lookup__" + SemaResult::strip_fold_codes(base);
            bool has_t1 = tier1_tables.count(key) > 0;
            bool has_t2 = tier2_valid_entries.count(key) > 0;
            if (!has_t1 && !has_t2) continue;

            // If stdlib declared this symbol `extern fn` (empty-body FuncOp),
            // reuse the existing declaration so the define below satisfies the
            // linker reference. Otherwise create a fresh FuncOp.
            mlir::func::FuncOp fn;
            if (auto existing = mod.lookupSymbol<mlir::func::FuncOp>(lookup_sym)) {
                if (!existing.getBody().empty()) continue;  // already defined
                fn = existing;
            } else {
                builder_.setInsertionPointToEnd(mod.getBody());
                fn = builder_.create<mlir::func::FuncOp>(
                    loc_, lookup_sym, lookup_fn_type);
            }
            // Public (default visibility) — stdlib and user code can call it.
            auto* entry = fn.addEntryBlock();
            builder_.setInsertionPointToStart(entry);
            auto code = entry->getArgument(0);

            auto null_ptr = builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_t);

            auto gen_tier1_load = [&](mlir::Value code_val) -> mlir::Value {
                auto table_addr = builder_.create<mlir::LLVM::AddressOfOp>(
                    loc_, ptr_t, "__logos_tag_dispatch__" + base);
                llvm::SmallVector<mlir::LLVM::GEPArg> gi;
                gi.push_back(int32_t(0));
                gi.push_back(code_val);
                auto slot = builder_.create<mlir::LLVM::GEPOp>(
                    loc_, ptr_t, arr_type_t1, table_addr, gi);
                return builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_t, slot);
            };
            auto gen_tier2_call = [&](mlir::Value code_val) -> mlir::Value {
                auto t2lkp = mod.lookupSymbol<mlir::func::FuncOp>(
                    "__logos_tier2__" + base + "_lookup");
                if (!t2lkp) return null_ptr;
                return builder_.create<mlir::func::CallOp>(
                    loc_, t2lkp, mlir::ValueRange{code_val}).getResult(0);
            };

            if (has_t1 && !has_t2) {
                // Tier-1 only: direct load. Out-of-range code would read past
                // the table; branch to guard it.
                auto bound = builder_.create<mlir::arith::ConstantIntOp>(
                    loc_, static_cast<int64_t>(kTier1Size), 64);
                auto in_range = builder_.create<mlir::arith::CmpIOp>(
                    loc_, mlir::arith::CmpIPredicate::ult, code, bound);
                auto* hit = new mlir::Block();
                auto* miss = new mlir::Block();
                fn.getBody().push_back(hit);
                fn.getBody().push_back(miss);
                builder_.create<mlir::cf::CondBranchOp>(loc_, in_range, hit, miss);

                builder_.setInsertionPointToStart(hit);
                auto fn_ptr = gen_tier1_load(code);
                builder_.create<mlir::func::ReturnOp>(loc_, mlir::ValueRange{fn_ptr});

                builder_.setInsertionPointToStart(miss);
                builder_.create<mlir::func::ReturnOp>(loc_, mlir::ValueRange{null_ptr});
            } else if (!has_t1 && has_t2) {
                auto fn_ptr = gen_tier2_call(code);
                builder_.create<mlir::func::ReturnOp>(loc_, mlir::ValueRange{fn_ptr});
            } else {
                // Both tiers: branch on code < kTier1Size.
                auto bound = builder_.create<mlir::arith::ConstantIntOp>(
                    loc_, static_cast<int64_t>(kTier1Size), 64);
                auto in_t1 = builder_.create<mlir::arith::CmpIOp>(
                    loc_, mlir::arith::CmpIPredicate::ult, code, bound);
                auto* t1b = new mlir::Block();
                auto* t2b = new mlir::Block();
                fn.getBody().push_back(t1b);
                fn.getBody().push_back(t2b);
                builder_.create<mlir::cf::CondBranchOp>(loc_, in_t1, t1b, t2b);

                builder_.setInsertionPointToStart(t1b);
                auto fn_ptr1 = gen_tier1_load(code);
                builder_.create<mlir::func::ReturnOp>(loc_, mlir::ValueRange{fn_ptr1});

                builder_.setInsertionPointToStart(t2b);
                auto fn_ptr2 = gen_tier2_call(code);
                builder_.create<mlir::func::ReturnOp>(loc_, mlir::ValueRange{fn_ptr2});
            }
            builder_.setInsertionPointToEnd(mod.getBody());
        }
    }
}

// ---------------------------------------------------------------------------
// §6.2 statics (S25): real global storage.
//
// Each `static [mut] NAME: T = expr;` becomes ONE llvm.mlir.global keyed by
// its link symbol. The global is zero-initialised; a @__logos_static_init
// function runs each initializer expr into the global's address at program
// startup (call injected into main's prologue in mlir_gen.cpp Pass 3). This
// gives every static a stable address and correct cross-fn read/write — the
// fix for the S25 segfault / read-before-write garbage where statics were
// const-inlined into a fresh per-use alloca. Extern-block decls (no value)
// emit an External declaration only.
// ---------------------------------------------------------------------------
void MLIRGenImpl::emit_static_globals(mlir::ModuleOp mod, const LProgram& prog) {
    bool any = false;
    for (auto& c : prog.consts) if (c.is_static()) { any = true; break; }
    if (!any) return;

    // A LIBRARY build (`--emit-module`, no `main`) does NOT own its statics'
    // storage or runtime initialization — only the final executable does. The
    // exe that links this archive re-emits + initializes every transitively-used
    // static (it has them in its prog.consts, lowered from the imported
    // .writ0) inside ITS own `__logos_static_init`, called from `main`. If a
    // library ALSO emitted defined globals + its own `__logos_static_init`, the
    // two collide under the linker's `--allow-multiple-definition`: two
    // `__logos_static_init` symbols and two definitions of each static — the
    // linker resolves them pathologically and `main`'s init call lands inside a
    // data symbol → SIGSEGV (cross-module `pub static` crash). So a library
    // emits EXTERNAL declarations only and no initializer; the exe provides both.
    // A `#![no_main]` program object is no library: it owns its statics, and
    // an ELF constructor runs their initializer (mlir_gen, pass 3b).
    bool is_library = !prog.no_main;
    for (auto& f : prog.functions)
        if (f && f.name() == "main") { is_library = false; break; }

    auto set_end = [&]{ builder_.setInsertionPointToEnd(mod.getBody()); };

    // An immutable static whose initializer is a constant (a literal, or an
    // array / tuple / struct of them — const_promote::is_const_value, the
    // predicate rvalue promotion shares) is DATA, as rustc places it in
    // .rodata: defined with its value in every module that sees it, linkonce_odr
    // so the copies fold, and never written at startup. A library therefore
    // carries its own tables — code that runs without the executable's `main`
    // (the metaprog JIT calling `char::is_alphabetic`) reads them initialised.
    std::unordered_set<std::string> const_data;

    // Pass A: emit the globals (skip if already present — stdlib precompiled +
    // current TU can both see a `pub static`).
    for (auto& c : prog.consts) {
        if (!c.is_static()) continue;
        std::string c_sym(c.sym());
        if (mod.lookupSymbol(c_sym)) continue;
        // ⚠ STORAGE TYPE, NOT THE REGISTER-POSITION SHORTHAND. `logos_to_mlir`
        // answers `ptr` for Struct/ZonedStruct/Tuple/tagged-Enum — the "passed
        // by pointer" convention used at param/field/scope positions. A GLOBAL
        // is STORAGE: declaring it `ptr` reserves 8 bytes, while Pass B below
        // memcpy's `layout_of(type).size` into it. MEASURED 2026-09-18 in the
        // emitted IR: `@pscalar$TBL : !llvm.ptr` receiving a 32-byte
        // `llvm.intr.memcpy` — an out-of-bounds write past an 8-byte object.
        // At -O0 the neighbouring bytes survive by luck; at -O2 the optimiser
        // is entitled to assume nothing follows, and the reads come back wrong
        // (struct exit 1, struct-with-array-field exit 2, tuple exit 1).
        //
        // THE ARRAY CASE IS THE BUILT-IN CONTROL: `logos_to_mlir` DOES build a
        // real `!llvm.array<4 x i64>` for an array static, and `static TBL:
        // [i64;4]` reads back correctly at BOTH -O0 and -O2. Same code, same
        // memcpy, correct declared type — so the declared type is the variable.
        //
        // The storage type of an aggregate is its by-value type, which is the
        // question ret_abi_type answers (struct/tuple/tagged enum by value).
        auto c_ty = c.type(pool_impl());
        mlir::Type llty = ret_abi_type(c_ty);
        if (!llty) llty = logos_to_mlir(c_ty);
        if (!llty) llty = builder_.getI32Type();
        set_end();
        // A `static mut` with a constant initializer is the same DATA, written in place: defined
        // linkonce_odr with its value in every module, the copies folding into ONE storage at link
        // (a C++17 `inline` variable, which is mutable, is emitted the same way). A library thus
        // owns it too — code that runs without the executable (the metaprog JIT calling
        // `writ_new`, which takes the next container id from one) finds it defined.
        if (!c.is_extern() && c.value() &&
            logos::compiler::const_promote::is_const_value(
                c.value(), pool_impl(), [](TypeRef) { return false; })) {
            auto g = builder_.create<mlir::LLVM::GlobalOp>(
                loc_, llty, /*isConstant=*/!c.is_mut(), mlir::LLVM::Linkage::LinkonceODR,
                c_sym, mlir::Attribute{}, /*alignment=*/0);
            auto* blk = builder_.createBlock(&g.getInitializerRegion());
            builder_.setInsertionPointToStart(blk);
            if (mlir::Value v = build_promoted_value_(c.value(), c_ty, llty)) {
                if (v.getType() != llty) {   // a byte-image struct (promoted_packed_): its type, llty's alignment
                    g.setGlobalType(v.getType());
                    g.setAlignment(mlir_abi_align(llty));
                }
                builder_.create<mlir::LLVM::ReturnOp>(loc_, mlir::ValueRange{v});
                const_data.insert(c_sym);
                continue;
            }
            g.erase();   // a shape the promoter cannot build: the runtime path below
            set_end();
        }
        if (c.is_extern() || is_library) {
            // External declaration — defined in another object (FFI, or — for a
            // library build — the final executable that links it).
            builder_.create<mlir::LLVM::GlobalOp>(
                loc_, llty, /*isConstant=*/false, mlir::LLVM::Linkage::External,
                c_sym, mlir::Attribute{}, /*alignment=*/0);
            continue;
        }
        // Defined here: zero-initialised, runtime-filled at startup. NOT marked
        // isConstant even for immutable `static` — we store the initializer at
        // startup (a constant global can't be written); immutability is
        // enforced at sema (write to non-mut static rejected).
        auto g = builder_.create<mlir::LLVM::GlobalOp>(
            loc_, llty, /*isConstant=*/false, mlir::LLVM::Linkage::External,
            c_sym, mlir::Attribute{}, /*alignment=*/0);
        auto& region = g.getInitializerRegion();
        auto* blk = builder_.createBlock(&region);
        builder_.setInsertionPointToStart(blk);
        auto zero = builder_.create<mlir::LLVM::ZeroOp>(loc_, llty);
        builder_.create<mlir::LLVM::ReturnOp>(loc_, mlir::ValueRange{zero});
    }

    // Pass B: @__logos_static_init runs every defined static's initializer into
    // its global address. A library build emits no initializer (see above) —
    // the final executable owns it.
    if (is_library) return;
    std::vector<lir_view::ConstView> with_init;
    for (auto& c : prog.consts)
        if (c.is_static() && !c.is_extern() && c.value() && !const_data.count(std::string(c.sym())))
            with_init.push_back(c);
    if (with_init.empty()) return;

    auto void_fn_type = mlir::FunctionType::get(builder_.getContext(), {}, {});
    set_end();
    auto init_fn = builder_.create<mlir::func::FuncOp>(
        loc_, "__logos_static_init", void_fn_type);
    init_fn.setPrivate();
    auto* entry = init_fn.addEntryBlock();
    builder_.setInsertionPointToStart(entry);
    auto save_fn = cur_fn_name_;
    auto save_entry = cur_entry_block_;
    cur_fn_name_ = "__logos_static_init";
    cur_entry_block_ = static_init_entry_ = entry;
    for (auto& c : with_init) {
        auto val = gen_expr(c.value());
        if (!val) continue;
        std::string c_sym(c.sym());
        TypeRef c_type = c.type(pool_impl());
        auto addr = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), c_sym);
        TypeRef vt(c_type);
        auto vk = vt.kind();
        bool aggregate = vk == LogosType::Kind::Struct ||
                         vk == LogosType::Kind::ZonedStruct ||
                         vk == LogosType::Kind::Tuple || vk == LogosType::Kind::Closure ||
                         vk == LogosType::Kind::Array ||
                         fat_pair_value_(vt) ||
                         (vk == LogosType::Kind::Enum &&
                          resolve_tagged_enum(std::string(vt.enum_name()), c_type));
        if (aggregate && val.getType() == ptr_type()) {
            builder_.create<mlir::LLVM::MemcpyOp>(loc_, addr, val,
                                                  size_const(c_type),
                                                  /*isVolatile=*/false);
        } else {
            builder_.create<mlir::LLVM::StoreOp>(loc_, val, addr);
        }
    }
    builder_.create<mlir::func::ReturnOp>(loc_);
    cur_fn_name_ = save_fn;
    cur_entry_block_ = save_entry;
    static_init_entry_ = nullptr;
    has_static_init_ = true;
}


void MLIRGenImpl::emit_trait_vtables(mlir::ModuleOp /*mod*/, const LProgram& prog) {
    // ADR 0030 S9 row 8: a vtable is mono's record for (trait, Self) — each
    // slot the function of the impl C-OBL selected, by its link name here.
    std::unordered_map<std::string, lir_view::FunctionView> fn_by_name;
    for (auto& fp : prog.functions) if (fp) fn_by_name.emplace(std::string(fp.name()), fp);
    for (auto& sd : prog.structs)
        for (auto& mp : sd.methods()) if (mp) fn_by_name.emplace(std::string(mp.name()), mp);
    for (auto& [key, slots] : prog.vtables) {
        auto& out = vtable_slots_[key];
        out.clear();
        for (auto& sym : slots) {
            auto fit = sym.empty() ? fn_by_name.end() : fn_by_name.find(sym);
            out.push_back(fit != fn_by_name.end() ? link_name(fit->second)
                          : sym.starts_with("$fnshim$") ? std::string(sym) : std::string());
        }
    }

    // Record each trait's method names (vtable slot order) and whether a
    // blanket impl provides it — so build_inline_vtable can synthesize a
    // `<Concrete>__<method>` vtable for types that reach `&dyn Trait` only
    // through the blanket (the blanket impl block registers the typevar
    // target, not each concrete instantiation).
    for (auto& td : prog.traits) {
        // Keyed by the trait's identity, as the upcast list names supertraits.
        std::string tname = td.pkg().empty() ? std::string(td.name())
                                             : std::string(td.pkg()) + "::" + std::string(td.name());
        auto& mn = trait_method_names_[tname];
        mn.clear();
        // Full supertrait-closure slot order (sema single-sourced this in
        // vtable_method_order); supertrait methods get real slots so they are
        // dispatchable through `&dyn Sub`. Falls back to own methods for a
        // trait with no supertraits (identical to the old behaviour).
        auto vmo = td.vtable_method_order();
        if (!vmo.empty())
            for (auto& [owner, mname] : vmo) mn.push_back(std::string(mname));
        else
            td.each_method([&](lir_view::TraitMethodSigView m) { mn.push_back(std::string(m.name())); });
        {
            auto& sr = trait_slot_recv_[tname];
            sr.clear();
            for (auto r : td.vtable_slot_recv()) sr.push_back(std::string(r));
        }
        {
            auto& us = trait_upcast_supers_[tname];
            us.clear();
            for (auto sv : td.upcast_supertraits()) us.push_back(std::string(sv));
        }
    }
}

// ---------------------------------------------------------------------------
// Build inline vtable [N x ptr] heap-allocated for a concrete type.
// ---------------------------------------------------------------------------

// Emit (once, deduped) the `__drop_in_place__<type>` glue function: a
// `func.func(ptr)` whose body runs the concrete type's FULL drop via
// gen_drop_value, then returns. Becomes slot 0 of every vtable (Rust-faithful;
// size/align slots omitted because Logos `dealloc` = libc `free`). For a Copy /
// drop-less type the body is an empty no-op — still emitted so slot 0 is valid.
std::string MLIRGenImpl::type_item_symbol_(TypeRef ty, std::string_view key, std::string_view item) const {
    using K = LogosType::Kind;
    std::string home;
    if (ty && (ty.kind() == K::Struct || ty.kind() == K::ZonedStruct || ty.kind() == K::Enum))
        home = std::string(ty.pkg_name());
    if (home.empty()) home = "logos.lang.ptr";
    const std::string mid = prog_ ? std::string(prog_->pkg_module_ids.get_str(home)) : std::string();
    return sym::link_symbol(home + "." + std::string(key) + "__" + std::string(item), home, mid);
}

std::string MLIRGenImpl::emit_drop_in_place_glue(std::string_view type_name,
                                                  TypeRef ty) {
    DebugScopeSuspend _dbg(this);  // -g: its own function, not the caller's scope
    // Keyed by the symbol, which carries the type's package: two types of one
    // spelling in two packages are two glues. A closure type's spelling is its
    // signature, shared by every literal of that signature: its key is its def-path.
    const bool closure = ty && ty.kind() == LogosType::Kind::Closure;
    std::string sym = type_item_symbol_(ty, closure ? "$cl" + type_symbol_code(ty) : std::string(type_name),
                                        "$drop_glue");
    if (auto it = dyn_drop_glue_.find(sym); it != dyn_drop_glue_.end())
        return it->second;
    dyn_drop_glue_[sym] = sym;
    auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    if (parent_mod.lookupSymbol(sym)) return sym;
    auto* ctx = builder_.getContext();
    mlir::OpBuilder::InsertionGuard guard(builder_);
    builder_.setInsertionPointToEnd(parent_mod.getBody());
    // An unsized `ty` (a Box's content, ADR 0055 D6) takes its metadata too.
    const bool fat = ty && pointee_meta_(ty) != logos::compiler::layout::Meta::Thin;
    auto fn_type = fat ? mlir::FunctionType::get(ctx, {ptr_type(), builder_.getI64Type()}, {})
                       : mlir::FunctionType::get(ctx, {ptr_type()}, {});
    auto fn = builder_.create<mlir::func::FuncOp>(loc_, sym, fn_type);
    // Every object whose vtable names it emits it; the linker keeps one.
    fn->setAttr("llvm.linkage", mlir::LLVM::LinkageAttr::get(ctx, mlir::LLVM::Linkage::LinkonceODR));
    auto* entry = fn.addEntryBlock();
    builder_.setInsertionPointToStart(entry);
    auto* outer_entry = cur_entry_block_;
    cur_entry_block_ = entry;   // its allocas are its own
    if (ty) gen_drop_in_place_(entry->getArgument(0), ty, fat ? mlir::Value(entry->getArgument(1)) : mlir::Value{});
    builder_.create<mlir::func::ReturnOp>(loc_);
    cur_entry_block_ = outer_entry;
    return sym;
}

std::string MLIRGenImpl::emit_closure_drop_glue(
        const std::string& closure_id,
        mlir::Type cap_struct,
        const std::vector<TypeRef>& capture_types,
        const std::vector<TypeRef>& capture_field_types,
        const std::vector<bool>& capture_drops,
        const char* prefix) {
    DebugScopeSuspend _dbg(this);  // -g: its own function, not the caller's scope
    const std::string cache_key = std::string(prefix) + closure_id;
    if (auto it = closure_drop_glue_.find(cache_key);
        it != closure_drop_glue_.end())
        return it->second;
    std::string sym = prefix;
    for (char c : closure_id)
        sym += (std::isalnum((unsigned char)c) || c == '_') ? c : '_';
    closure_drop_glue_[cache_key] = sym;
    auto parent_mod =
        builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    if (parent_mod.lookupSymbol(sym)) return sym;
    auto* ctx = builder_.getContext();
    mlir::OpBuilder::InsertionGuard guard(builder_);
    builder_.setInsertionPointToEnd(parent_mod.getBody());
    // (self) -> void as an llvm.func — like the closure body itself. The body
    // freely emits func.call to regular drop fns (in_llvm_func_=true).
    auto void_t = mlir::LLVM::LLVMVoidType::get(ctx);
    auto fn_t = mlir::LLVM::LLVMFunctionType::get(void_t, {ptr_type()}, false);
    auto fn = builder_.create<mlir::LLVM::LLVMFuncOp>(loc_, sym, fn_t);
    fn.setLinkage(mlir::LLVM::Linkage::Private);
    auto* entry = fn.addEntryBlock(builder_);
    builder_.setInsertionPointToStart(entry);
    bool saved_in_llvm = in_llvm_func_;
    in_llvm_func_ = true;
    auto env_ptr = entry->getArgument(0);
    // Drop each owned droppable capture (field i). RFC-2229 phase-2: when
    // capture_field_types[i] is set the field holds the NARROW field's value
    // (not the root); drop the FIELD type, not the root.
    for (size_t i = 0; i < capture_types.size(); ++i) {
        if (i >= capture_drops.size() || !capture_drops[i]) continue;
        llvm::SmallVector<mlir::LLVM::GEPArg> gi{int32_t(0), int32_t(i)};
        auto fp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), cap_struct, env_ptr, gi);
        TypeRef drop_t = (i < capture_field_types.size() && capture_field_types[i])
            ? capture_field_types[i] : capture_types[i];
        gen_drop_value(fp, drop_t, /*run_user_drop=*/true);
    }
    in_llvm_func_ = saved_in_llvm;
    if (!is_terminated(builder_.getBlock()))
        builder_.create<mlir::LLVM::ReturnOp>(loc_, mlir::ValueRange{});
    return sym;
}

mlir::Value MLIRGenImpl::build_inline_vtable(std::string_view trait_name,
                                               std::string_view type_name,
                                               TypeRef concrete_ty,
                                               std::string_view trait_pkg,
                                               const std::vector<TypeRef>& trait_args) {
    std::string sym = ensure_vtable_global(trait_name, type_name, concrete_ty, trait_pkg, trait_args);
    if (sym.empty()) return nullptr;
    // AddressOf the `[N x ptr]` global, then its address point: element 1, after the type document.
    mlir::Value g = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), sym);
    llvm::SmallVector<mlir::LLVM::GEPArg> one{int32_t(1)};
    return builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), ptr_type(), g, one);
}

std::string MLIRGenImpl::ensure_vtable_global(std::string_view trait_name,
                                              std::string_view type_name,
                                              TypeRef concrete_ty,
                                              std::string_view trait_pkg,
                                              const std::vector<TypeRef>& trait_args) {
    // ADR 0030 S9 row 8: the vtable mono recorded for this coercion.
    const std::string trait_id = trait_pkg.empty() ? std::string(trait_name)
                                                   : std::string(trait_pkg) + "::" + std::string(trait_name);
    const std::string key = concrete_ty ? vtable_key(trait_id, trait_args, concrete_ty) : std::string();
    // Already built (also breaks supertrait-diamond recursion).
    if (auto git = dyn_vtable_globals_.find(key); git != dyn_vtable_globals_.end())
        return git->second;
    auto vit = vtable_slots_.find(key);
    if (vit == vtable_slots_.end()) return "";
    for (size_t i = 0; i < vit->second.size(); ++i)
        if (vit->second[i].empty())
            bug("vtable of '{}' as 'dyn {}': slot {} has no function — no impl item answered it",
                type_name, trait_id, i);
    // Rust-faithful vtable header: [ drop_in_place, size_of_T, align_of_T,
    // method0..N ]. size/align come from the unified layout_of(T) and are
    // encoded as `__logos_lit__<N>` slots — the post-lowering materializer
    // (compile_pipeline) detects the prefix and emits IntToPtr(ConstantInt)
    // instead of AddressOf, keeping the homogeneous [N x ptr] table. Methods
    // follow at slots 3..N (gen_dyn_dispatch adds the +3 shift). size/align
    // enable Rc<dyn>/Arc<dyn> to compute the RcInner layout for clone/drop.
    auto layout = concrete_ty ? layout_of(concrete_ty) : Layout{0, 1};
    std::vector<std::string> slots;
    slots.reserve(vit->second.size() + 4);
    // ADR 0060 R7: slot -1, before the address point, is T's type document (type_of_val), as the
    // Itanium C++ ABI keeps the type_info pointer at a negative vtable offset; every index at and
    // after the address point is Rust's. `__logos_tydoc__<offset>:<global>`, the document's address.
    // R9: a unit compiled `-C rtti=off` leaves the slot null (the layout does not depend on the flag).
    if (concrete_ty && rtti_) {
        int64_t root_rel = 0;
        const std::string dsym = type_image_(concrete_ty, {}, 0, &root_rel);
        slots.push_back(std::format("__logos_tydoc__{}:{}", 8 + root_rel, dsym));
    } else {
        slots.push_back(std::string());
    }
    slots.push_back(emit_drop_in_place_glue(type_name, concrete_ty));
    slots.push_back("__logos_lit__" + std::to_string(layout.size));
    slots.push_back("__logos_lit__" + std::to_string(layout.align));
    for (auto& m : vit->second)
        slots.push_back(m.starts_with("$fnshim$") ? fn_trait_shim_(concrete_ty, std::string_view(m).substr(8)) : m);
    // Stored super-vtable pointers (Rust trait-upcasting): one slot per
    // transitive supertrait, AFTER the methods, in `upcast_supertraits` order.
    // An upcast `&dyn Sub → &dyn Super` loads slot [3 + |methods| + idx(Super)]
    // to recover Super's vtable. Recurse to ensure each super's global exists;
    // the `__logos_vtref__<sym>` marker tells the post-lowering materializer to
    // AddressOf that global (vs. a method func or a size/align literal).
    if (auto sit = trait_upcast_supers_.find(trait_id);
        sit != trait_upcast_supers_.end()) {
        for (auto& super : sit->second) {
            std::string ssym = ensure_vtable_global(super, type_name, concrete_ty);
            slots.push_back(ssym.empty() ? std::string() : "__logos_vtref__" + ssym);   // its address point
        }
    }
    auto& methods = slots;
    size_t n = methods.size();
    auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();

    // TRUE STATIC vtable: one `constant [N x ptr]` global per (trait, type) in
    // .rodata/.data.rel.ro — Rust-style, zero heap, zero runtime init. The
    // address-of-method INITIALIZER can't be built here (`llvm.mlir.addressof`
    // of a method needs an `llvm.func`, but methods are still `func.func`
    // pre-lowering), so we emit a zero-init placeholder now + record the slot
    // method symbols; the initializer is materialised after func→llvm lowering
    // (lower_mlir_to_llvm_dialect, via the `logos.vtable_specs` module attr). The
    // coercion just takes the global's address — the vtable ptr.
    std::string sym;
    if (auto git = dyn_vtable_globals_.find(key); git != dyn_vtable_globals_.end()) {
        sym = git->second;
    } else {
        // R9: a vtable without its document is another symbol, so a linked program never merges the two
        // and a `dyn` answers by the unit that built its vtable.
        sym = type_item_symbol_(concrete_ty, key, rtti_ ? "$vtable" : "$vtable$nortti");
        if (!parent_mod.lookupSymbol(sym)) {
            auto arr_type = mlir::LLVM::LLVMArrayType::get(ptr_type(), n ? n : 1);
            mlir::OpBuilder::InsertionGuard guard(builder_);
            builder_.setInsertionPointToEnd(parent_mod.getBody());
            auto glob = builder_.create<mlir::LLVM::GlobalOp>(
                loc_, arr_type, /*isConstant=*/true,
                mlir::LLVM::Linkage::LinkonceODR, sym, mlir::Attribute{}, 0);
            auto& ir = glob.getInitializerRegion();
            builder_.setInsertionPointToStart(builder_.createBlock(&ir));
            builder_.create<mlir::LLVM::ReturnOp>(
                loc_, builder_.create<mlir::LLVM::ZeroOp>(loc_, arr_type));
            dyn_vtable_specs_.push_back({sym, methods});
        }
        dyn_vtable_globals_[key] = sym;
    }
    return sym;
}

// ---------------------------------------------------------------------------
// Build a &dyn Trait fat pointer from a concrete data_ptr.
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::coerce_to_dyn(mlir::Value data_ptr, std::string_view trait_name,
                                        std::string_view src_type_name,
                                        TypeRef concrete_ty,
                                        std::string_view trait_pkg,
                                        const std::vector<TypeRef>& trait_args,
                                        std::source_location sl) {
    coerce_census_("coerce_to_dyn", sl);
    auto dyn_struct = dyn_llvm_type();
    // The {data,vtable} fat pair lives in a STACK alloca (value-fat-pair model,
    // like a slice) — `&dyn`/`*dyn`/`Box<dyn>` are all uniform 16-byte fat. The
    // value is a pointer to this storage; escape consumers (enum payload, struct
    // field, Vec slot, return) copy the 16 bytes into their OWN inline storage,
    // so the fat pair travels by value and never needs a heap handle. Owning
    // `Box<dyn>`'s `data` half is the heap concrete, freed by vtable[0] on drop.
    // (A former `heap=true` path malloc'd a thin handle for a raw `*dyn` escape /
    // `Ptr<TraitObject>` local — conceptually broken, non-Rust, and provably
    // unreachable across all 5433 tests/stdlib/examples; removed. A future raw
    // escape would use a `*u8`/system-type widened via an intrinsic.)
    auto alloca = create_entry_alloca(dyn_struct);
    if (!alloca) return nullptr;
    // Store data pointer at field 0
    llvm::SmallVector<mlir::LLVM::GEPArg> idx0{int32_t(0), int32_t(0)};
    auto dp = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), dyn_struct, alloca, idx0);
    builder_.create<mlir::LLVM::StoreOp>(loc_, data_ptr, dp);
    // Store vtable pointer at field 1
    auto vtable = build_inline_vtable(trait_name, src_type_name, concrete_ty, trait_pkg, trait_args);
    if (vtable) {
        llvm::SmallVector<mlir::LLVM::GEPArg> idx1{int32_t(0), int32_t(1)};
        auto vp = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_type(), dyn_struct, alloca, idx1);
        builder_.create<mlir::LLVM::StoreOp>(loc_, vtable, vp);
    } else {
        // R2. A `&dyn Trait` whose vtable half is left UNINITIALISED is not a
        // degraded answer, it is a loaded gun: the first dispatch reads stack
        // garbage as a function pointer. This used to be a silent `if (vtable)`
        // with no else — measured: `box_<k_>` reached `&dyn Sp` with no vtable
        // emitted, logosc exited 0 with ZERO stderr, and the program SIGSEGV'd.
        // The malfunction is mlir-gen's own, so it goes through mlir-gen's sink
        // and FAILS the compile.
        bug("no vtable for '{}' as '&dyn {}' — the fat pointer's vtable half "
            "would be left uninitialised and the first dispatch would jump "
            "through stack garbage",
            src_type_name, trait_name);
    }
    return alloca;
}

mlir::Value MLIRGenImpl::coerce_value_to_dyn_if_needed(
        mlir::Value val, TypeRef slot_lt, TypeRef val_lt, std::source_location sl) {
    using K = LogosType::Kind;
    if (!val || !slot_lt || !val_lt) return val;
    auto unbox = [](TypeRef t) -> TypeRef {
        if (is_box(t))
            return TypeRef(t).type_args()[0];
        return t;
    };
    TypeRef ptl = unbox(slot_lt), alt = unbox(val_lt);
    if (!(ptl && dyn_pointee_of(ptl))) return val;
    if (alt && dyn_pointee_of(alt)) return val;  // already dyn
    TypeRef vt_type = val_lt;
    if (TypeRef(vt_type).kind() == K::Ref || TypeRef(vt_type).kind() == K::MutRef)
        vt_type = TypeRef(vt_type).pointee();
    if (is_box(vt_type))
        vt_type = TypeRef(vt_type).type_args()[0];
    if (!vt_type) return val;
    if (val.getType() != ptr_type() &&
        TypeRef(val_lt).kind() != K::Ref &&
        TypeRef(val_lt).kind() != K::MutRef &&
        !is_box(val_lt))
        val = spill_to_alloca(val);
    std::string vt_name =
        (TypeRef(vt_type).kind() == K::Struct ||
         TypeRef(vt_type).kind() == K::ZonedStruct)
            ? concrete_struct_name(vt_type)
            : type_str(vt_type);
    // Uniform fat model: a `Box<dyn>` slot is now an INLINE 16-byte {data,vtable}
    // fat pair (like `&dyn`), where `data` = the box's heap concrete pointer
    // (`val` IS that pointer — Box<concrete> = {ptr}). No malloc(16) handle: the
    // pair is a stack alloca the consumer copies (Vec slot / return). Drop frees
    // `data` via vtable[0].
    // ADR 0030 C-EXP: sema coerces an aggregate element to its slot where the
    // aggregate is built (the expectation reaches the element); a thin value
    // arriving at a `dyn` slot here is an unsize sema did not record.
    bug_printf("an aggregate slot of type `%s` received a `%s` value without its unsize — "
               "sema owes the coercion at the element (ADR 0030 C-EXP)",
               type_str(slot_lt).c_str(), type_str(val_lt).c_str());
    const TypeRef pto = dyn_pointee_of(ptl);
    auto fat = coerce_to_dyn(val, std::string(pto.trait_name()), vt_name, vt_type, pto.pkg_name(),
                             pto.type_args(), sl);
    return fat ? fat : val;
}

// ---------------------------------------------------------------------------
// Indirect call through &tagged<TS> Trait dispatch.
//
// Dispatch sequence:
//   1. Evaluate receiver — *const u8 pointing to the tagged object.
//   2. Call read_type_code(obj_ptr) → i64 type_code.
//   3a. If type_code < 223 (tier-1): GEP into @__logos_tag_dispatch_*[type_code].
//   3b. If type_code >= 223 (tier-2): call @__logos_tier2_*_lookup(type_code).
//   4. Load/receive fn_ptr.
//   5. Indirect call through fn_ptr with (obj_ptr, user_args…).
// ---------------------------------------------------------------------------

mlir::Value MLIRGenImpl::gen_tagged_dispatch(lir_view::EMethodCallView v,
                                              TypeRef ret_logos_type) {
    constexpr int kTier1Size = 256;
    auto ptr_t = ptr_type();

    auto recv_ref = v.receiver();
    if (!recv_ref) return nullptr;

    // 1. Evaluate the receiver.
    mlir::Value obj_ptr = nullptr;
    if (bool(var_name_of_(recv_ref))) {
        std::string name((*var_name_of_(recv_ref)));
        auto it = scope_.find(name);
        if (it != scope_.end()) {
            if (let_vars_.count(name))
                obj_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_t, it->second);
            else
                obj_ptr = it->second;
        }
    }
    if (!obj_ptr) obj_ptr = gen_expr(recv_ref);
    if (!obj_ptr) return nullptr;

    // 2. <TagSystem>::read_tag(nullptr_self, obj_ptr) → i64.
    // Each TagSystem knows how to extract the type_code from memory for its
    // encoding (legacy 2-byte tag vs. vlen datatag vs. TOM inline header).
    // TagSystems are unit structs with no state, so self can be a null pointer.
    auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto rtc_base = std::string(v.tag_system()) + "__read_tag";
    std::string rtc_sym = rtc_base;
    auto rtc_fn = parent_mod.lookupSymbol<mlir::func::FuncOp>(rtc_sym);
    if (!rtc_fn && prog_) {
        // Method names may be bare (`Base__read_tag[__f__sig]`) or pkg-qualified
        // (`pkg.Base__read_tag[__f__sig]`). Concrete trait impls land in
        // prog_->functions (not sd.methods), so scan both.
        auto try_match = [&](const std::string& nm) { return mname::is_tag_read_fn(nm, v.tag_system()); };
        for (auto& sd : prog_->structs) {
            if (sd.name() != v.tag_system()) continue;
            for (auto& mp : sd.methods()) {
                if (!mp) continue;
                if (try_match(std::string(mp.name()))) {
                    rtc_sym = link_name(mp);  // module-qualified emitted name
                    rtc_fn = parent_mod.lookupSymbol<mlir::func::FuncOp>(rtc_sym);
                    if (rtc_fn) break;
                }
            }
            if (rtc_fn) break;
        }
        if (!rtc_fn) {
            for (auto& fn : prog_->functions) {
                if (!fn) continue;
                if (try_match(std::string(fn.name()))) {
                    rtc_sym = link_name(fn);  // module-qualified emitted name
                    rtc_fn = parent_mod.lookupSymbol<mlir::func::FuncOp>(rtc_sym);
                    if (rtc_fn) break;
                }
            }
        }
    }
    if (!rtc_fn) {
        std::fprintf(stderr, "gen_tagged_dispatch: '%s' not found\n", rtc_sym.c_str());
        return nullptr;
    }
    auto null_self = builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_t);
    mlir::Value type_code_val = builder_.create<mlir::func::CallOp>(
        loc_, rtc_fn, mlir::ValueRange{null_self, obj_ptr}).getResult(0);

    // Identify available tables.
    // Must use the same "__" separator as emit_tag_dispatch_tables.
    auto base_key    = std::string(v.tag_system()) + "__" + std::string(v.tag_trait()) + "__" + std::string(v.method());
    auto table_sym   = "__logos_tag_dispatch__" + base_key;
    auto t2_lkp_sym  = "__logos_tier2__" + base_key + "_lookup";
    bool has_tier1   = (parent_mod.lookupSymbol<mlir::LLVM::GlobalOp>(table_sym) != nullptr);
    bool has_tier2   = (parent_mod.lookupSymbol<mlir::func::FuncOp>(t2_lkp_sym)  != nullptr);

    if (!has_tier1 && !has_tier2) {
        std::fprintf(stderr, "gen_tagged_dispatch: no dispatch table for '%s'\n",
                     table_sym.c_str());
        return nullptr;
    }

    // 3. Resolve fn_ptr (tier-1 or tier-2 path).
    mlir::Value fn_ptr;

    if (!has_tier2) {
        // ── Tier-1 only: direct array lookup ──────────────────────────────
        auto arr_type = mlir::LLVM::LLVMArrayType::get(ptr_t, kTier1Size);
        auto table_addr = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_t, table_sym);
        llvm::SmallVector<mlir::LLVM::GEPArg> gi;
        gi.push_back(int32_t(0));
        gi.push_back(type_code_val);
        auto slot_ptr = builder_.create<mlir::LLVM::GEPOp>(
            loc_, ptr_t, arr_type, table_addr, gi);
        fn_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_t, slot_ptr);
    } else {
        // ── Conditional: tier-1 if type_code < 223, else tier-2 lookup ───
        auto fn_ptr_alloca = create_entry_alloca(ptr_t);

        auto boundary = builder_.create<mlir::arith::ConstantIntOp>(
            loc_, static_cast<int64_t>(kTier1Size), 64);
        auto is_tier1 = builder_.create<mlir::arith::CmpIOp>(
            loc_, mlir::arith::CmpIPredicate::ult, type_code_val, boundary);

        auto* region      = builder_.getBlock()->getParent();
        auto* tier1_block = new mlir::Block();
        auto* tier2_block = new mlir::Block();
        auto* merge_block = new mlir::Block();
        region->push_back(tier1_block);
        region->push_back(tier2_block);
        region->push_back(merge_block);

        builder_.create<mlir::cf::CondBranchOp>(loc_, is_tier1, tier1_block, tier2_block);

        // tier1_block
        builder_.setInsertionPointToStart(tier1_block);
        if (has_tier1) {
            auto arr_type = mlir::LLVM::LLVMArrayType::get(ptr_t, kTier1Size);
            auto table_addr = builder_.create<mlir::LLVM::AddressOfOp>(
                loc_, ptr_t, table_sym);
            llvm::SmallVector<mlir::LLVM::GEPArg> gi;
            gi.push_back(int32_t(0));
            gi.push_back(type_code_val);
            auto slot_ptr = builder_.create<mlir::LLVM::GEPOp>(
                loc_, ptr_t, arr_type, table_addr, gi);
            auto t1_fn = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_t, slot_ptr);
            builder_.create<mlir::LLVM::StoreOp>(loc_, t1_fn, fn_ptr_alloca);
        } else {
            builder_.create<mlir::LLVM::StoreOp>(
                loc_, builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_t), fn_ptr_alloca);
        }
        builder_.create<mlir::cf::BranchOp>(loc_, merge_block);

        // tier2_block
        builder_.setInsertionPointToStart(tier2_block);
        {
            auto lkp_fn = parent_mod.lookupSymbol<mlir::func::FuncOp>(t2_lkp_sym);
            if (!lkp_fn) {
                // Lookup function missing — store null and fall through.
                builder_.create<mlir::LLVM::StoreOp>(
                    loc_, builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_t), fn_ptr_alloca);
            } else {
                auto t2_fn = builder_.create<mlir::func::CallOp>(
                    loc_, lkp_fn, mlir::ValueRange{type_code_val}).getResult(0);
                builder_.create<mlir::LLVM::StoreOp>(loc_, t2_fn, fn_ptr_alloca);
            }
        }
        builder_.create<mlir::cf::BranchOp>(loc_, merge_block);

        // merge_block
        builder_.setInsertionPointToStart(merge_block);
        fn_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_t, fn_ptr_alloca);
    }

    // 4. Call args: obj_ptr (self as *const u8) + user args, typed by the one
    //    signature ABI (an aggregate return comes back BY VALUE, as the
    //    implementing FuncOp returns it — it was typed `-> ptr` here).
    std::vector<lir_view::ExprRef> arg_refs;
    v.each_arg([&](lir_view::ExprRef ar){ arg_refs.push_back(ar); });
    FnSig sig = sig_from_args(arg_refs, ret_logos_type, /*leading_ptrs=*/1);
    llvm::SmallVector<mlir::Value> args;
    args.push_back(obj_ptr);
    if (!lower_call_args(arg_refs, sig, args)) return nullptr;
    return emit_indirect_call(fn_ptr, sig, args);
}

// ---------------------------------------------------------------------------
// Indirect call through &dyn Trait vtable.
// ---------------------------------------------------------------------------

// Normalise a `&dyn Trait` expression to a POINTER to its 16-byte
// {data,vtable} storage. Shared by vtable dispatch (gen_dyn_dispatch) and the
// reconstruction intrinsics (`__dyn_data__`). See the value-fat-pair model in
// coerce_to_dyn.
mlir::Value MLIRGenImpl::dyn_storage_ptr(lir_view::ExprRef recv_ref) {
    if (!recv_ref) return nullptr;
    // Unwrap the implicit-reborrow wrap (inserted by sema's
    // try_implicit_reborrow_mut). The wrap exists for borrow_check; here we
    // need the underlying VarRef so the var_dyn_trait_ / fat-pair-load logic
    // below fires correctly — without the unwrap, the wrap appears as a
    // non-VarRef, the loader treats it as a by-value fat pair, and the
    // field-0/field-1 GEPs misread → segfault.
    if (lir_view::ExprRef inner_var; lir_view::is_reborrow_shape(recv_ref, &inner_var)) {
        recv_ref = inner_var;
        if (!recv_ref) return nullptr;
    }
    TypeRef recv_ty = recv_ref.type(pool_impl());

    // Check if receiver is a variable we know is dyn
    mlir::Value recv_alloca = nullptr;
    bool recv_var_holds_value = false;  // scope_[name] is the value, not an alloca
    if (bool(var_name_of_(recv_ref))) {
        std::string name((*var_name_of_(recv_ref)));
        auto it = scope_.find(name);
        if (it != scope_.end()) {
            recv_alloca = it->second;
            // A dyn-binding (`let rd: &dyn = …`, a &dyn param) stores the fat-
            // pointer VALUE directly in scope_ (a pointer to the 16-byte storage),
            // not an alloca holding it — mirrors var_tuple_/closure/slice lets.
            // So no extra load is needed to reach the storage.
            recv_var_holds_value =
                var_dyn_trait_.count(name) || var_tuple_.count(name) ||
                ref_param_names_.count(name);  // slice-for `&T` ref binding / &dyn param
        }
    }
    // A name scope_ holds (a local's slot); a const's or a static's name is gen_expr's value.
    const bool recv_from_varref = bool(recv_alloca);
    if (!recv_alloca) {
        recv_alloca = gen_expr(recv_ref);
    }
    if (!recv_alloca) return nullptr;

    auto dyn_struct = dyn_llvm_type();

    // G168-A: a `&(dyn Trait)` receiver (`Ref<TraitObject>`) — when it is an
    // ALLOCA-backed VARIABLE, scope_ holds the alloca (ADDRESS of the slot
    // holding the fat-pointer value), so load once to reach the value (a pointer
    // to the 16-byte storage). When scope_ holds the VALUE directly (a dyn-let /
    // &dyn param — recv_var_holds_value), or the receiver is a direct value (a
    // method-call result like `v.borrow(i)`, an `&*box` auto-deref), gen_expr/
    // scope_ already yielded the fat-pointer value — loading it would read `data`
    // as the storage address (the Box<dyn>-via-borrow dispatch crash). Load only
    // the address-bearing form.
    if (recv_ty && recv_from_varref && !recv_var_holds_value) {
        TypeRef rlt(recv_ty);
        if ((rlt.kind() == LogosType::Kind::Ref ||
             rlt.kind() == LogosType::Kind::MutRef) && rlt.pointee() && dyn_pointee_of(rlt.pointee()))
            recv_alloca = builder_.create<mlir::LLVM::LoadOp>(
                loc_, ptr_type(), recv_alloca);
    }

    // Value-fat-pair model: normalise the receiver to a POINTER to the 16-byte
    // {data,vtable} storage (so the field-0/field-1 GEPs work).
    //  - A struct-VALUE receiver (e.g. read of an inline `&dyn` struct field, or
    //    a returned-by-value fat pair) must be spilled to an alloca.
    //  - A `&dyn`/`dyn` (TraitObject) value is ALREADY a pointer to the 16-byte
    //    storage (mirrors a slice value) — use as-is.
    //  - A `&(&dyn)` (Ref<TraitObject>) is a pointer to a slot holding the fat
    //    pointer value; in the value model that slot IS the 16-byte storage, so
    //    it is likewise already the pointer we want — use as-is.
    // A `Box<dyn Tr>` value (the struct around the pair, same bytes) likewise.
    if (recv_alloca.getType() == dyn_struct || mlir::isa<mlir::LLVM::LLVMStructType>(recv_alloca.getType()))
        recv_alloca = spill_to_alloca(recv_alloca);
    return recv_alloca;
}

mlir::Value MLIRGenImpl::gen_dyn_dispatch(lir_view::EMethodCallView v,
                                           TypeRef ret_logos_type) {
    // The receiver is a &dyn Trait — a pointer to {data_ptr, vtable_ptr}.
    auto recv_ref = v.receiver();
    if (!recv_ref) return nullptr;
    mlir::Value recv_alloca = dyn_storage_ptr(recv_ref);
    if (!recv_alloca) return nullptr;

    auto dyn_struct = dyn_llvm_type();

    // Load data_ptr (field 0)
    llvm::SmallVector<mlir::LLVM::GEPArg> idx0{int32_t(0), int32_t(0)};
    auto dp = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), dyn_struct, recv_alloca, idx0);
    auto data_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), dp);

    // Load vtable_ptr (field 1)
    llvm::SmallVector<mlir::LLVM::GEPArg> idx1{int32_t(0), int32_t(1)};
    auto vp = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), dyn_struct, recv_alloca, idx1);
    auto vtable_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), vp);

    // GEP into vtable array to get fn_ptr at vtable_index. Slots 0/1/2 are the
    // drop_in_place glue + size_of_T + align_of_T (Rust-faithful layout:
    // [drop, size, align, method0, method1, …]), so the trait method's
    // declared position shifts by +3.
    llvm::SmallVector<mlir::LLVM::GEPArg> slot_idx{int32_t(v.vtable_index() + 3)};
    auto slot_ptr = builder_.create<mlir::LLVM::GEPOp>(
        loc_, ptr_type(), ptr_type(), vtable_ptr, slot_idx);
    auto fn_ptr = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), slot_ptr);

    // Build args: data_ptr (self) + user args, typed by the ONE signature ABI
    // over the arguments' Logos types (sema has already coerced each argument
    // to its declared parameter type; a dyn-safe method's params cannot name
    // Self).
    std::vector<lir_view::ExprRef> arg_refs;
    v.each_arg([&](lir_view::ExprRef ar){ arg_refs.push_back(ar); });
    FnSig sig = sig_from_args(arg_refs, ret_logos_type, /*leading_ptrs=*/1);
    llvm::SmallVector<mlir::Value> args;
    args.push_back(data_ptr);
    // ADR 0057 D4 (DispatchFromDyn): a slot whose receiver is a handle by value (`self: Rc<Self>`)
    // takes `R[S]`, the receiver's value with the metadata dropped, i.e. the data pointer, in R's
    // own parameter ABI (an aggregate: by pointer to its bytes).
    TypeRef rt = recv_ref.type(pool_impl());
    if (rt && (rt.kind() == LogosType::Kind::Ref || rt.kind() == LogosType::Kind::MutRef) && rt.pointee())
        rt = TypeRef(rt.pointee());
    if (TypeRef o = dyn_object_in(rt)) {
        std::string tid(o.trait_name());
        if (!o.pkg_name().empty()) tid = std::string(o.pkg_name()) + "::" + tid;
        auto sit = trait_slot_recv_.find(tid);
        if (sit != trait_slot_recv_.end() && size_t(v.vtable_index()) < sit->second.size() &&
            sit->second[v.vtable_index()] == "v") {
            if (!mlir::isa<mlir::LLVM::LLVMPointerType>(param_abi_type(rt)))
                return bug_null("dyn call of `{}`: the receiver `{}` is not passed by pointer", v.method(), type_str(rt));
            auto slot = create_entry_alloca(ptr_type());
            builder_.create<mlir::LLVM::StoreOp>(loc_, data_ptr, slot);
            args[0] = slot;
        }
    }
    if (!lower_call_args(arg_refs, sig, args)) return nullptr;
    return emit_indirect_call(fn_ptr, sig, args);
}

// ---------------------------------------------------------------------------
// Closure generation
// ---------------------------------------------------------------------------

// A value of a capture-free closure's type, cast to a fn pointer (ADR 0053
// D7): the address of a thunk with the fn-pointer signature that calls the
// type's body with a dangling `self` (its struct has no field to read).
mlir::Value MLIRGenImpl::closure_fnptr_thunk_(TypeRef closure_t) {
    DebugScopeSuspend _dbg(this);  // -g: the thunk is its own function, not the caller's scope
    if (!TypeRef(closure_t).closure_captures().empty())
        return bug_null("closure-to-fn-pointer cast of `{}`: it captures", type_str(closure_t));
    const std::string thunk = "__closure$" + type_symbol_code(closure_t) + "$fnptr";
    auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    if (!parent_mod.lookupSymbol(thunk)) {
        auto params = TypeRef(closure_t).closure_params();
        TypeRef ret = TypeRef(closure_t).closure_ret();
        FnSig outer = fn_sig(params, ret, /*leading_ptrs=*/0);
        FnSig inner = fn_sig(params, ret, /*leading_ptrs=*/1);
        if (inner.args.size() != outer.args.size() + 1)
            return bug_null("closure-to-fn-pointer cast: thunk and closure signatures disagree");
        mlir::OpBuilder::InsertionGuard guard(builder_);
        builder_.setInsertionPointToEnd(parent_mod.getBody());
        auto fn = builder_.create<mlir::LLVM::LLVMFuncOp>(loc_, thunk, llvm_fn_type(outer));
        fn.setLinkage(mlir::LLVM::Linkage::Private);
        auto* entry = fn.addEntryBlock(builder_);
        builder_.setInsertionPointToStart(entry);
        llvm::SmallVector<mlir::Value> args;
        args.push_back(builder_.create<mlir::LLVM::ZeroOp>(loc_, ptr_type()));
        for (auto a : entry->getArguments()) args.push_back(a);
        auto r = call_closure_body_(closure_t, inner, args);
        builder_.create<mlir::LLVM::ReturnOp>(loc_, r ? mlir::ValueRange{r} : mlir::ValueRange{});
    }
    return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), thunk);
}

// ADR 0052 C3a: an Fn-family vtable slot of a closure, fn item or fn pointer,
// or of a `dyn Fn*` handle (`&F`, `&mut F`, `Box<F>` forward to F, as std's
// impls). `method(data, args..)` calls the value `data` points at: a closure
// as its type's body `(data, args..)` (ADR 0053 D8: `data` is the struct), then
// for `call_once` of an Fn / FnMut closure drops it (an FnOnce body drops what
// it did not move out); a fn pointer as `fp(args..)`, a fn item (zero bytes) as
// its item; a handle's object through its own slot. One shim per signature and
// kind (per closure type, per item for a fn item).
std::string MLIRGenImpl::fn_trait_shim_(TypeRef self_t, std::string_view method) {
    DebugScopeSuspend _dbg(this);
    using CM = lir_schema::expr::CallMode;
    if (TypeRef inner = fn_forward_target(self_t)) {
        // `&F`, `&mut F`, `Box<F>` (std's forwarding impls): F's own shim at the pointer the
        // handle holds (a Box's `ptr`, its first field). `&F` calls `F::call`, `&mut F`
        // `F::call_mut`, a Box the same method; `call_once` consumes the Box: F's `call_once`
        // took the value, then the block is freed.
        const bool boxed = is_box(self_t);
        const std::string_view im = boxed ? method : TypeRef(self_t).kind() == LogosType::Kind::Ref ? "call" : "call_mut";
        auto [it, fresh] = fn_shims_.try_emplace("w" + type_symbol_code(self_t) + std::string(method),
                                                 "__logos_fnshim$" + std::to_string(fn_shims_.size()));
        if (!fresh) return it->second;
        const std::string inner_sym = fn_trait_shim_(inner, im);
        TypeRef leaf = inner;
        while (TypeRef n = fn_forward_target(leaf)) leaf = n;
        const HandleKind lh = TypeRef(leaf).handle_kind();
        const bool lobj = lh.fn != TypeRef::FnFamily::Unstated;
        FnSig sig = fn_sig(lobj ? TypeRef(lh.object).type_args() : TypeRef(leaf).closure_params(),
                           lobj ? object_binding(lh.object, "Output") : TypeRef(leaf).closure_ret(), 1);
        auto mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
        mlir::OpBuilder::InsertionGuard guard(builder_);
        builder_.setInsertionPointToEnd(mod.getBody());
        auto fn = builder_.create<mlir::LLVM::LLVMFuncOp>(loc_, it->second, llvm_fn_type(sig));
        fn.setLinkage(mlir::LLVM::Linkage::Private);
        builder_.setInsertionPointToStart(fn.addEntryBlock(builder_));
        const bool saved_in_llvm = in_llvm_func_;
        in_llvm_func_ = true;
        mlir::Value p = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), fn.getArgument(0));
        llvm::SmallVector<mlir::Value> args{p};
        for (size_t i = 1; i < fn.getNumArguments(); ++i) args.push_back(fn.getArgument(i));
        mlir::Value callee = builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), inner_sym);
        mlir::Value r = emit_indirect_call(callee, sig, args);
        if (boxed && method == "call_once") free_box_block_(p, inner);
        builder_.create<mlir::LLVM::ReturnOp>(loc_, r ? mlir::ValueRange{r} : mlir::ValueRange{});
        in_llvm_func_ = saved_in_llvm;
        return it->second;
    }
    const HandleKind h = TypeRef(self_t).handle_kind();
    const bool object = h.fn != TypeRef::FnFamily::Unstated;
    const bool closure = TypeRef(self_t).kind() == LogosType::Kind::Closure;
    const CM mode = method == "call_once" ? CM::Once : method == "call_mut" ? CM::Mut : CM::Shared;
    auto params = object ? TypeRef(h.object).type_args() : TypeRef(self_t).closure_params();
    TypeRef ret = object ? object_binding(h.object, "Output") : TypeRef(self_t).closure_ret();
    const bool item = TypeRef(self_t).kind() == LogosType::Kind::FnItem;   // zero bytes at `data`
    std::string key = object ? type_str(self_t) + std::string(method)
                    : closure ? std::string(mode == CM::Once ? "o" : "c") + type_symbol_code(self_t)
                    : item ? "i" + std::string(TypeRef(self_t).struct_name()) : "f";
    for (auto p : params) key += type_str(p) + ",";
    key += "->" + type_str(ret);
    auto [it, fresh] = fn_shims_.try_emplace(key, "__logos_fnshim$" + std::to_string(fn_shims_.size()));
    if (!fresh) return it->second;
    FnSig outer = fn_sig(params, ret, 1), inner = fn_sig(params, ret, closure || object ? 1 : 0);
    auto mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    mlir::OpBuilder::InsertionGuard guard(builder_);
    builder_.setInsertionPointToEnd(mod.getBody());
    auto fn = builder_.create<mlir::LLVM::LLVMFuncOp>(loc_, it->second, llvm_fn_type(outer));
    fn.setLinkage(mlir::LLVM::Linkage::Private);
    builder_.setInsertionPointToStart(fn.addEntryBlock(builder_));
    const bool saved_in_llvm = in_llvm_func_;
    in_llvm_func_ = true;
    mlir::Value data = fn.getArgument(0), callee, r;
    llvm::SmallVector<mlir::Value> args;
    if (closure) {
        args.push_back(data);
    } else if (object) {
        args.push_back(data);   // replaced by the object's data half
    } else {
        callee = item ? fn_item_addr_(std::string(TypeRef(self_t).struct_name()))
                      : builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), data).getResult();
    }
    for (size_t i = 1; i < fn.getNumArguments(); ++i) args.push_back(fn.getArgument(i));
    r = object ? call_fn_object_(data, self_t, mode, inner, args)
      : closure ? call_closure_body_(self_t, inner, args) : emit_indirect_call(callee, inner, args);
    if (closure && mode == CM::Once && TypeRef(self_t).closure_fn_family() != TypeRef::FnFamily::FnOnce)
        gen_drop_value(data, self_t);
    builder_.create<mlir::LLVM::ReturnOp>(loc_, r ? mlir::ValueRange{r} : mlir::ValueRange{});
    in_llvm_func_ = saved_in_llvm;
    return it->second;
}

// ADR 0052 D5: the call of a `dyn Fn*` object through its vtable slot, `pair`
// pointing at its {data, vtable}; `args[0]` is replaced by the data half (Rust's
// overloaded call): `call` through `&dyn`, `call_mut` through `&mut dyn`, the
// mode through an owning Box, whose `call_once` consumes it — the block is
// freed after the call (`<Box<F> as FnOnce>::call_once`).
mlir::Value MLIRGenImpl::call_fn_object_(mlir::Value pair, TypeRef obj_t, lir_schema::expr::CallMode mode,
                                         const FnSig& sig, llvm::SmallVector<mlir::Value>& args) {
    using CM = lir_schema::expr::CallMode;
    const HandleKind h = TypeRef(obj_t).handle_kind();
    if (mode == CM::Unknown)
        mode = h.fn == TypeRef::FnFamily::FnOnce ? CM::Once : h.fn == TypeRef::FnFamily::FnMut ? CM::Mut : CM::Shared;
    if (h.form == HandleKind::Form::Ref) mode = CM::Shared;
    else if (h.form == HandleKind::Form::RefMut && mode == CM::Once) mode = CM::Mut;
    const char* method = mode == CM::Once ? "call_once" : mode == CM::Mut ? "call_mut" : "call";
    std::string trait_id(TypeRef(h.object).trait_name());
    if (!TypeRef(h.object).pkg_name().empty()) trait_id = std::string(TypeRef(h.object).pkg_name()) + "::" + trait_id;
    const auto& names = trait_method_names_[trait_id];
    auto slot = std::find(names.begin(), names.end(), method);
    if (slot == names.end())
        return bug_null("call of a `{}` object: its trait has no `{}` slot", type_str(obj_t), method);
    auto dyn_struct = dyn_llvm_type();
    llvm::SmallVector<mlir::LLVM::GEPArg> i0{int32_t(0), int32_t(0)}, i1{int32_t(0), int32_t(1)};
    mlir::Value data = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
                           builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), dyn_struct, pair, i0));
    mlir::Value vtable = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
                             builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), dyn_struct, pair, i1));
    llvm::SmallVector<mlir::LLVM::GEPArg> si{int32_t(slot - names.begin() + 3)};
    auto fp = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(),
                  builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), ptr_type(), vtable, si));
    args[0] = data;
    auto result = emit_indirect_call(fp, sig, args);
    if (mode == CM::Once && h.owning()) free_box_block_(data, {}, vtable);
    return result;
}

mlir::Value MLIRGenImpl::gen_fn_object_call_(lir_view::EClosureCallView v, TypeRef type) {
    mlir::Value pair = dyn_storage_ptr(v.callee());
    if (!pair) return nullptr;
    std::vector<lir_view::ExprRef> arg_refs;
    v.each_arg([&](lir_view::ExprRef ar) { arg_refs.push_back(ar); });
    FnSig sig = sig_from_args(arg_refs, type, /*leading_ptrs=*/1);
    llvm::SmallVector<mlir::Value> args{pair};
    if (!lower_call_args(arg_refs, sig, args)) return nullptr;
    auto result = call_fn_object_(pair, v.callee().type(pool_impl()), v.call_mode(), sig, args);
    if (result && mlir::isa<mlir::LLVM::LLVMStructType>(result.getType()))
        return spill_to_alloca(result);
    return result;
}

mlir::Value MLIRGenImpl::gen_closure(lir_view::EClosureBoxView v, TypeRef closure_t) {
    DebugScopeSuspend _dbg(this);  // -g: closure body is its own function, not the caller's scope
    auto parent_mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto save_pt = builder_.saveInsertionPoint();

    // ADR 0029 S3.1: the literal's body is a function of the program; its
    // parameters, return type and body are read from it.
    const lir_view::FunctionView cfn = closure_body_fn_(v);
    std::vector<std::pair<std::string, TypeRef>> params;
    std::vector<uint32_t> param_slots;
    for (auto p : cfn.params()) {
        if (p.is_env()) continue;
        params.emplace_back(std::string(p.name()), p.type(pool_impl()));
        param_slots.push_back(p.slot());
    }
    std::vector<std::string> captures;
    std::vector<TypeRef> capture_types;
    v.each_capture(pool_impl(), [&](std::string_view name, TypeRef t) {
        captures.emplace_back(name);
        capture_types.push_back(t);
    });
    // RFC-2229 phase-2: per-capture narrow FIELD type (null = whole-root).
    std::vector<TypeRef> capture_field_ts;
    capture_field_ts.reserve(captures.size());
    for (uint64_t i = 0; i < captures.size(); ++i)
        capture_field_ts.push_back(v.capture_field_type(pool_impl(), i));
    // ADR 0053 R6b: a narrow capture IS its place (`a.v.n`): its type is the place's.
    for (uint64_t i = 0; i < captures.size(); ++i)
        if (capture_field_ts[i]) capture_types[i] = capture_field_ts[i];
    TypeRef ret_t        = cfn.ret_type(pool_impl());
    std::string closure_id(v.closure_id());
    bool        as_fn_ptr_flag = v.as_fn_ptr();

    auto body_blk = cfn.body();

    // ONE signature for the definition, built by the same ABI every call site
    // reads (fn_sig); param i binds argument sig.arg_of_param[i].
    std::vector<TypeRef> param_types;
    for (auto& pr : params) param_types.push_back(pr.second);
    auto bind_closure_params = [&](mlir::Block* entry, const FnSig& sig) {
        for (size_t i = 0; i < params.size(); ++i) {
            int ai = sig.arg_of_param[i];
            if (ai < 0) { bind_zero_width_param_(params[i].first, params[i].second, param_slots[i]); continue; }
            bind_param(params[i].first, params[i].second, entry->getArgument((unsigned)ai),
                       param_slots[i]);
        }
    };

    // Non-capturing closure coerced to fn ptr: emit as plain function (no env_ptr).
    if (as_fn_ptr_flag) {
        // One literal, one function: a const's literal is lowered at each read.
        if (parent_mod.lookupSymbol(closure_id))
            return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), closure_id);
        FnSig sig = fn_sig(param_types, ret_t, /*leading_ptrs=*/0);
        builder_.setInsertionPointToEnd(parent_mod.getBody());
        auto fn = builder_.create<mlir::LLVM::LLVMFuncOp>(loc_, closure_id, llvm_fn_type(sig));
        fn.setLinkage(mlir::LLVM::Linkage::Private);
        auto* entry = fn.addEntryBlock(builder_);
        builder_.setInsertionPointToStart(entry);
        auto saved_vars        = snapshot_var_scope();
        auto saved_ret         = cur_ret_type_;
        auto saved_loop_stack  = loop_stack_;
        auto saved_entry_block = cur_entry_block_;
        cur_entry_block_ = entry;
        clear_var_shapes();
        loop_stack_.clear();
        cur_ret_type_ = sig.ret;
        bind_closure_params(entry, sig);
        bool saved_in_llvm = in_llvm_func_;
        in_llvm_func_ = true;
        {
            // The body is ITS function's: a `return` in it reads the closure's own
            // return type and name, not the enclosing function's (S3.1).
            ClosureFnCtx _cctx(*this, cfn);
            ClosureDebugScope _cdbg(*this, fn, closure_t, cfn, entry, sig.arg_of_param, params);
            if (body_blk) gen_block(body_blk);
        }
        if (!is_terminated(builder_.getBlock()))
            builder_.create<mlir::LLVM::ReturnOp>(loc_, mlir::ValueRange{});
        in_llvm_func_ = saved_in_llvm;
        restore_var_scope(saved_vars);
        cur_ret_type_       = saved_ret;
        loop_stack_         = saved_loop_stack;
        cur_entry_block_    = saved_entry_block;
        builder_.restoreInsertionPoint(save_pt);
        // Return the function address (this IS the fn ptr value)
        return builder_.create<mlir::LLVM::AddressOfOp>(loc_, ptr_type(), closure_id);
    }

    // ADR 0053 D1 — THE CLOSURE IS THE STRUCT OF ITS CAPTURES: field i is
    // capture i as its type states it (CAPTURE_FIELD_REPRS: the value, a `&`, a
    // `&mut`; a narrow capture's field). The body takes the struct by pointer
    // (`self`) and binds each capture at its field.
    //   * an aggregate (struct, array, tuple, data-carrying enum, trait object,
    //     closure) held by reference: the field is the binding's address and the
    //     body binds the name to it (pointer_repr);
    //   * an aggregate held by value: the field IS the value, inline
    //     (own_inline; a narrow capture holds its field);
    //   * a reference / raw pointer held by value: the field is the pointer,
    //     and the body binds it as a parameter of its type (ref_bits);
    //   * a slice handle held by value: its 16-byte pair (fat);
    //   * a scalar held by reference: the field is the binding's address
    //     (mut_ref); held by value: the body works on the field itself.
    using K_ = LogosType::Kind;
    auto agg_kind = [&](TypeRef t) -> int {   // 0 none, 1 struct, 2 array, 3 tuple/closure, 4 enum, 5 dyn
        if (!t) return 0;
        if (dyn_pointee_of(t)) return 5;   // `&dyn Tr`, `*const dyn Tr`: the pair
        switch (TypeRef(t).kind()) {
            case K_::Struct: case K_::ZonedStruct: return 1;
            case K_::Array:  return 2;
            case K_::Tuple: case K_::Closure: return 3;
            case K_::Enum:   return resolve_tagged_enum(std::string(TypeRef(t).enum_name()), t) ? 4 : 0;
            default: return 0;
        }
    };
    if (!closure_t || TypeRef(closure_t).kind() != K_::Closure)
        return bug_null("closure literal `{}` without a closure type", closure_id);
    auto self_struct = mlir::dyn_cast_or_null<mlir::LLVM::LLVMStructType>(tuple_llvm_type(closure_t));
    if (!self_struct || self_struct.getBody().size() != captures.size())
        return bug_null("closure literal `{}`: its type holds {} fields, the literal {} captures", closure_id,
                        self_struct ? self_struct.getBody().size() : 0, captures.size());
    auto field_ty = [&](size_t i) { return self_struct.getBody()[i]; };
    std::vector<int>  capture_agg(captures.size(), 0);
    std::vector<bool> capture_is_pointer_repr(captures.size(), false);
    std::vector<bool> capture_is_mut_ref(captures.size(), false);
    std::vector<bool> capture_own_inline(captures.size(), false);
    std::vector<bool> capture_ref_bits(captures.size(), false);
    std::vector<bool> capture_fat(captures.size(), false);
    for (size_t i = 0; i < captures.size(); ++i) {
        const TypeRef ct = capture_types[i];
        const K_ ck = ct ? TypeRef(ct).kind() : K_::Void;
        const uint8_t repr = v.capture_field_repr(i);
        const int ak = agg_kind(ct);
        capture_agg[i] = ak;
        if (repr == 255)
            return bug_null("closure `{}` capture `{}` has no field record", closure_id, captures[i]);
        if (ak) {
            capture_is_pointer_repr[i] = repr != 0;
            capture_own_inline[i] = repr == 0;
            continue;
        }
        if (repr != 0) { capture_is_mut_ref[i] = true; continue; }
        // A fat pair first: a pointer to a custom DST is a `Ref` / `Ptr` too (ADR 0055 D1).
        if (fat_pair_value_(ct)) { capture_fat[i] = true; continue; }
        if (ck == K_::Ref || ck == K_::MutRef || ck == K_::Ptr) { capture_ref_bits[i] = true; continue; }
    }

    // ONE body per closure TYPE (ADR 0053 D3): weak_odr, so every object that
    // lowers the literal may emit it and a caller elsewhere links to it. Under an
    // available_externally parent it is available_externally too: the archive that
    // defines the parent defines it.
    bool parent_ae = false;
    mlir::Operation* parent = builder_.getBlock()->getParentOp();
    while (parent && !llvm::isa<mlir::func::FuncOp, mlir::LLVM::LLVMFuncOp>(parent)) parent = parent->getParentOp();
    if (auto lf = llvm::dyn_cast_or_null<mlir::LLVM::LLVMFuncOp>(parent))
        parent_ae = lf.getLinkage() == mlir::LLVM::Linkage::AvailableExternally;
    else if (auto a = parent ? parent->getAttrOfType<mlir::LLVM::LinkageAttr>("llvm.linkage") : nullptr)
        parent_ae = a.getLinkage() == mlir::LLVM::Linkage::AvailableExternally;
    FnSig sig = fn_sig(param_types, ret_t, /*leading_ptrs=*/1);
    auto fn = closure_body_decl_(closure_t, sig);
    if (!fn) return nullptr;
    if (fn.isExternal()) {
        fn.setLinkage(parent_ae ? mlir::LLVM::Linkage::AvailableExternally : mlir::LLVM::Linkage::WeakODR);
        auto* entry = fn.addEntryBlock(builder_);
        builder_.setInsertionPointToStart(entry);

        auto saved_vars        = snapshot_var_scope();
        auto saved_ret         = cur_ret_type_;
        auto saved_loop_stack  = loop_stack_;
        auto saved_entry_block = cur_entry_block_;
        cur_entry_block_ = entry;
        clear_var_shapes();
        loop_stack_.clear();
        cur_ret_type_ = sig.ret;

        // An FnOnce body is call_once(self): at every return it drops the
        // by-value fields it did not move out (the caller does not drop it).
        auto saved_once_sym  = closure_once_sym_;
        auto saved_once_self = closure_once_env_;
        closure_once_sym_.clear();
        closure_once_env_ = {};
        if (TypeRef(closure_t).closure_fn_family() == TypeRef::FnFamily::FnOnce) {
            std::vector<bool> once_drops(captures.size(), false);
            bool any = false;
            for (size_t i = 0; i < captures.size(); ++i) {
                if (v.capture_body_moved(i) || capture_is_pointer_repr[i] || capture_is_mut_ref[i])
                    continue;
                TypeRef drop_t = capture_field_ts[i] ? capture_field_ts[i] : capture_types[i];
                once_drops[i] = drop_t && value_needs_drop(drop_t);
                any = any || once_drops[i];
            }
            if (any) {
                closure_once_sym_ = emit_closure_drop_glue(closure_id, self_struct, capture_types,
                                                           capture_field_ts, once_drops, "__closure_once__");
                closure_once_env_ = entry->getArgument(0);
            }
        }

        // Bind each capture at its field. Each is bound under its capture KEY,
        // not a name: the body reaches it only as an env projection (ADR 0029
        // S3.2 R3), which var_name_of_ answers with that key.
        auto cap_key_ = [](size_t i) { return closure_cap_key(i); };
        auto self_ptr = entry->getArgument(0);
        for (size_t i = 0; i < captures.size(); ++i) {
            llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(i)};
            auto fp = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), self_struct, self_ptr, idx);
            TypeRef ct = capture_types[i];
            const int ak = capture_agg[i];
            if (capture_ref_bits[i]) {
                // A reference / raw pointer held by value: the body sees it as a
                // parameter of its type (ADR 0029 S3.2).
                bind_param(cap_key_(i), ct, builder_.create<mlir::LLVM::LoadOp>(loc_, field_ty(i), fp),
                           0xFFFFFFFFu);
                continue;
            }
            if (ak) {
                mlir::Value val = capture_own_inline[i]
                    ? mlir::Value(fp) : builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), fp).getResult();
                scope_[cap_key_(i)] = val;
                // A captured `&Struct` is a struct place: the key is the pointee's.
                if (ak == 1)
                    var_struct_[cap_key_(i)] = mlir_struct_key(
                        ct && (TypeRef(ct).kind() == K_::Ref || TypeRef(ct).kind() == K_::MutRef)
                            ? TypeRef(ct).pointee() : TypeRef(ct));
                else if (ak == 2)
                    var_subscript_[cap_key_(i)] = logos_to_mlir(ct ? TypeRef(ct).elem() : TypeRef());
                else if (ak == 3)
                    var_tuple_.insert(cap_key_(i));
                else if (ak == 4)
                    var_tagged_enum_.insert(cap_key_(i));
                else if (ak == 5 && ct)
                    var_dyn_trait_[cap_key_(i)] = std::string(TypeRef(ct).trait_name());
                continue;
            }
            if (capture_is_mut_ref[i]) {
                // The field is the binding's address: reads and writes in the body
                // go through it to the creating scope's storage.
                scope_[cap_key_(i)] = builder_.create<mlir::LLVM::LoadOp>(loc_, ptr_type(), fp).getResult();
                let_vars_.insert(cap_key_(i));
                // A fat pair's binding is its 16-byte slot, read as the slot (a `let`'s
                // shape): the creation site gave every such capture one.
                if (fat_pair_value_(ct)) var_tuple_.insert(cap_key_(i));
                else {
                    mlir::Type vt = logos_to_mlir(ct);
                    var_elem_types_[cap_key_(i)] = vt ? vt : builder_.getI32Type();
                }
                continue;
            }
            // Held by value: the body works on the field itself — a FnMut write
            // persists across calls and never touches the creating scope.
            scope_[cap_key_(i)] = fp;
            let_vars_.insert(cap_key_(i));
            if (capture_fat[i]) var_tuple_.insert(cap_key_(i));
            else var_elem_types_[cap_key_(i)] = field_ty(i);
        }

        // Bind params (argument 0 is self).
        bind_closure_params(entry, sig);

        bool saved_in_llvm = in_llvm_func_;
        in_llvm_func_ = true;
        {
            // The body is ITS function's: a `return` in it reads the closure's own
            // return type and name, not the enclosing function's (S3.1).
            ClosureFnCtx _cctx(*this, cfn);
            ClosureDebugScope _cdbg(*this, fn, closure_t, cfn, entry, sig.arg_of_param, params);
            if (body_blk) gen_block(body_blk);
            if (!is_terminated(builder_.getBlock()))
                emit_llvm_return_(mlir::ValueRange{});
        }
        in_llvm_func_ = saved_in_llvm;
        closure_once_sym_ = saved_once_sym;
        closure_once_env_ = saved_once_self;

        restore_var_scope(saved_vars);
        cur_ret_type_       = saved_ret;
        loop_stack_         = saved_loop_stack;
        cur_entry_block_    = saved_entry_block;
    }
    builder_.restoreInsertionPoint(save_pt);

    // At the creation site: the struct, each field from its SOURCE — a binding
    // of the creating scope, or a projection of an enclosing closure body's
    // self (which that body binds under its capture key).
    auto self_alloca = create_entry_alloca(self_struct);
    std::vector<std::string> src_names(captures.size());
    for (size_t i = 0; i < captures.size(); ++i) {
        if (capture_field_ts[i]) continue;   // a narrow capture's source is its place
        auto sn = var_name_of_(v.capture_source(i));
        if (!sn) return bug_null("closure `{}` capture `{}` has no readable source", closure_id, captures[i]);
        src_names[i] = *sn;
    }
    for (size_t i = 0; i < captures.size(); ++i) {
        llvm::SmallVector<mlir::LLVM::GEPArg> idx{int32_t(0), int32_t(i)};
        if (capture_field_ts[i]) {
            // A narrow capture (ADR 0053 R6b): its source is its place (R8b: through a
            // deref too); the field holds the place's value (by value) or its address.
            auto dst = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), self_struct, self_alloca, idx);
            if (auto src = v.capture_source(i); v.capture_field_repr(i) != 0 && src &&
                src.kind() == lir_schema::expr::Code::SliceLit && lir_view::dst_field_of(src).second) {
                builder_.create<mlir::LLVM::StoreOp>(loc_, gen_expr(src), dst);   // an unsized tail: its fat reference
                continue;
            }
            auto lp = gen_lvalue_addr(v.capture_source(i));
            if (!lp) return bug_null("closure `{}`: capture place `{}` has no address", closure_id, v.capture_path(i));
            if (v.capture_field_repr(i) != 0) builder_.create<mlir::LLVM::StoreOp>(loc_, lp, dst);
            else builder_.create<mlir::LLVM::MemcpyOp>(loc_, dst, lp, size_const(capture_types[i]), false);
            continue;
        }
        auto it = scope_.find(src_names[i]);
        if (it == scope_.end()) continue;
        auto dst = builder_.create<mlir::LLVM::GEPOp>(loc_, ptr_type(), self_struct, self_alloca, idx);
        mlir::Value cap_val;
        auto eit = var_elem_types_.find(src_names[i]);
        if (capture_own_inline[i]) {
            // Owned move-in: memcpy the capture VALUE into the inline field.
            // it->second is the outer var's data address (one level).
            mlir::Value src = it->second;
            mlir::Value sz  = size_const(capture_types[i]);
            // ADR 0047 R3: a binding moved out of a dyn field holds the pair BY VALUE
            // (EFieldReadView's dyn convention); the copy needs its address.
            if (mlir::isa<mlir::LLVM::LLVMStructType>(src.getType())) src = spill_to_alloca(src);
            builder_.create<mlir::LLVM::MemcpyOp>(loc_, dst, src, sz, /*isVolatile=*/false);
            continue;
        }
        if (capture_fat[i]) {
            // The pair's VALUE: loaded when the binding's value is its address
            // (every binding convention answers that through gen_var_named).
            cap_val = gen_var_named(src_names[i], capture_types[i]);
            if (cap_val && mlir::isa<mlir::LLVM::LLVMPointerType>(cap_val.getType()))
                cap_val = builder_.create<mlir::LLVM::LoadOp>(loc_, field_ty(i), cap_val);
        } else if (capture_is_pointer_repr[i])
            cap_val = it->second;
        else if (capture_is_mut_ref[i] && fat_pair_value_(capture_types[i])) {
            // A fat pair held by reference: the field is the address of the
            // binding's own 16-byte slot. A binding without one (a parameter, a
            // pattern binding, a handle slot) is copied into one now and read and
            // written there by the creating scope from here on (a `let`'s shape).
            if (!let_vars_.count(src_names[i]) || !var_tuple_.count(src_names[i])) {
                mlir::Type pt = repr_storage_type(ref_repr_of(capture_types[i]));
                mlir::Value pv = gen_var_named(src_names[i], capture_types[i]);
                auto slot = create_entry_alloca(pt);
                if (pv && mlir::isa<mlir::LLVM::LLVMPointerType>(pv.getType()))
                    pv = builder_.create<mlir::LLVM::LoadOp>(loc_, pt, pv);
                if (pv) builder_.create<mlir::LLVM::StoreOp>(loc_, pv, slot);
                evict_var_shapes(src_names[i]);
                scope_[src_names[i]] = slot;
                let_vars_.insert(src_names[i]);
                var_tuple_.insert(src_names[i]);
            }
            cap_val = scope_[src_names[i]];
        } else if (capture_is_mut_ref[i]) {
            // The binding's address goes into the field; the body reads and
            // writes through it. A binding with no storage of its own (a
            // parameter held as its value) gets one now, and the creating scope
            // reads and writes it there from here on.
            if (!let_vars_.count(src_names[i])) {
                mlir::Type vt = logos_to_mlir(capture_types[i]);
                if (!vt) vt = builder_.getI32Type();
                auto slot = create_entry_alloca(vt);
                builder_.create<mlir::LLVM::StoreOp>(loc_, it->second, slot);
                scope_[src_names[i]] = slot;
                let_vars_.insert(src_names[i]);
                var_elem_types_[src_names[i]] = vt;
                it = scope_.find(src_names[i]);
            }
            cap_val = it->second;
        }
        else if (let_vars_.count(src_names[i]) && eit != var_elem_types_.end())
            cap_val = builder_.create<mlir::LLVM::LoadOp>(loc_, eit->second, it->second);
        else
            cap_val = it->second;
        if (cap_val) builder_.create<mlir::LLVM::StoreOp>(loc_, cap_val, dst);
    }
    return self_alloca;
}

// The body function of a closure TYPE (ADR 0053 D3): `(self, args..)`, named
// by the type's symbol code; declared here when this module has not met it.
mlir::LLVM::LLVMFuncOp MLIRGenImpl::closure_body_decl_(TypeRef closure_t, const FnSig& sig) {
    const std::string sym = "__closure$" + type_symbol_code(closure_t);
    auto mod = builder_.getBlock()->getParent()->getParentOfType<mlir::ModuleOp>();
    auto fty = llvm_fn_type(sig);
    if (auto f = mod.lookupSymbol<mlir::LLVM::LLVMFuncOp>(sym)) {
        if (f.getFunctionType() != fty) {
            bug("closure body `{}` met with two signatures", sym);
            return {};
        }
        return f;
    }
    mlir::OpBuilder::InsertionGuard guard(builder_);
    builder_.setInsertionPointToEnd(mod.getBody());
    return builder_.create<mlir::LLVM::LLVMFuncOp>(builder_.getUnknownLoc(), sym, fty);   // -g: not the caller's scope
}

mlir::Value MLIRGenImpl::call_closure_body_(TypeRef closure_t, const FnSig& sig, llvm::ArrayRef<mlir::Value> args) {
    auto fn = closure_body_decl_(closure_t, sig);
    if (!fn) return nullptr;
    auto call = builder_.create<mlir::LLVM::CallOp>(loc_, fn, mlir::ValueRange(args));
    if (!sig.ret) return nullptr;
    return call.getResult();
}

} // namespace logos::compiler
