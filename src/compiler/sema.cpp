// Logos project — https://github.com/victor-smirnov/logos
//
// Semantic analysis + L-IR lowering — core file.
//
// This file contains:
//   - Free utility functions (types_equal, type_str, types_compatible, etc.)
//   - SemaChecker::run(), init_primitives(), lookup_type_by_name()
//   - Scope/drop helpers, type-param helpers, subst_type_sema, resolve_type
//   - lower_program(), lower_module_items(), sema_lower() entry point
//
// Method bodies for collect_*, lower_expr/stmt/decl are in sema_collect.cpp,
// sema_expr.cpp, sema_stmt.cpp, sema_decl.cpp respectively.

#include <deque>
#include <logos/compiler/probe.hpp>
#include "sema_impl.hpp"
#include "sema_persist.hpp"
#include "mono_impl.hpp"        // Mono::enum_instance_name — THE ONE composer

#include "ctfe.hpp"

#include <logos/compiler/lir_mirror.hpp>
#include <logos/compiler/sha256.hpp>
#include <logos/compiler/sema_schema.hpp>
#include <logos/compiler/move_classify.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/clone.hpp>
#include <logos/verification/assert.hpp>

#include <chrono>
#include <cstdio>
#include <cctype>
#include <format>
#include <mutex>
#include <thread>
#include <functional>
#include <algorithm>
#include <unordered_set>

namespace logos::compiler {

// ── TypePool PIMPL ─────────────────────────────────────────────────────────
//
// Owns the single Writ arena that backs every interned type. Each unique
// type lives as a TinyObjectMap inside this arena; TypeRef is a fat pointer
// {arena, offset, pool} into it.
//
// Arena mode: MultiChunk — segments never move (grow() appends a fresh chunk),
// so every object's absolute address is stable for the arena's lifetime. All
// compiler handles (TypeRef / lir_view mirror_ptr_ / uid_of_ keys) address by
// pointer (self-relative AnyVal::resolve, never base+offset), which is exactly
// what MultiChunk's never-move guarantee makes sound — and removes the old 4 GB
// single-chunk offset ceiling. (GrowableSingleChunk stays WritCtr-internal,
// for compactification.)

class TypePoolImpl {
public:
    // The output mirror / type-pool document. Owns its MemHolder ref (the
    // WritCtr holds refcount==1 at init, drops it in its dtor); views
    // (StringView et al.) take additional refs via Own<>. The arena moves on
    // grow() — never cache base pointers; always re-fetch via ctr_.arena().
    // Encapsulates what was a hand-rolled MemHolder + manual DocumentHeader.
    writ::WritCtr                                      ctr_;

    // Phase 7 lite: latch so the 3.5 GB warning fires at most once per
    // TypePool instance (TypePool::alloc is the hot path).
    bool                                                   size_warned_ = false;

    writ::Arena&       arena()       noexcept { return ctr_.arena(); }
    const writ::Arena& arena() const noexcept { return ctr_.arena(); }
    writ::MemHolder*   holder() const noexcept { return ctr_.holder(); }

    // 2c.5.4: intern table keyed by TypeUID (32-byte SHA-256-derived).
    // Bucket walk via builder_equals_typeref preserves byte-strict equality
    // (lifetime, pkg_name, lifetime_args, const_val) which TypeUID
    // intentionally collapses to match types_equal semantics.
    struct UIDHash {
        size_t operator()(const LogosType::TypeUID& u) const noexcept {
            size_t h = 0, r = 0;
            std::memcpy(&h, u.bytes, sizeof(h));
            std::memcpy(&r, &u.bytes[24], sizeof(r));
            return h ^ r;
        }
    };
    // Interned candidates per UID, keyed by their stable mirror ADDRESS (not a
    // head-relative offset — the address is unique and survives the MultiChunk
    // flip; an unsigned offset-from-first-base does not).
    std::unordered_map<LogosType::TypeUID,
                       std::vector<const uint8_t*>, UIDHash> intern_buckets_;

    // 2c.6.6.B.6: TypeUID per interned type, keyed by mirror ADDRESS. Populated
    // by TypePool::alloc(); read by put_sub (UID composition) and types_equal.
    std::unordered_map<const uint8_t*, LogosType::TypeUID> uid_of_;
    // The first type interned under each UID (types of one UID are equal: types_equal).
    std::unordered_map<LogosType::TypeUID, const uint8_t*, UIDHash> by_uid_;

    // compute_type_uid's serialization → its UID: the SHA-256 is a pure
    // function of those bytes, and the hot path re-derives the same few.
    mutable std::unordered_map<std::string, LogosType::TypeUID> uid_memo_;

    LogosType::TypeUID uid_of(TypeRef p) const noexcept {
        if (!p) return LogosType::TypeUID{};
        auto it = uid_of_.find(p.addr());
        if (it != uid_of_.end()) return it->second;
        return stored_uid(p);
    }

    // R5j: the fingerprint an archive type carries (TYPE_UID); zero for a pool's own.
    static LogosType::TypeUID stored_uid(TypeRef p) noexcept {
        // Derived from the local AnyVal, the address is "&av + k" to the optimizer,
        // which then drops a 32-byte copy out of it: the barrier hides that provenance.
        LogosType::TypeUID u{};
        const writ::AnyVal av = p.mirror()->get(sema_schema::TYPE_UID.code);
        if (!av.is_ref()) return u;
        const uint8_t* sp = av.resolve();
        asm volatile("" : "+r"(sp));
        const std::string_view b = reinterpret_cast<const writ::ArenaString*>(sp)->view();
        if (b.size() == sizeof(u.bytes)) std::memcpy(u.bytes, b.data(), sizeof(u.bytes));
        return u;
    }

    // Attach this pool to a child mirror addressed by a value-form Ref
    // (av.resolve(), no base) — the base-free navigation path.
    TypeRef ref(writ::AnyVal av) const noexcept {
        return TypeRef{&arena(), av, this};
    }
    // Rebuild a TypeRef from a stable mirror address (the intern-bucket key /
    // freshly-minted type). Self-relative, MultiChunk-safe.
    TypeRef ref_at(const uint8_t* p) const noexcept {
        writ::AnyVal a; a.set_ref(p);
        return TypeRef{&arena(), a, this};
    }

    TypePoolImpl(logos::InitTag& tag) {
        // WritCtr::make builds the MemHolder (refcount 1, owned by ctr_) AND the
        // DocumentHeader at offset 0 — so a zero offset reads as the canonical
        // "null" sentinel for AnyVal / RelativePtr. MultiChunk: segments NEVER
        // move — grow() appends a fresh chunk instead of reallocating, so every
        // object's absolute address is stable for the arena's whole lifetime.
        // This is what makes the compiler's address-based handles (TypeRef /
        // lir_view mirror_ptr_ / uid_of_ keys) sound: no base+offset, no realloc
        // dangle, no 4 GB single-chunk ceiling. (GrowableSingleChunk stays
        // WritCtr-internal, used for compactification.) The initial chunk is
        // sized generously so small/medium compiles stay single-chunk (locality);
        // larger ones append transparently.
        auto c = writ::WritCtr::make(64ull * 1024 * 1024,
                                         writ::ArenaMode::MultiChunk);
        if (!c) {
            tag.fail(std::move(c.error()));
            return;
        }
        ctr_ = std::move(*c);  // owns the initial MemHolder reference (refcount 1)
    }

    ~TypePoolImpl() = default;  // ctr_ drops its MemHolder ref
    TypePoolImpl(const TypePoolImpl&) = delete;
    TypePoolImpl& operator=(const TypePoolImpl&) = delete;

    static std::unique_ptr<TypePoolImpl> make() {
        logos::InitTag tag;
        auto p = std::make_unique<TypePoolImpl>(tag);
        LOGOS_ASSERT(tag.ok(), "SEMA-TYPEPOOL-001",
            "TypePool Writ arena initialisation failed");
        return p;
    }

    // Raw arena access encapsulated in a view, addressed by the object's stable
    // absolute pointer (segments never move) — no base+offset, MultiChunk-safe.
    writ::TinyMapView at(const uint8_t* addr) noexcept {
        return writ::TinyMapView(
            reinterpret_cast<writ::TinyObjectMap*>(const_cast<uint8_t*>(addr)),
            ctr_.holder());
    }

    // Allocate an ArenaString and return an AnyVal pointing at it. Object
    // creation goes through the WritCtr producer API — never ArenaString::
    // create(arena()) directly (that would break encapsulation by pulling the
    // raw arena). make_string's view yields the self-relative AnyVal directly.
    writ::AnyVal put_string(std::string_view s) {
        auto v = ctr_.make_string(s);
        LOGOS_ASSERT(v.has_value(), "SEMA-TYPEPOOL-003", "ArenaString alloc failed");
        return v->to_anyval();
    }

    // Translate a TypeRef to an AnyVal pointing at its mirror. Self-relative
    // (set_ref on the stable mirror address) — no base+offset, MultiChunk-safe.
    writ::AnyVal ptr_to_mirror(TypeRef p) {
        writ::AnyVal a;
        if (p) a.set_ref(p.addr());
        return a;
    }

    // Build an ObjectArray from a vector<TypeRef> and return AnyVal. Created via
    // the WritCtr producer API (not ObjectArray::create(arena())). The array is
    // pre-sized to the exact element count and ptr_to_mirror does NOT allocate, so
    // no arena growth happens between pushes — the array view stays valid.
    writ::AnyVal put_type_vec(const std::vector<TypeRef>& v) {
        auto arr = ctr_.make_array(v.empty() ? 1 : v.size());
        LOGOS_ASSERT(arr.has_value(), "SEMA-TYPEPOOL-003", "ObjectArray alloc failed");
        for (auto elem : v) {
            auto r = arr->push_back(ptr_to_mirror(elem));
            LOGOS_ASSERT(r.has_value(), "SEMA-TYPEPOOL-003", "ObjectArray push failed");
        }
        return arr->to_anyval();
    }

    // Build an ObjectArray from a vector<std::string> (lifetime_args). Created via
    // the WritCtr producer API. Strings are built FIRST, tracking their stable
    // addresses (segments never move); then the pre-sized array is created and the
    // strings referenced self-relatively (set_ref) — no base+offset, MultiChunk-safe.
    writ::AnyVal put_string_vec(const std::vector<std::string>& v) {
        std::vector<const uint8_t*> addrs;
        addrs.reserve(v.size());
        for (const auto& s : v) {
            auto sv = ctr_.make_string(s);
            LOGOS_ASSERT(sv.has_value(), "SEMA-TYPEPOOL-003", "ArenaString alloc failed");
            addrs.push_back(reinterpret_cast<const uint8_t*>(sv->ptr()));
        }
        auto arr = ctr_.make_array(v.empty() ? 1 : v.size());
        LOGOS_ASSERT(arr.has_value(), "SEMA-TYPEPOOL-003", "ObjectArray alloc failed");
        for (auto addr : addrs) {
            writ::AnyVal av; av.set_ref(addr);
            auto r = arr->push_back(av);
            LOGOS_ASSERT(r.has_value(), "SEMA-TYPEPOOL-003", "ObjectArray push failed");
        }
        return arr->to_anyval();
    }

    // Build a Writ mirror for `t` and return its arena offset.
    // Every field populated on the C++ struct is also written to the mirror
    // under the key defined in sema_schema.hpp. Reads still go through the
    // raw struct pointer — Phase 2c.3 will switch TypeRef to read the mirror.
    const uint8_t* mirror(const LogosTypeBuilder& t) {
        namespace k = sema_schema;

        // Pre-allocate all sub-values first (each may grow the arena and
        // invalidate `map`); re-fetch the map pointer before every put via
        // the at(map_off) helper.
        writ::AnyVal v_mut_ptr, v_arr_size, v_const_val;
        writ::AnyVal v_pointee, v_elem, v_assoc_base, v_closure_ret;
        writ::AnyVal v_lifetime, v_arr_size_var, v_struct_name, v_enum_name;
        writ::AnyVal v_pkg_name, v_trait_name, v_type_var_name, v_assoc_type_name;
        writ::AnyVal v_type_args, v_tuple_elems, v_closure_params, v_gat_args;
        writ::AnyVal v_closure_captures;
        writ::AnyVal v_lifetime_args;

        // mut_ptr slot: *mut vs *const (Ptr). (TraitObject's owning kind rides
        // in const_val instead — persisted below.) Persist whenever set so the read-back
        // matches the builder value when interning.
        // FnPtr / FnItem: an `unsafe fn` (ADR 0030 S8 row 1).
        if ((t.kind == LogosType::Kind::Ptr ||
             t.kind == LogosType::Kind::FnPtr || t.kind == LogosType::Kind::FnItem ||
             t.kind == LogosType::Kind::TypeVar) && t.mut_ptr) {   // TypeVar: an opaque type's `+ Copy` (ADR 0041)
            v_mut_ptr = writ::AnyVal::from_value<uint8_t>(1, writ::type_hash::Bool);
        }
        if (t.kind == LogosType::Kind::Array && t.arr_size != 0) {
            auto av = ctr_.box<uint64_t>(t.arr_size);
            LOGOS_ASSERT(av.has_value(), "SEMA-TYPEPOOL-003", "arr_size put failed");
            v_arr_size = *av;
        }
        if (t.const_val.has_value()) {
            auto av = ctr_.box<int64_t>(*t.const_val);
            LOGOS_ASSERT(av.has_value(), "SEMA-TYPEPOOL-003", "const_val put failed");
            v_const_val = *av;
        }

        if (t.pointee)     v_pointee     = ptr_to_mirror(t.pointee);
        if (t.elem)        v_elem        = ptr_to_mirror(t.elem);
        if (t.assoc_base)  v_assoc_base  = ptr_to_mirror(t.assoc_base);
        if (t.closure_ret) v_closure_ret = ptr_to_mirror(t.closure_ret);

        if (!t.lifetime.empty())        v_lifetime        = put_string(t.lifetime);
        if (!t.arr_size_var.empty())    v_arr_size_var    = put_string(t.arr_size_var);
        if (!t.struct_name.empty())     v_struct_name     = put_string(t.struct_name);
        if (!t.enum_name.empty())       v_enum_name       = put_string(t.enum_name);
        if (!t.pkg_name.empty())        v_pkg_name        = put_string(t.pkg_name);
        if (!t.trait_name.empty())      v_trait_name      = put_string(t.trait_name);
        if (!t.type_var_name.empty())   v_type_var_name   = put_string(t.type_var_name);
        if (!t.assoc_type_name.empty()) v_assoc_type_name = put_string(t.assoc_type_name);

        if (!t.type_args.empty())       v_type_args       = put_type_vec(t.type_args);
        if (!t.tuple_elems.empty())     v_tuple_elems     = put_type_vec(t.tuple_elems);
        if (!t.closure_params.empty())  v_closure_params  = put_type_vec(t.closure_params);
        if (!t.closure_captures.empty())
            v_closure_captures = put_type_vec(t.closure_captures);
        if (!t.gat_args.empty())        v_gat_args        = put_type_vec(t.gat_args);
        if (!t.lifetime_args.empty())   v_lifetime_args   = put_string_vec(t.lifetime_args);

        // Create the map last so it doesn't get moved around by sub-allocs
        // (the map's own grow() handles relocation internally during put()).
        auto map_exp = ctr_.make_tiny_map_view(/*capacity=*/8);
        LOGOS_ASSERT(map_exp.has_value(), "SEMA-TYPEPOOL-002",
            "TinyObjectMap allocation failed");
        map_exp->set_schema_type_code(writ::schema::type(int32_t(t.kind)));
        const uint8_t* map_addr = reinterpret_cast<const uint8_t*>(map_exp->ptr());

        auto put = [&](const sema_schema::Key& key, writ::AnyVal val) {
            if (val.is_null()) return;
            auto r = at(map_addr).put(key.code, val);
            LOGOS_ASSERT(r.has_value(), "SEMA-TYPEPOOL-003",
                "TinyObjectMap put failed");
        };

        put(k::MUT_PTR,          v_mut_ptr);
        put(k::ARR_SIZE,         v_arr_size);
        put(k::CONST_VAL,        v_const_val);
        put(k::POINTEE,          v_pointee);
        put(k::ELEM,             v_elem);
        put(k::ASSOC_BASE,       v_assoc_base);
        put(k::CLOSURE_RET,      v_closure_ret);
        put(k::LIFETIME,         v_lifetime);
        put(k::ARR_SIZE_VAR,     v_arr_size_var);
        put(k::STRUCT_NAME,      v_struct_name);
        put(k::ENUM_NAME,        v_enum_name);
        put(k::PKG_NAME,         v_pkg_name);
        put(k::TRAIT_NAME,       v_trait_name);
        put(k::TYPE_VAR_NAME,    v_type_var_name);
        put(k::ASSOC_TYPE_NAME,  v_assoc_type_name);
        put(k::TYPE_ARGS,        v_type_args);
        put(k::TUPLE_ELEMS,      v_tuple_elems);
        put(k::CLOSURE_PARAMS,   v_closure_params);
        put(k::CLOSURE_CAPTURES, v_closure_captures);
        put(k::GAT_ARGS,         v_gat_args);
        put(k::LIFETIME_ARGS,    v_lifetime_args);

        return map_addr;
    }

};

TypePool::TypePool() = default;
TypePool::~TypePool() = default;
TypePool::TypePool(TypePool&&) noexcept = default;
TypePool& TypePool::operator=(TypePool&&) noexcept = default;

// ── M5 SemaCache implementation ───────────────────────────────────────────
//
// Step 2: skeleton. Owns the shared TypePool and (in later steps) per-AST
// snapshots. SemaChecker / sema_lower consult this when wired in via
// SemaOptions::cache.
//
// M5 step 6: cached snapshot of LIR items contributed by binary-AST
// lowering. Captured once at end of the first lower_program (after the
// impl-method re-attachment pass), reused on subsequent sema_lower calls
// by splicing into prog upfront and then skipping lower_module_items for
// every binary AST. Per-AST keying was rejected because impl-method
// early-binding (sema_decl.cpp's `target_struct_tmpl->methods.push_back`)
// can mutate a struct from a *different* AST, so per-AST slices would
// lose those cross-AST methods. A single post-loop bundle captures the
// fully-assembled binary contribution.
//
// Stage E: functions cross LPrograms as FunctionView handles (each IS its
// Writ decl mirror); splice is a value-copy of the cheap handle. The mirror
// arenas stay alive via the SemaCache-held type_pools. Other aggregates are
// value-copied; their nested method View vectors copy handles too.
//
// from_binary_module flag (present on StructDraft + LFunction) drives the
// per-item filter for structs/functions; for unflagged vectors (impls,
// enums, consts, ...) the capture walks per-AST [start,end) ranges
// recorded during the iter-0 loop.
struct LirBundle {
    std::vector<lir_view::StructView> structs;
    std::vector<lir_view::StructView> struct_specializations;
    std::vector<lir_view::EnumView>   enums;             // Stage E: decl mirrors
    std::vector<lir::LFunctionPtr>    functions;
    std::vector<lir::LFunctionPtr>    specializations;
    std::vector<lir_view::ConstView>  consts;            // Stage E: decl mirrors
    std::vector<lir_view::TypeAliasView> type_aliases;  // Stage E: decl mirrors
    std::vector<lir_view::TraitView>  traits;
    std::vector<lir_view::ImplView>   impls;
    std::vector<lir_view::InstAnnotView>     inst_annotations;
    std::vector<lir_view::DispatchEntryView> dispatch_entries;
    std::vector<lir_view::ModuleInnerDocView> module_inner_docs;
    bool                              valid = false;
    // M6.1: per-vector "binary boundary" — entries [0, *_binary_end) came
    // from binary-AST ranges; entries [*_binary_end, .size()) came from
    // user-AST ranges (only ever non-zero in keep_user_state mode). Set
    // at capture by emitting binary ranges first, recording the size,
    // then emitting user ranges. reset_user_state truncates each vector
    // back to *_binary_end so the binary cache survives the user wipe.
    // structs/struct_specializations/functions/specializations don't need
    // boundary markers — they're partitioned by the from_binary_module
    // flag on the entry itself, which reset uses for filtering.
    size_t enums_binary_end = 0;
    size_t consts_binary_end = 0;
    size_t type_aliases_binary_end = 0;
    size_t traits_binary_end = 0;
    size_t impls_binary_end = 0;
    size_t inst_annotations_binary_end = 0;
    size_t dispatch_entries_binary_end = 0;
    size_t module_inner_docs_binary_end = 0;
};

class SemaCacheImpl {
public:
    // Shared across all sema_lower invocations that pass this cache.
    // Allocated lazily on first use via TypePool::alloc()'s internal init.
    TypePool shared_pool;

    // M5 step 5: refcount-holding handles to the four LIR pools. After
    // step 4 the pools are shared_ptr<vector<...>>; cache must hold a
    // ref or mono's out_ destruction would drop the last refcount and
    // free the underlying vectors — dangling cached LExpr* etc.
    std::shared_ptr<std::deque<lir::WritVal>>  writ_val_pool;
    std::shared_ptr<std::deque<lir::EClosure>>   closure_pool;

    // M5 step 3b: persistent SemaChecker symbol tables. Moved out at end
    // of each sema_lower call, moved in at start of the next. Initially
    // null; populated after the first invocation.
    std::unique_ptr<SemaCheckerSnapshot> snapshot;
    // ADR 0059 R1c: the checker a SemaResolver keeps holds the snapshot's tables until it returns them.
    SemaChecker* tables_lent = nullptr;

    // M5 step 6: cached LIR contribution from binary ASTs (single bundle,
    // captured after lower_program completes on the first call). Subsequent
    // calls splice the bundle into prog upfront and skip lower_module_items
    // for every binary AST.
    LirBundle lir_bundle;

    // M6.1: keep-user-state mode toggle. When true, take_snapshot skips
    // the Step 5c filter and the bundle capture skips the from_binary_module
    // filter. Driver toggles this on for the dispatch loop and off before
    // final sema; reset_user_state() also flips it off and post-hoc-filters
    // the existing snapshot+bundle to drop user content.
    bool keep_user_state = false;

    // M6.1: persisted user-key tracking. When keep_user_state=true,
    // take_snapshot copies SemaChecker's user_*_keys_ here so that a
    // subsequent reset_user_state() call can post-hoc-filter the snapshot
    // (the SemaChecker that built them is destroyed at end of run()).
    StrSet persisted_user_pkgs;
    StrSet persisted_user_module_const_keys;
    StrSet persisted_user_generic_const_keys;
    std::unordered_set<SemaChecker::ImplKey, SemaChecker::ImplKeyHash> persisted_user_impl_keys;
    std::unordered_set<SemaChecker::AssocKey, SemaChecker::AssocKeyHash> persisted_user_assoc_const_impl_keys;
    std::set<DefId> persisted_user_trait_defs;
    StrSet persisted_user_type_alias_keys;
    StrSet persisted_user_blanket_mangled;
    std::unordered_set<const writ::MemHolder*> persisted_user_holders;
};

SemaCache::SemaCache() : impl_(std::make_unique<SemaCacheImpl>()) {}
SemaCache::~SemaCache() = default;
SemaCache::SemaCache(SemaCache&&) noexcept = default;
SemaCache& SemaCache::operator=(SemaCache&&) noexcept = default;
TypePool& SemaCache::shared_pool() noexcept { return impl_->shared_pool; }
void SemaCache::set_keep_user_state(bool v) noexcept { impl_->keep_user_state = v; }
bool SemaCache::keep_user_state() const noexcept { return impl_->keep_user_state; }

// M6.1: post-hoc filter the snapshot/bundle to drop user content. Mirrors
// the Step 5c filter logic in take_snapshot but operates on persisted
// user_*_keys_ (saved by take_snapshot under keep_user_state=true).
void SemaCache::reset_user_state() {
    auto* c = impl_.get();
    if (c->tables_lent) c->tables_lent->mp_return_tables_();
    c->keep_user_state = false;
    if (c->snapshot) {
        auto* s = c->snapshot.get();
        for (auto& k : c->persisted_user_module_const_keys) {
            s->module_consts.erase(k);
            s->module_const_values.erase(k);
        }
        for (auto& k : c->persisted_user_generic_const_keys)    s->generic_consts.erase(k);
        for (auto& k : c->persisted_user_impl_keys)             s->impls.erase(k);
        for (auto& k : c->persisted_user_assoc_const_impl_keys) s->assoc_const_impls.erase(k);
        for (auto& d : c->persisted_user_trait_defs)            s->traits.erase(d);
        for (auto& k : c->persisted_user_type_alias_keys)       s->type_aliases.erase(k);
        if (!c->persisted_user_blanket_mangled.empty()) {
            s->blanket_impls.erase(
                std::remove_if(s->blanket_impls.begin(), s->blanket_impls.end(),
                    [&](const auto& b) {
                        return !b.mangled_name.empty() &&
                               c->persisted_user_blanket_mangled.count(b.mangled_name);
                    }),
                s->blanket_impls.end());
        }
        if (!c->persisted_user_pkgs.empty()) {
            auto erase_pkg_key = [&](auto& map) {
                for (auto it = map.begin(); it != map.end(); ) {
                    std::string_view key = it->first;
                    auto sep = key.find("::");
                    if (sep != std::string_view::npos) {
                        std::string_view pkg = key.substr(0, sep);
                        if (c->persisted_user_pkgs.find(pkg) != c->persisted_user_pkgs.end()) {
                            it = map.erase(it); continue;
                        }
                    }
                    ++it;
                }
            };
            // #438: keyed by DefId — filtered by the record's own package
            // (erase_by_pkg_field, below) instead of by cutting a key.
            erase_pkg_key(s->type_aliases);
            erase_pkg_key(s->module_consts);
            erase_pkg_key(s->module_const_values);
            erase_pkg_key(s->generic_consts);
            erase_pkg_key(s->explicit_type_codes);
            auto erase_by_pkg_field = [&](auto& map) {
                for (auto it = map.begin(); it != map.end(); ) {
                    if (c->persisted_user_pkgs.count(it->second.package))
                        it = map.erase(it);
                    else
                        ++it;
                }
            };
            for (auto* m : {&s->funcs, &s->generic_funcs})
                m->erase_if([&](auto& e) { return c->persisted_user_pkgs.count(e.second.package) > 0; });
            erase_by_pkg_field(s->struct_specs_sema);
            erase_by_pkg_field(s->traits);   // #438: keyed by DefId, so by its own package
            erase_by_pkg_field(s->structs);
            erase_by_pkg_field(s->datatypes);
            erase_by_pkg_field(s->enums);
            auto erase_orphan_overloads = [&](auto& overloads_map, auto& fn_map) {
                for (auto it = overloads_map.begin(); it != overloads_map.end(); ) {
                    auto& syms = it->second;
                    syms.erase(std::remove_if(syms.begin(), syms.end(),
                                              [&](const std::string& s) {
                                                  return !fn_map.count(s);
                                              }),
                               syms.end());
                    if (syms.empty()) { it = overloads_map.erase(it); continue; }
                    ++it;
                }
            };
            erase_orphan_overloads(s->func_overloads, s->funcs);
            erase_orphan_overloads(s->generic_overloads, s->generic_funcs);
            for (auto it = s->pkg_reexports.begin(); it != s->pkg_reexports.end(); ) {
                if (c->persisted_user_pkgs.count(it->first)) it = s->pkg_reexports.erase(it);
                else ++it;
            }
        }
        // Drop user holders from collected_holders.
        for (auto* h : c->persisted_user_holders) s->collected_holders.erase(h);
    }
    // Bundle: truncate each unflagged vector to its binary boundary
    // (drops user-AST-captured entries) and filter struct/fn vectors by
    // the from_binary_module flag. Bundle stays valid so the next
    // sema_lower (final user sema) reuses the binary cache via splice —
    // avoiding the ~50ms cost of re-walking binary asts.
    auto& b = c->lir_bundle;
    auto only_binary_vec = [](auto& vec, auto pred) {
        vec.erase(std::remove_if(vec.begin(), vec.end(), pred), vec.end());
    };
    only_binary_vec(b.structs, [](lir_view::StructView sd) {
        return !sd.from_binary_module();
    });
    only_binary_vec(b.struct_specializations, [](lir_view::StructView sd) {
        return !sd.from_binary_module();
    });
    only_binary_vec(b.functions, [](const lir::LFunctionPtr& fp) {
        return !fp || !fp.from_binary_module();
    });
    only_binary_vec(b.specializations, [](const lir::LFunctionPtr& fp) {
        return !fp || !fp.from_binary_module();
    });
    // The bundle's struct mirrors live in the cache's shared arena. Drive the
    // METHODS-array rewrite through a throwaway LProgram that shares that same
    // pool (shared_clone → same arena), with a mirror_table for the emitter.
    lir::LProgram mprog;
    mprog.type_pool = c->shared_pool.shared_clone();
    mprog.mirror_table = std::make_unique<::logos::compiler::LirMirrorTable>();
    auto filter_methods = [&mprog](std::vector<lir_view::StructView>& v) {
        for (auto& sd : v) {
            std::vector<lir_view::FunctionView> kept;
            sd.each_method([&](lir_view::FunctionView m) {
                if (m && m.from_binary_module()) kept.push_back(m);
            });
            lir_mirror_struct_set_methods(mprog, sd, kept);
        }
    };
    filter_methods(b.structs);
    filter_methods(b.struct_specializations);
    // Unflagged vectors: truncate to the binary boundary recorded at
    // capture time. [0, *_binary_end) is binary-origin (preserved);
    // [*_binary_end, .size()) is user-origin (dropped).
    b.enums.resize(b.enums_binary_end);
    b.consts.resize(b.consts_binary_end);
    b.type_aliases.resize(b.type_aliases_binary_end);
    b.traits.resize(b.traits_binary_end);
    b.impls.resize(b.impls_binary_end);
    b.inst_annotations.resize(b.inst_annotations_binary_end);
    b.dispatch_entries.resize(b.dispatch_entries_binary_end);
    b.module_inner_docs.resize(b.module_inner_docs_binary_end);
    // valid stays true: next sema_lower will splice the (now binary-only)
    // bundle and skip the binary lower walk as in default mode.
    // Drop persisted user keys.
    c->persisted_user_pkgs.clear();
    c->persisted_user_module_const_keys.clear();
    c->persisted_user_generic_const_keys.clear();
    c->persisted_user_impl_keys.clear();
    c->persisted_user_assoc_const_impl_keys.clear();
    c->persisted_user_trait_defs.clear();
    c->persisted_user_type_alias_keys.clear();
    c->persisted_user_blanket_mangled.clear();
    c->persisted_user_holders.clear();
}

// ── M5 step 3b: SemaChecker snapshot take / install ──────────────────────

std::unique_ptr<SemaCheckerSnapshot> SemaChecker::take_snapshot(bool whole) {
    auto s = std::make_unique<SemaCheckerSnapshot>();
    s->structs              = std::move(structs_);
    s->datatypes            = std::move(datatypes_);
    s->struct_specs_sema    = std::move(struct_specs_sema_);
    s->explicit_type_codes  = std::move(explicit_type_codes_);
    s->enums                = std::move(enums_);
    s->funcs                = std::move(funcs_);
    method_index_valid_     = false;
    s->func_overloads       = std::move(func_overloads_);
    s->generic_funcs        = std::move(generic_funcs_);
    s->generic_overloads    = std::move(generic_overloads_);
    s->decl_symbols         = std::move(decl_symbols_);
    s->impl_self_by_node    = std::move(impl_self_by_node_);
    s->impl_items_by_node   = std::move(impl_items_by_node_);
    s->impl_unsized_self    = std::move(impl_unsized_self_);
    s->type_aliases         = std::move(type_aliases_);
    s->module_consts        = std::move(module_consts_);
    s->module_const_values  = std::move(module_const_values_);
    s->generic_consts       = std::move(generic_consts_);
    s->traits               = std::move(traits_);
    s->defs                 = std::move(defs_);
    s->impls                = std::move(impls_);
    s->impls_all            = std::move(impls_all_);
    ++impls_gen_; ++impls_full_gen_; impls_log_.clear();
    s->assoc_const_impls    = std::move(assoc_const_impls_);
    s->impl_assoc_consts    = std::move(impl_assoc_consts_);
    s->blanket_impls        = std::move(blanket_impls_);
    // M5 step 3b: COPY (not move) metaprog_handlers — prog.metaprog_handlers
    // is moved out at the end of run() AFTER take_snapshot. Vector is small.
    // Handlers are stdlib-stable so caching across calls is safe.
    s->metaprog_handlers    = metaprog_handlers_;
    // M5 step 5c: DO NOT cache metaprog_targets — they are populated only
    // from user (non-binary) ASTs, which always re-walk every call. A cached
    // copy would re-add identical entries on install, double-firing hooks.
    // The fresh walk re-discovers them every call.
    s->copy_types           = std::move(copy_types_);
    s->conditional_copy     = std::move(conditional_copy_);
    s->pkg_reexports        = std::move(pkg_reexports_);
    s->pub_variant_aliases  = std::move(pub_variant_aliases_);
    s->pub_item_aliases     = std::move(pub_item_aliases_);
    ++reexports_gen_;
    s->collected_holders    = std::move(collected_holders_);
    s->trait_rels           = std::move(trait_rels_);
    s->opaque_defs          = std::move(opaque_defs_);
    if (cur_prog_) s->opaque_hidden.insert(cur_prog_->opaque_hidden.begin(), cur_prog_->opaque_hidden.end());
    s->source_impls         = std::move(source_impls_);
    s->mappings             = std::move(mappings_);
    s->builtin_sources_seeded = builtin_sources_seeded_;
    s->first_struct_decl    = std::move(first_struct_decl_);
    s->module_statics       = std::move(module_statics_);
    s->module_static_muts   = std::move(module_static_muts_);
    s->module_extern_statics = std::move(module_extern_statics_);
    s->synth_field_name_pool = std::move(synth_field_name_pool_);

    // M5 step 5c: drop entries owned by user packages — user ASTs are
    // re-walked on every sema_lower invocation, so caching their entries
    // would just trip "duplicate const/function/trait/..." diags on
    // re-insertion (most maps lack first-seen ODR dedup). The user_pkgs_
    // set was populated by collect at every non-binary per-AST iteration.
    // M5 step 5c: drop user-origin entries from maps whose keys don't
    // carry pkg info. Tracked at insert time in user_*_keys_ sets.
    //
    // M6.1: in keep_user_state mode (set by run_metaprog_dispatch), SKIP
    // the filter and persist the user_*_keys_ to the cache so a later
    // SemaCache::reset_user_state() can post-hoc replay the filter.
    if (whole) return s;
    if (cache_ && cache_->impl()->keep_user_state) {
        auto* c = cache_->impl();
        // Persist into cache (union with prior calls so dispatch loop
        // accumulates the full user-key set across all iters).
        for (auto& k : user_pkgs_) c->persisted_user_pkgs.insert(k);
        for (auto& k : user_module_const_keys_)    c->persisted_user_module_const_keys.insert(k);
        for (auto& k : user_generic_const_keys_)   c->persisted_user_generic_const_keys.insert(k);
        for (auto& k : user_impl_keys_)            c->persisted_user_impl_keys.insert(k);
        for (auto& k : user_assoc_const_impl_keys_)c->persisted_user_assoc_const_impl_keys.insert(k);
        for (auto& d : user_trait_defs_)           c->persisted_user_trait_defs.insert(d);
        for (auto& k : user_type_alias_keys_)      c->persisted_user_type_alias_keys.insert(k);
        for (auto& k : user_blanket_mangled_)      c->persisted_user_blanket_mangled.insert(k);
        // collected_holders user-portion: in keep_user_state mode collect
        // adds all (binary + user) holders to the set; we record which ones
        // are user-origin here so reset_user_state can drop them.
        for (auto* h : user_holders_)              c->persisted_user_holders.insert(h);
        return s;  // skip the filter below
    }
    for (auto& k : user_module_const_keys_) {
        s->module_consts.erase(k);
        s->module_const_values.erase(k);
    }
    for (auto& k : user_generic_const_keys_)      s->generic_consts.erase(k);
    for (auto& k : user_impl_keys_)               s->impls.erase(k);
    for (auto& k : user_assoc_const_impl_keys_)   s->assoc_const_impls.erase(k);
    for (auto& d : user_trait_defs_)              s->traits.erase(d);
    for (auto& k : user_type_alias_keys_)         s->type_aliases.erase(k);
    // blanket_impls_ — vector; drop entries whose mangled_name was tagged
    // as user-origin (regular blankets use real mangled names; satisfaction
    // markers carry a synthetic "$marker$..." name set at insertion time).
    if (!user_blanket_mangled_.empty()) {
        s->blanket_impls.erase(
            std::remove_if(s->blanket_impls.begin(), s->blanket_impls.end(),
                [&](const SemaChecker::BlanketImpl& b) {
                    return !b.mangled_name.empty() &&
                           user_blanket_mangled_.count(b.mangled_name);
                }),
            s->blanket_impls.end());
    }
    if (!user_pkgs_.empty()) {
        // Map keyed by `sema_key(pkg, name)` = "pkg::name" — strip if
        // the pkg prefix matches a user pkg. Use std::string_view for
        // the prefix-compare to avoid per-entry string allocation; on
        // big stdlib maps (1000+ entries) this is the difference
        // between ~0ms and several ms per call.
        auto erase_pkg_key = [&](auto& map) {
            for (auto it = map.begin(); it != map.end(); ) {
                std::string_view key = it->first;
                auto sep = key.find("::");
                if (sep != std::string_view::npos) {
                    std::string_view pkg = key.substr(0, sep);
                    // user_pkgs_ is StrSet (StringHash w/ transparent); look
                    // up by string_view without materialising a std::string.
                    if (user_pkgs_.find(pkg) != user_pkgs_.end()) {
                        it = map.erase(it); continue;
                    }
                }
                ++it;
            }
        };
        // #438: see the twin above — these three go by the record's package.
        erase_pkg_key(s->type_aliases);
        erase_pkg_key(s->module_consts);
        erase_pkg_key(s->module_const_values);
        erase_pkg_key(s->generic_consts);
        erase_pkg_key(s->explicit_type_codes);

        // Map valued by SemaFuncInfo / SemaStructInfo with .package field
        // — check the value's package against user_pkgs_.
        auto erase_by_pkg_field = [&](auto& map) {
            for (auto it = map.begin(); it != map.end(); ) {
                if (user_pkgs_.count(it->second.package)) {
                    it = map.erase(it);
                } else {
                    ++it;
                }
            }
        };
        for (auto* m : {&s->funcs, &s->generic_funcs})
            m->erase_if([&](auto& e) { return user_pkgs_.count(e.second.package) > 0; });
        erase_by_pkg_field(s->struct_specs_sema);
        erase_by_pkg_field(s->traits);   // #438: keyed by DefId, so by its own package
        erase_by_pkg_field(s->structs);
        erase_by_pkg_field(s->datatypes);
        erase_by_pkg_field(s->enums);

        // func_overloads_ / generic_overloads_ are bare-name → vector<sym_name>.
        // Drop overload symbol_names that point into funcs/generic_funcs that
        // we just erased. Empty overload lists are erased entirely.
        auto erase_orphan_overloads = [&](auto& overloads_map, auto& fn_map) {
            for (auto it = overloads_map.begin(); it != overloads_map.end(); ) {
                auto& syms = it->second;
                syms.erase(std::remove_if(syms.begin(), syms.end(),
                                          [&](const std::string& s) {
                                              return !fn_map.count(s);
                                          }),
                           syms.end());
                if (syms.empty()) { it = overloads_map.erase(it); continue; }
                ++it;
            }
        };
        erase_orphan_overloads(s->func_overloads, s->funcs);
        erase_orphan_overloads(s->generic_overloads, s->generic_funcs);

        // Drop user pkgs from pkg_reexports.
        for (auto it = s->pkg_reexports.begin(); it != s->pkg_reexports.end(); ) {
            if (user_pkgs_.count(it->first)) it = s->pkg_reexports.erase(it);
            else ++it;
        }

        // impls_ / assoc_*_impls_ / coherence_keys_ keys are
        // "Trait::Target[::Name]". Target name doesn't carry pkg
        // directly, and impls_ overwrites on re-insert (`m[key] = v;`
        // not first-seen). Left unfiltered — if duplicate-impl diags
        // surface, add a .package field to SemaImplInfo + filter here.
        //
        // blanket_impls / metaprog_handlers / copy_types / impls_ etc.
        // are left as-is; either stdlib-stable (handlers) or use
        // overwrite-on-conflict semantics (impls_).
    }
    return s;
}

void SemaChecker::install_snapshot(std::unique_ptr<SemaCheckerSnapshot> s) {
    if (!s) return;
    structs_              = std::move(s->structs);
    datatypes_            = std::move(s->datatypes);
    struct_specs_sema_    = std::move(s->struct_specs_sema);
    explicit_type_codes_  = std::move(s->explicit_type_codes);
    enums_                = std::move(s->enums);
    funcs_                = std::move(s->funcs);
    func_by_decl_size_    = SIZE_MAX;   // the decl index points into the old tables
    method_index_valid_   = false;   // S9b row 1: the index is a cache over funcs_
    func_overloads_       = std::move(s->func_overloads);
    generic_funcs_        = std::move(s->generic_funcs);
    for (auto* m : {&funcs_, &generic_funcs_})   // R5l: read on demand into this checker's pool
        if (auto* src = m->source()) {
            m->bind(pool_);
            reg_seq_next_ = std::max(reg_seq_next_, src->seq_floor());
        }
    generic_overloads_    = std::move(s->generic_overloads);
    decl_symbols_         = std::move(s->decl_symbols);
    impl_self_by_node_    = std::move(s->impl_self_by_node);
    impl_items_by_node_   = std::move(s->impl_items_by_node);
    impl_unsized_self_    = std::move(s->impl_unsized_self);
    type_aliases_         = std::move(s->type_aliases);
    module_consts_        = std::move(s->module_consts);
    module_const_values_  = std::move(s->module_const_values);
    // G156-1: rebuild the const uniqueness index from the restored (binary-
    // origin) keys — cached binary ASTs skip collect, so const_index_add never
    // fires for them. User consts add incrementally during this call's collect.
    const_pkg_of_.clear();
    for (auto& [k, _t] : module_consts_) {
        std::string_view kv(k);
        auto p = kv.rfind("::");
        std::string_view pkg = (p == std::string_view::npos) ? std::string_view{} : kv.substr(0, p);
        std::string_view nm  = (p == std::string_view::npos) ? kv : kv.substr(p + 2);
        const_index_add(pkg, nm);
    }
    generic_consts_       = std::move(s->generic_consts);
    traits_               = std::move(s->traits);
    defs_                 = std::move(s->defs);
    impls_                = std::move(s->impls);
    impls_all_            = std::move(s->impls_all);
    ++impls_gen_; ++impls_full_gen_; impls_log_.clear();
    assoc_const_impls_    = std::move(s->assoc_const_impls);
    impl_assoc_consts_    = std::move(s->impl_assoc_consts);
    blanket_impls_        = std::move(s->blanket_impls);
    metaprog_handlers_    = std::move(s->metaprog_handlers);
    metaprog_targets_     = std::move(s->metaprog_targets);
    copy_types_           = std::move(s->copy_types);
    conditional_copy_     = std::move(s->conditional_copy);
    pkg_reexports_        = std::move(s->pkg_reexports);
    pub_variant_aliases_  = std::move(s->pub_variant_aliases);
    pub_item_aliases_     = std::move(s->pub_item_aliases);
    ++reexports_gen_;
    collected_holders_    = std::move(s->collected_holders);
    trait_rels_           = std::move(s->trait_rels);
    opaque_defs_          = std::move(s->opaque_defs);
    for (auto& [k, d] : opaque_defs_) {   // an archive's opaque types, their bounds as collect registers them
        std::vector<TypeRef> args;
        for (auto& p : d.params) args.push_back(make_typevar(p));
        make_opaque_(k, std::move(args));
    }
    source_impls_         = std::move(s->source_impls);
    mappings_             = std::move(s->mappings);
    builtin_sources_seeded_ = s->builtin_sources_seeded;
    first_struct_decl_    = std::move(s->first_struct_decl);
    module_statics_       = std::move(s->module_statics);
    module_static_muts_   = std::move(s->module_static_muts);
    module_extern_statics_ = std::move(s->module_extern_statics);
    synth_field_name_pool_ = std::move(s->synth_field_name_pool);
}

// ── Canonical structural hash ──
// 2c.5.4: canonical TypeUID computation.
//
// Layout per master plan: byte 0 = kind tag, bytes 1..23 = SHA-256 trim of
// canonical structural serialization (lifetime ignored, matches types_equal),
// bytes 24..31 = reserved member-id (0 for pure types).
//
// Serialization composes sub-type UIDs (already computed bottom-up) so the
// induction "sub-uid equality ⇔ sub-types-equal" closes the same way the
// previous u64 hash did.
namespace {

inline void put_byte(std::string& s, uint8_t b) { s.push_back(char(b)); }
inline void put_u64(std::string& s, uint64_t v) {
    for (int i = 0; i < 8; ++i) { s.push_back(char(v & 0xFF)); v >>= 8; }
}
inline void put_str(std::string& s, std::string_view v) {
    put_u64(s, v.size());
    s.append(v);
}
inline void put_sub(std::string& s, const TypePoolImpl* impl, TypeRef p) {
    if (!p) { for (int i = 0; i < 32; ++i) s.push_back(0); return; }
    auto uid = impl ? impl->uid_of(p) : LogosType::TypeUID{};
    s.append(reinterpret_cast<const char*>(uid.bytes), 32);
}

LogosType::TypeUID compute_type_uid(const TypePoolImpl* impl,
                                    const LogosTypeBuilder& t) noexcept {
    std::string buf;
    buf.reserve(64);
    put_byte(buf, uint8_t(t.kind));
    using K = LogosType::Kind;
    switch (t.kind) {
    case K::Ptr:
        put_byte(buf, t.mut_ptr ? 1 : 0);
        // const_val bit 0 = `*zoned T` (F3) — a zoned raw pointer must intern
        // DISTINCTLY from a plain `*T`, else the dedup collapses them and whichever
        // is interned first wins (the `*zoned T` loses its flag intermittently,
        // by interning order). Mirrors DstRef/TraitObject hashing const_val.
        put_u64(buf, uint64_t(t.const_val.value_or(0)));
        put_sub(buf, impl, t.pointee);
        break;
    case K::Ref:
    case K::MutRef:
        // lifetime intentionally omitted — matches types_equal semantics.
        put_sub(buf, impl, t.pointee);
        break;
    case K::Array:
        put_u64(buf, t.arr_size);
        // arr_size_var carries a plain symbolic name OR a postfix-encoded
        // deferred length expression — either way a string, so `[T; N+1]` vs
        // `[T; N+2]` intern distinctly by their encoded strings.
        put_str(buf, t.arr_size_var);
        put_sub(buf, impl, t.elem);
        break;
    case K::Struct:
    case K::ZonedStruct:
        put_str(buf, t.pkg_name);
        put_str(buf, t.struct_name);
        for (auto a : t.type_args) put_sub(buf, impl, a);
        break;
    case K::Enum:
        put_str(buf, t.pkg_name);
        put_str(buf, t.enum_name);
        for (auto a : t.type_args) put_sub(buf, impl, a);
        break;
    case K::Tuple:
        for (auto e : t.tuple_elems) put_sub(buf, impl, e);
        break;
    case K::UnsizedSlice:
        put_sub(buf, impl, t.elem);
        break;
    case K::UnsizedDyn:
        put_str(buf, t.trait_name);
        for (auto a : t.type_args) put_sub(buf, impl, a);
        if (!t.pkg_name.empty()) put_str(buf, t.pkg_name);   // only when set: every other UID stays
        if (!t.gat_args.empty()) { put_byte(buf, 0xB1); for (auto g : t.gat_args) put_sub(buf, impl, g); }
        // `dyn Tr + Send` is not `dyn Tr` (the bits only when set: every other UID stays).
        if (t.const_val.value_or(0)) { put_byte(buf, 0xB2); put_u64(buf, uint64_t(*t.const_val)); }
        break;
    case K::FnPtr:
        // T2-23: ABI tag (struct_name; "" = default/Rust) is part of identity.
        put_str(buf, t.struct_name);
        for (auto p : t.closure_params) put_sub(buf, impl, p);
        put_sub(buf, impl, t.closure_ret);
        // `unsafe fn(..)` is another type (rustc); hashed only when set, so a
        // safe fn pointer keeps its UID.
        if (t.mut_ptr) put_byte(buf, 0x55);
        if (!t.enum_name.empty()) { put_byte(buf, 0x56); put_str(buf, t.enum_name); }   // C-variadic
        break;
    case K::Closure:
        for (auto p : t.closure_params) put_sub(buf, impl, p);
        put_sub(buf, impl, t.closure_ret);
        // ADR 0029 S1: a LITERAL's identity enters the UID, so two literals of
        // one signature are two types. ⚠ ONLY those bits: folding the whole
        // const_val would also split `Box<dyn Fn>` from `&dyn Fn` from
        // `&mut dyn Fn`, which is a separate (and probably correct) change and
        // not this one. The erased forms mint no identity, so they are
        // unaffected and keep the UID they have — which is what keeps every
        // written `dyn Fn*` / `|T| -> R` surface in the corpus interning as it
        // did.
        if (t.const_val) {
            uint32_t cid = uint32_t((uint64_t(*t.const_val) &
                                     TypeRef::CLOSURE_ID_MASK) >> TypeRef::CLOSURE_ID_SHIFT);
            if (cid) { put_byte(buf, uint8_t(0x43)); put_u64(buf, cid); }
        }
        // ADR 0029 S2: the CAPTURES are identity too, and not redundantly so —
        // ONE literal inside a generic fn keeps ONE literal id across every
        // instantiation, while its captures are substituted per instantiation.
        // Without this byte `|| -> i32` capturing `T=i32` and the same literal
        // capturing `T=*mut i32` would be one type, and the Send answer of the
        // first would be read off the second.
        if (!t.closure_captures.empty()) {
            put_byte(buf, uint8_t(0x45));
            for (auto c : t.closure_captures) put_sub(buf, impl, c);
        }
        // ADR 0053 N5: the parent's type arguments (one type per parent instance).
        if (!t.type_args.empty()) {
            put_byte(buf, uint8_t(0x47));
            for (auto a : t.type_args) put_sub(buf, impl, a);
        }
        break;
    case K::FnItem:
        // logos-core 1.4: distinct instantiations of the same fn must intern
        // to distinct TypeUIDs even when the FnPtr signature collapses (e.g.
        // `marker<T>() -> i32` with unused T). `struct_name` carries the
        // fn's symbol name; type_args (turbofish) further refines identity.
        put_str(buf, t.struct_name);
        for (auto a : t.type_args) put_sub(buf, impl, a);
        for (auto p : t.closure_params) put_sub(buf, impl, p);
        put_sub(buf, impl, t.closure_ret);
        break;
    case K::TaggedPtr:
        put_str(buf, t.trait_name);
        break;
    case K::ImplTrait:
        put_str(buf, t.struct_name);
        break;
    case K::TypeVar:
        put_str(buf, t.type_var_name);
        break;
    case K::ConstVar:
        // The DECLARED TYPE is part of a const-param's identity: `<const N:
        // u32>` and another decl's `<const N: i64>` must not intern to one
        // ConstVar. The name-only key made the first-pooled "N" win — every
        // later same-named const param got its pointee (value-uses of N in a
        // `<const N: u32>` fn typed i64 because stdlib iter.logos pooled its
        // own N first). Same intern-key-weaker-than-identity class as the
        // IntLit case below.
        put_str(buf, t.type_var_name);
        put_sub(buf, impl, t.pointee);
        break;
    case K::AssocType:
        // #438: the trait's package — `T::Item` of two same-named traits are
        // two projections. Empty for a node built before its trait resolved,
        // which keeps that node's UID as it was.
        put_str(buf, t.pkg_name);
        put_str(buf, t.trait_name);
        put_str(buf, t.assoc_type_name);
        put_sub(buf, impl, t.assoc_base);
        for (auto a : t.gat_args) put_sub(buf, impl, a);
        if (!t.type_args.empty()) {   // the trait's arguments
            put_byte(buf, uint8_t(0x54));
            for (auto a : t.type_args) put_sub(buf, impl, a);
        }
        break;
    case K::IntLit:
        // const_val distinguishes IntLit instances — the type pool dedupes
        // by UID, so without this two `{integer}` types with different
        // const_val would collapse and lose the value (notably breaks the
        // sizeof-pack array-size path which materialises IntLit(N) via
        // pool->alloc to feed subst_type_sema).
        // A PRESENCE bit first: a bare `{integer}` (no value) and IntLit(0)
        // are two types — value_or(0) alone interned `[T; 0]`'s bound length
        // as the valueless literal, and `N` stayed unbound.
        put_u64(buf, t.const_val.has_value() ? 1u : 0u);
        put_u64(buf, uint64_t(t.const_val.value_or(0)));
        // An integer INFERENCE VARIABLE (`?lK`, ADR 0030 S7) is its name.
        put_str(buf, t.type_var_name);
        break;
    case K::FloatLit:
        // A float inference variable (`?lK`) is its name; the bare `{float}` keeps its UID.
        if (!t.type_var_name.empty()) put_str(buf, t.type_var_name);
        break;
    case K::WStaticLit:
        // Identity = the byte-hash stashed in const_val. Without this,
        // two distinct `Foo::<@{...}>` instantiations would dedupe to the
        // same TypeRef and collapse the configuration.
        put_u64(buf, uint64_t(t.const_val.value_or(0)));
        break;
    case K::CfgSlotType:
        // Identity = (cfg-typevar-name, slot-key). Reuses type_var_name +
        // assoc_type_name as carrier fields; both must contribute or
        // distinct slots collapse to one interned TypeRef.
        put_str(buf, t.type_var_name);
        put_str(buf, t.assoc_type_name);
        break;
    default:
        break;  // primitives: kind tag alone identifies
    }

    if (impl) {
        auto it = impl->uid_memo_.find(buf);
        if (it != impl->uid_memo_.end()) return it->second;
    }
    auto sha = sha256(buf);
    LogosType::TypeUID uid{};
    uid.bytes[0] = uint8_t(t.kind);
    std::memcpy(&uid.bytes[1], sha.data(), 23);
    // bytes[24..31] left zero (reserved for future member-id / dispatch).
    if (impl) impl->uid_memo_.emplace(std::move(buf), uid);
    return uid;
}

// Hash adapter for unordered_map keying — first 8 bytes of the (already
// well-distributed) SHA-256 trim are sufficient.
struct TypeUIDHash {
    size_t operator()(const LogosType::TypeUID& u) const noexcept {
        size_t h = 0;
        std::memcpy(&h, u.bytes, sizeof(h));
        return h;
    }
};

} // namespace

// 2c.5.2b: byte-strict structural compare between a fresh builder and an
// already-interned TypeRef. Sub-types compared by ptr-equality (interning is
// bottom-up, so all sub-types in `b` are canonical and `t` was constructed
// from canonical sub-types as well). Distinguishes lifetime (borrow_check
// reads .lifetime() off the ptr), Enum type_args, and TypeVar names — fields
// types_equal collapses but consumers read directly.
namespace {

bool vec_ptr_eq(const std::vector<TypeRef>& a,
                const std::vector<TypeRef>& b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) return false;
    return true;
}

bool builder_equals_typeref(const LogosTypeBuilder& t, TypeRef r) noexcept {
    if (!r) return false;
    if (t.kind != r.kind()) return false;
    using K = LogosType::Kind;
    switch (t.kind) {
    case K::Ptr:
        return t.mut_ptr == r.mut_ptr() && t.pointee == r.pointee();
    case K::Ref:
    case K::MutRef:
        return t.pointee == r.pointee() &&
               t.lifetime == r.lifetime();
    case K::Array:
        return t.arr_size == r.arr_size() &&
               t.arr_size_var == r.arr_size_var() &&
               t.elem == r.elem();
    case K::Struct:
    case K::ZonedStruct:
        return t.struct_name == r.struct_name() &&
               t.pkg_name == r.pkg_name() &&
               vec_ptr_eq(t.type_args, r.type_args()) &&
               t.lifetime_args == r.lifetime_args();
    case K::Enum:
        return t.enum_name == r.enum_name() &&
               t.pkg_name == r.pkg_name() &&
               vec_ptr_eq(t.type_args, r.type_args()) &&
               t.lifetime_args == r.lifetime_args();
    case K::Tuple:
        return vec_ptr_eq(t.tuple_elems, r.tuple_elems());
    case K::UnsizedSlice:
        return t.elem == r.elem();
    case K::UnsizedDyn:
        return t.trait_name == r.trait_name() && t.pkg_name == r.pkg_name() &&
               t.const_val == r.const_val() &&   // `+ Send` / `+ Sync`
               t.lifetime == r.lifetime() &&   // THE REGION SLOT (`+ 'a`, 2026-09-02y)
               t.lifetime_args == r.lifetime_args() &&   // the trait's (`dyn Store<'a>`), as TraitObject's
               vec_ptr_eq(t.type_args, r.type_args()) &&
               vec_ptr_eq(t.gat_args, r.gat_args());   // `dyn P<Out = T>`'s bindings
    case K::FnPtr:
        // T2-23: extern-ABI tag participates in FnPtr identity.
        return t.struct_name == r.struct_name() &&
               t.enum_name == std::string_view(r.enum_name()) &&
               vec_ptr_eq(t.closure_params, r.closure_params()) &&
               t.closure_ret == r.closure_ret();
    case K::Closure:
        // A `dyn Fn(..)` object is a TraitObject since ADR 0052 R5b; the
        // Closure types without a literal are the signatures sema synthesises
        // from an `F: Fn*` bound or an object (`fn_object_sig_`). Their family
        // name, owning kind and region slot are identity; a
        // literal's type carries none of the three. compute_type_uid omits all three, so
        // the two stay types_equal — pool entries only, as for Slice.
        return vec_ptr_eq(t.closure_params, r.closure_params()) &&
               t.closure_ret == r.closure_ret() &&
               t.trait_name == r.trait_name() &&
               t.const_val == r.const_val() &&
               vec_ptr_eq(t.closure_captures, r.closure_captures()) &&
               vec_ptr_eq(t.type_args, r.type_args()) &&
               t.lifetime == r.lifetime();
    case K::FnItem:
        // logos-core 1.4: FnItem equality = same fn (struct_name) + same
        // type-args + same signature. Two distinct fns with the same FnPtr
        // sig get DIFFERENT FnItems; distinct instantiations of one generic
        // fn similarly differ.
        return t.struct_name == r.struct_name() &&
               vec_ptr_eq(t.type_args, r.type_args()) &&
               vec_ptr_eq(t.closure_params, r.closure_params()) &&
               t.closure_ret == r.closure_ret();
    case K::TaggedPtr:
        return t.trait_name == r.trait_name() &&
               t.lifetime == r.lifetime();     // THE REGION SLOT (2026-08-31m)
    case K::ImplTrait:
        return t.struct_name == r.struct_name();
    case K::TypeVar:
    case K::ConstVar:
        return t.type_var_name == r.type_var_name() &&
               t.const_val == r.const_val();
    case K::AssocType:
        return t.pkg_name == r.pkg_name() &&      // #438: the trait's identity
               t.trait_name == r.trait_name() &&
               t.assoc_type_name == r.assoc_type_name() &&
               t.assoc_base == r.assoc_base() &&
               vec_ptr_eq(t.gat_args, r.gat_args()) &&
               vec_ptr_eq(t.type_args, r.type_args()) &&
               t.lifetime_args == r.lifetime_args();  // B88
    case K::CfgSlotType:
        return t.type_var_name == r.type_var_name() &&
               t.assoc_type_name == r.assoc_type_name();
    case K::IntLit:   // a const value, or an inference variable's name
        return t.const_val == r.const_val() && t.type_var_name == r.type_var_name();
    case K::FloatLit:   // an inference variable's name
        return t.type_var_name == r.type_var_name();
    default:
        return true;  // primitives — kind alone is identity
    }
}

} // namespace

writ::Arena* TypePool::arena() noexcept {
    return impl_ ? &impl_->arena() : nullptr;
}
const writ::Arena* TypePool::arena() const noexcept {
    return impl_ ? &impl_->arena() : nullptr;
}
writ::Arena& TypePool::arena_or_init() {
    if (!impl_) impl_ = TypePoolImpl::make();
    return impl_->arena();
}
writ::WritCtr& TypePool::ctr_or_init() {
    if (!impl_) impl_ = TypePoolImpl::make();
    return impl_->ctr_;
}
writ::MemHolder* TypePool::holder() noexcept {
    return impl_ ? impl_->holder() : nullptr;
}
LogosType::TypeUID TypePool::uid_of(TypeRef t) const noexcept {
    return impl_ ? impl_->uid_of(t) : LogosType::TypeUID{};
}

TypeRef TypePool::find_doc_uid(uint64_t lo, uint64_t hi) const noexcept {
    if (!impl_) return TypeRef{};
    for (const auto& [uid, at] : impl_->by_uid_) {
        TypeRef t = impl_->ref_at(at);
        if (type_doc_uid(t) == lo && type_doc_uid_hi(t) == hi) return t;
    }
    return TypeRef{};
}

std::vector<TypeRef> TypePool::all_types() const {
    std::vector<TypeRef> out;
    if (!impl_) return out;
    out.reserve(impl_->by_uid_.size());
    for (const auto& [uid, at] : impl_->by_uid_) out.push_back(impl_->ref_at(at));
    return out;
}

TypeRef TypePool::find_uid(const LogosType::TypeUID& uid) const noexcept {
    if (!impl_) return TypeRef{};
    auto it = impl_->by_uid_.find(uid);
    return it == impl_->by_uid_.end() ? TypeRef{} : impl_->ref_at(it->second);
}

LogosType::TypeUID type_bucket_key(LogosType::TypeUID uid, const LogosTypeBuilder& t) {
    // The bucket key adds what builder_equals_typeref compares beyond the UID
    // (a region slot): one UID can hold thousands of `&'r [T]` regions.
    LogosType::TypeUID key = uid;
    switch (t.kind) {
    case LogosType::Kind::Ref: case LogosType::Kind::MutRef:
    case LogosType::Kind::UnsizedDyn: case LogosType::Kind::Closure:
    case LogosType::Kind::TaggedPtr:
        if (!t.lifetime.empty()) {
            const uint64_t h = writ::fnv1a_hash(t.lifetime);   // persisted in archive indexes: a fixed hash
            std::memcpy(&key.bytes[24], &h, sizeof(h));
        }
        break;
    case LogosType::Kind::Struct: case LogosType::Kind::ZonedStruct: case LogosType::Kind::Enum:
    case LogosType::Kind::AssocType:
        if (!t.lifetime_args.empty()) {
            uint64_t h = 0;
            for (auto& l : t.lifetime_args) h = h * 1099511628211ull ^ writ::fnv1a_hash(l);
            std::memcpy(&key.bytes[24], &h, sizeof(h));
        }
        break;
    default: break;
    }
    return key;
}

// ── ADR 0045 R5j: archive types are canonical ───────────────────────────────

namespace {
size_t g_type_mints = 0;   // types any pool minted itself: registration must precede the first
struct ArchiveTypeRegistry {
    std::vector<std::unique_ptr<ArchiveTypeDoc>> docs;
    std::vector<const ArchiveTypeDoc*> adopt;
    std::unordered_map<std::string, const ArchiveTypeDoc*> by_module;
};
ArchiveTypeRegistry& archive_registry() { static ArchiveTypeRegistry r; return r; }
[[noreturn]] void archive_types_ice(const std::string& why) {
    std::fprintf(stderr, "internal: ADR 0045 R5j: %s\n", why.c_str());
    std::abort();
}
void archive_types_seal();
}  // namespace

void archive_types_register(ArchiveTypeDoc d, bool adopt) {
    auto& r = archive_registry();
    if (adopt && g_type_mints)
        archive_types_ice(std::format("the types of `{}` are registered after a pool minted {} type(s)", d.module,
                                      g_type_mints));
    if (r.by_module.count(d.module)) archive_types_ice(std::format("`{}` registers its types twice", d.module));
    r.docs.push_back(std::make_unique<ArchiveTypeDoc>(std::move(d)));
    r.by_module[r.docs.back()->module] = r.docs.back().get();
    if (adopt) r.adopt.push_back(r.docs.back().get());
}
bool archive_type_adopted(const ArchiveTypeDoc* d) {
    archive_types_seal();
    return d->adopt;
}
const ArchiveTypeDoc* archive_types_find(std::string_view module) {
    auto& r = archive_registry();
    auto it = r.by_module.find(std::string(module));
    return it == r.by_module.end() ? nullptr : it->second;
}
const ArchiveTypeDoc* archive_types_of(const void* p) {
    for (auto& d : archive_registry().docs)
        if (d->arena->contains(p)) return d.get();
    return nullptr;
}
bool archive_types_adopting() { return !archive_registry().adopt.empty(); }
std::vector<std::string> archive_types_modules() {
    std::vector<std::string> r;
    for (auto& d : archive_registry().docs) r.push_back(d->module);
    return r;
}

void* archive_type_out_pre(void* ctx, const uint8_t* src, writ::DeepCopyState& st) {
    const bool map = writ::TypeTag::read_before(src).type_code() == writ::tc::TINYMAP;
    const uint64_t cat = map ? writ::schema::category_of(reinterpret_cast<const writ::TinyObjectMap*>(src)->schema_type_code())
                             : 0;
    if (const ArchiveTypeDoc* d = archive_types_of(src)) {
        if (cat != writ::schema::CAT_TYPE)
            archive_types_ice(std::format("an object of `{}` that is not a type is reachable from this compile", d->module));
        const writ::AnyVal rid = reinterpret_cast<const writ::TinyObjectMap*>(src)->get(sema_schema::TYPE_RID.code);
        auto m = writ::TinyObjectMap::create(st.arena(), 2);
        auto s = writ::ArenaString::create(st.arena(), d->module);
        if (!rid.is_pod() || !m || !s) archive_types_ice(std::format("a type of `{}` cannot be referenced", d->module));
        (*m)->set_schema_type_code(writ::schema::CAT_TYPE_IMPORT);
        writ::AnyVal sv; sv.set_ref(*s);
        if (!(*m)->put(sema_schema::type_import::MODULE.code, sv, st.arena()) ||
            !(*m)->put(sema_schema::type_import::RID.code, rid, st.arena()))
            archive_types_ice("cannot write a type reference");
        return *m;
    }
    if (ctx && cat == writ::schema::CAT_TYPE) {
        auto& o = *static_cast<ArchiveTypeOut*>(ctx);
        if (o.rid.try_emplace(src, uint32_t(o.own.size())).second) o.own.push_back(src);
    }
    return nullptr;
}

void* archive_type_in_pre(void* ctx, const uint8_t* src, writ::DeepCopyState&) {
    if (writ::TypeTag::read_before(src).type_code() != writ::tc::TINYMAP) return nullptr;
    const uint64_t cat = writ::schema::category_of(reinterpret_cast<const writ::TinyObjectMap*>(src)->schema_type_code());
    if (cat == writ::schema::CAT_TYPE_IMPORT) src = archive_type_import(src);
    else if (cat != writ::schema::CAT_TYPE) return nullptr;
    const ArchiveTypeDoc* d = archive_types_of(src);
    if (!d) archive_types_ice("a type outside every archive document");
    if (archive_type_adopted(d)) return const_cast<uint8_t*>(src);
    writ::AnyVal a; a.set_ref(src);
    return const_cast<uint8_t*>(static_cast<TypePool*>(ctx)->intern_foreign(TypeRef(d->arena, a, nullptr, d->arena_id)).addr());
}

const uint8_t* archive_type_import(const uint8_t* stub) {
    // stub -> target, per thread: the borrow check reads types on a pool (ADR 0049 R4).
    thread_local std::unordered_map<const uint8_t*, const uint8_t*> imports;
    if (auto it = imports.find(stub); it != imports.end()) return it->second;
    auto* m = reinterpret_cast<const writ::TinyObjectMap*>(stub);
    const writ::AnyVal mv = m->get(sema_schema::type_import::MODULE.code);
    const writ::AnyVal iv = m->get(sema_schema::type_import::RID.code);
    const std::string_view mod = mv.is_ref() ? mv.as_ptr<const writ::ArenaString>()->view() : std::string_view{};
    const ArchiveTypeDoc* d = archive_types_find(mod);
    if (!d || !iv.is_pod()) archive_types_ice(std::format("a type of `{}` does not resolve: its archive is not loaded", mod));
    if (const ArchiveTypeDoc* o = archive_types_of(stub); o && std::find(o->deps.begin(), o->deps.end(), mod) == o->deps.end())
        archive_types_ice(std::format("a type stub in `{}` names `{}`, which its LR_DEPS does not bind", o->module, mod));
    const int64_t rid = iv.as_value<int64_t>();
    if (rid < 0 || uint64_t(rid) >= d->types->size())
        archive_types_ice(std::format("type #{} of `{}` does not resolve: the table has {}", rid, mod, d->types->size()));
    const uint8_t* t = d->types->get(uint64_t(rid)).resolve();
    imports.emplace(stub, t);
    return t;
}

namespace {
LogosType::TypeUID stored_uid(const uint8_t* t) {
    writ::AnyVal a; a.set_ref(t);
    return TypePoolImpl::stored_uid(TypeRef(nullptr, a, nullptr));
}
// Equal but for the children's identity, which is compared by fingerprint.
bool same_type_by_uid(TypeRef a, TypeRef b) {
    const LogosTypeBuilder x = a.to_builder(), y = b.to_builder();
    auto one = [](TypeRef p, TypeRef q) { return !p == !q && (!p || stored_uid(p.addr()) == stored_uid(q.addr())); };
    auto all = [&](const std::vector<TypeRef>& p, const std::vector<TypeRef>& q) {
        if (p.size() != q.size()) return false;
        for (size_t i = 0; i < p.size(); ++i) if (!one(p[i], q[i])) return false;
        return true;
    };
    return x.kind == y.kind && x.mut_ptr == y.mut_ptr && x.lifetime == y.lifetime && x.arr_size == y.arr_size &&
           x.arr_size_var == y.arr_size_var && x.struct_name == y.struct_name && x.enum_name == y.enum_name &&
           x.pkg_name == y.pkg_name && x.lifetime_args == y.lifetime_args && x.trait_name == y.trait_name &&
           x.type_var_name == y.type_var_name && x.assoc_type_name == y.assoc_type_name &&
           x.const_val == y.const_val && one(x.pointee, y.pointee) && one(x.elem, y.elem) &&
           one(x.assoc_base, y.assoc_base) && one(x.closure_ret, y.closure_ret) && all(x.type_args, y.type_args) &&
           all(x.tuple_elems, y.tuple_elems) && all(x.closure_params, y.closure_params) &&
           all(x.closure_captures, y.closure_captures) && all(x.gat_args, y.gat_args);
}
// Once every archive is registered, in registration order: a doc is adopted unless
// it depends on a doc that is not, or shares a type with an adopted sibling (two
// archives neither of which adopted from the other); its types are then interned.
bool archive_types_clash(const ArchiveTypeDoc* a, const ArchiveTypeDoc* b) {
    if (a->types->size() > b->types->size()) std::swap(a, b);
    for (uint64_t r = 0; r < a->types->size(); ++r) {
        const uint8_t* t = a->types->get(r).resolve();
        writ::AnyVal ta; ta.set_ref(t);
        const TypeRef x(a->arena, ta, nullptr, a->arena_id);
        const LogosType::TypeUID key = type_bucket_key(stored_uid(t), x.to_builder());
        const writ::AnyVal v = b->index->get(std::string_view(reinterpret_cast<const char*>(key.bytes), sizeof(key.bytes)));
        if (!v.is_ref()) continue;
        auto same = [&](writ::AnyVal c) {
            writ::AnyVal ca; ca.set_ref(c.resolve());
            return same_type_by_uid(x, TypeRef(b->arena, ca, nullptr, b->arena_id));
        };
        if (writ::TypeTag::read_before(v.resolve()).type_code() == writ::tc::ARRAY) {
            auto* arr = v.as_ptr<const writ::ObjectArray>();
            for (uint64_t k = 0; k < arr->size(); ++k) if (same(arr->get(k))) return true;
        } else if (same(v)) {
            return true;
        }
    }
    return false;
}
void archive_types_seal() {
    static bool sealed = false;
    if (sealed) return;
    sealed = true;
    auto& r = archive_registry();
    auto lists = [](const ArchiveTypeDoc* x, const ArchiveTypeDoc* y) {
        return std::find(x->deps.begin(), x->deps.end(), y->module) != x->deps.end();
    };
    std::vector<const ArchiveTypeDoc*> kept, todo = r.adopt;
    std::unordered_set<const ArchiveTypeDoc*> done;
    for (auto& d : r.docs) if (std::find(todo.begin(), todo.end(), d.get()) == todo.end()) done.insert(d.get());
    while (!todo.empty()) {   // a doc after the docs it depends on
        auto it = std::find_if(todo.begin(), todo.end(), [&](const ArchiveTypeDoc* d) {
            return std::all_of(d->deps.begin(), d->deps.end(), [&](const std::string& m) {
                const ArchiveTypeDoc* e = archive_types_find(m);
                return !e || done.count(e);
            });
        });
        if (it == todo.end()) archive_types_ice(std::format("the archives of `{}` depend on each other", todo[0]->module));
        const ArchiveTypeDoc* d = *it;
        todo.erase(it);
        bool ok = true;
        for (auto& m : d->deps)
            if (const ArchiveTypeDoc* e = archive_types_find(m); e && !e->adopt) ok = false;
        for (size_t i = 0; ok && i < kept.size(); ++i)
            if (!lists(d, kept[i]) && !lists(kept[i], d) && archive_types_clash(kept[i], d)) ok = false;
        if (ok) { const_cast<ArchiveTypeDoc*>(d)->adopt = true; kept.push_back(d); }
        done.insert(d);
    }
    r.adopt = std::move(kept);
}

// The one archive type equal to `t` (its fingerprint and structure), or null.
TypeRef adopt_archive_type(const TypePoolImpl* impl, const LogosTypeBuilder& t, const LogosType::TypeUID& uid,
                           const LogosType::TypeUID& key) {
    archive_types_seal();
    TypeRef hit;
    const ArchiveTypeDoc* home = nullptr;
    const std::string_view kv(reinterpret_cast<const char*>(key.bytes), sizeof(key.bytes));
    for (const ArchiveTypeDoc* d : archive_registry().adopt) {
        const writ::AnyVal v = d->index->get(kv);
        if (!v.is_ref()) continue;
        auto try_one = [&](writ::AnyVal c) {
            writ::AnyVal a; a.set_ref(c.resolve());
            TypeRef cand(d->arena, a, impl);
            if (!builder_equals_typeref(t, cand)) return;
            if (home)
                archive_types_ice(std::format("type `{}` has two homes, `{}` and `{}`", type_display(cand), home->module,
                                              d->module));
            if (!(impl->uid_of(cand) == uid))
                archive_types_ice(std::format("type `{}` of `{}` has another fingerprint here", type_display(cand),
                                              d->module));
            hit = cand;
            home = d;
        };
        if (writ::TypeTag::read_before(v.resolve()).type_code() == writ::tc::ARRAY) {
            auto* arr = v.as_ptr<const writ::ObjectArray>();
            for (uint64_t i = 0; i < arr->size(); ++i) try_one(arr->get(i));
        } else {
            try_one(v);
        }
    }
    return hit;
}
}  // namespace

TypeRef TypePool::alloc(LogosTypeBuilder t) {
    if (!impl_) impl_ = TypePoolImpl::make();
    // Multi-arena IR Phase 5.B step 3: a builder can carry foreign TypeRef
    // fields (e.g. produced by subst_type when an Array's element is a
    // Struct that didn't itself need substitution). Their offsets are
    // meaningless in this pool's arena and would be written into the
    // mirror as-is by impl_->mirror(), garbling later reads. Localize
    // every child TypeRef before computing the UID + interning so the
    // resulting type is self-consistent.
    if (t.pointee     && t.pointee.is_external())     t.pointee     = intern_foreign(t.pointee);
    if (t.elem        && t.elem.is_external())        t.elem        = intern_foreign(t.elem);
    if (t.assoc_base  && t.assoc_base.is_external())  t.assoc_base  = intern_foreign(t.assoc_base);
    if (t.closure_ret && t.closure_ret.is_external()) t.closure_ret = intern_foreign(t.closure_ret);
    for (auto& a : t.type_args)      if (a && a.is_external()) a = intern_foreign(a);
    for (auto& e : t.tuple_elems)    if (e && e.is_external()) e = intern_foreign(e);
    for (auto& p : t.closure_params) if (p && p.is_external()) p = intern_foreign(p);
    for (auto& c : t.closure_captures) if (c && c.is_external()) c = intern_foreign(c);
    for (auto& g : t.gat_args)       if (g && g.is_external()) g = intern_foreign(g);

    LogosType::TypeUID uid = compute_type_uid(impl_.get(), t);
    const LogosType::TypeUID key = type_bucket_key(uid, t);
    auto& bucket = impl_->intern_buckets_[key];
    for (auto cand_ptr : bucket) {
        TypeRef cand = impl_->ref_at(cand_ptr);
        if (builder_equals_typeref(t, cand)) return cand;
    }
    if (TypeRef a = adopt_archive_type(impl_.get(), t, uid, key)) {
        impl_->uid_of_[a.addr()] = uid;
        impl_->by_uid_.emplace(uid, a.addr());
        bucket.push_back(a.addr());
        return a;
    }

    ++g_type_mints;
    auto addr = impl_->mirror(t);
    TypeRef nt = impl_->ref_at(addr);
    impl_->uid_of_[nt.addr()] = uid;
    impl_->by_uid_.emplace(uid, nt.addr());
    bucket.push_back(nt.addr());

    // Arena memory monitoring. Under MultiChunk there is no 4 GB single-chunk
    // offset ceiling any more (handles are pointers, not 32-bit offsets), so this
    // is a runaway-memory guard, not an addressing limit: warn at 3.5 GB, abort at
    // 3.9 GB of total arena usage across all chunks. The warning latches via
    // size_warned_ to avoid spamming the hot path. Override thresholds via env.
    {
        const uint64_t MB = uint64_t{1024} * 1024;
        static const uint64_t warn_at = [&] {
            const char* w = std::getenv("LOGOS_ARENA_WARN_MB");
            return w ? std::strtoull(w, nullptr, 10) * MB : 3500 * MB; }();
        static const uint64_t err_at = [&] {
            const char* e = std::getenv("LOGOS_ARENA_ERR_MB");
            return e ? std::strtoull(e, nullptr, 10) * MB : 3900 * MB; }();
        uint64_t used = impl_->arena().total_used();
        if (used > err_at) {
            std::fprintf(stderr,
                "FATAL: TypePool arena reached %llu MB (limit %llu MB) — runaway\n"
                "memory. Split the module into smaller compilation units or ship\n"
                "parts as separate `logos.module`s.\n",
                (unsigned long long)(used / MB),
                (unsigned long long)(err_at / MB));
            std::abort();
        }
        if (used > warn_at && !impl_->size_warned_) {
            std::fprintf(stderr,
                "WARNING: TypePool arena past %llu MB (current %llu MB) — high\n"
                "         memory; consider splitting the module.\n",
                (unsigned long long)(warn_at / MB),
                (unsigned long long)(used / MB));
            impl_->size_warned_ = true;
        }
    }

    return nt;
}

TypeRef TypePool::intern_foreign(TypeRef tv) {
    if (!tv || !tv.is_external()) return tv;
    // alloc() now recursively localizes every TypeRef field in the
    // builder; to_builder + alloc is enough.
    return alloc(tv.to_builder());
}

// ── TypeRef pointer-valued accessors (Phase 2c.4d.0) ───────────────────────
//
// These cross-check the mirror's AnyVal pointee offset against the source
// struct field via TypePoolImpl's inverse map. The struct field is still
// what we return; the check confirms the mirror stays consistent under
// real workloads before 2c.4d flips reads to the mirror.
namespace {

// 2c.4e.3.1: accessors source from TypeRef's fat-pointer fields directly.
//
// Phase 2.B (multi-arena IR): when the child AnyVal points at an ExternalRef
// object, dispatch through ArenaPool to the target arena. The returned
// TypeRef carries the target arena_id; pool_ defaults to nullptr (target
// arena's TypePoolImpl isn't yet wired through ArenaPool — Phase 2.C). All
// read-only accessors on TypeRef (kind, names, type_args, etc.) still work
// against the target arena's bytes; pool-dependent paths (trait dispatch
// out-of-line strings) need explicit pool plumbing — see TypeRef::pool()
// docs for the limitation.
// An ExternalRef niche (inline: arena id, object id) naming a type; ICE when it does not resolve.
TypeRef external_type_ref(writ::AnyVal av) {
    const writ::ExternalRef ref = writ::decode_external_ref(av);
    auto r = writ::resolve_external_ref(ref);
    if (!r.ok())
        archive_types_ice(std::format("an external type ref (arena {}, object {}) does not resolve", ref.aid.value,
                                      ref.oid));
    return TypeRef(&r.mem->arena(), r.offset(), /*pool=*/nullptr, ref.aid);
}

// A child whose home is another archive: the canonical type there, bound as its parent is.
TypeRef archive_import_ref(const TypeRef& self, const uint8_t* stub) {
    const uint8_t* t = archive_type_import(stub);
    const ArchiveTypeDoc* d = archive_types_of(t);
    writ::AnyVal a; a.set_ref(t);
    if (self.pool() && archive_type_adopted(d)) return TypeRef(d->arena, a, self.pool());
    return TypeRef(d->arena, a, nullptr, d->arena_id);
}

TypeRef ptr_via_mirror(const TypeRef& self, sema_schema::Key key) {
    if (!self) return {};
    auto av = self.mirror()->get(key.code);
    if (av.is_null()) return {};

    // Single-arena fast path: AnyVal points at a normal mirror node in the
    // same arena. This branch covers ~100% of current single-arena work.
    if (!writ::is_external_ref_av(av)) [[likely]] {
        if (archive_type_deref(av.resolve()) != av.resolve()) return archive_import_ref(self, av.resolve());
        if (self.pool()) return TypeRef(self.arena(), av, self.pool());   // the child lies in the parent's arena
        // Self is already cross-arena (pool=nullptr). Chain into the same
        // foreign arena: same arena bytes, same arena_id, no local pool.
        // Phase 5.B step 3: needed so subst_type can chase pointee/elem on a
        // TypeRef whose root came from a foreign mirror.
        return TypeRef(self.arena(), av,
                       /*pool=*/nullptr, self.arena_id());
    }

    // Cross-arena dispatch: AnyVal points at an ExternalRef object; resolve
    // via global ArenaPool. Returned TypeRef has pool_ = nullptr — caller
    // gets read-only access; further pool-dependent accessors degrade
    // gracefully (return null StringView etc.).
    return external_type_ref(av);
}

}  // namespace

TypeRef TypeRef::pointee()     const noexcept { return ptr_via_mirror(*this, sema_schema::POINTEE);     }
TypeRef TypeRef::elem()        const noexcept { return ptr_via_mirror(*this, sema_schema::ELEM);        }
TypeRef TypeRef::assoc_base()  const noexcept { return ptr_via_mirror(*this, sema_schema::ASSOC_BASE);  }
TypeRef TypeRef::closure_ret() const noexcept { return ptr_via_mirror(*this, sema_schema::CLOSURE_RET); }

// String accessors return realloc-safe owning views. The MemHolder is reached
// via pool_ for local TypeRefs; for cross-arena TypeRefs (pool_ == nullptr,
// arena_id_ valid) it is looked up from the global ArenaPool. Both paths
// yield a working StringView; only fully synthetic TypeRefs (no pool, no
// arena_id) degrade to a null view.
namespace {
writ::MemHolder* holder_for(const TypeRef& self) noexcept {
    if (self.pool()) return self.pool()->holder();
    if (self.arena_id().is_valid()) {
        return writ::global_arena_pool().get(self.arena_id());
    }
    if (archive_types_of(self.addr())) archive_types_ice("an archive type is bound to no pool");
    return nullptr;
}
writ::StringView ostr_via_mirror(const TypeRef& self,
                                    sema_schema::Key key) noexcept {
    if (!self) return {};
    auto* holder = holder_for(self);
    if (!holder) return {};
    auto av = self.mirror()->get(key.code);
    if (av.is_null()) return {};
    return writ::StringView(av, holder);
}
} // namespace

writ::StringView TypeRef::lifetime()        const noexcept { return ostr_via_mirror(*this, sema_schema::LIFETIME);        }
writ::StringView TypeRef::struct_name()     const noexcept { return ostr_via_mirror(*this, sema_schema::STRUCT_NAME);     }
writ::StringView TypeRef::enum_name()       const noexcept { return ostr_via_mirror(*this, sema_schema::ENUM_NAME);       }
bool TypeRef::c_variadic() const noexcept {
    return kind() == LogosType::Kind::FnPtr && std::string_view(enum_name()) == C_VARIADIC_MARK;
}
writ::StringView TypeRef::pkg_name()        const noexcept { return ostr_via_mirror(*this, sema_schema::PKG_NAME);        }
writ::StringView TypeRef::trait_name()      const noexcept { return ostr_via_mirror(*this, sema_schema::TRAIT_NAME);      }
writ::StringView TypeRef::type_var_name()   const noexcept { return ostr_via_mirror(*this, sema_schema::TYPE_VAR_NAME);   }
writ::StringView TypeRef::assoc_type_name() const noexcept { return ostr_via_mirror(*this, sema_schema::ASSOC_TYPE_NAME); }
writ::StringView TypeRef::arr_size_var()    const noexcept { return ostr_via_mirror(*this, sema_schema::ARR_SIZE_VAR);    }

// 2c.4e.3.0/.1: vector accessors via mirror ObjectArray, sourced from
// TypeRef's base/off/pool fat pointer.
//
// Phase 5.B step 3: cross-arena TypeRefs (pool=nullptr, arena_id valid) chain
// element types into the same foreign arena instead of crashing on
// pool()->ref(). Elements stay non-pool-bound; downstream read accessors
// keep working (kind, names, type_args via the arena_id fallback in
// holder_for).
namespace {
std::vector<TypeRef> type_vec_via_mirror(const TypeRef& self,
                                          sema_schema::Key key) {
    std::vector<TypeRef> result;
    if (!self) return result;
    auto av = self.mirror()->get(key.code);
    if (av.is_null()) return result;
    auto* arr = av.as_ptr<const writ::ObjectArray>();
    result.reserve(arr->size());
    for (uint64_t i = 0; i < arr->size(); ++i) {
        auto e = const_cast<writ::ObjectArray*>(arr)->get(i);
        // Phase 2.B: a vec ELEMENT can itself be a cross-arena ExternalRef
        // (e.g. a `dyn Trait<CFG>` type-arg where CFG is a WritStatic const
        // interned in another arena). Resolve it through the global ArenaPool
        // exactly like ptr_via_mirror — WITHOUT this, the element was built as
        // `TypeRef(self.arena(), <external-ref AnyVal>, …)`, a malformed ref
        // (wrong/null arena) that segfaults the moment kind()/to_builder reads
        // its mirror (mono interning `Arc<dyn Trait<const>>` hit exactly this).
        if (writ::is_external_ref_av(e)) {
            result.push_back(external_type_ref(e));
        } else if (e.is_ref() && archive_type_deref(e.resolve()) != e.resolve()) {
            result.push_back(archive_import_ref(self, e.resolve()));
        } else if (self.pool()) {
            result.push_back(TypeRef(self.arena(), e, self.pool()));
        } else {
            result.push_back(TypeRef(self.arena(), e,
                                     /*pool=*/nullptr, self.arena_id()));
        }
    }
    return result;
}
std::vector<std::string> string_vec_via_mirror(const TypeRef& self,
                                                sema_schema::Key key) {
    std::vector<std::string> result;
    if (!self) return result;
    auto av = self.mirror()->get(key.code);
    if (av.is_null()) return result;
    auto* arr = av.as_ptr<const writ::ObjectArray>();
    result.reserve(arr->size());
    for (uint64_t i = 0; i < arr->size(); ++i) {
        auto e = const_cast<writ::ObjectArray*>(arr)->get(i);
        auto* s = e.as_ptr<const writ::ArenaString>();
        result.emplace_back(s->view());
    }
    return result;
}
}  // namespace

std::vector<TypeRef> TypeRef::type_args()      const noexcept { return type_vec_via_mirror(*this, sema_schema::TYPE_ARGS); }
std::vector<TypeRef> TypeRef::tuple_elems()    const noexcept { return type_vec_via_mirror(*this, sema_schema::TUPLE_ELEMS); }
std::vector<TypeRef> TypeRef::closure_params() const noexcept { return type_vec_via_mirror(*this, sema_schema::CLOSURE_PARAMS); }
std::vector<TypeRef> TypeRef::closure_captures() const noexcept { return type_vec_via_mirror(*this, sema_schema::CLOSURE_CAPTURES); }
std::vector<TypeRef> TypeRef::gat_args()       const noexcept { return type_vec_via_mirror(*this, sema_schema::GAT_ARGS); }
std::vector<std::string> TypeRef::lifetime_args()  const noexcept { return string_vec_via_mirror(*this, sema_schema::LIFETIME_ARGS); }

// Reconstruct a LogosTypeBuilder from a TypeRef by reading every field
// through the mirror accessors. Callers use this when they want to
// copy-and-mutate an interned type (e.g. mono substitution).
LogosTypeBuilder TypeRef::to_builder() const {
    LogosTypeBuilder b;
    if (!*this) return b;
    b.kind            = kind();
    b.mut_ptr         = mut_ptr();
    b.pointee         = pointee();
    b.lifetime        = std::string(lifetime());
    b.elem            = elem();
    b.arr_size        = arr_size();
    b.arr_size_var    = std::string(arr_size_var());
    b.struct_name     = std::string(struct_name());
    b.enum_name       = std::string(enum_name());
    b.pkg_name        = std::string(pkg_name());
    b.type_args       = type_args();
    b.lifetime_args   = lifetime_args();
    b.tuple_elems     = tuple_elems();
    b.closure_params  = closure_params();
    b.closure_captures = closure_captures();
    b.closure_ret     = closure_ret();
    b.trait_name      = std::string(trait_name());
    b.type_var_name   = std::string(type_var_name());
    b.assoc_base      = assoc_base();
    b.assoc_type_name = std::string(assoc_type_name());
    b.gat_args        = gat_args();
    b.const_val       = const_val();
    return b;
}

namespace la = ast;
using writ::TinyMapView;
using writ::ArrayView;
using writ::StringView;
using writ::AnyVal;
using writ::MemHolder;

// ── types_equal ─────────────────────────────────────────────────────────────

// 2c.5.3: post-interning, types_equal collapses to ptr-or-hash compare.
//
// Invariant after 2c.5.2b: every LogosType* comes from the interned pool;
// two distinct ptrs are byte-strict different. Hash buckets can only hold
// distinct ptrs that differ in fields types_equal ignores (lifetime, pkg_name,
// lifetime_args, const_val). Therefore within the pool:
//   hash_eq ⇒ types_equal   (and ptr_eq trivially ⇒ types_equal).
//
// Sub-types are interned bottom-up so sub-hash equality ⇒ sub-types-equal,
// closing the inductive step for Closure/FnPtr/Ref/etc.
bool types_equal(TypeRef a, TypeRef b) noexcept {
    if (!a || !b) return false;
    if (a == b) return true;
    auto* pa = a.pool();
    auto* pb = b.pool();
    if (!pa || pa != pb) return false;
    return pa->uid_of(a) == pa->uid_of(b);
}

// ── Generic struct name helpers ───────────────────────────────────────────────

static std::string mangle_type_for_name(TypeRef t);

// G149-6: when set (only during a fn-ptr-impl method's signature mangling),
// a fn-pointer type mangles to its arity-only `$fnptr$<n>` form so the symbol
// is stable across the impl's TypeVars A,B,C. Toggled by function_signature_key.
static bool g_mangle_erase_fnptr = false;

// Set only inside type_str_regions_erased / TypeStrRegionsErased: every FREE
// region prints elided. A fn pointer's bound region stays (Rust's erasure keeps
// late-bound regions: `for<'a> fn(&'a T)` is not `fn(&'static T)`).
static thread_local bool g_type_str_erase_regions = false;
// type_display: the user-facing rendering — `()` for the unit type, which the
// name form spells `void` (an impl key, a symbol-name component).
static thread_local bool g_type_str_display = false;
static std::mutex g_fn_item_names_mu;
static std::unordered_map<std::string, std::pair<std::string, std::string>> g_fn_item_names;   // symbol -> source name, ABI
void note_fn_item_name(const std::string& symbol, std::string name, std::string abi) {
    std::lock_guard<std::mutex> lk(g_fn_item_names_mu);
    g_fn_item_names.try_emplace(symbol, std::move(name), std::move(abi));
}
std::string fn_item_abi(std::string_view symbol) {
    std::lock_guard<std::mutex> lk(g_fn_item_names_mu);
    auto it = g_fn_item_names.find(std::string(symbol));
    return it == g_fn_item_names.end() ? std::string() : it->second.second;
}
// The recorded name; else the symbol's own: past the package (`pkg$`), before the signature (`__f__` / `__g__`).
static std::string fn_item_source_name_(std::string_view sym, std::string* abi = nullptr) {
    {
        std::lock_guard<std::mutex> lk(g_fn_item_names_mu);
        if (auto it = g_fn_item_names.find(std::string(sym)); it != g_fn_item_names.end()) {
            if (abi) *abi = it->second.second;
            return it->second.first;
        }
    }
    if (auto d = sym.rfind('$'); d != std::string_view::npos) sym.remove_prefix(d + 1);
    for (std::string_view tag : {"__f__", "__g__"})
        if (auto p = sym.find(tag); p != std::string_view::npos) sym = sym.substr(0, p);
    return std::string(sym);
}
std::string op_trait_unimpl(std::string_view op, TypeRef l, TypeRef r, bool assign) {
    const std::string L = type_display(l), R = type_display(r), a = assign ? "-assign" : "";
    if (op == "+") return std::format("cannot add{} `{}` to `{}`", a, R, L);
    if (op == "-") return std::format("cannot subtract{} `{}` from `{}`", a, R, L);
    if (op == "*") return std::format("cannot multiply{} `{}` by `{}`", a, L, R);
    if (op == "/") return std::format("cannot divide{} `{}` by `{}`", a, L, R);
    if (op == "%")
        return std::format("cannot calculate {}the remainder of `{}` divided by `{}`", assign ? "and assign " : "", L, R);
    return std::format("no implementation for `{} {}{} {}`", L, op, assign ? "=" : "", R);
}
// rustc prints a generic struct without its trailing arguments that equal their declared defaults (`Box<T>`,
// not `Box<T, Global>`): sema installs the reader of the declarations for its phase.
static thread_local const std::function<size_t(TypeRef)>* g_display_arity = nullptr;
const std::function<size_t(TypeRef)>* set_display_arity(const std::function<size_t(TypeRef)>* f) {
    auto prev = g_display_arity;
    g_display_arity = f;
    return prev;
}
// ADR 0060 Q5: a type document names a nominal type by its qualified path, as written code spells a
// qualified type in type position (`logos.lang.cmp.Reverse<i32>`); Rust's `std::any::type_name` precedent.
static thread_local bool g_type_str_qualified = false;
static std::string nominal_name_(TypeRef t, std::string_view name) {
    if (!g_type_str_qualified) return std::string(name);
    std::string bare(name);
    if (auto cut = bare.find_last_of(".:"); cut != std::string::npos) bare.erase(0, cut + 1);
    const std::string_view pkg = t.pkg_name();
    return pkg.empty() ? bare : std::string(pkg) + "." + bare;
}
std::string type_doc_name(TypeRef t) {
    const bool saved = g_type_str_qualified;
    g_type_str_qualified = true;
    std::string s = type_display(t, /*source_form=*/true);
    g_type_str_qualified = saved;
    return s;
}
std::string type_display(TypeRef t, bool source_form) {
    const bool saved = g_type_str_display;
    g_type_str_display = true;
    std::string s = type_str(t, source_form);
    g_type_str_display = saved;
    return s;
}

TypeStrRegionsErased::TypeStrRegionsErased() : saved_(g_type_str_erase_regions) {
    g_type_str_erase_regions = true;
}
TypeStrRegionsErased::~TypeStrRegionsErased() { g_type_str_erase_regions = saved_; }

// ── Type module-qualification (same-pkg-same-name coexistence) ───────────────
//
// Two modules can each declare the same `pkg::Type` (one per module — unique
// within a module). Their *separately compiled* archives must not collide at
// link, so every type-keyed symbol (generic mono instances, drop glue, vtables,
// the type's own type_id helper) embeds the type's owning module_id.
//
// concrete_struct_name is a free function shared by sema/mono/mlir, so the
// current phase's pkg→module map is threaded via a thread_local pointer (the
// SAME map function-symbol mangling rides — proven populated for stdlib in
// normal compiles). stdlib packages (`logos.*`) are globally unique and never
// coexist, so they are NOT qualified → zero stdlib mangling churn. An empty map
// (plain non-module compiles) likewise yields no suffix → byte-identical output.
thread_local const std::unordered_map<std::string, std::string>* g_type_pkg_module_ids = nullptr;
// Stage E: the ObjectMapRef backing (mono/mlir install the LProgram's heap-free
// pkg_module_ids). Exactly one of the two thread_locals is non-null at a time.
thread_local const lir_view::ObjectMapRef* g_type_pkg_module_ids_ref = nullptr;

void set_type_module_map(const std::unordered_map<std::string, std::string>* m) {
    g_type_pkg_module_ids = m;
}
const std::unordered_map<std::string, std::string>* get_type_module_map() {
    return g_type_pkg_module_ids;
}
void set_type_module_map_ref(const lir_view::ObjectMapRef* m) {
    g_type_pkg_module_ids_ref = m;
}
const lir_view::ObjectMapRef* get_type_module_map_ref() {
    return g_type_pkg_module_ids_ref;
}

// ADR 0030 L0 — the active phase's lang-item table (lang → "pkg::Name"):
// sema fills LProgram::lang_items after collection, mono carries it, and each
// phase installs it (LangItemsScope).
thread_local const lir_view::ObjectMapRef* g_lang_items = nullptr;
const lir_view::ObjectMapRef* set_lang_items(const lir_view::ObjectMapRef* m) {
    auto prev = g_lang_items;
    g_lang_items = m;
    return prev;
}
std::string_view lang_item_identity(std::string_view lang) {
    return g_lang_items ? g_lang_items->get_str(lang) : std::string_view{};
}
std::optional<bool> trait_object_auto(TypeRef t, std::string_view tr, bool sup_send, bool sup_sync) {
    using K = LogosType::Kind;
    if (!t || t.kind() != K::UnsizedDyn) return std::nullopt;   // a pointer to it is the pointer's rule
    if (tr != "Send" && tr != "Sync") return false;   // `Fst`, `Unpin`: bare `dyn Tr` is neither
    const bool send = t.trait_requires_send() || sup_send, sync = t.trait_requires_sync() || sup_sync;
    return tr == "Send" ? send : sync;
}
bool unsize_changed_arg(TypeRef tgt, TypeRef src, TypeRef& dyn_out, TypeRef& sized_out) {
    using K = LogosType::Kind;
    if (!tgt || !src) return false;
    auto ta = tgt.type_args(), sa = src.type_args();
    if (ta.size() != sa.size()) return false;
    for (size_t i = 0; i < ta.size(); ++i) {
        TypeRef t = ta[i], c = sa[i];
        if (!t || !c) continue;
        const TypeRef tp = dyn_pointee_of(t);
        const bool t_dyn = tp || t.kind() == K::UnsizedDyn;
        const bool c_dyn = dyn_pointee_of(c) || c.kind() == K::UnsizedDyn;
        if (t_dyn && !c_dyn) {   // `Cell<&S>` to `Cell<&dyn Tr>`: a pointer argument unsizes its pointee
            const bool ptr = tp && c.pointee() &&
                             (c.kind() == K::Ref || c.kind() == K::MutRef || c.kind() == K::Ptr);
            dyn_out = tp ? tp : t;
            sized_out = ptr ? c.pointee() : c;
            return true;
        }
        if ((t.kind() == K::Struct || t.kind() == K::ZonedStruct) && t.kind() == c.kind() &&
            t.struct_name() == c.struct_name() && unsize_changed_arg(t, c, dyn_out, sized_out))
            return true;
    }
    return false;
}

TypeRef object_binding(TypeRef obj, std::string_view name) {
    if (!obj) return {};
    const std::string_view names = obj.assoc_type_name();
    size_t pos = 0;
    for (TypeRef v : obj.gat_args()) {
        if (pos > names.size()) break;
        const size_t c = std::min(names.find(',', pos), names.size());
        if (names.substr(pos, c - pos) == name) return v;
        pos = c + 1;
    }
    return {};
}

bool type_is_lang_item(TypeRef t, std::string_view lang) {
    if (!t || !g_lang_items) return false;
    const auto k = t.kind();
    std::string_view name;
    if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct) name = t.struct_name();
    else if (k == LogosType::Kind::Enum) name = t.enum_name();
    else return false;
    const std::string_view v = g_lang_items->get_str(lang);
    const auto p = v.rfind("::");
    if (p == std::string_view::npos || name != v.substr(p + 2)) return false;
    // A package-less TypeRef (a generic substitution, a mono instance) matches
    // on the name alone — narrow-only, as the spelled tests were.
    const std::string_view tp = t.pkg_name();
    return tp.empty() || tp == v.substr(0, p);
}

// ADR 0047 D1: the one reading of the handle bits (see HandleKind).
HandleKind TypeRef::handle_kind() const noexcept {
    using K = LogosType::Kind;
    using F = HandleKind::Form;
    HandleKind h;
    if (!*this) return h;
    const K k = kind();
    TypeRef obj = *this;
    if (k == K::Struct && (is_box(*this) || type_is_lang_item(*this, "rc") || type_is_lang_item(*this, "arc"))) {
        auto ta = type_args();
        if (ta.empty() || !ta[0] || ta[0].kind() != K::UnsizedDyn) return h;
        h.smart = true;
        obj = ta[0];
        h.form = is_box(*this) ? F::OwnBox : type_is_lang_item(*this, "rc") ? F::OwnRc : F::OwnArc;
    } else if (TypeRef p = dyn_pointee_of(*this)) {   // ADR 0055 D1: `&dyn`, `&mut dyn`, `*const dyn`, `*mut dyn`
        obj = p;
        h.form = k == K::Ptr ? F::Raw : k == K::MutRef ? F::RefMut : F::Ref;
    } else if (k != K::UnsizedDyn) {
        return h;
    }
    const uint64_t cv = uint64_t(obj.const_val().value_or(0));
    h.object = obj;
    h.mut = h.form == F::RefMut || (h.form == F::Raw && mut_ptr());
    if (g_lang_items) {
        const std::string_view tp = obj.pkg_name(), tn = obj.trait_name();
        const char* fam[3] = {"fn", "fn_mut", "fn_once"};
        for (int i = 0; i < 3; ++i) {
            const std::string_view v = g_lang_items->get_str(fam[i]);
            const auto p = v.rfind("::");
            if (p != std::string_view::npos && tn == v.substr(p + 2) && (tp.empty() || tp == v.substr(0, p)))
                h.fn = FnFamily(i + 1);
        }
    }
    h.send = (cv >> 8) & 1u;
    h.sync = (cv >> 9) & 1u;
    if (k == K::UnsizedDyn && !h.smart && obj == *this) h.form = F::Pointee;
    return h;
}

// G156-1 — the active phase's ambiguous-type-name set (bare names declared in
// ≥2 distinct packages). Null disables the type-arg tag (legacy mangle). Each
// phase (sema/mono/mlir) builds its OWN set from the same transitive universe
// and installs it here; TypeModuleScope save/restores the pointer.


// The owning module_id for a package, from whichever pkg→module map backing is
// active (sema's C++ map or mono/mlir's ObjectMapRef). Empty ⇒ no map / package
// not owned by a module (plain single-package compile).
static std::string_view pkg_owning_module_id(std::string_view pkg) {
    if (g_type_pkg_module_ids_ref) return g_type_pkg_module_ids_ref->get_str(pkg);
    if (g_type_pkg_module_ids) {
        auto it = g_type_pkg_module_ids->find(std::string(pkg));
        if (it != g_type_pkg_module_ids->end()) return it->second;
    }
    return {};
}

// G156-1 — the CANONICAL package-fingerprint suffix for a type's mangled
// identity. THE fix for the pkg-less cross-package mangling ODR class: two
// same-named types in DIFFERENT packages (`logos.std.io.fs.DirEntry` vs
// `logos.mem.bt.memstore.DirEntry`, or two packages of one module) otherwise
// collapse to the SAME `concrete_struct_name` → ONE struct-def / layout →
// generic instances (`Vec$G1$DirEntry`) and element layout both alias, and the
// linker silently picks one (the landmine behind fs_meta, fe44e493).
//
// ONE mechanism, applied at the IDENTITY site: every producer/consumer of a
// struct/enum mangled name routes through here (concrete_struct_name,
// concrete_struct_name_raw, the enum/DstRef type-arg cases, mlir_gen's
// all_struct_defs_ registration). So the struct DEFINITION, its methods, drop
// glue, vtable keys, field-layout lookups, AND every type-arg reference share
// ONE package-distinct spelling → def==use by construction, and type-arg symbol
// distinctness falls out for free (no separate type-arg tag needed).
//
// Fires ONLY for names in the ambiguous-set (a bare name declared in ≥2 distinct
// packages across the build's full transitive universe). A uniquely-named type
// (≈ all of stdlib) takes the legacy path → byte-identical mangle, so the abi
// and the symbol-set-sensitive metaprog-JIT archive load are perturbed only at
// genuine collisions. The set is byte-identical at every mangle phase
// (sema/mono/mlir, carried via LProgram) so def==use within a build.
//
// For an ambiguous name we fold BOTH the owning module_id AND the full package
// path (module_id is per-TIER for stdlib — one `logos-mem` spans many packages —
// so it alone can't separate two packages of a tier), stdlib INCLUDED. Encoding
// "$M<16-hex>": a single `$`-free token so the suffix strippers (mlir_gen_dyn
// vtable bare-key, mono_clone strip_mtags) still cut at the next `$`.
//
// Uniquely-named legacy path: stdlib (`logos.*`) is globally unique by name → no
// suffix; a non-stdlib module type takes the plain "$M<module_id>" coexistence
// suffix (same-package-across-separately-compiled-modules distinctness).
// ADR 0030 S9 row 8 step H (transition switch, deleted when it is the only
// rule): LOGOS_FOLD_ALL folds the declaring package into every nominal type's
// spelling, independent of which names the program finds ambiguous.
static std::string pkg_fold_code(std::string_view pkg) {
    std::string_view mid = pkg_owning_module_id(pkg);
    uint64_t h = 1469598103934665603ull;           // FNV-1a 64 offset basis
    auto mix = [&h](std::string_view s) {
        for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }  // FNV prime
    };
    if (!mid.empty() && !(pkg.size() >= 6 && pkg.substr(0, 6) == "logos.")) {
        mix(mid);
        mix(std::string_view("\x1f", 1));
    }
    mix(pkg);
    std::string out = "$M0000000000000000";   // "$M%016llx", without snprintf on the hot path
    for (int i = 17; i >= 2; --i, h >>= 4) out[i] = "0123456789abcdef"[h & 0xF];
    return out;
}

// Walk a type tree and append a "<name>$M<module_id>" tag for EVERY nominal
// (struct/enum) node that belongs to a non-stdlib module. Recurses through
// every composite child (ptr/ref/array/slice/tuple/generic-args/closure) so
// a nested module type — e.g. the `Widget` in `Box<pkg::Widget>` — still
// contributes its module identity even when the outer type is stdlib.
static void collect_module_tags_(TypeRef t, std::string& out) {
    if (!t) return;
    switch (t.kind()) {
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct: {
        std::string suf = type_module_suffix(t.struct_name(), t.pkg_name());
        if (!suf.empty()) { out += "|"; out += std::string(t.struct_name()); out += suf; }
        break;
    }
    case LogosType::Kind::Enum: {
        std::string suf = type_module_suffix(t.enum_name(), t.pkg_name());
        if (!suf.empty()) { out += "|"; out += std::string(t.enum_name()); out += suf; }
        break;
    }
    default: break;
    }
    if (t.pointee())     collect_module_tags_(t.pointee(), out);
    if (t.elem())        collect_module_tags_(t.elem(), out);
    for (auto a : t.type_args())     collect_module_tags_(a, out);
    for (auto e : t.tuple_elems())   collect_module_tags_(e, out);
    for (auto p : t.closure_params()) collect_module_tags_(p, out);
    if (t.closure_ret()) collect_module_tags_(t.closure_ret(), out);
}

// Canonical type-identity STRING for nominal runtime UID hashing
// (`type_uid::<T>()` → Any / type_id / quote_ty reification). It is type_str
// PLUS a module fingerprint: every non-stdlib MODULE type anywhere in the
// tree contributes a "<name>$M<module_id>" tag, so two modules' same-named
// `pkg::Type` (incl. when nested, e.g. `Box<pkg::Widget>`) hash to DISTINCT
// runtime UIDs and cross-module Any/downcast can't confuse them (Cat C
// coexistence). stdlib (`logos.*`) + no-module compiles ⇒ no tags ⇒
// byte-identical to type_str (UIDs unchanged).
std::string type_id_canon(TypeRef t) {
    std::string s = type_str(t);
    collect_module_tags_(t, s);
    return s;
}
// ADR 0060 R6 S0: the uid a type document carries (key 1) is the program's nominal TypeId uid, the one
// `type_of::<T>().uid()`, TypeId and Writ schema codes carry, not the type pool's structural uid.
uint64_t type_doc_uid(TypeRef t) { return t ? type_hash_64bit(type_hash_23(type_id_canon(t))) : 0; }
uint64_t type_doc_uid_hi(TypeRef t) { return t ? type_hash_hi64(type_hash_23(type_id_canon(t))) : 0; }

std::string type_module_suffix(std::string_view /*name*/, std::string_view pkg) {
    // ADR 0030 S9b: the declaring package folds into every nominal type's
    // spelling (Rust's crate disambiguator) — the rule, for every name.
    return pkg.empty() ? std::string{} : pkg_fold_code(pkg);
}

// #58 — THE TYPE-ARGUMENT HALF of the ambiguous-name fold, and ONLY that half.
//
// `type_module_suffix` above declines for an ambiguous name whose package has
// no owning module_id — which, in a PLAIN compile (one source file straight to
// `logosc`, no `--emit-module`), is the USER's own package. That decline is
// deliberate and must stay: the suffix is part of a nominal type's IDENTITY,
// and identity is minted in `collect_impl` (concrete-specialisation impl
// targets) BEFORE `set_ambiguous_type_names` is installed — the set is BUILT
// from what collect registered. Folding there would spell the impl target
// unfolded and the call site folded, and def != use. MEASURED, by trying it:
// `impl Header<i64> { fn weight(..) }` in a package with no module_id became
// "'Header$M05bf4536d7351c91$G1$i64' has no method 'weight'", and the
// `Box`/`Rc`/`Arc` lang-item shapes lost their receiver type entirely.
//
// But a GENERIC INSTANCE NAME is not an identity minted in collect — it is a
// SYMBOL minted in mono/lower, on both the definition and the use side, always
// after the set is installed. And it is the side that COLLIDES: a user
// `Vec<test.ExprBlob>` mangled to the bare `Vec$G1$ExprBlob`, which is a symbol
// DEFINED in liblogos-mem.a (the stdlib's prebuilt
// `Vec<logos.std.compiler.metaprog.ExprBlob>`), so `is_binary_skip` elided the
// user's instance body and every call bound to an 8-byte element stride
// instead of 16.
//
// So: fold the package fingerprint into the type-ARG spelling, and leave the
// nominal type's own identity alone. Fires ONLY where type_module_suffix has
// already declined (returns empty) AND the name is ambiguous — a uniquely-named
// type, and every type in a package that HAS a module_id, is byte-identical to
// before, so the archived symbol set and the abi are untouched
// (`scripts/abi-check.sh`: ADDED 0, ABI-PRESERVING).

// `impl … for [E; N]` keys: `$array$<E>$<N>`. E is spelled with every type
// parameter as `_` (a bare parameter is `T`, `Head<T>` is `Head<_>`,
// `Option<Vec<T>>` is `Option<Vec<_>>`), N as `N` when it is a const
// parameter. A concrete array is looked up under every GENERALIZATION of its
// element — each subtree that an impl could have left generic, replaced by `_`
// — most specific first, so one rule covers `[i64; 3]`, `[T; N]`, `[Option<T>;
// N]` and deeper; the impl's parameters then bind by unification.
static std::string array_elem_pattern_spelling(TypeRef t, int d) {
    if (!t || d > 8) return {};
    auto k = TypeRef(t).kind();
    if (k == LogosType::Kind::TypeVar) return "_";
    if (k == LogosType::Kind::ConstVar || k == LogosType::Kind::AssocType ||
        k == LogosType::Kind::Error) return {};
    if ((k == LogosType::Kind::Struct || k == LogosType::Kind::Enum) && !TypeRef(t).type_args().empty()) {
        std::string r = std::string(k == LogosType::Kind::Enum ? TypeRef(t).enum_name() : TypeRef(t).struct_name()) + "<";
        bool first = true;
        for (auto a : TypeRef(t).type_args()) {
            auto sa = array_elem_pattern_spelling(a, d + 1);
            if (sa.empty()) return {};
            r += first ? "" : ",";
            r += sa;
            first = false;
        }
        return r + ">";
    }
    // Any other shape is keyed only when it is fully concrete.
    std::function<bool(TypeRef, int)> open = [&](TypeRef x, int dd) -> bool {
        if (!x || dd > 16) return false;
        auto kk = TypeRef(x).kind();
        if (kk == LogosType::Kind::TypeVar || kk == LogosType::Kind::ConstVar ||
            kk == LogosType::Kind::AssocType || kk == LogosType::Kind::Error) return true;
        if (open(TypeRef(x).pointee(), dd + 1) || open(TypeRef(x).elem(), dd + 1)) return true;
        for (auto y : TypeRef(x).type_args()) if (open(y, dd + 1)) return true;
        for (auto y : TypeRef(x).tuple_elems()) if (open(y, dd + 1)) return true;
        return false;
    };
    return open(t, 0) ? std::string() : type_str(t);
}

// Every generalization of a concrete element, most specific first.
static void array_elem_generalizations(TypeRef t, int d, std::vector<std::string>& out) {
    out.clear();
    if (!t || d > 8) { out.push_back("_"); return; }
    auto k = TypeRef(t).kind();
    if ((k == LogosType::Kind::Struct || k == LogosType::Kind::Enum) && !TypeRef(t).type_args().empty()) {
        std::string head = std::string(k == LogosType::Kind::Enum ? TypeRef(t).enum_name() : TypeRef(t).struct_name());
        std::vector<std::string> combos{""};
        bool first = true;
        for (auto a : TypeRef(t).type_args()) {
            std::vector<std::string> ga;
            array_elem_generalizations(a, d + 1, ga);
            std::vector<std::string> next;
            for (auto& c : combos)
                for (auto& g : ga) {
                    if (next.size() >= 64) break;     // bounded: deep elements keep the specific end
                    next.push_back(c + (first ? "" : ",") + g);
                }
            combos = std::move(next);
            first = false;
        }
        // Most specific first: fewer `_` wins.
        std::stable_sort(combos.begin(), combos.end(), [](const std::string& x, const std::string& y) {
            return std::count(x.begin(), x.end(), '_') < std::count(y.begin(), y.end(), '_');
        });
        for (auto& c : combos) out.push_back(head + "<" + c + ">");
    } else {
        out.push_back(type_str(t));
    }
    out.push_back("_");
}

std::string array_impl_target_key(TypeRef pattern) {
    if (!pattern || TypeRef(pattern).kind() != LogosType::Kind::Array) return {};
    std::string e = array_elem_pattern_spelling(TypeRef(pattern).elem(), 0);
    if (e.empty()) return {};
    if (e == "_") e = "T";
    std::string_view sv(TypeRef(pattern).arr_size_var());
    std::string n = !sv.empty() ? std::string("N") : std::to_string(TypeRef(pattern).arr_size());
    return "$array$" + e + "$" + n;
}

std::vector<std::string> array_impl_lookup_keys(TypeRef concrete) {
    if (!concrete || TypeRef(concrete).kind() != LogosType::Kind::Array) return {};
    std::vector<std::string> gens;
    array_elem_generalizations(TypeRef(concrete).elem(), 0, gens);
    std::string n = std::to_string(TypeRef(concrete).arr_size());
    std::vector<std::string> keys;
    for (auto& g : gens) {
        std::string e = g == "_" ? std::string("T") : g;
        keys.push_back("$array$" + e + "$" + n);
        keys.push_back("$array$" + e + "$N");
    }
    return keys;
}

// G156-1 — accumulate the ambiguous-type-name set. Feed every (name, pkg)
// declaration from the transitive universe; a bare name seen in ≥2 DISTINCT
// packages is ambiguous. `$`-bearing names (generic instances / already-mangled)
// are ignored: the tag is queried by BARE nominal names only, and keeping the
// set to bare names makes it byte-identical whether the source is sema's
// template tables (bare) or mono/mlir's prog.structs (templates + instances).


std::string concrete_struct_name(TypeRef t) {
    if (!t || (TypeRef(t).kind() != LogosType::Kind::Struct &&
               TypeRef(t).kind() != LogosType::Kind::ZonedStruct)) return {};
    std::string base(TypeRef(t).struct_name());
    // Coexistence + G156-1: fold module_id (and, for ambiguous names, the full
    // package) into the CANONICAL identity — one spelling for def + all refs.
    base += type_module_suffix(TypeRef(t).struct_name(), TypeRef(t).pkg_name());
    return base + generic_args_code(TypeRef(t).type_args());
}

// pkg-aware variant: callers that build a name from a base string must pass the
// owning package so the same module suffix is applied as the TypeRef path (else
// definition≠use → link error). Empty pkg ⇒ no suffix (legacy callers).
std::string concrete_struct_name_raw(std::string_view base_name,
                                     const std::vector<TypeRef>& type_args,
                                     std::string_view pkg) {
    return std::string(base_name) + type_module_suffix(base_name, pkg) + generic_args_code(type_args);
}

// ADR 0047 D2: the identity of a trait object in a symbol, every form alike: the
// trait, its arguments, its bindings (`$eq_N$T`) and its auto-trait bits. One
// tail, so `Box<dyn Iterator<Item = i64>>` and `<Item = String>` (or `dyn Sp` and
// `dyn Sp + Send`) never share an instance name.
static std::string mangle_dyn_tail_(TypeRef o) {
    std::string r(o.trait_name());
    for (auto a : o.type_args()) { r += '$'; r += mangle_type_for_name(a); }
    std::string names(o.assoc_type_name());
    size_t pos = 0;
    for (auto b : o.gat_args()) {
        size_t c = names.find(',', pos);
        r += "$eq_";
        r += names.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
        r += '$';
        r += mangle_type_for_name(b);
        pos = c == std::string::npos ? names.size() : c + 1;
    }
    const HandleKind h = o.handle_kind();
    if (h.send) r += "$send";
    if (h.sync) r += "$sync";
    return r;
}
// A raw (`*const [T]`) fat pointer is another type than the borrow (`&[T]`), so another
// instance: `Option<*const [T]>` has no niche and `Option<&[T]>` has one (ADR 0052 D8).
// The unit of `&[T]` / `&str` as a symbol spells it: `T`, or `str`.
static std::string mangle_seq_unit_(TypeRef t) {
    TypeRef sp = slice_pointee_of(t);
    return sp.kind() == LogosType::Kind::Str ? std::string("str") : mangle_type_for_name(sp.elem());
}
static std::string mangle_type_for_name(TypeRef t) {
    if (!t) return "null";
    switch (TypeRef(t).kind()) {
    case LogosType::Kind::Ptr:   // `*const dyn Tr` keeps its spelling: `pcstdyn_Tr` (ADR 0055 D1)
        if (TypeRef dp = dyn_pointee_of(t)) return (TypeRef(t).mut_ptr() ? "pmutdyn_" : "pcstdyn_") + mangle_dyn_tail_(dp);
        return (TypeRef(t).mut_ptr() ? "pmut_" : "pcst_") + mangle_type_for_name(TypeRef(t).pointee());
    case LogosType::Kind::Ref:   // `&[T]` keeps its spelling: `slice_T` (`&mut [T]` is another type: `mslice_T`)
        if (slice_ref_pointee_of(t)) return "slice_" + mangle_seq_unit_(t);
        if (TypeRef dp = dyn_pointee_of(t)) return "refdyn_" + mangle_dyn_tail_(dp);   // ADR 0044 D6: `&dyn T<A…, N = B>`
        return "ref_" + mangle_type_for_name(TypeRef(t).pointee());
    case LogosType::Kind::MutRef:
        if (slice_ref_pointee_of(t)) return "mslice_" + mangle_seq_unit_(t);
        if (TypeRef dp = dyn_pointee_of(t)) return "refmutdyn_" + mangle_dyn_tail_(dp);
        return "refmut_" + mangle_type_for_name(TypeRef(t).pointee());
    case LogosType::Kind::Array: {
        // A symbolic length is part of the type's IDENTITY. Mangling it as
        // arr_size() collapsed every unbound length to "arr0_", so `[T; N]`
        // and `[T; M]` produced the same symbol — the G156-1 collision shape.
        auto asv = TypeRef(t).arr_size_var();
        std::string len = asv.empty() ? std::to_string(TypeRef(t).arr_size())
                                      : ("v" + std::string(asv));
        return "arr" + len + "_" + mangle_type_for_name(TypeRef(t).elem());
    }
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct:
        // G156-1: the package fingerprint is folded into concrete_struct_name's
        // canonical identity (covers def + every type-arg ref consistently).
        // #58: plus the TYPE-ARG-only half for an ambiguous name whose package
        // has no module_id — see ambiguous_type_arg_fingerprint. This function
        // is reached ONLY from a mangle (concrete_struct_name's `$G…` args, the
        // fn-symbol signature mangle), never as a nominal identity, so folding
        // here cannot desynchronise collect from lower.
        return concrete_struct_name(t);
    case LogosType::Kind::Enum: {
        // Coexistence + G156-1: fold module_id (and package, for ambiguous names)
        // into the enum's mangled identity so two same-named enums stay distinct.
        std::string r = type_str_regions_erased(t) +
                        type_module_suffix(TypeRef(t).enum_name(), TypeRef(t).pkg_name());
        // A generic enum's TYPE ARGUMENTS are its identity too, spelled as the
        // Struct case spells them: the bare name made `Vec<Option<i64>>` and
        // `Vec<Option<(i64, i64)>>` ONE instance (`VecIntoIter$G1$Option`), so
        // one program iterating both strode the first by the second's layout
        // (a `Some(5)` read as `None`).
        return r + generic_args_code(TypeRef(t).type_args());
    }
    case LogosType::Kind::Tuple: {
        std::string r = "tup$" + std::to_string(TypeRef(t).tuple_elems().size());
        for (auto e : TypeRef(t).tuple_elems()) { r += "$"; r += mangle_type_for_name(e); }
        return r;
    }
    case LogosType::Kind::UnsizedSlice:
        return "uslice_" + mangle_type_for_name(TypeRef(t).elem());
    case LogosType::Kind::Str:   // `str` keeps the spelling it had as `[str]` (`&str` is `slice_str`)
        return "uslice_str";
    case LogosType::Kind::UnsizedDyn:
        return "udyn_" + mangle_dyn_tail_(t);
    case LogosType::Kind::AssocType: {   // ADR 0044 D6: `B::Name<A…>` as `B$A$Name$…`
        std::string r = mangle_type_for_name(TypeRef(t).assoc_base()) + "$A$" + std::string(TypeRef(t).assoc_type_name());
        for (auto a : TypeRef(t).gat_args()) { r += '$'; r += mangle_type_for_name(a); }
        return r;
    }
    case LogosType::Kind::WStaticLit: {
        // hs_<hex64>: identity-stable suffix for WritStatic value used as
        // const-generic argument. Two `@{...}` literals with identical bytes
        // hash to the same const_val and therefore the same suffix.
        char buf[24];
        std::snprintf(buf, sizeof(buf), "hs_%016llx",
                      (unsigned long long)(uint64_t)(TypeRef(t).const_val().value_or(0)));
        return std::string(buf);
    }
    case LogosType::Kind::IntLit: {
        // An INTEGER const-generic argument (`R<2>`): the VALUE is the type's
        // identity — the pool already interns IntLit by const_val (see the
        // intern-key comment), and the Array case above spells symbolic
        // lengths for the same reason. Falling to the default mangled this as
        // type_str's erased "{integer}", so R<2> and R<3> collapsed to ONE
        // concrete name → one struct layout / one fn clone — the G156-1
        // collision shape, integer edition (probe: mk::<3> wrote 3 cells into
        // R<2>'s 2-cell layout, silent stack corruption). Spell the value,
        // WStaticLit-style.
        int64_t v = (int64_t)TypeRef(t).const_val().value_or(0);
        return v < 0 ? ("icm" + std::to_string(-v)) : ("ic" + std::to_string(v));
    }
    case LogosType::Kind::FnItem:
    case LogosType::Kind::FnPtr:
        // G149-6: erase fn-ptr Self in a fn-ptr-impl method signature to its
        // arity-only form so the symbol is stable across the impl's A,B,C.
        // Outside that context, keep the full type_str (distinct fn-ptr-value
        // params must stay distinguishable). FnItem (logos-core 1.4) mangles
        // identically — it's a ZST that auto-coerces to FnPtr at value
        // positions, so symbol-level identity follows the FnPtr signature.
        if (g_mangle_erase_fnptr)
            return "$fnptr$" + std::to_string(TypeRef(t).closure_params().size());
        [[fallthrough]];
    case LogosType::Kind::Closure: {
        // ADR 0044 D6: a callable's signature, `<head>$<n>$<param>…$r$<ret>`. The head carries what the display form
        // did: a FnPtr's `unsafe` and ABI, a FnItem's item.
        TypeRef c(t);
        std::string r;
        if (c.kind() == LogosType::Kind::Closure) {   // ADR 0053 D3: a literal by its def-path; a synthesised signature (no literal) `cl$`
            r = "cl";
            if (!c.struct_name().empty()) { r += '_'; r += c.struct_name(); }
            r += generic_args_code(c.type_args());   // N5: and its parent's instance
        } else if (c.kind() == LogosType::Kind::FnItem) {
            r = (c.mut_ptr() ? "ufnitem_" : "fnitem_") + std::string(c.struct_name()) + generic_args_code(c.type_args());
        } else {
            r = c.mut_ptr() ? "ufn" : "fn";
            if (!c.struct_name().empty()) { r += "_abi_"; r += c.struct_name(); }
        }
        auto ps = c.closure_params();
        r += '$'; r += std::to_string(ps.size());
        for (auto p : ps) { r += '$'; r += mangle_type_for_name(p); }
        if (c.kind() != LogosType::Kind::Closure && c.c_variadic()) r += "$va";
        r += "$r$"; r += mangle_type_for_name(c.closure_ret());
        return r;
    }
    case LogosType::Kind::TaggedPtr:
        return "tagged_" + std::string(TypeRef(t).struct_name()) + "$" + std::string(TypeRef(t).trait_name());
    case LogosType::Kind::ImplTrait: return "impl_" + std::string(TypeRef(t).struct_name());
    case LogosType::Kind::Generic:   return "generic_" + std::string(TypeRef(t).struct_name());
    case LogosType::Kind::FloatLit:  return "floatlit";
    case LogosType::Kind::Error:     return "err"; // a pre-expansion pass keys an unresolved type; never linked
    case LogosType::Kind::Never:     return "never";
    case LogosType::Kind::CfgSlotType: return "cfgslot";
    default: {
        // Primitives, TypeVar, ConstVar: their name. ADR 0044 D6: a symbol is spelled in [A-Za-z0-9_$.] — a kind whose
        // name is not is a kind with no encoding, an internal error, never its display string.
        std::string r = type_str_regions_erased(t);
        if (r == "_") return r;
        const bool var = TypeRef(t).kind() == LogosType::Kind::TypeVar || TypeRef(t).kind() == LogosType::Kind::ConstVar;
        if (var) {   // a variable's KEY (`impl Tr@pkg::f`, `__sizeof_pack:N`): any byte outside the set is `$_XX`
            static constexpr char hex[] = "0123456789abcdef";
            std::string e;
            for (unsigned char ch : std::string_view(TypeRef(t).type_var_name())) {
                if (std::isalnum(ch) || ch == '_' || ch == '$' || ch == '.') { e += char(ch); continue; }
                e += "$_"; e += hex[ch >> 4]; e += hex[ch & 15];
            }
            return e;
        }
        for (char ch : r)
            if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '$' || ch == '.')) {
                std::fprintf(stderr, "internal: no symbol encoding for type `%s` (kind %d) — ADR 0044 D6\n",
                             r.c_str(), static_cast<int>(TypeRef(t).kind()));
                std::abort();
            }
        return r;
    }
    }
}

std::string SemaChecker::canonical_func_type_name(TypeRef t) const {
    return mangle_type_for_name(t);
}

std::string type_symbol_code(TypeRef t) { return mangle_type_for_name(t); }
std::string generic_args_code(const std::vector<TypeRef>& args) {
    if (args.empty()) return {};
    std::string r = "$G" + std::to_string(args.size());
    for (auto a : args) { r += '$'; r += mangle_type_for_name(a); }
    return r;
}
std::string vtable_key(std::string_view trait, const std::vector<TypeRef>& args, TypeRef self) {
    std::string k(trait);
    for (auto a : args) { k += '$'; k += mangle_type_for_name(a); }
    k += '@';
    k += mangle_type_for_name(self);
    return k;
}

std::string SemaChecker::function_signature_key(std::string_view base_name,
                                                const std::vector<TypeRef>& param_types,
                                                bool is_vararg) const {
    // G149-6: a fn-ptr-impl method (`$fnptr$N__method`) has a fn-pointer `Self`
    // carrying the impl's TypeVars (`fn(A,B)->C`). Erase such fn-ptr params to
    // their arity-only `$fnptr$<n>` form so the symbol is stable across A,B,C
    // (one emission per arity) and matches the call site's `$fnptr$N` cname.
    bool erase = base_name.rfind("$fnptr$", 0) == 0;
    bool saved = g_mangle_erase_fnptr;
    g_mangle_erase_fnptr = erase;
    std::string key(base_name);
    for (auto pt : param_types) {
        key += "__";
        key += canonical_func_type_name(pt);
    }
    if (param_types.empty()) key += "__void";
    if (is_vararg) key += "__vararg";
    g_mangle_erase_fnptr = saved;
    return key;
}

std::string SemaChecker::function_symbol_name(std::string_view base_name,
                                             const SemaChecker::SemaFuncInfo& info) const {
    // Pkg-qualified mangling: `pkg$base__f__sig` (or `__g__` for generic).
    // Two packages defining `error(msg: str)` get distinct symbols
    // (`std.log$error__f__str` vs `std.compiler.metaprog$error__f__str`)
    // so they coexist in funcs_, in user `.o`, and at link time.
    //
    // Carve-outs that stay bare:
    //   - extern fns: ABI symbols (malloc, printf) must keep their C name.
    //   - struct methods (base_name contains `__`): already disambiguated
    //     by their struct's pkg-qualified name in mlir_gen.
    // Canonical link-symbol mangle: assemble the structured Sym and route it
    // through the single sym::mangle encoder (lir.hpp). The module-qualification
    // policy (incl. the methods-exempt carve-out) lives THERE, so it's the one
    // flip point for the bridge-free rewrite. extern carve-out: bare ABI name.
    std::string key = function_signature_key(base_name, info.param_types, info.is_vararg);
    sym::Sym s;
    s.module_id  = info.module_id;
    s.package    = info.package;
    s.base       = std::string(base_name);
    s.sig        = key.substr(std::string(base_name).size() + 2);
    // Bound-discriminated impls (`impl<T: Copy+Fst> PkdArray<T>` vs
    // `impl<T: ?Sized> PkdArray<T>`): same base, same STRUCTURAL signature —
    // only the bound sets differ. Suffix the sig with the sorted bound
    // fingerprint so the two coexist as distinct symbols. Scoped to methods
    // of structs that HAVE a bounded spec (zero symbol churn elsewhere).
    // SEPARATOR CLASS: the owner is CARRIED (`info.owner_struct`, written at
    // collect_fn from `struct_ctx`). Cutting `base_name` at the first `__`
    // named `arr` for `struct arr_<T>`, so two bound-discriminated impls of
    // `arr_` mangled IDENTICALLY and one silently won.
    if (info.is_method && !info.owner_struct.empty() && !info.type_params.empty()) {
        std::string_view owner = info.owner_struct;
        bool any_b = false;
        for (auto& tp : info.type_params)
            if (!tp.bounds.empty()) { any_b = true; break; }
        if (any_b && struct_has_bounded_spec(owner)) {
            std::vector<std::string> names;
            for (auto& tp : info.type_params)
                for (auto& b : tp.bounds) names.push_back(b.trait_name);
            std::sort(names.begin(), names.end());
            std::string tag = "$where";
            for (auto& n : names) { tag += "$"; tag += n; }
            s.sig += tag;
        }
    }
    // Shape-discriminated impls (`impl<T> Tr for B<T>` vs `impl<T> Tr for B<[T]>`, which do not overlap):
    // same base, and a method without a `self` parameter has the same signature. A target whose type
    // arguments are not all the impl's parameters suffixes its shape, as the bound fingerprint above.
    if (info.is_method && !info.type_params.empty() && info.impl_target_pattern) {
        TypeRef pt = info.impl_target_pattern;
        const auto pk = pt.kind();
        if (pk == LogosType::Kind::Struct || pk == LogosType::Kind::Enum) {
            bool shaped = false;
            for (auto a : pt.type_args())
                if (a && TypeRef(a).kind() != LogosType::Kind::TypeVar) { shaped = true; break; }
            if (shaped) s.sig += "$on$" + canonical_func_type_name(pt);
        }
    }
    s.is_generic = !info.type_params.empty();
    // SEPARATOR CLASS: "is this a method" is a FACT the collector holds, not a
    // property of the spelling. `base_name.find("__")` said YES for the legal
    // free fn `fn a__b(...)`, which then collided with `impl a { fn b }` and
    // was rejected as a "duplicate function" (measured: exit 1 on legal code).
    s.is_method  = info.is_method;
    s.is_extern  = info.is_extern;
    return sym::mangle(s);
}

const SemaChecker::SemaFuncInfo* SemaChecker::find_func_by_symbol(std::string_view symbol) const {
    if (auto it = funcs_.find(std::string(symbol)); it != funcs_.end())
        return &it->second;
    if (auto it = generic_funcs_.find(std::string(symbol)); it != generic_funcs_.end())
        return &it->second;
    return nullptr;
}

const SemaChecker::SemaFuncInfo* SemaChecker::find_generic_func(std::string_view base_name) const {
    if (auto git = generic_overloads_.find(std::string(base_name)); git != generic_overloads_.end()) {
        for (auto& sym : git->second) {
            auto fit = generic_funcs_.find(sym);
            if (fit != generic_funcs_.end() && pkg_qualifier_ok(fit->second, base_name))  // T2-28
                return &fit->second;
        }
    }
    return nullptr;
}

const SemaChecker::SemaFuncInfo* SemaChecker::find_generic_func(std::string_view base_name,
                                                                size_t n_args) const {
    const SemaFuncInfo* fallback = nullptr;
    const SemaFuncInfo* first_arity = nullptr;
    // Import-visible preference (mirrors find_func_candidates' filter): when
    // two packages export a same-name generic (logos.lcm.deem's ADR-0017
    // `create_ctr` vs logos.lcm.canon.metaclass' Phase-4a `create_ctr`), a
    // call site must resolve against the overload its OWN unit imports, not
    // the first registered one. Kept as a preference, not a hard filter —
    // synthetic phases (metacall item thunks, wql! handler lowering) call
    // bare names from packages that import nothing and rely on the lenient
    // program-wide fallback.
    const SemaFuncInfo* first_visible_arity = nullptr;
    const auto& imports = effective_import_pkgs();   // re-exports count, as in filter_visible_
    auto visible = [&](const SemaFuncInfo& fi) {
        if (fi.package.empty() || fi.package == cur_package_) return true;
        if (std::find(imports.begin(), imports.end(), fi.package) == imports.end())
            return false;
        if (auto it = cur_imports_.pkg_from_module_id.find(fi.package);
            it != cur_imports_.pkg_from_module_id.end() && fi.module_id != it->second)
            return false;   // imported `from` a different module → not visible
        return true;
    };
    if (auto git = generic_overloads_.find(std::string(base_name)); git != generic_overloads_.end()) {
        for (auto& sym : git->second) {
            auto fit = generic_funcs_.find(sym);
            if (fit == generic_funcs_.end()) continue;
            auto& fi = fit->second;
            if (!pkg_qualifier_ok(fi, base_name)) continue;  // T2-28: explicit pkg filter
            bool arity_ok = fi.is_vararg ? n_args >= fi.param_types.size()
                                         : fi.param_types.size() == n_args;
            // In scope or not at all (Q1 row 4) — a path names its package itself.
            const bool qualified = !call_pkg_qualifier_.empty() &&
                                   (call_pkg_qualifier_name_.empty() || base_name == call_pkg_qualifier_name_);
            if (!qualified && !visible(fi)) continue;
            if (!arity_ok) { if (!fallback) fallback = &fi; continue; }
            if (!cur_package_.empty() && fi.package == cur_package_) return &fi;
            if (!first_visible_arity) first_visible_arity = &fi;
        }
    }
    if (first_visible_arity) return first_visible_arity;
    return fallback;
}

const SemaChecker::SemaFuncInfo* SemaChecker::find_func_by_base_and_signature(
        std::string_view base_name,
        const std::vector<TypeRef>& param_types,
        bool is_vararg) const {
    return pick_by_signature_(find_func_candidates(base_name), param_types, is_vararg);
}

// ADR 0030 S9b row 2: the method of `owner` named `method` whose declared
// parameters are exactly `param_types` — asked of the owner's identity.
const SemaChecker::SemaFuncInfo* SemaChecker::find_method_by_signature_(
        TypeRef owner, std::string_view method,
        const std::vector<TypeRef>& param_types, bool is_vararg) {
    return pick_by_signature_(methods_of_(owner, method), param_types, is_vararg);
}

const SemaChecker::SemaFuncInfo* SemaChecker::pick_by_signature_(
        const std::vector<const SemaFuncInfo*>& cands,
        const std::vector<TypeRef>& param_types,
        bool is_vararg) {
    for (auto* fi : cands) {
        if (fi->is_vararg != is_vararg) continue;
        if (fi->param_types.size() != param_types.size()) continue;
        bool same = true;
        for (size_t i = 0; i < param_types.size(); ++i) {
            if (!fi->param_types[i] || !param_types[i]) { same = false; break; }
            if (types_equal(fi->param_types[i], param_types[i])) continue;
            // logos-core 1.4: arg-side FnItem auto-coerces to FnPtr at the
            // method-call signature lookup, just like types_compatible's
            // FnItem→FnPtr rule. Without this, every method that takes
            // `f: fn() -> R` parameter type rejects bare fn-name args
            // (which now type as FnItem) — the exact-signature lookup
            // path bypasses the regular coerce.
            if (param_types[i].kind() == LogosType::Kind::FnItem &&
                fi->param_types[i].kind() == LogosType::Kind::FnPtr &&
                types_compatible(param_types[i], fi->param_types[i]))
                continue;
            same = false; break;
        }
        if (same) return fi;
    }
    return nullptr;
}

const SemaChecker::SemaFuncInfo* SemaChecker::func_by_decl_(const std::string& decl_key) {
    if (decl_key.empty()) return nullptr;
    if (func_by_decl_size_ != funcs_.own_size() + generic_funcs_.own_size()) {
        func_by_decl_index_.clear();
        for (auto* m : {&funcs_, &generic_funcs_})
            for (auto& [k, fi] : m->materialized())
                if (!fi.from_archive && !fi.decl_key.empty()) func_by_decl_index_.try_emplace(fi.decl_key, &fi, k);
        func_by_decl_size_ = funcs_.own_size() + generic_funcs_.own_size();
    }
    if (auto it = func_by_decl_index_.find(decl_key); it != func_by_decl_index_.end()) return it->second.first;
    // R5l: an archive's, by its index; entered here, since callers read the key from the index.
    for (auto& [g, key] : archive_index_('d', decl_key))
        if (auto* fi = archive_fn_(g, key)) return func_by_decl_index_.try_emplace(decl_key, fi, key).first->second.first;
    return nullptr;
}

void SemaChecker::put_func_(LazyFnMap<SemaFuncInfo>& tbl, const std::string& key, SemaFuncInfo&& info) {
    const size_t before = funcs_.own_size() + generic_funcs_.own_size();
    auto [it, fresh] = tbl.insert_or_assign(key, std::move(info));
    if (!fresh || func_by_decl_size_ != before) { func_by_decl_size_ = SIZE_MAX; return; }
    if (!it->second.decl_key.empty()) func_by_decl_index_.try_emplace(it->second.decl_key, &it->second, it->first);
    func_by_decl_size_ = before + 1;
}

SemaChecker::SemaFuncInfo SemaChecker::take_func_(LazyFnMap<SemaFuncInfo>& tbl, LazyFnMap<SemaFuncInfo>::iterator it) {
    const size_t before = funcs_.own_size() + generic_funcs_.own_size();
    const SemaFuncInfo* gone = &it->second;
    SemaFuncInfo out = std::move(it->second);
    tbl.erase(it);
    if (func_by_decl_size_ != before) { func_by_decl_size_ = SIZE_MAX; return out; }
    func_by_decl_size_ = before - 1;
    if (out.decl_key.empty()) return out;
    auto ix = func_by_decl_index_.find(out.decl_key);
    if (ix == func_by_decl_index_.end() || ix->second.first != gone) return out;
    func_by_decl_index_.erase(ix);
    // Another fn of the same declaration answers in its place.
    for (auto* m : {&funcs_, &generic_funcs_})
        for (auto& [k, fi] : m->materialized())
            if (!fi.from_archive && fi.decl_key == out.decl_key) {
                func_by_decl_index_.try_emplace(out.decl_key, &fi, k);
                break;
            }
    return out;
}

std::vector<const SemaChecker::SemaFuncInfo*> SemaChecker::find_func_candidates(std::string_view base_name) const {
    std::vector<const SemaChecker::SemaFuncInfo*> all;
    if (auto it = func_overloads_.find(std::string(base_name)); it != func_overloads_.end()) {
        for (auto& sym : it->second) {
            auto fit = funcs_.find(sym);
            if (fit != funcs_.end()) all.push_back(&fit->second);
        }
    } else {
        auto fit = funcs_.find(std::string(base_name));
        if (fit != funcs_.end() && fit->second.source_file.size())
            all.push_back(&fit->second);
    }
    if (auto git = generic_overloads_.find(std::string(base_name)); git != generic_overloads_.end()) {
        for (auto& sym : git->second) {
            auto fit = generic_funcs_.find(sym);
            if (fit != generic_funcs_.end()) all.push_back(&fit->second);
        }
    }
    // Visibility filter: under pkg-qualified mangling two packages can
    // define the same base+sig fn. The user's call site sees only fns
    // reachable through cur_package_ (own pkg) or cur_imports_ (use
    // pkg;). Empty pkg (extern fns / prelude) stay visible.
    // Fallback: if filtering would leave nothing, return everything —
    // sema-internal lookups during synthetic phases (metaprog stubs,
    // mono pre-image) may run before cur_imports_ is primed.
    // T2-28: an explicit package qualifier (`pkg::fn(...)`) overrides the
    // import-based visibility filter — only the named package's fn matches,
    // and there is NO empty-fallback (a miss is a genuine "no such fn in pkg").
    std::erase_if(all, [&](const SemaFuncInfo* fi) { return !call_owner_ok_(*fi, base_name); });
    if (!call_pkg_qualifier_.empty() &&
        (call_pkg_qualifier_name_.empty() || base_name == call_pkg_qualifier_name_)) {
        std::vector<const SemaChecker::SemaFuncInfo*> q;
        for (auto* fi : all)
            if (fi->package == call_pkg_qualifier_) q.push_back(fi);
        return q;
    }
    return filter_visible_(std::move(all));
}

// The candidates visible from the current package: its own, an imported
// package's (unless imported `from` another module), or a package-less one.
// When nothing is visible the whole set stands (synthetic / unprimed phases),
// except when a `from`-restriction emptied it deliberately.
std::vector<const SemaChecker::SemaFuncInfo*> SemaChecker::filter_visible_(
        std::vector<const SemaFuncInfo*> all) const {
    std::vector<const SemaChecker::SemaFuncInfo*> out, hidden;
    out.reserve(all.size());
    // §3: a `use pkg from <module>;` import is DELIBERATE exclusion — track it so
    // the empty→all robustness fallback below doesn't silently re-admit a
    // candidate the user explicitly scoped to a different module.
    bool from_excluded_any = false;
    // Q1 row 2: the imports a function is visible through are the same as a
    // type's — direct imports AND their `pub use` re-exports (Rust re-exports
    // every namespace).
    const auto& imports = effective_import_pkgs();
    for (auto* fi : all) {
        // (A type's methods are visible through the type in Rust; exempting them
        // here waits for static calls to name their owner by identity — Q1 row
        // 4 — since `Buffer__new` is a spelled key two homonym structs share.)
        // A trait's method is in scope when the TRAIT is (Rust): its package is
        // this one, imported, or re-exported into an import (the prelude).
        if (fi->is_method && !fi->trait_name.empty()) {
            const auto& tp = fi->trait_package;
            const bool lang_op = !lang_op_trait_.empty() && tp == lang_trait_package(lang_op_trait_) &&
                                 (fi->trait_name == lang_op_trait_ ||
                                  std::string_view(fi->trait_name).ends_with("::" + std::string(lang_op_trait_)));
            if (!(lang_op || tp.empty() || tp == cur_package_ ||
                  std::find(imports.begin(), imports.end(), tp) != imports.end() ||
                  trait_aliased_(tp, fi->trait_name)))
                continue;
            std::string_view tn = fi->trait_name;
            if (auto sep = tn.rfind("::"); sep != std::string_view::npos) tn = tn.substr(sep + 2);
            if (auto* ti = trait_info(defs_.find(DefNs::Type, tp, tn)); ti && !item_visible_(ti->vis, ti->package))
                continue;
            if (auto it = cur_imports_.pkg_from_module_id.find(fi->package);
                it != cur_imports_.pkg_from_module_id.end() && fi->module_id != it->second) {
                from_excluded_any = true;
                continue;
            }
            out.push_back(fi);
            continue;
        }
        const auto& in = imports;
        // An inherent method declared in its type's own package is visible
        // through the type, imported or not (Rust: inherent impls live with
        // the type). One on a shape (`impl [T]`) or a foreign type stays scoped
        // by the import, as an extension.
        const bool inherent = fi->is_method && fi->trait_name.empty() && fi->owner_id.nominal &&
                              defs_[fi->owner_id.nominal].package == fi->package;
        bool visible = inherent || fi->package.empty() ||
                       fi->package == cur_package_ ||
                       std::find(in.begin(), in.end(), fi->package) != in.end();
        if (!visible) continue;
        // ADR 0054 D4: a glob brings only the items visible here (V11); an
        // inaccessible one stands only when nothing else does, so the call
        // reports its privacy, not "undefined".
        if (!fi->is_method && !item_visible_(fi->vis, fi->package)) { hidden.push_back(fi); continue; }
        if (auto it = cur_imports_.pkg_from_module_id.find(fi->package);
            it != cur_imports_.pkg_from_module_id.end() &&
            fi->module_id != it->second) {
            from_excluded_any = true;
            continue;   // imported `from` a different module → not visible here
        }
        out.push_back(fi);
    }
    if (out.empty()) out = std::move(hidden);
    // Nothing in scope is nothing: no fallback to every package's homonyms
    // (Q1 row 4 measured its last users to zero; a name the scope does not
    // reach is refused as undefined, never answered by a look-alike).
    // Rust's per-scope precedence for a free function: the package's own
    // shadow the imported ones, which shadow the package-less ones (extern
    // declarations, the root) — one scope's set, never a merge of two. A
    // `#[fn_macro]` fn is in the macro namespace: it neither shadows nor is
    // shadowed.
    auto rank = [&](const SemaFuncInfo* fi) { return fi->package == cur_package_ ? 0 : fi->package.empty() ? 2 : 1; };
    auto ranked = [](const SemaFuncInfo* fi) { return !fi->is_method && !fi->is_fn_macro; };
    int best = 3;
    for (auto* fi : out) if (ranked(fi)) best = std::min(best, rank(fi));
    if (best < 3)
        std::erase_if(out, [&](const SemaFuncInfo* fi) { return ranked(fi) && rank(fi) != best; });
    // Extern declarations of one C symbol (registration refused a clashing
    // signature) are one function wherever they were declared.
    std::set<std::string_view> ext_seen;
    std::erase_if(out, [&](const SemaFuncInfo* fi) { return fi->is_extern && !ext_seen.insert(fi->symbol_name).second; });
    return out;
}

bool SemaChecker::is_divergent_call_node(writ::TinyMapView node) {
    int32_t cc = code_of(node);
    // A block whose last statement is a diverging call diverges (it has type
    // `!`): the HIR pass expands `panic!(…)` / `unreachable!(…)` to a block
    // ending in `__fmt_panic(…)`.
    if (cc == la::BLOCK.code) {
        if (!node.has_key(la::ITEMS)) return false;
        auto stmts = arr_of(node.get(la::ITEMS.code));
        if (stmts.size() == 0) return false;
        auto last = map_of(stmts.get(stmts.size() - 1));
        const int32_t lc = code_of(last);
        return (lc == la::EXPR_STMT.code || lc == la::TAIL_EXPR.code) && last.has_key(la::VALUE) &&
               is_divergent_call_node(map_of(last.get(la::VALUE.code)));
    }
    if (cc != la::CALL.code && cc != la::FN_MACRO_CALL.code) return false;
    auto callee = str_of(node.get(la::CALLEE.code));
    // A local binding of the name is what the call calls (a closure `die`
    // shadowing `fn die() -> !`): it does not diverge.
    if (lookup(callee)) return false;
    // The callee's return type decides: `-> !` diverges, anything else does
    // not — a user `fn panic(m: i64) -> i64` called as a statement is a value,
    // and counting it as divergent let a body fall off its end (SIGSEGV).
    // Resolved as the call resolves: a qualified callee in its package.
    const std::string qual = cc == la::CALL.code ? extract_pkg_qualifier(node) : std::string();
    auto cands = qual.empty() ? find_func_candidates(std::string(callee)) : pkg_fn_candidates_(qual, callee);
    for (auto* fi : cands)
        if (fi && fi->ret_type &&
            TypeRef(fi->ret_type).kind() == LogosType::Kind::Never)
            return true;
    // `panic(msg)` with NO candidate visible yet (the prelude's symbol before
    // its import is processed) is the lang panic.
    return cands.empty() && callee == "panic";
}

const SemaChecker::SemaFuncInfo* SemaChecker::resolve_function_call(
        std::string_view base_name,
        const std::vector<lir::LExprPtr>& arg_exprs,
        bool allow_generic,
        bool exact_only) const {
    const SemaChecker::SemaFuncInfo* best = nullptr;
    int best_score = -1;
    bool ambiguous = false;

    auto candidates = find_func_candidates(base_name);
    for (auto* fi : candidates) {
        if (!fi || fi->type_params.size() || fi->source_file.empty()) continue;
        bool arity_ok = fi->is_vararg ? arg_exprs.size() >= fi->param_types.size()
                                      : arg_exprs.size() == fi->param_types.size();
        if (!arity_ok) continue;

        int score = 0;
        bool ok = true;
        for (size_t i = 0; i < fi->param_types.size(); ++i) {
            auto at = arg_exprs[i] ? expr_type(arg_exprs[i]) : nullptr;
            auto pt = fi->param_types[i];
            if (!at || !pt) { ok = false; break; }
            if (types_equal(at, pt)) score = std::max(score, 2);
            else if (!exact_only && types_compatible(at, pt)) score = std::max(score, 1);
            else { ok = false; break; }
        }
        if (!ok) continue;
        if (score > best_score) {
            best = fi;
            best_score = score;
            ambiguous = false;
        } else if (score == best_score && best_score != -1) {
            ambiguous = true;
        }
    }

    if (ambiguous) {
        // Tiebreaker: prefer a candidate whose package matches cur_package_.
        // Local definition shadows imported same-named pub fn (Rust/C++ rule).
        const SemaFuncInfo* local = nullptr;
        bool local_ambiguous = false;
        for (auto* fi : candidates) {
            if (!fi || fi->type_params.size() || fi->source_file.empty()) continue;
            if (fi->package != cur_package_) continue;
            bool arity_ok = fi->is_vararg ? arg_exprs.size() >= fi->param_types.size()
                                          : arg_exprs.size() == fi->param_types.size();
            if (!arity_ok) continue;
            int score = 0;
            bool ok = true;
            for (size_t i = 0; i < fi->param_types.size(); ++i) {
                auto at = arg_exprs[i] ? expr_type(arg_exprs[i]) : nullptr;
                auto pt = fi->param_types[i];
                if (!at || !pt) { ok = false; break; }
                if (types_equal(at, pt)) score = std::max(score, 2);
                else if (!exact_only && types_compatible(at, pt)) score = std::max(score, 1);
                else { ok = false; break; }
            }
            if (!ok) continue;
            if (score == best_score) {
                if (local) local_ambiguous = true;
                local = fi;
            }
        }
        if (local && !local_ambiguous) return local;
        const_cast<SemaChecker*>(this)->error(std::format("ambiguous call to '{}'", base_name));
        return nullptr;
    }
    if (best || !allow_generic) return best;
    return nullptr;
}

// ── types_compatible ─────────────────────────────────────────────────────────

// Compatibility BEHIND AN INDIRECTION (`&T`, `&mut T`, `*T`): the pointee's bytes
// are reinterpreted, never converted, so two scalars must be the same kind at
// every depth of a tuple / array — a `&i32` is no `&i64` (it was accepted as a
// widening and read 8 bytes of a 4-byte slot). An unsuffixed `{integer}` here is
// a value that will default to i32 (a literal tree is stamped with the
// expectation before this is asked, stamp_literal_behind_ref_).
static bool pointee_compatible_(TypeRef f, TypeRef t) noexcept {
    using K = LogosType::Kind;
    if (!f || !t) return types_compatible(f, t);
    auto scalar = [](K k) {
        return (is_integer_kind(k) && k != K::IntLit && k != K::Enum) ||
               k == K::F32 || k == K::F64 || k == K::Bool || k == K::Char;
    };
    const K fk = f.kind(), tk = t.kind();
    if (scalar(fk) && scalar(tk)) return fk == tk;
    if (fk == K::IntLit && scalar(tk) && is_integer_kind(tk)) return tk == K::I32;
    if (fk == K::FloatLit && (tk == K::F32 || tk == K::F64)) return tk == K::F64;
    if (fk == K::Tuple && tk == K::Tuple) {
        auto fe = f.tuple_elems(), te = t.tuple_elems();
        if (fe.size() != te.size()) return false;
        for (size_t i = 0; i < fe.size(); ++i)
            if (!pointee_compatible_(fe[i], te[i])) return false;
        return true;
    }
    if (fk == K::Array && tk == K::Array && f.elem() && t.elem() &&
        !pointee_compatible_(f.elem(), t.elem()))
        return false;
    // `dyn Tr + Send` behind a pointer to `dyn Tr` (ADR 0052 W13): auto traits dropped, never added.
    if (fk == K::UnsizedDyn && tk == K::UnsizedDyn) {
        if (f.trait_name() != t.trait_name() || f.pkg_name() != t.pkg_name() ||
            (t.trait_requires_send() && !f.trait_requires_send()) || (t.trait_requires_sync() && !f.trait_requires_sync()))
            return false;
        auto same = [](const std::vector<TypeRef>& a, const std::vector<TypeRef>& b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) if (!types_equal(a[i], b[i])) return false;
            return true;
        };
        return same(f.type_args(), t.type_args()) && same(f.gat_args(), t.gat_args());
    }
    // `[T]` behind a pointer. T0-5: slices ALIAS raw memory — a value-preserving
    // scalar widening (i32→i64) would read the buffer at the wrong stride. Two
    // CONCRETE scalar elements must match exactly; inference holes (IntLit /
    // FloatLit / TypeVar / `_` / cfg-slot) keep unifying — the literal-array
    // lowering adopts the annotated width before codegen.
    if (fk == K::UnsizedSlice && tk == K::UnsizedSlice && f.elem() && t.elem()) {
        if (scalar(f.elem().kind()) && scalar(t.elem().kind())) return f.elem().kind() == t.elem().kind();
        return types_compatible(f.elem(), t.elem());
    }
    return types_compatible(f, t);
}

const std::vector<std::string>*& rigid_tparams_scope() noexcept {
    static thread_local const std::vector<std::string>* s = nullptr;
    return s;
}
// Rust: inside a body, the fn's own and its impl's type parameters are placeholders
// (rigid): `T` unifies only with `T`, at any depth of type arguments (E0308).
static bool is_rigid_tparam_(TypeRef t) noexcept {
    const auto* s = rigid_tparams_scope();
    return s && t && t.kind() == LogosType::Kind::TypeVar &&
           std::find(s->begin(), s->end(), std::string_view(t.type_var_name())) != s->end();
}

bool types_compatible(TypeRef from, TypeRef to) noexcept {
    static thread_local int depth = 0;   // 1 = the value itself; deeper = inside a type
    struct Nest { Nest() { ++depth; } ~Nest() { --depth; } } nest_;
    if (!from || !to) return false;
    if (types_equal(from, to)) return true;
    // ADR 0029 S1: A LITERAL'S TYPE ERASES TO THE WRITTEN FORM. Since a closure
    // literal's type carries its own identity, it is no longer EQUAL to the
    // erased type a slot is written with — `Box<|| -> i64>` against
    // `Box<|| -> i64>`, one of them a literal. In Rust this is the coercion from
    // an anonymous closure type to `dyn Fn*`; here it is the same step, from an
    // identified type to an unidentified one of the SAME SIGNATURE.
    // ONE DIRECTION ONLY: an erased callable cannot be given a literal's
    // identity back, exactly as `FnPtr -> FnItem` is refused eleven lines below.
    // TWO DIFFERENT LITERALS STAY INCOMPATIBLE, which is Rust's answer too: two
    // closures have two types, and a merge of them needs a `Box<dyn Fn*>`.
    if (TypeRef(from).kind() == LogosType::Kind::Closure &&
        TypeRef(to).kind() == LogosType::Kind::Closure &&
        TypeRef(from).closure_literal_id() && !TypeRef(to).closure_literal_id()) {
        auto fp = TypeRef(from).closure_params(), tp = TypeRef(to).closure_params();
        bool sig = fp.size() == tp.size() &&
                   types_equal(TypeRef(from).closure_ret(), TypeRef(to).closure_ret());
        for (size_t i = 0; sig && i < fp.size(); ++i)
            if (!types_equal(fp[i], tp[i])) sig = false;
        if (sig) {
            // When the slot STATES a family, the literal's must fit it:
            // Fn <= FnMut <= FnOnce. A slot that states NONE (a written
            // `|T| -> R`) is callable any number of times through its place —
            // nothing there consumes it — so it takes a Fn or FnMut literal and
            // not an FnOnce one (row closure_field_fnonce_called_twice_double_free:
            // an FnOnce literal stored in `f: || -> String` was called twice
            // and freed its capture twice). An FnOnce is spelled `impl FnOnce`,
            // a bound or `Box<dyn FnOnce>`, as in Rust.
            auto ff = TypeRef(from).closure_fn_family(), tf = TypeRef(to).closure_fn_family();
            if (tf == TypeRef::FnFamily::Unstated ? ff != TypeRef::FnFamily::FnOnce
                                                   : uint8_t(ff) <= uint8_t(tf))
                return true;
        }
    }
    // logos-core 1.4: FnItem auto-coerces to FnPtr at every value-use site
    // (call arg, let-binding, return, etc.). Two FnItems with identical
    // FnPtr signatures intern distinctly (different fn identity), so a
    // single `let x: fn(i32) -> i32 = some_fn;` would otherwise reject —
    // accept the coerce when source is FnItem and target is FnPtr of the
    // matching signature. The reverse direction (FnPtr → FnItem) is NOT
    // accepted: a bare fn-ptr value can't be retroactively assigned an
    // identity. Same-FnItem types are caught by the types_equal fast path
    // above; same-sig DIFFERENT FnItems are NOT compatible here (the
    // `if c { foo::<i32> } else { foo::<u32> }` merge needs both to
    // coerce to a common FnPtr — handled at the if/match merge site
    // outside types_compatible).
    // FnItem → FnPtr ONLY (not FnItem → FnItem). Same-FnItem types are
    // caught by types_equal above; two DIFFERENT FnItems with the same
    // signature must NOT collapse — that's the distinction logos-core
    // 1.4 brings.
    // `unsafe fn` → safe pointer is refused (rustc E0308); safe → `unsafe fn`
    // pointer is the coercion rustc makes. Two fn pointers of one signature
    // that differ only so.
    if (from.kind() == LogosType::Kind::FnPtr && to.kind() == LogosType::Kind::FnPtr &&
        !from.mut_ptr() && to.mut_ptr() && from.struct_name() == to.struct_name()) {
        auto fp = from.closure_params(), tp = to.closure_params();
        bool sig = fp.size() == tp.size() && types_equal(from.closure_ret(), to.closure_ret());
        for (size_t i = 0; sig && i < fp.size(); ++i) sig = types_equal(fp[i], tp[i]);
        if (sig) return true;
    }
    if (from.kind() == LogosType::Kind::FnItem &&
        to.kind() == LogosType::Kind::FnPtr) {
        // ADR 0053 D4: a coercion of the value (0 bytes to 8), never of a type's part.
        if (depth > 1 || (from.mut_ptr() && !to.mut_ptr())) return false;
        // A C-variadic item (`extern fn printf(fmt, ...)`) is a C-variadic pointer
        // only: the `...` is part of the signature both ways.
        if ((std::string_view(from.enum_name()) == TypeRef::C_VARIADIC_MARK) != to.c_variadic())
            return false;
        // The ABI is part of the fn-pointer type (rustc E0308): the item's must be the pointer's.
        if (fn_item_abi(from.struct_name()) != to.struct_name()) return false;
        auto fp = from.closure_params();
        auto tp = to.closure_params();
        if (fp.size() != tp.size()) return false;
        for (size_t i = 0; i < fp.size(); ++i)
            if (!types_compatible(fp[i], tp[i])) return false;
        if (from.closure_ret() && to.closure_ret() &&
            !types_compatible(from.closure_ret(), to.closure_ret())) return false;
        return true;
    }
    // The never type `!` is a subtype of every type: a diverging expression
    // (return / break / continue / panic / `-> !` call) coerces to whatever
    // the context expects. Only ONE direction is valid — `Never → T` — since
    // `!` is empty. The reverse (`T → Never`) used to be accepted here as
    // "harmless because Never never yields a real value", but that admitted
    // unsound shapes (e.g. a value-returning expr quietly typed `!`,
    // suppressing exhaustiveness or divergence checks downstream). Rust
    // rejects `T → !`; we do too now (logos-core item 1.1).
    if (from.kind() == LogosType::Kind::Never) return true;
    // `_` placeholder unifies with anything in either direction —
    // resolution happens via the surrounding annotation/RHS unifier
    // (logos-core 1.3).
    if (from.kind() == LogosType::Kind::InferredType ||
        to.kind()   == LogosType::Kind::InferredType) return true;
    // logos-core 1.3 (nested): Struct-vs-Struct with the same base
    // name and arity is compatible iff every pair of type-args is
    // compatible. Enables `let v: Vec<_> = Vec::<i32>::new();` —
    // `Vec<i32>` and `Vec<_>` aren't `types_equal` (different
    // TypeUIDs), but the element-wise rule lets `i32` match `_`.
    if (from.kind() == LogosType::Kind::Struct &&
        to.kind()   == LogosType::Kind::Struct &&
        from.struct_name() == to.struct_name() &&
        from.pkg_name()    == to.pkg_name()) {
        auto fa = from.type_args();
        auto ta = to.type_args();
        if (fa.size() == ta.size()) {
            // The ENUM rule below, for the same reason: a by-VALUE widening of a
            // TYPE ARGUMENT reinterprets the instance's layout — `Vec<i32>` is
            // not a `Vec<i64>` (Rust: mismatched types). Two concrete scalar
            // args must be EQUAL; an unresolved one (TypeVar / `_` / literal)
            // still unifies, and nested generics / dyn go through the lenient
            // rule. Vec's invariance used to refuse this ONE LAYER UP (the
            // variance check) and masked it; a covariant Vec exposed it.
            auto unresolved = [](TypeRef t) {
                auto k = TypeRef(t).kind();
                return (k == LogosType::Kind::TypeVar && !is_rigid_tparam_(t)) || k == LogosType::Kind::InferredType ||
                       k == LogosType::Kind::CfgSlotType || k == LogosType::Kind::Error ||
                       k == LogosType::Kind::IntLit || k == LogosType::Kind::FloatLit;
            };
            auto concrete_scalar = [](LogosType::Kind k) {
                return (is_integer_kind(k) && k != LogosType::Kind::IntLit &&
                        k != LogosType::Kind::Enum) ||
                       k == LogosType::Kind::F32  || k == LogosType::Kind::F64 ||
                       k == LogosType::Kind::Bool || k == LogosType::Kind::Char;
            };
            // A const argument (`V<2>`: an IntLit carrying its value) is part of
            // the type: `V<2>` is not a `V<3>` (rustc E0308).
            auto const_arg = [](TypeRef t) {
                return TypeRef(t).kind() == LogosType::Kind::IntLit && TypeRef(t).const_val().has_value();
            };
            for (size_t i = 0; i < fa.size(); ++i) {
                if (const_arg(fa[i]) && const_arg(ta[i])) {
                    if (*TypeRef(fa[i]).const_val() != *TypeRef(ta[i]).const_val()) goto struct_mismatch;
                    continue;
                }
                if (unresolved(fa[i]) || unresolved(ta[i])) continue;
                if (concrete_scalar(TypeRef(fa[i]).kind()) && concrete_scalar(TypeRef(ta[i]).kind())) {
                    if (!types_equal(fa[i], ta[i])) goto struct_mismatch;
                    continue;
                }
                if (!types_compatible(fa[i], ta[i])) goto struct_mismatch;
            }
            return true;
        }
    }
    struct_mismatch:;
    // ENUM type-arg check (mirrors the struct rule above): `Option<A>` and
    // `Option<B>` are compatible iff every type-arg pair matches. A by-VALUE
    // enum can't widen its args (like slices) — a CONCRETE arg pair must be
    // EXACTLY equal; only an inference hole (IntLit/FloatLit/TypeVar/`_`/cfg)
    // on either side may unify (`Ok(3): Result<i64,?>` ↔ `Result<i64,i64>`).
    // Needed because the enum→integer coercion below treats `Enum` as
    // integer-like; without this, distinct enum instantiations would slip
    // through and reinterpret incompatible layouts (a miscompile).
    if (from.kind() == LogosType::Kind::Enum && to.kind() == LogosType::Kind::Enum &&
        from.enum_name() == to.enum_name() && from.pkg_name() == to.pkg_name()) {
        auto fa = from.type_args();
        auto ta = to.type_args();
        if (fa.size() == ta.size() && !fa.empty()) {
            // An UNRESOLVED placeholder arg (TypeVar / `_` / cfg-slot / Error —
            // e.g. the never-constrained `E` of `Ok(3)`, or generic inference)
            // unifies with anything. Otherwise mirror the SLICE rule (1834): two
            // CONCRETE SCALARS must match EXACTLY (no by-value widen — the enum's
            // niche/tagged layout is arg-width-specific); everything else
            // (FnItem→FnPtr, dyn coercions, nested generics) goes through the
            // lenient types_compatible.
            auto unresolved = [](TypeRef t) {
                auto k = TypeRef(t).kind();
                return (k == LogosType::Kind::TypeVar && !is_rigid_tparam_(t)) || k == LogosType::Kind::InferredType ||
                       k == LogosType::Kind::CfgSlotType || k == LogosType::Kind::Error;
            };
            auto concrete_scalar = [](LogosType::Kind k) {
                return (is_integer_kind(k) && k != LogosType::Kind::IntLit &&
                        k != LogosType::Kind::Enum) ||
                       k == LogosType::Kind::F32  || k == LogosType::Kind::F64 ||
                       k == LogosType::Kind::Bool || k == LogosType::Kind::Char;
            };
            for (size_t i = 0; i < fa.size(); ++i) {
                if (unresolved(fa[i]) || unresolved(ta[i])) continue;
                bool ok = (concrete_scalar(TypeRef(fa[i]).kind()) &&
                           concrete_scalar(TypeRef(ta[i]).kind()))
                          ? (TypeRef(fa[i]).kind() == TypeRef(ta[i]).kind())
                          : types_compatible(fa[i], ta[i]);
                if (!ok) goto enum_mismatch;
            }
            return true;
        }
    }
    enum_mismatch:;
    if (from.kind() == LogosType::Kind::IntLit && is_integer_kind(to.kind())) return true;
    if (from.kind() == LogosType::Kind::IntLit && to.kind() == LogosType::Kind::TypeVar) return true;
    if (from.kind() == LogosType::Kind::FloatLit &&
        (to.kind() == LogosType::Kind::F32 || to.kind() == LogosType::Kind::F64 ||
         to.kind() == LogosType::Kind::FloatLit || to.kind() == LogosType::Kind::TypeVar)) return true;
    // Cfg-slot types are deferred placeholders for WritStatic-bound
    // primitives. Treat them like TypeVar at sema for coercion checks:
    // any concrete numeric (and IntLit/FloatLit) compatible-with the
    // resolved primitive — mono enforces the resolved-type compatibility
    // when STORE_CFG is substituted. Flowing in BOTH directions so both
    // `slot_typed = 0u64` and `u64_typed = slot_value` checks pass.
    if (from.kind() == LogosType::Kind::IntLit && to.kind() == LogosType::Kind::CfgSlotType) return true;
    if (from.kind() == LogosType::Kind::FloatLit && to.kind() == LogosType::Kind::CfgSlotType) return true;
    if (from.kind() == LogosType::Kind::CfgSlotType || to.kind() == LogosType::Kind::CfgSlotType) {
        if (is_integer_kind(from.kind()) || is_integer_kind(to.kind())) return true;
        if (from.kind() == LogosType::Kind::F32 || from.kind() == LogosType::Kind::F64 ||
            to.kind() == LogosType::Kind::F32 || to.kind() == LogosType::Kind::F64) return true;
    }
    // NO implicit enum → integer: Rust reads a fieldless enum's discriminant
    // only through `as`. The implicit rule admitted `let s: i64 = E::A(x)` for a
    // PAYLOAD enum and read garbage (squeue enum_variant_value_into_scalar_let).
    // NOTE: implicit `int → enum` is intentionally NOT allowed (Rust requires an
    // explicit cast / variant). Permitting it made a data/niche enum (e.g. WAny)
    // a spurious overload candidate for an integer arg — `push(7i64)` resolved to
    // `push(WAny)`, reinterpreting the integer as the by-pointer enum's storage
    // pointer → UB. Explicit `as` casts go through the cast path, not here.
    // Safe implicit integer widening (e.g. u32 → i64, i32 → i64, u8 → u32).
    // Value preservation guaranteed; signed→unsigned never allowed here.
    if (can_widen_int(from.kind(), to.kind())) return true;
    if (from.kind() == LogosType::Kind::Array &&
        to.kind() == LogosType::Kind::Ptr   &&
        from.elem() && to.pointee())
        return types_equal(from.elem(), to.pointee());
    // An aggregate's element is compared IN PLACE: a scalar widening converts a
    // by-value scalar, but inside a tuple / array VALUE it would reinterpret the
    // storage — `(i32, i32)` read as `(i64, i64)` (pointee_compatible_'s slice rule, T0-5).
    // Two concrete scalar elements must match exactly; a literal hole
    // (IntLit / FloatLit) still unifies, and a tuple / array LITERAL is built
    // at the expected widths before it gets here.
    auto concrete_scalar_k = [](LogosType::Kind k) {
        return (is_integer_kind(k) && k != LogosType::Kind::IntLit &&
                k != LogosType::Kind::Enum) ||
               k == LogosType::Kind::F32  || k == LogosType::Kind::F64 ||
               k == LogosType::Kind::Bool || k == LogosType::Kind::Char;
    };
    auto elem_compatible = [&](TypeRef fe, TypeRef te) {
        if (fe && te && concrete_scalar_k(TypeRef(fe).kind()) && concrete_scalar_k(TypeRef(te).kind()))
            return TypeRef(fe).kind() == TypeRef(te).kind();
        return types_compatible(fe, te);
    };
    // Arrays are compatible if same size and elements are compatible (handles nested arrays).
    if (TypeRef(from).kind() == LogosType::Kind::Array && TypeRef(to).kind() == LogosType::Kind::Array &&
        TypeRef(from).arr_size() == TypeRef(to).arr_size() && TypeRef(from).elem() && TypeRef(to).elem())
        return elem_compatible(TypeRef(from).elem(), TypeRef(to).elem());
    // Tuple: element-wise compatibility (e.g. ({integer}, {integer}) → (i32, i32))
    if (TypeRef(from).kind() == LogosType::Kind::Tuple && TypeRef(to).kind() == LogosType::Kind::Tuple) {
        if (TypeRef(from).tuple_elems().size() != TypeRef(to).tuple_elems().size()) return false;
        for (size_t i = 0; i < TypeRef(from).tuple_elems().size(); ++i)
            if (!elem_compatible(TypeRef(from).tuple_elems()[i], TypeRef(to).tuple_elems()[i])) return false;
        return true;
    }
    // C5-cl-04 slice: `&Closure → Closure` / `&mut Closure → Closure`. Written
    // for `&dyn FnMut(…)` when sema resolved it to a bare Closure; since ADR
    // 0052 R5b it is a TraitObject and the unsize goes through the object
    // path, so this arm sees only the Closure types sema synthesises.
    if (TypeRef(to).kind() == LogosType::Kind::Closure &&
        (TypeRef(from).kind() == LogosType::Kind::Ref ||
         TypeRef(from).kind() == LogosType::Kind::MutRef) &&
        TypeRef(from).pointee() &&
        TypeRef(from).pointee().kind() == LogosType::Kind::Closure)
        return types_compatible(TypeRef(from).pointee(), to);
    // The unsize SOURCES of a trait object (the impl is expect_type's question,
    // asked on the coerced value): `&S` / `&mut S` → `&dyn Tr`,
    // `*const S` → `*const dyn Tr`. A struct VALUE is not one
    // (`get_area(r)` for `&dyn Area` is E0308, as in rustc), nor is a raw
    // pointer at a borrowed trait object.
    if (TypeRef(to).kind() == LogosType::Kind::Ptr && dyn_pointee_of(to) && TypeRef(from).kind() == LogosType::Kind::Ptr &&
        TypeRef(from).pointee() && TypeRef(from).pointee().kind() != LogosType::Kind::UnsizedDyn &&
        (TypeRef(from).mut_ptr() || !TypeRef(to).mut_ptr()))
        return true;
    if (TypeRef(to).kind() != LogosType::Kind::Ptr && dyn_pointee_of(to) &&
        (TypeRef(to).kind() == LogosType::Kind::Ref || TypeRef(from).kind() == LogosType::Kind::MutRef) &&
        (((TypeRef(from).kind() == LogosType::Kind::Ref ||
           TypeRef(from).kind() == LogosType::Kind::MutRef) &&
          TypeRef(from).pointee() &&
          (TypeRef(from).pointee().kind() == LogosType::Kind::Struct ||
           // ADR 0052 D5: a closure / fn value at a `dyn Fn*` object
           ((TypeRef(from).pointee().kind() == LogosType::Kind::Closure ||
             LogosType::is_fn_value_kind(TypeRef(from).pointee().kind())) &&
            TypeRef(to).handle_kind().fn != TypeRef::FnFamily::Unstated)))))
        return true;
    // Array-to-pointer decay: `&[T; N]` / `&mut [T; N]` → `*const T` / `*mut T`
    // (and `&T` / `&mut T`). The reference's runtime value IS the array base
    // pointer, which equals a pointer to element 0, so the decay is a no-op at
    // the LLVM level (no retype/codegen needed — both flow as `ptr`). This
    // restores the historical `&mut arr` thin-pointer form as a coercion now
    // that `&mut arr` is lowered to the precise `&mut [T; N]` (G162-2). Must
    // not WIDEN mutability: a shared `&[T; N]` only decays to a const/shared
    // element pointer.
    if ((from.kind() == LogosType::Kind::Ref || from.kind() == LogosType::Kind::MutRef) &&
        from.pointee() && from.pointee().kind() == LogosType::Kind::Array &&
        from.pointee().elem()) {
        bool from_mut = from.kind() == LogosType::Kind::MutRef;
        TypeRef aelem = from.pointee().elem();
        // ⚠ THE RAW-POINTER HALF OF THIS DECAY IS GONE (2026-09-16d). `&[T; N]`
        // / `&mut [T; N]` -> `*const T` / `*mut T` is NOT a Rust coercion:
        // rustc 1.98.1 refuses it with error[E0308] (measured, hand a05 and the
        // twins of bc_0914a_ptrcoerce_hb_d01 / bc_0914b_ptrcoerceland_hb_m10).
        // Registered in NEITHER divergence registry — DIVERGENCES.md A1-A17 has
        // no row, and `coerce.array.to-pointer-decay` in docs/spec/types.md is
        // an EXTRACTED DESCRIPTION of this very block carrying no `divergence`
        // field, so it blesses nothing. The legal spellings all still work and
        // are pinned as fixtures: `&mut a[0] as *mut T`, and
        // `(&mut a) as *mut [T; N] as *mut T`.
        // ⚠ AND REMOVING IT IS NOT ONLY A REFUSAL: this branch answered FIRST
        // for every Array pointee, so `&[T; N] -> *const [T; N]` fell into
        // `types_compatible(elem, [T; N])` and read false, shadowing the
        // general `&T -> *const T` branch below. That is soundness-queue row
        // arrayref_to_arrayptr_coercion_refused, CLOSED by this deletion.
        if ((to.kind() == LogosType::Kind::Ref || to.kind() == LogosType::Kind::MutRef) &&
            to.pointee() &&
            (from_mut || to.kind() == LogosType::Kind::Ref))
            return pointee_compatible_(aelem, to.pointee());
    }
    // &T → *const T, &mut T → *const T / *mut T (rustc): a shared reference
    // never becomes a mutable raw pointer.
    if ((TypeRef(from).kind() == LogosType::Kind::Ref || TypeRef(from).kind() == LogosType::Kind::MutRef) &&
        TypeRef(to).kind() == LogosType::Kind::Ptr &&
        TypeRef(from).pointee() && TypeRef(to).pointee()) {
        if (TypeRef(from).kind() == LogosType::Kind::Ref && TypeRef(to).mut_ptr()) return false;
        return pointee_compatible_(TypeRef(from).pointee(), TypeRef(to).pointee());
    }
    // No raw pointer → reference coercion (rustc has none: `&*p` in `unsafe`).
    // &mut T → &T coercion (shared ref from exclusive ref)
    if (TypeRef(from).kind() == LogosType::Kind::MutRef && TypeRef(to).kind() == LogosType::Kind::Ref &&
        TypeRef(from).pointee() && TypeRef(to).pointee())
        return pointee_compatible_(TypeRef(from).pointee(), TypeRef(to).pointee());
    // `&Vec<T>` → `&[T]` is Vec's Deref coercion, a rewrite (try_deref_coerce), not an acceptance.
    // &T → &T and &mut T → &mut T with compatible pointees (e.g. &{integer} → &i32)
    if (TypeRef(from).kind() == LogosType::Kind::Ref && TypeRef(to).kind() == LogosType::Kind::Ref &&
        TypeRef(from).pointee() && TypeRef(to).pointee())
        return pointee_compatible_(TypeRef(from).pointee(), TypeRef(to).pointee());
    if (TypeRef(from).kind() == LogosType::Kind::MutRef && TypeRef(to).kind() == LogosType::Kind::MutRef &&
        TypeRef(from).pointee() && TypeRef(to).pointee())
        return pointee_compatible_(TypeRef(from).pointee(), TypeRef(to).pointee());
    // *mut T → *const T coercion (dropping write permission is always safe).
    if (TypeRef(from).kind() == LogosType::Kind::Ptr && TypeRef(to).kind() == LogosType::Kind::Ptr &&
        TypeRef(from).mut_ptr() && !TypeRef(to).mut_ptr() &&
        TypeRef(from).pointee() && TypeRef(to).pointee())
        return pointee_compatible_(TypeRef(from).pointee(), TypeRef(to).pointee());
    // *const u8 (or any *T) → &tagged<TS> Trait coercion.
    // &tagged<TS> Trait is a thin pointer to a tagged object.  The caller passes
    // a raw *const u8 and the compiler reads the tag at dispatch time.
    if (TypeRef(to).kind() == LogosType::Kind::TaggedPtr && TypeRef(from).kind() == LogosType::Kind::Ptr)
        return true;
    // Class pointer covariance: *mut/const Derived is compatible with *const/mut Class
    // (same class — exact equality handled above; hierarchy checked in SemaChecker::compat)
    return false;
}

// ── type_str ─────────────────────────────────────────────────────────────────

// const-length-overhaul: decode a postfix (RPN) deferred-length expression back
// to a parenthesized infix string for diagnostics (`$N #1 +` → `(N + 1)`).
static std::string decode_len_expr_infix(std::string_view post) {
    std::vector<std::string> st;
    size_t i = 0, n = post.size();
    while (i < n) {
        while (i < n && post[i] == ' ') ++i;
        if (i >= n) break;
        size_t j = i; while (j < n && post[j] != ' ') ++j;
        std::string_view tok = post.substr(i, j - i);
        i = j;
        if (tok.empty()) continue;
        char c0 = tok[0];
        if (c0 == '#' || c0 == '$') {
            st.emplace_back(tok.substr(1));
        } else if (tok == "~") {
            if (st.empty()) return "<expr>";
            std::string a = st.back(); st.pop_back();
            st.push_back("(-" + a + ")");
        } else {
            if (st.size() < 2) return "<expr>";
            std::string b = st.back(); st.pop_back();
            std::string a = st.back(); st.pop_back();
            st.push_back("(" + a + " " + std::string(tok) + " " + b + ")");
        }
    }
    return st.size() == 1 ? st[0] : "<expr>";
}

static bool is_unit_ret_(TypeRef r) { return !r || r.kind() == LogosType::Kind::Void; }

// A pointer's pointee as rustc spells it: `*const (dyn Tr + Send)` (the auto traits bind looser than `*`).
static std::string pointee_str_(TypeRef p, bool source_form) {
    std::string r = type_str(p, source_form);
    return p && p.kind() == LogosType::Kind::UnsizedDyn && (p.trait_requires_send() || p.trait_requires_sync())
               ? "(" + r + ")" : r;
}
std::string type_str(TypeRef t, bool source_form) {
    if (!t) return "<null>";
    switch (TypeRef(t).kind()) {
    case LogosType::Kind::Void:   return g_type_str_display ? "()" : "void";
    case LogosType::Kind::I32:    return "i32";
    case LogosType::Kind::I64:    return "i64";
    case LogosType::Kind::F64:    return "f64";
    case LogosType::Kind::F32:    return "f32";
    case LogosType::Kind::Bool:   return "bool";
    case LogosType::Kind::U8:     return "u8";
    case LogosType::Kind::Str:    return "str";
    case LogosType::Kind::I8:     return "i8";
    case LogosType::Kind::I16:    return "i16";
    case LogosType::Kind::U16:    return "u16";
    case LogosType::Kind::I24:    return "i24";
    case LogosType::Kind::U24:    return "u24";
    case LogosType::Kind::I56:    return "i56";
    case LogosType::Kind::U56:    return "u56";
    case LogosType::Kind::U32:    return "u32";
    case LogosType::Kind::U64:    return "u64";
    case LogosType::Kind::I128:   return "i128";
    case LogosType::Kind::U128:   return "u128";
    case LogosType::Kind::Usize:  return "usize";
    case LogosType::Kind::Isize:  return "isize";
    case LogosType::Kind::Char:   return "char";
    // A const-generic argument (`V<2>`) carries its value: it is the type.
    case LogosType::Kind::IntLit:
        return t.const_val() ? std::to_string(*t.const_val()) : std::string("{integer}");
    case LogosType::Kind::WStaticLit: {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "@hs_%016llx",
                      (unsigned long long)(uint64_t)(TypeRef(t).const_val().value_or(0)));
        return std::string(buf);
    }
    case LogosType::Kind::FloatLit: return "{float}";
    case LogosType::Kind::Ptr:
        return std::string(TypeRef(t).zoned_ptr() ? (TypeRef(t).mut_ptr() ? "*zoned mut " : "*zoned ")
                                                  : (TypeRef(t).mut_ptr() ? "*mut " : "*const "))
             + pointee_str_(TypeRef(t).pointee(), source_form);
    case LogosType::Kind::Ref:
    case LogosType::Kind::MutRef: {
        std::string s = "&";
        // A MINTED region prints as ELIDED: the user wrote no name there, and a
        // diagnostic that invents one describes a type nobody wrote (and moves
        // every pinned `.expected`). See outlives.hpp::lt_is_minted.
        // A slice's or an object's (`&'a [T]`, `&'a str`, `&'a dyn Tr`) region prints in source form only.
        const std::string_view lt = TypeRef(t).lifetime();
        const bool shown = slice_ref_pointee_of(t) || dyn_pointee_of(t)
            ? source_form && !lt.empty() && !lt_is_minted(lt_written(lt))
            : !lt.empty() && ((!g_type_str_erase_regions && !lt_is_minted(lt)) || lt_is_fnptr_binder(lt));
        if (shown) { std::string l_ = lt_written(lt); s.append(lt_is_impl_anon(l_) ? std::string("'_") : l_); s += " "; }
        if (TypeRef(t).kind() == LogosType::Kind::MutRef) s += "mut ";
        return s + pointee_str_(TypeRef(t).pointee(), source_form);
    }
    case LogosType::Kind::Array: {
        // A symbolic length must print as its NAME. Printing arr_size() gave
        // "[T; 0]" for every unbound length — a diagnostic that describes a
        // type nobody wrote. A deferred EXPRESSION decodes back to infix.
        std::string asv(TypeRef(t).arr_size_var());
        if (asv.rfind(ARR_LEN_EXPR_PFX, 0) == 0)
            return std::format("[{}; {}]", type_str(TypeRef(t).elem(), source_form),
                               decode_len_expr_infix(std::string_view(asv).substr(ARR_LEN_EXPR_PFX.size())));
        if (!asv.empty())
            return std::format("[{}; {}]", type_str(TypeRef(t).elem(), source_form), asv);
        return std::format("[{}; {}]", type_str(TypeRef(t).elem(), source_form), TypeRef(t).arr_size());
    }
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct: {
        // MINTED regions are invisible here — see the Ref arm above. This name
        // is also the specialization key (`concrete_struct_name`), so a minted
        // arg leaking in would re-key every instantiation of a struct whose
        // lifetime args were elided at the use site.
        std::vector<std::string> vis_lts;
        for (auto& lt : TypeRef(t).lifetime_args())
            if ((!g_type_str_erase_regions && !lt_is_minted(lt)) || lt_is_fnptr_binder(lt)) vis_lts.push_back(lt_written(lt));
        const size_t n_args = g_type_str_display && g_display_arity ? (*g_display_arity)(t) : TypeRef(t).type_args().size();
        if (n_args == 0 && vis_lts.empty()) return nominal_name_(t, TypeRef(t).struct_name());
        { std::string r = nominal_name_(t, TypeRef(t).struct_name()) + "<";
          bool first = true;
          for (auto& lt : vis_lts) {
              if (!first) r += ", "; first = false;
              r += (lt.empty() || lt_is_impl_anon(lt)) ? "'_" : lt;
          }
          for (size_t i = 0; i < n_args; ++i) {
              if (!first) r += ", "; first = false;
              r += type_str(TypeRef(t).type_args()[i], source_form);
          }
          return r + ">"; } }
    case LogosType::Kind::Tuple: {
        std::string r = "(";
        for (size_t i = 0; i < TypeRef(t).tuple_elems().size(); ++i) {
            if (i) r += ", ";
            r += type_str(TypeRef(t).tuple_elems()[i], source_form);
        }
        if (TypeRef(t).tuple_elems().size() == 1) r += ",";
        return r + ")"; }
    case LogosType::Kind::UnsizedSlice:
        return std::format("[{}]", type_str(TypeRef(t).elem(), source_form));
    case LogosType::Kind::Closure: {
        // A WRITTEN `dyn Fn*` PRINTS AS ITSELF. Both the erased form and a
        // literal's type are Kind::Closure, and both printed `|T| -> R`, so
        // `Box<dyn Fn() -> i64>` and `Box<|| -> i64>` were ONE string — which
        // is how a family mismatch came out as "expected Box<|| -> i64>, got
        // Box<|| -> i64>", a message naming neither type nor reason. Source
        // form only, for the reason the literal id below gives.
        if (source_form && !TypeRef(t).trait_name().empty()) {
            std::string d = "dyn ";
            d += TypeRef(t).trait_name();
            d += "(";
            for (size_t i = 0; i < TypeRef(t).closure_params().size(); ++i) {
                if (i) d += ", ";
                d += type_str(TypeRef(t).closure_params()[i], source_form);
            }
            d += ") -> ";
            d += type_str(TypeRef(t).closure_ret(), source_form);
            return d;
        }
        std::string r = "|";
        for (size_t i = 0; i < TypeRef(t).closure_params().size(); ++i) {
            if (i) r += ", ";
            r += type_str(TypeRef(t).closure_params()[i], source_form);
        }
        r += "| -> ";
        r += type_str(TypeRef(t).closure_ret(), source_form);
        // ADR 0029 S1: NAME THE LITERAL WHEN TWO TYPES WOULD PRINT ONE STRING.
        // Since a literal's type is its own type, `|| -> i64 vs || -> i64` is a
        // real message about two different types — the class c3ca80270 has a
        // commit about, and the reason that commit exists.
        // ⚠ SOURCE FORM ONLY. The canonical `type_str` is the signature; the
        // symbol keys a literal by its def-path (ADR 0053 D3, the mangler).
        if (source_form && TypeRef(t).closure_literal_id()) {
            // AND ITS FAMILY, because that is what a mismatch against a written
            // `dyn Fn*` is ABOUT: rustc says "this closure only implements
            // `FnMut`" (E0525), and a reader handed two closure types with no
            // family on either cannot see which capability is missing.
            const char* fam = "";
            switch (TypeRef(t).closure_fn_family()) {
                case TypeRef::FnFamily::Fn:     fam = "Fn ";     break;
                case TypeRef::FnFamily::FnMut:  fam = "FnMut ";  break;
                case TypeRef::FnFamily::FnOnce: fam = "FnOnce "; break;
                case TypeRef::FnFamily::Unstated: break;
            }
            r += std::format(" {{{}closure#{:08x}}}", fam,
                             TypeRef(t).closure_literal_id());
        }
        return r; }
    case LogosType::Kind::FnPtr: {
        // T2-23: surface the extern ABI tag (struct_name; "" = default) so
        // an ABI mismatch reads `extern "C" fn() -> i32` vs `fn() -> i32`.
        std::string r;
        if (TypeRef(t).mut_ptr()) r += "unsafe ";
        std::string_view abi = TypeRef(t).struct_name();
        if (!abi.empty()) { r += "extern \""; r += abi; r += "\" "; }
        r += "fn(";
        for (size_t i = 0; i < TypeRef(t).closure_params().size(); ++i) {
            if (i) r += ", ";
            r += type_str(TypeRef(t).closure_params()[i], source_form);
        }
        if (TypeRef(t).c_variadic()) r += ", ...";
        r += ")";
        if (!(g_type_str_display && is_unit_ret_(TypeRef(t).closure_ret())))   // rustc: `fn(&i64)`
            r += " -> " + type_str(TypeRef(t).closure_ret(), source_form);
        return r; }
    case LogosType::Kind::FnItem: {
        // logos-core 1.4: render as `fn ITEM<name>(args) -> ret` — the
        // leading "fn ITEM<name>" makes it visually distinct from a bare
        // FnPtr in diagnostics. Auto-coerces to FnPtr at every use site,
        // so the user-facing surface still reads as FnPtr most of the
        // time; this form only surfaces when the FnItem identity itself
        // is a type error.
        // A diagnostic prints rustc's form, `fn(&mut i64, i64) -> i64 {replace::<i64>}`: the
        // item's signature, then its source name; the symbol is the name form's identity.
        if (g_type_str_display) {
            std::string abi;
            const std::string name = fn_item_source_name_(TypeRef(t).struct_name(), &abi);
            std::string r = std::string(TypeRef(t).mut_ptr() ? "unsafe " : "") +
                            (abi.empty() ? std::string("fn(") : "extern \"" + abi + "\" fn(");
            for (size_t i = 0; i < TypeRef(t).closure_params().size(); ++i)
                r += (i ? ", " : "") + type_str(TypeRef(t).closure_params()[i], source_form);
            if (std::string_view(TypeRef(t).enum_name()) == TypeRef::C_VARIADIC_MARK) r += ", ...";
            r += ")";
            if (!is_unit_ret_(TypeRef(t).closure_ret())) r += " -> " + type_str(TypeRef(t).closure_ret(), source_form);
            r += " {" + name;
            for (size_t i = 0; i < TypeRef(t).type_args().size(); ++i)
                r += (i ? ", " : "::<") + type_str(TypeRef(t).type_args()[i], source_form);
            return r + (TypeRef(t).type_args().empty() ? "}" : ">}");
        }
        std::string r = TypeRef(t).mut_ptr() ? "unsafe fn ITEM<" : "fn ITEM<";
        r += std::string(TypeRef(t).struct_name());
        if (!TypeRef(t).type_args().empty()) {
            r += "::<";
            for (size_t i = 0; i < TypeRef(t).type_args().size(); ++i) {
                if (i) r += ", ";
                r += type_str(TypeRef(t).type_args()[i], source_form);
            }
            r += ">";
        }
        r += ">(";
        for (size_t i = 0; i < TypeRef(t).closure_params().size(); ++i) {
            if (i) r += ", ";
            r += type_str(TypeRef(t).closure_params()[i], source_form);
        }
        if (std::string_view(TypeRef(t).enum_name()) == TypeRef::C_VARIADIC_MARK) r += ", ...";
        r += ")";
        if (!(g_type_str_display && is_unit_ret_(TypeRef(t).closure_ret())))
            r += " -> " + type_str(TypeRef(t).closure_ret(), source_form);
        return r; }
    // ⚠ THE ONE CASE WHERE THE NAME AND THE SOURCE ARE DIFFERENT STRINGS.
    // An enum's methods are emitted under its BARE name (`Result__ne`), and
    // `sema_expr`'s method dispatch builds that symbol as `type_str(recv) +
    // "__" + method` — so the NAME form must keep dropping the arguments, and
    // making it render them broke `impl Eq for Result` in the stdlib's own
    // build. The SOURCE form must render them: `render_type_src` feeds its
    // result into a synthesised block that is RE-PARSED, and a bare `Option`
    // re-parses to an enum with no arguments, no instance and no payload —
    // `sizeof::<Option<Arc<i32>>>()` inside a `println!` printed 4 for 8.
    // (The struct case above has no such split: a struct's methods are keyed
    // by `concrete_struct_name`, not by this function.)
    case LogosType::Kind::Enum: {
        std::vector<std::string> vis_lts;
        for (auto& lt : TypeRef(t).lifetime_args())
            if ((!g_type_str_erase_regions && !lt_is_minted(lt)) || lt_is_fnptr_binder(lt)) vis_lts.push_back(lt_written(lt));
        if (!source_form ||
            (TypeRef(t).type_args().empty() && vis_lts.empty()))
            return nominal_name_(t, TypeRef(t).enum_name());
        std::string r = nominal_name_(t, TypeRef(t).enum_name()) + "<";
        bool first = true;
        for (auto& lt : vis_lts) {
            if (!first) r += ", "; first = false;
            r += (lt.empty() || lt_is_impl_anon(lt)) ? "'_" : lt;
        }
        for (size_t i = 0; i < TypeRef(t).type_args().size(); ++i) {
            if (!first) r += ", "; first = false;
            r += type_str(TypeRef(t).type_args()[i], source_form);
        }
        return r + ">"; }
    case LogosType::Kind::UnsizedDyn: {
        std::string r = "dyn " + nominal_name_(t, TypeRef(t).trait_name());   // qualified as a nominal (Q5)
        auto ta = TypeRef(t).type_args();
        auto gb = TypeRef(t).gat_args();   // `dyn P<Out = T>`: names in assoc_type_name
        if (TypeRef(t).handle_kind().fn != TypeRef::FnFamily::Unstated) {   // Rust's `dyn Fn(A) -> R`
            r += "(";
            for (size_t i = 0; i < ta.size(); ++i) r += (i ? ", " : "") + type_str(ta[i], source_form);
            r += ")";
            if (TypeRef o = object_binding(t, "Output"); o && TypeRef(o).kind() != LogosType::Kind::Void)
                r += " -> " + type_str(o, source_form);
        } else if (!ta.empty() || !gb.empty()) {
            r += "<";
            for (size_t i = 0; i < ta.size(); ++i) {
                if (i) r += ", ";
                r += type_str(ta[i], source_form);
            }
            std::string names(TypeRef(t).assoc_type_name());
            size_t pos = 0;
            for (size_t i = 0; i < gb.size(); ++i) {
                size_t c = names.find(',', pos);
                std::string nm = names.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
                pos = c == std::string::npos ? names.size() : c + 1;
                if (i || !ta.empty()) r += ", ";
                r += nm + " = " + type_str(gb[i], source_form);
            }
            r += ">";
        }
        // Rust's spelling: `Box<dyn Tr + Send>`, `&(dyn Tr + Sync)`, `&mut dyn Tr`.
        if (TypeRef(t).trait_requires_send()) r += " + Send";
        if (TypeRef(t).trait_requires_sync()) r += " + Sync";
        return r; }
    case LogosType::Kind::TaggedPtr:   return "&tagged<" + std::string(TypeRef(t).struct_name()) + "> " + std::string(TypeRef(t).trait_name());
    case LogosType::Kind::TypeVar:
        // An open local-inference variable reads as Rust's hole, `_`.
        if (std::string_view(TypeRef(t).type_var_name()).starts_with("?i")) return "_";
        return std::string(TypeRef(t).type_var_name());
    case LogosType::Kind::ConstVar: {
        // A deferred const-arg EXPRESSION rides a postfix-encoded ConstVar name
        // — decode it back to infix for diagnostics.
        std::string nm(TypeRef(t).type_var_name());
        if (nm.rfind(ARR_LEN_EXPR_PFX, 0) == 0)
            return decode_len_expr_infix(std::string_view(nm).substr(ARR_LEN_EXPR_PFX.size()));
        return nm;
    }
    case LogosType::Kind::AssocType: {
        std::string r = type_str(TypeRef(t).assoc_base(), source_form) + "::" + std::string(TypeRef(t).assoc_type_name());
        if (!TypeRef(t).gat_args().empty()) {
            r += "<";
            for (size_t i = 0; i < TypeRef(t).gat_args().size(); ++i) {
                if (i) r += ", ";
                r += type_str(TypeRef(t).gat_args()[i], source_form);
            }
            r += ">";
        }
        return r;
    }
    case LogosType::Kind::ImplTrait:   return "impl " + std::string(TypeRef(t).struct_name());
    case LogosType::Kind::Generic:     return "generic " + std::string(TypeRef(t).struct_name());
    case LogosType::Kind::CfgSlotType: return "<cfg-slot-type>";
    case LogosType::Kind::Error:       return "<error>";
    case LogosType::Kind::Never:       return "!";
    case LogosType::Kind::InferredType: return "_";
    }
    return "<unknown>";
}

// ── SemaChecker method definitions ───────────────────────────────────────────

lir::LProgram SemaChecker::run(const std::vector<writ::Writ>& asts,
                                const std::vector<std::string>& filenames,
                                const std::vector<bool>& from_binary) {
    filenames_ = &filenames;
    from_binary_ = from_binary.empty() ? nullptr : &from_binary;
    // Coexistence: type-keyed symbol names (mono insts, drop glue, vtables,
    // type_id helpers) qualify by the owning module. pkg_module_ids_ is filled
    // during collect below; the guard holds a live pointer so post-collect
    // mangling sees the complete map. Matches mono/mlir so def==use.
    TypeModuleScope _type_module_scope(&pkg_module_ids_);

    const bool sema_phase_timing = []{
        const char* e = std::getenv("LOGOS_SEMA_PHASE_TIMING");
        return e && e[0] && e[0] != '0';
    }();
    auto t_phase = std::chrono::steady_clock::now();
    auto sema_tick = [&](const char* label) {
        if (!sema_phase_timing) return;
        auto now = std::chrono::steady_clock::now();
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - t_phase).count();
        std::fprintf(stderr, "[sema-phase] %-24s %6ld us\n", label, (long)us);
        t_phase = now;
    };

    lir::LProgram prog;
    if (cache_ && cache_->impl()->tables_lent) cache_->impl()->tables_lent->mp_return_tables_();
    // M5 step 3a: if a cache is wired in, plug its shared TypePool into
    // this LProgram. All subsequent alloc()s land in the cache's arena,
    // so TypeRefs survive past mono_pass(std::move(prog)) — cache holds
    // an independent refcount on the same TypePoolImpl.
    if (cache_) {
        prog.type_pool = cache_->shared_pool().shared_clone();
        // M5 step 5: alias prog's LIR pools to the cache-held shared_ptrs.
        // Without this, cached LExpr*/LBlock*/etc. (e.g. via
        // wstatic_registry) dangle as soon as mono's out_ pool refcount
        // drops to zero. Cache's shared_ptr holds the storage alive.
        if (cache_->impl()->writ_val_pool)  prog.writ_val_pool_  = cache_->impl()->writ_val_pool;
        if (cache_->impl()->closure_pool)     prog.closure_pool_     = cache_->impl()->closure_pool;
    }
    pool_ = &prog.type_pool;  // bind so all alloc()s share prog's arena
    funcs_.bind(pool_), generic_funcs_.bind(pool_);   // and the archive entries read on demand

    // M5 step 3b+5a+5c: install cached symbol tables + restore the
    // wstatic_registry. The shared block/writ_val/closure pools keep cached
    // raw handles valid; Step 5b's per-binary-AST skip in collect keeps user ASTs
    // re-walking each call (so strict validation still fires) without
    // tripping ODR-less duplicate checks; Step 5c's user-pkg filter in
    // take_snapshot ensures the persisted state contains binary-origin
    // entries only.
    if (cache_ && cache_->impl()->snapshot) {
        for (auto& [hash, lit] : cache_->impl()->snapshot->wstatic_registry)
            if (lit && lit.addr())
                lir_mirror_map_put_ref(prog, prog.wstatic_registry_,
                                       std::to_string(hash), lit.addr());
        prog.wstatic_cfgs.insert(cache_->impl()->snapshot->wstatic_cfgs.begin(),
                                 cache_->impl()->snapshot->wstatic_cfgs.end());
        prog.opaque_hidden.insert(cache_->impl()->snapshot->opaque_hidden.begin(),
                                  cache_->impl()->snapshot->opaque_hidden.end());
        install_snapshot(std::move(cache_->impl()->snapshot));
    } else if (const char* e = std::getenv("LOGOS_SEMA_PERSIST"); !(e && e[0] == '0') && !delta_start_idx_) {
        persist_install_(asts, prog);   // ADR 0045 R4c
    }
    // Set cur_prog_ before `collect` so LIT_WSTATIC encountered inside
    // type-alias rhs / supertrait bounds / etc. can register into
    // prog.wstatic_registry_ during collection. Otherwise alias-routed
    // WritStatic const-args produce TypeRefs whose hash is in
    // const_val but whose literal never lands in the registry, and
    // mono later fails to materialise `__const_param:CFG`.
    cur_prog_ = &prog;
    // ADR 0030 L0: the lang-item table (filled by collect's pre-pass into
    // prog.lang_items) is this phase's from the start of collection on.
    LangItemsScope _lang_items_scope(&prog.lang_items);
    const std::function<size_t(TypeRef)> display_arity = [this](TypeRef t) {
        auto ta = t.type_args();
        size_t n = ta.size();
        auto [pkg, si] = struct_of(t);
        if (!si || si->type_params.size() != n) return n;
        while (n > 0 && si->type_params[n - 1].default_type && types_equal(si->type_params[n - 1].default_type, ta[n - 1])) --n;
        return n;
    };
    struct DisplayArity {
        const std::function<size_t(TypeRef)>* prev;
        ~DisplayArity() { set_display_arity(prev); }
    } _display_arity{set_display_arity(&display_arity)};

    init_primitives();
    sema_tick("init_primitives");
    phase_ = SemaPhase::Collect;
    collect(asts);
    sema_tick("collect");
    // Module system: hand the package→module-id map to mono for synthesised
    // method-call qualification. Filled during collect() across all files.
    for (auto& [k, v] : pkg_module_ids_)
        lir_mirror_map_put_str(prog, prog.pkg_module_ids, k, v);

    // G156-1: build the ambiguous-type-name set from the full transitive type
    // universe collected above (own + binary-dependency struct/enum decls) and
    // install it for the lower_program mangle phase. structs_/enums_ are keyed
    // `pkg::name` (or bare); the owning pkg comes from the SemaInfo. Must be
    // byte-identical to the sets mono/mlir_gen build from prog.structs/enums so
    // definition==use across phases (and across builds in a dependency chain).
    // Collect is finished, so the symbol tables hold every key this run will
    // split. Audit them BEFORE the first `rfind("::")` consumer below (and
    // before the snapshot that carries them into the next call's
    // install_snapshot, whose const-index rebuild is another one).
    check_symbol_key_separators();
    check_trait_def_identity();
    check_value_def_identity();
    check_impl_members_();
    if (!metaprog_mode_) check_lint_attrs_(asts);   // the final sema checks them; a metaprog round's are its copies
    if (std::getenv("LOGOS_SEMA_PERSIST_DUMP")) persist_dump_(asts);

    if (!result_.ok()) {
        prog.diags = std::move(result_);
        return prog;
    }

    phase_ = SemaPhase::Lower;
    lower_program(asts, prog);
    sema_tick("lower_program");
    check_deferred_opaque_auto_();
    if (!metaprog_mode_) {   // ADR 0058 D2: an opaque alias no item defines
        StrSet named;   // an item naming it in `#[define_opaque]` reports there instead
        for (auto& [f, ks] : define_opaque_) named.insert(ks.begin(), ks.end());
        std::vector<std::string> open;
        for (auto& [k, td] : tait_defs_) if (td.user && !prog.opaque_hidden.count(k) && !named.count(k)) open.push_back(k);
        std::sort(open.begin(), open.end());
        for (auto& k : open) {
            file_ = tait_defs_[k].file; node_line_ = tait_defs_[k].line; node_span_ = 0; ctx_.clear();
            error(std::format("unconstrained opaque type: `{}` must be used in combination with a concrete type "
                              "within the same crate", tait_defs_[k].alias));
        }
    }
    check_lint_expectations_();
    // ADR 0045 R4d: after lowering, so the tables carry what lowering registers.
    if (sema_persist::producer_armed() && result_.ok()) persist_produce_(asts, prog);

    // Ask THIS engine about every struct it knows, so that what it answers can
    // be checked against `llvm::DataLayout` later (verify_layout_engines reads
    // the ledger). Without the sweep the ledger holds only the handful of types
    // a DST access or `offset_of!` happened to size, and "sema agrees" would be
    // a statement about almost nothing. Off unless LOGOS_VERIFY_LAYOUT is set.
    // Generic TEMPLATES are skipped: they have no layout until instantiated —
    // mono's sweep covers the instantiations, which is where they get one.
    // BEFORE take_snapshot() below: that MOVES the symbol tables out of this
    // checker, and a sweep after it reads an empty registry and records
    // nothing — a check that looked at zero types and said nothing was wrong.
    if (layout::recording_enabled()) {
        for (auto& [sdef, ssi] : structs_) {
            if (!ssi.type_params.empty()) continue;
            TypeRef st = make_struct_type(defs_[sdef].name, ssi.package);
            if (!st) continue;
            logos::compiler::StrSet seen;
            (void)sema_abi_layout(st, seen);
        }
    }

    // M5 step 3b: snapshot symbol tables for the next sema_lower call.
    // lower_program reads the tables but never mutates them (verified by
    // grep across sema_expr/stmt/decl), so taking the snapshot now is
    // semantically equivalent to taking it right after collect. The
    // tables move OUT of *this* checker — fine because this checker is
    // destroyed when run() returns; the LProgram already has everything
    // it needs from the maps via TypeRefs and LIR items.
    //
    // Also sync the cache's TypePool handle to prog.type_pool so the
    // next call's shared_clone returns a valid (refcount-bumped) handle
    // to the same TypePoolImpl. Without this the cache's pool stays
    // empty (default-constructed) and each call gets a fresh impl,
    // dangling the snapshot's TypeRefs once prog goes out of scope.
    const char* persist_env = std::getenv("LOGOS_SEMA_PERSIST_CHECK");
    const bool persist_check = persist_env && persist_env[0] == '1';
    if (cache_) {
        cache_->impl()->shared_pool = prog.type_pool.shared_clone();
        // M5 step 5: keep refcounts on the LIR pools so cached
        // LExpr*/LBlock*/etc. survive past mono's out_ destruction.
        cache_->impl()->writ_val_pool  = prog.writ_val_pool_;
        cache_->impl()->closure_pool     = prog.closure_pool_;
        mp_kept_whole_ = mp_kept_ && !cache_->impl()->keep_user_state;
        cache_->impl()->snapshot = take_snapshot(mp_kept_whole_);
        // M5 step 5a: also capture prog.wstatic_registry_ (per-LProgram
        // field, not in SemaChecker). With pools shared above the LExpr*
        // entries here stay alive for the next call.
        {
            const writ::Arena* arena = prog.type_pool.arena();
            prog.wstatic_registry_.for_each(
                [&](std::string_view key, writ::AnyVal av) {
                    if (av.is_null()) return;
                    uint64_t hash = std::strtoull(std::string(key).c_str(), nullptr, 10);
                    cache_->impl()->snapshot->wstatic_registry[hash] =
                        lir_view::ExprRef(arena, av);
                });
            cache_->impl()->snapshot->wstatic_cfgs.insert(prog.wstatic_cfgs.begin(), prog.wstatic_cfgs.end());
        }
        if (persist_check)
            sema_persist_check_(*cache_->impl()->snapshot, prog.type_pool, asts);
    } else if (persist_check) {
        // No cache (the emit-module build): check the whole tables, then put them back.
        auto s = take_snapshot(/*whole=*/true);
        s->metaprog_targets = metaprog_targets_;
        sema_persist_check_(*s, prog.type_pool, asts);
        install_snapshot(std::move(s));
    }

    // Enforce the "one eidos per (genos, tag-system)" invariant at compile
    // time.  Two different impl targets that end up with the same
    // (tag_system, type_code) pair would overwrite each other in the
    // dispatch table (and trigger a link-time collision via the sentinel
    // globals in mlir_gen_dyn.cpp).  Surface a clearer diagnostic here.
    {
        StrMap<std::string> seen;
        for (const auto& de : prog.dispatch_entries) {
            if (de.type_code() == 0) continue;
            auto key = std::string(de.tag_system()) + "#" + std::to_string(de.type_code());
            auto impl_type_name = std::string(de.impl_type_name());
            auto [it, inserted] = seen.emplace(std::move(key), impl_type_name);
            if (!inserted && it->second != impl_type_name) {
                ctx_.clear();
                error(std::format(
                    "two eide register for genos type_code {} in tag system '{}': "
                    "'{}' and '{}' — only one eidos per (genos, tag-system) is allowed",
                    de.type_code(), de.tag_system(),
                    it->second, impl_type_name));
            }
        }
    }

    // Phase 7 slice 12: validate `#[metaprog_handler(...)]` registrations.
    // Hook fn must be a non-extern, non-generic free fn taking a single
    // `*const u8` parameter (target node ptr) and returning ().
    // Trigger names must be unique across the program — collisions would
    // make handler dispatch ambiguous.
    {
        for (const auto& mh : metaprog_handlers_) {
            ctx_ = std::format("fn {}", mh.hook_fn);
            node_line_ = 0;
            node_span_ = 0;
            if (mh.trigger == "<missing>") {
                error("#[metaprog_handler] requires a string-literal trigger name, e.g. #[metaprog_handler(\"derive_debug\")]");
                continue;
            }
            // Phase 7 slice 14: multiple handlers per trigger are allowed —
            // all fire on each match in source-declaration order. No
            // dedup of the (trigger, hook_fn) pair: registering the same
            // fn twice would call it twice, which is the user's bug.
            // mh.hook_fn was captured as the bare AST name; the actual
            // emitted symbol may carry `pkg$base__f__sig` mangling.
            auto* mph_pool = prog.type_pool.impl();
            lir_view::FunctionView fn;
            for (const auto& f : prog.functions)
                if (bare_fn_name(f.name()) == mh.hook_fn) { fn = f; break; }
            if (!fn) { error("#[metaprog_handler] not a free fn"); continue; }
            if (fn.is_extern())
                error("#[metaprog_handler] cannot be applied to extern fn");
            if (!fn.type_params_empty())
                error("#[metaprog_handler] hook must not be generic");
            auto fn_params = fn.params();
            if (fn_params.size() != 1) {
                error("#[metaprog_handler] hook must take exactly one parameter (target_offset: u32)");
                continue;
            }
            // Param is the AnyVal-style offset of the triggered item
            // within the module's Writ doc. Hooks reconstruct the
            // node via AnyVal::from_offset(target_offset) + existing
            // WritView/OView API.
            auto pt = TypeRef(fn_params[0].type(mph_pool));
            if (pt.kind() != LogosType::Kind::U32)
                error("#[metaprog_handler] hook param must be u32 (offset of triggered item)");
            TypeRef fn_ret = fn.ret_type(mph_pool);
            if (fn_ret && TypeRef(fn_ret).kind() != LogosType::Kind::Void)
                error("#[metaprog_handler] hook must return ()");
        }
    }

    // B-gn-05: every specialisation `fn helper<Foo>` needs a generic `fn
    // helper<T>` to specialise on; otherwise the def silently disappears
    // (lowered into prog.specializations, never resolved at call sites)
    // and the user gets a misleading "undefined function 'helper'".
    {
        std::set<std::string> generic_bases;
        for (auto& f : prog.functions) {
            if (!f.type_params_empty())
                generic_bases.insert(std::string(bare_fn_name(f.name())));
        }
        for (auto& s : prog.specializations) {
            // s->name is the bare base (e.g. "helper" / "describe").
            if (!generic_bases.count(std::string(bare_fn_name(s.name())))) {
                ctx_  = std::format("fn {}", s.name());
                file_ = std::string(s.source_file());
                node_line_ = 0;
                node_span_ = 0;
                error(std::format(
                    "specialisation 'fn {}<...>' has no generic counterpart "
                    "'fn {}<T>' to specialise on. If you meant a regular "
                    "free fn, rename the type parameter so it doesn't shadow "
                    "an existing type.",
                    s.name(), s.name()));
            }
        }
    }

    prog.diags      = std::move(result_);
    // Stage E: build the Writ mirror views for the handler/target tables at
    // the move-into-prog point (prog is the host for the decl mirrors).
    prog.metaprog_handlers.clear();
    prog.metaprog_handlers.reserve(metaprog_handlers_.size());
    for (const auto& mh : metaprog_handlers_) {
        namespace mhk = lir_schema::mp_handler_keys;
        DeclBuilder b(prog, lir_schema::decl::Code::MetaprogHandler, /*cap=*/6);
        b.str(mhk::TRIGGER, mh.trigger);
        b.str(mhk::HOOK_FN, mh.hook_fn);
        // UnitGraph §1.4 — provider side of a Trigger edge.
        if (mh.def_ast_idx >= 0) b.i64(mhk::DEF_AST_IDX, mh.def_ast_idx);
        if (!mh.def_source_file.empty()) b.str(mhk::DEF_SOURCE_FILE, mh.def_source_file);
        prog.metaprog_handlers.push_back(b.view<lir_view::MetaprogHandlerView>());
    }
    prog.metaprog_targets.clear();
    prog.metaprog_targets.reserve(metaprog_targets_.size());
    for (const auto& mt : metaprog_targets_) {
        namespace mtk = lir_schema::mp_target_keys;
        DeclBuilder b(prog, lir_schema::decl::Code::MetaprogTarget, /*cap=*/5);
        b.i64(mtk::AST_IDX, (int64_t)mt.ast_idx);
        b.i64(mtk::ITEM_OFFSET, (int64_t)mt.item_offset);
        b.str(mtk::TRIGGER, mt.trigger);
        if (!mt.home.empty()) b.str(mtk::HOME, mt.home);
        prog.metaprog_targets.push_back(b.view<lir_view::MetaprogTargetView>());
    }
    prog.pending_trait_facts.clear();
    for (const auto& mt : metaprog_targets_) {
        if (mt.target_name.empty()) continue;
        for (const auto& mh : metaprog_handlers_)
            if (mh.trigger == mt.trigger && !mh.implements.empty())
                prog.pending_trait_facts.emplace_back(mh.implements, mt.target_name);
    }

    // Stage 3g.1: populate prog.mirror_table after lowering completes. With
    // pool_ bound to prog.type_pool throughout sema, mirror offsets and
    // TypeRef offsets share the same arena from the start.
    lir_mirror_emit_into(prog, *prog.mirror_table);

    return prog;
}

void SemaChecker::init_primitives() {
    auto ap = [&](LogosType::Kind k) {
        LogosTypeBuilder t; t.kind = k;
        prims_[int(k)] = pool_->alloc(t);
    };
    ap(LogosType::Kind::Void);
    ap(LogosType::Kind::I32);
    ap(LogosType::Kind::I64);
    ap(LogosType::Kind::F64);
    ap(LogosType::Kind::F32);
    ap(LogosType::Kind::Bool);
    ap(LogosType::Kind::U8);
    ap(LogosType::Kind::I8);
    ap(LogosType::Kind::I16);
    ap(LogosType::Kind::U16);
    ap(LogosType::Kind::U32);
    ap(LogosType::Kind::U64);
    ap(LogosType::Kind::I24);
    ap(LogosType::Kind::U24);
    ap(LogosType::Kind::I24);
    ap(LogosType::Kind::I56);
    ap(LogosType::Kind::U24);
    ap(LogosType::Kind::U56);
    ap(LogosType::Kind::I128);
    ap(LogosType::Kind::U128);
    ap(LogosType::Kind::Usize);
    ap(LogosType::Kind::Isize);
    ap(LogosType::Kind::Char);
    ap(LogosType::Kind::IntLit);
    ap(LogosType::Kind::FloatLit);
    ap(LogosType::Kind::Error);
    ap(LogosType::Kind::Never);
    ap(LogosType::Kind::InferredType);
}

TypeRef SemaChecker::lookup_type_by_name(std::string_view name) {
    if (name == "i32")  return prim(LogosType::Kind::I32);
    if (name == "i64")  return prim(LogosType::Kind::I64);
    if (name == "f64")  return prim(LogosType::Kind::F64);
    if (name == "f32")  return prim(LogosType::Kind::F32);
    if (name == "bool") return prim(LogosType::Kind::Bool);
    if (name == "u8")   return prim(LogosType::Kind::U8);
    if (name == "i8")   return prim(LogosType::Kind::I8);
    if (name == "i16")  return prim(LogosType::Kind::I16);
    if (name == "u16")  return prim(LogosType::Kind::U16);
    if (name == "u32")  return prim(LogosType::Kind::U32);
    if (name == "u64")  return prim(LogosType::Kind::U64);
    if (name == "i24")  return prim(LogosType::Kind::I24);
    if (name == "u24")  return prim(LogosType::Kind::U24);
    if (name == "i56")  return prim(LogosType::Kind::I56);
    if (name == "u56")  return prim(LogosType::Kind::U56);
    if (name == "i128") return prim(LogosType::Kind::I128);
    if (name == "u128") return prim(LogosType::Kind::U128);
    if (name == "usize") return prim(LogosType::Kind::Usize);
    if (name == "isize") return prim(LogosType::Kind::Isize);
    if (name == "char")  return prim(LogosType::Kind::Char);
    if (name == "void") return prim(LogosType::Kind::Void);
    if (name == "!")    return prim(LogosType::Kind::Never);
    if (name == "str") {
        // Rust's `str`: the unsized string slice. `&str` is the value; `str` by
        // value is refused (E0277).
        return str_t();
    }
    auto tvit = current_type_params_.find(std::string(name));
    if (tvit != current_type_params_.end()) return tvit->second;
    // Type alias: check current package and imports too
    {
        auto ukey = std::string(name);
        auto check_alias = [&](auto it) -> TypeRef {
            if (it == type_aliases_.end() || !it->second.type_params.empty())
                return nullptr;
            // A lifetime-only alias written bare (`Vec<Row>` for `type Row<'a> = (i64, &'a str)`):
            // its regions are elided, as a lifetime-only struct's are (rustc admits).
            if (!it->second.lifetime_params.empty()) {
                TypeRef t0 = it->second.type;
                if (!t0 || TypeRef(t0).kind() == LogosType::Kind::Error) return nullptr;
                logos::compiler::StrMap<std::string> el;
                for (auto& lp : it->second.lifetime_params) el[lp] = std::string{};
                return subst_type_sema(t0, {}, el);
            }
            // LAZY: an alias whose RHS could not resolve at declaration time
            // (its `typeof(container …)` names a config const a later metaprog
            // round emits) kept its AST — re-resolve it HERE, where the name is
            // wanted and the round that defines it may already have run. The
            // resolved type is cached back, so this costs one retry, once.
            TypeRef t = it->second.type;
            const bool unresolved = !t || TypeRef(t).kind() == LogosType::Kind::Error;
            // An Error INSIDE (`ClusteredTable<i64, <error>::Handle>`, a projection over a `typeof(C)` whose
            // config is a later round's) retries too, but quietly: a failed retry keeps the cached type and
            // none of its diagnostics (it may run before the container is even collected).
            const bool nested = !unresolved && type_contains_error(t);
            if ((unresolved || nested) && !it->second.rhs_node.is_null()) {
                auto* saved_holder = holder_;
                if (it->second.holder) holder_ = it->second.holder;
                const size_t dmark = result_.diags.size(), bmark = lit_deferred_bounds_.size();
                TypeRef fresh = resolve_type(it->second.rhs_node);
                holder_ = saved_holder;
                if (fresh && !type_contains_error(fresh)) {
                    it->second.type = fresh;
                    return fresh;
                }
                if (nested) {
                    result_.diags.resize(dmark);
                    lit_deferred_bounds_.resize(bmark);
                    return t;
                }
                return nullptr;      // still pending — let the caller diagnose
            }
            return t;
        };
        if (auto t = check_alias(alias_find(ukey))) return t;
    }
    // Q1 row 2: Rust resolves a name PER SCOPE — the package's own items, then
    // imports, then the root — every nominal kind at once. Searching all tiers
    // for a struct before any enum let an imported struct beat an enum this
    // package declares. Rank first, privacy-free; the winner is then looked up
    // by its own (privacy-checking) finder below. Equal tiers keep the kind
    // order struct, datatype, enum.
    {
        auto rank = [&](const std::string& pkg) { return pkg == cur_package_ ? 0 : pkg.empty() ? 2 : 1; };
        auto [sp, s0] = lookup_qualified_<false>(structs_, name);
        auto [dp, d0] = lookup_qualified_<false>(datatypes_, name);
        auto [ep, e0] = lookup_qualified_<false>(enums_, name);
        const int rs = s0 ? rank(sp) : 9, rd = d0 ? rank(dp) : 9, re = e0 ? rank(ep) : 9;
        const int best = std::min({rs, rd, re});
        if (best < 9 && rs != best) {
            if (rd == best) { auto [dpkg, dsi] = find_datatype_by_name(name); if (dsi) return make_datatype_type(name, dpkg); }
            else if (re == best) { auto [epkg, esi] = find_enum_by_name(name); if (esi) return make_enum_type(name, epkg); }
        }
    }
    {
        auto [spkg, ssi] = find_struct_by_name(name);
        if (ssi) {
            // §3 Wave 9 — bare `Pair` (no `<…>`) over a generic struct
            // whose type-params all have defaults resolves to the
            // defaulted instantiation `Pair<default0, default1, …>`.
            // resolve_type_generic_inst already handles this for the
            // `Pair<X>` (GENERIC_INST) path; mirror it here so a plain
            // TYPE_REF annotation `let p: Pair` matches the construction
            // shape `Pair { a, b }` instead of producing the unsubst'd
            // `Pair` with no args. Only applies when ALL params default.
            if (!ssi->type_params.empty()) {
                std::vector<TypeRef> args;
                bool all_default = true;
                SemaSubst dsubst;
                for (auto& tp : ssi->type_params) {
                    if (!tp.default_type) { all_default = false; break; }
                    TypeRef d = dsubst.empty() ? tp.default_type
                                               : subst_type_sema(tp.default_type, dsubst);
                    args.push_back(d);
                    dsubst[tp.name] = d;
                }
                if (all_default && !args.empty()) {
                    std::vector<std::string> lt_args;
                    return make_generic_struct(name, std::move(args), std::move(lt_args), spkg);
                }
            }
            return make_struct_type(name, spkg);
        }
    }
    {
        auto [dpkg, dsi] = find_datatype_by_name(name);
        if (dsi) return make_datatype_type(name, dpkg);
    }
    {
        auto [epkg, esi] = find_enum_by_name(name);
        if (esi) return make_enum_type(name, epkg);
    }
    return nullptr;
}

// ── Drop/move helpers ────────────────────────────────────────────────────────

// Is this struct TYPE INSTANCE Copy? Consults unconditional copy_types_
// first, then conditional_copy_ (`impl<P: Copy> Copy for Pin<P>`): Copy iff
// every recorded type-arg position holds a non-move (Copy) type. A TypeVar
// arg recurses into is_move_type's TypeVar leaf, which honors `T: Copy`
// bounds in generic bodies.
bool SemaChecker::struct_type_is_copy(TypeRef x) const {
    std::string nm(TypeRef(x).struct_name());
    // ── A LOOKUP KEY IS NOT AN IDENTITY ──────────────────────────────────
    // This used to be `copy_types_.count(nm)` on the BARE struct name, so a
    // user `struct TypeId` read the STDLIB TypeId's Copy verdict. MEASURED
    // 2026-08-21 over all 421 stdlib struct names: 36 of them make a
    // same-named user struct Copy, which means its Drop-carrying field's glue
    // runs ZERO times and a use-after-move is admitted — a soundness hole, not
    // a diagnostic difference. (`struct TypeId { v: Inner_ }` with a printing
    // `impl Drop for Inner_` printed nothing at all; the `TidX` control printed
    // `D7 D7`.)
    //
    // Both spellings are registered (see the two insert sites: the explicit
    // `impl Copy` in sema_collect and compute_auto_copy_types' fixpoint), so a
    // type that CARRIES a package is answered by its QUALIFIED key alone.
    // Falling through to the bare slot is precisely the collision, so this
    // lookup deliberately does NOT do it — unlike find_struct_repr_, where the
    // bare slot is a real fallback for names that never had a package. Here
    // the bare slot answers only a package-less TypeRef (generic parameter
    // substitution, mono-produced instances), which is what it was always for.
    std::string_view pkg = TypeRef(x).pkg_name();
    DefId qkey = type_id(pkg, nm);
    if (qkey && copy_types_.count(qkey)) return true;
    DefId bare_id = type_id({}, nm);
    if (pkg.empty() && bare_id && copy_types_.count(bare_id)) return true;
    auto cond_it = qkey ? conditional_copy_.find(qkey) : conditional_copy_.end();
    if (cond_it == conditional_copy_.end() && pkg.empty() && bare_id)
        cond_it = conditional_copy_.find(bare_id);
    if (auto it = cond_it; it != conditional_copy_.end()) {
        auto targs = TypeRef(x).type_args();
        for (size_t pos : it->second) {
            if (pos >= targs.size() || !targs[pos]) return false;
            TypeRef a = targs[pos];
            // The impl's `P: Copy` bound must actually hold for this argument.
            // `!is_move_type` is the Copy proxy used elsewhere, but it
            // misclassifies `&mut T`: a mutable reference owns nothing (not a
            // move type in the drop-glue sense) yet is NOT Copy — it is affine
            // (reborrowed, never duplicated). Without the MutRef guard,
            // `Pin<&mut T>` (the stdlib's `impl<P: Copy> Copy for Pin<P>`) is
            // silently bitwise-copied into two live &mut aliases. Treat it as
            // non-Copy so the instance is move-tracked instead.
            if (is_move_type(a) || TypeRef(a).exclusive_borrow())
                return false;
        }
        return true;
    }
    return false;
}

bool SemaChecker::is_move_type(TypeRef t) const {
    // Shared aggregate-recursion skeleton (moveclass::is_move_type); the leaf /
    // struct / enum callbacks below reproduce sema's exact semantics.
    auto leaf = [&](TypeRef x) -> std::optional<bool> {
        // A closure whose ONLY Fn-family capability is `FnOnce` is AFFINE: `call_once`
        // takes self BY VALUE, so the call consumes it and a second one is a use after move (#440).
        if (TypeRef(x).kind() == LogosType::Kind::Closure &&
            TypeRef(x).closure_fn_family() == TypeRef::FnFamily::FnOnce)
            return true;
        // TypeVar — generic body. We don't know if T resolves to a Copy or move
        // type at sema; treat as move (conservative). If T resolves to Copy at
        // mono, the suppressed scope-exit drop is harmless (Copy has no Drop). If
        // T resolves to a move-type, the suppression avoids double-free across
        // slots that bitwise-share the value (Vec.push/remove, `let v: T = *ptr`).
        // Cross-arm move pollution is handled by lower_match/lower_if save/restore.
        // A projection over a type parameter (`M::Out`) is as opaque as the
        // parameter: move unless an equality bound names the type or a Copy
        // bound (`type Out: Copy`, `where M::Out: Copy`) says otherwise. It was
        // a Copy-like leaf, so `let a = p.a;` never moved `p.a` (dropped twice)
        // and no local of the type was dropped at all.
        if (is_generic_projection(x)) {
            if (TypeRef n = normalize_assoc_eq(x); n != x) return is_move_type(n);
            // KEY-IDENTITY: the projection's own type spelling in the signature
            // being checked, the key resolve_type_assoc_ref stores its bounds
            // under — the type-parameter namespace of current_type_bounds_.
            if (auto it = current_type_bounds_.find(type_str(x)); it != current_type_bounds_.end())
                for (auto& b : it->second)
                    if (bound_is_copy_lang_item(b.trait_name, b.canonical_trait))
                        return std::optional<bool>(false);
            return std::optional<bool>(true);
        }
        if (TypeRef(x).kind() == LogosType::Kind::TypeVar) {
            // §B1: a `T: Copy` bound makes T provably Copy (Copy and Drop are
            // mutually exclusive), so `x: T` used by-value is NOT moved. Only an
            // explicit Copy bound counts (Rust); else stay conservative-move.
            auto nm = std::string(TypeRef(x).type_var_name());
            auto it = current_type_bounds_.find(nm);
            if (it != current_type_bounds_.end())
                for (auto& b : it->second)
                    if (bound_is_copy_lang_item(b.trait_name,
                                                b.canonical_trait))
                        return std::optional<bool>(false);
            return std::optional<bool>(true);
        }
        return std::nullopt;
    };
    // G156-2: an enum is a move type iff it carries a droppable payload or has a
    // user `impl Drop`. Plain C-like / all-Copy-payload enums stay non-move.
    //
    auto enum_is_move = [&](TypeRef x) {
        return !drop_fn_for(x).empty() || has_droppable_fields(x);
    };
    // Struct types are move types unless they implement Copy
    // (unconditional or conditional with all recorded args Copy).
    // A generic struct's concrete instance (`G<i64>`) with no Drop impl is Copy when
    // every field, at the instance's arguments, is — as the borrow checker judges the
    // move (its is_move_type) and a `T: Copy` bound asks (obl::Env::nominal_copy). The
    // template's own verdict (compute_auto_copy_types) reads a parameter field as move.
    auto struct_is_move = [&](TypeRef x) {
        if (struct_type_is_copy(x)) return false;
        if (TypeRef(x).type_args().empty() || !type_is_concrete(x)) return true;
        auto sit = structs_.find(type_id(TypeRef(x).pkg_name(), TypeRef(x).struct_name()));
        if (sit == structs_.end()) return true;
        const SemaStructInfo& si = sit->second;
        if (!si.is_data_plain || si.fields.empty() || si.type_params.size() != TypeRef(x).type_args().size())
            return true;
        auto* self = const_cast<SemaChecker*>(this);
        if (self->implements_lang_("drop", x)) return true;
        SemaSubst sub;
        for (size_t i = 0; i < si.type_params.size(); ++i) sub[si.type_params[i].name] = TypeRef(x).type_args()[i];
        for (auto& f : si.fields) {
            TypeRef ft = self->subst_type_sema(f.type, sub);
            if (!ft || ft == x) return true;
            if (!obl::select(self->obl_table_now_(), self->obl_env_(), self->obl_env_().lang.copy, ft, {}).holds())
                return true;
        }
        return false;
    };
    return moveclass::is_move_type(t, leaf, struct_is_move, enum_is_move);
}

TypeRef SemaChecker::normalize_assoc_eq(TypeRef t) const {
    if (!t || TypeRef(t).kind() != LogosType::Kind::AssocType) return t;
    TypeRef base = TypeRef(t).assoc_base();
    // A projection OF A PROJECTION, `X::IntoIter::Item`: the trait declaring
    // `IntoIter` bounds it (`type IntoIter: Iterator<Item = Self::Item>`), and
    // that bound's equation, with Self = X, is the answer (`X::Item`) — rustc
    // normalizes through the item bound. Without it `inner.next()` on an
    // `X::IntoIter` returned `Option<X::IntoIter::Item>`, which matched nothing.
    if (base && TypeRef(base).kind() == LogosType::Kind::AssocType) {
        TypeRef x = TypeRef(base).assoc_base();
        if (x && TypeRef(x).kind() == LogosType::Kind::TypeVar) {
            const std::string pa(TypeRef(base).assoc_type_name());
            const std::string an(TypeRef(t).assoc_type_name());
            const std::string tn(TypeRef(t).trait_name());
            // A where-clause on the base projection (`where X::W: Ws<Snap = X::Snap>`):
            // its equation is already in this function's namespace.
            // KEY-IDENTITY: the projection's spelling, as resolve_type writes it.
            if (auto wit = current_type_bounds_.find(type_str(base)); wit != current_type_bounds_.end())
                for (auto& b : wit->second) {
                    if (!tn.empty() && !b.trait_name.empty() && strip_trait_targ_suffix(b.trait_name) != strip_trait_targ_suffix(tn))
                        continue;
                    for (auto& [name, ty] : b.assoc_eqs)
                        if (name == an && ty) return ty;
                }
            std::vector<std::string> traits;
            if (!TypeRef(base).trait_name().empty())
                traits.push_back(strip_trait_targ_suffix(TypeRef(base).trait_name()));
            // KEY-IDENTITY: a TYPE-PARAMETER name, as the TypeVar case below.
            else if (auto bit = current_type_bounds_.find(std::string(TypeRef(x).type_var_name()));
                     bit != current_type_bounds_.end())
                for (auto& b : bit->second) traits.push_back(b.trait_name);
            for (auto& trn : traits) {
                const SemaTraitInfo* tdef = resolve_trait(trn);
                if (!tdef) continue;
                for (auto& at : tdef->assoc_types) {
                    if (at.name != pa) continue;
                    for (auto& b : at.bounds) {
                        if (!tn.empty() && !b.trait_name.empty() && b.trait_name != tn) continue;
                        for (auto& [name, ty] : b.assoc_eqs)
                            if (name == an && ty) {
                                SemaSubst self_to_x;
                                self_to_x["Self"] = x;
                                return const_cast<SemaChecker*>(this)->subst_type_sema(ty, self_to_x);
                            }
                    }
                }
            }
        }
        return t;
    }
    if (!base || TypeRef(base).kind() != LogosType::Kind::TypeVar) return t;
    // KEY-IDENTITY: the key is a TYPE-PARAMETER name (`T`, `Item`), not an
    // entity name. Its namespace is the signature currently being checked —
    // entries are erased as each generic scope closes (sema_impl.hpp and
    // sema_decl.cpp both erase by tp.name), so no two packages' `T` coexist in
    // this map and a package qualifier would have nothing to qualify.
    auto bit = current_type_bounds_.find(std::string(TypeRef(base).type_var_name()));
    if (bit == current_type_bounds_.end()) return t;
    std::string an(TypeRef(t).assoc_type_name());
    std::string tn(TypeRef(t).trait_name());
    for (auto& b : bit->second) {
        // Match the trait (when the projection records one) and the assoc name; a
        // subtrait's bound binds its supertraits' items too (`I: DoubleEndedIterator<Item = T>`
        // answers `I::Item` of Iterator, as in rustc).
        if (!tn.empty() && !b.trait_name.empty() && b.trait_name != tn) {
            const SemaTraitInfo* bt = resolve_trait(b.trait_name);
            auto items = bt ? const_cast<SemaChecker*>(this)->dyn_assoc_items_(bt, {}) : std::vector<DynAssocItem>{};
            if (std::none_of(items.begin(), items.end(), [&](const DynAssocItem& i) {
                    return i.name == an && i.decl && (i.decl->name == tn || trait_path(*i.decl) == tn); }))
                continue;
        }
        for (auto& [name, ty] : b.assoc_eqs)
            if (name == an && ty) return ty;
    }
    return t;
}

TypeRef SemaChecker::normalize_assoc_deep_(TypeRef t, int d) const {
    if (!t || d > 24) return t;
    if (TypeRef(t).kind() == LogosType::Kind::AssocType) return normalize_assoc_eq(t);
    auto b = TypeRef(t).to_builder();
    bool changed = false;
    auto step = [&](TypeRef& x) { if (x) { TypeRef n = normalize_assoc_deep_(x, d + 1); changed |= n != x; x = n; } };
    for (auto& a : b.type_args) step(a);
    for (auto& e : b.tuple_elems) step(e);
    step(b.pointee);
    step(b.elem);
    return changed ? pool_->alloc(std::move(b)) : t;
}

std::string SemaChecker::drop_fn_for(TypeRef t) const {
    if (!t) return {};
    // TypeVar — a generic param. Whether the substituted concrete type has a
    // Drop impl is unknown at sema; emit a deferred drop stmt with a sentinel
    // drop_fn that mono's SDrop case rewrites (or removes) after substitution.
    if (TypeRef(t).kind() == LogosType::Kind::TypeVar) return "__typevar_pending__drop";
    // A projection over a type parameter: the same deferred drop — mono
    // substitutes the concrete type and resolves (or removes) it.
    if (is_generic_projection(t)) {
        if (TypeRef n = normalize_assoc_eq(t); n != t) return drop_fn_for(n);
        return "__typevar_pending__drop";
    }
    std::string type_name;
    // A non-generic struct's methods are registered under concrete_struct_name
    // (ADR 0030 S9b, impl_method_base_); a generic one's template under its name.
    if (TypeRef(t).kind() == LogosType::Kind::Struct)
        type_name = TypeRef(t).type_args().empty() ? concrete_struct_name(t) : std::string(TypeRef(t).struct_name());
    // Enums can carry a user `Drop` impl too (`impl Drop for E`). Keyed by the
    // enum name → `E__drop`. The SDrop codegen loads the heap pointer (enums
    // are heap-ptr-to-struct) before calling the drop fn.
    if (TypeRef(t).kind() == LogosType::Kind::Enum) type_name = std::string(TypeRef(t).enum_name());
    if (type_name.empty()) return {};
    // THE DESTRUCTOR IS THE `Drop` TRAIT'S `drop`, NOT EVERY FN SPELLED
    // `<T>__drop`: the key below is a MANGLED NAME, so an inherent `fn drop` or
    // any other trait's `drop` was run at scope exit. KEY-IDENTITY: the bare name
    // `Drop` is the carried decision (collect_impl's builtin_marker_ merges any
    // package's `trait Drop`), the same words explicit_destructor_call uses.
    // ⚠ PER-CANDIDATE, and it must not become a call to explicit_destructor_call:
    // that reader's global `traits_` bail costs 58 fixtures. PROBES.md 2026-09-04land root 3.
    // ⚠ BY IDENTITY, NOT BY SPELLING. `trait_name` is the string the impl was
    // WRITTEN with, and any package may declare `trait Drop`; collect_impl's
    // builtin_marker_ lets such an impl through with no `traits_` check at all,
    // so an ORDINARY user trait acquired scope-exit glue (soundness-queue row
    // user_trait_named_drop_drives_glue, exit 1 vs 0 under a one-token rename).
    // The qualifier is CARRIED on SemaFuncInfo::trait_package, resolved in
    // collect_impl through find_trait_iter_scoped. Empty = the name resolved to
    // no declared trait (the builtin_marker_ path, intrinsics, pre-pkg
    // archives) — a wildcard, exactly as pkg_matches treats an empty package.
    auto is_drop_impl_ = [](const SemaFuncInfo* c) {
        return c && c->trait_name == "Drop" &&
               (c->trait_package.empty() || c->trait_package == "logos.lang.drop");
    };
    // B-mv-02: a candidate Drop impl must belong to the SAME package as `t`.
    // A user `struct Vec<T>` and the stdlib `Vec<T>` share the bare concrete
    // name `Vec$G1$i32` (struct TYPES are package-qualified at the MLIR level,
    // but the `Type__drop` method symbol is not), so without this guard the
    // user's drop-less Vec picks up the stdlib Vec's Drop and gets dropped via
    // a heap-freeing `Vec$G1$i32__drop` (SIGSEGV). Treat an empty package on
    // either side as a wildcard (intrinsics / pre-pkg-tracking paths).
    auto t_pkg = TypeRef(t).pkg_name();
    auto pkg_matches = [&](TypeRef cand_struct) -> bool {
        if (!cand_struct) return false;
        auto cp = TypeRef(cand_struct).pkg_name();
        return cp.empty() || t_pkg.empty() || cp == t_pkg;
    };
    // ADR 0030 S9b row 2: the `Drop` impl's `drop` declared on `t`, asked of
    // its identity — a trait-qualified registration (G156-5's
    // `<T>__Drop__drop`, beside an inherent `drop`) included, since the index
    // keys the declared name. A self exactly `t` (by value or through `&` /
    // `&mut`) first; else a generic impl whose self matches (`impl<T> Drop for
    // Foo<T>` at `Foo<i64>` — mono re-mangles the template to the instance).
    const SemaFuncInfo* by_pattern = nullptr;
    for (auto* cand : const_cast<SemaChecker*>(this)->methods_of_(t, "drop")) {
        if (!cand || cand->param_types.size() != 1 || !is_drop_impl_(cand)) continue;
        TypeRef pt = cand->param_types[0];
        if (pt && (TypeRef(pt).kind() == LogosType::Kind::Ref || TypeRef(pt).kind() == LogosType::Kind::MutRef) &&
            TypeRef(pt).pointee())
            pt = TypeRef(pt).pointee();
        if (!pt) continue;
        if (types_equal(pt, t)) return symbol_of_(*cand);
        if (!by_pattern && pkg_matches(pt) && self_pattern_match_(pt, t)) by_pattern = cand;
    }
    if (by_pattern) return symbol_of_(*by_pattern);
    return {};
}

bool SemaChecker::has_droppable_fields(TypeRef t) const {
    if (!t) return false;
    // A field/element/payload is droppable if it has a drop fn or transitively
    // droppable fields — BUT a `T: Copy`-bounded TypeVar is provably non-droppable
    // (Copy and Drop are mutually exclusive), even though drop_fn_for(TypeVar)
    // returns the `__typevar_pending__drop` sentinel. Without this, a generic
    // `Foo<T: Copy>` (tuple element / enum payload) is wrongly treated as
    // droppable → move-tracking + drop-glue over-trigger (crash on Copy-only
    // generic enums). Mirrors the Copy-bound check in is_move_type.
    auto is_copy_tv = [&](TypeRef x) -> bool {
        if (!x || TypeRef(x).kind() != LogosType::Kind::TypeVar) return false;
        // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the signature being
        // checked — see normalize_assoc_eq for the full ground.
        auto bit = current_type_bounds_.find(std::string(TypeRef(x).type_var_name()));
        if (bit != current_type_bounds_.end())
            for (auto& b : bit->second)
                if (bound_is_copy_lang_item(b.trait_name, b.canonical_trait))
                    return true;
        return false;
    };
    auto member_droppable = [&](TypeRef m) -> bool {
        return m && !is_copy_tv(m) && (!drop_fn_for(m).empty() || has_droppable_fields(m));
    };
    // G158-4: an array `[T; N]` owns its elements — droppable if the element is.
    if (TypeRef(t).kind() == LogosType::Kind::Array)
        return member_droppable(TypeRef(t).elem());
    // G156-2 / G154-4: a tuple owns its elements — droppable if any element is.
    if (TypeRef(t).kind() == LogosType::Kind::Tuple) {
        for (auto e : TypeRef(t).tuple_elems())
            if (member_droppable(e)) return true;
        return false;
    }
    // ADR 0053 D5: a closure owns its by-value capture fields, as a tuple its elements.
    if (TypeRef(t).kind() == LogosType::Kind::Closure) {
        for (auto e : TypeRef(t).closure_captures())
            if (member_droppable(e)) return true;
        return false;
    }
    // G156-2 enum-half: an enum owns its active variant's payload — droppable if
    // any variant has a droppable payload field. Generic enum payloads are
    // stored as TypeVars; map them through the enum's type_params → this
    // TypeRef's concrete type_args (shallow; nested generics fall back to bare).
    if (TypeRef(t).kind() == LogosType::Kind::Enum) {
        const SemaEnumInfo* ei = get_enum_si(t);
        if (!ei) return false;
        auto targs = TypeRef(t).type_args();
        auto& tparams = ei->type_params;
        auto concretize = [&](TypeRef pt) -> TypeRef {
            if (pt && TypeRef(pt).kind() == LogosType::Kind::TypeVar) {
                auto nm = TypeRef(pt).type_var_name();
                for (size_t k = 0; k < tparams.size() && k < targs.size(); ++k)
                    if (tparams[k].name == nm) return targs[k];
            }
            return pt;
        };
        for (auto& v : ei->variants)
            for (auto pt : v.payload_types) {
                TypeRef cpt = concretize(pt);
                if (member_droppable(cpt))
                    return true;
            }
        return false;
    }
    if (TypeRef(t).kind() != LogosType::Kind::Struct) return false;
    const SemaStructInfo* si = get_struct_si(t);
    if (!si) return false;
    // `#[no_auto_drop]` (ManuallyDrop<T> lang-item shape): the compiler must
    // not run the inner field's destructor at scope exit — the wrapper's
    // whole purpose is to suppress that. Treat as having no droppable fields.
    // (Single-sourced with the user-drop half in `type_no_auto_drop`.)
    if (si->no_auto_drop) return false;
    for (auto& f : si->fields) {
        if (!drop_fn_for(f.type).empty()) return true;
        if (has_droppable_fields(f.type)) return true;
    }
    return false;
}

// #123 — THE ONE PLACE SEMA ANSWERS "is this type's auto-drop suppressed".
// `item.struct.no-auto-drop` (docs/spec/items.md) says a `#[no_auto_drop]`
// struct receives NO compiler-emitted automatic Drop — *neither* a user-drop
// invocation *nor* field drop glue. The attribute previously reached exactly
// one consult, `has_droppable_fields`, which answers only the FIELD-GLUE half;
// the user-drop half went through `drop_fn_for`, which never asked. MEASURED:
// `#[no_auto_drop] struct NADD { p: Pay }` + `impl Drop for NADD` — the local
// `let a: NADD = …` ran NADD::drop at scope exit while the SAME value held in
// a struct FIELD ran nothing (mlir-gen's `value_needs_drop` returns before its
// own drop-impl probe). Two storage sites, two answers, one attribute.
//
// ⚠ NOT consulted from `drop_fn_for` / `is_move_type` / `compute_auto_copy_types`:
// suppressing the destructor does not make the value COPY. A `ManuallyDrop<T>`
// still moves; making it non-move would hand out duplicate owners of the inner
// T, which is the defect this attribute exists to avoid.
bool SemaChecker::type_no_auto_drop(TypeRef t) const {
    if (!t) return false;
    auto k = TypeRef(t).kind();
    if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct) return false;
    const SemaStructInfo* si = get_struct_si(t);
    return si && si->no_auto_drop;
}

// Auto-Copy: a struct with no `impl Drop` and whose every field is itself
// a Copy type behaves as Copy (uniform structural rule — no
// `#[derive(Copy)]` opt-in). Fixpoint over the struct dependency graph;
// `impl Copy for X` entries inserted by collect_impl seed the set.
//
// Copy field kinds: all primitives (integers, floats, bool, char,
// usize/isize), raw pointers (*const/*mut), references (&/&mut),
// function pointers, and structs already known Copy. Tuples are Copy
// iff every element is Copy. Anything else (TypeVar, Closure, Array of
// non-Copy, Slice, TraitObject, Enum-with-payload, etc.) blocks Copy.
//
// `impl Drop for X` blocks Copy regardless of field shape. has_droppable_fields
// is *not* used here — transitive drop comes from a field type, and if that
// type isn't Copy, the field-kind check already rejects.
void SemaChecker::compute_auto_copy_types() {
    using K = LogosType::Kind;
    auto field_kind_is_trivially_copy = [](K k) {
        switch (k) {
            case K::I8: case K::I16: case K::I24: case K::I32:
            case K::I56: case K::I64: case K::I128:
            case K::U8: case K::U16: case K::U24: case K::U32:
            case K::U56: case K::U64: case K::U128:
            case K::F32: case K::F64:
            case K::Bool: case K::Char:
            case K::Usize: case K::Isize:
            // `&mut T` is NOT Copy in Rust — exclusive references are move-only.
            // Listing it here used to auto-promote `struct S { r: &mut T }` to
            // Copy, which is unsound (a binding holding `r.clone()` could then
            // alias the same target as the original). M2's `is_move_type`
            // already treats MutRef as move-type at borrow_check; this brings
            // the struct-auto-Copy classifier into line.
            case K::Ptr: case K::Ref:
            case K::FnPtr: case K::FnItem: case K::TaggedPtr:
            case K::Enum:               // payload-less enums; payload enums rejected below
                return true;
            default: return false;
        }
    };
    // ADR 0030 S9: the type's own Drop impl, by C-OBL (a generic impl by its pattern).
    auto has_drop_impl = [&](TypeRef t) { return implements_lang_("drop", t); };
    // is_copy_field: does this field-type qualify as Copy given the current
    // pending-copy set? Recurses into struct/tuple shapes; bottoms out on
    // primitive kinds or the pending set.
    std::function<bool(TypeRef)> is_copy_field;
    is_copy_field = [&](TypeRef t) -> bool {
        if (!t) return false;
        auto k = TypeRef(t).kind();
        if (field_kind_is_trivially_copy(k)) {
            // Enum: Copy iff no variant has a payload AND no impl Drop.
            // (Logos enums-with-payload are tagged unions storing owned data.)
            if (k == K::Enum) {
                // ⚠ #110 ROOT. This lookup used to ask `struct_name()` (empty on
                // an Enum TypeRef — enums carry ENUM_NAME) against the BARE key
                // (`enums_` is only ever written qualified, sema_collect.cpp
                // `enums_[intern_type(DefKind::Enum, pkg, name)]`). BOTH misses landed on the
                // generous `return true`, so the payload arm below never
                // executed once and EVERY enum-typed field read as Copy —
                // promoting `struct WO { o: Option<Inner> }` into copy_types_.
                // A Copy struct is not a move-type, so no move is ever tracked,
                // while has_droppable_fields (which answers the enum question
                // correctly) still puts drop glue on every slot: one value,
                // one destructor call PER SLOT. `OptionIter<T> { state:
                // Option<T> }` is exactly that shape — the stdlib victim.
                //
                // Rule (Rust parity): an enum is Copy iff it has no `impl Drop`
                // and every variant payload type is itself Copy. Payload types
                // of a generic enum are TypeVars; map them through the enum's
                // type_params → this TypeRef's type_args, the same shallow
                // concretization has_droppable_fields does.
                const SemaEnumInfo* ei = get_enum_si(t);
                if (!ei) return false;  // unknown — conservative
                if (has_drop_impl(t)) return false;
                auto targs = TypeRef(t).type_args();
                auto& tparams = ei->type_params;
                auto concretize = [&](TypeRef pt) -> TypeRef {
                    if (pt && TypeRef(pt).kind() == K::TypeVar) {
                        auto nm = TypeRef(pt).type_var_name();
                        for (size_t j = 0; j < tparams.size() && j < targs.size(); ++j)
                            if (tparams[j].name == nm) return targs[j];
                    }
                    return pt;
                };
                for (auto& v : ei->variants)
                    for (auto pt : v.payload_types)
                        if (!is_copy_field(concretize(pt))) return false;
                return true;
            }
            return true;
        }
        if (k == K::Struct) {
            if (!get_struct_si(t)) return false;  // unknown — conservative
            return struct_type_is_copy(t);
        }
        if (k == K::Tuple) {
            for (auto sub : TypeRef(t).type_args())
                if (!is_copy_field(sub)) return false;
            return true;
        }
        return false;
    };

    // Fixpoint: each round, promote any non-Drop struct whose every field is
    // a copy_field. Stops when no new struct is promoted.
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& [skey, info] : structs_) {
            const std::string& bare = defs_[skey].name;
            // ⚠ The "already promoted" test is on the struct's OWN identity.
            // On a shared bare key, a user struct whose name a stdlib Copy type
            // already owns was skipped forever — it never got its own entry,
            // and that turned a legitimately-all-Copy user struct move-only.
            if (copy_types_.count(skey)) continue;
            // Spec / annotation / Writ datatypes — leave to manual `impl Copy`.
            if (!info.is_data_plain) continue;
            if (info.fields.empty()) continue;  // zero-sized; skip (Logos treats odd)
            {   // the struct as its own generic type: `impl<T> Drop for S<T>` answers it
                std::vector<TypeRef> own;
                for (auto& tp : info.type_params) own.push_back(make_typevar(tp.name));
                TypeRef self_t = own.empty() ? make_struct_type(bare, defs_[skey].package)
                                             : make_generic_struct(bare, std::move(own), {}, defs_[skey].package);
                if (has_drop_impl(self_t)) continue;
            }
            bool all_copy = true;
            for (auto& f : info.fields) {
                if (!is_copy_field(f.type)) { all_copy = false; break; }
            }
            if (all_copy) {
                // The struct's own identity, and the ROOT's twin for the
                // package-less TypeRefs that ask without one (#438).
                copy_types_.insert(skey);
                copy_types_.insert(intern_type(DefKind::Struct, {}, bare));
                changed = true;
            }
        }
    }

    // T1-11 (audit-v2, E0184): an EXPLICIT `impl Copy` may not coexist with
    // an `impl Drop` for the same type — a Copy type is duplicated by
    // bitwise copy, so each copy would re-run the destructor (double-free
    // hazard). Auto-promotion above already skips Drop-bearing structs;
    // this catches the explicit pair. Both registries are complete here
    // (runs post-collection), so the check is ordering-independent.
    //
    // ⚠ THE TRAIT HALF OF THE KEY IS NOT AN IDENTITY EITHER. Selecting rows by
    // the prefix `"Copy::"` refused programs implementing the lang item
    // NOWHERE; both halves now ask the trait's declaration. PROBES.md
    // 2026-09-10f.
    const DefId copy_id = impl_trait_id("Copy");
    for (auto& [ikey, info] : impls_) {
        if (ikey.trait_def != copy_id) continue;
        if (!bound_is_copy_lang_item(info.trait_name, info.canonical_trait))
            continue;
        const std::string& target = ikey.target;
        // ADR 0030 S9b row 2: the Drop impl of this impl's own Self, by the
        // owner's identity (a homonym in another package is another owner).
        TypeRef cself = info.self_type ? info.self_type : info.target_typeref;
        if (cself && find_lang_impl_("drop", cself)) {
            // This sweep runs after every impl was collected, so `ctx_` still
            // names whichever impl came LAST (a stdlib one: the header read
            // `[impl Hasher for SipHasher]` over an error about `M`). The
            // error is about this impl; say so, and put the context back.
            std::string saved_ctx = std::move(ctx_);
            ctx_ = std::format("impl Copy for {}", target);
            struct CtxRestore { std::string& c; std::string v; ~CtxRestore() { c = std::move(v); } }
                restore_ctx{ctx_, std::move(saved_ctx)};
            error(std::format(
                "impl Copy for {}: the type also implements Drop (E0184) — "
                "Copy types are duplicated bitwise, so each copy would run "
                "the destructor; remove one of the impls",
                target));
        }
    }

    // StableLayout (ADR 0018): `impl StableLayout for X` is the layout-freeze
    // promise (repr(C): declaration order + natural padding, forever). It is
    // VALIDATED like Copy/E0184: X must be a struct whose every field type is
    // itself layout-stable — a primitive, a raw/fn pointer (fixed 8B), a
    // fixed array of stable elements, or a struct with its own StableLayout
    // impl. Enums are not eligible (payloads are niche-packed); references
    // and other fat-or-erased kinds are excluded until their repr contracts
    // are pinned. Primitive impls live in lang.marker; this loop checks the
    // user's struct impls.
    {
        std::function<bool(TypeRef, std::string*)> stable_ok =
            [&](TypeRef ft, std::string* why) -> bool {
            if (!ft) return false;
            using K = LogosType::Kind;
            switch (ft.kind()) {
            case K::I8: case K::I16: case K::I32: case K::I64:
            case K::U8: case K::U16: case K::U32: case K::U64:
            case K::I128: case K::U128:
            case K::F32: case K::F64:
            case K::Bool: case K::Char:
            case K::Usize: case K::Isize:
            case K::Ptr: case K::FnPtr:
                return true;
            case K::Array:
                return stable_ok(ft.elem(), why);
            case K::Struct:
            case K::ZonedStruct: {
                // ADR 0030 S9: the struct's own StableLayout impl, by C-OBL —
                // a user struct sharing a stdlib name no longer inherits the
                // homonym's verdict (#88's bare-target key is gone here).
                if (implements_lang_("stable_layout", ft)) return true;
                if (why) *why = std::format(
                    "struct '{}' has no StableLayout impl", std::string(ft.struct_name()));
                return false;
            }
            default:
                if (why) *why = std::format(
                    "type '{}' is not layout-stable (enums are niche-packed; "
                    "references/fat kinds are not yet pinned)", type_display(ft));
                return false;
            }
        };
        const DefId sl_id = impl_trait_id("StableLayout");
        for (auto& [ikey, info] : impls_) {
            if (ikey.trait_def != sl_id) continue;
            if (info.is_negative) continue;
            const std::string& target = ikey.target;
            // #438: the impl key's TARGET half is still a SPELLING (nominal
            // types get their own DefIds in a later step), so the root's
            // identity first and then the one struct of that name — the same
            // two probes this did as strings.
            // A non-generic struct's target carries its package fold (ADR 0030
            // S9b): the declaration is the impl's `target_pkg` + its name.
            const std::string tname = SemaResult::strip_fold_codes(target);
            auto sit = structs_.find(type_id(info.target_pkg, tname));
            if (sit == structs_.end()) sit = structs_.find(type_id({}, tname));
            if (sit == structs_.end())
                for (auto it = structs_.begin(); it != structs_.end(); ++it)
                    if (defs_[it->first].name == tname) { sit = it; break; }
            if (sit == structs_.end()) continue;   // primitives / unknown: no field check
            for (auto& f : sit->second.fields) {
                std::string why;
                if (!stable_ok(f.type, &why)) {
                    error(std::format(
                        "impl StableLayout for {}: field '{}' breaks the "
                        "layout-freeze contract — {}",
                        tname, std::string(f.name), why));
                }
            }
        }
    }
}

std::string type_str_regions_erased(TypeRef t) {
    const bool saved = g_type_str_erase_regions;
    g_type_str_erase_regions = true;
    std::string s = type_str(t);
    g_type_str_erase_regions = saved;
    return s;
}

std::string SemaChecker::trait_targ_suffix(const std::vector<TypeRef>& args) const {
    if (args.empty()) return {};
    std::string s = "$G" + std::to_string(args.size());
    for (auto a : args) {
        s += "$";
        std::string ts = a ? type_str_regions_erased(a) : std::string("?");
        for (char& c : ts) if (!(std::isalnum((unsigned char)c) || c == '_')) c = '_';
        s += ts;
    }
    return s;
}

// Rust's dyn compatibility (E0038). A trait is dyn compatible when every
// supertrait is, `Sized` is not a supertrait, no supertrait argument is `Self`,
// it has no associated const and no generic associated type, and every method
// not excluded by `where Self: Sized` is dispatchable: no type parameters, a
// `self` receiver, `Self` nowhere but the receiver, no opaque type in its
// signature. The vtable holds exactly the dispatchable methods
// (trait_vtable_layout). Returns why `ti` is not dyn compatible, or "".
static bool is_self_tv_(TypeRef t) {
    return t && t.kind() == LogosType::Kind::TypeVar && t.type_var_name() == "Self";
}

std::string SemaChecker::dyn_incompatibility_(const SemaTraitInfo& ti,
                                              std::set<const SemaTraitInfo*>& seen) {
    if (!seen.insert(&ti).second) return {};
    std::function<bool(TypeRef, LogosType::Kind)> mentions;
    mentions = [&](TypeRef t, LogosType::Kind k) -> bool {
        if (!t) return false;
        if (t.kind() == k && (k != LogosType::Kind::TypeVar || t.type_var_name() == "Self"))
            return true;
        for (auto a : t.type_args()) if (mentions(a, k)) return true;
        if (t.pointee() && mentions(TypeRef(t.pointee()), k)) return true;
        if (t.elem() && mentions(TypeRef(t.elem()), k)) return true;
        for (auto e : t.tuple_elems()) if (mentions(e, k)) return true;
        return false;
    };
    auto mentions_self = [&](TypeRef t) { return mentions(t, LogosType::Kind::TypeVar); };
    auto mentions_opaque = [&](TypeRef t) { return mentions(t, LogosType::Kind::ImplTrait) || mentions_opaque_(t); };
    for (auto& s : ti.supertraits) {
        const std::string key = s.canonical_trait.empty() ? s.trait_name : s.canonical_trait;
        if (trait_key_is_lang_item(key, "sized"))
            return "it requires `Self: Sized`";
        const SemaTraitInfo* sti = trait_by_key(key);
        if (!sti) continue;   // an unknown supertrait is refused where it is written
        for (size_t i = 0; i < sti->type_params.size(); ++i) {
            TypeRef arg = i < s.type_args.size() ? s.type_args[i] : sti->type_params[i].default_type;
            if (mentions_self(arg))
                return "it uses `Self` as a type parameter (supertrait `" + s.trait_name + "`)";
        }
        if (auto r = dyn_incompatibility_(*sti, seen); !r.empty()) return r;
    }
    if (!ti.assoc_consts.empty())
        return "it contains associated const `" + ti.assoc_consts[0].name + "`";
    for (auto& at : ti.assoc_types)
        if (!at.type_params.empty())
            return "it has a generic associated type `" + at.name + "<" +
                   at.type_params[0].name + ">` — GAT instantiation needs a concrete impl";
    for (auto& m : ti.methods) {
        if (m.requires_sized_self) continue;   // not in the vtable
        if (!m.type_params.empty())
            return "it has a generic method `" + m.name + "` (a generic method has no vtable slot)";
        if (!m.has_self_receiver)
            return "its associated function `" + m.name + "` has no `self` receiver (nothing to dispatch on)";
        if (TypeRef r = m.param_types.empty() ? TypeRef{} : TypeRef(m.param_types[0]);
            r && !is_self_tv_(r) && !dispatch_from_dyn_(r))
            return "its method `" + m.name + "`'s receiver `" + type_display(r) +
                   "` cannot be dispatched on (it does not implement `DispatchFromDyn`)";
        if (mentions_opaque(m.ret_type))   // before Self: a trait's opaque type has Self among its arguments
            return "its method `" + m.name + "` returns `impl Trait` (opaque return type — no single vtable slot ABI)";
        if (mentions_self(m.ret_type))
            return "its method `" + m.name + "` returns `Self` (size unknown behind a trait object)";
        for (size_t i = 1; i < m.param_types.size(); ++i) {
            if (mentions_self(m.param_types[i]))
                return "its method `" + m.name + "` references `Self` in a parameter";
            if (mentions_opaque(m.param_types[i]))
                return "its method `" + m.name + "` takes `impl Trait` as a parameter (opaque type — no single vtable slot ABI)";
        }
    }
    return {};
}

bool SemaChecker::dispatch_from_dyn_(TypeRef r) {
    using K = LogosType::Kind;
    if (!r) return false;
    if (r.kind() == K::Ref || r.kind() == K::MutRef || r.kind() == K::Ptr) return is_self_tv_(r.pointee());
    if (r.kind() != K::Struct) return false;
    const SemaImplInfo* ii = find_lang_impl_("dispatch_from_dyn", r);
    if (!ii || !ii->target_typeref) return false;
    const auto pa = TypeRef(ii->target_typeref).type_args(), ra = r.type_args();
    for (size_t i = 0; i < pa.size() && i < ra.size(); ++i) {
        if (!pa[i] || pa[i].kind() != K::TypeVar) continue;
        for (auto& tp : ii->impl_type_params) {
            if (tp.name != pa[i].type_var_name()) continue;
            const bool forwards = std::any_of(tp.bounds.begin(), tp.bounds.end(), [&](const TraitBound& b) {
                return trait_key_is_lang_item(bound_identity_(b), "dispatch_from_dyn");
            });
            if (forwards ? dispatch_from_dyn_(ra[i]) : is_self_tv_(ra[i])) return true;
        }
    }
    return false;
}

bool SemaChecker::dyn_slot_owns_receiver_(TypeRef f) {
    using K = LogosType::Kind;
    return f && f.kind() != K::Ref && f.kind() != K::MutRef && f.kind() != K::Ptr && !is_self_tv_(f);
}

bool SemaChecker::dyn_receiver_is_(TypeRef r, TypeRef x) {
    using K = LogosType::Kind;
    if (!r || !x) return false;
    const HandleKind h = x.handle_kind();
    if (r.kind() == K::Ref || r.kind() == K::MutRef)
        return is_self_tv_(r.pointee()) && h.trait_object() && h.borrowed() &&
               (r.kind() == K::MutRef) == (h.form == HandleKind::Form::RefMut);
    const auto ra = r.type_args(), xa = x.type_args();
    if (r.kind() != K::Struct || x.kind() != K::Struct || r.struct_name() != x.struct_name() ||
        ra.size() != xa.size())
        return false;
    bool at_object = false;
    for (size_t i = 0; i < ra.size(); ++i) {
        if (const HandleKind a = xa[i] ? xa[i].handle_kind() : HandleKind{}; is_self_tv_(ra[i]) && a && !a.smart)
            at_object = true;
        else if (dyn_receiver_is_(ra[i], xa[i]))
            at_object = true;
        else if (!types_equal(ra[i], xa[i]))
            return false;
    }
    return at_object;
}

TypeRef dyn_object_in(TypeRef x) noexcept {
    if (!x) return {};
    if (const HandleKind h = x.handle_kind()) return h.object;   // `&dyn Tr`'s, `Box<dyn Tr>`'s object
    if (x.kind() == LogosType::Kind::Struct)
        for (auto a : x.type_args())
            if (TypeRef o = dyn_object_in(a)) return o;
    return {};
}

void SemaChecker::check_trait_object_safe(const std::string& trait_name) {
    if (dyn_safety_reported_.count(trait_name)) return;  // dedup: report once
    auto [pkg, ti] = find_trait_by_name(trait_name);
    if (!ti) return;  // unknown trait already diagnosed at the call site
    std::set<const SemaTraitInfo*> seen;
    std::string reason = dyn_incompatibility_(*ti, seen);
    if (reason.empty()) return;
    dyn_safety_reported_.insert(trait_name);
    error(std::format("the trait `{}` is not object-safe (cannot be a `dyn {}` trait "
                      "object) because {} (E0038)", trait_name, trait_name, reason));
}

// #121 — emit the guarded destructor for every conditionally-moved FIELD PATH
// rooted at `root`, in declaration order of the map. A path's flag exists only
// when `cond_move_flag_for` could name the place AND that place is droppable,
// so this loop is empty for every program that has no conditional field move —
// the cost is exactly one i8 + one branch per such path, and zero otherwise.
//
// The destructor is a MOVE-AND-DROP of the place (`let __cmfd_N: FT = h.p;`
// then that temp's own SDrop), which is the idiom the stdlib element-drop path
// already uses: it needs no new statement kind and no LIR schema change, and
// it reaches exactly the same emitter as any other by-value drop.
void SemaChecker::emit_cond_move_field_drops(
        const Frame& frame, const std::string& root,
        std::vector<lir_view::StmtRef>& drops) const {
    if (frame.cond_move_flags.empty() || !cur_prog_) return;
    auto vit = frame.vars.find(root);
    if (vit == frame.vars.end()) return;
    auto* self = const_cast<SemaChecker*>(this);
    std::string prefix = root + ".";
    for (auto& [path, flag] : frame.cond_move_flags) {
        if (path.size() <= prefix.size()) continue;
        if (path.compare(0, prefix.size(), prefix) != 0) continue;
        // Rebuild the place and its type by walking the segments from the root.
        TypeRef pt = vit->second.type;
        lir::LExprPtr place = self->builder().var_ref(root, pt);
        bool ok = true;
        for (size_t p = root.size(); p < path.size(); ) {
            size_t e = path.find('.', p + 1);
            if (e == std::string::npos) e = path.size();
            std::string seg = path.substr(p + 1, e - p - 1);
            if (!pt) { ok = false; break; }
            TypeRef ft = self->path_segment_type(pt, seg);
            if (!ft) { ok = false; break; }
            // A TUPLE element's path segment is its INDEX, and the reader for
            // it is `tuple_index`, not `field_read` — moved_vars_ spells both
            // the same way (`t.0`), so the place rebuild has to branch on the
            // base type or it emits a field read against a nameless slot.
            const bool dst = self->dst_ptr_(pt) && !slice_pointee_of(pt);   // a field through a pointer to a custom DST
            lir::LExprPtr star = seg == "*" && is_box(pt) ? self->box_place_(place, false) : nullptr;
            if (star) {
                place = std::move(star);
                ft = self->expr_type(place);
            } else if (TypeRef(pt).kind() == LogosType::Kind::Tuple &&
                !seg.empty() &&
                seg.find_first_not_of("0123456789") == std::string::npos)
                place = self->builder().tuple_index(
                    std::move(place), (uint32_t)std::stoul(seg), ft);
            else if (dst) {
                place = self->dst_prefix_field_(std::move(place), pt, seg);
                if (!place) { ok = false; break; }
            } else if (seg == "*")
                place = self->builder().deref(std::move(place), ft);
            else
                place = self->builder().field_read(std::move(place), seg, ft);
            pt = ft;
            p = e;
        }
        if (!ok || !pt) continue;
        // #121-A — A SUBTREE'S OWNERSHIP IS NOT ONE BIT. `path`'s flag answers
        // for `path` AS A WHOLE, but a DESCENDANT of it can have been moved on
        // the very path that leaves this flag set: `if c { consume(o.i.p); }
        // else { let m: Inner = o.i; … }` makes `cand = {"o.i.p","o.i"}`, and
        // `o.i.p` — moved on BOTH arms, the else arm by its prefix — correctly
        // gets NO flag, while `o.i` keeps one that is SET on the then path.
        // Dropping `o.i` as a unit there destroys `p` a second time (MEASURED:
        // 1 value in, 2 destructor calls out, rc 0, silent; with a sibling `q`
        // the discriminator is exact — `M1 M2 D1 D2 D1`, q once, p twice).
        //
        // The drop is emitted through a FRESH temp, a name `moved_vars_` has
        // never heard of, so make_drop_stmt's own skip derivation is empty by
        // construction. Supply the skip list explicitly, relative to `path`:
        // every descendant that is statically moved, plus every descendant
        // that carries its OWN flag in this map (its guarded drop is emitted
        // by this same loop and owns that subtree). The prefix test is by
        // SEGMENT — `o.iq` is not a descendant of `o.i`.
        //
        // Refusing to flag EITHER end of an overlapping pair was tried and
        // reverted: it stops the double free but LEAKS the `whole+` cell of
        // tests/logos/pass/cond_move_field_source.logos (`M7 M8 D7 D8` loses
        // D8). Decomposition keeps both directions.
        std::vector<std::string> skips;
        {
            std::string dpre = path + ".";
            auto add = [&](const std::string& q) {
                if (q.size() <= dpre.size()) return;
                if (q.compare(0, dpre.size(), dpre) != 0) return;
                std::string rel = q.substr(dpre.size());
                for (auto& s : skips) if (s == rel) return;
                skips.push_back(std::move(rel));
            };
            for (auto& mv : moved_vars_) add(mv);
            for (auto& [q, _f] : frame.cond_move_flags) add(q);
            for (auto& q : frame.cond_move_static_moves) add(q);
        }
        VarInfo tinfo;
        tinfo.type = pt;
        std::string tmp = std::format("__cmfd_{}", self->tmp_var_count_++);
        auto d = self->make_drop_stmt(tmp, tinfo, &skips);
        if (!d) continue;
        std::vector<lir_view::StmtRef> body;
        lir::SLet sl;
        sl.name = tmp; sl.type = pt; sl.is_mut = false; sl.value = std::move(place);
        // #121-A — STAMP THE PROVENANCE. The borrow checker exempts this binding
        // from both `Code::Let` walkers; keying that exemption on the `__cmfd_`
        // NAME made it user-reachable twice over (a dangling return, then a
        // use-after-partial-move). The producer is the only party that knows.
        sl.compiler_glue = true;
        body.push_back(self->make_stmt_emit(node_line_, std::move(sl)));
        body.push_back(std::move(*d));
        lir::SIf sif;
        sif.cond = self->builder().var_ref(flag, self->prim(LogosType::Kind::Bool));
        sif.then_ = lir_mirror_block(*cur_prog_, body);
        drops.push_back(self->make_stmt_emit(node_line_, std::move(sif)));
    }
}

// Rust drop elaboration for a local with FLAGGED descendant paths: the local
// is OPENED along those paths and destroyed field by field in DECLARATION
// order — each flagged path under its own flag, each unflagged leaf as a
// move-and-drop of the place skipping what was moved out of it. A Box opens at
// `*`: the pointee first, then the heap block (a Box drop whose `*` is moved
// frees the block only). The decomposed form (guarded path drops, then the
// container skipping them) destroyed the flagged paths FIRST and in the flag
// map's hash order: `match k { 0 => eat(o.i), 1 => take(o.i.e), _ => {} }`
// dropped `o.i.e` before `o.i.d` on the arm that moved nothing. False, with
// nothing emitted, when no flagged path lies under `root` or one crosses a
// place this walk cannot open (an enum payload `#`, whose flags guard whole
// drops instead).
bool SemaChecker::emit_open_drop(const Frame& frame, const std::string& root,
                                 const VarInfo& info,
                                 std::vector<lir_view::StmtRef>& drops) const {
    using K = LogosType::Kind;
    if (!cur_prog_ || !info.type) return false;
    auto* self = const_cast<SemaChecker*>(this);
    auto under = [](const std::string& q, const std::string& p) {
        return q.size() > p.size() + 1 && q.compare(0, p.size(), p) == 0 && q[p.size()] == '.';
    };
    // The place a path names, rebuilt from the root; null type when a step
    // does not resolve.
    auto place_of = [&](const std::string& path) -> std::pair<lir::LExprPtr, TypeRef> {
        TypeRef t = info.type;
        lir::LExprPtr pl = self->builder().var_ref(root, t, info.slot);
        for (size_t p = root.size(); p < path.size() && t; ) {
            size_t e = path.find('.', p + 1);
            if (e == std::string::npos) e = path.size();
            std::string seg = path.substr(p + 1, e - p - 1);
            TypeRef ft = self->path_segment_type(t, seg);
            if (!ft) return {nullptr, nullptr};
            if (auto star = seg == "*" && is_box(t) ? self->box_place_(pl, false) : nullptr) {   // `b.*`: the Box's place
                pl = std::move(star);
                ft = self->expr_type(pl);
            } else if (self->dst_ptr_(t) && !slice_pointee_of(t)) {
                if (!(pl = self->dst_prefix_field_(std::move(pl), t, seg))) return {nullptr, nullptr};
            } else if (seg == "*") pl = self->builder().deref(std::move(pl), ft);
            else if (TypeRef(t).kind() == K::Tuple)
                pl = self->builder().tuple_index(std::move(pl), (uint32_t)std::stoul(seg), ft);
            else pl = self->builder().field_read(std::move(pl), seg, ft);
            t = ft;
            p = e;
        }
        return {std::move(pl), t};
    };
    bool any = false;
    for (auto& [q, _f] : frame.cond_move_flags) {
        if (!under(q, root)) continue;
        if (q.find(".#") != std::string::npos) return false;
        TypeRef t = info.type;
        for (size_t p = root.size(); p < q.size() && t; ) {
            size_t e = q.find('.', p + 1);
            if (e == std::string::npos) e = q.size();
            if (TypeRef(t).kind() != K::Struct && TypeRef(t).kind() != K::Tuple) return false;
            t = self->path_segment_type(t, q.substr(p + 1, e - p - 1));
            p = e;
        }
        if (!t) return false;
        any = true;
    }
    if (!any) return false;
    // Paths under the root moved on every path (no flag of their own).
    std::set<std::string> gone;
    for (auto& mv : moved_vars_)
        if (under(mv, root)) gone.insert(mv);
    for (auto& q : frame.cond_move_static_moves)
        if (under(q, root)) gone.insert(q);
    for (auto& [q, _f] : frame.cond_move_flags) gone.erase(q);
    auto flagged_under = [&](const std::string& path) {
        for (auto& [q, _f] : frame.cond_move_flags) if (under(q, path)) return true;
        return false;
    };
    auto move_and_drop = [&](const std::string& path, std::vector<std::string> skips,
                             std::vector<lir_view::StmtRef>& out) {
        auto [pl, pt] = place_of(path);
        if (!pl || !pt) return;
        VarInfo tinfo;
        tinfo.type = pt;
        std::string tmp = std::format("__cmfd_{}", self->tmp_var_count_++);
        auto d = self->make_drop_stmt(tmp, tinfo, &skips);
        if (!d) return;
        lir::SLet sl;
        sl.name = tmp; sl.type = pt; sl.is_mut = false; sl.value = std::move(pl);
        sl.compiler_glue = true;   // #121-A provenance: exempt from the Let walkers
        out.push_back(self->make_stmt_emit(node_line_, std::move(sl)));
        out.push_back(std::move(*d));
    };
    std::function<void(const std::string&, TypeRef, std::vector<lir_view::StmtRef>&)> open;
    auto visit = [&](const std::string& child, TypeRef ct, std::vector<lir_view::StmtRef>& out) {
        if (auto f = frame.cond_move_flags.find(child); f != frame.cond_move_flags.end()) {
            std::vector<lir_view::StmtRef> body;
            open(child, ct, body);
            if (body.empty()) return;
            lir::SIf sif;
            sif.cond = self->builder().var_ref(f->second, self->prim(K::Bool));
            sif.then_ = lir_mirror_block(*cur_prog_, body);
            out.push_back(self->make_stmt_emit(node_line_, std::move(sif)));
            return;
        }
        if (!gone.count(child)) open(child, ct, out);
    };
    open = [&](const std::string& path, TypeRef pt, std::vector<lir_view::StmtRef>& out) {
        if (!flagged_under(path)) {
            std::vector<std::string> skips;
            for (auto& q : gone) if (under(q, path)) skips.push_back(q.substr(path.size() + 1));
            move_and_drop(path, std::move(skips), out);
            return;
        }
        // ADR 0055 D6: a Box opens at `*`; an unsized `*b` is never moved whole, so its sized prefix fields open and
        // the Box's own drop drops the rest of its content, then frees.
        if (is_box(pt)) {
            TypeRef s = TypeRef(pt).type_args()[0];
            std::vector<std::string> skip;
            if (self->pointee_meta_(s) == logos::compiler::layout::Meta::Thin) {
                skip.push_back("*");
                visit(path + ".*", s, out);
            } else if (auto* si = self->find_struct_repr_(TypeRef(s).pkg_name(), TypeRef(s).struct_name()))
                for (size_t i = 0; i + 1 < si->fields.size(); ++i) {
                    std::string fname(si->fields[i].name);
                    skip.push_back("*." + fname);
                    if (TypeRef ft = self->path_segment_type(s, fname)) visit(path + ".*." + fname, ft, out);
                }
            if (path == root) {
                if (auto d = make_drop_stmt(root, info, &skip)) out.push_back(std::move(*d));
            } else move_and_drop(path, std::move(skip), out);
            return;
        }
        if (TypeRef(pt).kind() == K::Tuple) {
            auto es = TypeRef(pt).tuple_elems();
            for (size_t i = 0; i < es.size(); ++i) visit(path + "." + std::to_string(i), es[i], out);
            return;
        }
        if (auto* si = self->find_struct_repr_(TypeRef(pt).pkg_name(), TypeRef(pt).struct_name()))
            for (auto& f : si->fields) {
                std::string fname(f.name);
                if (TypeRef ft = self->path_segment_type(pt, fname))
                    visit(path + "." + fname, ft, out);
            }
    };
    open(root, info.type, drops);
    return true;
}

std::optional<lir_view::StmtRef> SemaChecker::make_drop_stmt(
        const std::string& name, const VarInfo& info,
        const std::vector<std::string>* extra_moved,
        const std::set<std::string>* not_moved) const {
    // #123 — `#[no_auto_drop]`: EMIT NOTHING. This is the origin of every
    // compiler-emitted scope drop; `has_droppable_fields` below already answers
    // false for the field-glue half, so the only thing that reached here was
    // the `drop_fn_for` (user-`impl Drop`) half — and it ran.
    if (type_no_auto_drop(info.type)) return std::nullopt;
    // B8: a declared-uninit var's drop is gated at RUNTIME by mlir-gen's dynamic
    // drop flag (it only runs the destructor if the slot holds a live value), so
    // we EMIT the drop here regardless of static init-state — the flag handles
    // the early-return / conditional-init paths. (Previously this skipped uninit
    // vars statically; the flag is exact and also drops conditionally-stored
    // values that the static skip leaked.)
    auto dfn = drop_fn_for(info.type);
    bool df  = has_droppable_fields(info.type);
    if (dfn.empty() && !df) return std::nullopt;
    // Suppress auto-drop of the `self` param of a Drop fn — calling drop
    // on `self` from inside its own drop body is infinite recursion.
    // Detected via name match: when the resolved drop_fn equals the
    // currently-being-lowered fn's mangled name. Mono will re-mangle the
    // call site to the concrete instance, but the SAME identity match
    // holds because both sides see the same template name at sema time.
    if (!dfn.empty() && !current_fn_mangled_.empty()) {
        // Both names may carry an overload-disambig "__g__..." suffix —
        // strip from each before compare so the self-recursion check
        // catches the template-vs-template equivalence.
        // Strip pkg prefix (`pkg.`) and overload-disambig suffix (`__[fg]__`)
        // before compare so the self-recursion check catches the
        // template-vs-template equivalence. After unconditional pkg-mangling
        // dfn carries `pkg.Base__drop__g__sig` while current_fn_mangled_ may
        // be the bare `Base__drop`.
        auto strip_g = [](std::string s) {
            if (auto dot = s.rfind('.'); dot != std::string::npos)
                s = s.substr(dot + 1);
            if (auto p = s.find("__g__"); p != std::string::npos) s.resize(p);
            else if (auto p = s.find("__f__"); p != std::string::npos) s.resize(p);
            return s;
        };
        if (strip_g(dfn) == strip_g(current_fn_mangled_)) return std::nullopt;
    }
    // Collect field paths that were moved out of this var. moved_vars_ stores
    // dotted paths like "<name>.<field>" and deeper ("<name>.a.b").
    // T1-10 (B78): pass the FULL relative path — the mlir-gen SDrop walk is
    // path-aware: an exact segment match skips that field; a DEEPER path
    // recurses into the field and drops its non-moved SIBLINGS (pre-fix the
    // first-segment truncation skipped the whole field, leaking `o.i.t`
    // after `move o.i.s`).
    std::vector<std::string> moved_fields;
    if (extra_moved) moved_fields = *extra_moved;
    {
        std::string prefix = name + ".";
        for (auto& mv : moved_vars_) {
            if (mv.size() <= prefix.size()) continue;
            if (mv.compare(0, prefix.size(), prefix) != 0) continue;
            std::string path = mv.substr(prefix.size());
            bool seen = false;
            for (auto& f : moved_fields) if (f == path) { seen = true; break; }
            if (!seen) moved_fields.push_back(std::move(path));
        }
    }
    if (not_moved)
        std::erase_if(moved_fields, [&](const std::string& f) { return not_moved->count(f) != 0; });
    if (!cur_prog_) return lir_view::StmtRef{};
    if (!filling_upvar_.empty() && name == filling_upvar_) {
        // fill_upvar_drop_: the upvar is an env field, read (moved) into a temporary that drops.
        auto* self = const_cast<SemaChecker*>(this);
        std::string tmp = std::format("__cud_{}", self->tmp_var_count_++);
        lir::SLet sl;
        sl.name = tmp; sl.type = info.type; sl.is_mut = false; sl.compiler_glue = true;
        sl.value = self->builder().var_ref(name, info.type, info.slot);
        std::vector<lir_view::StmtRef> b{self->make_stmt_emit(node_line_, std::move(sl)),
            lir_view::StmtRef(cur_prog_->type_pool.arena(),
                lir_mirror_emit_drop(*cur_prog_, node_line_, tmp, dfn, info.type, df, moved_fields, 0xFFFFFFFFu))};
        lir::SIf sif;
        sif.cond = self->builder().lit_bool(true, self->prim(LogosType::Kind::Bool));
        sif.then_ = lir_mirror_block(*cur_prog_, b);
        return self->make_stmt_emit(node_line_, std::move(sif));
    }
    return lir_view::StmtRef(cur_prog_->type_pool.arena(),
        lir_mirror_emit_drop(*cur_prog_, node_line_, shadow_user_name(name), dfn, info.type, df, moved_fields,
                             info.slot));
}

// Single inner loop behind every drop walk (was 4 drifting copies). A value
// moved into a `move` closure is the closure's: its field drops with it (ADR
// 0030 S10 row 4), so a moved local is simply not dropped here.
void SemaChecker::emit_frame_drops(const Frame& frame,
                                   std::vector<lir_view::StmtRef>& drops,
                                   const std::set<std::string>* extra_skip) const {
    auto eligible = [&](const std::string& n) -> const VarInfo* {
        if (extra_skip && extra_skip->count(n)) return nullptr;
        if (moved_vars_.count(n)) return nullptr;
        auto vit = frame.vars.find(n);
        return vit == frame.vars.end() ? nullptr : &vit->second;
    };
    for (auto it = frame.var_order.rbegin(); it != frame.var_order.rend(); ++it) {
        const std::string& n = *it;
        // An FnOnce body's upvar (adopt_upvar_): an empty `if true {}` and this exit's state of it — its moved
        // paths and flags. The literal fills it once its captures are known (fill_upvar_drop_): the parts of
        // each by-value capture the body moves that are still there. Not before: the capture analysis would
        // read the drops' places as uses of the binding.
        if (auto uv = frame.vars.find(n); frame.closure_boundary && uv != frame.vars.end() && uv->second.upvar) {
            auto* self = const_cast<SemaChecker*>(this);
            UpvarDrop d;
            d.name = n; d.info = uv->second; d.info.upvar = false; d.line = node_line_;
            d.frame = size_t(&frame - scope_.data());
            for (auto& m : moved_vars_) if (shadow_is_path_of(m, n)) d.moved.insert(m);
            for (auto& [q, f] : frame.cond_move_flags) if (shadow_is_path_of(q, n)) d.flags[q] = f;
            for (auto& q : frame.cond_move_static_moves) if (shadow_is_path_of(q, n)) d.statics.insert(q);
            lir::SIf sif;
            sif.cond = self->builder().lit_bool(true, self->prim(LogosType::Kind::Bool));
            sif.then_ = lir_mirror_block(*cur_prog_, {});
            auto st = self->make_stmt_emit(node_line_, std::move(sif));
            d.stmt = st.addr();
            if (d.frame < scope_.size()) self->upvar_drops_.push_back(std::move(d));
            drops.push_back(st);
            continue;
        }
        // #118 — a local whose ownership at this point depends on the PATH
        // TAKEN carries a runtime drop flag; its destructor is emitted
        // GUARDED rather than skipped. This arm must precede `eligible`,
        // which returns nullptr for anything in `moved_vars_` — the union
        // merge puts a conditionally-moved local there, which is precisely
        // how the leak was produced (`if c { k = a } else { k = b }` skipped
        // BOTH sources, so whichever branch was not taken lost its value).
        // #121 — A FIELD PATH ROOTED AT THIS LOCAL CARRIES ITS OWN FLAG. The
        // container's SDrop below already SKIPS the path statically (the union
        // merge put `h.p` in moved_vars_, and make_drop_stmt turns that into a
        // `moved_fields` entry), so the path that did NOT move it had no
        // destructor at all — the #118 leak, one dot away. Emit that
        // destructor here, guarded, as a move-and-drop of the place: `if
        // <flag> { let __cmfd_N: FT = h.p; drop __cmfd_N; }`. Placed BEFORE the
        // container's own drop because a by-value user `Drop` on the container
        // consumes its fields, and the field's value must be out first.
        // Rust drop elaboration: a local with flagged descendant paths is
        // opened along them (emit_open_drop); guarded by its own flag when the
        // whole local was also moved on some paths.
        bool opened = false;
        {
            auto cf = frame.cond_move_flags.find(n);
            const VarInfo* vi = nullptr;
            if (cf != frame.cond_move_flags.end()) {
                if (auto vit = frame.vars.find(n); vit != frame.vars.end()) vi = &vit->second;
            } else vi = eligible(n);
            std::vector<lir_view::StmtRef> od;
            if (vi && emit_open_drop(frame, n, *vi, od)) {
                opened = true;
                if (cf != frame.cond_move_flags.end() && !od.empty()) {
                    auto* self = const_cast<SemaChecker*>(this);
                    lir::SIf sif;
                    sif.cond = self->builder().var_ref(cf->second, self->prim(LogosType::Kind::Bool));
                    sif.then_ = lir_mirror_block(*cur_prog_, od);
                    drops.push_back(self->make_stmt_emit(node_line_, std::move(sif)));
                } else
                    for (auto& st : od) drops.push_back(std::move(st));
            }
        }
        if (!opened) emit_cond_move_field_drops(frame, n, drops);
        // #121-A — WHOEVER HOLDS THE BIT OWNS THE PLACE. Every path under `n`
        // that carries its own drop flag was just destroyed (guarded) by the
        // call above, so the container's drop below must not recurse into it.
        // `moved_vars_` is NOT a sufficient witness for that: a merge inside a
        // LOOP BODY has its per-branch move set reverted, so `h.p` was flagged
        // and simultaneously absent from the skip list — MEASURED as `M1 M2 D1
        // D2 D1` on BOTH arms of `while true { if c { consume(h.p); break; }
        // else { break; } }`, rc 0, a live double free with no ancestor/
        // descendant overlap anywhere in the program.
        std::vector<std::string> fd = flagged_descendants(frame, n);
        // AN ENUM PAYLOAD FIELD MOVED ON SOME PATHS (a guarded arm, or one an
        // earlier arm of the same variant can pre-empt). The place `e.#<d>.<i>`
        // exists only under tag d, so its flag cannot guard a field drop; it
        // guards the WHOLE drop instead: flag set → the field is still owned,
        // drop `e` entire; flag clear → drop `e` skipping that field.
        bool enum_path_pair = false;
        if (!opened && !frame.cond_move_flags.count(n)) {
            std::vector<std::pair<std::string, std::string>> hps;   // (relative path, flag)
            const std::string hpre = n + ".#";
            for (auto& [path, flag] : frame.cond_move_flags)
                if (path.size() > hpre.size() && path.compare(0, hpre.size(), hpre) == 0)
                    hps.emplace_back(path.substr(n.size() + 1), flag);
            // One level per distinct FLAG: the leaves one arm moved share it
            // (elaborate_cond_moves), and they are skipped together.
            std::vector<std::pair<std::string, std::vector<std::string>>> groups;   // flag → paths
            for (auto& [rel, flag] : hps) {
                auto g = std::find_if(groups.begin(), groups.end(),
                                      [&](const auto& e) { return e.first == flag; });
                if (g == groups.end()) groups.push_back({flag, {rel}});
                else g->second.push_back(rel);
            }
            if (!hps.empty() && groups.size() <= 4)
                if (auto* info = eligible(n)) {
                    auto* self = const_cast<SemaChecker*>(this);
                    std::set<std::string> all_hp;
                    for (auto& h : hps) all_hp.insert(h.first);
                    // Level k: under flag k set its paths are still owned (not
                    // skipped), under it clear they are skipped; one whole drop per leaf.
                    std::function<std::vector<lir_view::StmtRef>(size_t, std::vector<std::string>)> build =
                        [&](size_t k, std::vector<std::string> skips) -> std::vector<lir_view::StmtRef> {
                        std::vector<lir_view::StmtRef> out;
                        if (k == groups.size()) {
                            std::vector<std::string> fdk = fd;
                            fdk.insert(fdk.end(), skips.begin(), skips.end());
                            std::set<std::string> keep;
                            for (auto& h : all_hp)
                                if (std::find(skips.begin(), skips.end(), h) == skips.end()) keep.insert(h);
                            if (auto d = make_drop_stmt(n, *info, &fdk, &keep)) out.push_back(std::move(*d));
                            return out;
                        }
                        auto boolt = self->prim(LogosType::Kind::Bool);
                        for (int neg = 0; neg < 2; ++neg) {
                            auto sk = skips;
                            if (neg) sk.insert(sk.end(), groups[k].second.begin(), groups[k].second.end());
                            auto inner = build(k + 1, sk);
                            if (inner.empty()) continue;
                            lir::SIf sif;
                            auto fv = self->builder().var_ref(groups[k].first, boolt);
                            sif.cond = neg ? self->builder().unary(std::string("!"), std::move(fv), boolt)
                                           : std::move(fv);
                            sif.then_ = lir_mirror_block(*cur_prog_, inner);
                            out.push_back(self->make_stmt_emit(node_line_, std::move(sif)));
                        }
                        return out;
                    };
                    for (auto& st : build(0, {})) drops.push_back(std::move(st));
                    enum_path_pair = true;
                }
        }
        if (enum_path_pair || opened) {
        } else if (auto cf = frame.cond_move_flags.find(n);
            cf != frame.cond_move_flags.end()) {
            // ⚠ `extra_skip` is DELIBERATELY not consulted here. Its one
            // caller passes `body_ever_moved_` — the fn-epilogue's
            // conservative "a param moved on ANY branch gets no drop at all"
            // rule, whose own comment names drop-flag elaboration as the
            // proper fix and whose cost is exactly the leak this task is
            // about. A flagged local has an EXACT runtime answer, so the
            // conservative skip is superseded for it (and only for it).
            if (auto vit = frame.vars.find(n); vit != frame.vars.end())
                if (auto d = make_drop_stmt(n, vit->second, &fd))
                    drops.push_back(guard_with_flag(cf->second, std::move(*d)));
        } else if (auto* info = eligible(n)) {
            if (auto d = make_drop_stmt(n, *info, &fd))
                drops.push_back(std::move(*d));
        }
    }
}

// #118 — THE CONDITIONAL-MOVE ELABORATION, shared by every branch construct
// (if-stmt, if-expr, match-stmt, match-expr). `reaching` is the set of
// alternative paths that arrive at the enclosing frame's scope-exit drops —
// which is NOT the same as the non-diverging ones: a `return` branch leaves
// the function (its moves are already accounted for at the return's own
// unwind), while a `break`/`continue` branch still arrives, via the loop edge.
//
// A local moved on SOME reaching path and not others has no static ownership
// answer, so it gets a runtime flag: true at the declaration, cleared on each
// path that moved it, tested at the drop. Everything else is untouched — a
// local moved on EVERY reaching path keeps today's static suppression, and a
// local moved on none keeps today's unguarded drop. Cost is therefore one i8
// and one branch per CONDITIONALLY-moved local, zero for the rest.
void SemaChecker::elaborate_cond_moves(const std::set<std::string>& pre,
                                       std::vector<CondMoveBranch>& reaching) {
    if (reaching.size() < 2) return;
    std::set<std::string> cand;
    for (auto& b : reaching)
        for (auto& n : b.moves)
            if (!pre.count(n)) cand.insert(n);
    // #121 — MOVING A PREFIX MOVES THE PATH. A branch that moved the whole
    // container moved `h.p` with it, even though `h.p` never appears in that
    // branch's move set. Without this the path's flag stayed SET on the arm
    // that consumed the container, and the guarded field drop destroyed a
    // value the callee had already destroyed — a double free (measured:
    // `if c { consume(h.p); } else { eatH(h); }`, 2 values in, 3 destructor
    // calls out). The prefix test is by SEGMENT, so `h.pq` is not a prefix
    // of `h.p`.
    auto branch_moved = [](const CondMoveBranch& b, const std::string& n) {
        if (b.moves.count(n)) return true;
        for (auto& m : b.moves)
            if (m.size() < n.size() && n[m.size()] == '.' &&
                n.compare(0, m.size(), m) == 0)
                return true;
        return false;
    };
    // Enum payload paths (`e.#<d>.<i>…`) moved on the SAME reaching branches
    // share ONE flag: their values are equal on every path, and
    // emit_frame_drops expands one level per distinct flag (at most four). One
    // flag per path let the five leaves one arm moves overflow that bound and
    // leak on every other arm.
    std::map<std::string, std::string> shared_enum_flag;   // root.#d + branch signature → flag
    for (auto& n : cand) {
        bool all = true;
        for (auto& b : reaching) if (!branch_moved(b, n)) { all = false; break; }
        // Moved on every reaching path AND not already flagged by an inner
        // merge: the union suppression is exact, leave it alone.
        if (all && !has_cond_move_flag(n)) { note_static_move(n); continue; }
        std::string fl, key;
        if (auto hp = n.find(".#"); hp != std::string::npos && !has_cond_move_flag(n)) {
            key = n.substr(0, n.find('.', hp + 2)) + '|';
            for (auto& b : reaching) key += branch_moved(b, n) ? '1' : '0';
            if (auto it = shared_enum_flag.find(key); it != shared_enum_flag.end() &&
                alias_cond_move_flag(n, it->second))
                fl = it->second;
        }
        if (fl.empty()) fl = cond_move_flag_for(n);
        if (fl.empty()) continue;
        if (!key.empty()) shared_enum_flag.emplace(key, fl);
        for (auto& b : reaching) {
            if (!branch_moved(b, n)) continue;   // #121: a prefix move counts
            bool handled = false;
            for (size_t i = b.clear_mark; i < b.clear_end && i < flag_clear_log_.size(); ++i)
                if (flag_clear_log_[i] == n) { handled = true; break; }
            if (handled) continue;   // an inner merge inside this branch did it
            if (b.blk)      splice_flag_clear(*b.blk, cond_move_clear_stmt(fl));
            else if (b.val) *b.val = append_stmt_to_value(*b.val,
                                                          cond_move_clear_stmt(fl));
            flag_clear_log_.push_back(n);
        }
    }
    // A path moved before the join and re-initialised on some reaching branches only (`let d = x; if c { x = v; }`)
    // is live after it on those: its flag is set at their end and cleared at the others'.
    for (auto& n : pre) {
        size_t live = 0;
        for (auto& b : reaching) live += !branch_moved(b, n);
        if (live == 0 || live == reaching.size()) continue;   // still moved / re-initialised on every path
        std::string fl = cond_move_flag_for(n);
        if (fl.empty()) continue;
        for (auto& b : reaching) {
            bool handled = false;
            for (size_t i = b.clear_mark; i < b.clear_end && i < flag_clear_log_.size(); ++i)
                if (flag_clear_log_[i] == n) { handled = true; break; }
            if (handled) continue;   // an inner merge inside this branch did it
            auto st = cond_move_clear_stmt(fl, !branch_moved(b, n));
            if (b.blk) splice_flag_clear(*b.blk, st);
            else if (b.val) *b.val = append_stmt_to_value(*b.val, st);
            flag_clear_log_.push_back(n);
        }
    }
}

// #118 — `if <flag> { <drop> }`. const like its only caller (emit_frame_drops
// and the three collect_* walks); the builder writes through cur_prog_, which
// is a pointer, exactly as make_drop_stmt above already does.
lir_view::StmtRef SemaChecker::guard_with_flag(const std::string& flag,
                                               lir_view::StmtRef d) const {
    auto* self = const_cast<SemaChecker*>(this);
    lir::SIf sif;
    sif.cond = self->builder().var_ref(flag, self->prim(LogosType::Kind::Bool));
    std::vector<lir_view::StmtRef> b;
    b.push_back(std::move(d));
    sif.then_ = lir_mirror_block(*cur_prog_, b);
    return self->make_stmt_emit(node_line_, std::move(sif));
}

// The drops an FnOnce body's exit owes upvar `d.name`, now that the literal's captures are known: for each
// capture of it the body moves (a ByValue one), what of that place this exit still holds. A whole capture is
// the body's local: the frame drop walk over the exit's state. A narrow one (`p.a`) is its place: moved
// out and dropped unless the exit moved it, behind its flag when it moved it on some paths.
void SemaChecker::fill_upvar_drop_(const UpvarDrop& d, const std::vector<std::string>& paths,
                                   const std::vector<TypeRef>& place_types,
                                   const std::function<lir::LExprPtr(size_t)>& place) {
    std::vector<lir_view::StmtRef> out;
    const uint32_t saved_line = node_line_;
    node_line_ = d.line;
    auto under = [](const std::string& q, const std::string& p) {
        return q.size() > p.size() + 1 && q.compare(0, p.size(), p) == 0 && q[p.size()] == '.';
    };
    for (size_t i = 0; i < paths.size(); ++i) {
        const std::string& c = paths[i];
        if (c == d.name) {
            Frame fk;
            fk.vars[c] = d.info;
            fk.var_order.push_back(c);
            for (auto& [q, f] : d.flags) fk.cond_move_flags[q] = f;
            fk.cond_move_static_moves = d.statics;
            auto saved = std::exchange(moved_vars_, d.moved);
            filling_upvar_ = c;
            emit_frame_drops(fk, out);
            filling_upvar_.clear();
            moved_vars_ = std::move(saved);
            continue;
        }
        bool gone = false, flagged_under = false;
        for (auto& m : d.moved) gone = gone || m == c || under(c, m);
        for (auto& [q, f] : d.flags) flagged_under = flagged_under || under(q, c);
        auto fl = d.flags.find(c);
        if (flagged_under || (gone && fl == d.flags.end()) || !place_types[i]) continue;
        std::vector<std::string> skips;
        for (auto& m : d.moved) if (under(m, c)) skips.push_back(m.substr(c.size() + 1));
        std::string tmp = std::format("__cud_{}", tmp_var_count_++);
        VarInfo tv; tv.type = place_types[i];
        auto dr = make_drop_stmt(tmp, tv, &skips);
        if (!dr) continue;
        lir::SLet sl;
        sl.name = tmp; sl.type = place_types[i]; sl.is_mut = false; sl.compiler_glue = true;
        sl.value = place(i);
        std::vector<lir_view::StmtRef> b{make_stmt_emit(node_line_, std::move(sl)), *dr};
        if (fl == d.flags.end()) { for (auto& st : b) out.push_back(st); continue; }
        lir::SIf sif;
        sif.cond = builder().var_ref(fl->second, prim(LogosType::Kind::Bool));
        sif.then_ = lir_mirror_block(*cur_prog_, b);
        out.push_back(make_stmt_emit(node_line_, std::move(sif)));
    }
    node_line_ = saved_line;
    lir_mirror_set_if_then(*cur_prog_, d.stmt, lir_mirror_block(*cur_prog_, out));
}

std::vector<lir_view::StmtRef> SemaChecker::collect_drops() const {
    std::vector<lir_view::StmtRef> drops;
    if (scope_.empty()) return drops;
    emit_frame_drops(scope_.back(), drops);
    return drops;
}

std::vector<lir_view::StmtRef> SemaChecker::collect_all_drops() const {
    std::vector<lir_view::StmtRef> drops;
    for (auto fit = scope_.rbegin(); fit != scope_.rend(); ++fit) {
        emit_frame_drops(*fit, drops);
        // G156-7: stop at a closure boundary — a `return` inside a closure body
        // drops only the closure's own frames, never the enclosing function's
        // captured locals (which the closure borrows, or holds moved into its fields).
        if (fit->closure_boundary) break;
    }
    return drops;
}

std::vector<lir_view::StmtRef> SemaChecker::collect_drops_to_loop(size_t cross) const {
    std::vector<lir_view::StmtRef> drops;
    for (auto fit = scope_.rbegin(); fit != scope_.rend(); ++fit) {
        emit_frame_drops(*fit, drops);
        // Stop AFTER dropping the loop-body frame: break/continue leaves the
        // loop via its edge, so the iteration's locals (incl. this frame's) are
        // released here; outer (enclosing-fn) frames stay live. A labeled
        // break/continue crosses `cross` inner loop bodies first. A closure
        // boundary also stops the walk (a break can't cross it).
        if (fit->closure_boundary) break;
        if (fit->loop_boundary) { if (cross == 0) break; --cross; }
    }
    return drops;
}

// ── Name helpers ─────────────────────────────────────────────────────────────

std::string SemaChecker::struct_name_of(std::string_view var_name) {
    auto t = lookup(var_name);
    if (!t) return {};
    if (TypeRef(t).kind() == LogosType::Kind::Struct ||
        TypeRef(t).kind() == LogosType::Kind::ZonedStruct) return TypeRef(t).struct_name().to_string();
    if (is_ref_like(TypeRef(t).kind()) && TypeRef(t).pointee() &&
        (TypeRef(t).pointee().kind() == LogosType::Kind::Struct ||
         TypeRef(t).pointee().kind() == LogosType::Kind::ZonedStruct))
        return TypeRef(t).pointee().struct_name().to_string();
    return {};
}


std::string SemaChecker::struct_name_from_type(TypeRef t) {
    if (!t) return {};
    if (TypeRef(t).kind() == LogosType::Kind::Struct || TypeRef(t).kind() == LogosType::Kind::ZonedStruct) {
        if (!TypeRef(t).type_args().empty()) return concrete_struct_name(t);
        return TypeRef(t).struct_name().to_string();
    }
    if (is_ref_like(TypeRef(t).kind()) && TypeRef(t).pointee() &&
        (TypeRef(t).pointee().kind() == LogosType::Kind::Struct ||
         TypeRef(t).pointee().kind() == LogosType::Kind::ZonedStruct)) {
        if (!TypeRef(t).pointee().type_args().empty()) return concrete_struct_name(TypeRef(t).pointee());
        return TypeRef(t).pointee().struct_name().to_string();
    }
    return {};
}


// ── Type parameter helpers ───────────────────────────────────────────────────

std::vector<std::string> SemaChecker::read_lifetime_params(TinyMapView node) {
    std::vector<std::string> result;
    if (!node.has_key(la::TYPE_PARAMS)) return result;
    AnyVal tpav = node.get(la::TYPE_PARAMS.code);
    if (tpav.is_null()) return result;
    auto tplist = map_of(tpav);
    if (!tplist.has_key(la::ITEMS)) return result;
    auto tpitems = arr_of(tplist.get(la::ITEMS.code));
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        if (code_of(tpnode) != la::LIFETIME_PARAM) continue;
        // ── RESERVED LIFETIME BINDER NAMES (E0262 / E0263) ──────────────
        // A lifetime BINDER may not be spelled 'static (E0262) nor with a
        // keyword (`'self`, `'let`). ONE site for every declaration kind that
        // routes its binders through here — NOT trait declarations, whose
        // binders never arrive: see PROBES.md `ltbindresv` (2026-08-31).
        {
            std::string nm(str_of(tpnode.get(la::NAME.code)));
            std::string_view bare(nm);
            if (!bare.empty() && bare.front() == '\'') bare.remove_prefix(1);
            static const char* kResv[] = {
                "static","self","Self","let","fn","if","else","for","while",
                "loop","match","struct","enum","impl","trait","type","mut",
                "ref","return","true","false","as","use","pub","const",
                "where","move","in","break","continue","super","crate",
                "package","mod","dyn","box","unsafe","extern","yield","await"};
            bool resv = false;
            for (const char* k : kResv) if (bare == k) { resv = true; break; }
            if (resv)
                error(std::format("lifetime parameter '{}': reserved name — "
                                  "a lifetime binder may not be spelled '{}'",
                                  nm, bare));
        }
        result.push_back(std::string(str_of(tpnode.get(la::NAME.code))));
    }
    return result;
}

// B65: extract `'long: 'short` clauses from a node's TYPE_PARAMS items.
// LIFETIME_PARAM nodes with non-empty ITEMS encode outlives bounds:
//   `'long: 'a + 'b + 'c` → ('long, 'a), ('long, 'b), ('long, 'c)
// Each ITEMS entry is a LIFETIME_PARAM sub-node with NAME = shorter lifetime.
std::vector<std::pair<std::string, std::string>>
SemaChecker::read_lifetime_outlives_from(TinyMapView node, int32_t field_code) {
    std::vector<std::pair<std::string, std::string>> result;
    if (!node.has_key(field_code)) return result;
    AnyVal tpav = node.get(field_code);
    if (tpav.is_null()) return result;
    auto tplist = map_of(tpav);
    if (!tplist.has_key(la::ITEMS)) return result;
    auto tpitems = arr_of(tplist.get(la::ITEMS.code));
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        if (code_of(tpnode) != la::LIFETIME_PARAM) continue;
        if (!tpnode.has_key(la::ITEMS)) continue;
        std::string longer(str_of(tpnode.get(la::NAME.code)));
        auto inner = arr_of(tpnode.get(la::ITEMS.code));
        for (uint64_t j = 0; j < inner.size(); ++j) {
            auto inode = map_of(inner.get(j));
            if (code_of(inode) != la::LIFETIME_PARAM) continue;
            std::string shorter(str_of(inode.get(la::NAME.code)));
            result.emplace_back(longer, shorter);
        }
    }
    return result;
}

std::vector<std::pair<std::string, std::string>>
SemaChecker::read_lifetime_outlives(TinyMapView node) {
    return read_lifetime_outlives_from(node, la::TYPE_PARAMS.code);
}

// ── Phase 2-1: cfg!() predicate evaluation ────────────────────────────────
//
// cfg!() syntax is restricted to a fixed grammar (IDENT / IDENT="str" /
// all(...) / any(...) / not(...)). A full re-parse via the main Logos
// parser would be overkill; the mini-parser below tokenises the raw
// text directly. Builtin keys resolve against compile-target metadata;
// `feature = "name"` resolves against the `cfg_features_` set populated
// from --cfg flags / lforge manifest.

namespace {

struct CfgLexer {
    std::string_view src;
    size_t pos = 0;
    void skip_ws() { while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos]))) ++pos; }
    bool eof() { skip_ws(); return pos >= src.size(); }
    char peek() { skip_ws(); return pos < src.size() ? src[pos] : '\0'; }
    bool consume(char c) { skip_ws(); if (pos < src.size() && src[pos] == c) { ++pos; return true; } return false; }
    std::string read_ident() {
        skip_ws();
        size_t start = pos;
        while (pos < src.size()) {
            char c = src[pos];
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ++pos;
            else break;
        }
        return std::string(src.substr(start, pos - start));
    }
    std::string read_string_lit() {
        skip_ws();
        if (pos >= src.size() || src[pos] != '"') return {};
        ++pos;
        size_t start = pos;
        while (pos < src.size() && src[pos] != '"') ++pos;
        std::string s(src.substr(start, pos - start));
        if (pos < src.size()) ++pos;  // closing quote
        return s;
    }
};

}  // namespace

// Compile-target metadata. For the current Logos runtime these match the
// platform the compiler is built for. Eventually a `--target` flag would
// override; for now we expose host-platform values.
static const char* k_target_arch =
#if defined(__x86_64__)
    "x86_64"
#elif defined(__aarch64__)
    "aarch64"
#elif defined(__i386__)
    "x86"
#else
    "unknown"
#endif
    ;
static const char* k_target_os =
#if defined(__linux__)
    "linux"
#elif defined(__APPLE__)
    "macos"
#elif defined(_WIN32)
    "windows"
#else
    "unknown"
#endif
    ;
static const char* k_target_endian =
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    "big"
#else
    "little"
#endif
    ;
static const char* k_target_family =
#if defined(__unix__) || defined(__APPLE__)
    "unix"
#elif defined(_WIN32)
    "windows"
#else
    ""
#endif
    ;
static const char* k_target_pointer_width = sizeof(void*) == 8 ? "64" : "32";

static bool match_cfg_key_value(std::string_view key, std::string_view val,
                                const logos::compiler::StrSet& features) {
    if (key == "target_arch")          return val == k_target_arch;
    if (key == "target_os")            return val == k_target_os;
    if (key == "target_endian")        return val == k_target_endian;
    if (key == "target_family")        return val == k_target_family;
    if (key == "target_pointer_width") return val == k_target_pointer_width;
    if (key == "feature")              return features.count(std::string(val)) != 0;
    // Unknown key — match Rust: silently false.
    return false;
}

static bool match_cfg_flag(std::string_view name,
                           const logos::compiler::StrSet& features) {
    // Bare identifiers: `unix`, `windows`, `test`, `debug_assertions`, etc.
    if (name == "unix")               return std::string_view(k_target_family) == "unix";
    if (name == "windows")            return std::string_view(k_target_family) == "windows";
    if (name == "test")               return features.count("test") != 0;
    if (name == "debug_assertions")   return features.count("debug_assertions") != 0;
    // Otherwise treat as a feature-like flag, checked against features set.
    return features.count(std::string(name)) != 0;
}

static bool parse_and_eval_cfg(CfgLexer& lex,
                               const logos::compiler::StrSet& features);

static bool parse_cfg_combinator_args(CfgLexer& lex,
                                      const logos::compiler::StrSet& features,
                                      std::vector<bool>& out) {
    // Already past '('. Read predicates separated by commas until ')'.
    while (true) {
        if (lex.eof()) return false;
        if (lex.peek() == ')') { lex.consume(')'); return true; }
        bool v = parse_and_eval_cfg(lex, features);
        out.push_back(v);
        lex.skip_ws();
        if (lex.consume(',')) continue;
        if (lex.consume(')')) return true;
        return false;
    }
}

static bool parse_and_eval_cfg(CfgLexer& lex,
                               const logos::compiler::StrSet& features) {
    std::string ident = lex.read_ident();
    if (ident.empty()) return false;
    if (lex.consume('(')) {
        // Combinator: all(...) / any(...) / not(...).
        std::vector<bool> children;
        if (!parse_cfg_combinator_args(lex, features, children)) return false;
        if (ident == "all") {
            for (bool b : children) if (!b) return false;
            return true;
        }
        if (ident == "any") {
            for (bool b : children) if (b) return true;
            return false;
        }
        if (ident == "not") {
            if (children.size() != 1) return false;
            return !children[0];
        }
        // Unknown combinator → false (treat as no-match).
        return false;
    }
    if (lex.consume('=')) {
        std::string val = lex.read_string_lit();
        return match_cfg_key_value(ident, val, features);
    }
    // Boolean literal predicates (`cfg(true)` / `cfg(false)` — Rust 1.80
    // RFC 3695). These are literals, not feature flags; a feature can't
    // be named `true`/`false` in Rust, so matching them first is safe.
    if (ident == "true")  return true;
    if (ident == "false") return false;
    // Bare ident.
    return match_cfg_flag(ident, features);
}

void SemaChecker::check_copy_impls_() {
    std::function<bool(TypeRef, int)> mentions_param = [&](TypeRef t, int d) -> bool {
        if (!t || d > 32) return false;
        TypeRef tr(t);
        if (tr.kind() == LogosType::Kind::TypeVar) return true;
        for (auto a : tr.type_args()) if (mentions_param(a, d + 1)) return true;
        for (auto e : tr.tuple_elems()) if (mentions_param(e, d + 1)) return true;
        return mentions_param(tr.pointee(), d + 1) || mentions_param(tr.elem(), d + 1);
    };
    std::set<DefId> seen;
    for (auto& site : copy_impl_sites_) {
        if (!seen.insert(site.def).second) continue;
        std::vector<std::pair<std::string, TypeRef>> members;
        if (auto it = structs_.find(site.def); it != structs_.end()) {
            for (auto& f : it->second.fields) members.emplace_back(std::format("field `{}`", f.name), f.type);
        } else if (auto et = enums_.find(site.def); et != enums_.end()) {
            for (auto& v : et->second.variants)
                for (auto pt : v.payload_types) members.emplace_back(std::format("variant `{}`", v.name), pt);
        }
        for (auto& [what, mt] : members) {
            if (!mt || mentions_param(mt, 0) || !is_move_type(mt)) continue;
            const std::string saved_file = file_, saved_ctx = ctx_;
            const uint32_t saved_line = node_line_;
            file_ = site.file; node_line_ = site.line; node_span_ = 0; ctx_.clear();
            error(std::format("the trait `Copy` cannot be implemented for `{}`: {} of type `{}` "
                              "does not implement `Copy` (E0204)", site.name, what, type_display(mt)));
            file_ = saved_file; node_line_ = saved_line; ctx_ = saved_ctx;
            break;
        }
    }
    copy_impl_sites_.clear();
}

// ── Lang items (ADR 0030 L0) ────────────────────────────────────────────────
// The vocabulary: every name the compiler asks lang_item() for. rustc's name
// where rustc has the item as a lang item; otherwise the item's own name in
// snake case.
bool SemaChecker::known_lang_item(std::string_view lang) noexcept {
    static constexpr std::string_view kNames[] = {
        // traits
        "copy", "clone", "drop", "hash", "deref", "deref_mut", "dispatch_from_dyn", "receiver", "coerce_unsized", "unsize",
        "index", "index_mut",
        "fn", "fn_mut", "fn_once", "sized", "send", "sync", "unpin", "fst",
        "stable_layout", "self_describing", "iterator", "into_iterator", "default", "error",
        "eq", "partial_eq", "partial_ord", "ord", "try", "from_residual",
        "add", "sub", "mul", "div", "rem", "neg", "not", "bitand", "bitor", "bitxor", "shl", "shr",
        // types
        "owned_box", "pin", "rc", "arc", "unsafe_cell", "phantom_pinned", "phantom_data", "atomic_ordering",
        "Option", "Result", "control_flow",
        // the names the HIR's built-in macro expansions spell (hygiene: a user
        // homonym in scope does not capture them)
        "String", "Formatter", "ok", "fmt_display", "fmt_debug", "fmt_lower_hex",
        "fmt_upper_hex", "fmt_octal", "fmt_binary", "fmt_lower_exp", "fmt_upper_exp",
        "__fmt_print", "__fmt_println", "__fmt_eprint", "__fmt_eprintln", "__fmt_panic",
        // the functions sema's own lowerings call (a string compare, a C string
        // literal, a template literal)
        "str_from_raw", "str_eq", "str_cmp", "cstr_from_lit", "dealloc",
        "template_of_at", "writ_build_from_template",
        // `ptr::write`: sema lowers a call to it as a store that never drops
        "ptr_write",
        // ADR 0064 D3/D7: an interface's object reference and call channels
        "idl_ref", "idl_in", "idl_out",
        // what `asm!` expands to (codegen emits the inline assembly)
        "inline_asm",
    };
    for (auto n : kNames) if (n == lang) return true;
    return false;
}

void SemaChecker::register_lang_item_(writ::TinyMapView ann, AttrTarget target, std::string_view name) {
    node_line_ = get_line(ann);
    node_span_ = 0;
    auto vmap = ann.has_key(la::VALUE) ? map_of(ann.get(la::VALUE.code)) : writ::TinyMapView{};
    std::string_view lang = code_of(vmap) == la::LIT_STR ? str_of(vmap.get(la::VALUE.code)) : std::string_view{};
    if (lang.size() >= 2 && lang.front() == '"' && lang.back() == '"') lang = lang.substr(1, lang.size() - 2);
    if (lang.empty()) {
        error(std::format("`#[lang]` on {} '{}' needs a name: `#[lang = \"…\"]`", attr_target_name(target), name));
        return;
    }
    if (!known_lang_item(lang)) {
        error(std::format("definition of an unknown lang item: `{}` (E0522)", lang));
        return;
    }
    auto [it, fresh] = lang_items_.try_emplace(std::string(lang), LangItem{cur_package_, std::string(name), target});
    if (!fresh && (it->second.package != cur_package_ || it->second.name != name))
        error(std::format("found duplicate lang item `{}`: already {}::{} (E0152)",
                          lang, it->second.package, it->second.name));
}

bool SemaChecker::evaluate_cfg_node(writ::TinyMapView /*pred_node*/) {
    // Currently unused — cfg!() ARGS go through evaluate_cfg_predicate
    // which parses RAW_TEXT directly. Keeping the prototype for the
    // forthcoming #[cfg(...)] attribute path which has parsed-AST args.
    return false;
}

bool SemaChecker::evaluate_cfg_predicate(writ::TinyMapView node) {
    if (!node.has_key(la::RAW_TEXT)) return false;
    std::string raw(str_of(node.get(la::RAW_TEXT.code)));
    CfgLexer lex{raw};
    return parse_and_eval_cfg(lex, cfg_features_);
}

bool SemaChecker::match_cfg_predicate_kv(std::string_view key, std::string_view val) {
    return match_cfg_key_value(key, val, cfg_features_);
}
bool SemaChecker::match_cfg_predicate_flag(std::string_view name) {
    return match_cfg_flag(name, cfg_features_);
}

// §6.8 / T0-6: the single conditional-compilation gate for a per-item
// annotation list. Runs cfg_attr activation FIRST (a true predicate
// splices its wrapped attrs into `pending_annots`, a false one drops the
// entry), then evaluates every plain `cfg(...)`; returns true when the
// item must be dropped. Shared by the COLLECTION walk and the LOWERING
// walk (sema_collect phase loop + lower_module_items) — pre-fix only
// collection gated, so a cfg-false fn was dropped from funcs_ but still
// LOWERED, and the cfg(unix)/cfg(windows) same-name platform idiom died
// with "duplicate function body" at mlir-gen.
bool SemaChecker::cfg_attrs_drop_item(std::vector<writ::TinyMapView>& pending_annots) {
    // cfg_attr activation. Self-referential activation is bounded because
    // the appended wrapped attrs are visited only by the subsequent cfg
    // loop, not re-fed into cfg_attr.
    std::vector<writ::TinyMapView> appended;
    auto it = pending_annots.begin();
    while (it != pending_annots.end()) {
        if (str_of(it->get(la::NAME.code)) != "cfg_attr") { ++it; continue; }
        bool active = false;
        std::vector<writ::TinyMapView> wrapped;
        if (it->has_key(la::ARGS)) {
            auto args_av = it->get(la::ARGS.code);
            if (!args_av.is_null()) {
                auto args_list = map_of(args_av);
                if (args_list.has_key(la::ITEMS)) {
                    auto items_arr = arr_of(args_list.get(la::ITEMS.code));
                    if (items_arr.size() >= 1) {
                        auto pred = map_of(items_arr.get(0));
                        active = evaluate_cfg_arg(pred);
                        for (uint64_t k = 1; k < items_arr.size(); ++k)
                            wrapped.push_back(map_of(items_arr.get(k)));
                    }
                }
            }
        }
        if (active) {
            for (auto& w : wrapped) appended.push_back(w);
        }
        it = pending_annots.erase(it);
    }
    for (auto& w : appended) pending_annots.push_back(w);

    for (auto& ann : pending_annots) {
        if (str_of(ann.get(la::NAME.code)) != "cfg") continue;
        if (!evaluate_cfg_annotation(ann)) return true;
    }
    return false;
}

std::vector<writ::TinyMapView> SemaChecker::cfg_live_entries_(writ::ArrayView items) {
    std::vector<writ::TinyMapView> out, pending;
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto av = items.get(i);
        if (av.is_null() || !av.is_pointer()) { out.push_back(writ::TinyMapView{}); continue; }
        auto n = map_of(av);
        const int32_t c = code_of(n);
        if (c == la::ANNOTATION) { pending.push_back(n); continue; }
        if (c == la::INNER_ANNOTATION) continue;
        const bool drop = !pending.empty() && cfg_attrs_drop_item(pending);
        pending.clear();
        if (!drop) out.push_back(n);
    }
    return out;
}

bool SemaChecker::evaluate_cfg_annotation(writ::TinyMapView ann) {
    // §6.8: cfg combinators in attribute position via ANNOT_CALL.
    // `#[cfg(all(unix, target_arch = "x86_64"))]` parses with the
    // first arg as ANNOT_CALL{NAME:"all", ARGS:[bare-NAME unix,
    // ANNOT_KV target_arch="x86_64"]}; evaluate_cfg_arg recurses
    // into each entry. Top-level: multi-arg list is implicit AND
    // (matches Rust). Single-arg form (most common case:
    // `#[cfg(target_os = "linux")]`) is just a 1-entry list.
    if (!ann.has_key(la::ARGS)) return true;  // `#[cfg]` with no args — match
    auto args_av = ann.get(la::ARGS.code);
    if (args_av.is_null()) return true;
    auto args_list = map_of(args_av);
    if (!args_list.has_key(la::ITEMS)) return true;
    auto items = arr_of(args_list.get(la::ITEMS.code));
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto arg = map_of(items.get(i));
        if (!evaluate_cfg_arg(arg)) return false;
    }
    return true;
}

// §6.8: shared evaluator for one annot_args entry — handles
// `ANNOT_KV` (key=lit), `ANNOT_CALL` (combinator), and the legacy
// bare-NAME flag form. Recurses through nested combinators.
bool SemaChecker::evaluate_cfg_arg(writ::TinyMapView arg) {
    int32_t code = code_of(arg);
    if (code == la::ANNOT_CALL && arg.has_key(la::NAME)) {
        std::string head(str_of(arg.get(la::NAME.code)));
        std::vector<bool> child_results;   // `any()` / `all()`: none
        if (auto inner_list = arg.has_key(la::ARGS) ? map_of(arg.get(la::ARGS.code)) : writ::TinyMapView{};
            !inner_list.is_null() && inner_list.has_key(la::ITEMS)) {
            auto items = arr_of(inner_list.get(la::ITEMS.code));
            child_results.reserve(items.size());
            for (uint64_t i = 0; i < items.size(); ++i) {
                auto sub = map_of(items.get(i));
                child_results.push_back(evaluate_cfg_arg(sub));
            }
        }
        if (head == "all") {
            for (bool b : child_results) if (!b) return false;
            return true;
        }
        if (head == "any") {
            for (bool b : child_results) if (b) return true;
            return false;
        }
        if (head == "not") {
            if (child_results.size() != 1) {
                error("cfg `not` takes exactly one predicate");
                return false;
            }
            return !child_results[0];
        }
        error(std::format("unknown cfg combinator `{}` (expected all/any/not)", head));
        return false;
    }
    if (code == la::ANNOT_KV && arg.has_key(la::NAME) && arg.has_key(la::VALUE)) {
        std::string key(str_of(arg.get(la::NAME.code)));
        auto val_node = map_of(arg.get(la::VALUE.code));
        std::string val;
        if (code_of(val_node) == la::LIT_STR && val_node.has_key(la::VALUE)) {
            val = std::string(str_of(val_node.get(la::VALUE.code)));
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"')
                val = val.substr(1, val.size() - 2);
        }
        return match_cfg_key_value(key, val, cfg_features_);
    }
    // Boolean literal predicates (`cfg(true)` / `cfg(false)` — Rust 1.80
    // RFC 3695). The grammar parses them as ANNOT_POS wrapping a LIT_BOOL
    // (annot_lit's KW_TRUE/KW_FALSE alternatives); recurse through the
    // positional wrapper and read the bool.
    if (code == la::ANNOT_POS && arg.has_key(la::VALUE))
        return evaluate_cfg_arg(map_of(arg.get(la::VALUE.code)));
    if (code == la::LIT_BOOL && arg.has_key(la::VALUE)) {
        AnyVal bv = arg.get(la::VALUE.code);
        return !bv.is_null() && bv.is_value() && bv.as_value<uint8_t>() != 0;
    }
    if (arg.has_key(la::NAME)) {
        std::string name(str_of(arg.get(la::NAME.code)));
        if (name == "true")  return true;
        if (name == "false") return false;
        return match_cfg_flag(name, cfg_features_);
    }
    return false;
}

namespace lay = logos::compiler::layout;

lay::Meta SemaChecker::pointee_meta_(TypeRef t) {
    return lay::pointee_meta(t, [this](TypeRef s) { return struct_tail_(s); });
}

// ADR 0055 D1: a pointer (`&`, `&mut`, `*const`, `*mut`) to a custom DST — a struct instance whose tail
// is or reaches `[T]` / `str` / `dyn`. A raw pointer to a #[self_describing] one is a plain thin pointer
// (its tail's length is in band, ref-repr §6); a reference to one is a DST pointer that is thin.
bool SemaChecker::dst_ptr_(TypeRef t) {
    using K = LogosType::Kind;
    if (!t) return false;
    const K k = t.kind();
    if (k != K::Ref && k != K::MutRef && k != K::Ptr) return false;
    TypeRef p = t.pointee();
    if (slice_pointee_of(t) || dyn_pointee_of(t)) return true;   // R5b: `&[T]`, `*const str`; R5c: `*const dyn Tr`
    if (!p || (p.kind() != K::Struct && p.kind() != K::ZonedStruct)) return false;
    if (pointee_meta_(p) == lay::Meta::Thin) return false;
    return k != K::Ptr || !dst_self_describing_(p);
}
bool SemaChecker::dst_self_describing_(TypeRef s) {
    SemaStructInfo* r = find_struct_repr_(std::string(s.pkg_name()), std::string(s.struct_name()));
    return r && r->self_describing;
}
// The metadata a DST pointer carries in its second word (Thin: one word, the #[self_describing] reference).
lay::Meta SemaChecker::dst_ptr_meta_(TypeRef t) {
    if (!dst_ptr_(t) || dst_self_describing_(t.pointee())) return lay::Meta::Thin;
    return pointee_meta_(t.pointee());
}
// A custom DST as a pointee: its package named (one spelling, one type).
TypeRef SemaChecker::dst_pointee_(TypeRef inner) {
    using K = LogosType::Kind;
    if (!inner || (inner.kind() != K::Struct && inner.kind() != K::ZonedStruct) || !inner.pkg_name().empty() ||
        pointee_meta_(inner) == lay::Meta::Thin)
        return inner;
    std::string sn(inner.struct_name()), spkg;
    if (auto [p, ssi] = find_struct_by_name(sn); ssi) spkg = p;
    else if (auto [pd, dsi] = find_datatype_by_name(sn); dsi) spkg = pd;
    if (spkg.empty()) return inner;
    LogosTypeBuilder b = inner.to_builder();
    b.pkg_name = spkg;
    return pool_->alloc(std::move(b));
}

TypeRef SemaChecker::struct_tail_(TypeRef t) {
    if (!t || t.struct_name().empty()) return {};
    std::string sn(t.struct_name());
    // Re-entrancy guard. The substitution below runs subst_type_sema, whose Ptr/Ref handlers
    // canonicalise `*mut/&DstStruct` → DstRef by asking pointee_meta_ of the pointee. A
    // self-referential struct (`S<T>{val:*mut S<S<T>>}`) would recurse forever. But a field behind a
    // pointer is ALWAYS sized — re-entering for a struct already on the stack means its tail reaches
    // itself only through a pointer, so it is answered as none (Thin).
    thread_local std::unordered_set<std::string> in_progress;
    if (!in_progress.insert(sn).second) return {};
    struct PopGuard { std::unordered_set<std::string>& s; std::string n;
        ~PopGuard() { s.erase(n); } } pop{in_progress, sn};
    // ⚠ PKG-QUALIFIED, and that is the whole content of this line.
    //
    // `lookup_qualified_<false>` is pub-check-free but resolves a BARE name
    // against the packages in scope AT THE CALL, and this is called from
    // whatever package is being checked. `RcInner` is private to `logos.lang.rc`
    // and in scope nowhere else, so the probe answered "no such struct" — i.e.
    // NOT a DST — for `RcInner<dyn Tr>`, and `*mut RcInner<dyn Tr>` stayed a
    // THIN `Ptr` instead of canonicalising to a fat `DstRef`.
    //
    // MEASURED 2026-08-01, with `use logos.lang.writ.container;` in the program:
    //   logos.lang.rc.Rc$G1$udyn_Resident: sema_abi_layout 8, llvm::DataLayout 16
    //   logos.lang.writ.container.HeldAny: sema_abi_layout 16, llvm::DataLayout 24
    // and the same probe answered correctly 99 times out of 101 in the SAME
    // compile — the two that failed were the two asked from a foreign package.
    // This is the identical defect `find_struct_repr_` exists for, one function
    // over: a bare-name lookup asked a question about a type it cannot see and
    // returned an answer rather than a decline.
    // ⚠ THE QUALIFIED KEY IS TRIED FIRST AND THE BARE SLOT LAST — the ORDER is
    // the fix, not the qualification. `find_struct_repr_` falls straight from
    // the qualified key to the BARE registry slot, and that skips the
    // scope-aware resolution the old call did: a program declaring its own
    // `struct S` got whichever `S` registered first, and its Drop/move analysis
    // changed. MEASURED: two imported pass tests went red on exactly that.
    SemaStructInfo* ssi = nullptr;
    if (!t.pkg_name().empty()) {
        auto it = structs_.find(type_id(t.pkg_name(), sn));
        if (it != structs_.end()) ssi = &it->second;
        if (!ssi) {
            auto dit = datatypes_.find(type_id(t.pkg_name(), sn));
            if (dit != datatypes_.end()) ssi = &dit->second;
        }
    }
    if (!ssi) { auto [spkg, s2] = lookup_qualified_<false>(structs_, sn); ssi = s2; }
    if (!ssi) { auto [dpkg, d2] = lookup_qualified_<false>(datatypes_, sn); ssi = d2; }
    if (!ssi || ssi->fields.empty()) return {};
    TypeRef last = ssi->fields.back().type;
    auto args = t.type_args();
    if (args.empty() || ssi->type_params.empty()) return last;
    SemaSubst tmp;
    for (size_t i = 0; i < ssi->type_params.size() && i < args.size(); ++i)
        tmp[ssi->type_params[i].name] = args[i];
    return subst_type_sema(last, tmp);
}

bool SemaChecker::ptr_rel_compatible(TypeRef a, TypeRef b) {
    auto one = [&](TypeRef rp, TypeRef pt) -> bool {
        if (!rp || !pt) return false;
        auto pk = TypeRef(pt).kind();
        if ((pk != LogosType::Kind::Ptr && pk != LogosType::Kind::Ref &&
             pk != LogosType::Kind::MutRef) || !TypeRef(pt).pointee())
            return false;
        TypeRef pointee = TypeRef(pt).pointee();
        // (a) Concrete #[rel_ptr] struct `RP<U>` ↔ `*U` (post-mono / non-generic).
        if (TypeRef(rp).kind() == LogosType::Kind::Struct) {
            auto [pkg, ssi] = struct_of(TypeRef(rp));
            if (!ssi || !ssi->rel_ptr) return false;
            auto ta = TypeRef(rp).type_args();
            // Type-erased rel_ptr (NO type arg) — an `any_object_ptr` into a
            // type-tagged object — coerces to a thin `u8` pointer (`*const u8` /
            // `*mut u8`), the raw form the Writ tag dispatcher reads (it
            // recovers the real type from the object's vlen tag). We never
            // silently type it to `*T`; the user casts `*u8 as *T` explicitly.
            if (ta.empty()) return TypeRef(pointee).kind() == LogosType::Kind::U8;
            return types_equal(pointee, ta[0]);
        }
        // (b) Abstract GAT projection `Z::Ptr<U>` (assoc base = a generic
        // type-param) ↔ `*U`: the zone's pointer form. Accept generically; mono
        // resolves `Z::Ptr` to `*U` (Heap) or a #[rel_ptr] struct (Writ) and the
        // field read/write does materialize/lower. Gated on the GAT arg matching
        // the pointee so this is the zone-pointer shape, not an arbitrary assoc.
        if (TypeRef(rp).kind() == LogosType::Kind::AssocType) {
            TypeRef base = TypeRef(rp).assoc_base();
            if (base && TypeRef(base).kind() == LogosType::Kind::TypeVar) {
                auto ga = TypeRef(rp).gat_args();   // `Z::Ptr<U>` GAT args, not type_args
                return !ga.empty() && types_equal(pointee, ga[0]);
            }
        }
        return false;
    };
    return one(a, b) || one(b, a);
}

TypeRef SemaChecker::self_describing_dst_ref(TypeRef pointee, bool is_mut) {
    if (!pointee) return nullptr;
    TypeRef p{pointee};
    if (p.kind() != LogosType::Kind::Struct &&
        p.kind() != LogosType::Kind::ZonedStruct)
        return nullptr;
    if (pointee_meta_(struct_tail_(pointee)) == lay::Meta::Thin) return nullptr;
    std::string sn(p.struct_name());
    std::string spkg(p.pkg_name());
    if (spkg.empty()) {
        auto [pk, ssi] = find_struct_by_name(sn);
        if (ssi) spkg = pk;
    }
    // pub-check-FREE lookup (the DST may be foreign-private) — mirrors the
    // raw-ptr thin-decision sites.
    SemaStructInfo* rssi = find_struct_repr_(spkg, sn);
    if (!rssi || !rssi->self_describing) return nullptr;
    // Contract: materializing a fat `&Foo` from a thin pointer recovers the tail
    // length by calling `dst_len`, so a #[self_describing] DST borrowed this way
    // MUST `impl SelfDescribing`. Without it the length would silently read 0.
    // (A self-describing DST used only through raw `*mut`/byte arithmetic — the
    // Segment pattern — never reaches here, so it is not forced to impl it.)
    if (!implements_lang_("self_describing", p))
        error(std::format(
            "#[self_describing] struct '{0}' is borrowed as a fat reference "
            "(`&{0}`) but does not implement `SelfDescribing` — its "
            "`dst_len` is required to recover the tail length", sn));
    return make_ref(is_mut, dst_pointee_(pointee), std::string{});
}

// `#[zone_mut]` pointee test. Same lookup shape as self_describing_dst_ref one
// attribute over (spec-aware, pub-check-FREE), because the flag is carried by
// the PARTIAL SPEC as often as by the base: `#[zone_mut] struct WMap<WString,V>`
// is fat while the `WMap<K,V>` base and the `WMap<Wu6,V>` / `WMap<K,WAny>` specs
// are deliberately thin ("fixed capacity → no carried zone"). Asking the base
// alone would both miss the real fat type and falsely catch the thin ones.
bool SemaChecker::zone_mut_pointee(TypeRef pointee) {
    if (!pointee) return false;
    TypeRef p{pointee};
    if (p.kind() != LogosType::Kind::Struct &&
        p.kind() != LogosType::Kind::ZonedStruct)
        return false;
    auto ta = p.type_args();
    if (!ta.empty()) {
        std::vector<TypeRef> ta_vec(ta.begin(), ta.end());
        if (auto* spec = find_best_sema_struct_spec(p.struct_name(), ta_vec))
            return spec->zone_mut;
    }
    std::string sn(p.struct_name());
    std::string spkg(p.pkg_name());
    if (spkg.empty()) {
        auto [pk, ssi] = find_struct_by_name(sn);
        if (ssi) spkg = pk;
    }
    SemaStructInfo* si = find_struct_repr_(spkg, sn);
    return si && si->zone_mut;
}

// THE REFUSAL (expr.addr-of.zone-mut-thin-source). A `&mut T` for a
// `#[zone_mut]` T is a FAT {data, zone} value (mlir_gen's RefReprKind::FatZoneMut,
// 16 bytes). Sema is repr-BLIND — `make_ref(true, T)` mints the same MutRef
// whether or not T is zone_mut — so before this check every `&mut` PRODUCER
// (`&mut local`, `&mut o.f`, `&mut a[i]`, `&mut *raw`, an auto-ref'd `*mut T`
// receiver) handed codegen an 8-byte address where a 16-byte pair was
// contracted; the zone half was garbage and the first allocating call through
// it segfaulted. The zone is NOT derivable from a place or a raw pointer —
// nothing about a `*mut T` names its arena — so the honest answer is a
// diagnostic, not a fabricated zone.
//
// `src_ref_t` = the type of the REFERENCE the new one is taken from, when the
// source is itself a reference (`&mut *r`, `(*r).m()`, the implicit call-arg
// reborrow); nullptr for a place. A reborrow of an already-fat `&mut T` carries
// the zone through and stays legal — that arm is what stdlib call args ride on.
bool SemaChecker::reject_thin_zone_mut_ref(TypeRef pointee, TypeRef src_ref_t) {
    if (!zone_mut_pointee(pointee)) return false;
    if (src_ref_t && TypeRef(src_ref_t).kind() == LogosType::Kind::MutRef &&
        zone_mut_pointee(TypeRef(src_ref_t).pointee()))
        return false;   // fat → fat reborrow: the zone rides along
    std::string sn(TypeRef(pointee).struct_name());
    error(std::format(
        "`&mut {0}`: '{0}' is `#[zone_mut]`, so a mutable reference to it is a "
        "FAT {{data, zone}} value — the zone (its Writ allocator) cannot be "
        "recovered from a place or a raw pointer. Build it with "
        "`zone_mut_ref::<{0}>(ptr, zone)` inside `unsafe`, or reborrow an "
        "existing `&mut {0}`", sn));
    return true;
}

// An element sequence: an array, or the `[T]` of a slice reference (`&[T]` / `&mut [T]`); else null.
static TypeRef elem_seq_of_(TypeRef t) {
    if (TypeRef p = slice_ref_pointee_of(t)) t = p;
    return t && (t.kind() == LogosType::Kind::Array || t.kind() == LogosType::Kind::UnsizedSlice) ? t : TypeRef{};
}

// THE SAME REFUSAL, ASKED STRUCTURALLY (expr.addr-of.zone-mut-thin-source).
// `expect_type`'s first arm asked only about the TOP type, so an 8-for-16
// substitution laundered through an AGGREGATE was never asked about at all:
//   let t: (&mut ZS, i64) = (p, 1i64);      // p: *mut ZS
//   let a: [&mut ZS; 1]   = [p];
//   fn mk(p:*mut ZS) -> (&mut ZS,i64) { return (p,1i64); }
// A STRUCT literal was already covered — each field value goes through
// `expect_type` in its own right — but a tuple/array literal has no
// per-element expect_type: `types_compatible` walks the aggregate ELEMENTWISE
// and applies the ptr≡thin-ref equivalence at each element, below the level
// the flat arm could see. MEASURED rc=139 before this: probes q27, q28, q30,
// and q32 (the ORIGINAL `WMap<WString,WAny>` defect, tuple-laundered).
//
// Asking structurally instead of enumerating aggregate FORMS is the point: a
// future aggregate kind is covered by adding its element pairing here, not by
// a new decision site.
bool SemaChecker::reject_thin_zone_mut_nested(TypeRef expected, TypeRef actual,
                                              int depth) {
    if (!expected || !actual || depth > 8) return false;
    using K = LogosType::Kind;
    TypeRef e{expected}, a{actual};
    if (e.kind() == K::MutRef && zone_mut_pointee(e.pointee())) {
        if (a.kind() == K::Ptr || a.kind() == K::Ref)
            return reject_thin_zone_mut_ref(e.pointee(), a);
        return false;   // a fat `&mut` actual carries its zone — legal
    }
    if (e.kind() == K::Tuple && a.kind() == K::Tuple) {
        auto ee = e.tuple_elems();
        auto ae = a.tuple_elems();
        for (size_t i = 0; i < ee.size() && i < ae.size(); ++i)
            if (reject_thin_zone_mut_nested(ee[i], ae[i], depth + 1)) return true;
        return false;
    }
    if (TypeRef es = elem_seq_of_(e), as = elem_seq_of_(a); es && as)
        return reject_thin_zone_mut_nested(es.elem(), as.elem(), depth + 1);
    return false;
}

// ── #95: AN AGGREGATE SLOT IS NOT A COERCION SITE ─────────────────────────
// THE ROOT of the #68 class, one level up from the stamp the previous round
// landed. `types_compatible`'s `Struct → TraitObject` branch (sema.cpp, the
// "Struct → &dyn Trait coercion (impl check deferred to codegen)" arm) is a
// BLANKET ACCEPT, and the Tuple / Array arms above it walk an aggregate
// ELEMENTWISE straight into it. So
//     let t = (&a, 7i64);        // t : (&Sq, i64)   — 16 bytes
//     take(t)                    // take(t: (&dyn Shape, i64)) — 24 bytes
// is ACCEPTED, no coercion is ever attempted (there is no literal at the call
// to stamp), and the callee reads a fat pair out of a thin one. MEASURED
// rc=139 in every context probed: call arg / return / match / generic arg /
// assignment / struct field / array element / enum payload / generic struct
// field (probes /home/logos/sandbox/aggunsize/h_*.logos); the hoisted ARRAY
// form `let r = [&a,&b]; take(r)` is rc=112 — same root, different crash.
//
// THE DEFENSIBLE ANSWER IS REFUSAL, not a wider coercion. Rust does not coerce
// inside an aggregate VALUE at all: `(&a, 7)` is not a `(&dyn Shape, i64)`, and
// the program must be written `(&a as &dyn Shape, 7)`. Rust DOES propagate an
// expectation into an aggregate LITERAL at a coercion site — which is exactly
// what `retype_aggregate_lit_to` does, and which runs (from
// `coerce_arg_to_param`) BEFORE this check. So the two halves are distinguished
// by ORDER, not by a type test: if a literal was present it has already been
// stamped and `actual == expected` by the time we get here; what reaches this
// function is a value that was ALREADY TYPED as the thin aggregate, arriving
// where the fat one is wanted, with no literal anywhere to carry the
// expectation. That value is refused.
//
// Structural, not per-form, for the reason the zone_mut twin above gives: a
// future aggregate kind is covered by adding its element pairing here.
bool SemaChecker::find_uncoerced_aggregate_slot(TypeRef expected, TypeRef actual,
                                                const std::string& path,
                                                bool at_slot,
                                                std::string* out_path,
                                                TypeRef* out_exp, TypeRef* out_got,
                                                int* budget, bool* out_exhausted) const {
    if (!expected || !actual) return false;
    // IDENTICAL TYPES CANNOT HOLD AN UNCOERCED SLOT, and saying so BEFORE the
    // budget is spent is what keeps the exhaustion arm off ordinary code. Types
    // are interned, so this is a pointer compare; the old walk reached the same
    // verdict the expensive way (every slot pair `e == a` fails `thin_src`), and
    // MEASURED without it an alias-doubled `let x12: A12 = (x11, x11)` — a thin
    // value against its OWN type — burned the whole budget and was refused.
    if (expected == actual) return false;
    // THE BUDGET, AND WHY EXHAUSTING IT REFUSES — sema_impl.hpp's declaration
    // carries the measurement. Short version: the predecessor `depth > 8` arm
    // returned FALSE ("no uncoerced slot"), which is the permissive answer to a
    // question whose `true` is the refusal, and depth ≥ 9 compiled-and-SIGSEGVed
    // in every shape probed. Nodes, not depth, because type aliases make the
    // type tree exponential in the source.
    if (budget && --*budget < 0) {
        if (out_exhausted) *out_exhausted = true;
        if (out_path) *out_path = path;
        if (out_exp) *out_exp = expected;
        if (out_got) *out_got = actual;
        return true;
    }
    using K = LogosType::Kind;
    TypeRef e{expected}, a{actual};
    if (at_slot && e.kind() != K::Ptr && dyn_pointee_of(e)) {
        // ⚠ THE OWNING `Box<dyn T>` SLOT IS NOT EXEMPT — the exemption that used
        // to stand here ("no probe in this round measured it. Narrow on
        // purpose.") was measured afterwards and was a CRASH, not a narrowing:
        // hoisted `(Box<Sq>, i64)` / `[Box<Sq>;1]` / a struct FIELD holding one,
        // all rc 139 (/home/logos/sandbox/vfy95/h/h0{1,2,8}*.logos). The source
        // of an owning slot is the Box STRUCT, which `thin_src` below already
        // recognises, so removing the exemption is the whole of the refusal
        // half; the ADMIT half — an owning literal AT a coercion site — is
        // stamped by aggregate_slot_needs_unsize's owning arm, which runs first,
        // so what reaches here still has no literal to carry the expectation.
        // NOTE this arm is reached only with at_slot, i.e. INSIDE an aggregate:
        // a bare `Box<Sq>` returned as `Box<dyn Shape>` is a top-level coercion
        // and is handled (unchanged) by expect_type's own owning-Box arm.
        bool thin_src =
            a.kind() == K::Struct ||
            ((a.kind() == K::Ref || a.kind() == K::MutRef || a.kind() == K::Ptr) &&
             a.pointee() && a.pointee().kind() == K::Struct);
        if (!thin_src) return false;   // already fat, a TypeVar, an error…
        if (out_path) *out_path = path;
        if (out_exp) *out_exp = e;
        if (out_got) *out_got = a;
        return true;
    }
    if (e.kind() == K::Tuple && a.kind() == K::Tuple) {
        auto ee = e.tuple_elems();
        auto ae = a.tuple_elems();
        if (ee.size() != ae.size()) return false;
        for (size_t i = 0; i < ee.size(); ++i)
            if (find_uncoerced_aggregate_slot(ee[i], ae[i],
                                              path + "." + std::to_string(i),
                                              true, out_path, out_exp, out_got,
                                              budget, out_exhausted))
                return true;
        return false;
    }
    if (TypeRef es = elem_seq_of_(e), as = elem_seq_of_(a); es && as)
        return find_uncoerced_aggregate_slot(es.elem(), as.elem(), path + "[]",
                                             true, out_path, out_exp, out_got,
                                             budget, out_exhausted);
    // A GENERIC INSTANCE carries the aggregate in a TYPE ARGUMENT, and that is
    // where the mismatch surfaces: `G<(&dyn Shape,i64)>` vs `G<(&Sq,i64)>`
    // (MEASURED — the FIELD's own expect_type sees `(&Sq,i64) <- (&Sq,i64)`,
    // because the field type is the TypeVar's INFERRED binding, so the whole
    // question only exists one level out). Same struct, same arity only: a
    // different struct name is an ordinary mismatch, judged upstream.
    //
    // ⚠ #95/M3 — AND AN ENUM INSTANCE IS ONE TOO. This arm was written
    // `e.kind() == K::Struct && a.kind() == K::Struct`, so `Option<&Sq>` against
    // `Option<&dyn Shape>` was never entered at all: MEASURED, it COMPILED and
    // returned the WRONG ANSWER (rc 1 where 42 was correct,
    // /home/logos/sandbox/vfy95/h2/g01_option_dyn.logos), and its wrong-trait
    // sibling `Option<&dyn Other>` with `Sq: !Other` compiled too (g01d.logos) —
    // the impl check bypassed on the enum path exactly as it had been on the
    // tuple path before #95. An enum's payload layout is arg-width-specific in
    // the same way a struct field's is, and its type-args are read the same way,
    // so the two kinds are one arm keyed on the instance NAME.
    //
    // ⚠ AND THE TYPE ARG IS ITSELF A SLOT (`at_slot=true`, not the `false` this
    // recursion used to pass). With `false`, a type arg that is DIRECTLY a
    // `&dyn` — `Option<&Sq>` vs `Option<&dyn Shape>`, `G<&Sq>` vs
    // `G<&dyn Shape>` — could not be a hit; only an aggregate NESTED in a type
    // arg (`G<(&Sq,i64)>`) was caught, because the tuple arm below re-entered
    // with at_slot=true. Nothing is lost by widening: a tuple/array type arg
    // still falls through this arm to its own, since the at_slot arm only fires
    // when the EXPECTED side is a TraitObject.
    if (((e.kind() == K::Struct && a.kind() == K::Struct &&
          e.struct_name() == a.struct_name()) ||
         (e.kind() == K::Enum && a.kind() == K::Enum &&
          e.enum_name() == a.enum_name() && e.pkg_name() == a.pkg_name()))) {
        auto ea = e.type_args();
        auto aa = a.type_args();
        if (ea.size() != aa.size()) return false;
        for (size_t i = 0; i < ea.size(); ++i)
            if (find_uncoerced_aggregate_slot(ea[i], aa[i],
                                              path + "<" + std::to_string(i) + ">",
                                              true, out_path, out_exp, out_got,
                                              budget, out_exhausted))
                return true;
    }
    return false;
}

bool SemaChecker::reject_uncoerced_aggregate_unsize(TypeRef expected, TypeRef actual) {
    std::string p;
    TypeRef ex{nullptr}, gt{nullptr};
    int budget = AGG_SLOT_NODE_BUDGET;
    bool exhausted = false;
    if (!find_uncoerced_aggregate_slot(expected, actual, "", false, &p, &ex, &gt,
                                       &budget, &exhausted))
        return false;
    auto [es, gs] = type_str_pair(ex, gt);
    // THE EXHAUSTION ARM. Reached only when the walk ran out of node budget, so
    // it does NOT know whether a thin `&dyn` slot is in there — and answers the
    // safe way. Its own message, because "expected X, got Y" would name the
    // types at the cut-off, which are the ones the walk never judged. Pinned by
    // tests/logos/fail/aggregate_unsize_budget_exhausted.logos (an alias-doubled
    // type: 2^n slots from n lines).
    if (exhausted) {
        error(std::format(
            "aggregate type is too large to check for uncoerced `&dyn` slots "
            "(gave up at `{0}` after {1} type nodes): expected {2}, got {3}. An "
            "aggregate slot is not a coercion site, and this compiler will not "
            "admit a value it could not finish checking — write the `&dyn` "
            "elements as explicit `… as &dyn Trait` casts where the aggregate "
            "is BUILT, or simplify the type",
            p.empty() ? "<root>" : p, AGG_SLOT_NODE_BUDGET, es, gs));
        return true;
    }
    error(std::format(
        "aggregate slot `{0}`: expected {1}, got {2} — an aggregate slot is "
        "NOT a coercion site, so the `&dyn` half of the value would be read "
        "out of a thin pointer. Write the element as `… as {1}` where the "
        "aggregate is BUILT (`(&x as {1}, …)`), or annotate the binding that "
        "builds it with the fat type",
        p, es, gs));   // never empty: the entry call passes at_slot=false, so a
                       // hit has appended at least one `.i` / `[]` / `<i>` step
    return true;
}

// The accumulation rule, the union rule, the enum rule and niche eligibility
// are ONE copy, in layout_law.hpp. Sema had its own partial transcription: an
// accumulator but no `is_union()` branch (a union got the SUM where its layout
// is the MAX), no niche branch, and enum payloads read UNSUBSTITUTED so every
// `Option<T>` came out {16,8}. Sema's number is the byte offset at which a
// custom DST's `[T]` tail begins — measured: `Seg { h: Option<i32>, data: [u8] }`
// put the tail at 16 in a prefix of 8, and every write through it landed past
// the allocation.

uint64_t SemaChecker::sema_abi_byte_size(TypeRef t, logos::compiler::StrSet& seen) {
    return sema_abi_layout(t, seen).size;
}

// Bind an aggregate's type PARAMETERS to the type-args carried by the TypeRef
// being sized. Without this a generic's fields are read as bare TypeVars, which
// fall to the `{8,8}` unknown default — `Wrap<i32>` came out 16, `Option<i32>`
// came out 16, and the number is a byte OFFSET, not just a size.
template <class InfoT>
static logos::compiler::StrMap<TypeRef> layout_subst(const InfoT& info, TypeRef tv) {
    logos::compiler::StrMap<TypeRef> s;
    auto args = TypeRef(tv).type_args();
    for (size_t i = 0; i < info.type_params.size() && i < args.size(); ++i)
        s[info.type_params[i].name] = args[i];
    return s;
}

// The niche description of one enum-variant payload, in sema's terms. The
// DECISION is layout_law.hpp's `classify_niche` — shared with mlir-gen, so a
// `Option<&T>` cannot be 8 bytes to one phase and 16 to the other.
lay::ArmDesc SemaChecker::sema_niche_arm(TypeRef t, logos::compiler::StrSet& seen) {
    using K = LogosType::Kind;
    auto k = TypeRef(t).kind();
    uint64_t pointee_align = 0;
    const lay::Meta dst = dst_ptr_meta_(t);
    if ((k == K::Ref || k == K::MutRef) && TypeRef(t).pointee() && dst == lay::Meta::Thin)
        pointee_align = sema_abi_layout(TypeRef(t).pointee(), seen).align;
    bool nonnull_wrapper = false;
    if (k == K::Struct || k == K::ZonedStruct) {
        // PKG-KEYED and pub-check-FREE, like the struct branch above: a layout
        // engine runs in an ARBITRARY package context, so the caller's imports
        // cannot decide whether the payload is `#[non_null]`. See PROBES.md
        // (layout_verify_optbox_struct_field).
        SemaStructInfo* ssi = find_struct_repr_(TypeRef(t).pkg_name(),
                                                TypeRef(t).struct_name());
        if (!ssi) ssi = find_datatype_repr_(TypeRef(t).pkg_name(),
                                            TypeRef(t).struct_name());
        if (ssi && ssi->non_null)
            nonnull_wrapper = lay::nonnull_wrapper_size(sema_abi_layout(t, seen).size);
    }
    auto a = lay::arm_desc_of_kind(t, pointee_align, nonnull_wrapper, dst);
    return lay::nonnull_word_arm(a, a.kind == lay::ArmKind::Other ? sema_nonnull_word_(t, seen) : -1);
}

int SemaChecker::sema_nonnull_word_(TypeRef t, logos::compiler::StrSet& seen) {
    struct Engine {
        SemaChecker& s; logos::compiler::StrSet& seen;
        lay::L layout(TypeRef x) { return s.sema_abi_layout(x, seen); }
        SemaStructInfo* info(TypeRef x) {
            SemaStructInfo* ssi = s.find_struct_repr_(x.pkg_name(), x.struct_name());
            return ssi ? ssi : s.find_datatype_repr_(x.pkg_name(), x.struct_name());
        }
        bool members(TypeRef x, std::vector<TypeRef>& out, lay::Shape& shape) {
            if (is_opaque_(x)) {   // laid out as its hidden type
                TypeRef h = s.reveal_opaque_(x);
                if (!h) return false;
                out.push_back(h); shape = lay::Shape::Transparent; return true;
            }
            SemaStructInfo* ssi = info(x);
            if (!ssi) return false;
            SemaSubst sub = layout_subst(*ssi, x);
            for (auto& f : ssi->fields) out.push_back(sub.empty() ? TypeRef(f.type) : s.subst_type_sema(f.type, sub));
            shape = lay::agg_shape(ssi->repr_transparent, ssi->is_union, ssi->fields.size());
            return true;
        }
        bool non_null(TypeRef x) { auto* ssi = is_opaque_(x) ? nullptr : info(x); return ssi && ssi->non_null; }
        lay::Meta dst_meta(TypeRef x) { return s.dst_ptr_meta_(x); }
    } e{*this, seen};
    return lay::nonnull_word(t, e);
}

// ONE spelling of an enum's identity for the cross-engine ledger — and the ONE
// composer that mints it is `Mono::enum_instance_name`, the same one
// `record_needed_enum` uses and the same one mlir-gen registers `enum_types_`
// under (mlir_gen.cpp, `enum_types_[ed.name()]`). `mono_abi_layout` already
// calls it, for the reason its own comment states.
//
// ⚠ THIS USED TO CALL `concrete_struct_name_raw` — the STRUCT composer. It is a
// different spelling of the same instance (`Option$G1$Location` against
// `Option__Location`), so EVERY GENERIC ENUM sema sized reached the verifier as
// an `unmatched` key: an answer no authority checked, because the key it was
// filed under named nothing the other two engines had heard of. The two engines
// that agreed were mono and mlir-gen; sema was the outlier. Non-generic enums
// matched, which is exactly why the gap was invisible — the cells that were
// non-zero were the ones with no type arguments.
static std::string sema_enum_key(TypeRef tv) {
    std::vector<TypeRef> args;
    for (auto a : TypeRef(tv).type_args()) args.push_back(a);
    return Mono::enum_instance_name(TypeRef(tv).enum_name(), args, TypeRef(tv).pkg_name());
}

SemaChecker::AbiLayout SemaChecker::sema_abi_layout(TypeRef t,
                                                    logos::compiler::StrSet& seen) {
    using K = LogosType::Kind;
    if (!t) return {8, 8};
    TypeRef tv{t};
    // `&mut` to a #[zone_mut] struct is the {data, zone} pair (mlir-gen's
    // RefReprKind::FatZoneMut) — every engine must size it so.
    if (tv.kind() == K::MutRef && tv.pointee() && zone_mut_pointee(tv.pointee()))
        return {16, 8};
    // ADR 0055 D1: a pointer to a custom DST carries its tail's metadata (a #[self_describing] reference: none).
    if (dst_ptr_meta_(tv) != lay::Meta::Thin) return {16, 8};
    // Leaf kinds: the ONE table, at the enum (LogosType::scalar_layout).
    if (auto sl = LogosType::scalar_layout(tv.kind()); sl.align != 0)
        return {sl.size, sl.align};
    // An opaque type (a struct field `d: D`, ADR 0058 D3) is laid out as its hidden type, as mono reveals it.
    // Before its defining body is lowered (the metaprog pass) there is no answer: the aggregates around it
    // record none either (`abi_unrevealed_`), and the final pass, which has the hidden type, answers.
    if (is_opaque_(tv)) {
        TypeRef h = reveal_opaque_(tv);
        if (!h || !seen.insert(std::string(tv.struct_name())).second) { ++abi_unrevealed_; return {8, 8}; }
        auto r = sema_abi_layout(h, seen);
        seen.erase(std::string(tv.struct_name()));
        return r;
    }
    switch (tv.kind()) {
    // Unsized `[T]` tail: no bytes of its own, aligned as its element.
    case K::UnsizedSlice:
        return { 0, tv.elem() ? sema_abi_layout(tv.elem(), seen).align : 1 };
    case K::Array: {
        if (!tv.elem()) return {0, 1};
        auto e = sema_abi_layout(tv.elem(), seen);
        return { tv.arr_size() * e.size, e.align };
    }
    case K::Tuple: {
        lay::Agg agg;
        for (auto e : tv.tuple_elems()) agg.push(sema_abi_layout(e, seen));
        return agg.finish();
    }
    case K::Closure: {   // ADR 0053 D1: the struct of its captures
        lay::Agg agg;
        for (auto e : tv.closure_captures()) agg.push(sema_abi_layout(e, seen));
        return agg.finish();
    }
    case K::Struct:
    case K::ZonedStruct: {
        // The cycle guard is keyed by the CONCRETE name: a bare struct name
        // makes `Wrap<i32>` and `Wrap<i64>` one entry, so sizing a field of the
        // second while the first is on the stack answers `{8,8}`.
        std::string cn = concrete_struct_name(tv);
        if (!seen.insert(cn).second) return {8, 8};
        struct Pop { logos::compiler::StrSet& s; const std::string& k;
                     ~Pop() { s.erase(k); } } pop{seen, cn};
        // The ledger key is the EMITTED struct's name, which the verifier joins
        // on: a non-generic struct is emitted under its declared name, an
        // instance under the encoder (ADR 0030 S9b — the fold is in the
        // instance's name, not in a plain struct's).
        const std::string lk = tv.type_args().empty() ? std::string(tv.struct_name()) : cn;
        // PKG-QUALIFIED and pub-check-FREE: visibility is irrelevant to a
        // layout question, and the pub-checking bare-name lookup answered
        // "unknown" — i.e. the `{8,8}` default — for every foreign package's
        // private type, while aliasing two same-named types onto whichever
        // registered first.
        SemaStructInfo* ssi = find_struct_repr_(tv.pkg_name(), tv.struct_name());
        if (!ssi) ssi = find_datatype_repr_(tv.pkg_name(), tv.struct_name());
        // A DECLINE, NOT A DEFAULT — `{8,8}` here is a guess that reads as an
        // answer and enters no ledger, so nothing downstream can tell it from a
        // computed layout. Recorded so the verifier's census can count it.
        if (!ssi) {
            lay::record_declined("sema_abi_layout", lay::type_key(tv.pkg_name(), lk),
                                 "no struct repr registered for this type");
            return {8, 8};
        }
        SemaSubst sub = layout_subst(*ssi, tv);
        auto fl = [&](TypeRef ft) {
            return sema_abi_layout(sub.empty() ? ft : subst_type_sema(ft, sub), seen);
        };
        // THE LAW DECIDES WHICH SHAPE THIS IS. Sema hands over the three facts
        // (`#[repr(transparent)]`, `union`, how many members) and the member
        // layouts; the transparent/union/product branch is not written here any
        // more, so it cannot be missing here.
        std::vector<lay::L> ml;
        ml.reserve(ssi->fields.size());
        const size_t unrevealed = abi_unrevealed_;
        for (auto& f : ssi->fields) ml.push_back(fl(f.type));
        auto ans = lay::aggregate_layout(
            lay::agg_shape(ssi->repr_transparent, ssi->is_union, ssi->fields.size()), ml);
        if (abi_unrevealed_ == unrevealed) lay::record("sema_abi_layout", lay::type_key(tv.pkg_name(), lk), ans);
        return { ans.layout.size, ans.layout.align };
    }
    case K::Enum: {
        SemaEnumInfo* esi = find_enum_repr_(tv.pkg_name(), tv.enum_name());
        if (!esi) {
            // THE SAME KEY AS THE RECORD PATH BELOW. Keying a decline on the
            // BARE enum name dropped the type arguments, so a declined
            // `Option<i32>` and a declined `Option<i64>` filed under one key
            // that names neither — and the verifier counts declines by key.
            lay::record_declined("sema_abi_layout",
                                 lay::type_key(tv.pkg_name(), sema_enum_key(tv)),
                                 "no enum repr registered for this type");
            return {8, 8};
        }
        SemaSubst sub = layout_subst(*esi, tv);
        // Payload types SUBSTITUTED: the whole point. `Option<i32>`'s Some arm
        // is `T` in the declaration; unsubstituted it is a TypeVar and falls to
        // `{8,8}`, which is how every `Option<_>` was 16 bytes.
        std::vector<lay::VariantDesc> vds;
        vds.reserve(esi->variants.size());
        std::optional<lay::L> backing = esi->backing_type
            ? lay::backing_layout(TypeRef(esi->backing_type).kind())
            : std::nullopt;
        lay::EnumPayload pl(backing);
        const size_t unrevealed = abi_unrevealed_;
        for (auto& v : esi->variants) {
            pl.begin_variant();
            lay::VariantDesc vd;
            vd.disc = v.value;
            TypeRef sole{nullptr};
            std::vector<lay::L> fls; std::vector<int> fws;
            for (auto& pt0 : v.payload_types) {
                if (TypeRef(pt0).kind() == K::Void) continue;   // `()` — no field
                TypeRef pt = sub.empty() ? TypeRef(pt0) : subst_type_sema(pt0, sub);
                fls.push_back(sema_abi_layout(pt, seen));
                pl.push(fls.back());
                ++vd.n_payload;
                sole = pt;
            }
            if (vd.n_payload == 1) vd.arm = sema_niche_arm(sole, seen);
            else if (vd.n_payload > 1) {
                for (auto& pt0 : v.payload_types)
                    if (TypeRef(pt0).kind() != K::Void)
                        fws.push_back(sema_nonnull_word_(sub.empty() ? TypeRef(pt0) : subst_type_sema(pt0, sub), seen));
                vd.arm = lay::nonnull_word_arm({}, lay::payload_nonnull_word(fls, fws));
            }
            vds.push_back(vd);
            pl.end_variant();
        }
        // ONE call, five facts. The C-like / niche / tagged branch is the law's,
        // not sema's — the same call mono and mlir-gen make, so "sema has the
        // backing-type branch and mono does not" is no longer a sentence that
        // can be true.
        auto ans = lay::enum_layout(
            lay::any_payload(vds),
            lay::classify_niche(esi->zoned2, vds).packed,
            pl.payload(), pl.prefixed(), backing);
        if (abi_unrevealed_ == unrevealed) lay::record("sema_abi_layout",
                    lay::type_key(tv.pkg_name(), sema_enum_key(tv)), ans);
        return { ans.layout.size, ans.layout.align };
    }
    default: {
        // #61: NAME THE SUBJECT. `<kind 32>` alone identified nothing — three
        // engines printed the same anonymous row and the type behind it could
        // not be found without a rebuild. An AssocType knows its base and its
        // member; say them, exactly as mono_abi_layout's arm already does.
        std::string key = lay::kind_key(tv.kind());
        if (tv.kind() == LogosType::Kind::AssocType) {
            std::string owner = tv.assoc_base() ? type_str(tv.assoc_base())
                                                : std::string("?");
            std::string member(tv.assoc_type_name());
            key += " (" + owner + "::" + (member.empty() ? std::string("?") : member)
                 + " via " + std::string(tv.trait_name()) + ")";
        }
        lay::record_declined("sema_abi_layout", std::move(key),
                             "kind has no layout rule in sema_abi_layout");
        return {8, 8};
    }
    }
}

// A2: a value a metacall freezes may hold a raw pointer when no allocation stands
// behind it — `Vec::new()`'s is `align_of::<T>()`, as rustc's const keeps a
// dangling `NonNull`. The byte offsets of the thin raw-pointer words of `t` at
// `base`, for frozen_value_ to read; false where a word's place or meaning
// depends on the value (an enum or union with a pointer in it) or the word is
// one no value can freeze (a reference, fn pointer, trait object, fat pointer).
//
// An enum's pointer words depend on its value: with `bytes` (the frozen value) the
// active variant is read from them by the layout law's shape (tagged: the disc
// word; primitive repr: the tag; niche: the null word or the low bit) and its
// payload's words are the enum's; without `bytes` (the admission, before the value
// exists) an enum is freezable when every variant's payload is.
//
// Relocation: a shared reference, `&[T]` / `&str` and fn pointer freeze too — the host
// (logos_metacall_bytes_reloc) appends each pointee's bytes and each fn's symbol to the
// value's and rewrites the word to the copy's offset; frozen_image_ rebuilds them. The
// admission writes `plan`, the walk the host runs over the live value (offsets from the
// frame being walked):
//   r OFF SIZE { … }      a reference at OFF to SIZE bytes; the block walks the pointee
//   s OFF STRIDE { … }    a `&[T]` at OFF (its length at OFF+8); the block walks each element
//   R OFF K / S OFF K     a reference / `&[T]` at OFF to what the K-th open `r` / `s` block (outermost
//                         0) walks: its size / stride and its block (a recursive type)
//   f OFF                 a fn pointer at OFF
//   d OFF N { U V { … } … }  a `&dyn Tr` at OFF: its pointee (the vtable's size), its type document's
//                         uid and the symbols of its vtable's first N method slots; the block whose
//                         uid U V the vtable's type document has walks the pointee
//   t OFF W V { … }       the block when the W-byte integer at OFF is V (a tag)
//   n|z OFF { … }         the block when the word at OFF is non-zero | zero (a null niche)
//   l|h OFF { … }         the block when bit 0 of the word at OFF is clear | set (a low-bit niche)
// Refused: `&mut` (rustc: no mutable reference in a const's value), a reference to
// interior-mutable data (the copy is read-only), a pointee aligned above 8 (the copy is
// word-aligned), `&mut dyn` / `Box<dyn>`, a union.
bool SemaChecker::frozen_ptr_words_(TypeRef t, uint64_t base, std::vector<FrozenWord>& out, int depth,
                                    std::string_view bytes, std::string* plan) {
    using K = LogosType::Kind;
    if (!t || depth > 32) return false;
    if (frozen_layout_ok_(t)) return true;   // nothing in it points anywhere
    TypeRef tv{t};
    logos::compiler::StrSet seen;
    switch (tv.kind()) {
    case K::Enum: {
        SemaEnumInfo* esi = find_enum_repr_(tv.pkg_name(), tv.enum_name());
        if (!esi || !type_is_concrete(tv)) return false;
        SemaSubst sub = layout_subst(*esi, tv);
        // The variants as the layout law reads them (sema_abi_layout's walk).
        std::vector<lay::VariantDesc> vds;
        std::vector<std::vector<TypeRef>> vfields;
        std::optional<lay::L> backing = esi->backing_type
            ? lay::backing_layout(TypeRef(esi->backing_type).kind()) : std::nullopt;
        lay::EnumPayload pl(backing);
        for (auto& v : esi->variants) {
            pl.begin_variant();
            lay::VariantDesc vd;
            vd.disc = v.value;
            vfields.emplace_back();
            std::vector<lay::L> fls; std::vector<int> fws;
            for (auto& pt0 : v.payload_types) {
                if (TypeRef(pt0).kind() == K::Void) continue;
                TypeRef pt = sub.empty() ? TypeRef(pt0) : subst_type_sema(pt0, sub);
                vfields.back().push_back(pt);
                fls.push_back(sema_abi_layout(pt, seen));
                pl.push(fls.back());
                ++vd.n_payload;
            }
            if (vd.n_payload == 1) vd.arm = sema_niche_arm(vfields.back().front(), seen);
            else if (vd.n_payload > 1) {
                for (auto pt : vfields.back()) fws.push_back(sema_nonnull_word_(pt, seen));
                vd.arm = lay::nonnull_word_arm({}, lay::payload_nonnull_word(fls, fws));
            }
            vds.push_back(vd);
            pl.end_variant();
        }
        // A variant's payload fields at `at`: its own aggregate, after `tag` when the tag prefixes it.
        auto fields_at = [&](size_t vi, uint64_t at, std::optional<lay::L> tag) {
            lay::Agg a;
            if (tag) a.place(*tag);
            for (auto pt : vfields[vi])
                if (!frozen_ptr_words_(pt, at + a.place(sema_abi_layout(pt, seen)), out, depth + 1, bytes, plan))
                    return false;
            return true;
        };
        if (bytes.empty()) {   // the admission: every variant could be the value; the plan tests which is
            // A variant's fields under the plan's test for it (dropped when they need no relocation).
            auto guarded = [&](size_t vi, std::string head, uint64_t at, std::optional<lay::L> tag) {
                const size_t mark = plan ? plan->size() : 0;
                if (plan) *plan += head + "{ ";
                const size_t inner = plan ? plan->size() : 0;
                if (!fields_at(vi, at, tag)) return false;
                if (plan) { if (plan->size() == inner) plan->resize(mark); else *plan += "} "; }
                return true;
            };
            if (lay::primitive_repr(true, backing)) {
                const uint64_t tw = backing->size, mask = tw >= 8 ? ~0ull : (1ull << (8 * tw)) - 1;
                for (size_t vi = 0; vi < vds.size(); ++vi)
                    if (!guarded(vi, std::format("t {} {} {} ", base, tw, uint64_t(vds[vi].disc) & mask), base, backing))
                        return false;
                return true;
            }
            const lay::Niche nc = lay::classify_niche(esi->zoned2, vds);
            if (nc.packed) {
                for (size_t vi = 0; vi < vds.size(); ++vi) {
                    const int64_t d = vds[vi].disc;
                    std::string head;
                    if (nc.kind == lay::NicheKind::NullPtr && (d == nc.none_disc || d == nc.some_disc))
                        head = std::format("{} {} ", d == nc.none_disc ? 'z' : 'n', base + nc.null_off);
                    else if (nc.kind == lay::NicheKind::LowBit && (d == nc.val_disc || d == nc.ptr_disc))
                        head = std::format("{} {} ", d == nc.val_disc ? 'h' : 'l', base);
                    else return false;
                    if (!guarded(vi, head, base, std::nullopt)) return false;
                }
                return true;
            }
            const uint64_t pay = base + lay::tagged_enum_payload_offset(pl.payload().align);
            for (size_t vi = 0; vi < vds.size(); ++vi)
                if (!guarded(vi, std::format("t {} {} {} ", base, lay::kDiscBytes, uint64_t(uint32_t(vds[vi].disc))),
                             pay, std::nullopt))
                    return false;
            return true;
        }
        auto word = [&](uint64_t off, uint64_t n) {
            uint64_t v = 0;
            if (off + n <= bytes.size()) std::memcpy(&v, bytes.data() + off, n);
            return v;
        };
        auto variant_of = [&](int64_t disc) -> std::optional<size_t> {
            for (size_t vi = 0; vi < vds.size(); ++vi) if (vds[vi].disc == disc) return vi;
            return std::nullopt;
        };
        if (!lay::any_payload(vds)) return true;
        if (lay::primitive_repr(true, backing)) {
            const uint64_t tw = backing->size;
            uint64_t raw = word(base, tw);
            // The tag as the backing integer reads it: an unsigned one (`repr(u8)`, a tag of 128 and up) is
            // not sign-extended.
            const bool signed_tag = LogosType::is_signed_int_kind(TypeRef(esi->backing_type).kind());
            int64_t disc = tw >= 8 || !signed_tag ? int64_t(raw) : int64_t(raw << (64 - 8 * tw)) >> (64 - 8 * tw);
            auto vi = variant_of(disc);
            return vi && fields_at(*vi, base, backing);
        }
        const lay::Niche nc = lay::classify_niche(esi->zoned2, vds);
        if (nc.packed) {
            std::optional<size_t> vi;
            if (nc.kind == lay::NicheKind::NullPtr)
                vi = variant_of(word(base + nc.null_off, 8) == 0 ? nc.none_disc : nc.some_disc);
            else if (nc.kind == lay::NicheKind::LowBit)
                vi = variant_of((word(base, 8) & 1) ? nc.val_disc : nc.ptr_disc);
            return vi && fields_at(*vi, base, std::nullopt);
        }
        const int64_t disc = int32_t(uint32_t(word(base, lay::kDiscBytes)));
        auto vi = variant_of(disc);
        return vi && fields_at(*vi, base + lay::tagged_enum_payload_offset(pl.payload().align), std::nullopt);
    }
    case K::Ptr:
        if (sema_abi_layout(tv, seen).size != 8) return false;
        out.push_back({FrozenWord::Raw, base, tv});
        return true;
    case K::Ref:
        if (dyn_pointee_of(tv)) {   // `&dyn Tr`: the pointee is copied by the vtable's size; its type is its methods' self
            // `&dyn` only (the one handle query): `&mut dyn` is refused as `&mut` is, and an owning
            // `Box<dyn>` / `Rc<dyn>` would free its read-only copy.
            auto* ti = find_trait_by_name(tv.pointee().trait_name()).second;
            uint64_t n = 0;
            if (ti)
                for (auto& m : ti->methods) n += m.has_self_receiver && m.type_params.empty();
            if (!n) return false;
            out.push_back({FrozenWord::Dyn, base, tv});
            if (!plan) return true;
            // A pointee holding pointers is walked by its type, told by the vtable's type document uid:
            // a block per impl of the trait whose Self holds a reference, slice or fn pointer — a
            // non-generic impl's Self, and each concrete type this compile has made that a generic impl's
            // Self pattern matches (`impl<T> Tr for W<T>`: `W<u8>`). A block whose uid no value has is
            // never run.
            std::string walks;
            auto walk_of = [&](TypeRef st) {
                if (!st || !type_is_concrete(st) || frozen_layout_ok_(st)) return;
                std::string w;
                std::vector<FrozenWord> sw;
                if (!frozen_ptr_words_(st, 0, sw, depth + 1, {}, &w)) return;
                const std::string head = std::format("{} {} ", type_doc_uid(st), type_doc_uid_hi(st));
                if (walks.find(head) == std::string::npos) walks += head + "{ " + w + "} ";
            };
            std::vector<TypeRef> patterns;   // the generic impls' Self patterns
            for (auto& [key, infos] : impls_all_)
                for (auto& im : infos) {
                    if (im.is_negative || !im.self_type || find_trait_by_name(im.trait_name).second != ti) continue;
                    if (im.impl_type_params.empty()) walk_of(im.self_type);
                    else patterns.push_back(im.self_type);
                }
            if (!patterns.empty() && pool_)
                for (TypeRef t : pool_->all_types()) {
                    const auto k = t.kind();
                    if (k != K::Struct && k != K::Enum && k != K::ZonedStruct) continue;
                    for (TypeRef p : patterns)
                        if (self_pattern_match_(p, t)) { walk_of(t); break; }
                }
            *plan += std::format("d {} {} {{ {}}} ", base, n, walks);
            return true;
        }
        if (!slice_ref_pointee_of(tv)) {   // the pointee is copied; with `bytes` its own words are frozen_image_'s
        TypeRef pt = tv.pointee();
        if (!pt || interior_mutable_(pt) || sema_abi_layout(pt, seen).align > 8) return false;
        out.push_back({FrozenWord::Ref, base, pt});
        if (!bytes.empty()) return true;
        for (size_t k = 0; k < frozen_walk_units_.size(); ++k)
            if (types_equal(frozen_walk_units_[k], pt)) {   // a recursive type: block k walks the pointee
                if (plan) *plan += std::format("R {} {} ", base, k);
                return true;
            }
        if (plan) *plan += std::format("r {} {} {{ ", base, sema_abi_layout(pt, seen).size);
        std::vector<FrozenWord> sub;
        frozen_walk_units_.push_back(pt);
        const bool ok = frozen_ptr_words_(pt, 0, sub, depth + 1, {}, plan);
        frozen_walk_units_.pop_back();
        if (!ok) return false;
        if (plan) *plan += "} ";
        return true;
    }
    {   // `&[T]` / `&str`
        TypeRef et = seq_elem_of(tv);   // `&str`: its bytes
        if (!et || interior_mutable_(et) || sema_abi_layout(et, seen).align > 8)
            return false;
        out.push_back({FrozenWord::Slice, base, et});
        if (!bytes.empty()) return true;
        for (size_t k = 0; k < frozen_walk_units_.size(); ++k)
            if (types_equal(frozen_walk_units_[k], et)) {   // a recursive type: block k walks each element
                if (plan) *plan += std::format("S {} {} ", base, k);
                return true;
            }
        if (plan) *plan += std::format("s {} {} {{ ", base, sema_abi_layout(et, seen).size);
        std::vector<FrozenWord> sub;
        frozen_walk_units_.push_back(et);
        const bool ok = frozen_ptr_words_(et, 0, sub, depth + 1, {}, plan);
        frozen_walk_units_.pop_back();
        if (!ok) return false;
        if (plan) *plan += "} ";
        return true;
    }
    case K::FnPtr:
        out.push_back({FrozenWord::Fn, base, tv});
        if (plan) *plan += std::format("f {} ", base);
        return true;
    case K::Array: {
        const uint64_t stride = sema_abi_layout(tv.elem(), seen).size;
        for (uint64_t i = 0; i < tv.arr_size(); ++i)
            if (!frozen_ptr_words_(tv.elem(), base + i * stride, out, depth + 1, bytes, plan)) return false;
        return true;
    }
    case K::Tuple: {
        lay::Agg agg;
        for (auto e : tv.tuple_elems()) {
            const uint64_t off = agg.place(sema_abi_layout(e, seen));
            if (!frozen_ptr_words_(e, base + off, out, depth + 1, bytes, plan)) return false;
        }
        return true;
    }
    case K::Struct: {
        SemaStructInfo* ssi = find_struct_repr_(tv.pkg_name(), tv.struct_name());
        if (!ssi || ssi->is_union || !type_is_concrete(tv)) return false;
        SemaSubst sub = layout_subst(*ssi, tv);
        std::vector<TypeRef> ft;
        std::vector<lay::L> ml;
        for (auto& f : ssi->fields) {
            ft.push_back(sub.empty() || !f.type ? f.type : subst_type_sema(f.type, sub));
            ml.push_back(sema_abi_layout(ft.back(), seen));
        }
        std::vector<uint64_t> offs(ml.size());
        lay::aggregate_layout(lay::agg_shape(ssi->repr_transparent, false, ml.size()), ml, offs);
        for (size_t i = 0; i < ft.size(); ++i)
            if (!frozen_ptr_words_(ft[i], base + offs[i], out, depth + 1, bytes, plan)) return false;
        return true;
    }
    default:
        return false;
    }
}

void SemaChecker::finalize_relaxed_bounds(TypeParam& tp) {
    // Walk in-place: keep positive bounds, consume `?Trait` markers.
    // `?Sized` clears the implicit Sized bound; any other relaxed name
    // is a hard error. The relaxed bound itself is not propagated as a
    // positive bound — downstream code (mono, bound-check) should never
    // see one in tp.bounds.
    auto it = tp.bounds.begin();
    while (it != tp.bounds.end()) {
        if (!it->is_relaxed) { ++it; continue; }
        if (it->trait_name == "Sized") {
            tp.implicit_sized = false;
        } else {
            error(std::format(
                "type parameter '{}': relaxed bound '?{}' is not permitted "
                "(only `?Sized` is supported)",
                tp.name, it->trait_name));
        }
        it = tp.bounds.erase(it);
    }
}

// The lifetimes of a `for<'a, 'b>` binder in OWNER's HRTB_BINDERS slot (a
// trait bound's, or a where-predicate's binding the subject and its bounds).
// Items may be raw LIFETIME terminals (strings) or LIFETIME_PARAM maps.
void SemaChecker::read_hrtb_binders_(TinyMapView owner, std::vector<std::string>& out) {
    if (!owner.has_key(la::HRTB_BINDERS)) return;
    auto hav = owner.get(la::HRTB_BINDERS.code);
    if (hav.is_null()) return;
    auto wmap = map_of(hav);
    if (!wmap.has_key(la::ITEMS)) return;
    auto hitems = arr_of(wmap.get(la::ITEMS.code));
    for (uint64_t i = 0; i < hitems.size(); ++i) {
        auto av = hitems.get(i);
        if (av.is_null()) continue;
        if (av.is_value()) out.push_back(std::string(str_of(av)));
        else if (auto m = map_of(av); m.has_key(la::NAME)) out.push_back(std::string(str_of(m.get(la::NAME.code))));
    }
}


void SemaChecker::read_trait_bound_args(TinyMapView bnode, TraitBound& tb) {
    // B-mv-03: capture the trait IDENTITY here, in the DECLARING scope. Every
    // TraitBound that a bound-check ever consults is built through this
    // function (type-param bounds, where-clause bounds, ref-subject bounds,
    // supertrait bounds, `impl Trait` position), so this one line is the whole
    // capture. `canonical_trait_name` falls back to the bare spelling for a
    // trait not yet collected (forward ref) — the bound then behaves exactly
    // as it did before this field existed.
    // ⚠ THAT FALLBACK IS PERMISSIVE, AND IT WAS ONCE REACHABLE FOR A REAL
    // TRAIT. `fn f<T: Hash>` written ABOVE `pub trait Hash` in the same package
    // took it, denoted the STDLIB `Hash`, admitted `i64`, and died in the MLIR
    // verifier — the whole point of this field, undone by item order. The hole
    // is closed at the REGISTRATION, not here: pass-0 in sema_collect.cpp now
    // pre-registers every TRAIT_DEF under the key collect_trait will use
    // (qualified when the bare slot belongs to another package), so every trait
    // in the compilation exists under its final key before any bound is read.
    // Pinned by tests/logos/fail/trait_ident_homonym_bound_decl_order.logos.
    // What the fallback still covers is a name that denotes NO collected trait
    // at all — and a permissive answer there is what the pre-existing bound
    // check already gave.
    // The registry key, the always-qualified identity and the DefId, captured
    // in the SAME scope and at the same moment, so they can never disagree
    // about which trait the written name denoted.
    resolve_bound_trait_(tb);
    // Phase 1: `?Trait` relaxed-bound marker. Grammar emits RELAXED=true
    // for the `?IDENT` form. Only `?Sized` is semantically valid; other
    // relaxed names are rejected when bound list is finalized on the
    // parent type-param. Stored on the bound itself so the post-parse
    // sweep can find it.
    if (bnode.has_key(la::RELAXED)) {
        auto rav = bnode.get(la::RELAXED.code);
        if (!rav.is_null() && rav.is_value()) {
            tb.is_relaxed = (rav.as_value<uint8_t>() != 0);
        }
    }
    // Sprint 5.7: Fn-family parenthesized form `Fn(args) -> ret`.
    // PARAMS holds the arg-type list; RET_TYPE holds the return type
    // (both optional). Distinct slots from TYPE_PARAMS so the two
    // bound forms coexist. `is_fn_family` flagged here for downstream
    // dispatch (sema bound-check, mono substitution).
    // #100: …AND ONLY WHEN THE NAME STILL DENOTES THE BUILTIN FAMILY.
    // `logos.lang.ops` really does declare `trait Fn<A...>` / `FnMut` /
    // `FnOnce`, so these are homonyms like any other: a user `trait FnMut` in
    // their own package registers under `pkg::FnMut` (the B-mv-02 rule keeps the
    // incumbent in the bare slot), and `canonical_trait` — resolved just above,
    // in the DECLARING scope — is then package-qualified. Bare ⇒ the name
    // resolved to the bare slot, i.e. the ops trait / nothing at all: the
    // family shortcut, byte-identical to before. Qualified ⇒ it resolved to a
    // colliding user trait, and flagging it `is_fn_family` made
    // `check_trait_bounds_well_formed` SKIP it entirely (`if (b.is_fn_family)
    // continue;`) — the bound was never checked at all, which is the permissive
    // half of the same cell whose refusing half is the `dyn` intercept in
    // `resolve_type`. Derived from the registry's own structure, not from a
    // hardcoded package name.
    // #438: the family is a LANG ITEM (`logos.lang.ops::Fn` / `FnMut` /
    // `FnOnce`), not a spelling and not "whoever owns the bare slot": a user's
    // own `trait FnMut` is a different trait and gets no family shortcut.
    if (tb.trait_name == "Fn" || tb.trait_name == "FnMut" || tb.trait_name == "FnOnce") {
        const std::string& key = tb.canonical_trait.empty() ? tb.trait_name : tb.canonical_trait;
        if (trait_key_is_lang_item(key, fn_family_lang(tb.trait_name))) {
            tb.is_fn_family = true;
            tb.fn_level = tb.trait_name == "Fn" ? 0 : tb.trait_name == "FnMut" ? 1 : 2;
        }
    }
    if (bnode.has_key(la::PARAMS)) {
        auto pav = bnode.get(la::PARAMS.code);
        if (!pav.is_null()) {
            auto pmap = map_of(pav);
            if (pmap.has_key(la::ITEMS)) {
                auto pitems = arr_of(pmap.get(la::ITEMS.code));
                for (uint64_t i = 0; i < pitems.size(); ++i)
                    tb.fn_params.push_back(resolve_type(map_of(pitems.get(i))));
            }
        }
    }
    if (bnode.has_key(la::RET_TYPE)) {
        auto rav = bnode.get(la::RET_TYPE.code);
        if (!rav.is_null()) tb.fn_ret = resolve_type(map_of(rav));
        // E0106 on the bound's WRITTEN return (`Fn(..) -> &T`): the elided
        // output needs exactly one distinct input lifetime. Read off the AST so
        // a substituted `-> Item` (Item := &T, the stdlib idiom) is not one.
        if (tb.is_fn_family && !rav.is_null() && ast_elided_ref_(map_of(rav)) &&
            distinct_input_lts_(tb.fn_params) != 1)
            error(std::format("missing lifetime specifier (E0106): the `{}` bound's return type contains a borrowed value with an elided lifetime and no single input lifetime to borrow from", tb.trait_name));
    }

    // B63 limit-1: capture `for<'a, 'b>` binders from HRTB_BINDERS slot.
    read_hrtb_binders_(bnode, tb.hrtb_binders);

    if (!bnode.has_key(la::TYPE_PARAMS)) return;
    auto tpav = bnode.get(la::TYPE_PARAMS.code);
    if (tpav.is_null()) return;
    auto tamap = map_of(tpav);
    if (!tamap.has_key(la::ITEMS)) return;
    auto items = arr_of(tamap.get(la::ITEMS.code));
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto item = map_of(items.get(i));
        int32_t ic = code_of(item);
        if (ic == la::ASSOC_EQ_BIND) {
            std::string aname(str_of(item.get(la::NAME.code)));
            // `Batch<'a> = &'a [T]`: lifetime arguments only, regions erased
            // here as in any type sema reads; a type argument is not bound.
            if (item.has_key(la::TYPE_PARAMS) && !item.get(la::TYPE_PARAMS.code).is_null()) {
                auto ga = map_of(item.get(la::TYPE_PARAMS.code));
                auto gitems = arr_of(ga.get(la::ITEMS.code));
                for (uint64_t g = 0; ga.has_key(la::ITEMS) && g < gitems.size(); ++g)
                    if (code_of(map_of(gitems.get(g))) != la::LIFETIME_PARAM) {
                        error(std::format("the binding `{}<..> = ..` of a generic associated type with type "
                                          "arguments is not supported (only lifetime arguments)", aname));
                        return;
                    }
            }
            TypeRef rhs = nullptr;
            if (item.has_key(la::TYPE))
                rhs = resolve_type(map_of(item.get(la::TYPE.code)));
            tb.assoc_eqs.emplace_back(std::move(aname), rhs);
        } else if (ic == la::ASSOC_BOUND) {
            std::vector<TraitBound> inner;
            if (item.has_key(la::ITEMS)) {
                auto bs = arr_of(item.get(la::ITEMS.code));
                for (uint64_t b = 0; b < bs.size(); ++b) {
                    auto bn = map_of(bs.get(b));
                    if (code_of(bn) != la::TRAIT_BOUND) continue;
                    TraitBound ib;
                    ib.trait_name = trait_slot_name_(bn);
                    read_trait_bound_args(bn, ib);
                    resolve_bound_trait_(ib);
                    inner.push_back(std::move(ib));
                }
            }
            tb.assoc_bounds.emplace_back(std::string(str_of(item.get(la::NAME.code))), std::move(inner));
        } else if (ic == la::LIFETIME_PARAM) {
            // L1: lifetime arg at trait-bound TYPE_PARAMS position
            // (e.g. `Foo<'a>` bound). Logos doesn't track regions
            // structurally for bound dispatch — capture for record
            // (lifetime_args) and skip the resolve_type path that
            // would otherwise error "unexpected type node 131".
            if (item.has_key(la::NAME))
                tb.lifetime_args.push_back(std::string(str_of(item.get(la::NAME.code))));
        } else {
            // An argument of a `T: ?Sized` trait parameter (`S: AsRef<str>`,
            // `V: AsRef<[i64]>`) is an unsized position, as in Rust.
            bool was_ok = unsized_ok_;
            if (auto* tq = find_trait_iter_scoped(tb.trait_name);
                tq && tb.type_args.size() < tq->type_params.size() &&
                !tq->type_params[tb.type_args.size()].implicit_sized)
                unsized_ok_ = true;
            tb.type_args.push_back(resolve_type_arg_(item));
            unsized_ok_ = was_ok;
            if (auto* tq = find_trait_iter_scoped(tb.trait_name); tq && tb.type_args.size() <= tq->type_params.size())
                check_const_arg_(tq->type_params[tb.type_args.size() - 1], tb.type_args.back(), item);
        }
    }
    // A trailing trait TYPE PARAMETER given as a binding by its name: Logos's
    // ops traits take `Output` as a parameter (`Index<Idx, Output>`) where
    // Rust's declare an associated type, so Rust's `T: Index<i64, Output = i64>`
    // is `T: Index<i64, i64>` (the impl side: collect_impl).
    if (auto* tq = find_trait_iter_scoped(tb.trait_name))
        while (tb.type_args.size() < tq->type_params.size()) {
            const std::string& pn = tq->type_params[tb.type_args.size()].name;
            auto it = std::find_if(tb.assoc_eqs.begin(), tb.assoc_eqs.end(),
                                   [&](const auto& e) { return e.first == pn && e.second; });
            if (it == tb.assoc_eqs.end()) break;
            tb.type_args.push_back(it->second);
            tb.assoc_eqs.erase(it);
        }
}

std::optional<int64_t> SemaChecker::sema_assoc_const_value(TypeRef ct, const std::string& const_name) {
    // The inherent constant, else the constant of the trait impl C-OBL selects.
    writ::AnyVal init{};
    const std::string tn = ct.kind() == LogosType::Kind::Struct || ct.kind() == LogosType::Kind::ZonedStruct
                               ? std::string(ct.struct_name())
                           : ct.kind() == LogosType::Kind::Enum ? std::string(ct.enum_name()) : type_str(ct);
    if (auto iit = assoc_const_impls_.find(inherent_key(tn, const_name)); iit != assoc_const_impls_.end()) {
        check_assoc_const_vis_(iit->second, const_name);
        init = iit->second.value_ast;
    }
    else if (auto* ce = trait_assoc_const_(ct, const_name))
        init = ce->value_ast;
    if (init.is_null()) return std::nullopt;
    if (auto v = ctfe_def_site_(init)) return v.value().i;
    return std::nullopt;
}

std::optional<std::string> SemaChecker::build_const_expr_postfix(TinyMapView node) {
    std::string post;
    bool ok = true;
    std::function<void(TinyMapView)> emit = [&](TinyMapView n) {
        if (!ok) return;
        int32_t c = code_of(n);
        if (c == la::PAREN_EXPR) { emit(map_of(n.get(la::VALUE.code))); return; }
        if (c == la::UNARY) {
            auto op = std::string(str_of(n.get(la::OP.code)));
            if (op != "-") {
                error(std::format("const expression: unsupported unary operator '{}' "
                                  "(only '-' is allowed; call a function via metacall)", op));
                ok = false; return;
            }
            emit(map_of(n.get(la::VALUE.code)));
            post += " ~";
            return;
        }
        if (c == la::BINOP) {
            auto op = std::string(str_of(n.get(la::OP.code)));
            if (op != "+" && op != "-" && op != "*" && op != "/" && op != "%" &&
                op != "<<" && op != ">>" && op != "&" && op != "|" && op != "^") {
                error(std::format("const expression: unsupported operator '{}' "
                                  "(arithmetic only; call a function via metacall)", op));
                ok = false; return;
            }
            emit(map_of(n.get(la::LHS.code)));
            emit(map_of(n.get(la::RHS.code)));
            post += ' '; post += op;
            return;
        }
        if (c == la::ARR_LEN) {
            // A leaf — reuse the whole atom resolution (SIZE / NAME / Q::N /
            // module-const): a concrete value emits `#v`, a symbolic const-param
            // emits `$name`, and a deferred `C::CONST` projection (which
            // resolve_array_len returns as a `@e: %C.CONST` postfix) is spliced
            // in as its `%C.CONST` token.
            ArrayLen leaf = resolve_array_len(n);
            if (!leaf.ok) { ok = false; return; }
            if (leaf.symbolic.rfind(ARR_LEN_EXPR_PFX, 0) == 0) {
                post += leaf.symbolic.substr(ARR_LEN_EXPR_PFX.size());
            } else if (!leaf.symbolic.empty()) {
                post += " $"; post += leaf.symbolic;
            } else {
                post += " #"; post += std::to_string(leaf.value);
            }
            return;
        }
        error("const expression: unsupported form (arithmetic over integers, "
              "consts and const-generic params only)");
        ok = false;
    };
    emit(node);
    if (!ok) return std::nullopt;
    return post;
}

SemaChecker::ArrayLen SemaChecker::resolve_array_len(TinyMapView len) {
    ArrayLen r;
    if (len.is_null()) {
        error("array length is missing");
        r.ok = false;
        return r;
    }
    // const-length-overhaul: an ARITHMETIC expression length (`N + 1`,
    // `N * 2 - 1`). The grammar's atom leaves stay legacy ARR_LEN nodes, so a
    // purely atomic length never reaches here — only a BINOP/UNARY tree does.
    // Encode it as a postfix (RPN) string, resolving each leaf through the SAME
    // atom paths below (via a recursive resolve_array_len). A leaf that folds
    // to a value emits `#value`; a symbolic const-param emits `$name`. Then
    // evaluate: no symbolic leaf ⇒ a concrete size NOW; a `$name` leaf ⇒ carry
    // the postfix in arr_size_var (never a type), folded at mono when the param
    // binds. The array's length is always a number or this pending computation.
    if (int32_t lc = code_of(len); lc == la::BINOP || lc == la::UNARY || lc == la::PAREN_EXPR) {
        auto post = build_const_expr_postfix(len);
        if (!post) { r.ok = false; return r; }
        // Try to fold now (empty lookup: only `#` leaves resolve). All concrete
        // ⇒ a size; any `$name` ⇒ defer, carrying the postfix string.
        if (auto folded = eval_len_postfix(*post, [](std::string_view) { return std::optional<int64_t>{}; })) {
            if (*folded < 0) {
                error(std::format("array length cannot be negative, got {}", *folded));
                r.ok = false;
                return r;
            }
            r.value = static_cast<uint64_t>(*folded);
            return r;
        }
        r.symbolic = std::string(ARR_LEN_EXPR_PFX) + *post;
        return r;
    }
    // `sizeof...(P)` — a variadic pack's arity. Stays symbolic under a
    // reserved prefix that mono decodes once the pack expands.
    if (len.has_key(la::OP) && len.has_key(la::NAME)) {
        auto op = std::string(str_of(len.get(la::OP.code)));
        auto pn = std::string(str_of(len.get(la::NAME.code)));
        if (op != "sizeof") {
            error(std::format("array length: expected 'sizeof...(P)', got '{}...(P)'", op));
            r.ok = false;
            return r;
        }
        if (current_type_params_.find(pn) == current_type_params_.end()) {
            error(std::format("array length 'sizeof...({})': undefined type parameter", pn));
            r.ok = false;
            return r;
        }
        r.symbolic = std::string(ARR_LEN_PACK_PFX) + pn;
        return r;
    }
    // `metacall { <expr> }` — the explicit escape hatch for any computed
    // length. Logos has no general const-eval by design, so arithmetic in a
    // length position is spelled out here and nowhere else.
    if (len.has_key(la::BODY)) {
        auto blk = map_of(len.get(la::BODY.code));
        writ::TinyMapView tail{};
        bool have_tail = false;
        if (blk.has_key(la::ITEMS)) {
            auto items = arr_of(blk.get(la::ITEMS.code));
            for (uint64_t i = items.size(); i-- > 0; ) {
                auto st = map_of(items.get(i));
                int32_t sc = code_of(st);
                if ((sc == la::TAIL_EXPR || sc == la::EXPR_STMT) && st.has_key(la::VALUE)) {
                    tail = map_of(st.get(la::VALUE.code));
                    have_tail = true;
                    break;
                }
            }
        }
        if (!have_tail) {
            error("array length: metacall must contain a single integer expression");
            r.ok = false;
            return r;
        }
        auto v = ctfe_eval_const(tail, holder_);
        if (!v) {
            error(std::format("array length: metacall: {}", v.error().msg));
            r.ok = false;
            return r;
        }
        if (v.value().i < 0) {
            error(std::format("array length cannot be negative, got {}", v.value().i));
            r.ok = false;
            return r;
        }
        r.value = static_cast<uint64_t>(v.value().i);
        return r;
    }
    // `Q::N` — an associated const. The qualifier resolves through the same
    // type-param table as everything else, so `Self::N` inside an impl means
    // that impl's target.
    // `pkg.path::C` / `pkg::C` — a const of that package, resolved as the value
    // path is (lower_enum_lit): the package's item, a re-export, its visibility;
    // its initializer read where it is written.
    auto pkg_const = [&](std::string qpkg, std::string cn) -> ArrayLen {
        const std::string shown = qpkg + "::" + cn;
        DefId d = defs_.find(DefNs::Value, qpkg, cn);
        if (auto re = d || !loaded_pkgs_.count(qpkg) ? std::nullopt : reexported_(qpkg, cn, DefNs::Value))
            d = defs_.find(DefNs::Value, re->first, re->second), qpkg = re->first, cn = re->second;
        auto vit = d && defs_[d].kind == DefKind::Const ? module_const_values_.find(sema_key(qpkg, cn))
                                                        : module_const_values_.end();
        if (vit == module_const_values_.end()) {
            error(std::format("array length '{}': no such constant", shown));
            r.ok = false;
            return r;
        }
        if (!value_item_visible_(qpkg, cn)) {
            error(vis_denial_(defs_[d].vis, cn, qpkg));
            r.ok = false;
            return r;
        }
        auto v = ctfe_def_site_(vit->second.to_anyval());
        if (!v) {
            error(std::format("array length '{}': {}", shown, v.error().msg));
            r.ok = false;
            return r;
        }
        if (v.value().i < 0) {
            error(std::format("array length '{}' cannot be negative, got {}", shown, v.value().i));
            r.ok = false;
            return r;
        }
        r.value = static_cast<uint64_t>(v.value().i);
        return r;
    };
    if (len.has_key(la::VALUE) && len.has_key(la::NAME) && len.has_key(la::QUAL_PARTS))
        return pkg_const(std::string(str_of(len.get(la::VALUE.code))) + qual_suffix_(len),
                         std::string(str_of(len.get(la::NAME.code))));
    if (len.has_key(la::VALUE) && len.has_key(la::NAME)) {
        auto qual = std::string(str_of(len.get(la::VALUE.code)));
        auto cn   = std::string(str_of(len.get(la::NAME.code)));
        // A qualifier that is still a TYPE PARAMETER (`T::WIDTH`) has no value
        // until T is bound. That is a mono-time resolution and a separate
        // increment; refuse it here rather than silently producing a zero.
        auto qit = current_type_params_.find(qual);
        std::string target = qual;
        if (qit != current_type_params_.end() && qit->second) {
            TypeRef qt(qit->second);
            if (qt.kind() == LogosType::Kind::TypeVar) {
                // const-length-overhaul: `C::CONST` through a TYPE parameter has
                // no value until C binds. DEFER it as a `%C.CONST` postfix leaf
                // (never a type), folded at mono once C is a concrete type whose
                // impl's assoc-const value was emitted for the walk to read.
                r.symbolic = std::string(ARR_LEN_EXPR_PFX) + " %" + qual + "." + cn;
                return r;
            }
            if (qt.kind() == LogosType::Kind::ConstVar) {
                error(std::format(
                    "array length '{}::{}': the qualifier is a const parameter, "
                    "which has no associated constants", qual, cn));
                r.ok = false;
                return r;
            }
            if (qt.kind() == LogosType::Kind::Struct ||
                qt.kind() == LogosType::Kind::ZonedStruct)
                target = std::string(qt.struct_name());
        }
        // Inherent first (`impl S { const N: ... }`), then any trait impl on
        // the same target.
        writ::AnyVal init{};
        auto iit = assoc_const_impls_.find(inherent_key(target, cn));
        if (iit != assoc_const_impls_.end()) {
            check_assoc_const_vis_(iit->second, cn);
            init = iit->second.value_ast;
        } else {
            TypeRef qt = qit != current_type_params_.end() && qit->second ? TypeRef(qit->second)
                                                                          : lookup_type_by_name(target);
            if (auto* ce = trait_assoc_const_(qt, cn)) init = ce->value_ast;
        }
        // A head that names a package, no type: that package's const (`alpha::C`).
        if (init.is_null() && qit == current_type_params_.end() && loaded_pkgs_.count(qual) &&
            resolve_type_path_(qual).empty() && !resolve_trait(qual))
            return pkg_const(qual, cn);
        if (init.is_null()) {
            error(std::format("array length '{}::{}': no such associated constant", qual, cn));
            r.ok = false;
            return r;
        }
        auto v = ctfe_def_site_(init);
        if (!v) {
            error(std::format("array length '{}::{}': {}", qual, cn, v.error().msg));
            r.ok = false;
            return r;
        }
        if (v.value().i < 0) {
            error(std::format("array length '{}::{}' cannot be negative, got {}",
                              qual, cn, v.value().i));
            r.ok = false;
            return r;
        }
        r.value = static_cast<uint64_t>(v.value().i);
        return r;
    }
    // An integer literal.
    if (len.has_key(la::SIZE)) {
        auto sv = str_of(len.get(la::SIZE.code));
        int64_t n = parse_int_literal(sv);
        if (n < 0) {
            error(std::format("array length cannot be negative, got {}", n));
            r.ok = false;
            return r;
        }
        r.value = static_cast<uint64_t>(n);
        return r;
    }
    // A name. ORDER IS LOAD-BEARING: a const-generic parameter of the
    // enclosing item wins over a module-level const of the same name.
    // Checking the const first let one package's `const N` capture another
    // package's `<const N>`, which is worse than the bug it was fixing.
    if (len.has_key(la::NAME)) {
        auto sv = str_of(len.get(la::NAME.code));
        if (sv.empty()) {
            error("array length is empty");
            r.ok = false;
            return r;
        }
        if (auto cp = current_type_params_.find(std::string(sv)); cp != current_type_params_.end()) {
            // A parameter the context binds (a trait's const parameter in its
            // default body lowered for `impl Tr<3>` / `impl<const N> Tr<N>`) is
            // the length it is bound to, the value or the impl's own parameter.
            if (TypeRef b(cp->second); b && b.kind() == LogosType::Kind::IntLit && b.const_val() && *b.const_val() >= 0) {
                r.value = static_cast<uint64_t>(*b.const_val());
                return r;
            } else if (b && b.kind() == LogosType::Kind::ConstVar && !b.type_var_name().empty()) {
                r.symbolic = std::string(b.type_var_name());
                return r;
            }
            r.symbolic = std::string(sv);
            return r;
        }
        // The const IN SCOPE, as a value path names it (resolve_const_key): a
        // block-local const of an enclosing body, this package's, a `use p.C`,
        // one glob-imported const. Never a global search, which would rebind
        // another package's const parameter. Its initializer is read where it is
        // written (`pub const D: usize = C;` names its own package's C).
        const std::string lk = resolve_const_key(sv);
        auto vit = lk.empty() ? module_const_values_.end() : module_const_values_.find(lk);
        if (vit != module_const_values_.end()) {
            auto v = ctfe_def_site_(vit->second.to_anyval());
            if (!v) {
                error(std::format("array length '{}': {}", sv, v.error().msg));
                r.ok = false;
                return r;
            }
            if (v.value().i < 0) {
                error(std::format("array length '{}' cannot be negative, got {}", sv, v.value().i));
                r.ok = false;
                return r;
            }
            r.value = static_cast<uint64_t>(v.value().i);
            return r;
        }
        // A local binding is a run-time value: rustc E0435. It was carried
        // symbolically and aborted the backend ("never bound to a value").
        if (is_local_binding_(sv)) {
            error(std::format("attempt to use a non-constant value in a constant (E0435): array length `{}` "
                              "is a local binding; use a `const`", sv));
            r.ok = false;
            return r;
        }
        // In a body every const parameter in reach is in current_type_params_,
        // so a name that is none of the above names nothing: rustc E0425 (it
        // was carried symbolically and aborted mono, `[1; NOPE]`, or a private
        // const of another package named bare).
        if (!scope_.empty()) {
            error(std::format("cannot find value `{}` in this scope (E0425): array length", sv));
            r.ok = false;
            return r;
        }
        // A const-generic parameter that is not in scope at THIS point.
        // That happens for real — a struct's own const params are not
        // reliably visible while its fields are resolved — so the name is
        // carried symbolically and bound by mono. Emission is where an
        // unbound name is unambiguously wrong, and that is where it dies.
        r.symbolic = std::string(sv);
        return r;
    }
    error("array length: unrecognized form");
    r.ok = false;
    return r;
}

// Rust: lifetime parameters are declared before type and const ones.
// Reported once per list (a list is read more than once).
void SemaChecker::check_generic_param_order_(TinyMapView tplist, ArrayView tpitems) {
    bool seen_non_lt = false;
    for (uint64_t k = 0; k < tpitems.size(); ++k) {
        int32_t c = code_of(map_of(tpitems.get(k)));
        if (c == la::TYPE_PARAM || c == la::CONST_PARAM) seen_non_lt = true;
        else if (c == la::LIFETIME_PARAM && seen_non_lt) {
            if (reported_dup_bindings_.insert(std::format("ltorder:{}:{}", reinterpret_cast<uintptr_t>(holder_),
                                                          tplist.offset().value())).second)
                error("lifetime parameters must be declared prior to type and const parameters");
            return;
        }
    }
}

// A bound that omits a defaulted trait parameter has its default, read with
// `Self` the bounded parameter (Rust: `T: PartialEq` is `T: PartialEq<T>`).
void SemaChecker::fill_bound_trait_defaults_(std::vector<TypeParam>& tps) {
    for (auto& tp : tps)
        for (auto& b : tp.bounds) {
            // A pack (`A...: PartialEq`) is bounded element by element; its
            // `Self` is no one type, so the bound stays as written.
            if (tp.is_variadic) break;
            if (b.is_fn_family || b.is_relaxed) continue;
            const SemaTraitInfo* ti = find_trait_iter_scoped(b.trait_name);
            if (!ti || b.type_args.size() >= ti->type_params.size()) continue;
            SemaSubst self_s;
            self_s["Self"] = make_typevar(tp.name);
            while (b.type_args.size() < ti->type_params.size() && ti->type_params[b.type_args.size()].default_type)
                b.type_args.push_back(subst_type_sema(ti->type_params[b.type_args.size()].default_type, self_s));
        }
}

std::vector<TypeParam> SemaChecker::read_type_params_from(TinyMapView node, int32_t field_code) {
    std::vector<TypeParam> result;
    AnyVal tpav = node.get(field_code);
    if (tpav.is_null()) return result;
    auto tplist = map_of(tpav);
    if (!tplist.has_key(la::ITEMS)) return result;
    auto tpitems = arr_of(tplist.get(la::ITEMS.code));
    check_generic_param_order_(tplist, tpitems);
    // Pre-pass: add all type param names as typevars so bounds referencing sibling params resolve.
    // CONST params pre-register too (as ConstVars) — a sibling's trait bound
    // may carry one as a const-generic ARGUMENT (`B: BtBranch<K, N>` with
    // `const N: u32` declared in the same list); without the pre-pass that
    // bound resolved before N existed and died as "unknown type 'N'".
    std::vector<std::string> temp_params;
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        int32_t tpc = code_of(tpnode);
        if (tpc == la::TYPE_PARAM || tpc == la::CONST_PARAM) {
            auto name = std::string(str_of(tpnode.get(la::NAME.code)));
            if (!current_type_params_.count(name)) {
                if (tpc == la::CONST_PARAM) {
                    LogosTypeBuilder c; c.kind = LogosType::Kind::ConstVar;
                    c.type_var_name = name;
                    current_type_params_[name] = pool_->alloc(std::move(c));
                } else {
                    current_type_params_[name] = make_typevar(name);
                }
                temp_params.push_back(name);
            }
        }
    }
    // A sibling's bound may name a projection of another parameter
    // (`impl<I: Iterator, F: Fn(I::Item)>`): the traits each parameter is
    // bounded by are visible to the projection lookup while the list is read.
    BoundNamesScope bound_names(*this);
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        if (code_of(tpnode) == la::TYPE_PARAM)
            bound_names.add(std::string(str_of(tpnode.get(la::NAME.code))), tpnode);
    }
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        if (code_of(tpnode) == la::LIFETIME_PARAM) continue;
        if (code_of(tpnode) == la::CONST_PARAM) {
            TypeParam tp;
            tp.name = std::string(str_of(tpnode.get(la::NAME.code)));
            tp.is_const = true;
            tp.const_type = resolve_type(map_of(tpnode.get(la::TYPE.code)));
            if (tpnode.has_key(la::IS_VARIADIC)) {
                AnyVal av = tpnode.get(la::IS_VARIADIC.code);
                tp.is_variadic = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
            }
            // `const N: usize = 3`: the default is the const value, an IntLit
            // type argument (as a written `Arr<3>` is), filled where the
            // argument is left out.
            if (tpnode.has_key(la::VALUE) && tpnode.get(la::VALUE.code).is_pointer()) {
                if (auto r = ctfe_eval_const(map_of(tpnode.get(la::VALUE.code)), holder_)) {
                    LogosTypeBuilder dt; dt.kind = LogosType::Kind::IntLit; dt.const_val = r.value().i;
                    tp.default_type = pool_->alloc(std::move(dt));
                } else {
                    error(std::format("const parameter '{}': default is not a constant: {}", tp.name, r.error().msg));
                }
            }
            result.push_back(std::move(tp));
            continue;
        }
        if (code_of(tpnode) != la::TYPE_PARAM) continue;
        TypeParam tp;
        tp.name = std::string(str_of(tpnode.get(la::NAME.code)));
        if (tpnode.has_key(la::IS_VARIADIC)) {
            AnyVal av = tpnode.get(la::IS_VARIADIC.code);
            tp.is_variadic = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
        }
        if (tpnode.has_key(la::ITEMS)) {
            auto bounds = arr_of(tpnode.get(la::ITEMS.code));
            for (uint64_t b = 0; b < bounds.size(); ++b) {
                auto bnode = map_of(bounds.get(b));
                if (code_of(bnode) == la::TRAIT_BOUND) {
                    TraitBound tb;
                    tb.trait_name = trait_slot_name_(bnode);
                    read_trait_bound_args(bnode, tb);
                    tp.bounds.push_back(std::move(tb));
                } else if (code_of(bnode) == la::LIFETIME_PARAM) {
                    // B65: `T: 'a (+ 'b)*` — type-outlives bounds.
                    tp.lifetime_outlives.push_back(
                        trait_slot_name_(bnode));
                }
            }
        }
        // Default type argument `<T = Default>` / `<T: Bound = Default>` — the
        // grammar stores it in the TYPE slot (a non-const TYPE_PARAM otherwise
        // never carries TYPE).
        if (tpnode.has_key(la::TYPE)) {
            AnyVal dav = tpnode.get(la::TYPE.code);
            if (!dav.is_null() && dav.is_pointer())
                tp.default_type = resolve_type(map_of(dav));
        }
        finalize_relaxed_bounds(tp);
        result.push_back(std::move(tp));
    }
    // Remove temp typevars added in pre-pass (push_type_params will re-add them properly).
    for (auto& name : temp_params)
        current_type_params_.erase(name);
    fill_bound_trait_defaults_(result);
    return result;
}

// A where-clause's bounds folded onto the parameters they name; read_type_params_from does NOT call it (PROBES.md 2026-09-02u §3).
// `where NotShow: Show` — a predicate on a concrete type (not a type parameter
// in scope: the trait's `Item`, possibly substituted for a synthesized default,
// is not one) must hold; checked once every impl is collected (E0277).
void SemaChecker::record_concrete_where_(TinyMapView constraint, TypeRef subj, const std::string& tname) {
    if (!subj || current_type_params_.count(tname) || !constraint.has_key(la::ITEMS)) return;
    auto cb = arr_of(constraint.get(la::ITEMS.code));
    for (uint64_t b = 0; b < cb.size(); ++b) {
        auto bnode = map_of(cb.get(b));
        if (code_of(bnode) != la::TRAIT_BOUND) continue;
        TraitBound tb;
        tb.trait_name = trait_slot_name_(bnode);
        read_trait_bound_args(bnode, tb);
        resolve_bound_trait_(tb);
        uint32_t line = get_line(bnode);
        concrete_where_.push_back({subj, std::move(tb), ctx_, file_, line ? line : get_line(constraint)});
    }
}

// The same for a signature with no `<...>` list (nothing to fold onto).
void SemaChecker::record_concrete_where_clauses_(TinyMapView node) {
    if (!node.has_key(la::WHERE) || node.get(la::WHERE.code).is_null()) return;
    auto wnode = map_of(node.get(la::WHERE.code));
    if (!wnode.has_key(la::ITEMS)) return;
    auto witems = arr_of(wnode.get(la::ITEMS.code));
    for (uint64_t i = 0; i < witems.size(); ++i) {
        auto constraint = map_of(witems.get(i));
        if (code_of(constraint) != la::TYPE_PARAM || !constraint.has_key(la::NAME)) continue;
        auto tname = std::string(str_of(constraint.get(la::NAME.code)));
        if (current_type_params_.count(tname)) continue;
        record_concrete_where_(constraint, lookup_type_by_name(tname), tname);
    }
}

void SemaChecker::fold_where_bounds(TinyMapView node, std::vector<TypeParam>& result) {
    if (node.has_key(la::WHERE)) {
        AnyVal wav = node.get(la::WHERE.code);
        if (!wav.is_null()) {
            auto wnode = map_of(wav);
            if (wnode.has_key(la::ITEMS)) {
                auto witems = arr_of(wnode.get(la::ITEMS.code));
                // A clause may project another parameter bounded in a later
                // clause or in the list (`where I: Iterator, F: Fn(I::Item)`).
                BoundNamesScope bound_names(*this);
                for (auto& tp : result) bound_names.add(tp.spelling.empty() ? tp.name : tp.spelling, tp.bounds);
                for (uint64_t i = 0; i < witems.size(); ++i) {
                    auto c = map_of(witems.get(i));
                    if (code_of(c) == la::TYPE_PARAM && c.has_key(la::NAME))
                        bound_names.add(std::string(str_of(c.get(la::NAME.code))), c);
                }
                std::vector<TinyMapView> proj_clauses;   // folded once every clause's bounds are in
                for (uint64_t i = 0; i < witems.size(); ++i) {
                    auto constraint = map_of(witems.get(i));
                    if (code_of(constraint) != la::TYPE_PARAM) continue;
                    // G158-6: a reference-typed subject `where &T: Trait` carries
                    // TYPE (the `&T` node) instead of NAME. Resolve it; if it's
                    // `&T`/`&mut T` over a type-param, record the bounds on T
                    // flagged `on_ref_subject` (so the method resolver applies
                    // them only to a matching reference receiver).
                    if (!constraint.has_key(la::NAME) && constraint.has_key(la::TYPE)) {
                        // T2-18 (GAT-where): an associated-type projection
                        // subject `where C::Item<T>: Bound` is a projection
                        // OBLIGATION, not a type-param. resolve_type on the
                        // projection can error ("no associated type …" when the
                        // base isn't bound to the owning trait at this point),
                        // so skip it before resolving — the bound is accepted
                        // but not yet enforced (parse-and-skip, like the
                        // concrete-subject obligation). Full projection-bound
                        // checking is a separate feature.
                        if (code_of(map_of(constraint.get(la::TYPE.code))) ==
                                la::ASSOC_TYPE_REF) {
                            proj_clauses.push_back(constraint);
                            continue;
                        }
                        auto refty = resolve_type(map_of(constraint.get(la::TYPE.code)));
                        if (!refty) continue;
                        bool is_mut = TypeRef(refty).kind() == LogosType::Kind::MutRef;
                        TypeRef pointee = ((TypeRef(refty).kind() == LogosType::Kind::Ref ||
                                            is_mut) && TypeRef(refty).pointee())
                                          ? TypeRef(refty).pointee() : TypeRef(nullptr);
                        if (!pointee || TypeRef(pointee).kind() != LogosType::Kind::TypeVar)
                            continue;
                        std::string sub_name(TypeRef(pointee).type_var_name());
                        TypeParam* tp_ptr = nullptr;
                        for (auto& tp : result)
                            if (tp.name == sub_name) { tp_ptr = &tp; break; }
                        if (!tp_ptr) {
                            TypeParam tp; tp.name = sub_name;
                            result.push_back(std::move(tp));
                            tp_ptr = &result.back();
                        }
                        if (constraint.has_key(la::ITEMS)) {
                            auto rbounds = arr_of(constraint.get(la::ITEMS.code));
                            for (uint64_t b = 0; b < rbounds.size(); ++b) {
                                auto bnode = map_of(rbounds.get(b));
                                if (code_of(bnode) != la::TRAIT_BOUND) continue;
                                TraitBound tb;
                                tb.trait_name = trait_slot_name_(bnode);
                                read_trait_bound_args(bnode, tb);
                                resolve_bound_trait_(tb);
                                tb.on_ref_subject = true;
                                tb.is_ref_mut = is_mut;
                                tp_ptr->bounds.push_back(std::move(tb));
                            }
                        }
                        continue;
                    }
                    auto tname = dm_alias_of_(str_of(constraint.get(la::NAME.code)));
                    // Find the type param in result and add bounds.
                    TypeParam* tp_ptr = nullptr;
                    for (auto& tp : result)
                        if (tp.name == tname) { tp_ptr = &tp; break; }
                    if (!tp_ptr) {
                        // T2-18: a `where <concrete type>: Trait` clause
                        // (`where i32: Show`) is a trivially-checked
                        // OBLIGATION, not a new type-param. Pre-fix it fell
                        // here and was added as a phantom param named after
                        // the concrete type, inflating the fn's type_params
                        // → "could not infer all type arguments". Skip the
                        // concrete subject.
                        if (TypeRef subj = lookup_type_by_name(tname)) {
                            record_concrete_where_(constraint, subj, tname);
                            continue;
                        }
                        // An undeclared subject is E0412, never a new parameter. PROBES.md 2026-09-13f-declarrivalland.
                        if (!where_subject_check_deferred_) error(std::format("unknown type '{}'", tname));
                        continue;
                    }
                    if (constraint.has_key(la::ITEMS)) {
                        auto bounds = arr_of(constraint.get(la::ITEMS.code));
                        for (uint64_t b = 0; b < bounds.size(); ++b) {
                            auto bnode = map_of(bounds.get(b));
                            if (code_of(bnode) == la::TRAIT_BOUND) {
                                TraitBound tb;
                                tb.trait_name = trait_slot_name_(bnode);
                                read_trait_bound_args(bnode, tb);
                                read_hrtb_binders_(constraint, tb.hrtb_binders);   // `for<'a> T: Tr<'a>`
                                tp_ptr->bounds.push_back(std::move(tb));
                            } else if (code_of(bnode) == la::LIFETIME_PARAM) {
                                // `where T: 'a` — the SECOND discard site.
                                tp_ptr->lifetime_outlives.push_back(
                                    trait_slot_name_(bnode));
                            }
                        }
                    }
                }
                for (auto& c : proj_clauses)
                    fold_projection_where_(map_of(c.get(la::TYPE.code)), c, result);
            }
        }
    }
}

// `where T::A: B` (or `<T as Tr>::A: B`) on a parameter of this list: the
// bounds join T's bound on the trait that declares A, as `T: Tr<A: B>` would
// write them. Read off the AST (the projection does not resolve before the
// list's bounds are in scope); any other subject stays as it was.
void SemaChecker::fold_projection_where_(TinyMapView proj, TinyMapView constraint,
                                         std::vector<TypeParam>& result) {
    if (!proj.has_key(la::RECEIVER) || !proj.has_key(la::FIELD)) return;
    // A generic associated type's projection with only lifetime arguments
    // (`for<'a> S::Batch<'a>: Rows`) bounds the type as sema sees it, regions
    // erased; type arguments are not folded.
    if (proj.has_key(la::TYPE_PARAMS) && !proj.get(la::TYPE_PARAMS.code).is_null()) {
        auto pa = map_of(proj.get(la::TYPE_PARAMS.code));
        if (!pa.has_key(la::ITEMS)) return;
        auto items = arr_of(pa.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i)
            if (code_of(map_of(items.get(i))) != la::LIFETIME_PARAM) return;
    }
    auto recv = map_of(proj.get(la::RECEIVER.code));
    if (!recv.has_key(la::NAME) || recv.has_key(la::TYPE_PARAMS)) return;
    const std::string base = dm_alias_of_(str_of(recv.get(la::NAME.code)));
    const std::string assoc(str_of(proj.get(la::FIELD.code)));
    const std::string qual = proj.has_key(la::NAME) ? std::string(str_of(proj.get(la::NAME.code))) : std::string();
    TypeParam* tp = nullptr;
    for (auto& t : result) if (t.name == base) { tp = &t; break; }
    if (!tp || !constraint.has_key(la::ITEMS)) return;
    TraitBound* owner = nullptr;
    for (auto& b : tp->bounds) {
        if (!qual.empty() && b.trait_name != qual) continue;
        auto* ti = find_trait_iter_scoped(b.trait_name);
        if (!ti) continue;
        for (auto& at : ti->assoc_types)
            if (at.name == assoc && at.type_params.empty()) { owner = &b; break; }
        if (owner) break;
    }
    if (!owner) return;
    std::vector<TraitBound> inner;
    auto bs = arr_of(constraint.get(la::ITEMS.code));
    for (uint64_t b = 0; b < bs.size(); ++b) {
        auto bn = map_of(bs.get(b));
        if (code_of(bn) != la::TRAIT_BOUND) continue;
        TraitBound ib;
        ib.trait_name = trait_slot_name_(bn);
        read_trait_bound_args(bn, ib);
        resolve_bound_trait_(ib);
        inner.push_back(std::move(ib));
    }
    owner->assoc_bounds.emplace_back(assoc, std::move(inner));
}

std::vector<TypeParam> SemaChecker::read_type_params(TinyMapView node) {
    std::vector<TypeParam> result;
    // A signature with no `<...>` asks the where-subject question too; nothing to fold onto. PROBES.md 2026-09-13f-declarrivalland.
    const bool has_list = node.has_key(la::TYPE_PARAMS) && !node.get(la::TYPE_PARAMS.code).is_null() &&
                          map_of(node.get(la::TYPE_PARAMS.code)).has_key(la::ITEMS);
    if (!has_list) {
        check_where_subjects_resolve_(node);
        record_concrete_where_clauses_(node);
        return result;
    }
    AnyVal tpav = node.get(la::TYPE_PARAMS.code);
    // type_param_list => { ITEMS: $... }
    auto tplist = map_of(tpav);
    auto tpitems = arr_of(tplist.get(la::ITEMS.code));
    check_generic_param_order_(tplist, tpitems);
    // Pre-pass: add all type param names as typevars so bounds referencing sibling params resolve.
    // CONST params pre-register too (as ConstVars) — a sibling's trait bound
    // may carry one as a const-generic ARGUMENT (`B: BtBranch<K, N>` with
    // `const N: u32` declared in the same list); without the pre-pass that
    // bound resolved before N existed and died as "unknown type 'N'".
    std::vector<std::string> temp_params;
    std::vector<std::pair<std::string, TypeRef>> aliased_saved;   // spelling -> the binding it hid
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        int32_t tpc = code_of(tpnode);
        if (tpc == la::TYPE_PARAM || tpc == la::CONST_PARAM) {
            auto name = std::string(str_of(tpnode.get(la::NAME.code)));
            if (tpc == la::TYPE_PARAM && dm_tparam_alias_.count(name)) {
                auto it = current_type_params_.find(name);
                aliased_saved.emplace_back(name, it == current_type_params_.end() ? TypeRef() : it->second);
                current_type_params_[name] = make_typevar(dm_alias_of_(name));
                continue;
            }
            if (!current_type_params_.count(name)) {
                if (tpc == la::CONST_PARAM) {
                    LogosTypeBuilder c; c.kind = LogosType::Kind::ConstVar;
                    c.type_var_name = name;
                    current_type_params_[name] = pool_->alloc(std::move(c));
                } else {
                    current_type_params_[name] = make_typevar(name);
                }
                temp_params.push_back(name);
            }
        }
    }
    // A sibling's bound may name a projection of another parameter (`fn f<C: Fam, F: FnOnce(C::Handle)>`):
    // the traits each parameter is bounded by are visible to the projection lookup while the list is read,
    // as read_type_params_from's list (an impl's, a method's) has them.
    BoundNamesScope bound_names(*this);
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        if (code_of(tpnode) == la::TYPE_PARAM)
            bound_names.add(std::string(str_of(tpnode.get(la::NAME.code))), tpnode);
    }
    for (uint64_t i = 0; i < tpitems.size(); ++i) {
        auto tpnode = map_of(tpitems.get(i));
        // Skip lifetime params ('a) — deferred to borrow checker.
        if (code_of(tpnode) == la::LIFETIME_PARAM) continue;
        if (code_of(tpnode) == la::CONST_PARAM) {
            TypeParam tp;
            tp.name = std::string(str_of(tpnode.get(la::NAME.code)));
            tp.is_const = true;
            tp.const_type = resolve_type(map_of(tpnode.get(la::TYPE.code)));
            if (tpnode.has_key(la::IS_VARIADIC)) {
                AnyVal av = tpnode.get(la::IS_VARIADIC.code);
                tp.is_variadic = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
            }
            // `const N: usize = 3`: the default is the const value, an IntLit
            // type argument (as a written `Arr<3>` is), filled where the
            // argument is left out.
            if (tpnode.has_key(la::VALUE) && tpnode.get(la::VALUE.code).is_pointer()) {
                if (auto r = ctfe_eval_const(map_of(tpnode.get(la::VALUE.code)), holder_)) {
                    LogosTypeBuilder dt; dt.kind = LogosType::Kind::IntLit; dt.const_val = r.value().i;
                    tp.default_type = pool_->alloc(std::move(dt));
                } else {
                    error(std::format("const parameter '{}': default is not a constant: {}", tp.name, r.error().msg));
                }
            }
            result.push_back(std::move(tp));
            continue;
        }
        if (code_of(tpnode) != la::TYPE_PARAM) continue;
        TypeParam tp;
        tp.name = std::string(str_of(tpnode.get(la::NAME.code)));
        if (dm_tparam_alias_.count(tp.name)) { tp.spelling = tp.name; tp.name = dm_alias_of_(tp.spelling); }
        // Check variadic flag (T...)
        if (tpnode.has_key(la::IS_VARIADIC)) {
            AnyVal av = tpnode.get(la::IS_VARIADIC.code);
            tp.is_variadic = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
        }
        // Optional bounds: ITEMS holds TRAIT_BOUND and LIFETIME_PARAM nodes
        if (tpnode.has_key(la::ITEMS)) {
            auto bounds = arr_of(tpnode.get(la::ITEMS.code));
            for (uint64_t b = 0; b < bounds.size(); ++b) {
                auto bnode = map_of(bounds.get(b));
                if (code_of(bnode) == la::TRAIT_BOUND) {
                    TraitBound tb;
                    tb.trait_name = trait_slot_name_(bnode);
                    read_trait_bound_args(bnode, tb);
                    tp.bounds.push_back(std::move(tb));
                } else if (code_of(bnode) == la::LIFETIME_PARAM) {
                    // `T: 'a` — the OUTLIVES half. Dropped here until
                    // 2026-09-01 while the twin reader `read_type_params_from`
                    // kept it, so every fn/struct/trait/enum saw an empty
                    // `lifetime_outlives` and both consumers read a null.
                    tp.lifetime_outlives.push_back(
                        std::string(str_of(bnode.get(la::NAME.code))));
                }
            }
        }
        // Default type argument `<T = Default>` / `<T: Bound = Default>` — the
        // grammar stores it in the TYPE slot (a non-const TYPE_PARAM otherwise
        // never carries TYPE). Filled at use sites in resolve_type.
        if (tpnode.has_key(la::TYPE)) {
            AnyVal dav = tpnode.get(la::TYPE.code);
            if (!dav.is_null() && dav.is_pointer())
                tp.default_type = resolve_type(map_of(dav));
        }
        // Validate: variadic param must be last
        if (tp.is_variadic && i + 1 < tpitems.size())
            error("variadic type parameter must be last in the type parameter list");
        // Note: relaxed-bound finalization happens after `where`-clause
        // merge below, so a `where T: ?Sized` clause is also honored.
        result.push_back(std::move(tp));
    }
    // Merge bounds from `where T: Trait, U: Trait2` clause. The pre-pass
    // typevars are still in scope here (erased AFTER the merge below) so a
    // where-clause bound whose args reference a sibling type-param — e.g.
    // `where F: FnOnce(T, T) -> bool` — resolves `T` instead of failing with
    // "unknown type 'T'" (matches the inline `<T, F: FnOnce(T,T)->bool>` form,
    // which already worked because its bounds resolve during the loop above).
    fold_where_bounds(node, result);
    for (auto& name : temp_params)
        current_type_params_.erase(name);
    for (auto& [name, prev] : aliased_saved) {
        if (prev) current_type_params_[name] = prev;
        else current_type_params_.erase(name);
    }
    // Phase 1: finalize relaxed bounds (`?Sized`) after all bounds —
    // including those from `where` clauses — have been merged. This is
    // the canonical post-parse point for type-param invariants.
    for (auto& tp : result) finalize_relaxed_bounds(tp);
    fill_bound_trait_defaults_(result);
    return result;
}

// ── Sema-side type substitution ──────────────────────────────────────────────

// logos-core 1.3 (T0-3 follow-up): fill `_` (InferredType) holes in a
// let-annotation from the concrete RHS type — `let v: Vec<_> = vec![1]`
// binds as `Vec<i32>`, not `Vec<_>`. Pre-fix the hole leaked into the
// binding type and from there into mono (a literal `Vec$G1$_`
// instantiation → mlir-gen verification failure). Walks matching
// composite shapes; ann's concrete parts win, holes take the RHS side
// (lit-kinds defaulted: IntLit→i32, FloatLit→f64). Mismatched shapes
// return ann unchanged — the let path's types_compatible check owns the
// diagnostics.
// True when `t` contains a `_` (InferredType) hole at any depth.
logos::expected<logos::compiler::ctfe::CtfeValue,
                logos::compiler::ctfe::CtfeError>
SemaChecker::ctfe_eval_const(writ::TinyMapView node,
                             writ::MemHolder* h) noexcept {
    // ConstResolver over module_const_values_ — a bare-ident const PATH
    // (`metacall { N }`) folds to its RHS value (T2-14 / K10-co-06).
    // G156-1: resolve current-package-first via the checker so a bare const name
    // picks this package's const (or a uniquely-named global) — not a same-name
    // const in a different package.
    // A name is resolved where it is WRITTEN: a const's initializer from
    // another file reads that file's scope (default_body_scope_, as an
    // associated const's does), and its own names are then resolved there too.
    struct R final : logos::compiler::ctfe::ConstResolver {
        SemaChecker* chk;
        writ::MemHolder* hh;
        R(SemaChecker* c, writ::MemHolder* holder) : chk(c), hh(holder) {}
        writ::TinyMapView lookup_const(std::string_view name,
                                         writ::MemHolder** out) override {
            return lookup_const_at(name, hh, out);
        }
        writ::TinyMapView lookup_const_at(std::string_view name, writ::MemHolder* at,
                                            writ::MemHolder** out) override {
            // The guard is bound to the prvalue (no move: a moved-from guard restores on destruction).
            auto resolve = [&] { return chk->resolve_const_value(name); };
            writ::TinyMapView v;
            if (at && at != chk->holder_) { DefaultBodyScope g = chk->default_body_scope_(at); v = resolve(); }
            else v = resolve();
            if (!v) return writ::TinyMapView{};
            const writ::MemHolder* vh = chk->holder_of_ast_(v.to_anyval());
            if (out) *out = vh ? const_cast<writ::MemHolder*>(vh) : hh;
            return v;
        }
    };
    // The node's own doc: an initializer resolved elsewhere starts in its file.
    if (const writ::MemHolder* nh = holder_of_ast_(node.to_anyval())) h = const_cast<writ::MemHolder*>(nh);
    R r(this, h);
    return logos::compiler::ctfe::eval_expr(node, h, &r);
}

bool SemaChecker::type_has_inferred(TypeRef t) {
    if (!t) return false;
    if (t.kind() == LogosType::Kind::InferredType) return true;
    for (auto a : t.type_args()) if (type_has_inferred(a)) return true;
    for (auto e : t.tuple_elems()) if (type_has_inferred(e)) return true;
    if (t.elem() && type_has_inferred(t.elem())) return true;
    if (t.pointee() && type_has_inferred(t.pointee())) return true;
    return false;
}

bool SemaChecker::is_type_uninhabited(TypeRef t, int depth) {
    using K = LogosType::Kind;
    if (!t || depth > 8) return false;
    auto k = TypeRef(t).kind();
    if (k == K::Never) return true;
    // A reference/pointer to an uninhabited type is itself inhabited only
    // vacuously — but you still can't make one, so treat `&Never` etc. as
    // uninhabited too is UNSOUND (a ref is a pointer, constructable from a
    // dangling addr in unsafe). Rust treats `&!` as uninhabited; we stay
    // conservative and only mark value-carrying composites.
    if (k == K::Enum) {
        auto [pkg, esi] = enum_of(TypeRef(t));
        if (!esi) return false;
        if (esi->variants.empty()) return true;
        // Inhabited iff at least one variant is constructable (all its
        // payload types inhabited).
        for (auto& v : esi->variants) {
            bool v_uninhab = false;
            for (auto pt : v.payload_types)
                if (is_type_uninhabited(pt, depth + 1)) { v_uninhab = true; break; }
            if (!v_uninhab) return false;   // a constructable variant exists
        }
        return true;   // every variant has an uninhabited payload
    }
    if (k == K::Struct || k == K::ZonedStruct) {
        auto [pkg, ssi] = struct_of(TypeRef(t));
        if (!ssi) return false;
        for (auto& f : ssi->fields)
            if (is_type_uninhabited(f.type, depth + 1)) return true;
        return false;
    }
    if (k == K::Tuple) {
        for (auto e : TypeRef(t).tuple_elems())
            if (is_type_uninhabited(e, depth + 1)) return true;
        return false;
    }
    if (k == K::Array)
        return TypeRef(t).arr_size() > 0 &&
               is_type_uninhabited(TypeRef(t).elem(), depth + 1);
    return false;
}

TypeRef SemaChecker::fill_inferred_from_rhs(TypeRef ann, TypeRef rhs) {
    if (!ann) return rhs;
    // A named alias hole (see the generic-alias expansion): its first fill
    // binds it, every later position takes that binding.
    if (ann.kind() == LogosType::Kind::TypeVar && std::string_view(ann.type_var_name()).starts_with("?")) {
        std::string hn(ann.type_var_name());
        if (auto it = alias_hole_bind_.find(hn); it != alias_hole_bind_.end()) return it->second;
        TypeRef b = (!rhs || rhs.kind() == LogosType::Kind::Error) ? ann
                  : rhs.kind() == LogosType::Kind::IntLit ? prim(LogosType::Kind::I32)
                  : rhs.kind() == LogosType::Kind::FloatLit ? prim(LogosType::Kind::F64) : rhs;
        // Its regions are inference variables too, one per slot, the same in every
        // position the hole takes (the borrow checker ties a minted name repeated
        // in a binding's type): not the first fill's.
        if (b != ann) {
            std::unordered_set<std::string> rs;
            collect_param_regions_(b, rs);
            SemaLifetimeSubst ls;
            for (auto& r : rs) ls[r] = "";
            if (!ls.empty()) b = subst_type_sema(b, {}, ls);
            std::vector<std::string> regs;
            b = mint_type_lts_(b, regs);
        }
        alias_hole_bind_[hn] = b;
        return b;
    }
    if (ann.kind() == LogosType::Kind::InferredType) {
        if (!rhs || rhs.kind() == LogosType::Kind::Error) return ann;
        if (SemaChecker::is_lit_var_(rhs)) return rhs;   // `let x: _ = 3;` stays an inference variable
        if (rhs.kind() == LogosType::Kind::IntLit)   return prim(LogosType::Kind::I32);
        if (rhs.kind() == LogosType::Kind::FloatLit) return prim(LogosType::Kind::F64);
        return rhs;
    }
    if (!rhs) return ann;
    switch (ann.kind()) {
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct:
    case LogosType::Kind::Enum: {
        if (rhs.kind() != ann.kind()) return ann;
        if (ann.kind() == LogosType::Kind::Enum
                ? ann.enum_name() != rhs.enum_name()
                : ann.struct_name() != rhs.struct_name()) return ann;
        auto aa = ann.type_args();
        auto ra = rhs.type_args();
        if (aa.size() != ra.size() || aa.empty()) return ann;
        std::vector<TypeRef> new_args;
        bool changed = false;
        for (size_t i = 0; i < aa.size(); ++i) {
            auto na = fill_inferred_from_rhs(aa[i], ra[i]);
            changed |= (na != aa[i]);
            new_args.push_back(na);
        }
        if (!changed) return ann;
        LogosTypeBuilder nt;
        nt.kind = ann.kind();
        if (ann.kind() == LogosType::Kind::Enum) {
            nt.enum_name = ann.enum_name();
        } else {
            nt.struct_name = ann.struct_name();
        }
        nt.pkg_name = ann.pkg_name();
        nt.type_args = std::move(new_args);
        std::vector<std::string> lt_args;
        for (auto& lt : ann.lifetime_args()) lt_args.push_back(lt);
        nt.lifetime_args = std::move(lt_args);
        return pool_->alloc(std::move(nt));
    }
    case LogosType::Kind::Tuple: {
        if (rhs.kind() != LogosType::Kind::Tuple) return ann;
        auto ae = ann.tuple_elems();
        auto re = rhs.tuple_elems();
        if (ae.size() != re.size()) return ann;
        std::vector<TypeRef> new_elems;
        bool changed = false;
        for (size_t i = 0; i < ae.size(); ++i) {
            auto ne = fill_inferred_from_rhs(ae[i], re[i]);
            changed |= (ne != TypeRef(ae[i]));
            new_elems.push_back(ne);
        }
        if (!changed) return ann;
        LogosTypeBuilder nt;
        nt.kind = LogosType::Kind::Tuple;
        nt.tuple_elems = std::move(new_elems);
        return pool_->alloc(std::move(nt));
    }
    case LogosType::Kind::UnsizedSlice: {
        if (rhs.kind() != LogosType::Kind::UnsizedSlice || !ann.elem()) return ann;
        auto ne = fill_inferred_from_rhs(ann.elem(), rhs.elem());
        if (ne == TypeRef(ann.elem())) return ann;
        return make_unsized_slice_type(ne);
    }
    case LogosType::Kind::Array: {
        if (rhs.kind() != LogosType::Kind::Array || !ann.elem()) return ann;
        auto ne = fill_inferred_from_rhs(ann.elem(), rhs.elem());
        if (ne == TypeRef(ann.elem())) return ann;
        // A length is EITHER concrete OR a name, never both: carrying a stale
        // name next to a resolved size defeats every "is this bound?" check
        // downstream, including the one at code emission.
        if (ann.arr_size() > 0) return make_array(ne, ann.arr_size(), std::string());
        return make_array(ne, ann.arr_size(), std::string(ann.arr_size_var()));
    }
    case LogosType::Kind::Ref:
    case LogosType::Kind::MutRef: {
        if ((rhs.kind() != LogosType::Kind::Ref &&
             rhs.kind() != LogosType::Kind::MutRef) || !ann.pointee()) return ann;
        auto np = fill_inferred_from_rhs(ann.pointee(), rhs.pointee());
        if (np == TypeRef(ann.pointee())) return ann;
        return make_ref(ann.kind() == LogosType::Kind::MutRef, np);
    }
    case LogosType::Kind::Ptr: {
        if (rhs.kind() != LogosType::Kind::Ptr || !ann.pointee()) return ann;
        auto np = fill_inferred_from_rhs(ann.pointee(), rhs.pointee());
        if (np == TypeRef(ann.pointee())) return ann;
        return make_ptr(ann.mut_ptr(), np, ann.zoned_ptr());
    }
    default:
        return ann;
    }
}

TypeRef SemaChecker::subst_type_sema(TypeRef t, const SemaSubst& s,
                                               const SemaLifetimeSubst& ls) {
    if (!t) return t;
    switch (t.kind()) {
    case LogosType::Kind::ConstVar: {
        // const-length-overhaul: a deferred const-arg EXPRESSION rides a
        // postfix-encoded ConstVar name — evaluate it against the substitution
        // and fold to an IntLit (mirrors the mono side).
        std::string nm(t.type_var_name());
        if (nm.rfind(ARR_LEN_EXPR_PFX, 0) == 0) {
            auto v = eval_len_postfix(
                std::string_view(nm).substr(ARR_LEN_EXPR_PFX.size()),
                make_len_leaf_resolver(
                    [&](const std::string& p) -> TypeRef {
                        auto pit = s.find(p);
                        return pit != s.end() ? TypeRef(pit->second) : TypeRef(nullptr);
                    },
                    [&](TypeRef ct, const std::string& cn) {
                        return sema_assoc_const_value(ct, cn);
                    }));
            if (v) {
                LogosTypeBuilder lt; lt.kind = LogosType::Kind::IntLit; lt.const_val = *v;
                return pool_->alloc(std::move(lt));
            }
            return t;
        }
        auto it = s.find(nm);
        return (it != s.end()) ? TypeRef(it->second) : t;
    }
    case LogosType::Kind::TypeVar: {
        if (is_opaque_(t) && !t.type_args().empty()) {   // ADR 0041: the instance's arguments
            std::vector<TypeRef> args;
            bool changed = false;
            for (auto a : t.type_args()) { args.push_back(subst_type_sema(a, s, ls)); changed |= args.back() != a; }
            if (!changed) return t;
            auto r = make_opaque_(std::string(t.struct_name()), std::move(args));
            return r ? r : t;
        }
        auto it = s.find(std::string(t.type_var_name()));
        return (it != s.end()) ? TypeRef(it->second) : t;
    }
    case LogosType::Kind::Array: {
        auto elem = subst_type_sema(t.elem(), s, ls);
        // ONE implementation, shared with mono — see subst_arr_len. It also
        // evaluates a deferred const-length EXPRESSION (arr_size_var under
        // ARR_LEN_EXPR_PFX) against the substitution, folding it to a size —
        // including `C::CONST` assoc-const projections.
        auto r = subst_arr_len(
            t.arr_size(), t.arr_size_var(),
            [&](const std::string& n) -> TypeRef {
                auto it = s.find(n);
                return it != s.end() ? TypeRef(it->second) : TypeRef(nullptr);
            },
            [](const std::string&) { return std::pair<bool, uint64_t>{false, 0}; },
            [&](TypeRef ct, const std::string& cn) {
                return sema_assoc_const_value(ct, cn);
            });
        if (elem == t.elem() && r.size == t.arr_size() && r.symbolic == t.arr_size_var())
            return t;
        return make_array(elem, r.size, r.symbolic);
    }
    case LogosType::Kind::Ptr: {
        auto inner = subst_type_sema(t.pointee(), s, ls);
        // ADR 0028: each canonical form here is the RAW twin of the reference.
        if (TypeRef fat = raw_slice_ptr_(inner, t.mut_ptr())) return fat;
        // Phase 1B-14/15: `*const DstStruct` / `*mut DstStruct` → DstRef —
        // UNLESS the DST is #[self_describing], in which case a raw pointer
        // stays THIN (8B, meta recovered in-band at deref). ref-repr §6.
        // ADR 0055 D1: a pointer to a custom DST is `Ptr` of the struct instance.
        inner = dst_pointee_(inner);
        if (inner == t.pointee()) return t;
        return make_ptr(t.mut_ptr(), inner, t.zoned_ptr());   // F3: preserve *zoned
    }
    case LogosType::Kind::Ref:
    case LogosType::Kind::MutRef: {
        auto inner = subst_type_sema(t.pointee(), s, ls);
        std::string lt{t.lifetime()};
        if (!lt.empty()) { auto it = ls.find(lt); if (it != ls.end()) lt = it->second; }
        // `&[T]` stays Ref of `[T]` with its region (ADR 0055 D1).
        // Phase 1B-4: canonicalisation of UnsizedDyn → TraitObject.
        // ADR 0055 D1: `&D` / `&mut D` of a custom DST are `Ref` / `MutRef` of the struct instance.
        inner = dst_pointee_(inner);
        if (inner == t.pointee() && lt == t.lifetime()) return t;
        return make_ref(t.kind() == LogosType::Kind::MutRef, inner, lt);
    }
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct: {
        if (t.type_args().empty() && t.lifetime_args().empty()) return t;
        std::vector<TypeRef> new_args;
        bool changed = false;
        for (auto a : t.type_args()) {
            auto na = subst_type_sema(a, s, ls);
            changed |= (na != a);
            new_args.push_back(na);
        }
        std::vector<std::string> new_lt_args;
        bool lt_changed = false;
        for (auto& lt : t.lifetime_args()) {
            auto it = ls.find(lt);
            if (it != ls.end()) { new_lt_args.push_back(it->second); lt_changed = true; }
            else                  new_lt_args.push_back(lt);
        }
        if (!changed && !lt_changed) return t;
        LogosTypeBuilder nt;
        nt.kind = t.kind();
        nt.struct_name = t.struct_name();
        nt.pkg_name = t.pkg_name();  // preserve package qualification after substitution
        nt.type_args = std::move(new_args);
        nt.lifetime_args = std::move(new_lt_args);
        return pool_->alloc(std::move(nt));
    }
    case LogosType::Kind::Enum: {
        if (t.type_args().empty() && t.lifetime_args().empty()) return t;
        std::vector<TypeRef> new_args;
        bool changed = false;
        for (auto a : t.type_args()) {
            auto na = subst_type_sema(a, s, ls);
            changed |= (na != a);
            new_args.push_back(na);
        }
        std::vector<std::string> new_lt_args;
        bool lt_changed = false;
        for (auto& lt : t.lifetime_args()) {
            auto it = ls.find(lt);
            if (it != ls.end()) { new_lt_args.push_back(it->second); lt_changed = true; }
            else                  new_lt_args.push_back(lt);
        }
        if (!changed && !lt_changed) return t;
        LogosTypeBuilder nt;
        nt.kind = LogosType::Kind::Enum;
        nt.enum_name = t.enum_name();
        nt.pkg_name = t.pkg_name();  // preserve package qualification after substitution
        nt.type_args = std::move(new_args);
        nt.lifetime_args = std::move(new_lt_args);
        return pool_->alloc(std::move(nt));
    }
    case LogosType::Kind::Tuple: {
        // Variadic-tuple pack expansion: `(A...)` is represented as
        // `Tuple<[TypeVar(A)]>` (single-elem with a pack TypeVar).
        // When subst maps A to a concrete Tuple, splice its elements
        // in place of the pack — yielding the full concrete tuple.
        // Used by variadic-tuple impl dispatch (Phase 4 step 3).
        auto orig_elems = t.tuple_elems();
        if (orig_elems.size() == 1 && orig_elems[0] &&
            TypeRef(orig_elems[0]).kind() == LogosType::Kind::TypeVar) {
            std::string tv_name(TypeRef(orig_elems[0]).type_var_name());
            auto it = s.find(tv_name);
            if (it != s.end()) {
                TypeRef mapped(it->second);
                if (mapped.kind() == LogosType::Kind::Tuple) {
                    std::vector<TypeRef> new_elems;
                    for (auto e : mapped.tuple_elems())
                        new_elems.push_back(subst_type_sema(e, s, ls));
                    return make_tuple_type(std::move(new_elems));
                }
            }
        }
        std::vector<TypeRef> new_elems;
        bool changed = false;
        for (auto e : t.tuple_elems()) {
            auto ne = subst_type_sema(e, s, ls);
            changed |= (ne != e);
            new_elems.push_back(ne);
        }
        if (!changed) return t;
        return make_tuple_type(std::move(new_elems));
    }
    case LogosType::Kind::UnsizedSlice: {
        auto elem = subst_type_sema(t.elem(), s, ls);
        if (elem == t.elem()) return t;
        return make_unsized_slice_type(elem);
    }
    case LogosType::Kind::UnsizedDyn: {
        bool changed = false;
        auto sub_lt = [&](std::string& l) {
            if (auto it = l.empty() ? ls.end() : ls.find(l); it != ls.end() && it->second != l) { l = it->second; changed = true; }
        };
        auto b = t.to_builder();
        for (auto& a : b.type_args) { TypeRef na = subst_type_sema(a, s, ls); changed |= (na != a); a = na; }
        for (auto& g : b.gat_args) { TypeRef ng = subst_type_sema(g, s, ls); changed |= (ng != g); g = ng; }   // `dyn P<Out = T>`
        sub_lt(b.lifetime);   // the `+ 'b` bound (THE REGION SLOT)
        for (auto& l : b.lifetime_args) sub_lt(l);   // the trait's (`dyn Store<'a>`)
        return changed ? pool_->alloc(std::move(b)) : t;
    }
    case LogosType::Kind::Closure:
    case LogosType::Kind::FnItem:
    case LogosType::Kind::FnPtr: {
        std::vector<TypeRef> new_params;
        bool changed = false;
        for (auto p : t.closure_params()) {
            auto np = subst_type_sema(p, s, ls);
            changed |= (np != p);
            new_params.push_back(np);
        }
        auto new_ret = subst_type_sema(t.closure_ret(), s, ls);
        changed |= (new_ret != t.closure_ret());
        // ADR 0029 S2: THE CAPTURES SUBSTITUTE TOO, AND THEY ARE PART OF
        // `changed`. A closure's SIGNATURE is routinely free of the enclosing
        // generic's type vars while its ENV is not — `|| -> i32 { x }` inside
        // `fn f<T>(x: T)` — so deciding "nothing changed" from params/ret alone
        // would hand every instantiation the pre-substitution env, i.e. the
        // TypeVar, and the auto-trait walk would answer about `T` instead of
        // the argument it was instantiated at.
        std::vector<TypeRef> new_caps;
        for (auto c : t.closure_captures()) {
            auto nc = subst_type_sema(c, s, ls);
            changed |= (nc != c);
            new_caps.push_back(nc);
        }
        if (t.kind() == LogosType::Kind::Closure || t.kind() == LogosType::Kind::FnItem)   // ADR 0053 N5, N3
            for (auto a : t.type_args()) changed |= (subst_type_sema(a, s, ls) != a);
        if (!changed) return t;

        LogosTypeBuilder nt;
        nt.kind = t.kind();  // preserve Closure vs FnPtr vs FnItem
        nt.closure_params = std::move(new_params);
        nt.closure_ret = new_ret;
        if (t.kind() == LogosType::Kind::Closure)
            nt.closure_captures = std::move(new_caps);
        if (t.kind() == LogosType::Kind::Closure) {   // a synthesised signature keeps its family / owning kind / slot
            nt.struct_name = std::string(t.struct_name());   // a literal its def-path (ADR 0053 D3)
            for (auto a : t.type_args()) nt.type_args.push_back(subst_type_sema(a, s, ls));   // N5
            nt.trait_name = std::string(t.trait_name());
            nt.const_val = t.const_val();
            nt.lifetime = std::string(t.lifetime());
        }
        // A fn POINTER keeps its `unsafe` (mut_ptr), ABI tag (struct_name) and C-variadic mark (enum_name) across
        // substitution, as fpv_fn_ does: `step: unsafe fn(*mut u8, K) -> K` at K = u32 was rebuilt as a safe
        // `fn(*mut u8, u32) -> u32` and refused the `unsafe fn` item passed to it.
        if (t.kind() == LogosType::Kind::FnPtr) {
            nt.struct_name = std::string(t.struct_name());
            nt.enum_name = std::string(t.enum_name());
            nt.mut_ptr = t.mut_ptr();
        }
        // logos-core 1.4: FnItem identity rides in struct_name + type_args;
        // preserve both across substitution.
        if (t.kind() == LogosType::Kind::FnItem) {
            nt.struct_name = std::string(t.struct_name());
            nt.mut_ptr = t.mut_ptr();
            nt.enum_name = std::string(t.enum_name());
            for (auto a : t.type_args()) {
                auto na = subst_type_sema(a, s, ls);
                nt.type_args.push_back(na);
            }
        }
        return pool_->alloc(std::move(nt));
    }
    case LogosType::Kind::CfgSlotType: {
        // Substitute the cfg-typevar binding; if it now resolves to a
        // concrete WStaticLit, walk the registered LIR mirror via the
        // encoded path (assoc_type_name) and return the resolved TypeRef.
        std::string cfg_name(t.type_var_name());
        std::string path_enc(t.assoc_type_name());
        auto it = s.find(cfg_name);
        if (it == s.end()) return t;
        TypeRef cfg = TypeRef(it->second);
        cfg = subst_type_sema(cfg, s, ls);
        if (!cfg || TypeRef(cfg).kind() != LogosType::Kind::WStaticLit) return t;
        if (!cur_prog_) return t;
        uint64_t hash = (uint64_t)cfg.const_val().value_or(0);
        auto rav = cur_prog_->wstatic_registry_.get(std::to_string(hash));
        if (rav.is_null()) return t;
        lir_view::ExprRef eref(cur_prog_->type_pool.arena(), rav);
        if (eref.addr() == nullptr) return t;
        if (eref.kind() != lir_schema::expr::Code::WritLit) return t;
        // Decode path.
        struct Step { char kind; std::string name; int64_t index; };
        std::vector<Step> steps;
        {
            size_t p = 0;
            while (p < path_enc.size()) {
                Step st{};
                st.kind = path_enc[p++];
                size_t e = path_enc.find('\x1F', p);
                if (e == std::string::npos) e = path_enc.size();
                std::string payload = path_enc.substr(p, e - p);
                if (st.kind == 'F') st.name = std::move(payload);
                else st.index = std::stoll(payload);
                steps.push_back(std::move(st));
                p = e + 1;
            }
        }
        lir_view::WritValRef cur = lir_view::EWritLitView{eref}.root();
        for (auto& st : steps) {
            using K = lir_schema::writ_val::Code;
            bool found = false;
            if (st.kind == 'F' || st.kind == 'I') {
                if (cur.kind() != K::Map) return t;
                auto map = lir_view::WVMapView{cur};
                if (st.kind == 'F' && !map.int_keyed()) {
                    for (uint64_t i = 0, n = map.size(); i < n; ++i)
                        if (map.str_key(i) == st.name) { cur = map.value(i); found = true; break; }
                } else if (st.kind == 'I' && map.int_keyed()) {
                    for (uint64_t i = 0, n = map.size(); i < n; ++i)
                        if (map.int_key(i) == st.index) { cur = map.value(i); found = true; break; }
                }
            } else if (st.kind == 'A') {
                if (cur.kind() != K::Array) return t;
                auto arr = lir_view::WVArrayView{cur};
                if ((uint64_t)st.index >= arr.size()) return t;
                cur = arr.elem((uint64_t)st.index);
                found = true;
            }
            if (!found) return t;
        }
        if (cur.kind() == lir_schema::writ_val::Code::Type) {
            if (TypeRef r = lir_view::WVTypeView{cur}.type(pool_->impl())) return r;   // ADR 0060 D1
            std::string tname(lir_view::WVTypeView{cur}.name());
            if (auto resolved = const_cast<SemaChecker*>(this)->try_resolve_as_known_type(tname))
                return resolved;
        }
        return t;
    }
    case LogosType::Kind::AssocType: {
        // Substitute the base type first.
        auto subbed_base = subst_type_sema(t.assoc_base(), s, ls);
        
        // Try resolving: if base is substituted to a concrete type, look up impl.
        TypeRef concrete = nullptr;
        if (subbed_base && TypeRef(subbed_base).kind() != LogosType::Kind::TypeVar && TypeRef(subbed_base).kind() != LogosType::Kind::ConstVar) {
            concrete = subbed_base;
        } else if (subbed_base && TypeRef(subbed_base).kind() == LogosType::Kind::TypeVar) {
             // Even if it's a typevar, perhaps it is a known concrete name like "i32" (though unlikely for TypeVar)
             // actually if it's still a typevar, we can't resolve it yet.
        }
        // If still unresolved, try looking up the *substituted* base typevar by name.
        // Using the original base (often "Self") here can over-resolve in generic contexts
        // where Self was already substituted to another typevar (e.g. T).
        // SPECULATIVE: the base is a type parameter (`X::Item` of a `struct S<X>`), and
        // its name may be a type's in the scope this runs from — two imported `X`s
        // made that lookup report "`X` is ambiguous (E0659)" against a user's file for
        // a stdlib struct's parameter. A lookup that reports anything resolves nothing.
        if (!concrete && subbed_base && TypeRef(subbed_base).kind() == LogosType::Kind::TypeVar) {
            auto* self = const_cast<SemaChecker*>(this);
            const size_t ndiag = self->result_.diags.size();
            TypeRef looked = self->lookup_type_by_name(TypeRef(subbed_base).type_var_name());
            if (self->result_.diags.size() != ndiag) { self->result_.diags.resize(ndiag); looked = nullptr; }
            if (looked && TypeRef(looked).kind() != LogosType::Kind::TypeVar &&
                TypeRef(looked).kind() != LogosType::Kind::ConstVar)
                concrete = looked;
        }

        // Substitute gat_args as well
        std::vector<TypeRef> subbed_gat_args;
        bool gat_changed = false;
        for (auto ga : t.gat_args()) {
            auto nga = subst_type_sema(ga, s, ls);
            gat_changed |= (nga != ga);
            subbed_gat_args.push_back(nga);
        }
        // ... and the trait's arguments (Rust's `<T as Trait<A>>::Item`).
        std::vector<TypeRef> subbed_targs;
        bool targs_changed = false;
        for (auto ta : t.type_args()) {
            auto nta = ta ? subst_type_sema(ta, s, ls) : ta;
            targs_changed |= (nta != ta);
            subbed_targs.push_back(nta);
        }
        // ADR 0030 S9 row 5: the item of the impl C-OBL selects — for a
        // concrete base, or a type parameter whose bounds a blanket impl
        // answers (`K::ViewInStore` under `K: PodRef`); a generic associated
        // type at its own arguments.
        if (!concrete && subbed_gat_args.empty())
            if (TypeRef fixed = const_cast<SemaChecker*>(this)->param_assoc_eq_(
                    subbed_base, strip_trait_targ_suffix(std::string(t.trait_name())), t.assoc_type_name(),
                    subbed_targs))
                return fixed;
        // `<dyn P<Out = T>>::Out`: the object's binding.
        if (TypeRef db = const_cast<SemaChecker*>(this)->dyn_bound_assoc_(concrete ? concrete : subbed_base,
                                                                          t.assoc_type_name()))
            return db;
        // B88: substitute GAT lifetime args.
        std::vector<std::string> subbed_lt_args;
        bool lt_changed = false;
        for (auto& lt : t.lifetime_args()) {
            auto it = ls.find(lt);
            if (it != ls.end()) { subbed_lt_args.push_back(it->second); lt_changed = true; }
            else                  subbed_lt_args.push_back(lt);
        }
        {
            TypeRef pbase = concrete ? concrete : subbed_base;
            std::string bare_tn = strip_trait_targ_suffix(std::string(t.trait_name()));
            std::string tid = t.pkg_name().empty() ? bare_tn : std::string(t.pkg_name()) + "::" + bare_tn;
            // The item's own lifetime parameters become the projection's arguments
            // (`Self::Batch<'_>` at `type Batch<'a> = &'a [T]` is `&'_ [T]`).
            if (pbase && (concrete || TypeRef(pbase).kind() == LogosType::Kind::TypeVar))
                if (TypeRef r = const_cast<SemaChecker*>(this)->project_assoc_(tid, pbase, subbed_targs,
                                                                             t.assoc_type_name(), subbed_gat_args,
                                                                             subbed_lt_args))
                    return subst_type_sema(r, {});
        }
        if (subbed_base != t.assoc_base() || gat_changed || lt_changed || targs_changed) {
            LogosTypeBuilder nt = t.to_builder();
            nt.assoc_base    = subbed_base;
            nt.gat_args      = std::move(subbed_gat_args);
            nt.lifetime_args = std::move(subbed_lt_args);
            nt.type_args     = std::move(subbed_targs);
            TypeRef r = pool_->alloc(std::move(nt));
            // `Self::Item` at Self = `X::IntoIter`: the item bound of
            // `IntoIter` answers it (`X::Item`).
            if (subbed_base && TypeRef(subbed_base).kind() == LogosType::Kind::AssocType)
                return normalize_assoc_eq(r);
            return r;
        }
        return t;
    }
    default: return t;
    }
}

// The traits a parameter list names for each parameter, visible to the
// projection lookup (current_type_bounds_) while the list is read; restored
// when the scope ends.
void SemaChecker::BoundNamesScope::add(const std::string& name, std::vector<TraitBound> names) {
    if (names.empty()) return;
    auto it = sc.current_type_bounds_.find(name);
    saved.emplace_back(name, it == sc.current_type_bounds_.end()
                                 ? std::nullopt : std::optional<std::vector<TraitBound>>(it->second));
    auto& slot = sc.current_type_bounds_[name];
    slot.insert(slot.end(), names.begin(), names.end());
}
void SemaChecker::BoundNamesScope::add(const std::string& name, TinyMapView bounded) {
    std::vector<TraitBound> names;
    if (bounded.has_key(la::ITEMS)) {
        auto bounds = sc.arr_of(bounded.get(la::ITEMS.code));
        for (uint64_t b = 0; b < bounds.size(); ++b) {
            auto bnode = sc.map_of(bounds.get(b));
            if (sc.code_of(bnode) != la::TRAIT_BOUND) continue;
            TraitBound tb;
            tb.trait_name = sc.trait_slot_name_(bnode);
            names.push_back(std::move(tb));
        }
    }
    add(name, std::move(names));
}
SemaChecker::BoundNamesScope::~BoundNamesScope() {
    for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
        if (it->second) sc.current_type_bounds_[it->first] = *it->second;
        else sc.current_type_bounds_.erase(it->first);
    }
}

// `T: Tr<Name = X>` in scope fixes the projection: `<T as Tr>::Name` is X
// (Rust normalizes a projection by the bounds in scope). `trait` empty: any
// bound of T naming `Name`. Null when no bound fixes it.
TypeRef SemaChecker::param_assoc_eq_(TypeRef base, std::string_view trait, std::string_view name,
                                     const std::vector<TypeRef>& targs) {
    if (!base || TypeRef(base).kind() != LogosType::Kind::TypeVar) return {};
    // KEY-IDENTITY: a type-parameter name of the signature being checked, as the rows beside it.
    auto bit = current_type_bounds_.find(std::string(TypeRef(base).type_var_name()));
    if (bit == current_type_bounds_.end()) return {};
    auto last = [](std::string_view s) {
        if (auto p = s.rfind(':'); p != std::string_view::npos) s.remove_prefix(p + 1);
        return s;
    };
    // A projection naming the trait's arguments (`<T as Mix<bool>>::Out`) is answered by the
    // bound at those arguments when `T` carries several of one trait (`T: Mix<i64, Out = i64>
    // + Mix<bool, Out = bool>`); with none at them, by the first, as before.
    auto at_args = [&](const TraitBound& b) {
        if (targs.empty() || b.type_args.size() != targs.size()) return false;
        for (size_t i = 0; i < targs.size(); ++i)
            if (!targs[i] || !b.type_args[i] ||
                type_str_regions_erased(targs[i]) != type_str_regions_erased(b.type_args[i])) return false;
        return true;
    };
    for (int pass = targs.empty() ? 1 : 0; pass < 2; ++pass)
        for (auto& b : bit->second) {
            if (!trait.empty() && last(b.trait_name) != last(trait)) continue;
            if (pass == 0 && !at_args(b)) continue;
            for (auto& [n, ty] : b.assoc_eqs)
                if (n == name && ty) return ty;
        }
    return {};
}

// ── Type resolution ──────────────────────────────────────────────────────────

// `<type:mycanonkey.KS>`: no generic args, so the grammar reads a CFG path (CFG_SLOT_TYPE). When the head is
// no type parameter and names no WritStatic alias and every step is a field, it is the qualified type path of
// ADR 0060 Q5: the type, or null (`pkg`/`name` then say what was looked for; empty when it is no such path).
// Every reader of a slot asks this, so `<type:pkg.Name>` is one slot to the packer, the hash and the lowering.
TypeRef SemaChecker::qualified_slot_type_(TinyMapView node, std::string* pkg_out, std::string* name_out) {
    if (code_of(node) != la::CFG_SLOT_TYPE || !node.has_key(la::NAME) || !node.has_key(la::ITEMS)) return nullptr;
    const std::string head(str_of(node.get(la::NAME.code)));
    if (current_type_params_.count(head)) return nullptr;
    if (TypeRef h = try_resolve_as_known_type(head); h && h.kind() == LogosType::Kind::WStaticLit) return nullptr;
    auto items = arr_of(node.get(la::ITEMS.code));
    if (items.size() == 0) return nullptr;
    std::string pkg = head, name;
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto st = map_of(items.get(i));
        if (st.has_key(la::OP)) {
            auto opv = st.get(la::OP.code);
            if (opv.is_value() && !opv.is_pointer() && opv.as_value<int32_t>() != 0) return nullptr;
        }
        std::string seg(str_of(st.get(la::NAME.code)));
        if (i + 1 < items.size()) pkg += "." + seg; else name = std::move(seg);
    }
    if (pkg_out) *pkg_out = pkg;
    if (name_out) *name_out = name;
    if (!defs_.find(DefNs::Type, pkg, name) && !reexported_(pkg, name, DefNs::Type)) return nullptr;
    std::optional<TypePin> pin;
    std::string n = name;
    if (auto hp = type_head_pkg_(n, pkg)) pin.emplace(this, n, *hp);
    return try_resolve_as_known_type(n);
}

TypeRef SemaChecker::resolve_type_cfg_slot(TinyMapView node) {
    int32_t tc = code_of(node); (void)tc;
    // <type:CFG.path> — extract a type from a WritStatic-typed binding
    // through an arbitrary path of field/index steps. Each step is an
    // AST item with OP discriminator (0=field_str, 1=field_int,
    // 2=array_idx). Two resolution paths:
    //   • CFG is a const-generic type-param of the enclosing item.
    //     Defer; mono_subst resolves once the param is bound.
    //   • CFG is a type alias to an WStaticLit (`pub type Cfg = @{…};`).
    //     Resolve eagerly by walking the registered LIR mirror.
    //
    // The path is encoded into assoc_type_name (string-typed slot we
    // already reuse on CfgSlotType) using a delimited form:
    //   "F<name>\x1F" | "I<int>\x1F" | "A<int>\x1F"  (one per step)
    // Decoded by mono_subst at concretisation time.
    auto cfg_name = std::string(str_of(node.get(la::NAME.code)));
    bool is_typeparam = current_type_params_.count(cfg_name) > 0;

    // B-ty-06: when CFG is a generic type-param, it must be a const-
    // generic of WritStatic kind for cfg_slot extraction to make
    // sense.  Inspect current_type_params_[cfg_name] — for const params
    // push_type_params stores a ConstVar whose pointee is const_type.
    if (is_typeparam) {
        auto it = current_type_params_.find(cfg_name);
        if (it != current_type_params_.end()) {
            TypeRef tv = it->second;
            bool ok = TypeRef(tv).kind() == LogosType::Kind::ConstVar &&
                      TypeRef(tv).pointee() &&
                      TypeRef(TypeRef(tv).pointee()).kind() == LogosType::Kind::Struct &&
                      TypeRef(TypeRef(tv).pointee()).struct_name() == "WritStatic";
            if (!ok) {
                error(std::format(
                    "'<type:{0}.…>': type-param '{0}' must be declared "
                    "as 'const {0}: WritStatic' for cfg_slot extraction",
                    cfg_name));
            }
        }
    }

    // Read path steps from ITEMS array.
    struct Step {
        int kind;          // 0=field_str, 1=field_int, 2=array_idx
        std::string name;  // for kind=0
        int64_t  index;    // for kind=1, 2
    };
    std::vector<Step> steps;
    if (node.has_key(la::ITEMS)) {
        auto items_av = node.get(la::ITEMS.code);
        if (!items_av.is_null()) {
            auto items = arr_of(items_av);
            for (uint64_t i = 0; i < items.size(); ++i) {
                auto step_node = map_of(items.get(i));
                Step s{};
                if (step_node.has_key(la::OP)) {
                    auto opv = step_node.get(la::OP.code);
                    if (opv.is_value() && !opv.is_pointer())
                        s.kind = (int)opv.as_value<int32_t>();
                }
                if (s.kind == 0) {
                    s.name = std::string(str_of(step_node.get(la::NAME.code)));
                } else {
                    // INTEGER token comes through as a string (peg lexer).
                    if (step_node.has_key(la::INDEX)) {
                        auto sv = str_of(step_node.get(la::INDEX.code));
                        s.index = parse_int_literal(sv);
                    }
                }
                steps.push_back(std::move(s));
            }
        }
    }
    if (steps.empty()) {
        error("<type:CFG.path>: empty path");
        return error_t();
    }

    // Encode path for deferred resolution.
    auto encode = [&] {
        std::string r;
        for (auto& s : steps) {
            if (s.kind == 0) { r += 'F'; r += s.name; }
            else if (s.kind == 1) { r += 'I'; r += std::to_string(s.index); }
            else { r += 'A'; r += std::to_string(s.index); }
            r += '\x1F';
        }
        return r;
    };

    if (!is_typeparam) {
        // Eager resolution against an WStaticLit alias.
        TypeRef cfg_t = try_resolve_as_known_type(cfg_name);
        if (cfg_t && TypeRef(cfg_t).kind() == LogosType::Kind::WStaticLit && cur_prog_) {
            uint64_t hash = (uint64_t)cfg_t.const_val().value_or(0);
            auto rav = cur_prog_->wstatic_registry_.get(std::to_string(hash));
            lir_view::ExprRef eref(cur_prog_->type_pool.arena(), rav);
            if (!rav.is_null() && eref.addr() != nullptr) {
                if (eref.kind() == lir_schema::expr::Code::WritLit) {
                    // Walk path through the Writ value.
                    lir_view::WritValRef cur = lir_view::EWritLitView{eref}.root();
                    bool ok = true;
                    for (auto& s : steps) {
                        using K = lir_schema::writ_val::Code;
                        if (s.kind == 0 || s.kind == 1) {
                            if (cur.kind() != K::Map) { ok = false; break; }
                            auto map = lir_view::WVMapView{cur};
                            bool found = false;
                            if (s.kind == 0 && !map.int_keyed()) {
                                for (uint64_t i = 0, n = map.size(); i < n; ++i)
                                    if (map.str_key(i) == s.name) {
                                        cur = map.value(i); found = true; break;
                                    }
                            } else if (s.kind == 1 && map.int_keyed()) {
                                for (uint64_t i = 0, n = map.size(); i < n; ++i)
                                    if (map.int_key(i) == s.index) {
                                        cur = map.value(i); found = true; break;
                                    }
                            }
                            if (!found) { ok = false; break; }
                        } else { // s.kind == 2 — array
                            if (cur.kind() != K::Array) { ok = false; break; }
                            auto arr = lir_view::WVArrayView{cur};
                            if ((uint64_t)s.index >= arr.size()) { ok = false; break; }
                            cur = arr.elem((uint64_t)s.index);
                        }
                    }
                    if (ok && cur.kind() == lir_schema::writ_val::Code::Type) {
                        if (TypeRef r = lir_view::WVTypeView{cur}.type(pool_->impl())) return r;   // ADR 0060 D1
                        std::string tname(lir_view::WVTypeView{cur}.name());
                        if (auto resolved = try_resolve_as_known_type(tname))
                            return resolved;
                    }
                }
            }
        }
    }
    if (!is_typeparam) {
        std::string pkg, name;
        if (TypeRef r = qualified_slot_type_(node, &pkg, &name)) return r;
        if (!name.empty() && !try_resolve_as_known_type(cfg_name)) {
            error(std::format("<type:{0}.{1}>: no type `{1}` in package `{0}`, and `{2}` is no WritStatic alias (E0412)",
                              pkg, name, cfg_name));
            return error_t();
        }
    }
    LogosTypeBuilder t;
    t.kind = LogosType::Kind::CfgSlotType;
    t.type_var_name = cfg_name;       // CFG ident
    t.assoc_type_name = encode();     // encoded path
    return pool_->alloc(std::move(t));
}

static bool contains_typevar_sema(TypeRef t);  // fwd (defined below)
TypeRef SemaChecker::resolve_type_assoc_ref(TinyMapView node) {
    int32_t tc = code_of(node); (void)tc;
    // `pkg::Type<..>` (`logos.lang.rc::Weak<T>`): the receiver names a PACKAGE that holds the type — the
    // spelling a qualified item has in an expression (`logos.lang.cmp::Reverse(7)`), and Rust's path.
    if (!node.has_key(la::NAME)) {
        auto recv = map_of(node.get(la::RECEIVER.code));
        if (!recv.is_null() && code_of(recv) == la::TYPE_REF && recv.has_key(la::QUAL_PARTS) &&
            !recv.has_key(la::TYPE_PARAMS) && !recv.has_key(la::ITEMS)) {
            const std::string pkg = std::string(str_of(recv.get(la::NAME.code))) + qual_suffix_(recv);
            std::string head(str_of(node.get(la::FIELD.code)));
            // The receiver is a package when it names no type (`logos.lang.rc` is not a type `rc` of
            // `logos.lang`); then a missing item is E0412 in THAT package, not a cascade off `rc`.
            const std::string first(str_of(recv.get(la::NAME.code)));
            const std::string rpre = qual_prefix_(first, recv);
            const std::string rlast = pkg.substr(pkg.rfind('.') + 1);
            const bool recv_is_type = defs_.find(DefNs::Type, rpre, rlast) || reexported_(rpre, rlast, DefNs::Type);
            if (defs_.find(DefNs::Type, pkg, head) || reexported_(pkg, head, DefNs::Type) || !recv_is_type) {
                if (!defs_.find(DefNs::Type, pkg, head) && !reexported_(pkg, head, DefNs::Type)) {
                    type_head_pkg_(head, pkg);   // E0412: cannot find type `head` in package `pkg`
                    return error_t();
                }
                const std::string at = type_head_pkg_(head, pkg).value_or(pkg);   // a `pub use` re-export's home
                TypePin pin(this, head, at);
                auto tpav = node.has_key(la::TYPE_PARAMS) ? node.get(la::TYPE_PARAMS.code) : writ::AnyVal{};
                return resolve_type_generic_inst(tpav.is_null() ? node : map_of(tpav), head);
            }
        }
    }
    // base::Item or base::Item<A,B> — associated type reference (plain or GAT)
    auto base_type = resolve_type(map_of(node.get(la::RECEIVER.code)));
    auto assoc      = std::string(str_of(node.get(la::FIELD.code)));  // "Item"
    // Read GAT type args if present (e.g. T::Item<i32>)
    std::vector<TypeRef> gat_args;
    // B88: GAT lifetime args (e.g. T::Item<'a>) — separate from gat_args
    // (which holds type-position args) so they can be matched against
    // the trait's GAT lt-params at use-site validation.
    std::vector<std::string> gat_lt_args;
    if (node.has_key(la::TYPE_PARAMS)) {
        auto tpav = node.get(la::TYPE_PARAMS.code);
        if (!tpav.is_null()) {
            auto tplist = map_of(tpav);
            if (tplist.has_key(la::ITEMS)) {
                auto items = arr_of(tplist.get(la::ITEMS.code));
                for (uint64_t i = 0; i < items.size(); ++i) {
                    auto item = map_of(items.get(i));
                    if (code_of(item) == la::LIFETIME_PARAM) {
                        auto name_av = item.get(la::NAME.code);
                        if (!name_av.is_null()) {
                            std::string lt(str_of(name_av));
                            gat_lt_args.push_back(std::move(lt));
                        }
                        continue;
                    }
                    gat_args.push_back(resolve_type(item));
                }
            }
        }
    }
    std::string trait_for_assoc;
    // #438: the package of the trait the arms below pick. Set where the pick is
    // NOT a written name (the cfg-slot arm chooses among same-named traits), so
    // the projection's identity is the trait that was chosen, not whatever the
    // name resolves to here.
    std::string trait_pkg_for_assoc;
    // G156-1: the trait's concrete type-args at this projection site (from the
    // type-var bound or the current impl). Used to disambiguate two
    // `Trait<T>` impls for one type (each declaring the same assoc type).
    std::vector<TypeRef> trait_args_for_assoc;

    // Fully-qualified projection `<T as Trait<Args>>::Assoc` — the grammar
    // records the trait type in NAME (qualified_assoc_type). Seed the trait
    // directly instead of re-discovering it from bounds/impls: the explicit
    // form must work even when NO impl exists yet (BTFL 8b: naming the
    // metaclass Handle `<typeof(Ctr) as CtrFamily<S>>::Handle` before the
    // factory drain lands the impl — the projection then defers to mono).
    if (node.has_key(la::NAME)) {
        auto tnode = map_of(node.get(la::NAME.code));
        if (!tnode.is_null() && tnode.has_key(la::NAME)) {
            std::string qtrait(str_of(tnode.get(la::NAME.code)));
            auto* tit = find_trait_iter_scoped(qtrait);
            if (tit) {
                bool declares = false;
                for (auto& at : tit->assoc_types)
                    if (at.name == assoc) { declares = true; break; }
                // Collect-order tolerance: pass-1 (aliases/consts) runs
                // BEFORE pass-2 fills trait bodies, so an explicit
                // `<X as Trait>::Assoc` met at alias-collect time may see
                // only the pass-0 PLACEHOLDER (empty assoc_types). The
                // qualifier is explicit — trust it and defer; a bogus assoc
                // name still fails at impl resolution.
                if (declares || tit->predeclared) {
                    trait_for_assoc = qtrait;
                    if (tnode.has_key(la::TYPE_PARAMS)) {
                        auto tplist = map_of(tnode.get(la::TYPE_PARAMS.code));
                        if (!tplist.is_null() && tplist.has_key(la::ITEMS)) {
                            auto items = arr_of(tplist.get(la::ITEMS.code));
                            for (uint64_t i = 0; i < items.size(); ++i)
                                trait_args_for_assoc.push_back(
                                    resolve_type_arg_(map_of(items.get(i))));
                        }
                    }
                }
            }
        }
    }

    if (!trait_for_assoc.empty()) {
        // explicit trait already seeded — skip discovery
    } else if (TypeRef(base_type).kind() == LogosType::Kind::TypeVar) {
        auto tp_name = TypeRef(base_type).type_var_name();
        if (tp_name == "Self" && !current_trait_name_.empty()) {
            trait_for_assoc = current_trait_name_;
            // Inside `trait Tr<T>`, `Self::Item` is `<Self as Tr<T>>::Item`.
            for (auto& tp : current_trait_tparams_) {
                auto pit = current_type_params_.find(tp);
                if (pit == current_type_params_.end() || !pit->second) { trait_args_for_assoc.clear(); break; }
                trait_args_for_assoc.push_back(pit->second);
            }
            // An item a supertrait declares (`trait DoubleEndedIterator:
            // Iterator` naming `Self::Item`) is that supertrait's projection.
            if (auto* own = find_trait_iter_scoped(current_trait_name_)) {
                bool declares = false;
                for (auto& at : own->assoc_types) if (at.name == assoc) declares = true;
                if (!declares) {
                    std::vector<std::pair<const SemaTraitInfo*, std::vector<TypeRef>>> work{{own, trait_args_for_assoc}};
                    StrSet seen;
                    for (size_t wi = 0; wi < work.size() && !declares; ++wi) {
                        for (auto& sup : work[wi].first->supertraits) {
                            auto* st = find_trait_iter_scoped(sup.trait_name);
                            if (!st || !seen.insert(trait_path(*st)).second) continue;
                            for (auto& at : st->assoc_types)
                                if (at.name == assoc) {
                                    trait_for_assoc = sup.trait_name;
                                    trait_args_for_assoc = sup.type_args;
                                    declares = true;
                                    break;
                                }
                            if (declares) break;
                            work.push_back({st, sup.type_args});
                        }
                    }
                }
            }
        } else {
            auto bit = current_type_bounds_.find(tp_name);
            if (gat_args.empty())
                if (TypeRef fixed = param_assoc_eq_(base_type, {}, assoc)) return fixed;
            if (bit != current_type_bounds_.end()) {
                // Walk each bound trait AND its supertrait chain to find
                // the assoc type. A `Container: Datatype` bound pulls in
                // Datatype's `View` through the supertrait edge.
                std::vector<std::string> worklist;
                std::vector<std::vector<TypeRef>> worklist_args;  // parallel: bound's trait args
                StrSet seen;
                for (auto& b : bit->second) {
                    worklist.push_back(b.trait_name);
                    worklist_args.push_back(b.type_args);
                }
                while (!worklist.empty() && trait_for_assoc.empty()) {
                    std::string tn = std::move(worklist.back());
                    worklist.pop_back();
                    std::vector<TypeRef> targs = std::move(worklist_args.back());
                    worklist_args.pop_back();
                    if (!seen.insert(tn).second) continue;
                    auto* tit = find_trait_iter_scoped(tn);
                    if (!tit) continue;
                    for (auto& at : tit->assoc_types) {
                        if (at.name == assoc) {
                            trait_for_assoc = tn;
                            trait_args_for_assoc = targs;
                            break;
                        }
                    }
                    if (!trait_for_assoc.empty()) break;
                    for (auto& sup : tit->supertraits) {
                        worklist.push_back(sup.trait_name);
                        worklist_args.push_back(sup.type_args);
                    }
                }
            }
        }
    } else if (TypeRef(base_type).kind() == LogosType::Kind::CfgSlotType) {
        // CfgSlotType base — the type is not known until mono substitutes the
        // CFG, so there is no bound to read the trait off. The assoc NAME is
        // all there is, and it does not name a trait: `Item` is declared by
        // Iterator and by anything else that chose the word.
        //
        // #438: this used to take the first trait in registry order — a hash
        // order before the registry was keyed by DefId, declaration order
        // after, and arbitrary either way. It now prefers what the file could
        // have MEANT: a trait in scope here (own package, then an import, then
        // the prelude), and only falls back to the first declaring trait when
        // none of the candidates is in scope. A single candidate is taken
        // whether it is in scope or not, so the unambiguous case never changes.
        // Mono's subst_type for AssocType resolves the projection through
        // concrete_impls_ / blanket_impls_ once the base becomes concrete, so a
        // wrong pick here shows up there as an unresolved projection.
        const SemaTraitInfo* only_decl = nullptr;
        size_t n_decl = 0;
        for (auto& [tdef, tinfo] : traits_) {
            for (auto& at : tinfo.assoc_types) {
                if (at.name != assoc) continue;
                ++n_decl;
                if (!only_decl) only_decl = &tinfo;
                break;
            }
        }
        const SemaTraitInfo* pick = only_decl;
        if (n_decl > 1) {
            auto in_scope_with_assoc = [&](std::string_view pkg) -> const SemaTraitInfo* {
                for (auto& [tdef, tinfo] : traits_) {
                    if (tinfo.package != pkg) continue;
                    for (auto& at : tinfo.assoc_types)
                        if (at.name == assoc) return &tinfo;
                }
                return nullptr;
            };
            const SemaTraitInfo* scoped = in_scope_with_assoc(cur_package_);
            if (!scoped)
                for (auto& pkg : effective_import_pkgs())
                    if ((scoped = in_scope_with_assoc(pkg))) break;
            if (scoped) pick = scoped;
        }
        if (pick) {
            // ⚠ The projection carries the trait as a NAME, and the other arms
            // fill it from a bound's written spelling, so this arm uses the
            // same form; the package rides beside it.
            trait_for_assoc     = pick->name;
            trait_pkg_for_assoc = pick->package;
        }
    } else if (TypeRef(base_type).kind() == LogosType::Kind::AssocType) {
        // T::A::B — search bounds of the associated type itself if we had them,
        // but currently we only store trait_name for the assoc type.
        // We'll search the trait indicated by base_type's own resolution.
        auto* tit = find_trait_iter_scoped(TypeRef(base_type).trait_name());
        if (tit) {
            // This is slightly wrong: T::A might be bound to traits OTHER than the one it's defined in.
            // But our current system doesn't support "type Item: Bound;".
            // So we look in the trait that owns the associated type.
        }
        // Fallback: check all traits implemented by the concrete type if base is already concrete,
        // or just error if we can't find it.
    }

    // Phase 6: check the current impl's trait first. When `Self::Item<X>`
    // appears inside an impl method body (or signature), `Self` resolves
    // to the impl's target type (concrete struct, not TypeVar), and the
    // impl itself isn't yet in impls_ when collect_impl is still walking
    // method signatures. Look up the assoc-type definition on the
    // impl's trait directly.
    if (trait_for_assoc.empty() && !current_impl_trait_name_.empty()) {
        auto* tit = find_trait_iter_scoped(current_impl_trait_name_);
        if (tit) {
            for (auto& at : tit->assoc_types) {
                if (at.name == assoc) {
                    trait_for_assoc = current_impl_trait_name_;
                    // G156-1: inside `impl Trait<Args> for C`, `Self::Assoc`
                    // belongs to THIS impl's trait instantiation.
                    trait_args_for_assoc = current_impl_trait_args_;
                    break;
                }
            }
        }
    }
    // A type parameter's associated types come from its bounds only (E0220):
    // a blanket impl's Self pattern matches it without its bounds holding.
    if (trait_for_assoc.empty() && TypeRef(base_type).kind() != LogosType::Kind::TypeVar) {
        // Check all traits for ANY type that might have this assoc type (last
        // resort lookup): the trait's impl for the type's identity, exact or by
        // its Self pattern (`impl<V> Trait for Box<V>`).
        for (auto& [tname_def, tinfo] : traits_) {
            // ⚠ The trait's own NAME: the assoc-type / assoc-const / impl key
            // spaces are composed from the spelling at the impl (collect_impl),
            // so a path here would miss every one of them. (Those key spaces
            // move to identities in a later step of #438.)
            const std::string& tname = tinfo.name;
            if (find_impl_(tname, base_type)) {
                for (auto& at : tinfo.assoc_types) {
                    if (at.name == assoc) { trait_for_assoc = tname; break; }
                }
            }
            if (!trait_for_assoc.empty()) break;
        }
    }

    if (trait_for_assoc.empty()) {
        error(std::format("no associated type '{}' found for '{}'", assoc, type_display(base_type)));
        return error_t();
    }
    // Bug 5 fix: check GAT arity against the trait's declaration.
    //
    // ⚠ SCOPE-AWARE PROBE FIRST, BARE SLOT LAST (task #100, the residual its own
    // verify witnessed). This consult was BARE, so a user `trait Datatype` was
    // checked against the STDLIB homonym's GAT arity and refused, while the
    // collision-free twin of the same program compiled. `find_trait_iter_scoped`
    // resolves in the declaring scope, which is what `collect_impl` already used
    // and what this site did not — the two disagreeing is the whole defect
    // class. The bare fallback stays LAST rather than being deleted: reversing
    // that order reddened two imported tests once, and the comment at
    // `find_struct_repr_` records why.
    // #438: `trait_for_assoc` is either a written name resolved here or a
    // path already; both go through the one resolver, and there is no bare
    // fallback to some other package's same-named trait.
    auto* tit_gat = resolve_trait(trait_for_assoc);
    if (tit_gat) {
        for (auto& at_def : tit_gat->assoc_types) {
            if (at_def.name == assoc) {
                size_t expected_gat = at_def.type_params.size();
                if (!at_def.type_params.empty() && gat_args.size() != expected_gat)
                    error(std::format("associated type '{}::{}' expects {} GAT argument(s), got {}",
                                      trait_for_assoc, assoc, expected_gat, gat_args.size()));
                // Enforce trait bounds on GAT type parameters.
                if (!at_def.type_params.empty() && gat_args.size() == expected_gat)
                    check_type_bounds(trait_for_assoc + "::" + assoc,
                                      at_def.type_params, gat_args);
                break;
            }
        }
    }
    // `<dyn P<Out = T>>::Out`: the object's binding.
    if (TypeRef db = dyn_bound_assoc_(base_type, assoc)) return db;
    // ADR 0030 S9 row 5: a projection over a CONCRETE base is normalized now,
    // by the impl C-OBL selects for the base and the trait's arguments (two
    // `Trait<T>` impls of one type declare the item separately).
    if (gat_args.empty() &&
        TypeRef(base_type).kind() != LogosType::Kind::TypeVar &&
        TypeRef(base_type).kind() != LogosType::Kind::ConstVar &&
        TypeRef(base_type).kind() != LogosType::Kind::CfgSlotType &&
        TypeRef(base_type).kind() != LogosType::Kind::AssocType) {
        // A base with type parameters inside (`Mp<I, F, B>` in its own impl)
        // normalizes too when one impl's pattern answers it (C-OBL).
        const SemaTraitInfo* pti = resolve_trait(trait_for_assoc);
        if (pti)
            if (TypeRef r = project_assoc_(defs_.path(pti->def), base_type, trait_args_for_assoc, assoc, {}, gat_lt_args)) return r;
    }
    LogosTypeBuilder t;
    t.kind            = LogosType::Kind::AssocType;
    t.assoc_base      = base_type;
    t.trait_name      = trait_for_assoc;
    // The trait's arguments as types (Rust's `<T as Trait<A>>::Item`): part of
    // the projection's identity (`P::Item` under `P: Producer<i64>` and under
    // `P: Producer<bool>` are two types), substituted with the base, and they
    // select the impl when it is known.
    t.type_args       = trait_args_for_assoc;
    // #438: the trait's package — the projection's identity half, so `T::Item`
    // of two same-named traits are two types (compute_type_uid hashes it).
    if (!trait_pkg_for_assoc.empty()) t.pkg_name = trait_pkg_for_assoc;
    else if (auto* pti = resolve_trait(trait_for_assoc)) t.pkg_name = pti->package;
    t.assoc_type_name = assoc;
    t.gat_args        = std::move(gat_args);
    // B88: stash GAT lifetime args on lifetime_args field — distinct
    // from struct lt args (AssocType doesn't have struct lt_args
    // semantics) so reusing the slot is safe and lets the existing
    // lifetime_args mirror accessor read them.
    t.lifetime_args   = std::move(gat_lt_args);

    auto result = pool_->alloc(std::move(t));
    // Propagate bounds for T::Item back into the context
    auto* tit = resolve_trait(trait_for_assoc);
    if (tit) {
        for (auto& at : tit->assoc_types) {
            if (at.name == assoc && !at.bounds.empty()) {
                // KEY-IDENTITY: the key is the projection's own type spelling in
                // the signature being checked, in the same type-parameter
                // namespace the rest of current_type_bounds_ uses — not an
                // entity name. See normalize_assoc_eq for the scoping ground.
                // The bound is written in the TRAIT's namespace (`type Iter:
                // Iterator<Item>`): bind the trait's parameters to this
                // projection's trait arguments (`I: IntoIterator<T>` → Item := T).
                std::vector<TraitBound> bs = at.bounds;
                {
                    // The trait's `Self` is this projection's base (`type Ws: Workspace<Snap =
                    // Self::Snap>` read at `X::Ws` says `Snap = X::Snap`).
                    SemaSubst ts;
                    if (base_type) ts["Self"] = base_type;
                    for (size_t i = 0; i < tit->type_params.size() && i < trait_args_for_assoc.size(); ++i)
                        if (trait_args_for_assoc[i]) ts[tit->type_params[i].name] = trait_args_for_assoc[i];
                    if (!ts.empty())
                        for (auto& b : bs) {
                            for (auto& ta : b.type_args)
                                if (ta) ta = subst_type_sema(ta, ts);
                            for (auto& [nm, ty] : b.assoc_eqs)
                                if (ty) ty = subst_type_sema(ty, ts);
                        }
                }
                // KEY-IDENTITY: the projection's own type spelling (see above).
                // MERGED, not assigned: a where-clause on the same projection
                // (`where X::Snap: Read`) is already in this entry, and resolving
                // an annotation `let s2: X::Snap` used to drop it for the rest of
                // the function.
                auto& cur = current_type_bounds_[type_str(result)];
                for (auto& nb : bs) {
                    bool dup = false;
                    for (auto& ob : cur)
                        dup = dup || (ob.trait_name == nb.trait_name && ob.type_args.size() == nb.type_args.size() &&
                                      ob.assoc_eqs.size() == nb.assoc_eqs.size());
                    if (!dup) cur.push_back(std::move(nb));
                }
                break;
            }
        }
    }
    // Gap-4: if the base type-param carries an equality bound `Trait<A = V>`,
    // normalize `T::A` directly to V at resolution time (so annotations like
    // `fn f<T: Foo<A=i64>>(…) -> T::A` see the concrete type).
    if (auto norm = normalize_assoc_eq(result); norm != result) return norm;
    // CONCRETE-base projection (`Mm::Item` in a monomorphized default method):
    // normalize_assoc_eq only reduces TYPEVAR bases via equality bounds. When
    // the base resolved to a concrete type, collapse the projection to its impl
    // binding through the full resolver, so EVERY use site — let annotations,
    // turbofish type-args, param/return types — sees the same normalized type.
    // A still-generic (typevar/constvar base) projection is left untouched
    // (subst_type_sema is a no-op there), and if no impl is registered yet the
    // projection is returned unchanged. This is the CRTP shape: a base default's
    // `Self::Item` typed by the derived impl's associated type.
    // GAT projections (`Foo::View<S>`) are EXCLUDED: subst_type_sema resolves a
    // GAT impl without re-checking the GAT param's declared bound (`S: Storage`),
    // so eagerly collapsing one would swallow a bound violation (see
    // fail/gat_bounds_violation). A plain associated type has no such arg-bound,
    // so collapsing it is always sound.
    if (TypeRef(result).gat_args().empty() &&
        base_type && TypeRef(base_type).kind() != LogosType::Kind::TypeVar &&
        TypeRef(base_type).kind() != LogosType::Kind::ConstVar) {
        if (auto norm2 = subst_type_sema(result, {}); norm2 != result) return norm2;
    }
    return result;
}

static bool contains_typevar_sema(TypeRef t);  // fwd (defined below)

// Resolve a generic compile-time const (`pub const X<T1,T2>: WritStatic =
// @{...};`) under CONCRETE type-args: push the bindings, re-resolve the saved
// value-AST (resolve_wstatic_value substitutes TypeVar WRIT_TYPE_LIT names
// through current_type_params_, producing a fresh per-instantiation WStaticLit
// identity + registering its substituted source), restore. Shared by the
// type-position use site (resolve_type_generic_inst) and the ADR 0021
// `typeof(<container-decl>)` bridge.
TypeRef SemaChecker::resolve_generic_wstatic_const(const std::string& name,
                                                   const std::vector<TypeRef>& args) {
    auto git = generic_consts_.find(name);
    if (git == generic_consts_.end()) {
        error(std::format("'{}' is not a generic compile-time const", name));
        return error_t();
    }
    if (args.size() != git->second.type_params.size()) {
        error(std::format("generic const '{}' expects {} type argument(s), got {}",
                          name, git->second.type_params.size(), args.size()));
        return error_t();
    }
    // Save + push type-param bindings.
    StrMap<TypeRef> saved_params;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& pname = git->second.type_params[i].name;
        auto it = current_type_params_.find(pname);
        if (it != current_type_params_.end()) saved_params[pname] = it->second;
        current_type_params_[pname] = args[i];
    }
    // Switch holder_ to the const decl's holder so arr_of/map_of
    // resolve offsets against the correct base. Restored after.
    auto* saved_holder = holder_;
    if (git->second.holder) holder_ = git->second.holder;
    TypeRef result = resolve_wstatic_value(git->second.value_node);
    holder_ = saved_holder;
    // Restore type-params.
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& pname = git->second.type_params[i].name;
        auto sit = saved_params.find(pname);
        if (sit != saved_params.end()) current_type_params_[pname] = sit->second;
        else current_type_params_.erase(pname);
    }
    return result;
}

TypeRef SemaChecker::resolve_type_generic_inst(TinyMapView node, std::string_view name_in) {
    struct ArgSlot { int& d; ArgSlot(int& x) : d(x) { ++d; } ~ArgSlot() { --d; } } arg_slot_{generic_arg_depth_};
    int32_t tc = code_of(node); (void)tc;
    auto name = name_in.empty() ? str_of(node.get(la::NAME.code)) : name_in;
    std::string head_buf(name);
    std::optional<TypePin> head_pin;
    if (auto hp = type_head_pkg_(head_buf, {})) {
        head_pin.emplace(this, head_buf, *hp);
        name = head_buf;
    }

    // Generic compile-time const: `pub const X<T1, T2>: WritStatic =
    // @{...};`. Push type-args into current_type_params_ and re-resolve
    // the saved value-AST under that scope. resolve_wstatic_value walks
    // the AST and substitutes TypeVar WRIT_TYPE_LIT names through
    // current_type_params_, producing a fresh per-instantiation
    // WStaticLit identity.
    {
        auto git = generic_consts_.find(std::string(name));
        if (git != generic_consts_.end()) {
            std::vector<TypeRef> args;
            if (node.has_key(la::ITEMS)) {
                auto items = arr_of(node.get(la::ITEMS.code));
                for (uint64_t i = 0; i < items.size(); ++i)
                    args.push_back(resolve_type_arg_(map_of(items.get(i))));
            }
            return resolve_generic_wstatic_const(std::string(name), args);
        }
    }

    // Generic type alias: type Foo<T> = Bar<T>;  →  Foo<i32> resolves to Bar<i32>
    {
        auto ait = alias_find(name);
        if (ait != type_aliases_.end() &&
            (!ait->second.type_params.empty() || !ait->second.lifetime_params.empty())) {
            // Resolve type and lifetime arguments at the call site.
            std::vector<TypeRef> args;
            std::vector<std::string> lt_args;
            if (node.has_key(la::ITEMS)) {
                auto items = arr_of(node.get(la::ITEMS.code));
                for (uint64_t i = 0; i < items.size(); ++i) {
                    auto item = map_of(items.get(i));
                    if (code_of(item) == la::LIFETIME_PARAM) {
                        lt_args.push_back(std::string(str_of(item.get(la::NAME.code))));
                        continue;
                    }
                    { TypePin arg_scope(this, {}, {}); args.push_back(resolve_type(item)); }
                }
            }
            size_t expected = ait->second.type_params.size();
            if (args.size() != expected)
                error(std::format("type alias '{}' expects {} type argument(s), got {}",
                                  name, expected, args.size()));
            size_t lt_expected = ait->second.lifetime_params.size();
            if (lt_args.size() != lt_expected)
                error(std::format("type alias '{}' expects {} lifetime argument(s), got {}",
                                  name, lt_expected, lt_args.size()));
            // ADR 0021 Phase 4a: an alias RHS that instantiates a GENERIC
            // const (`type PMap<K,V> = CtrClass<PMapCfg<K,V>>`) cannot
            // ride decl-time resolution — the const already collapsed to ONE
            // WStaticLit whose hash mixed the typevar NAMES, so substitution
            // has nothing left to substitute and every instantiation would
            // alias one identity. Re-resolve the saved RHS AST under the
            // concrete bindings instead (the generic-const branch above then
            // produces the per-instantiation hash + substituted source).
            if (!ait->second.rhs_node.is_null() &&
                type_ast_mentions_generic_const(ait->second.rhs_node)) {
                auto& tps = ait->second.type_params;
                StrMap<TypeRef> saved_params;
                for (size_t i = 0; i < tps.size() && i < args.size(); ++i) {
                    auto it2 = current_type_params_.find(tps[i].name);
                    if (it2 != current_type_params_.end())
                        saved_params[tps[i].name] = it2->second;
                    current_type_params_[tps[i].name] = args[i];
                }
                auto* saved_holder = holder_;
                if (ait->second.holder) holder_ = ait->second.holder;
                TypeRef result = resolve_type(ait->second.rhs_node);
                holder_ = saved_holder;
                for (size_t i = 0; i < tps.size() && i < args.size(); ++i) {
                    auto sit = saved_params.find(tps[i].name);
                    if (sit != saved_params.end())
                        current_type_params_[tps[i].name] = sit->second;
                    else current_type_params_.erase(tps[i].name);
                }
                return result;
            }
            SemaSubst s;
            for (size_t i = 0; i < expected && i < args.size(); ++i) {
                TypeRef a = args[i];
                // ONE `_` FOR ONE PARAMETER, HOWEVER OFTEN IT APPEARS: `type
                // DoubleCell<A> = Cell<(A, A)>` with `DoubleCell<_>` is ONE
                // inference variable in two positions (rustc: both must be
                // the same type, regions included — var-appears-twice). A
                // named hole keeps that identity for fill_inferred_from_rhs.
                if (a && a.kind() == LogosType::Kind::InferredType) {
                    const std::string& tpn = ait->second.type_params[i].name;
                    size_t occ = 0;
                    std::function<void(TypeRef, int)> count = [&](TypeRef t, int d) {
                        if (!t || d > 24) return;
                        if (t.kind() == LogosType::Kind::TypeVar && std::string_view(t.type_var_name()) == tpn) ++occ;
                        if (t.pointee()) count(t.pointee(), d + 1);
                        if (t.elem()) count(t.elem(), d + 1);
                        for (auto x : t.type_args()) count(x, d + 1);
                        for (auto x : t.tuple_elems()) count(x, d + 1);
                    };
                    count(ait->second.type, 0);
                    if (occ >= 2) a = make_typevar(std::format("?{}#{}", tpn, ++alias_hole_n_));
                }
                s[ait->second.type_params[i].name] = a;
            }
            SemaLifetimeSubst ls;
            auto& lparams = ait->second.lifetime_params;
            for (size_t i = 0; i < lparams.size() && i < lt_args.size(); ++i)
                ls[lparams[i]] = lt_args[i];
            return subst_type_sema(ait->second.type, s, ls);
        }
    }

    // ── Generic container instantiation — RETIRED (ADR 0021 Phase 4b) ─────
    // `container Map<K,V>` now lowers (decl site) to a WritStatic CFG const +
    // the transparent alias `type Map<K,V> = CtrClass<MapCfg<K,V>>`, so
    // `Map<u64,u64>` is caught by the generic-type-alias branch above (it
    // returns before reaching here) and resolves to `CtrClass<@hs>`. The
    // family is generated on demand by the mono factory seam, not by an
    // eager per-(K,V) harvest. The old auto-generate-and-defer branch here
    // (pending_container_srcs + the `{mangled}Tree` bind asymmetry) fired ZERO
    // times across the full suite once the alias landed — removed with its
    // driver drain loop and build_concrete_container_src.

    auto [spkg, ssi] = find_struct_by_name(name);
    auto [dpkg, dsi] = find_datatype_by_name(name);
    auto [epkg, esi] = find_enum_by_name(name);
    // Cross-pkg ambiguity: user's local `pub struct Foo` shadowing a
    // datatype `#[zoned] pub struct Foo` from an imported package
    // would otherwise lose to the datatype because the dispatch
    // below checks is_dtype before is_struct. Pin to cur_package_
    // when one kind is local and the other isn't.
    if (!cur_package_.empty()) {
        bool s_local = ssi && spkg == cur_package_;
        bool d_local = dsi && dpkg == cur_package_;
        bool e_local = esi && epkg == cur_package_;
        if (s_local && !d_local) { dsi = nullptr; }
        if (s_local && !e_local) { esi = nullptr; }
        if (d_local && !s_local) { ssi = nullptr; }
        if (d_local && !e_local) { esi = nullptr; }
        if (e_local && !s_local) { ssi = nullptr; }
        if (e_local && !d_local) { dsi = nullptr; }
    }
    bool is_struct = ssi != nullptr;
    bool is_dtype  = dsi != nullptr;
    bool is_enum   = esi != nullptr;
    if (!is_struct && !is_dtype && !is_enum) {
        // Metaprog discovery loop runs sema BEFORE handler hooks
        // emit derived items. Unknown types referenced from any
        // user-side ast may be ones a hook will synthesise — the
        // final, non-metaprog sema pass after the loop will
        // re-resolve and surface a real error if the type still
        // doesn't exist. Silently fall through here.
        if (metaprog_mode_)
            return error_t();
        error(std::format("unknown generic type '{}'", name));
        return error_t();
    }
    // Resolve each type arg (TypeVars in current scope are expanded).
    // Collect LIFETIME_PARAM items ('a) separately — erased at codegen but
    // tracked for borrow checking (struct fields that borrow through a lifetime).
    // Phase 1B-5: when the target type-param at index i has
    // `implicit_sized=false` (declared with `?Sized`), enable unsized_ok_
    // for that arg's resolution so bare `[T]` / `dyn Trait` parse without
    // the unsized-by-value diagnostic. The Sized-enforcement check below
    // catches the inverse case (unsized arg at sized param).
    const std::vector<TypeParam>* target_params =
        ssi ? &ssi->type_params :
        dsi ? &dsi->type_params :
        esi ? &esi->type_params : nullptr;
    std::vector<TypeRef> args;
    std::vector<TinyMapView> arg_nodes;   // as written, by args' index (check_const_arg_)
    std::vector<std::string> lt_args;
    if (node.has_key(la::ITEMS)) {
        auto items = arr_of(node.get(la::ITEMS.code));
        size_t type_arg_idx = 0;  // separate index — lifetimes don't consume a param slot
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto item = map_of(items.get(i));
            if (code_of(item) == la::LIFETIME_PARAM) {
                lt_args.push_back(std::string(str_of(item.get(la::NAME.code))));
                continue;
            }
            bool was_ok = unsized_ok_;
            bool param_known =
                target_params && type_arg_idx < target_params->size();
            if (param_known && (!(*target_params)[type_arg_idx].implicit_sized ||
                                struct_has_specs(name))) {
                // ?Sized param — or a partial spec may govern this
                // instantiation (its slice pattern selects on the unsized
                // arg, e.g. PkdArray<[u8]> → the VLE spec).
                unsized_ok_ = true;
            } else if (!param_known && code_of(item) == la::DYN_TYPE && !item.has_key(la::IS_REF)) {
                // The target's params can't be consulted yet — the struct is
                // still a pass-0 STUB (empty type_params) because alias RHS
                // types resolve in phase 2 BEFORE phase 1 fills struct bodies.
                // A bare `dyn Trait` (no written `&` — the grammar folds `&dyn`
                // into this node with IS_REF) as a type-ARGUMENT is inherently unsized;
                // defaulting it to the sized fat-VALUE `TraitObject` (the legacy
                // by-value bare-dyn shape) is wrong for an owned tail
                // (`Arc<dyn>`/`Rc<dyn>`) and produced the dual `udyn`/`&dyn`
                // split: a smart-pointer alias resolved against the stub baked
                // `Arc<&dyn>` (deref then returns a pointer to a LOCAL fat-pair
                // → dangling/uninit), while a later use against the filled ssi
                // resolved `Arc<dyn>` (UnsizedDyn). Scoped to DYN_TYPE only —
                // `[T]` slices have their own &-canonicalisation that strict
                // gating must preserve.
                unsized_ok_ = true;
            }
            { TypePin arg_scope(this, {}, {}); args.push_back(resolve_type(item)); }
            arg_nodes.resize(args.size() - 1), arg_nodes.push_back(item);
            unsized_ok_ = was_ok;
            ++type_arg_idx;
        }
    }
    // ADR 0011 — a generic SCHEMA stores its field values as WAny (sized handles),
    // never by value, so an unsized type-arg (`Wrap<str>`, `Wrap<[T]>`,
    // produced when the turbofish/`?Sized` enables unsized_ok_) becomes its
    // sized fat form (`&str`) — matching `impl WritField for str`,
    // the value type-check, and writfield_type_name. Scoped to schemas so the real
    // `Box<str>` smart pointer is unaffected.
    {
        auto [sp_, ssi_] = find_struct_by_name(std::string(name));
        if (ssi_ && ssi_->is_schema) {
            for (auto& a : args)
                if (is_len_pointee(a)) a = ref_to(*pool_, false, a);
        }
    }
    // Default type arguments (Rust parity): when fewer type-args are named than
    // the generic has params, fill trailing params from their declared defaults
    // (`struct S<T, U = i64>` → `S<A>` ≡ `S<A, i64>`). A default may reference an
    // earlier param (`<T, U = T>`), so substitute the already-bound args.
    if (target_params && args.size() < target_params->size()) {
        SemaSubst dsubst;
        for (size_t i = 0; i < args.size(); ++i)
            dsubst[(*target_params)[i].name] = args[i];
        for (size_t i = args.size(); i < target_params->size(); ++i) {
            const TypeParam& tp = (*target_params)[i];
            if (!tp.default_type) break;   // no default → leave to the arity check
            TypeRef d = dsubst.empty() ? tp.default_type
                                       : subst_type_sema(tp.default_type, dsubst);
            args.push_back(d);
            dsubst[tp.name] = d;
        }
    }
    // Phase 1B-5/10: Sized-enforcement at struct/enum/datatype generic
    // instantiation. Parallel to the fn-call path in finish_generic_call.
    // Phase 1B-10 adds the TypeVar→Sized propagation check too.
    if (target_params && !find_best_sema_struct_spec(name, args)) {
        for (size_t i = 0; i < args.size() && i < target_params->size(); ++i) {
            if (!(*target_params)[i].implicit_sized) continue;
            auto t = args[i];
            if (!t) continue;
            auto k = t.kind();
            if (type_is_unsized(t)) {
                error(std::format(
                    "generic '{}': type argument '{}' has unsized type `{}` "
                    "but the type parameter '{}' requires `Sized` "
                    "(add `T: ?Sized` to relax the bound)",
                    name, type_display(t), type_display(t),
                    (*target_params)[i].name));
            } else if (k == LogosType::Kind::TypeVar) {
                std::string tvname(t.type_var_name());
                if (current_type_relaxed_sized_.count(tvname)) {
                    error(std::format(
                        "generic '{}': type argument '{}' is a `?Sized` "
                        "outer type parameter; cannot be passed to '{}' "
                        "which requires `Sized` (add `?Sized` to the "
                        "target's bound or constrain the outer parameter "
                        "to `Sized`)",
                        name, tvname, (*target_params)[i].name));
                }
            }
        }
    }
    // ── LIFETIME-ARG ARITY AT A TYPE REFERENCE ──────────────────────────────
    // `check_type_arg_arity` counts TYPE args only; the LIFETIME args written at
    // the same reference were dropped. Two exemptions, both load-bearing:
    //   · empty `lt_args` — `Vec<Ref>` elides them;
    //   · empty `decl_lts` — the prepass/forward-decl carve-out that
    //     check_type_arg_arity already documents for TYPE args. Without it a
    //     self-referential `enum Ast<'a> { Add(&'a Ast<'a>, ..) }` is refused,
    //     because `lifetime_params` is still empty during the enum's own
    //     prepass. Measurement in PROBES.md under `ltargdecl` (2026-08-31).
    {
        const std::vector<std::string>* decl_lts = nullptr;
        if (ssi) decl_lts = &ssi->lifetime_params;
        else if (esi) decl_lts = &esi->lifetime_params;
        if (decl_lts && !decl_lts->empty() && !lt_args.empty() &&
            lt_args.size() != decl_lts->size())
            error(std::format("'{}': expected {} lifetime arg(s), got {}",
                              name, decl_lts->size(), lt_args.size()));
        // A type that (so far) declares none: decided once every declaration is
        // collected (check_deferred_lt_arity_), as the prepass stub and the
        // finished declaration look alike here.
        if (decl_lts && decl_lts->empty() && !lt_args.empty())
            deferred_lt_arity_.push_back({ssi, esi, std::string(name), lt_args.size(), file_, node_line_, node_span_, ctx_});
    }
    if (is_enum) {
        if (esi) {
            check_type_arg_arity(name, esi->type_params, args, "enum", &arg_nodes);
            bounds_of_type_ = true;
            check_type_bounds(std::string(name), esi->type_params, args);
            bounds_of_type_ = false;
        }
        return make_generic_enum(name, std::move(args), std::move(lt_args), epkg);
    }
    if (is_dtype) {
        if (dsi) {
            check_type_arg_arity(name, dsi->type_params, args, "datatype", &arg_nodes);
            bounds_of_type_ = true;
            check_type_bounds(std::string(name), dsi->type_params, args);
            bounds_of_type_ = false;
        }
        return make_generic_datatype(name, std::move(args), std::move(lt_args), dpkg);
    }
    if (ssi) {
        check_type_arg_arity(name, ssi->type_params, args, "struct", &arg_nodes);
        // A matching (partial) specialization governs — base bounds off.
        if (!find_best_sema_struct_spec(name, args)) {
            bounds_of_type_ = true;
            check_type_bounds(std::string(name), ssi->type_params, args);
            bounds_of_type_ = false;
        }
    }
    return make_generic_struct(name, std::move(args), std::move(lt_args), spkg);
}

std::function<void(const void* node, TypeRef t)> g_type_node_sink;
std::function<void(const ContainerDeclRec&)> g_container_decl_sink;
std::function<void(uint64_t, TypeRef)> g_type_slot_sink;
static std::unordered_map<uint64_t, TypeRef>& cfg_slot_types_() {
    static std::unordered_map<uint64_t, TypeRef> m;
    return m;
}
const std::unordered_map<uint64_t, TypeRef>& cfg_slot_types() { return cfg_slot_types_(); }
void cfg_slot_type_note(uint64_t uid, TypeRef t) {
    cfg_slot_types_()[uid] = t;
    if (g_type_slot_sink) g_type_slot_sink(uid, t);
}
TypeRef cfg_slot_type_of(uint64_t uid) {
    auto it = cfg_slot_types_().find(uid);
    return it == cfg_slot_types_().end() ? TypeRef{} : it->second;
}

TypeRef SemaChecker::resolve_type(TinyMapView node) {
    TypeRef t = resolve_type_node_(node);
    if (g_type_node_sink && !node.is_null()) g_type_node_sink(node.ptr(), t);
    return t;
}

TypeRef SemaChecker::resolve_type_node_(TinyMapView node) {
    int32_t tc = code_of(node);

    if (tc == la::ANTIQUOT_TYPE) {
        std::string nm;
        if (node.has_key(la::NAME)) nm = std::string(str_of(node.get(la::NAME.code)));
        error("`$" + nm + "` antiquotation is only valid inside `quote_ty! { ... }`");
        return error_t();
    }
    if (tc == la::ANTIQUOT_PACK) {
        std::string nm;
        if (node.has_key(la::NAME)) nm = std::string(str_of(node.get(la::NAME.code)));
        error("`$" + nm + "...` pack-splice is only valid inside `quote_ty! { ... }`");
        return error_t();
    }

    if (tc == la::TYPEOF_TYPE) {
        auto expr_node = map_of(node.get(la::VALUE.code));

        // ADR 0021: `typeof` over a CONTAINER DECLARATION — the declaration→
        // type-level bridge. `container Map<K,V> {...}` is a DECLARATION, not
        // a type (the container's value type also depends on the store);
        // `typeof(Map::<i64,i64>)` / `typeof(Legend)` yield the typed config
        // wrapper `CtrClass<@{…}>`. Resolution goes through the decl's
        // emitted `<Name>Cfg` const, so the document has ONE source of truth
        // (hence one content hash — the family identity).
        {
            std::string_view base;
            int32_t ec = code_of(expr_node);
            bool has_args = false;
            if (ec == la::GENERIC_REF.code) {
                base = str_of(expr_node.get(la::CALLEE.code));
                has_args = true;
            } else if (ec == la::VAR_REF.code) {
                base = str_of(expr_node.get(la::NAME.code));
            }
            const ContainerInfo* ci = base.empty() ? nullptr : container_named_(base);
            if (!ci && !base.empty() && std::getenv("LOGOS_DEBUG_TYPEOF")) {
                std::fprintf(stderr, "[typeof] base='%s' NOT in containers_ (%zu entries):",
                             std::string(base).c_str(), containers_.size());
                for (const auto& [ck, c] : containers_)
                    std::fprintf(stderr, " %s", ck.c_str());
                std::fprintf(stderr, "\n");
            }
            if (ci) {
                std::vector<TypeRef> args;
                if (has_args && expr_node.has_key(la::TYPE_PARAMS)) {
                    // TYPE_PARAMS is the type_arg_list NODE ({ITEMS: [...]}),
                    // not a bare array (same shape lower_static_call reads).
                    auto tplist = map_of(expr_node.get(la::TYPE_PARAMS.code));
                    if (tplist.has_key(la::ITEMS)) {
                        auto items = arr_of(tplist.get(la::ITEMS.code));
                        for (uint64_t i = 0; i < items.size(); ++i)
                            args.push_back(resolve_type_arg_(map_of(items.get(i))));
                    }
                }
                if (args.size() != ci->generic_names.size()) {
                    error(std::format(
                        "typeof(container {}): expected {} type argument(s), got {}",
                        ci->name, ci->generic_names.size(), args.size()));
                    return error_t();
                }
                std::string cfg_name = ci->name + "Cfg";
                TypeRef cfg = ci->generic_names.empty()
                                  ? try_resolve_as_known_type(cfg_name)
                                  : resolve_generic_wstatic_const(cfg_name, args);
                if (!cfg || TypeRef(cfg).kind() != LogosType::Kind::WStaticLit) {
                    // Inside a type ALIAS's declaration-time resolution this is
                    // EXPECTED, not an error: `<X>Cfg` is emitted by the
                    // container item's handler in a later metaprog round. Stay
                    // silent — the alias keeps its AST and its use sites
                    // re-resolve it, and if it still fails there, THIS
                    // diagnostic fires where the name was wanted.
                    //
                    // ── R-E: THE SAME THING IS TRUE OF EVERY HAND-WRITTEN ITEM.
                    // The alias hatch was the narrow case of a general fact:
                    // `<X>Cfg` does not exist YET, and a user item is
                    // re-collected on every fixpoint round, so its signature
                    // re-resolves for free the round after the container item's
                    // handler has run. Nothing but judging round 0 made this
                    // fatal — and it made `typeof(<container>)` unspellable in
                    // any ordinary struct field / fn signature / let of the
                    // module that DECLARES the container, which is the one
                    // module where it is most wanted.
                    //
                    // ⚠ THE DEFERRAL IS NOT SILENCE. The discriminator is the
                    // container ITEM's own recorded state, not a guess about
                    // rounds:
                    //   ci->pending  — the item is still CONTAINER_DEF: its
                    //                  handler has NOT run, so the config is
                    //                  owed. Record the DEMAND (who owes what)
                    //                  and answer error_t(). If the handler
                    //                  never produces, main()'s post-fixpoint
                    //                  pending sweep refuses and NAMES THE
                    //                  CAUSE instead of leaving a cascade.
                    //   !ci->pending — the item is CONTAINER_DEF_DONE and the
                    //                  config is STILL absent. Nothing is
                    //                  coming; refuse HERE, with the same
                    //                  diagnostic as before.
                    // So the permissive direction is closed by construction:
                    // every path still ends in a refusal, only the SITE of the
                    // refusal moves from round 0 to the end of the fixpoint.
                    if (!alias_decl_resolve_) {
                        if (ci->pending) {
                            if (std::getenv("LOGOS_TRACE_TYPEOF_DEFER"))
                                std::fprintf(stderr,
                                    "[typeof-defer] container '%s' pending; "
                                    "demand recorded for '%s'\n",
                                    ci->name.c_str(), cfg_name.c_str());
                            note_pending_(
                                "container-config",
                                std::format("the config document '{}' of "
                                            "container '{}'", cfg_name, ci->name),
                                "the container item's handler");
                        } else {
                            // FIRE PRINT ON THE REFUSAL ARM TOO — a branch
                            // nobody ever executes is not a preserved refusal,
                            // it is dead code wearing one. Counted over the
                            // corpus, not assumed.
                            if (std::getenv("LOGOS_TRACE_TYPEOF_DEFER"))
                                std::fprintf(stderr,
                                    "[typeof-refuse] container '%s' DONE but "
                                    "'%s' absent\n",
                                    ci->name.c_str(), cfg_name.c_str());
                            // Which kinds have a config document is the
                            // container handler's answer (ADR 0048 R6.2).
                            error(std::format(
                                "typeof over container '{}': kind '{}' carries no "
                                "config document ('{}' was not emitted)",
                                ci->name, ci->kind, cfg_name));
                        }
                    }
                    return error_t();
                }
                // Remember which CLASS this config came from. The document
                // itself is name-free on purpose (twin dedup), so this is the
                // only place both ends are in hand — and a `deem` plan over a
                // class needs it to find the families the class became.
                if (cur_prog_) {
                    uint64_t h = (uint64_t)TypeRef(cfg).const_val().value_or(0);
                    if (h && !cur_prog_->cfg_classes.count(h)) {
                        std::string argstr;
                        for (auto a : args) {
                            if (!argstr.empty()) argstr += ", ";
                            argstr += a ? type_str(a) : std::string("_");
                        }
                        cur_prog_->cfg_classes.emplace(
                            h, lir::LProgram::CfgClass{ci->name, ci->package,
                                                       std::move(argstr)});
                    }
                }
                // ── R-E / B3, MEASURED AND REFUTED, kept so the next reader
                // does not re-try it. `typeof(C)` in TYPE position is morally a
                // use of the family C becomes, and only a VALUE use
                // (`create_ctr::<typeof(C)>`) records the factory demand today
                // — so a program that merely SPELLS
                // `<typeof(C) as CtrLeafFamily>::LeafWalk` and never creates
                // the container gets no family and the projection is still
                // unresolved at the final gen (probe p1 refuses, p2 — same
                // program plus a `create_ctr` — compiles).
                // Adding `defer_factory_backed(make_metaclass_wrapper(cfg))`
                // HERE was tried and made ALL eleven probes worse, including
                // the ones that pass today:
                //   logosc: metaclass: factory did not satisfy the deferred
                //   trait obligation for CtrClass<@hs_…> — the CtrFamily impl
                //   is missing after the drain round
                // A demand raised from TYPE resolution is raised in a round
                // whose drain cannot yet satisfy it, and the obligation check
                // then judges a family that was never asked for by a value.
                // B3 is therefore a separate defect with a separate owner (the
                // demand/obligation pairing), not a widening of this arm.
                return make_metaclass_wrapper(cfg);
            }
        }

        // typeof(expr) — lower the inner expression purely for type inference.
        // Expression is not evaluated at runtime; only its sema-computed type
        // is returned.  The LExpr we build is discarded after this call.
        auto lex = lower_expr(expr_node);
        if (!lex || !expr_type(lex)) return error_t();
        return expr_type(lex);
    }

    if (tc == la::CFG_SLOT_TYPE) return resolve_type_cfg_slot(node);

    if (tc == la::PTR_TYPE) {
        bool mut = false;
        AnyVal mv = node.get(la::MUTPTR.code);
        if (!mv.is_null() && mv.is_value()) mut = mv.as_value<uint8_t>() != 0;
        // F3: `*zoned T` / `*zoned mut T` — the contextual `zoned` modifier rides
        // in NAME (grammar `STAR IDENT ... type_ref`). Validate it (the only legal
        // word after `*` besides the mut/const keywords) and carry it into make_ptr.
        bool zoned = false;
        if (node.has_key(la::NAME)) {
            std::string mod(str_of(node.get(la::NAME.code)));
            if (mod == "zoned") zoned = true;
            else error(std::format(
                "unknown raw-pointer modifier '*{}' — expected '*const', '*mut', "
                "or '*zoned'", mod));
        }
        auto inner = node.has_key(la::POINTEE)
                      ? resolve_type(map_of(node.get(la::POINTEE.code)))
                      : error_t();
        // `*const dyn Tr` (ADR 0055 R5c): Ptr of the object. A WRITTEN bound other than 'static
        // (`*const (dyn Tr + 'a)`) is the object's lifetime and stays; with none, or `+ 'static`, it is 'static.
        if (inner && inner.kind() == LogosType::Kind::UnsizedDyn) {
            const std::string_view blt = inner.lifetime();
            if (blt == "'_" || blt == "_" || blt == "'static" || blt == "static") {
                LogosTypeBuilder b = inner.to_builder();
                b.lifetime.clear();
                inner = pool_->alloc(std::move(b));
            }
            return make_ptr(mut, inner, zoned);
        }
        // ADR 0055 D1: a raw pointer to a custom DST is `Ptr` of the struct instance (a
        // #[self_describing] one is thin, the others carry the tail's metadata: dst_ptr_meta_).
        if (inner && (inner.kind() == LogosType::Kind::Struct || inner.kind() == LogosType::Kind::ZonedStruct) &&
            pointee_meta_(inner) != lay::Meta::Thin)
            return make_ptr(mut, dst_pointee_(inner), zoned);
        // `*const str` / `*mut str` (a named unsized slice; `*const [T]` parses as the slice type
        // itself): the raw fat pointer, as subst_type_sema canonicalises `*const T` at T = str. One
        // representation, or `P::<str> { p: s as *const str }` is "expected *const str, got *const str".
        if (!zoned)
            if (TypeRef fat = raw_slice_ptr_(inner, mut)) return fat;
        return make_ptr(mut, inner, zoned);
    }

    if (tc == la::REF_TYPE) {
        // A reference legitimately wraps an UNSIZED pointee (`&[T]`, `&dyn`) —
        // it's a fat pointer. Permit the bare `[T]` / `dyn` pointee here (the
        // canonicalisation below folds `&UnsizedDyn`→TraitObject). Needed
        // because the impl-target grammar resolves `impl Tr for &[T]` through
        // ref_type (not type_ref's slice_type alt), so the pointee arrives as
        // UNSIZED_SLICE_TYPE. Gate on the IMMEDIATE pointee node being a bare
        // unsized form — otherwise `unsized_ok_` would leak into nested type-arg
        // resolution (`&Box<dyn>` would let `dyn` inside Box resolve as unsized
        // and break the Box<T: Sized> bound check).
        bool ref_pointee_unsized = false;
        if (node.has_key(la::POINTEE)) {
            // `&'a (dyn Tr + 'b)`: the parentheses group, they do not change
            // what the pointee is.
            auto pn0 = map_of(node.get(la::POINTEE.code));
            while (code_of(pn0) == la::PAREN_TYPE && pn0.has_key(la::TYPE))
                pn0 = map_of(pn0.get(la::TYPE.code));
            int32_t pc = code_of(pn0);
            ref_pointee_unsized = (pc == la::UNSIZED_SLICE_TYPE || pc == la::DYN_TYPE);
            // `&(i32, [i32])`: a tuple behind a reference may end in an unsized
            // field (Rust's DST tail); the flag is the immediate tuple's alone.
            if (pc == la::TUPLE_TYPE) tuple_dst_tail_ok_ = true;
            // §6 Wave 9 — `&str` parses as REF_TYPE wrapping TYPE_REF{name="str"}:
            // `str` resolves unsized here, so `&str` is Ref of `str`, the
            // str literal's type (without the flag it was `&&str`).
            if (pc == la::TYPE_REF) {
                auto pn = map_of(node.get(la::POINTEE.code));
                if (pn.has_key(la::NAME) && str_of(pn.get(la::NAME.code)) == "str")
                    ref_pointee_unsized = true;
            }
        }
        bool was_ok = unsized_ok_;
        if (ref_pointee_unsized) unsized_ok_ = true;
        auto inner = node.has_key(la::POINTEE)
                      ? resolve_type(map_of(node.get(la::POINTEE.code)))
                      : error_t();
        unsized_ok_ = was_ok;
        std::string lt;
        if (node.has_key(la::LIFETIME))
            lt = std::string(str_of(node.get(la::LIFETIME.code)));
        // `&'a dyn Tr` (ADR 0055 R5c): Ref of the object, its bound `'a` unless written.
        if (inner && inner.kind() == LogosType::Kind::UnsizedDyn)
            return with_obj_lt_(make_ref(false, inner, lt), std::string(inner.lifetime()));
        // ADR 0055 D1: a reference to a custom DST is a reference to the struct instance.
        inner = dst_pointee_(inner);
        return make_ref(false, inner, std::move(lt));
    }

    if (tc == la::MUT_REF_TYPE) {
        // `&mut [T]` / `&mut dyn` — same gated unsized-pointee allowance as `&`.
        bool ref_pointee_unsized = false;
        if (node.has_key(la::POINTEE)) {
            // `&'a (dyn Tr + 'b)`: the parentheses group, they do not change
            // what the pointee is.
            auto pn0 = map_of(node.get(la::POINTEE.code));
            while (code_of(pn0) == la::PAREN_TYPE && pn0.has_key(la::TYPE))
                pn0 = map_of(pn0.get(la::TYPE.code));
            int32_t pc = code_of(pn0);
            ref_pointee_unsized = (pc == la::UNSIZED_SLICE_TYPE || pc == la::DYN_TYPE);
            // `&(i32, [i32])`: a tuple behind a reference may end in an unsized
            // field (Rust's DST tail); the flag is the immediate tuple's alone.
            if (pc == la::TUPLE_TYPE) tuple_dst_tail_ok_ = true;
        }
        bool was_ok = unsized_ok_;
        if (ref_pointee_unsized) unsized_ok_ = true;
        auto inner = node.has_key(la::POINTEE)
                      ? resolve_type(map_of(node.get(la::POINTEE.code)))
                      : error_t();
        unsized_ok_ = was_ok;
        std::string lt;
        if (node.has_key(la::LIFETIME))
            lt = std::string(str_of(node.get(la::LIFETIME.code)));
        if (inner && inner.kind() == LogosType::Kind::UnsizedDyn)
            return with_obj_lt_(make_ref(true, inner, lt), std::string(inner.lifetime()));
        // ADR 0055 D1: a reference to a custom DST is a reference to the struct instance.
        inner = dst_pointee_(inner);
        return make_ref(true, inner, std::move(lt));
    }

    // Sprint 6.2 / B-ty-07: `&&T` and `&&mut T` — lexer collapses `&&`.
    // `&&T` / `&&mut T` (one `&&` token) IS `& (&T)` / `& (&mut T)`: the inner
    // reference resolves exactly as a written one, so `&str` / `&[T]` / `&dyn`
    // inside it fold to their fat forms (`&&str` was `&&&[u8]`).
    if (tc == la::DOUBLE_REF_TYPE || tc == la::DOUBLE_REF_MUT_TYPE) {
        if (!node.has_key(la::POINTEE)) return make_ref(false, error_t());
        const int32_t ic = tc == la::DOUBLE_REF_TYPE ? la::REF_TYPE.code : la::MUT_REF_TYPE.code;
        auto inner_node = node.has_key(la::LIFETIME)
            ? synth_node(ic, get_line(node), {{la::POINTEE.code, node.get(la::POINTEE.code)},
                                              {la::LIFETIME.code, node.get(la::LIFETIME.code)}})
            : synth_node(ic, get_line(node), {{la::POINTEE.code, node.get(la::POINTEE.code)}});
        return make_ref(false, resolve_type(map_of(inner_node)));
    }

    // Rust's slice WF: the element is Sized (E0277), as an array's.
    auto sized_slice_elem = [&](TypeRef elem) {
        if (type_is_unsized(elem))
            error(std::format("the size for values of type `{}` cannot be known at compilation time (E0277): "
                              "a slice element must have a statically known size", type_display(elem)));
    };
    if (tc == la::SLICE_TYPE) {
        auto elem = node.has_key(la::TYPE) ? resolve_type(map_of(node.get(la::TYPE.code))) : error_t();
        sized_slice_elem(elem);
        bool is_mut = false;
        if (node.has_key(la::MUTPTR)) { AnyVal mv = node.get(la::MUTPTR.code); is_mut = !mv.is_null() && mv.is_value() && mv.as_value<uint8_t>() != 0; }
        // THE REGION SLOT. `slice_type` in logos.peg has captured the lifetime
        // into a LIFETIME slot since L2 — its own comment says "downstream sema
        // currently doesn't enforce slice-with-lifetime distinctly from plain
        // &[T]". The AST always carried it; only the TYPE had nowhere to put it.
        std::string slt;
        if (node.has_key(la::LIFETIME))
            slt = std::string(str_of(node.get(la::LIFETIME.code)));
        logos::probe::census(slt.empty() ? "regslot.slicetype.elided"
                                         : "regslot.slicetype.written");
        // `*const [T]` / `*mut [T]` (ADR 0028): the raw twin of `&[T]`.
        if (node.has_key(la::RAW_PTR)) return make_ptr(is_mut, make_unsized_slice_type(elem));
        return make_slice_type(elem, is_mut, std::move(slt));
    }

    if (tc == la::UNSIZED_SLICE_TYPE) {
        // Phase 1B: bare `[T]` — unsized slice type. Valid only when the
        // surrounding context explicitly opts in via `unsized_ok_` (e.g. a
        // turbofish type argument bound for a `T: ?Sized` parameter — Phase
        // 1B-2). Any other position (function param/return type, local-var
        // type ascription, struct/enum field, type alias RHS, etc.) is a
        // hard error: unsized types have no size and cannot occupy value
        // positions. The `&[T]` / `*const [T]` / `*mut [T]` syntaxes are
        // handled by SLICE_TYPE above and never reach this branch.
        auto elem = node.has_key(la::TYPE)
            ? resolve_type(map_of(node.get(la::TYPE.code)))
            : error_t();
        sized_slice_elem(elem);
        if (!unsized_ok_) {
            error(std::format(
                "the type `[{}]` is unsized: it cannot be used by value. "
                "Wrap it in a reference (`&[{}]`) or pointer "
                "(`*const [{}]` / `*mut [{}]`).",
                type_display(elem), type_display(elem),
                type_display(elem), type_display(elem)));
            // Continue with the unsized type so downstream type-checking
            // can still produce useful diagnostics; the error above is the
            // load-bearing signal.
        }
        return make_unsized_slice_type(elem);
    }

    if (tc == la::PAREN_TYPE) {
        // B-ty-09: `(T)` — paren-wrapped type, structurally same as T.
        if (!node.has_key(la::TYPE)) return error_t();
        return resolve_type(map_of(node.get(la::TYPE.code)));
    }

    if (tc == la::TUPLE_TYPE) {
        // (A...) — variadic-arity tuple target for `impl<A...> Trait
        // for (A...)`. Represented as a Tuple with a single TypeVar
        // element naming the pack. Variadic-ness is recovered from
        // the surrounding impl's TypeParam.is_variadic flag.
        if (node.has_key(la::IS_VARIADIC) &&
            node.get(la::IS_VARIADIC.code).as_value<uint8_t>() != 0 &&
            node.has_key(la::NAME)) {
            std::string pack_name(str_of(node.get(la::NAME.code)));
            LogosTypeBuilder tv;
            tv.kind = LogosType::Kind::TypeVar;
            tv.type_var_name = pack_name;
            std::vector<TypeRef> elems;
            elems.push_back(pool_->alloc(std::move(tv)));
            return make_tuple_type(std::move(elems));
        }
        if (!node.has_key(la::ITEMS))
            return void_t();  // () = unit/void type
        std::vector<TypeRef> elems;
        auto items = arr_of(node.get(la::ITEMS.code));
        const bool dst_tail = tuple_dst_tail_ok_;
        tuple_dst_tail_ok_ = false;
        const bool row = column_row_tuple_;   // a container column's own tuple: a row, not a value
        column_row_tuple_ = false;
        if (items.size() == 0) return void_t();
        for (uint64_t i = 0; i < items.size(); ++i) {
            const bool was_ok = unsized_ok_;
            if (dst_tail && i + 1 == items.size()) unsized_ok_ = true;   // the DST tail
            elems.push_back(resolve_type(map_of(items.get(i))));
            unsized_ok_ = was_ok;
            // Rust's tuple WF: every element but the last is Sized (E0277). A bare
            // `[T]` outside an unsized-ok position was refused by its own arm.
            TypeRef e = elems.back();
            if (!row && i + 1 < items.size() && type_is_unsized(e) &&
                (unsized_ok_ || e.kind() != LogosType::Kind::UnsizedSlice))
                error(std::format("the size for values of type `{}` cannot be known at compilation time (E0277): "
                                  "only the last element of a tuple may be unsized", type_display(e)));
        }
        return make_tuple_type(std::move(elems));
    }

    if (tc == la::DYN_TYPE) {
        auto tname = trait_slot_name_(node);
        refuse_ambiguous_trait_(tname);
        // A trait renamed by `use pkg.Trait as Alias;`: the object type names the
        // trait itself — its name and its package (the identity pair). A written
        // path (`dyn pkg.path.Tr`) names them too.
        std::string tpkg;
        if (auto c = tname.rfind("::"); c != std::string::npos) {
            tpkg = tname.substr(0, c);
            tname = tname.substr(c + 2);
        } else if (renamed_alias_(tname)) {
            const auto target = cur_imports_.item_aliases[tname];
            tpkg = target.first;
            tname = target.second;
        }
        const std::string tkey = tpkg.empty() ? tname : tpkg + "::" + tname;
        // ADR 0052 D5: `dyn Fn(A..) -> R` is the trait object of the lang item
        // `Fn<A..>` with `Output = R` (Output is FnOnce's; a supertrait binding),
        // as rustc's `dyn Fn<(A..,), Output = R>`. A user trait of the same name
        // is not the lang item (#438) and takes the general path unchanged.
        std::vector<TypeRef> args;
        std::vector<std::pair<std::string, TypeRef>> dyn_binds;   // `dyn P<Out = i64>`
        const bool fn_family = (tname == "Fn" || tname == "FnMut" || tname == "FnOnce") &&
                               trait_key_is_lang_item(canonical_trait_name(tname), fn_family_lang(tname));
        if (fn_family) {
            if (node.has_key(la::PARAMS)) {
                auto params_node = map_of(node.get(la::PARAMS.code));
                if (params_node.has_key(la::ITEMS)) {
                    auto items = arr_of(params_node.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < items.size(); ++i) args.push_back(resolve_type_arg_(map_of(items.get(i))));
                }
            }
            dyn_binds.emplace_back("Output", node.has_key(la::RET_TYPE)
                                                 ? resolve_type(map_of(node.get(la::RET_TYPE.code))) : void_t());
        }
        // KNOWN GAP (adversarial #1, H): this is a BARE-name lookup — a
        // package-local trait colliding with a prelude/imported name (user
        // `trait Sub` vs ops `Sub`) registers under its pkg-qualified key
        // (B-mv-02), so `dyn Sub` here silently resolves to the PRELUDE
        // trait and method calls through the dyn fail with "trait 'Sub'
        // has no method". Canonicalizing here alone is NOT enough: the
        // qualified name must also flow through lower_trait_def (bare
        // traits_.find + bare td.name), the upcast compatibility check,
        // and mlir-gen's vtable registry keys — else dispatch segfaults
        // (probe p2). Needs the full chokepoint sweep; see
        // docs/track3-gaps (dyn-local-trait-shadowing).
        if (!resolve_trait(tkey))
            error(std::format("unknown trait '{}' in &dyn type", tname));
        // Optional type-args: &dyn Trait<T,…> — same shape as Struct<T,…>.
        // logos-core 2.4(c): the grammar now also collects per-bound AUTO_TRAIT_BOUND
        // (`+ Send`/`+ Sync`/…) and AUTO_LIFE_BOUND (`+ 'a`) nodes into the
        // SAME ITEMS array. Filter by CODE here to bucket them: type-args drive
        // the TraitObject's type_args; AUTO_TRAIT_BOUND folds into the bound
        // set we'll fold into TraitObject's const_val (Send / Sync bits); the
        // lifetime bound is recorded for future §2.1 region_infer wiring.
        bool req_send = false, req_sync = false;
        std::string plus_lt;
        std::vector<std::string> trait_lts;
        // `dyn for<'a> Keep<'a>`: a binder is the object's OWN region, renamed apart as a fn
        // pointer's is (mint_fnptr_binder), so the unsize can ask the impl to hold for it.
        std::vector<std::string> dyn_binders;
        read_hrtb_binders_(node, dyn_binders);
        std::unordered_map<std::string, std::string> dyn_binder_tok;
        SemaLifetimeSubst dyn_binder_ls;   // the same renaming inside the trait's type arguments
        for (auto& b : dyn_binders) {
            auto [it, fresh] = dyn_binder_tok.try_emplace(outlives_norm(b));
            if (fresh) it->second = mint_fnptr_binder(b);
            dyn_binder_ls[b] = it->second;
            dyn_binder_ls[outlives_norm(b)] = it->second;
        }
        if (node.has_key(la::ITEMS)) {
            auto items = arr_of(node.get(la::ITEMS.code));
            for (uint64_t i = 0; i < items.size(); ++i) {
                auto item = map_of(items.get(i));
                int32_t ic = code_of(item);
                // B63.3: HRTB binder sub-node (from `for<...>` prefix) gets
                // collected by $...; it has no CODE. Skip.
                if (ic < 0) continue;
                if (ic == la::TRAIT_QUAL_SEG) continue;   // the trait's path, collected by $...
                // A LIFETIME at trait-arg position (`dyn Store<'a>`) is no part of the
                // type's identity (types_equal ignores lifetime_args) but is one of its
                // REGIONS: dropped, `&mut dyn Store<'a>` widened to `<'static>` freely.
                if (ic == la::LIFETIME_PARAM) {
                    if (auto nv = item.get(la::NAME.code); !nv.is_null()) {
                        std::string l(str_of(nv));
                        if (auto it = dyn_binder_tok.find(outlives_norm(l)); it != dyn_binder_tok.end()) l = it->second;
                        trait_lts.emplace_back(std::move(l));
                    }
                    continue;
                }
                // logos-core 2.4(c) bounds — filter out and collect.
                if (ic == la::AUTO_TRAIT_BOUND.code) {
                    auto bname = std::string(str_of(item.get(la::NAME.code)));
                    if (bname == "Send") req_send = true;
                    else if (bname == "Sync") req_sync = true;
                    // Beyond the principal trait a trait object names auto
                    // traits only (E0225); the others are no-ops here.
                    else if (auto* bti = find_trait_by_name(bname).second; !bti)
                        error(std::format("unknown trait '{}' in `dyn {}` (E0405)", bname, tname));
                    else if (!bti->is_auto && !trait_key_is_lang_item(bname, "sized"))
                        error(std::format("only auto traits can be used as additional traits in a "
                                          "trait object: `dyn {} + {}` (E0225)", tname, bname));
                    continue;
                }
                if (ic == la::ASSOC_EQ_BIND) {
                    dyn_binds.emplace_back(std::string(str_of(item.get(la::NAME.code))),
                                           item.has_key(la::TYPE) ? resolve_type(map_of(item.get(la::TYPE.code))) : TypeRef{});
                    continue;
                }
                if (ic == la::ASSOC_BOUND) {
                    error(std::format("associated type bounds are not allowed in `dyn` types (E0229): `dyn {}<{}: ..>`",
                                      tname, str_of(item.get(la::NAME.code))));
                    continue;
                }
                if (ic == la::AUTO_LIFE_BOUND.code) {
                    // E0226: a trait object takes ONE explicit lifetime bound.
                    // `dyn Is<'a> + 'b + 'c` used to keep the last one silently.
                    if (item.has_key(la::NAME) && !plus_lt.empty())
                        error(std::format("only a single explicit lifetime bound is permitted on "
                                          "`dyn {}` (E0226)", tname));
                    if (item.has_key(la::NAME)) plus_lt = std::string(str_of(item.get(la::NAME.code)));
                    continue;
                }
                if (!fn_family) {   // `Fn(A) -> R`'s types are PARAMS / RET_TYPE
                    args.push_back(resolve_type_arg_(item));
                    if (!dyn_binder_ls.empty() && args.back()) args.back() = subst_type_sema(args.back(), {}, dyn_binder_ls);
                    const SemaTraitInfo* ati = resolve_trait(tpkg.empty() ? tname : tpkg + "::" + tname);
                    if (!ati) ati = find_trait_iter_scoped(tname);
                    if (ati && args.size() <= ati->type_params.size())
                        check_const_arg_(ati->type_params[args.size() - 1], args.back(), item);
                }
            }
        }
        // ADR 0055 R5c: bare `dyn Trait` is the unsized type wherever it is written
        // (`Box<dyn Tr>`, `size_of::<dyn Tr>`); `&dyn Trait` is a reference to it.
        // The bindings in the trait's associated-type order (gat_args): with any
        // given, every one must be (rustc E0191), and each must name one (E0220).
        std::vector<TypeRef> binds;
        std::string bind_names;   // `Out,Len` — for type_str (not part of the identity)
        {   // ADR 0047 D6: E0191 whether or not any binding is written.
            const SemaTraitInfo* bti = resolve_trait(tpkg.empty() ? tname : tpkg + "::" + tname);
            if (!bti) bti = find_trait_iter_scoped(tname);
            if (bti) {
                const auto items = dyn_assoc_items_(bti, args);
                for (auto& [bn, bt] : dyn_binds)
                    if (std::none_of(items.begin(), items.end(), [&](const DynAssocItem& i) { return i.name == bn; }))
                        error(std::format("associated type `{}` not found for `{}` (E0220)", bn, tname));
                for (auto& it : items) {
                    TypeRef got = nullptr;
                    for (auto& [bn, bt] : dyn_binds) if (bn == it.name) got = bt;
                    if (!got) {
                        error(std::format("the value of the associated type `{}` in `{}` must be specified (E0191)",
                                          it.name, it.decl->name));
                        got = error_t();
                    }
                    binds.push_back(got);
                    bind_names += (bind_names.empty() ? "" : ",") + it.name;
                }
            }
        }
        // An unwritten trait lifetime is elided (`dyn Store` for `Store<'a>`): its slot stays.
        if (const SemaTraitInfo* lti = resolve_trait(tkey))
            while (trait_lts.size() < lti->lifetime_params.size()) trait_lts.emplace_back();
        auto with_binds = [&](TypeRef o) {
            o = with_obj_trait_lts_(o, trait_lts);
            if (binds.empty() || !o) return o;
            auto b = TypeRef(o).to_builder();
            b.gat_args = binds;
            b.assoc_type_name = bind_names;
            return pool_->alloc(std::move(b));
        };
        // P2-15: forming a `&dyn Trait` fat trait object requires Trait to be
        // object-safe (dyn-compatible). A non-object-safe method has no vtable
        // slot → dispatch would crash; reject at the type-resolution point.
        // ADR 0047 D6: the unsized form (`Box<dyn Tr>`'s argument) too.
        check_trait_object_safe(tkey);
        // ADR 0047 D1: `&dyn Tr` written as a Box / Rc / Arc argument is the borrowed
        // object, never the unsized pointee (`Box<&dyn Tr>` owns a reference).
        if (!(node.has_key(la::IS_REF) && !node.get(la::IS_REF.code).is_null() &&
              node.get(la::IS_REF.code).as_value<int32_t>() != 0)) {
            // rustc: an elided object lifetime with no default from its container
            // is inferred in a body (`let b: Box<dyn Tr> = ..`), 'static elsewhere.
            if (plus_lt.empty() && body_objlt_infer_ && !in_item_signature_) plus_lt = "'_";
            return with_binds(make_unsized_dyn_type(tname, std::move(args), req_send, req_sync, plus_lt, tpkg));
        }
        // THE REGION SLOT: `dyn_type`'s `&'a dyn Trait` alts capture LIFETIME.
        std::string dlt;
        if (node.has_key(la::LIFETIME))
            dlt = std::string(str_of(node.get(la::LIFETIME.code)));
        logos::probe::census(dlt.empty() ? "regslot.dyntype.elided"
                                         : "regslot.dyntype.written");
        // The `+ 'b` is the object's own bound, not the borrow's region (an
        // elided `&` is minted later; `&'r dyn Tr` defaults the bound to 'r).
        return dyn_mut_(with_obj_lt_(make_ref(false, with_binds(make_unsized_dyn_type(tname, std::move(args),
                                          req_send, req_sync, {}, tpkg)), dlt), plus_lt),
                        node.has_key(la::IS_MUT) && !node.get(la::IS_MUT.code).is_null() &&
                            node.get(la::IS_MUT.code).as_value<int32_t>() != 0);
    }

    if (tc == la::TAGGED_TYPE) {
        // &tagged<TS> Trait — thin pointer with tag-based dispatch.
        // struct_name = tag system type name; trait_name = dispatched trait name.
        auto tname = std::string(str_of(node.get(la::NAME.code)));
        if (!resolve_trait(tname))
            error(std::format("unknown trait '{}' in &tagged type", tname));
        // Resolve the tag system type (used to check it's a struct).
        TypeRef ts_type = nullptr;
        if (node.has_key(la::TYPE.code))
            ts_type = resolve_type(map_of(node.get(la::TYPE.code)));
        std::string ts_name = ts_type ? std::string(TypeRef(ts_type).struct_name()) : "";
        if (ts_name.empty())
            error("&tagged<TS> Trait: TS must be a concrete struct type");
        LogosTypeBuilder t;
        t.kind       = LogosType::Kind::TaggedPtr;
        t.struct_name = ts_name;   // tag system type name
        t.trait_name  = tname;     // dispatched trait name
        // THE REGION SLOT — `&'a tagged<TS> Trait`. The grammar's tagged_type
        // has no LIFETIME alt today, so this site records nothing and its
        // census bucket is the measurement saying so.
        if (node.has_key(la::LIFETIME)) {
            std::string tlt(str_of(node.get(la::LIFETIME.code)));
            logos::probe::census("regslot.taggedtype.written");
            if (logos::probe::arm_regslot()) t.lifetime = std::move(tlt);
        } else {
            logos::probe::census("regslot.taggedtype.elided");
        }
        return pool_->alloc(std::move(t));
    }

    if (tc == la::IMPL_TYPE) {
        auto tname = trait_slot_name_(node);
        // g4/K5: at PARAMETER position, `impl <bound>` desugars to a fresh
        // synthetic generic type-param bounded by <bound> — an `impl Trait`
        // param is exactly a once-used generic. resolve_type captures the full
        // bound (Fn-family signature / generic args) the same way a type-param
        // bound does, via read_trait_bound_args. RETURN position (flag off)
        // keeps the dedicated ImplTrait handling below.
        if (impl_param_desugar_active_) {
            TypeParam tp;
            tp.name = "__impl_" + std::to_string(pending_impl_trait_params_.size());
            tp.implicit_sized = true;
            TraitBound tb;
            tb.trait_name = tname;
            read_trait_bound_args(node, tb);
            tp.bounds.push_back(std::move(tb));
            read_impl_more_bounds_(node, tp);
            auto tv = make_typevar(tp.name);
            pending_impl_trait_params_.push_back(std::move(tp));
            return tv;
        }
        if (rpit_bounds_sink_) {   // ADR 0041: the opaque type's bounds, read where written
            TypeParam tp;
            TraitBound tb;
            tb.trait_name = tname;
            if (!tname.empty()) { read_trait_bound_args(node, tb); tp.bounds.push_back(std::move(tb)); }
            read_impl_more_bounds_(node, tp);
            rpit_bounds_sink_->push_back(std::move(tp));
        }
        LogosTypeBuilder t;
        t.kind = LogosType::Kind::ImplTrait;
        t.struct_name = tname;  // reuse struct_name to store trait name
        return pool_->alloc(std::move(t));
    }

    // ADR 0052 D7: `|T| -> R` is not a Rust type (the parser keeps the spelling, a superset).
    if (tc == la::CLOSURE_TYPE) {
        std::string ps;
        if (node.has_key(la::PARAMS)) {
            auto params_node = map_of(node.get(la::PARAMS.code));
            if (params_node.has_key(la::ITEMS)) {
                auto items = arr_of(params_node.get(la::ITEMS.code));
                for (uint64_t i = 0; i < items.size(); ++i)
                    ps += (i ? ", " : "") + type_str(resolve_type(map_of(items.get(i))));
            }
        }
        std::string rs;
        if (node.has_key(la::RET_TYPE)) {
            TypeRef r = resolve_type(map_of(node.get(la::RET_TYPE.code)));
            if (r && r.kind() != LogosType::Kind::Void) rs = " -> " + type_str(r);
        }
        const std::string sig = "Fn(" + ps + ")" + rs;
        error(std::format("a closure type cannot be written; use Box<dyn {0}>, impl {0} or a generic F: {0}", sig));
        return error_t();
    }

    if (tc == la::FN_PTR_TYPE) {
        // fn(T1, T2) -> R — bare function pointer, single ptr in LLVM.
        // Reuse closure_params / closure_ret fields.
        LogosTypeBuilder t;
        t.kind = LogosType::Kind::FnPtr;
        // G158-11 kept the `unsafe` qualifier only as a parsed key; it is the
        // type's (calling one needs `unsafe`, E0133; a safe pointer coerces to
        // it, not back).
        if (node.has_key(la::IS_UNSAFE)) {
            AnyVal uv = node.get(la::IS_UNSAFE.code);
            t.mut_ptr = !uv.is_null() && uv.is_value() && uv.as_value<uint8_t>() != 0;
        }
        // T2-23: `extern "ABI" fn(...)` carries the ABI on VALUE. The ABI is
        // part of the fn-pointer TYPE IDENTITY (Rust: `extern "C" fn()` ≠
        // `fn()`), stored in the FnPtr-unused `struct_name` slot and folded
        // into the TypeUID + equality below. The default Logos fn-pointer
        // (no `extern`) and `extern "Rust"` are the SAME type → normalize
        // both to "" so existing FnPtr identities are unchanged; only a
        // genuinely foreign ABI ("C"/"C-unwind"/"system") gets a tag.
        if (node.has_key(la::VALUE)) {
            std::string_view raw = str_of(node.get(la::VALUE.code));
            if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
                raw = raw.substr(1, raw.size() - 2);
            // Same accepted set as extern-fn DECLs (validate_abi). On the
            // x86-64-SysV target these all share one calling convention, so
            // the cconv is the default and no MLIR cconv attr is needed; a
            // non-SysV ABI would require cross-target codegen, so it's
            // rejected here rather than silently mis-lowered.
            if (!known_abi_(raw)) {
                error(std::format("unsupported ABI string \"{}\" on fn-pointer "
                    "type — expected \"C\", \"C-unwind\", \"system\", "
                    "\"system-unwind\", or \"Rust\"", raw));
            }
            if (raw != "Rust") t.struct_name = std::string(raw);
        }
        if (node.has_key(la::PARAMS)) {
            auto params_node = map_of(node.get(la::PARAMS.code));
            if (params_node.has_key(la::ITEMS)) {
                auto items = arr_of(params_node.get(la::ITEMS.code));
                for (uint64_t i = 0; i < items.size(); ++i)
                    t.closure_params.push_back(resolve_type(map_of(items.get(i))));
            }
        }
        t.closure_ret = node.has_key(la::RET_TYPE)
            ? resolve_type(map_of(node.get(la::RET_TYPE.code)))
            : void_t();
        if (node.has_key(la::IS_VARIADIC)) {
            // C-variadic: the C ABIs only (rustc: "C-variadic function must have
            // a compatible calling convention").
            if (!c_variadic_abi_(t.struct_name))
                error(std::format("C-variadic fn-pointer type needs the \"C\" or \"C-unwind\" ABI, "
                                  "not \"{}\"", t.struct_name.empty() ? "Rust" : t.struct_name));
            t.enum_name = std::string(TypeRef::C_VARIADIC_MARK);
        }
        // A `for<'r>` binder is this type's OWN region, not the enclosing scope's 'r: renamed apart. PROBES.md 2026-09-14k.
        if (node.has_key(la::HRTB_BINDERS)) {
            SemaLifetimeSubst hb_;
            auto hav_ = node.get(la::HRTB_BINDERS.code);
            if (!hav_.is_null() && map_of(hav_).has_key(la::ITEMS)) {
                auto hi_ = arr_of(map_of(hav_).get(la::ITEMS.code));
                for (uint64_t i = 0; i < hi_.size(); ++i) {
                    auto av_ = hi_.get(i);
                    if (av_.is_null()) continue;
                    std::string b_;
                    if (av_.is_value()) b_ = std::string(str_of(av_));
                    else if (map_of(av_).has_key(la::NAME)) b_ = std::string(str_of(map_of(av_).get(la::NAME.code)));
                    if (b_.empty()) continue;
                    const std::string tok_ = mint_fnptr_binder(b_);
                    hb_[b_] = tok_;
                    hb_[outlives_norm(b_)] = tok_;
                }
            }
            if (!hb_.empty()) {
                logos::probe::census("fnptr.hrtb.renamed");
                for (auto& p : t.closure_params) p = subst_type_sema(p, {}, hb_);
                t.closure_ret = subst_type_sema(t.closure_ret, {}, hb_);
            }
        }
        // E0106 on a fn-pointer type's written return, >= 2 distinct input
        // lifetimes. The 0-input form (`fn() -> &T`) is left as the fn-signature
        // rule leaves it: pinned legal by spec/pass/generic_2.
        if (node.has_key(la::RET_TYPE) && ast_elided_ref_(map_of(node.get(la::RET_TYPE.code))) &&
            distinct_input_lts_(t.closure_params) >= 2)
            error("missing lifetime specifier (E0106): this fn-pointer type's return type contains a borrowed value with an elided lifetime and no single input lifetime to borrow from");
        return pool_->alloc(std::move(t));
    }

    // const-length-overhaul: a braced const-generic ARGUMENT expression
    // (`f::<{ N + 1 }>()`) arrives here as a PAREN_EXPR / BINOP / UNARY node.
    // Fold it to an IntLit when concrete; otherwise carry it as a ConstVar
    // whose name is the postfix encoding (never a type-expression), folded to
    // IntLit at mono when the param binds — the const-arg analog of a deferred
    // array length.
    if (tc == la::PAREN_EXPR || tc == la::BINOP || tc == la::UNARY) {
        auto post = build_const_expr_postfix(node);
        if (!post) return error_t();
        if (auto folded = eval_len_postfix(*post, [](std::string_view) { return std::optional<int64_t>{}; })) {
            LogosTypeBuilder t; t.kind = LogosType::Kind::IntLit; t.const_val = *folded;
            return pool_->alloc(std::move(t));
        }
        LogosTypeBuilder t; t.kind = LogosType::Kind::ConstVar;
        t.type_var_name = std::string(ARR_LEN_EXPR_PFX) + *post;
        return pool_->alloc(std::move(t));
    }
    if (tc == la::LIT_INT) {
        auto sv = str_of(node.get(la::VALUE.code));
        LogosTypeBuilder t; t.kind = LogosType::Kind::IntLit;
        int64_t v = parse_int_literal(sv);
        if (node.has_key(la::LO_NEG)) {
            AnyVal av = node.get(la::LO_NEG.code);
            if (!av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0)
                v = -v;
        }
        t.const_val = v;
        return pool_->alloc(std::move(t));
    }

    if (tc == la::ARR_TYPE) {
        auto elem = node.has_key(la::TYPE)
                     ? resolve_type(map_of(node.get(la::TYPE.code)))
                     : error_t();
        // ONE resolver, shared with the expression position. Everything the
        // old inline code knew — literals, sizeof...(P), metacall, module
        // consts, const-generic params — lives in resolve_array_len now.
        // Rust's array WF: the element is Sized (E0277); a bare `[T]` was refused by its arm.
        if (type_is_unsized(elem) &&
            (unsized_ok_ || elem.kind() != LogosType::Kind::UnsizedSlice))
            error(std::format("the size for values of type `{}` cannot be known at compilation time (E0277): "
                              "an array element must have a statically known size", type_display(elem)));
        auto len = resolve_array_len(node.has_key(la::SIZE)
                                      ? map_of(node.get(la::SIZE.code))
                                      : writ::TinyMapView{});
        if (!len.ok) return make_array(elem, 1, std::string());
        return make_array(elem, len.value, len.symbolic);
    }

    if (tc == la::ASSOC_TYPE_REF) return resolve_type_assoc_ref(node);

    // <ElemType>[] and <K,V>{} — Writ typed container type-expressions.
    // Resolved to a special Struct type: struct_name="WritArr"/"WritMap",
    // type_args[0] = elem/key type, type_args[1] = val type (map only).
    // The result type of an `as <T>[]` cast is always Writ (owning zone).
    if (tc == la::WRIT_ARR_TYPE) {
        auto elem_name = str_of(node.get(la::TYPE.code));
        // Resolve element type — must be a known Writ scalar type name.
        static const StrMap<const char*> arr_elem_map = {
            {"I8",  "ArrayI8"},  {"U8",  "ArrayU8"},
            {"I16", "ArrayI16"}, {"U16", "ArrayU16"},
            {"U32", "ArrayU32"}, {"I32", "ArrayI32"},
            {"I64", "ArrayI64"}, {"U64", "ArrayU64"},
            {"F32", "ArrayF32"}, {"F64", "ArrayF64"},
        };
        auto it = arr_elem_map.find(std::string(elem_name));
        if (it == arr_elem_map.end()) {
            error(std::format("<{}>[] type: unsupported element type '{}'; "
                              "supported: I8/U8/I16/U16/I32/U32/I64/U64/F32/F64",
                              elem_name, elem_name));
            return error_t();
        }
        // Resolve the underlying logos primitive type for the element.
        TypeRef elem_t = nullptr;
        if      (elem_name == "I8")  elem_t = prim(LogosType::Kind::I8);
        else if (elem_name == "U8")  elem_t = prim(LogosType::Kind::U8);
        else if (elem_name == "I16") elem_t = prim(LogosType::Kind::I16);
        else if (elem_name == "U16") elem_t = prim(LogosType::Kind::U16);
        else if (elem_name == "U32") elem_t = prim(LogosType::Kind::U32);
        else if (elem_name == "I32") elem_t = prim(LogosType::Kind::I32);
        else if (elem_name == "I64") elem_t = prim(LogosType::Kind::I64);
        else if (elem_name == "U64") elem_t = prim(LogosType::Kind::U64);
        else if (elem_name == "F32") elem_t = prim(LogosType::Kind::F32);
        else if (elem_name == "F64") elem_t = prim(LogosType::Kind::F64);
        else elem_t = error_t();
        // Result type: struct LogosType with special name "WritArr".
        return make_synth_generic_struct("WritArr", {elem_t});
    }
    if (tc == la::WRIT_MAP_TYPE) {
        auto key_name = str_of(node.get(la::TYPE.code));
        auto val_name = node.has_key(la::RET_TYPE.code)
            ? str_of(node.get(la::RET_TYPE.code)) : std::string_view{"AnyVal"};
        // C6-fix1: removed "Varchar" — it was advertised as supported but key_t
        // resolution only handled "I32", producing silent error_t() for Varchar.
        static const StrMap<const char*> map_key_map = {
            {"I32", "I32"}, {"U32", "U32"}, {"I64", "I64"}, {"U64", "U64"},
        };
        if (map_key_map.find(std::string(key_name)) == map_key_map.end()) {
            error(std::format("<{},{}>" "{{}} type: unsupported key type '{}'; "
                              "supported: I32/U32/I64/U64", key_name, val_name, key_name));
            return error_t();
        }
        TypeRef key_t = nullptr;
        if      (key_name == "I32") key_t = prim(LogosType::Kind::I32);
        else if (key_name == "U32") key_t = prim(LogosType::Kind::U32);
        else if (key_name == "I64") key_t = prim(LogosType::Kind::I64);
        else if (key_name == "U64") key_t = prim(LogosType::Kind::U64);
        else key_t = error_t();
        TypeRef val_t = nullptr;
        if (val_name == "AnyVal") {
            val_t = make_synth_struct("AnyVal");
        } else {
            // C6-fix2: emit error for unsupported val type (previously silent error_t()).
            error(std::format("<{},{}>" "{{}} type: unsupported val type '{}'; "
                              "supported: AnyVal", key_name, val_name, val_name));
            return error_t();
        }
        return make_synth_generic_struct("WritMap", {key_t, val_t});
    }

    if (tc == la::PACK_EXPAND) {
        // T... in type-arg position — refer to a variadic type parameter
        // currently in scope. Sema yields the TypeVar; mono expands it via
        // cur_packs_ at call sites that iterate type_args.
        auto name = std::string(str_of(node.get(la::NAME.code)));
        auto it = current_type_params_.find(name);
        if (it == current_type_params_.end()) {
            error(std::format("pack expand: undefined type parameter '{}'", name));
            return error_t();
        }
        return it->second;
    }

    if (tc == la::TYPE_REF) {
        auto name = str_of(node.get(la::NAME.code));
        // T2-28 (Increment 3): a fully-qualified type `pkg.path.Type` arrives
        // with NAME = first segment + QUAL_PARTS = the rest; the LAST segment is
        // the type. The package prefix is dropped (resolution is by type name).
        std::string qual_type_buf;
        if (node.has_key(la::QUAL_PARTS)) {
            auto parts = arr_of(node.get(la::QUAL_PARTS.code));
            if (parts.size() >= 1) {
                qual_type_buf = std::string(
                    str_of(map_of(parts.get(parts.size() - 1)).get(la::NAME.code)));
                name = qual_type_buf;
            }
        }
        // The package the path names (or a renamed import's) pins the head.
        std::string head_buf(name);
        std::optional<TypePin> head_pin;
        if (auto hp = type_head_pkg_(head_buf, qual_prefix_(str_of(node.get(la::NAME.code)), node))) {
            head_pin.emplace(this, head_buf, *hp);
            name = head_buf;
        }
        // `_` as a type — Rust's placeholder for type inference (`let x:
        // Vec<_> = Vec::<i32>::new();`). Sema renders it as `Kind::InferredType`
        // and `types_compatible` is permissive on either side; downstream
        // context (annotation-RHS unification, generic-arg inference) is
        // expected to resolve it (logos-core 1.3).
        // E0121 analog: in item-signature position (fn params / return /
        // const item type) there is no inference context — reject instead
        // of letting InferredType leak into mono/mlir-gen (pre-fix:
        // `fn f(x: _)` was a mlir-gen SIGSEGV, `-> _` leaked `_` into the
        // body's typing).
        if (name == "_") {
            if (in_item_signature_) {
                error("the type placeholder `_` is not allowed within types "
                      "on item signatures (E0121): type must be known at "
                      "this position");
                return error_t();
            }
            return inferred_t();
        }
        if (name == "Self") {
            auto tvit = current_type_params_.find("Self");
            if (tvit != current_type_params_.end()) return tvit->second;
        }
        // A macro expansion's type names a lang item, never a homonym in scope
        // (ADR 0030 L0: expansion hygiene).
        if (hir_origin_(node) == hir::Origin::Macro)
            if (const LangItem* li = lang_item(name); li && li->target == AttrTarget::Struct)
                return make_struct_type(li->name, li->package);
        // Q1 row 4: the HIR resolved the name once (RES = `pkg::Name`). A
        // non-generic struct / datatype / enum is built from that identity —
        // the import-tier privacy check lookup_qualified_ made, made here; an
        // alias or a generic (its defaults) takes the full lookup below.
        if (node.has_key(la::RES)) {
            std::string res(str_of(node.get(la::RES.code)));
            auto sep = res.rfind("::");
            if (sep != std::string::npos) {
                std::string pkg = res.substr(0, sep), nm = res.substr(sep + 2);
                auto priv = [&](auto* info) {
                    if (pkg != cur_package_ && !pkg.empty())
                        check_pub_access(info->vis, info->package, nm, pkg_module_(pkg));
                };
                if (auto it = structs_.find(type_id(pkg, nm)); it != structs_.end() && it->second.type_params.empty()) {
                    priv(&it->second);
                    return make_struct_type(nm, pkg);
                }
                if (auto it = datatypes_.find(type_id(pkg, nm)); it != datatypes_.end() && it->second.type_params.empty()) {
                    priv(&it->second);
                    return make_datatype_type(nm, pkg);
                }
                if (auto it = enums_.find(type_id(pkg, nm)); it != enums_.end() && it->second.type_params.empty())
                    return make_enum_type(nm, pkg);
            }
        }
        auto t = lookup_type_by_name(name);
        if (t) return t;
        // A const item in scope where a type was asked (`B<SIZE>`, `B::<SIZE>`, an
        // impl header's `Tr<SIZE>`), metaprogram round or not: it names no type.
        // the const-generic argument it denotes, as rustc reads a bare path in
        // a generic-argument slot (the braced `B::<{SIZE}>` already was one).
        if (writ::TinyMapView cv = generic_arg_depth_ > 0 ? resolve_const_value(name) : writ::TinyMapView{};
            !cv.is_null()) {
            if (auto v = ctfe_eval_const(cv, holder_)) {
                LogosTypeBuilder t; t.kind = LogosType::Kind::IntLit; t.const_val = v.value().i;
                return pool_->alloc(std::move(t));
            }
        }
        // See #20 sister site below: in metaprog discovery loop, swallow
        // unknown-type silently across all asts — the type may be
        // synthesised by a hook later. Final non-metaprog sema pass
        // catches real errors.
        //
        // #62: in ITEM-SIGNATURE position (struct/enum/schema fields, fn
        // params/return — everything the collect walk resolves under
        // ItemSignatureGuard) the swallow is NOT silence any more. The
        // Kind::Error it answers is FROZEN into SemaStructInfo.fields by
        // collect, and if no later round re-walks the item, the recording
        // sweep sizes the struct off the Error field ({8,8} `[declined]
        // <kind 46>` in the layout ledger — a 72-byte emitted LeafWalk
        // state struct measured at 8). So record the DEMAND, exactly the
        // typeof-container pattern above (note_pending_ at the deferral):
        // prog.has_pending() forces a retry round in which the item
        // re-collects with the type present, and a demand still standing
        // when the fixpoint stops is refused BY NAME by main()'s
        // post-fixpoint sweep / the final strict sema ("unknown type")
        // instead of surviving as a mis-sized layout. Body positions keep
        // the plain swallow — they are re-typed from scratch by the final
        // sema and freeze nothing. alias-decl RHS keeps it too (the alias
        // re-resolves at its use site; see alias_decl_resolve_).
        if (metaprog_mode_) {
            if (in_item_signature_ && !alias_decl_resolve_)
                note_pending_("emitted-type",
                              std::format("the type '{}'", name),
                              "a metaprogram round");
            return error_t();
        }
        // Bug 4 fix: give a more informative error when a generic alias is used
        // without its required type arguments.
        auto ait = alias_find(name);
        if (ait != type_aliases_.end() &&
            (!ait->second.type_params.empty() || !ait->second.lifetime_params.empty()))
            error(std::format("generic type alias '{}' requires type arguments", name));
        else
            error(std::format("unknown type '{}'", name));
        return error_t();
    }

    if (tc == la::GENERIC_INST) return resolve_type_generic_inst(node);
    if (tc == la::QUAL_TYPE) {
        std::string pkg(str_of(node.get(la::NAME.code)));
        if (node.has_key(la::QUAL_PARTS)) {
            auto parts = arr_of(node.get(la::QUAL_PARTS.code));
            for (uint64_t i = 0; i < parts.size(); ++i)
                pkg += "." + std::string(str_of(map_of(parts.get(i)).get(la::NAME.code)));
        }
        auto inner = map_of(node.get(la::TYPE.code));
        std::string head(str_of(inner.get(la::NAME.code)));
        type_head_pkg_(head, pkg);
        if (!defs_.find(DefNs::Type, pkg, head)) return error_t();
        TypePin pin(this, head, pkg);
        return resolve_type_generic_inst(inner);
    }

    if (tc == la::LIT_WSTATIC) {
        // WritStatic literal at type-arg position: Foo::<@{...}>.
        if (!node.has_key(la::VALUE)) {
            error("WritStatic type-arg: missing literal payload");
            return error_t();
        }
        return resolve_wstatic_value(map_of(node.get(la::VALUE.code)));
    }
    // Bare writ-lit codes also reach resolve_type when `pub const X:
    // WritStatic = @{...}` is being recognised in collect_const — there
    // the value-AST is the unwrapped writ_lit, not LIT_WSTATIC.
    if (tc == la::WRIT_MAP.code || tc == la::WRIT_ARRAY.code ||
        tc == la::WRIT_STR.code || tc == la::WRIT_INT.code ||
        tc == la::WRIT_NEG_INT.code || tc == la::WRIT_FLOAT.code ||
        tc == la::WRIT_BOOL.code || tc == la::WRIT_NULL.code) {
        return resolve_wstatic_value(node);
    }

    error(std::format("unexpected type node code {}", tc));
    return error_t();
}

std::string SemaChecker::cfg_str_tag_(TypeRef t) const {
    if (!t) return "";
    TypeRef tv{t};
    // `str` / `&str` (is_str_type). An unsized /
    // VLE value column is the str shape today; either maps to tag
    // "str" — the same token emit_cfg_doc writes on the concrete-decl side.
    if (is_str_type(tv))
        return "str";
    return "";
}

TypeRef SemaChecker::resolve_wstatic_value(TinyMapView val_node) {
    // Identity = byte-hash over the AST (content only, position-free) so two
    // identical `@{...}` instances at different sites produce the same TypeRef.
    {
        // FNV-1a 64-bit hash, schema-aware (content only, position-free).
        // Walks the writ_lit AST tree using each node CODE's known shape
        // — distinguishes string-valued (WRIT_INT/STR/FLOAT) from
        // map-valued (WRIT_ENTRY's VALUE) children, so identical content
        // at different source positions hashes to the same value.
        auto fnv_byte = [](uint64_t h, uint8_t b) {
            return (h ^ b) * 0x100000001b3ULL;
        };
        auto fnv_u64 = [&](uint64_t h, uint64_t x) {
            for (int i = 0; i < 8; ++i) { h = fnv_byte(h, (uint8_t)(x & 0xff)); x >>= 8; }
            return h;
        };
        auto fnv_str = [&](uint64_t h, std::string_view s) {
            h = fnv_u64(h, (uint64_t)s.size());
            for (char c : s) h = fnv_byte(h, (uint8_t)c);
            return h;
        };
        // Open parameters found in `<type:…>` slots, in document order. A
        // non-empty list means this document is a TEMPLATE, not a value.
        std::vector<std::string> open_params;
        auto note_open = [&](std::string_view nm) {
            for (auto& p : open_params) if (p == nm) return;
            open_params.emplace_back(nm);
        };
        std::function<uint64_t(writ::TinyMapView, uint64_t)> walk;
        walk = [&](writ::TinyMapView n, uint64_t h) -> uint64_t {
            int32_t c = code_of(n);
            if (TypeRef qt = qualified_slot_type_(n)) {   // `<type:pkg.Name>`: the slot of its type (ADR 0060 Q5)
                if (std::string tag = cfg_str_tag_(qt); !tag.empty())
                    return fnv_str(fnv_u64(h, (uint64_t)(int64_t)la::WRIT_STR.code), writ_str_spelling(tag));
                return fnv_str(fnv_u64(h, (uint64_t)(int64_t)la::WRIT_TYPE_LIT.code), type_str(qt));
            }
            // ADR 0021 C1: canonicalize an unsized/VLE value slot. A `<type:V>`
            // whose V resolves to `str` (`&str`) is represented in
            // the CFG document as the string tag "str" — the SAME form the
            // concrete-decl path (emit_cfg_doc) emits as a WRIT_STR — so a
            // generic instantiation `Map<u64,str>` and a concrete str-map hash
            // to ONE family (twin unification across arrival paths, not just for
            // sized types). Contribute EXACTLY what a WRIT_STR("str") node would
            // (its code + the quoted token), bypassing the WRIT_TYPE_LIT path.
            if (c == la::WRIT_TYPE_LIT.code && n.has_key(la::TYPE)) {
                std::string tag = cfg_str_tag_(resolve_column_type_(map_of(n.get(la::TYPE.code))));   // the slot rule (ADR 0060 U1)
                if (!tag.empty()) {
                    h = fnv_u64(h, (uint64_t)(int64_t)la::WRIT_STR.code);
                    h = fnv_str(h, writ_str_spelling(tag));
                    return h;
                }
            }
            // ADR 0059 R2 (A): a scalar hashes as the canonical spelling of its value
            // (writ_*_spelling of writ_*_value): `16`, `0x10`, `1_6u32` are one family.
            if ((c == la::WRIT_INT.code || c == la::WRIT_NEG_INT.code) && n.has_key(la::VALUE)) {
                bool neg = false;
                std::string sp = writ_int_spelling(writ_int_value(c == la::WRIT_NEG_INT.code, str_of(n.get(la::VALUE.code))), neg);
                return fnv_str(fnv_u64(h, (uint64_t)(int64_t)(neg ? la::WRIT_NEG_INT.code : la::WRIT_INT.code)), sp);
            }
            h = fnv_u64(h, (uint64_t)(int64_t)c);
            if (c == la::WRIT_MAP.code || c == la::WRIT_ARRAY.code) {
                if (n.has_key(la::ITEMS) && !n.get(la::ITEMS.code).is_null()) {
                    auto items = arr_of(n.get(la::ITEMS.code));
                    h = fnv_u64(h, (uint64_t)items.size());
                    // B-he-02: duplicate-key check at this layer (was only done
                    // for `pub const … = @{...}` via eval_static_writ_lit;
                    // wstatic literals at type-arg position skipped through here
                    // unchecked).
                    if (c == la::WRIT_MAP.code) {
                        logos::compiler::StrSet seen_keys;
                        for (uint64_t i = 0; i < items.size(); ++i) {
                            auto entry = map_of(items.get(i));
                            if (code_of(entry) != la::WRIT_ENTRY.code) continue;
                            if (!entry.has_key(la::KEY)) continue;
                            auto raw = str_of(entry.get(la::KEY.code));
                            std::string key(raw);
                            if (key.size() >= 2 && key.front() == '"' && key.back() == '"')
                                key = key.substr(1, key.size() - 2);
                            if (key.empty()) continue;
                            if (!seen_keys.insert(key).second) {
                                error(std::format("duplicate key '{}' in Writ map literal", key));
                            }
                        }
                    }
                    for (uint64_t i = 0; i < items.size(); ++i)
                        h = walk(map_of(items.get(i)), h);
                }
            } else if (c == la::WRIT_ENTRY.code) {
                if (n.has_key(la::KEY))
                    h = fnv_str(h, str_of(n.get(la::KEY.code)));
                if (n.has_key(la::VALUE))
                    h = walk(map_of(n.get(la::VALUE.code)), h);
                if (n.has_key(la::LO_NEG)) {
                    auto av = n.get(la::LO_NEG.code);
                    if (av.is_value() && av.as_value<uint8_t>() != 0) h = fnv_byte(h, 1);
                }
            } else if (c == la::WRIT_FLOAT.code && n.has_key(la::VALUE)) {
                h = fnv_str(h, writ_float_spelling(writ_float_value(str_of(n.get(la::VALUE.code)))));
            } else if (c == la::WRIT_STR.code && n.has_key(la::VALUE)) {
                h = fnv_str(h, writ_str_spelling(writ_str_value(str_of(n.get(la::VALUE.code)))));
            } else if (c == la::WRIT_BOOL.code) {
                if (n.has_key(la::VALUE)) {
                    auto av = n.get(la::VALUE.code);
                    if (av.is_value() && av.as_value<uint8_t>() != 0) h = fnv_byte(h, 1);
                }
            } else if (c == la::WRIT_TYPE_LIT.code) {
                // 3a': grammar feeds a simple_type child via TYPE — resolve
                // it with current_type_params_ in scope and hash the
                // canonical type_str. That subsumes the legacy NAME-only
                // path since type-param substitution flows through
                // resolve_type → lookup_type_by_name.
                if (n.has_key(la::TYPE)) {
                    auto type_node = map_of(n.get(la::TYPE.code));
                    TypeRef t = resolve_column_type_(type_node);   // the slot rule (ADR 0060 U1)
                    if (t) {
                        auto k = TypeRef(t).kind();
                        if (k == LogosType::Kind::TypeVar ||
                            k == LogosType::Kind::ConstVar)
                            note_open(TypeRef(t).type_var_name());
                        h = fnv_str(h, type_str(t));
                    }
                } else if (n.has_key(la::NAME)) {
                    // Legacy AST shape (kept for safety; pre-3a' grammar).
                    auto nm = str_of(n.get(la::NAME.code));
                    auto pit = current_type_params_.find(std::string(nm));
                    if (pit != current_type_params_.end() && pit->second) {
                        h = fnv_str(h, type_str(pit->second));
                    } else {
                        h = fnv_str(h, nm);
                    }
                }
            }
            else if (c == la::WRIT_ANTIQUOT.code) error(writ_antiquote_outside_(n));
            // WRIT_NULL / unknown: code-only contribution (already mixed in).
            return h;
        };
        uint64_t hash = walk(val_node, 0xcbf29ce484222325ULL);
        // TEMPLATE: the document still has open `<type:…>` parameters. It gets
        // an identity like any other (two identical templates are one
        // template), but it is recorded as parametric so nothing downstream
        // mistakes it for a configuration — see parametric_wstatic_.
        if (!open_params.empty()) {
            std::string names;
            for (auto& p : open_params) {
                if (!names.empty()) names += ", ";
                names += p;
            }
            parametric_wstatic_.emplace(hash, std::move(names));
        }
        // Register the lowered @-literal so mono can materialise it in
        // place of `__const_param:CFG` references inside generic bodies.
        // First-write-wins: identical hashes resolve to the same registered
        // LExpr (content-only identity).
        if (cur_prog_ && !cur_prog_->wstatic_registry_.has(std::to_string(hash))) {
            auto lit = lower_writ_lit(val_node);
            if (lit) lir_mirror_map_put_ref(*cur_prog_, cur_prog_->wstatic_registry_,
                                            std::to_string(hash), lit.addr());
        }
        // ADR 0021 §3: capture the doc keyed by the same hash — the factory
        // drain hands it to the metaclass factory, as AST (ADR 0030 R0 M6: the
        // registry's ExprRef is a compiler-internal view, and rendered text
        // dropped what the render had no case for).
        // Built every time, kept the first: building it notes the `<type:..>` slots in THIS call's pool
        // (cfg_slot_type_note), and a document kept from an earlier call would leave them in a dead one.
        if (cur_prog_)
            cur_prog_->wstatic_cfgs.try_emplace(hash, wstatic_cfg_doc_(val_node, hash,
                [&](writ::TinyMapView n) { return walk(n, 0xcbf29ce484222325ULL); }));
        LogosTypeBuilder t; t.kind = LogosType::Kind::WStaticLit;
        t.const_val = (int64_t)hash;  // bit-pattern reuse; mangling reads it as u64
        return pool_->alloc(std::move(t));
    }
}

std::string SemaChecker::wstatic_cfg_doc_(
        writ::TinyMapView val_node, uint64_t hash,
        const std::function<uint64_t(writ::TinyMapView)>& rehash) {
    using writ::AnyVal;
    using writ::ArrayView;
    using writ::TinyMapView;
    using writ::WritAccess;
    using writ::arena_offset_t;
    auto de = writ::make_doc(1u << 18);   // one segment: the offsets below stay addressable
    if (!de) return {};
    writ::Writ doc = std::move(de).get();
    auto at = [&](uint32_t off) { return AnyVal::from_offset(WritAccess::base(doc), arena_offset_t(off)); };
    auto str = [&](std::string_view v) -> uint32_t {
        auto e = doc.make_string(v);
        return e ? uint32_t(e->offset().value()) : 0;
    };
    auto map = [&](uint8_t cap) -> uint32_t {
        auto e = doc.make_tiny_map_view(cap);
        return e ? uint32_t(e->offset().value()) : 0;
    };
    auto put = [&](uint32_t m, uint8_t k, AnyVal v) { (void)TinyMapView(arena_offset_t(m), doc.holder()).put(k, v); };
    bool ok = true;
    std::function<AnyVal(TinyMapView)> node;
    std::function<AnyVal(AnyVal)> copy = [&](AnyVal v) -> AnyVal {
        if (v.is_null() || !v.is_pointer()) return v;
        const uint8_t* p = v.resolve();
        const auto tc = writ::TypeTag::read_before(p).type_code();
        if (tc == writ::type_hash::Array) {
            ArrayView src(v, nullptr);
            auto e = doc.make_array(std::max<uint64_t>(1, src.size()));
            if (!e) { ok = false; return AnyVal{}; }
            uint32_t off = uint32_t(e->offset().value());
            for (uint64_t i = 0; i < src.size(); ++i) {
                AnyVal c = copy(src.get(i));
                (void)ArrayView(arena_offset_t(off), doc.holder()).push_back(c);
            }
            return at(off);
        }
        if (tc != writ::type_hash::TinyObjectMap) {
            auto cp = writ::copy_object_into(p, nullptr, doc);
            if (!cp) { ok = false; return AnyVal{}; }
            return at(uint32_t(reinterpret_cast<uint8_t*>(cp.get()) - WritAccess::base(doc)));
        }
        return node(TinyMapView(v, nullptr));
    };
    node = [&](TinyMapView n) -> AnyVal {
        // A `<type:T>` slot: T is resolved HERE, in the literal's scope (a
        // generic's bound parameters), and carried as what the identity hash
        // reads, so nothing downstream resolves the spelling again.
        TypeRef qt = qualified_slot_type_(n);   // `<type:pkg.Name>` packs as the slot of its type (ADR 0060 Q5)
        if (qt || (code_of(n) == la::WRIT_TYPE_LIT.code && n.has_key(la::TYPE))) {
            TypeRef t = qt ? qt : resolve_column_type_(map_of(n.get(la::TYPE.code)));   // the slot rule (ADR 0060 U1)
            if (!t) { ok = false; return AnyVal{}; }
            std::string tag = cfg_str_tag_(t);
            uint32_t m = map(4);
            if (!tag.empty()) {
                put(m, la::CODE.code, AnyVal::from_value(int32_t(la::WRIT_STR.code)));
                put(m, la::VALUE.code, at(str("\"" + tag + "\"")));
                return at(m);
            }
            // The spelling the factory builds its spec from: the substituted
            // type for a bound parameter, the written type otherwise.
            std::string sp = render_expr_src(n);
            if (sp.size() < 7 || sp.compare(0, 6, "<type:") != 0 || sp.back() != '>') { ok = false; return AnyVal{}; }
            uint64_t uid64 = 0;
            uid64 = type_doc_uid(t);   // ADR 0060 R6 S0: the TypeId uid
            cfg_slot_type_note(uid64, t);
            put(m, la::CODE.code, AnyVal::from_value(int32_t(la::WRIT_TYPE_LIT.code)));
            put(m, la::NAME.code, at(str(type_str(t))));
            put(m, la::VALUE.code, at(str(std::string_view(sp).substr(6, sp.size() - 7))));
            put(m, la::SLOT_UID.code, at(str(std::to_string(uid64))));
            return at(m);
        }
        uint8_t cap = uint8_t(std::max<size_t>(4, n.capacity()));
        uint32_t m = map(cap);
        for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k) {
            if (!n.has_key(k)) continue;
            AnyVal c = copy(n.get(k));
            if (!ok) return AnyVal{};
            put(m, k, c);
        }
        return at(m);
    };
    AnyVal value = node(val_node);
    uint32_t root = map(4);
    if (!ok || !root) return {};
    put(root, la::CODE.code, AnyVal::from_value(int32_t(la::LIT_WSTATIC.code)));
    put(root, la::VALUE.code, value);
    doc.set_root(at(root));
    if (rehash(TinyMapView(arena_offset_t(uint32_t(value.to_offset(WritAccess::base(doc)).value())),
                           doc.holder())) != hash) {
        error(std::format("internal: the canonical CFG document of @hs_{:016x} re-hashes "
                          "differently (wstatic_cfg_doc_ / resolve_wstatic_value skew)", hash));
        return {};
    }
    auto packed = writ::compactify(doc);
    if (!packed) return {};
    auto& pa = WritAccess::arena(*packed);
    return std::string(reinterpret_cast<const char*>(pa.head().data()), pa.total_used());
}

// ── ADR 0021 Phase 4a: factory-backed marker deferral ────────────────────────

std::optional<uint64_t> SemaChecker::factory_backed_marker_hash(TypeRef t) const {
    if (!t) return std::nullopt;
    TypeRef tv{t};
    if (tv.kind() != LogosType::Kind::Struct &&
        tv.kind() != LogosType::Kind::ZonedStruct) return std::nullopt;
    // Mirrors mono's struct_pkg_is_metaclass gate (registry when a second
    // metaclass appears).
    if (tv.struct_name() != "CtrClass") return std::nullopt;
    if (tv.pkg_name() != "logos.lcm.canon.metaclass") return std::nullopt;
    auto args = tv.type_args();
    if (args.empty() || !args[0] ||
        TypeRef(args[0]).kind() != LogosType::Kind::WStaticLit) return std::nullopt;
    uint64_t h = (uint64_t)TypeRef(args[0]).const_val().value_or(0);
    if (!h) return std::nullopt;
    return h;
}

TypeRef SemaChecker::pending_factory_marker_in_(TypeRef t) {
    if (!t) return nullptr;
    // `family_id` is CtrFamily's own item: once present, the drain has emitted the impl.
    if (factory_backed_marker_hash(t)) return methods_of_(t, "family_id").empty() ? t : nullptr;
    if (t.kind() == LogosType::Kind::AssocType)
        if (TypeRef m = pending_factory_marker_in_(t.assoc_base())) return m;
    for (auto a : t.type_args()) if (TypeRef m = pending_factory_marker_in_(a)) return m;
    if (TypeRef m = pending_factory_marker_in_(t.pointee())) return m;
    if (TypeRef m = pending_factory_marker_in_(t.elem())) return m;
    for (auto e : t.tuple_elems()) if (TypeRef m = pending_factory_marker_in_(e)) return m;
    return nullptr;
}

bool SemaChecker::defer_factory_pending(TypeRef t) {
    TypeRef m = pending_factory_marker_in_(t);
    return m && defer_factory_backed(m);
}

bool SemaChecker::defer_factory_backed(TypeRef t) {
    auto h = factory_backed_marker_hash(t);
    if (!h) return false;
    // A TEMPLATE config names no family: the identity of a family IS its
    // config's content, and a document with open parameters has none. Say so
    // once, here, where the demand would have been recorded — the alternative
    // is what used to happen, a family generated for the parameter's own NAME.
    if (auto pit = parametric_wstatic_.find(*h); pit != parametric_wstatic_.end()) {
        if (parametric_reported_.insert(*h).second)
            error(std::format(
                "container config is a TEMPLATE — its `<type:…>` slots are "
                "still the parameter(s) {}, so it names no container family "
                "(a family's identity IS its config's content). Instantiate it "
                "(`typeof(C::<u64, u64>)`), or write the query against the "
                "source trait instead of the family (`<S: SourceTrait>(w: &S)`)",
                pit->second));
        return true;
    }
    if (!cur_prog_) return false;  // no program to carry the demand — stay strict
    for (auto& fd : cur_prog_->factory_demands)
        if (fd.cfg_hash == *h) { fd.required = true; return true; }
    cur_prog_->factory_demands.push_back(
        {"CtrClass", "logos.lcm.canon.metaclass", *h, type_str(t),
         /*required=*/true});
    return true;
}

bool SemaChecker::type_ast_mentions_generic_const(TinyMapView n) {
    if (n.is_null()) return false;
    if (code_of(n) == la::GENERIC_INST && n.has_key(la::NAME) &&
        generic_consts_.count(std::string(str_of(n.get(la::NAME.code)))))
        return true;
    auto rec_map = [&](uint8_t key) -> bool {
        if (!n.has_key(key)) return false;
        AnyVal av = n.get(key);
        if (av.is_null() || !av.is_pointer()) return false;
        return type_ast_mentions_generic_const(map_of(av));
    };
    if (rec_map((uint8_t)la::TYPE.code) || rec_map((uint8_t)la::VALUE.code)) return true;
    if (n.has_key(la::ITEMS)) {
        AnyVal av = n.get(la::ITEMS.code);
        if (!av.is_null() && av.is_pointer()) {
            auto items = arr_of(av);
            for (uint64_t i = 0; i < items.size(); ++i) {
                AnyVal iv = items.get(i);
                if (!iv.is_null() && iv.is_pointer() &&
                    type_ast_mentions_generic_const(map_of(iv)))
                    return true;
            }
        }
    }
    return false;
}

// ── Lowering helpers ─────────────────────────────────────────────────────────

// Match `concrete` against `pattern`, binding TypeVars.  Minimal mirror of
// mono's match_type — only the cases we need for struct-spec selection.
static bool match_type_sema(TypeRef c, TypeRef p,
                            StrMap<TypeRef>& bindings) {
    if (!c || !p) return false;
    if (p.kind() == LogosType::Kind::TypeVar) {
        auto it = bindings.find(p.type_var_name());
        if (it != bindings.end()) return types_equal(c, TypeRef(it->second));
        bindings[std::string(p.type_var_name())] = c;
        return true;
    }
    if (p.kind() == LogosType::Kind::UnsizedSlice && c.kind() == LogosType::Kind::UnsizedSlice)
        return match_type_sema(c.elem(), p.elem(), bindings);
    if (p.kind() != c.kind()) return false;
    switch (p.kind()) {
    case LogosType::Kind::Ptr:
        return p.mut_ptr() == c.mut_ptr() &&
               match_type_sema(c.pointee(), p.pointee(), bindings);
    case LogosType::Kind::Ref:
    case LogosType::Kind::MutRef:
        return match_type_sema(c.pointee(), p.pointee(), bindings);
    case LogosType::Kind::Array:
        // The length NAME is part of the identity, exactly as in types_equal.
        // Comparing only arr_size() made every symbolic array match every
        // other one (both report 0), so `[T; N]` and `[T; M]` were the same
        // type here and different types there.
        return p.arr_size() == c.arr_size() &&
               p.arr_size_var() == c.arr_size_var() &&
               match_type_sema(c.elem(), p.elem(), bindings);
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct:
        return p.struct_name() == c.struct_name();
    default:
        return types_equal(c, p);
    }
}

// TypeVar anywhere in the tree — bound gates defer such args to mono.
static bool contains_typevar_sema(TypeRef t) {
    if (!t) return false;
    if (t.kind() == LogosType::Kind::TypeVar) return true;
    if (t.pointee() && contains_typevar_sema(t.pointee())) return true;
    if (t.elem()    && contains_typevar_sema(t.elem()))    return true;
    for (auto a : t.type_args())     if (contains_typevar_sema(a)) return true;
    for (auto e : t.tuple_elems())   if (contains_typevar_sema(e)) return true;
    return false;
}

// The most specific partial specialization of `base_name` for `type_args`
// (obl::pick_specialization; a generic argument applies a bound-discriminated
// spec only when the scope's bounds imply its bounds). Null when none applies.
const SemaChecker::SemaStructInfo* SemaChecker::find_best_sema_struct_spec(
        std::string_view base_name,
        const std::vector<TypeRef>& type_args) {
    std::vector<const SemaStructInfo*> infos;
    std::vector<obl::SpecCand> cands;
    for (auto& [key, info] : struct_specs_sema_) {
        if (info.base_name != base_name || info.spec_patterns.size() != type_args.size()) continue;
        obl::SpecCand c;
        c.patterns = info.spec_patterns;
        for (auto& tp : info.type_params) {
            c.generics.push_back(tp.name);
            for (auto& b : tp.bounds)
                if (!b.is_relaxed) c.bounds.push_back({tp.name, bound_identity_(b), b.is_fn_family && b.type_args.empty() ? b.fn_params : b.type_args});
        }
        infos.push_back(&info);
        cands.push_back(std::move(c));
    }
    if (cands.empty()) return nullptr;
    auto pick = obl::pick_specialization(obl_table_now_(), obl_env_(), cands, type_args, /*open_args_hold=*/false);
    if (pick.ambiguous)
        error(std::format("ambiguous specializations for struct '{}': two apply and neither is more specific",
                          base_name));
    return pick.index < 0 ? nullptr : infos[pick.index];
}

TypeRef SemaChecker::field_type_of(std::string_view sname, std::string_view fname,
                                             std::string_view pkg_hint) {
    SemaStructInfo* si = nullptr;
    // If we have a pkg_hint, try the fully-qualified key first (avoids import-scope dependence).
    if (!pkg_hint.empty()) {
        DefId qkey = type_id(pkg_hint, sname);
        auto sit = structs_.find(qkey);
        if (sit != structs_.end()) si = &sit->second;
        if (!si) { auto dit = datatypes_.find(qkey); if (dit != datatypes_.end()) si = &dit->second; }
    }
    if (!si) { auto [pkg, ssi] = find_struct_by_name(sname); si = ssi; }
    if (!si) { auto [pkg, dsi] = find_datatype_by_name(sname); si = dsi; }
    if (!si) return nullptr;
    for (auto& f : si->fields) {
        if (f.name == fname) return f.type;
        if (f.is_variadic && fname.starts_with(f.name) && fname.size() > f.name.size() + 1 && fname[f.name.size()] == '_')
            return f.type;
    }
    return nullptr;
}

TypeRef SemaChecker::field_type_of_for_type(TypeRef struct_t,
                                             std::string_view fname) {
    if (dst_ptr_(struct_t)) struct_t = TypeRef(struct_t).pointee();   // a field through a custom-DST pointer
    if (!struct_t || (TypeRef(struct_t).kind() != LogosType::Kind::Struct &&
                      TypeRef(struct_t).kind() != LogosType::Kind::ZonedStruct)) return nullptr;
    // Check for a concrete specialization first (including partial specs
    // via pattern matching).
    if (!TypeRef(struct_t).type_args().empty()) {
        auto ta = TypeRef(struct_t).type_args();
        std::vector<TypeRef> ta_vec(ta.begin(), ta.end());
        if (auto* spec = find_best_sema_struct_spec(TypeRef(struct_t).struct_name(), ta_vec)) {
            // Substitute the spec's pattern-var binds into the field type:
            // a bound-discriminated spec's fields mention the pattern var
            // (`data: [T]`) — returning them raw leaked `[T]` into concrete
            // instantiations. (Concrete-pattern eidos specs bind nothing.)
            StrMap<TypeRef> binds;
            for (size_t i = 0; i < spec->spec_patterns.size() && i < ta_vec.size(); ++i)
                unify_types(spec->spec_patterns[i], ta_vec[i], binds);
            SemaSubst sub(binds.begin(), binds.end());
            for (auto& f : spec->fields) {
                if (f.name == fname ||
                    (f.is_variadic && fname.starts_with(f.name) &&
                     fname.size() > f.name.size() + 1 && fname[f.name.size()] == '_'))
                    return sub.empty() ? TypeRef(f.type)
                                       : subst_type_sema(f.type, sub);
            }
            return nullptr;  // field not in specialization
        }
    }
    auto raw = field_type_of(TypeRef(struct_t).struct_name(), fname, TypeRef(struct_t).pkg_name());
    // A lifetime-only struct still needs the lifetime substitution below
    // (PROBES.md 2026-09-01n §4: `y.data` on `Ref<'c>` read as `&'a i64`).
    if (!raw || (TypeRef(struct_t).type_args().empty() &&
                 TypeRef(struct_t).lifetime_args().empty())) return raw;

    // If it's a variadic expansion (name_N), we need to resolve it against the type arguments.
    if (fname.find('_') != std::string::npos) {
        SemaStructInfo* si2 = nullptr;
        { auto [pkg, ssi] = struct_of(TypeRef(struct_t)); si2 = ssi; }
        if (!si2) { auto [pkg, dsi] = datatype_of(TypeRef(struct_t)); si2 = dsi; }
        if (si2) {
            for (auto& f : si2->fields) {
                if (f.is_variadic && fname.starts_with(f.name) && fname.size() > f.name.size() + 1 && fname[f.name.size()] == '_') {
                    size_t idx = std::stoull(std::string(fname.substr(f.name.size() + 1)));
                    if (f.type && TypeRef(f.type).kind() == LogosType::Kind::TypeVar) {
                        for (size_t i = 0, arg_idx = 0; i < si2->type_params.size(); ++i) {
                            if (si2->type_params[i].is_variadic) {
                                if (si2->type_params[i].name == TypeRef(f.type).type_var_name()) {
                                    if (arg_idx + idx < TypeRef(struct_t).type_args().size())
                                        return TypeRef(struct_t).type_args()[arg_idx + idx];
                                }
                                break;
                            } else {
                                arg_idx++;
                            }
                        }
                    }
                    return raw;
                }
            }
        }
    }

    // Bug 5: the substitution info is the declaration's, structs_ OR datatypes_,
    // reached by the type's own identity (#438).
    const SemaStructInfo* si2 = get_struct_si(struct_t);
    if (!si2) si2 = get_datatype_si(struct_t);
    if (!si2) return raw;
    SemaSubst subst;
    auto& tps2 = si2->type_params;
    for (size_t i = 0, j = 0; i < tps2.size() && j < TypeRef(struct_t).type_args().size(); ++i) {
        if (tps2[i].is_variadic) break;
        subst[tps2[i].name] = TypeRef(struct_t).type_args()[j++];
    }
    // Bug 4: build lifetime substitution so &'z T fields resolve to caller's lifetime.
    SemaLifetimeSubst ls;
    auto& lps = si2->lifetime_params;
    for (size_t i = 0; i < lps.size() && i < TypeRef(struct_t).lifetime_args().size(); ++i)
        ls[lps[i]] = TypeRef(struct_t).lifetime_args()[i];
    return subst_type_sema(raw, subst, ls);
}

// ── lower_program and lower_module_items ─────────────────────────────────────

// E0107 for a type reference that writes lifetime arguments to a struct or enum
// declaring none (`Q<'a>`, `Option<'a, i64>`): rustc's "struct takes 0 lifetime
// arguments". A `#[borrow_carrying]` type declaring none carries ONE hidden region
// (the loan its values hold, ADR 0065 W1b), and one written argument names it:
// `fn f<'w>(a: WAny<'w>) -> S<'w>`.
void SemaChecker::check_deferred_lt_arity_() {
    auto saved_file = file_; auto saved_line = node_line_; auto saved_span = node_span_; auto saved_ctx = ctx_;
    for (auto& d : deferred_lt_arity_) {
        size_t declared = d.ssi ? d.ssi->lifetime_params.size() : d.esi ? d.esi->lifetime_params.size() : 0;
        if (declared) continue;   // filled after the reference: checked by the immediate rule's shape
        bool carrying = d.ssi ? d.ssi->borrow_carrying : d.esi ? d.esi->borrow_carrying : false;
        size_t allowed = carrying ? 1 : 0;
        if (d.written <= allowed) continue;
        file_ = d.file; node_line_ = d.line; node_span_ = d.span; ctx_ = d.ctx;
        error(std::format("'{}': expected {} lifetime arg(s), got {} (E0107){}", d.name, allowed, d.written,
                          carrying ? " — a #[borrow_carrying] type declaring no lifetime takes one, naming the region it carries"
                                   : ""));
    }
    deferred_lt_arity_.clear();
    file_ = saved_file; node_line_ = saved_line; node_span_ = saved_span; ctx_ = saved_ctx;
}

// ADR 0064 I1: an `#[interface]` trait's methods are commands sent to an object
// (D3). Each takes `&self` (an object is shared by every holder of a reference
// to it), has no default body (the interface is a specification, D4), declares
// no lifetime parameters (a command document carries no borrows), and takes and
// returns only what crosses the wire: a WritField type (scalars, `&str`,
// schemas, sequences), `Option` / `Result` of them, `Ref<dyn I>` to an
// interface, and as parameters the call's channels `In<T>` / `Out<T>`. A type
// parameter or a projection is decided per instantiation (D5). `#[command(S)]`
// binds the method to the schema S: its parameters, channels aside, are S's
// fields, in order, by name and type.
// A struct type that is the lang item `li` (by its declaration, never a name a
// user's type could take).
bool SemaChecker::is_lang_struct_(TypeRef t, const LangItem* li) {
    if (!li || !t || TypeRef(t).kind() != LogosType::Kind::Struct) return false;
    auto [pkg, si] = struct_of(TypeRef(t));
    return si && pkg == li->package && TypeRef(t).struct_name() == li->name;
}

// ADR 0064 I3: the description of the program's exports (D5): each `export
// I<A..>;` at its arguments, closed over every interface a `Ref<dyn J<..>>` in
// a signature names; each method's types concrete (projections reduced), and
// its command the schema at the instance with the instance's own code (the
// code `make` writes). A generic method has no single command: refused here.
void SemaChecker::describe_idl_exports_(lir::LProgram& prog) {
    if (idl_exports_.empty()) return;
    auto saved_file = file_; auto saved_line = node_line_; auto saved_pkg = cur_package_; auto saved_ctx = ctx_;
    const LangItem* li_ref = lang_item("idl_ref");
    const LangItem* li_in  = lang_item("idl_in");
    const LangItem* li_out = lang_item("idl_out");
    std::deque<IdlExportReq> work(idl_exports_.begin(), idl_exports_.end());
    std::set<std::string> seen;
    while (!work.empty()) {
        IdlExportReq req = std::move(work.front());
        work.pop_front();
        file_ = req.file; node_line_ = req.line;
        std::string key = req.iface;
        for (auto a : req.args) key += "|" + type_display(a);
        if (!seen.insert(key).second) continue;
        lir::LProgram::IdlInterface out;
        const auto cut = req.iface.rfind("::");
        out.pkg = req.iface.substr(0, cut);
        out.name = req.iface.substr(cut + 2);
        out.args = req.args;
        cur_package_ = out.pkg;
        auto it = idl_ifaces_.find(req.iface);
        if (it == idl_ifaces_.end()) {
            // An interface another unit declared (an import, I5): described from its
            // archived trait, as the declaring unit judged it (check_interfaces_).
            const SemaTraitInfo* ti = trait_by_key(req.iface);
            if (!ti || !ti->is_interface) {
                std::fprintf(stderr, "internal compiler error: export of `%s`: no interface of that identity\n",
                             req.iface.c_str());
                std::abort();
            }
            IdlIface& ni = idl_ifaces_[req.iface];
            ni.pkg = out.pkg; ni.name = out.name;
            for (auto& tp : ti->type_params) ni.type_params.push_back(tp.name);
            for (auto& tm : ti->methods) {
                IdlIface::Method dm;
                dm.name = tm.name;
                for (auto& tp : tm.type_params) dm.type_params.push_back(tp.name);
                const size_t first = tm.has_self_receiver ? 1 : 0;
                if (tm.idl_command.empty() || tm.param_types.size() - first != tm.idl_param_names.size()) {
                    std::fprintf(stderr, "internal compiler error: interface `%s`: method `%s` was archived "
                                 "without its command or parameter names\n", req.iface.c_str(), tm.name.c_str());
                    std::abort();
                }
                for (size_t j = first; j < tm.param_types.size(); ++j)
                    dm.params.emplace_back(tm.idl_param_names[j - first], tm.param_types[j]);
                dm.ret = tm.ret_type ? tm.ret_type : void_t();
                dm.command_pkg = out.pkg;   // the command schema is declared beside its interface (I2)
                dm.command = tm.idl_command;
                ni.methods.push_back(std::move(dm));
            }
            it = idl_ifaces_.find(req.iface);
        }
        const IdlIface& ii = it->second;
        SemaSubst sub;
        for (size_t k = 0; k < ii.type_params.size() && k < req.args.size(); ++k) sub[ii.type_params[k]] = req.args[k];
        auto conc = [&](TypeRef t, const SemaSubst& m) {
            return t ? normalize_concrete_projections_(m.empty() ? t : subst_type_sema(t, m)) : t;
        };
        // An object reference in a signature: its interface at its arguments joins the description.
        std::function<void(TypeRef)> refs = [&](TypeRef x) {
            if (!x) return;
            if (is_lang_struct_(x, li_ref)) {
                auto ta = TypeRef(x).type_args();
                if (!ta.empty() && ta[0])
                    if (const SemaTraitInfo* ti = resolve_trait(std::string(TypeRef(ta[0]).trait_name())); ti)
                        work.push_back({ti->package + "::" + ti->name, TypeRef(ta[0]).type_args(), req.line, req.file});
                return;
            }
            for (auto a : TypeRef(x).type_args()) refs(a);
            if (TypeRef(x).pointee()) refs(TypeRef(x).pointee());
        };
        // A schema a wire type names joins the description's schemas (I4), once.
        std::function<void(TypeRef)> schemas = [&](TypeRef x) {
            if (!x || is_lang_struct_(x, li_ref)) return;
            for (auto a : TypeRef(x).type_args()) schemas(a);
            if (TypeRef(x).pointee()) schemas(TypeRef(x).pointee());
            if (TypeRef(x).elem()) schemas(TypeRef(x).elem());
            if (TypeRef(x).kind() != LogosType::Kind::Struct) return;
            auto [xpkg, xsi] = struct_of(x);
            if (!xsi || !xsi->is_schema || !idl_schema_seen_.insert(type_display(x)).second) return;
            lir::LProgram::IdlSchema ds;
            ds.type = x;
            ds.code = schema_instance_code(x, xsi->schema_type_code, xpkg);
            SemaSubst xs;
            auto xa = TypeRef(x).type_args();
            for (size_t k = 0; k < xsi->type_params.size() && k < xa.size(); ++k) xs[xsi->type_params[k].name] = xa[k];
            for (auto& f : xsi->schema_fields) ds.fields.emplace_back(std::string(f.name), conc(f.type, xs));
            const size_t at = prog.idl_schemas.size();
            prog.idl_schemas.push_back(std::move(ds));
            for (size_t k = 0; k < prog.idl_schemas[at].fields.size(); ++k) schemas(prog.idl_schemas[at].fields[k].second);
        };
        for (const auto& m : ii.methods) {
            ctx_ = std::format("export {}: method '{}'", out.name, m.name);
            if (!m.type_params.empty()) {
                error(std::format("`export {}`: method '{}' is generic over `{}`: an export describes one command "
                                  "per method; make the parameter the interface's (D5)", out.name, m.name,
                                  m.type_params[0]));
                continue;
            }
            lir::LProgram::IdlMethod dm;
            dm.name = m.name;
            for (auto& [n, t] : m.params) {
                TypeRef c = conc(t, sub);
                refs(c);
                const bool in = is_lang_struct_(c, li_in), outc = is_lang_struct_(c, li_out);
                if (!in && !outc) { dm.params.emplace_back(n, c); continue; }
                auto ta = TypeRef(c).type_args();
                (in ? dm.inputs : dm.outputs).emplace_back(n, ta.empty() ? nullptr : ta[0]);
            }
            dm.ret = conc(m.ret, sub);
            refs(dm.ret);
            auto [spkg, ssi] = find_struct_by_name(m.command);
            if (!ssi || !ssi->is_schema) {
                error(std::format("ICE: export {}: method '{}': its command `{}` is no schema", out.name, m.name, m.command));
                continue;
            }
            std::vector<TypeRef> cargs;
            SemaSubst csub;
            for (auto& tp : ssi->type_params) {
                auto f = sub.find(tp.name);
                if (f == sub.end()) {
                    error(std::format("`export {}`: method '{}': its command `{}` takes `{}`, which is none of the "
                                      "interface's type parameters", out.name, m.name, m.command, tp.name));
                    cargs.clear();
                    break;
                }
                cargs.push_back(f->second);
                csub[tp.name] = f->second;
            }
            if (cargs.size() != ssi->type_params.size()) continue;
            dm.command = make_generic_struct(m.command, cargs, {}, spkg);
            dm.command_code = schema_instance_code(dm.command, ssi->schema_type_code, spkg);
            for (auto& f : ssi->schema_fields) dm.command_fields.emplace_back(std::string(f.name), conc(f.type, csub));
            for (auto& [n, t] : dm.command_fields) schemas(t);
            for (auto& [n, t] : dm.inputs) schemas(t);
            for (auto& [n, t] : dm.outputs) schemas(t);
            schemas(dm.ret);
            out.methods.push_back(std::move(dm));
        }
        // A type the factory still owes (`CtrClass<CFG>::Key` before the drain has
        // emitted `impl CtrSpec for CtrClass<CFG>`, I5): the description waits for
        // the round that has it, as any use of an owed family does. Asking
        // (defer_factory_pending) is what records the demand the drain serves:
        // `logos-idl` stops before mono, whose demands the drain would otherwise take.
        bool owed = false;
        for (auto& dm : out.methods) {
            auto owes = [&](TypeRef t) { return t && defer_factory_pending(t); };
            owed = owed || owes(dm.ret);
            for (auto& [n, t] : dm.params) owed = owed || owes(t);
            for (auto& [n, t] : dm.command_fields) owed = owed || owes(t);
            for (auto& [n, t] : dm.inputs) owed = owed || owes(t);
            for (auto& [n, t] : dm.outputs) owed = owed || owes(t);
        }
        if (owed) {
            note_pending_("container-family", std::format("the family of an argument of `export {}`", out.name),
                          "the container item's handler");
            continue;
        }
        prog.idl_described.push_back(std::move(out));
    }
    idl_exports_.clear();
    file_ = saved_file; node_line_ = saved_line; cur_package_ = saved_pkg; ctx_ = saved_ctx;
}

void SemaChecker::check_interfaces_() {
    if (idl_methods_.empty()) return;
    using K = LogosType::Kind;
    auto saved_file = file_; auto saved_line = node_line_; auto saved_span = node_span_; auto saved_ctx = ctx_;
    auto saved_pkg = cur_package_;
    const LangItem* li_ref = lang_item("idl_ref");
    const LangItem* li_in  = lang_item("idl_in");
    const LangItem* li_out = lang_item("idl_out");
    auto is_lang = [&](TypeRef t, const LangItem* li) { return is_lang_struct_(t, li); };
    auto is_channel = [&](TypeRef t) { return is_lang(t, li_in) || is_lang(t, li_out); };
    // Empty when `t` crosses the wire; otherwise why not. The stdlib's `Wire`
    // (logos.lang.idl) says which types cross; sema adds what a bound cannot:
    // a `Ref` names an interface, a channel is a top-level parameter, and a type
    // naming a parameter or a projection is decided per instantiation (D5).
    std::function<std::string(TypeRef, bool)> wire = [&](TypeRef t, bool param) -> std::string {
        if (!t) return {};
        if (is_channel(t)) {
            if (!param) return std::format("`{}` is a call's channel: it is a parameter, never a result "
                                           "or part of one", type_display(t));
            auto ta = TypeRef(t).type_args();
            return ta.empty() ? std::string{} : wire(ta[0], false);
        }
        bool open = false;
        std::string bad;
        std::function<void(TypeRef)> walk = [&](TypeRef x) {
            if (!x || !bad.empty()) return;
            auto k = TypeRef(x).kind();
            if (k == K::TypeVar || k == K::AssocType || k == K::Error) { open = true; return; }
            if (is_channel(x)) {
                bad = std::format("`{}` is a call's channel: it is a parameter, never part of one", type_display(x));
                return;
            }
            if (is_lang(x, li_ref)) {
                auto ta = TypeRef(x).type_args();
                std::string tn = ta.empty() || !ta[0] ? std::string() : std::string(TypeRef(ta[0]).trait_name());
                const SemaTraitInfo* ti = tn.empty() ? nullptr : resolve_trait(tn);
                if (!ti || !ti->is_interface)
                    bad = std::format("`{}` is not a reference to an object: write `Ref<dyn I>` with I an "
                                      "`#[interface]` trait", type_display(x));
                return;
            }
            for (auto a : TypeRef(x).type_args()) walk(a);
            if (TypeRef(x).pointee()) walk(TypeRef(x).pointee());
        };
        walk(t);
        if (!bad.empty()) return bad;
        if (open) return {};
        if (obl::select(obl_table_now_(), obl_env_(), "logos.lang.idl::Wire", t, {}).holds()) return {};
        return std::format("`{}` does not cross the wire: an interface takes and returns WritField types "
                           "(scalars, `&str`, schemas, sequences), `Option`/`Result` of them, and `Ref<dyn I>` "
                           "(logos.lang.idl::Wire)", type_display(t));
    };
    // ADR 0064 I3: each method as judged, for the description document, in declaration order.
    std::vector<std::tuple<uint32_t, std::string, IdlIface::Method>> described;
    for (auto& [key, im] : idl_methods_) {
        file_ = im.file; node_line_ = im.line; node_span_ = im.span; ctx_ = im.ctx;
        cur_package_ = im.package;   // names resolve in the trait's package
        const std::string who = std::format("interface '{}': method '{}'", im.trait, im.method);
        if (!im.has_receiver)
            error(std::format("{} takes `&self`: an interface method is a command sent to an object "
                              "(ADR 0064 D3)", who));
        else if (!im.receiver || TypeRef(im.receiver).kind() != K::Ref ||
                 !TypeRef(im.receiver).pointee() || TypeRef(TypeRef(im.receiver).pointee()).kind() != K::TypeVar)
            error(std::format("{} takes `&self`, not `{}`: an object is shared by every holder of a "
                              "reference to it", who, im.receiver ? type_display(im.receiver) : std::string("self")));
        if (im.has_default)
            error(std::format("{} has a default body: an interface is a specification its implementations "
                              "meet (ADR 0064 D4)", who));
        if (!im.lifetime_params.empty())
            error(std::format("{} declares lifetime parameter `{}`: a command document carries no borrows",
                              who, im.lifetime_params[0]));
        for (size_t j = 0; j < im.param_types.size(); ++j)
            if (auto w = wire(im.param_types[j], true); !w.empty())
                error(std::format("{}: parameter '{}': {}", who, j < im.param_names.size() ? im.param_names[j] : "?", w));
        if (im.ret_type && !types_equal(im.ret_type, void_t()))
            if (auto w = wire(im.ret_type, false); !w.empty())
                error(std::format("{}: the result: {}", who, w));
        if (im.command.empty()) continue;
        auto [spkg, ssi] = find_struct_by_name(im.command);
        if (!ssi || !ssi->is_schema || ssi->is_schema_enum) {
            error(std::format("{}: `#[command({})]` names no schema", who, im.command));
            continue;
        }
        {
            const std::string ikey = im.package + "::" + im.trait;
            auto& ii = idl_ifaces_[ikey];
            if (ii.name.empty()) {
                ii.pkg = im.package; ii.name = im.trait;
                if (const SemaTraitInfo* ti = resolve_trait(im.trait))
                    for (auto& tp : ti->type_params) ii.type_params.push_back(tp.name);
            }
            IdlIface::Method dm;
            dm.name = im.method;
            for (auto& tp : im.type_params) dm.type_params.push_back(tp.name);
            for (size_t j = 0; j < im.param_types.size(); ++j)
                dm.params.emplace_back(j < im.param_names.size() ? im.param_names[j] : "_", im.param_types[j]);
            dm.ret = im.ret_type ? im.ret_type : void_t();
            dm.command_pkg = spkg;
            dm.command = im.command;
            described.emplace_back(im.order, ikey, std::move(dm));
        }
        std::vector<std::pair<std::string, TypeRef>> fields, params;
        for (size_t i = 0; i < ssi->schema_fields.size(); ++i)
            if (!schema_retired_(*ssi, i))
                fields.emplace_back(std::string(ssi->schema_fields[i].name), ssi->schema_fields[i].type);
        for (size_t j = 0; j < im.param_types.size(); ++j)
            if (!is_channel(im.param_types[j]))
                params.emplace_back(j < im.param_names.size() ? im.param_names[j] : "_", im.param_types[j]);
        if (fields.size() != params.size()) {
            error(std::format("{}: its command `{}` has {} field(s), the method {} parameter(s) besides its "
                              "channels; the parameters are the command's fields", who, im.command,
                              fields.size(), params.size()));
            continue;
        }
        for (size_t i = 0; i < fields.size(); ++i)
            if (fields[i].first != params[i].first || !types_equal(fields[i].second, params[i].second)) {
                error(std::format("{}: its command `{}`: parameter {} is `{}: {}`, the schema's field {} is "
                                  "`{}: {}`", who, im.command, i + 1, params[i].first, type_display(params[i].second),
                                  i + 1, fields[i].first, type_display(fields[i].second)));
                break;
            }
    }
    std::sort(described.begin(), described.end(),
              [](const auto& a, const auto& b) { return std::get<0>(a) < std::get<0>(b); });
    for (auto& [o, ikey, dm] : described) idl_ifaces_[ikey].methods.push_back(std::move(dm));
    idl_methods_.clear();
    cur_package_ = saved_pkg;
    file_ = saved_file; node_line_ = saved_line; node_span_ = saved_span; ctx_ = saved_ctx;
}

void SemaChecker::lower_program(const std::vector<writ::Writ>& asts, lir::LProgram& prog) {
    index_holders_(asts);
    using namespace ast;
    const bool phase_dbg = []{
        const char* e = std::getenv("LOGOS_SEMA_PHASE_TIMING");
        return e && e[0] && e[0] != '0';
    }();
    auto t_phase = std::chrono::steady_clock::now();
    auto tick = [&](const char* l) {
        if (!phase_dbg) return;
        auto now = std::chrono::steady_clock::now();
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - t_phase).count();
        std::fprintf(stderr, "[sema-lower] %-24s %6ld us\n", l, (long)us);
        t_phase = now;
    };
    // B64: variance fixed-point — runs after collect_*, before any lower_fn
    // (the subtype check at return / arg / let-init sites consults the table).
    compute_variances();
    check_deferred_lt_arity_();
    check_interfaces_();
    tick("variances");
    // Per-ast timing accumulators (only populated when phase_dbg).
    int64_t total_binary_us  = 0;
    int64_t total_user_us    = 0;
    size_t  count_binary     = 0;
    size_t  count_user       = 0;
    int64_t max_binary_us    = 0;
    int64_t max_user_us      = 0;
    // M5 step 6: LIR bundle install + capture state.
    //   m5_bundle_active: bundle was valid at start of run() and spliced
    //     into prog before the loop; binary ASTs skip lower_module_items.
    //   m5_capture_active: bundle was NOT valid → this run is the populator;
    //     we record per-binary-AST ranges in unflagged prog vectors so the
    //     bundle can be assembled after the loop + re-attachment pass.
    const char* m5_lir_off_env = std::getenv("LOGOS_M5_LIR_OFF");
    const bool  m5_lir_off     = m5_lir_off_env && m5_lir_off_env[0] && m5_lir_off_env[0] != '0';
    const bool m5_bundle_active = cache_ && cache_->impl()->lir_bundle.valid && !m5_lir_off;
    // M6.1: in keep_user_state mode the bundle accumulates incrementally
    // across sema_lower calls — every call captures its own delta-asts'
    // contributions and appends to the bundle. In default mode the bundle
    // is captured-once-on-first-call (current Step 6 behavior).
    const bool m5_keep_user = cache_ && cache_->impl()->keep_user_state;
    const bool m5_capture_active = cache_ && !m5_lir_off &&
        (m5_keep_user || !cache_->impl()->lir_bundle.valid);
    if (m5_bundle_active) {
        // Splice the bundle into prog up-front. Per-AST loop will skip
        // binary ASTs entirely (their contribution is already in prog).
        const auto& c = cache_->impl()->lir_bundle;
        prog.structs.insert                (prog.structs.end(),                c.structs.begin(),                c.structs.end());
        prog.struct_specializations.insert (prog.struct_specializations.end(), c.struct_specializations.begin(), c.struct_specializations.end());
        prog.enums.insert                  (prog.enums.end(),                  c.enums.begin(),                  c.enums.end());
        prog.functions.insert              (prog.functions.end(),              c.functions.begin(),              c.functions.end());
        prog.specializations.insert        (prog.specializations.end(),        c.specializations.begin(),        c.specializations.end());
        prog.consts.insert                 (prog.consts.end(),                 c.consts.begin(),                 c.consts.end());
        // Imported `pub static`s arrive via this cache merge, bypassing the
        // collect STATIC_DEF path that registers a static in module_statics_.
        // Without that registration a consumer's READ of an imported static
        // isn't recognised as a static — it stays a bare VarRef that resolves to
        // nothing (empty fn body → SIGSEGV). Register them here so reads lower to
        // the static's global address (its already-qualified link symbol).
        for (auto& cc : c.consts)
            if (cc.is_static()) {
                const std::string sk = sema_key(cc.pkg(), cc.name());
                module_statics_[sk] = std::string(cc.sym());
                if (cc.is_mut()) module_static_muts_.insert(sk);
                if (cc.is_extern()) module_extern_statics_.insert(sk);
            }
        prog.type_aliases.insert           (prog.type_aliases.end(),           c.type_aliases.begin(),           c.type_aliases.end());
        prog.traits.insert                 (prog.traits.end(),                 c.traits.begin(),                 c.traits.end());
        prog.impls.insert                  (prog.impls.end(),                  c.impls.begin(),                  c.impls.end());
        prog.inst_annotations.insert       (prog.inst_annotations.end(),       c.inst_annotations.begin(),       c.inst_annotations.end());
        prog.dispatch_entries.insert       (prog.dispatch_entries.end(),       c.dispatch_entries.begin(),       c.dispatch_entries.end());
        prog.module_inner_docs.insert      (prog.module_inner_docs.end(),      c.module_inner_docs.begin(),      c.module_inner_docs.end());
    }
    // Per-binary-AST range tracking for unflagged vectors (when capturing).
    // Indices into unflagged prog vectors right after each binary AST's
    // lower_module_items. Used to filter binary contributions out of the
    // post-loop prog state for bundling.
    struct BinaryAstRange {
        size_t structs_b = 0, structs_e = 0;
        size_t struct_specs_b = 0, struct_specs_e = 0;
        size_t functions_b = 0, functions_e = 0;
        size_t specializations_b = 0, specializations_e = 0;
        size_t enums_b = 0, enums_e = 0;
        size_t consts_b = 0, consts_e = 0;
        size_t type_aliases_b = 0, type_aliases_e = 0;
        size_t traits_b = 0, traits_e = 0;
        size_t impls_b = 0, impls_e = 0;
        size_t inst_annotations_b = 0, inst_annotations_e = 0;
        size_t dispatch_entries_b = 0, dispatch_entries_e = 0;
        size_t module_inner_docs_b = 0, module_inner_docs_e = 0;
        bool   is_binary = true;
    };
    std::vector<BinaryAstRange> m5_ranges;
    pkg_last_ast_.clear();
    // KEY-IDENTITY: a package's full dotted name IS its identity (no package qualifies a package).
    for (size_t i = 0; i < asts.size(); ++i)
        pkg_last_ast_[read_package_name(asts[i].root_object().as_tiny_map())] = i;
    for (size_t i = 0; i < asts.size(); ++i) {
        // M6.1: delta mode — this AST was processed in a prior sema_lower
        // call within this compile session. Its prog contributions are
        // expected to already be in `prog` (either via bundle splice for
        // binary, or via cache's keep_user_state for user content) — no
        // need to re-walk it.
        if (i < delta_start_idx_) continue;
        auto _ast_t0 = phase_dbg
            ? std::chrono::steady_clock::now()
            : std::chrono::steady_clock::time_point{};
        cur_ast_idx_ = i;
        holder_ = asts[i].holder();
        file_ = (filenames_ && i < filenames_->size()) ? (*filenames_)[i] : std::string{};
        cur_unit_key_ = unit_key_for_ast(i);   // UnitGraph §1.2 — moves WITH file_
        cur_from_binary_ = (from_binary_ && i < from_binary_->size()) ? (*from_binary_)[i] : false;
        cur_from_lazy_   = (is_lazy_     && i < is_lazy_->size())     ? (*is_lazy_)[i]     : false;
        cur_module_id_   = (module_ids_  && i < module_ids_->size())  ? (*module_ids_)[i] : std::string{};
        auto root = asts[i].root_object().as_tiny_map();
        cur_root_ = root;
        cur_package_ = read_package_name(root);
        if (!cur_package_.empty() && !cur_module_id_.empty())
            pkg_module_ids_[cur_package_] = cur_module_id_;
        // M5 step 6: bundle hit → binary AST is already in prog; skip the
        // entire lower walk for it.
        if (m5_bundle_active && cur_from_binary_) {
            if (phase_dbg) {
                auto _ast_t1 = std::chrono::steady_clock::now();
                auto us = std::chrono::duration_cast<std::chrono::microseconds>(_ast_t1 - _ast_t0).count();
                total_binary_us += us;
                ++count_binary;
                if (us > max_binary_us) max_binary_us = us;
            }
            continue;
        }
        // Record per-AST baseline sizes for unflagged vectors so the
        // bundle assembler can pick out this AST's contributions.
        // M6.1: in keep_user_state mode, capture user-AST contributions too.
        BinaryAstRange rng{};
        const bool capture_this_ast =
            m5_capture_active &&
            (cur_from_binary_ || (cache_ && cache_->impl()->keep_user_state));
        if (capture_this_ast) {
            rng.structs_b           = prog.structs.size();
            rng.struct_specs_b      = prog.struct_specializations.size();
            rng.functions_b         = prog.functions.size();
            rng.specializations_b   = prog.specializations.size();
            rng.enums_b             = prog.enums.size();
            rng.consts_b            = prog.consts.size();
            rng.type_aliases_b      = prog.type_aliases.size();
            rng.traits_b            = prog.traits.size();
            rng.impls_b             = prog.impls.size();
            rng.inst_annotations_b  = prog.inst_annotations.size();
            rng.dispatch_entries_b  = prog.dispatch_entries.size();
            rng.module_inner_docs_b = prog.module_inner_docs.size();
        }
        // Rebuild import scope (same logic as in collect()) so find_*_by_name
        // works during lowering for cross-package type lookups.
        cur_imports_ = build_import_scope_(root, /*diagnose=*/false);   // Q1 row 2: collect's builder
        check_value_imports_();
        inject_implicit_prelude_(root);
        const bool lir_own = sema_persist::producer_armed() && !sema_persist::binary_ast(holder_);
        if (lir_own) lir_capture_begin_(prog);
        if (!(cur_from_binary_ && !lir_own && lir_install_(prog))) lower_module_items(root, prog);
        if (lir_own) lir_capture_end_(prog);
        if (capture_this_ast) {
            rng.is_binary           = cur_from_binary_;
            rng.structs_e           = prog.structs.size();
            rng.struct_specs_e      = prog.struct_specializations.size();
            rng.functions_e         = prog.functions.size();
            rng.specializations_e   = prog.specializations.size();
            rng.enums_e             = prog.enums.size();
            rng.consts_e            = prog.consts.size();
            rng.type_aliases_e      = prog.type_aliases.size();
            rng.traits_e            = prog.traits.size();
            rng.impls_e             = prog.impls.size();
            rng.inst_annotations_e  = prog.inst_annotations.size();
            rng.dispatch_entries_e  = prog.dispatch_entries.size();
            rng.module_inner_docs_e = prog.module_inner_docs.size();
            m5_ranges.push_back(rng);
        }
        if (phase_dbg) {
            auto _ast_t1 = std::chrono::steady_clock::now();
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(_ast_t1 - _ast_t0).count();
            if (cur_from_binary_) {
                total_binary_us += us;
                ++count_binary;
                if (us > max_binary_us) max_binary_us = us;
            } else {
                total_user_us += us;
                ++count_user;
                if (us > max_user_us) max_user_us = us;
            }
            if (us >= 3000) {  // also flag outliers (≥3ms)
                std::fprintf(stderr,
                    "[sema-lower]   ast[%zu] %s file='%s' %ldus\n",
                    i, cur_from_binary_ ? "(bin)" : "(usr)",
                    file_.c_str(), (long)us);
            }
        }
    }
    if (phase_dbg) {
        std::fprintf(stderr,
            "[sema-lower] per-ast: binary=%zu/%lldus(max=%lld) user=%zu/%lldus(max=%lld)\n",
            count_binary, (long long)total_binary_us, (long long)max_binary_us,
            count_user, (long long)total_user_us, (long long)max_user_us);
        // How many from_binary fn bodies were skeleton-skipped this run
        // (their symbol is in a linked .o, so the body is forward-declared
        // + linked rather than lowered).
        std::fprintf(stderr,
            "[sema-lower] skel_skip_count=%zu tmpl_ext_ref_count=%zu\n",
            skel_skip_count_, tmpl_ext_ref_count_);
    }
    cur_package_ = {};
    cur_imports_ = {};

    // ── Impl-method re-attachment pass ─────────────────────────────
    // lower_impl_block tries to attach methods to their target struct's
    // template by scanning prog.structs at impl-lowering time. When the
    // struct is in a *later-processed* ast (typical for derive-emitted
    // structs in synth docs appended at the end), the lookup misses
    // and methods land in prog.functions. mono's
    // struct_method_templates_ is built from struct.methods only, so
    // those orphaned methods are never cloned for concrete struct
    // instantiations → dyn vtable lookup fails.
    //
    // Walk prog.functions for impl-method-shaped names
    // (`<Struct>__<method>__[fg]__<sig>`) whose <Struct> exists as a
    // generic template in prog.structs. Move into struct.methods.
    {
        // Bare struct name → all generic templates of that name (there may be
        // same-named generic templates in distinct packages, e.g. stdlib
        // `Rc<T>` vs a user struct also named `Rc`). We disambiguate by package
        // at lookup so a user struct's impl method is NEVER mis-hosted into a
        // stdlib generic template of the same bare name (which would drop it
        // from prog.functions AND from the user struct's own emission → a `&user
        // Rc as &dyn Trait` vtable slot then references an un-emitted method →
        // SIGSEGV). Fixes user-struct-shadows-stdlib (Rc/Arc/Box/Vec/…).
        std::unordered_map<std::string, std::vector<lir_view::StructView*>> templates_by_name;
        for (auto& sd : prog.structs) {
            if (sd.type_params_empty()) continue;
            templates_by_name[std::string(sd.name())].push_back(&sd);
        }
        // SEPARATOR CLASS. The owner is recovered by ANCHORING on the method's
        // own CARRIED name (dk::METHOD_BASE, written by sema's lower_fn): the
        // owner is exactly what precedes `"__" <method_base> ("__f__"|"__g__")`.
        // `nm.find("__")` was a guess that named `a` for `a_`'s methods and cut
        // inside any method name containing `__`.
        // Returns a view INTO `nm` (which must outlive the result — see the
        // dangling-view note at the call site).
        auto is_impl_method_shape = [](lir_view::FunctionView fpv) -> std::string_view {
            std::string_view nm = fpv.name();
            if (auto dot = nm.rfind('.'); dot != std::string_view::npos)
                nm.remove_prefix(dot + 1);
            std::string_view mb = fpv.method_base();
            if (!mb.empty()) {
                for (size_t p = nm.find(mb); p != std::string_view::npos;
                     p = nm.find(mb, p + 1)) {
                    if (p < 2 || nm.compare(p - 2, 2, "__") != 0) continue;
                    size_t after = p + mb.size();
                    if (after + 5 > nm.size()) continue;
                    if (nm.compare(after, 5, "__f__") != 0 &&
                        nm.compare(after, 5, "__g__") != 0) continue;
                    auto owner = nm.substr(0, p - 2);
                    if (owner.empty() || owner[0] == '$') return {};
                    return owner;
                }
                // METHOD_BASE present but the name is NOT that composition:
                // that is a fact (a free fn, a synthetic), not a licence to
                // guess a boundary. Fail closed, as this predicate always did.
                return {};
            }
            // No carried method base (older mirrors / synthesised decls):
            // the legacy anchored scan, kept only as the fallback.
            auto sep = nm.find("__");
            if (sep == std::string_view::npos) return {};
            if (mname::sig_boundary(nm, sep) == std::string_view::npos) return {};
            auto base = nm.substr(0, sep);
            if (base.empty() || base[0] == '$') return {};
            return base;
        };
        std::vector<lir::LFunctionPtr> kept;
        kept.reserve(prog.functions.size());
        for (auto& fp : prog.functions) {
            if (!fp) continue;
            // fp.name() is a doc-backed string_view — hand it over DIRECTLY.
            // Wrapping it in std::string(...) made `base` (a substr view
            // returned by is_impl_method_shape) dangle into the destroyed
            // temporary: usually-still-intact freed heap, occasionally
            // reused → garbage lookups (once-per-thousands flaky tests,
            // and a latent mis-hosting/miscompile channel).
            // A method lowered in the struct-template form before its struct
            // was (lower_impl_block's deferred host: IMPL_TYPE_PARAMS present)
            // belongs to the template its target names — by package and name.
            if (!fp.impl_type_params_empty()) {
                TypeRef itp = fp.impl_target_pattern(prog.type_pool.impl());
                std::string tname = itp ? std::string(TypeRef(itp).struct_name()) : std::string();
                // `$` is legal inside a base name (a block-local `f$W`); only the
                // instance (`$G`) and module (`$M`) suffixes are cut.
                for (const char* sfx : {"$G", "$M"})
                    if (auto d = tname.find(sfx); d != std::string::npos) tname.resize(d);
                lir_view::StructView* tmpl = nullptr;
                if (auto it = templates_by_name.find(tname); it != templates_by_name.end())
                    for (auto* cand : it->second)
                        if (cand->pkg() == TypeRef(itp).pkg_name()) { tmpl = cand; break; }
                if (!tmpl) {
                    std::fprintf(stderr, "internal: impl method `%s` was deferred to the template of `%s`, "
                                 "which was never lowered\n", std::string(fp.name()).c_str(),
                                 itp ? type_str(itp).c_str() : "?");
                    std::abort();
                }
                lir_mirror_struct_append_method(prog, *tmpl, fp);
                continue;
            }
            auto base = is_impl_method_shape(fp);
            lir_view::StructView* host = nullptr;
            // An impl whose recorded target names none of its parameters
            // (`impl<E: Error> From<E> for Box<dyn Error>`) left its methods
            // free on purpose (impl lowering): the name does not re-host them.
            if (TypeRef itp = fp.impl_target_pattern(prog.type_pool.impl())) {
                std::function<bool(TypeRef)> has_var = [&](TypeRef t) -> bool {
                    if (!t) return false;
                    auto k = TypeRef(t).kind();
                    if (k == LogosType::Kind::TypeVar || k == LogosType::Kind::ConstVar) return true;
                    for (auto a : TypeRef(t).type_args()) if (has_var(a)) return true;
                    return has_var(TypeRef(t).pointee()) || has_var(TypeRef(t).elem());
                };
                const auto k = TypeRef(itp).kind();
                if ((k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct) || !has_var(itp))
                    base = {};
            }
            if (!base.empty()) {
                auto it = templates_by_name.find(std::string(base));
                if (it != templates_by_name.end()) {
                    // Only adopt the method into a generic template in the SAME
                    // package as the method (declared in `impl … for <Struct>`).
                    // A cross-package bare-name match (user `Rc` vs stdlib
                    // `Rc<T>`) must NOT move it. Prefer exact-pkg; if the method
                    // carries no package, fall back to a sole candidate.
                    for (auto* cand : it->second)
                        if (cand->pkg() == fp.package()) { host = cand; break; }
                    if (!host && fp.package().empty() && it->second.size() == 1)
                        host = it->second.front();
                }
            }
            if (host) lir_mirror_struct_append_method(prog, *host, fp);
            else      kept.push_back(std::move(fp));
        }
        prog.functions = std::move(kept);
    }

    describe_idl_exports_(prog);   // ADR 0064 I3: every item lowered, every impl known
    prog.no_main = prog.no_main || program_no_main_;

    // ── M5 step 6: bundle-assembly (populator run only) ─────────────
    // Walk the assembled prog and copy binary-origin items into the
    // cache bundle. For StructDraft/LFunctionPtr we use the
    // `from_binary_module` flag (survives re-attachment and matches
    // both prog.functions orphans and struct.methods early-bindings).
    // For unflagged vectors (impls, enums, consts, ...) we use the
    // per-binary-AST [b,e) ranges captured during the loop — these
    // vectors are append-only across the loop, so original positions
    // are still valid post-re-attachment.
    if (m5_capture_active) {
        auto& b = cache_->impl()->lir_bundle;
        const bool keep_user = cache_ && cache_->impl()->keep_user_state;
        // M6.1: in keep_user_state mode the bundle accumulates across
        // sema_lower calls. Structs/struct_specs/fns/specializations are
        // captured via the original Step 6 path (iterate prog with
        // flag-relaxed filter — keep_user accepts user content too) and
        // since the iteration covers all of prog (bundle splice + this
        // call's deltas), we CLEAR these vectors first to avoid the
        // splice contents being re-captured as duplicates. This keeps
        // capture-after-re-attachment semantics so cross-AST early-binding
        // is reflected naturally. Cost: ~3000 shared_ptr refcount-bumps
        // per call (~1-2ms).
        //
        // Unflagged vectors (impls/enums/consts/...) use per-AST ranges,
        // which capture only this call's deltas — these APPEND to the
        // existing bundle. *_binary_end is set only on the first capture
        // (binary ranges emitted first); subsequent calls (keep_user) add
        // user deltas which don't extend the binary region.
        if (keep_user) {
            b.structs.clear();
            b.struct_specializations.clear();
            b.functions.clear();
            b.specializations.clear();
        }
        // Structs are now Writ StructView handles over a shared mirror —
        // value-copy the handle (no struct clone / method re-emit). Method
        // filtering for binary-only capture is handled by the bundle's
        // filter_methods on reset/next sema_lower.
        for (auto& sd : prog.structs) {
            if (!keep_user && !sd.from_binary_module()) continue;
            b.structs.push_back(sd);
        }
        for (auto& sd : prog.struct_specializations) {
            if (!keep_user && !sd.from_binary_module()) continue;
            b.struct_specializations.push_back(sd);
        }
        for (auto& fp : prog.functions)
            if (fp && (keep_user || fp.from_binary_module())) b.functions.push_back(fp);
        for (auto& fp : prog.specializations)
            if (fp && (keep_user || fp.from_binary_module())) b.specializations.push_back(fp);
        // Unflagged vectors: per-AST range emit. Binary first (to set the
        // boundary), then user. On non-first call (keep_user mode only,
        // bundle already valid), the boundary stays at its first-call value.
        const bool first_capture = !b.valid;
        auto emit_range = [&](const BinaryAstRange& r) {
            for (size_t k = r.enums_b; k < r.enums_e; ++k)
                b.enums.push_back(prog.enums[k]);
            for (size_t k = r.consts_b; k < r.consts_e; ++k)
                b.consts.push_back(prog.consts[k]);
            for (size_t k = r.type_aliases_b; k < r.type_aliases_e; ++k)
                b.type_aliases.push_back(prog.type_aliases[k]);
            for (size_t k = r.traits_b; k < r.traits_e; ++k)
                b.traits.push_back(prog.traits[k]);
            for (size_t k = r.impls_b; k < r.impls_e; ++k)
                b.impls.push_back(prog.impls[k]);
            for (size_t k = r.inst_annotations_b; k < r.inst_annotations_e; ++k)
                b.inst_annotations.push_back(prog.inst_annotations[k]);
            for (size_t k = r.dispatch_entries_b; k < r.dispatch_entries_e; ++k)
                b.dispatch_entries.push_back(prog.dispatch_entries[k]);
            for (size_t k = r.module_inner_docs_b; k < r.module_inner_docs_e; ++k)
                b.module_inner_docs.push_back(prog.module_inner_docs[k]);
        };
        for (auto& r : m5_ranges) if (r.is_binary) emit_range(r);
        if (first_capture) {
            b.enums_binary_end             = b.enums.size();
            b.consts_binary_end            = b.consts.size();
            b.type_aliases_binary_end      = b.type_aliases.size();
            b.traits_binary_end            = b.traits.size();
            b.impls_binary_end             = b.impls.size();
            b.inst_annotations_binary_end  = b.inst_annotations.size();
            b.dispatch_entries_binary_end  = b.dispatch_entries.size();
            b.module_inner_docs_binary_end = b.module_inner_docs.size();
        }
        for (auto& r : m5_ranges) if (!r.is_binary) emit_range(r);
        b.valid = true;
    }
}

// Parse one annotation literal AST node into an LAnnotationValue.
// Handles LIT_INT, LIT_FLOAT, LIT_BOOL, LIT_STR, ENUM_LIT, ANNOT_ARR.
lir::LAnnotationValue SemaChecker::parse_annot_literal(TinyMapView v) {
    using Kind = lir::LAnnotationValue::Kind;
    lir::LAnnotationValue out;
    int32_t c = code_of(v);
    if (c == la::LIT_INT) {
        out.kind = Kind::Int;
        auto sv = str_of(v.get(la::VALUE.code));
        out.i = parse_int_literal(sv);
    } else if (c == la::LIT_FLOAT) {
        out.kind = Kind::Float;
        std::string s(str_of(v.get(la::VALUE.code)));
        s.erase(std::remove(s.begin(), s.end(), '_'), s.end());
        // strip optional f32/f64 suffix
        if (s.size() > 3 && (s.ends_with("f32") || s.ends_with("f64")))
            s.resize(s.size() - 3);
        out.f = parse_float_literal(s);
    } else if (c == la::LIT_BOOL) {
        out.kind = Kind::Bool;
        AnyVal av = v.get(la::VALUE.code);
        bool b = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
        out.i = b ? 1 : 0;
    } else if (c == la::LIT_STR) {
        out.kind = Kind::Str;
        auto raw = str_of(v.get(la::VALUE.code));
        // Strip surrounding quotes (raw form may lack them for r"..." — handle both).
        std::string inner;
        if (!raw.empty() && (raw.front() == '"')) {
            inner.assign(raw.substr(1, raw.size() - 2));
            // Unescape common escapes (same set used elsewhere in the compiler).
            std::string dec;
            dec.reserve(inner.size());
            for (size_t i = 0; i < inner.size(); ++i) {
                if (inner[i] == '\\' && i + 1 < inner.size()) {
                    switch (inner[++i]) {
                    case 'n':  dec += '\n'; break;
                    case 't':  dec += '\t'; break;
                    case 'r':  dec += '\r'; break;
                    case '\\': dec += '\\'; break;
                    case '"':  dec += '"';  break;
                    case '0':  dec += '\0'; break;
                    default:   dec += '\\'; dec += inner[i]; break;
                    }
                } else {
                    dec += inner[i];
                }
            }
            out.s = std::move(dec);
        } else if (!raw.empty() && raw.starts_with("r\"")) {
            // r"..." raw string: strip r" ... "
            out.s.assign(raw.substr(2, raw.size() - 3));
        } else {
            out.s = std::string(raw);
        }
    } else if (c == la::ENUM_LIT) {
        out.kind = Kind::Enum;
        out.enum_name = std::string(str_of(v.get(la::NAME.code)));
        out.enum_variant = std::string(str_of(v.get(la::FIELD.code)));
    } else if (c == la::ANNOT_ARR) {
        out.kind = Kind::Array;
        if (v.has_key(la::ITEMS)) {
            auto items = arr_of(v.get(la::ITEMS.code));
            for (uint64_t i = 0; i < items.size(); ++i)
                out.arr.push_back(parse_annot_literal(map_of(items.get(i))));
        }
    }
    return out;
}

// Given an annotation AST node whose NAME resolves to a `#[annotation]` datatype,
// build an LAnnotationInstance.  Positional arguments are matched to fields in
// declaration order; named arguments (ANNOT_KV) match by field name.  Missing
// fields are left unset.  Unknown field names / type mismatches emit an error
// but do not abort.
std::optional<lir::LAnnotationInstance>
SemaChecker::build_annotation_instance(TinyMapView ann,
                                       std::string_view ann_name,
                                       std::string_view ann_pkg,
                                       const SemaStructInfo& ann_info) {
    lir::LAnnotationInstance inst;
    inst.ann_name = std::string(ann_name);
    inst.ann_pkg  = std::string(ann_pkg);
    inst.ann_fqn  = ann_pkg.empty() ? std::string(ann_name)
                                    : std::string(ann_pkg) + "::" + std::string(ann_name);

    // Case 1: #[A] — no args.
    if (!ann.has_key(la::ARGS) && !ann.has_key(la::VALUE)) return inst;

    // Case 2: #[A = lit] — single positional, maps to first field.
    if (ann.has_key(la::VALUE)) {
        auto v = map_of(ann.get(la::VALUE.code));
        if (ann_info.fields.empty()) {
            error(std::format("annotation '{}' takes no arguments", ann_name));
            return inst;
        }
        inst.kv.emplace_back(std::string(ann_info.fields[0].name), parse_annot_literal(v));
        return inst;
    }

    // Case 3: #[A(args...)] — iterate arg list.
    auto args_map = map_of(ann.get(la::ARGS.code));
    if (!args_map.has_key(la::ITEMS)) return inst;
    auto items = arr_of(args_map.get(la::ITEMS.code));
    size_t pos_idx = 0;
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto arg = map_of(items.get(i));
        int32_t ac = code_of(arg);
        if (ac == la::ANNOT_KV) {
            auto key = std::string(str_of(arg.get(la::NAME.code)));
            // Validate the field exists on the annotation datatype.
            bool found = false;
            for (auto& f : ann_info.fields) if (f.name == key) { found = true; break; }
            if (!found) {
                error(std::format("annotation '{}' has no field '{}'", ann_name, key));
                continue;
            }
            auto val = map_of(arg.get(la::VALUE.code));
            inst.kv.emplace_back(std::move(key), parse_annot_literal(val));
        } else if (ac == la::ANNOT_POS) {
            if (pos_idx >= ann_info.fields.size()) {
                error(std::format("annotation '{}' takes at most {} positional args",
                                  ann_name, ann_info.fields.size()));
                break;
            }
            auto val = map_of(arg.get(la::VALUE.code));
            inst.kv.emplace_back(std::string(ann_info.fields[pos_idx].name),
                                 parse_annot_literal(val));
            ++pos_idx;
        }
        // Legacy {NAME: $1} bare-ident form has no CODE key — ignore for user annotations.
    }
    return inst;
}

// A named trait: its declaration, its methods' `$traitdecl$` signatures and
// its default bodies as generic templates.
void SemaChecker::lower_named_trait_(TinyMapView item, lir::LProgram& prog,
                                     const std::function<void(DeclBuilder&)>& annots) {
    auto td = lower_trait_def(item);
    if (annots) annots(td);
    auto tv = td.view<lir_view::TraitView>();
    // Reject #[type_code] on a template genos (type_params present).
    // It would collide at dispatch-table level: every concrete
    // specialization would land in the same tag-system slot.
    if (tv.type_code() != 0) {
        auto* tit = resolve_trait(std::string(tv.name()));
        if (tit && !tit->type_params.empty())
            error(std::format("genos '{}': #[type_code] on a template "
                              "(parametric) genos is forbidden — "
                              "attach it to a concrete specialization "
                              "(e.g. `#[type_code=N] genos {}<T>;`)",
                              tv.name(), tv.name()));
    }
    auto trait_doc = take_pending_doc();
    td.str(lir_schema::trait_keys::DOC, trait_doc);
    prog.traits.push_back(td.view<lir_view::TraitView>());
    if (auto* ti = resolve_trait(std::string(tv.name())); ti && ti->package == cur_package_) {   // ADR 0054 D6
        const std::string& tn = ti->name;
        lint_private_bounds_(item, ti->vis, "trait", tn, ti->type_params);
        for (auto& b : ti->supertraits) lint_private_iface_(item, ti->vis, "trait", tn, nullptr, &b);
        for (auto& m : ti->methods) {
            const std::string mn = tn + "::" + m.name, mk = m.has_self_receiver ? "method" : "associated function";
            for (TypeRef p : m.param_types) lint_private_iface_(item, ti->vis, mk, mn, p);
            lint_private_iface_(item, ti->vis, mk, mn, m.ret_type);
            lint_private_bounds_(item, ti->vis, mk, mn, m.type_params);
        }
        for (auto& at : ti->assoc_types)
            for (auto& b : at.bounds) lint_private_iface_(item, ti->vis, "associated type", tn + "::" + at.name, nullptr, &b);
    }
    // A trait default body is lowered only as a per-impl copy, so a
    // trait with no implementor is never checked. PROBES.md
    // §2/§7.
    // WF OF AN ASSOCIATED TYPE'S BOUND: `type AuthnBackend:
    // AuthnBackend<User = Self>` sets `User = Self`, and `AuthnBackend`
    // declares `type User: AuthUser` — so `Self: AuthUser` must hold,
    // which only the trait's own supertraits can say (rustc E0277,
    // dropck-only-error). A concrete `X` is left to the impl checks.
    if (auto* _wt = resolve_trait(std::string(tv.name()))) {
        auto self_has = [&](DefId need) -> bool {
            if (need == _wt->def) return true;
            std::set<DefId> seen;
            std::function<bool(DefId)> up = [&](DefId d) -> bool {
                if (!d || !seen.insert(d).second) return false;
                if (d == need) return true;
                auto* ti = trait_info(d);
                if (!ti) return false;
                for (auto& sup : ti->supertraits) if (up(sup.trait_def)) return true;
                return false;
            };
            return up(_wt->def);
        };
        for (auto& at : _wt->assoc_types)
            for (auto& b : at.bounds)
                for (auto& [eqn, eqty] : b.assoc_eqs) {
                    if (!eqty || eqty.kind() != LogosType::Kind::TypeVar ||
                        std::string_view(eqty.type_var_name()) != "Self") continue;
                    auto* bt = trait_info(b.trait_def);
                    if (!bt) continue;
                    for (auto& bat : bt->assoc_types) {
                        if (bat.name != eqn) continue;
                        for (auto& need : bat.bounds)
                            if (need.trait_def && !self_has(need.trait_def))
                                error(std::format(
                                    "trait {}: the trait bound `Self: {}` is not satisfied (E0277) — "
                                    "required by `{}<{} = Self>` on `{}::{}`",
                                    tv.name(), need.trait_name, b.trait_name, eqn, tv.name(), at.name));
                    }
                }
    }
    // LANDED (was PROBE trdefchk): an ORPHAN trait's default
    // bodies are lowered once as GENERIC templates over `Self` and
    // borrow-checked by the pre-mono template pass, as rustc checks
    // them generically; the trait's methods ride along as body-less
    // `$traitdecl$` signatures the checker resolves `self.m()` to.
    {
        std::string _tn(tv.name());
        auto* _tit = resolve_trait(_tn);
        if (_tit) {
            bool _has_impl = false;
            for (auto& kv : impls_)
                if (kv.first.trait_def == _tit->def) { _has_impl = true; break; }
            // The trait's methods as body-less GENERIC signatures,
            // `<pkg>.$traitdecl$<Trait>__<m>`: what a template's
            // `self.m()` means to the borrow checker (the trait's own
            // lifetimes are the caller's, see relate_call).
            bool _any_default = false;
            for (auto& m : _tit->methods) _any_default |= m.has_default;
            // Every trait's signatures, the stdlib's too: a method
            // call on a type parameter bounded by it resolves to
            // them, and a call that resolves to nothing is an
            // internal error, not a guess.
            (void)_any_default;
            if (!logos::probe::on("trdefnogen")) {
                namespace dk = lir_schema::decl_keys;
                // `sub` maps a SUPERTRAIT's parameters to this
                // trait's (empty for the trait's own methods).
                // `tl`: per lifetime of THIS trait, the name the method's signature spells it by
                // ("" where none does), or null.
                auto emit = [&](const SemaTraitMethodInfo& mm, const SemaSubst& sub,
                                const std::vector<std::string>* tl) {
                    auto st = [&](TypeRef t) { return sub.empty() || !t ? t : subst_type_sema(t, sub); };
                    DeclBuilder d(*cur_prog_, lir_schema::decl::Code::Func, /*cap=*/40);
                    d.str_always(dk::NAME, (cur_package_.empty() ? std::string() : cur_package_ + ".") +
                                           "$traitdecl$" + _tn + "__" + mm.name);
                    if (!cur_package_.empty()) d.str(dk::PKG, cur_package_);
                    d.str(dk::TRAITDECL_OF, sema_key(_tit->package, _tit->name) + "::" + mm.name);
                    if (cur_from_binary_) d.flag(dk::FROM_BINARY_MODULE, true);
                    d.type(dk::RET_TYPE, mm.ret_type ? st(mm.ret_type) : prim(LogosType::Kind::Void));
                    if (!mm.param_types.empty()) {
                        auto a = d.array(dk::PARAMS);
                        for (size_t i = 0; i < mm.param_types.size(); ++i) {
                            lir::LParam lp;
                            lp.name = (i == 0 && mm.has_self_receiver) ? std::string("self")
                                                                      : "p" + std::to_string(i);
                            lp.type = st(mm.param_types[i]);
                            a.push_param(lp);
                        }
                    }
                    {
                        TypeParam _stp; _stp.name = kSelfTypeParamName;
                        auto a = d.array(dk::TYPE_PARAMS);
                        a.push_fn_tparam(_stp);
                        for (auto& tp : _tit->type_params) a.push_fn_tparam(tp);
                        for (auto& tp : mm.type_params) a.push_fn_tparam(tp);
                    }
                    // Only the METHOD's own lifetimes are declared: the
                    // trait's stay free in the signature, and free names
                    // are the calling template's own regions.
                    if (!mm.lifetime_params.empty()) {
                        auto a = d.array(dk::LIFETIME_PARAMS);
                        for (auto& l : mm.lifetime_params) a.push_str(l);
                    }
                    // The TRAIT's lifetimes, in order: what a call through `dyn Tr<'x>` binds
                    // them to is the object's k-th trait region (borrow check, dyn_trait_lts_).
                    // A supertrait's method spells them by the supertrait's names.
                    if (tl && !tl->empty()) {
                        auto a = d.array(dk::IMPL_LIFETIMES);
                        for (auto& l : *tl) a.push_str(l);
                    }
                    // The method's `X: 'a` (X = Self, a trait or method parameter) as ("T:<X>", 'a),
                    // the pair mono writes on an instance (#462): the borrow checker's type test.
                    if (!mm.lifetime_outlives.empty() || !mm.tparam_outlives.empty()) {
                        auto a = d.array(dk::LIFETIME_OUTLIVES);
                        for (auto& [x, y] : mm.lifetime_outlives) { a.push_str(x); a.push_str(y); }
                        for (auto& [x, y] : mm.tparam_outlives) { a.push_str("T:" + x); a.push_str(y); }
                    }
                    prog.functions.push_back(d.view<lir_view::FunctionView>());
                };
                // The trait's own methods, then every SUPERTRAIT's not
                // shadowed by a nearer one — what a bound `T: Trait`
                // makes callable on `T`, as Rust has it — each with the
                // supertrait's parameters written in this trait's.
                std::set<std::string> have;
                for (auto& mm : _tit->methods) { emit(mm, {}, &_tit->lifetime_params); have.insert(mm.name); }
                auto bare_lt = [](std::string l) { if (!l.empty() && l[0] == '\'') l.erase(0, 1); return l; };
                // A trait's lifetime names → this trait's, through the supertrait bounds' arguments.
                std::map<const SemaTraitInfo*, std::map<std::string, std::string>> lsubs;
                for (auto& l : _tit->lifetime_params) lsubs[_tit][bare_lt(l)] = bare_lt(l);
                std::set<DefId> seen{_tit->def};
                std::vector<std::pair<const SemaTraitInfo*, SemaSubst>> work{{_tit, {}}};
                while (!work.empty()) {
                    auto [ti, sub] = std::move(work.back());
                    work.pop_back();
                    for (auto& sb : ti->supertraits) {
                        const SemaTraitInfo* sti = trait_info(sb.trait_def);
                        if (!sti || !seen.insert(sb.trait_def).second) continue;
                        SemaSubst ssub;
                        for (size_t i = 0; i < sti->type_params.size() && i < sb.type_args.size(); ++i)
                            ssub[sti->type_params[i].name] =
                                sub.empty() || !sb.type_args[i] ? sb.type_args[i]
                                                                : subst_type_sema(sb.type_args[i], sub);
                        auto& ls = lsubs[sti];
                        for (size_t i = 0; i < sti->lifetime_params.size() && i < sb.lifetime_args.size(); ++i)
                            if (auto it = lsubs[ti].find(bare_lt(sb.lifetime_args[i])); it != lsubs[ti].end())
                                ls[bare_lt(sti->lifetime_params[i])] = it->second;
                        std::vector<std::string> stl;
                        for (auto& l : _tit->lifetime_params) {
                            std::string hit;
                            for (auto& [sn, tn] : ls) if (tn == bare_lt(l)) { hit = "'" + sn; break; }
                            stl.push_back(hit);
                        }
                        for (auto& mm : sti->methods)
                            if (have.insert(mm.name).second) emit(mm, ssub, &stl);
                        work.emplace_back(sti, std::move(ssub));
                    }
                }
            }
            for (auto& m : _tit->methods) {
                if (!m.has_default) continue;
                logos::probe::census("trdef.mint");
                if (_has_impl) { logos::probe::census("trdef.hasimpl"); continue; }
                logos::probe::census("trdef.orphan");
                const bool _emit = !logos::probe::on("trdefnogen");
                namespace dk = lir_schema::decl_keys;
                push_type_params(_tit->type_params);
                const std::string _self_key = kSelfTypeParamName;
                TypeRef _self = make_typevar(_self_key);
                bool _had_self = current_type_params_.count(_self_key) > 0;
                TypeRef _saved_self = _had_self ? current_type_params_[_self_key] : nullptr;
                current_type_params_[_self_key] = _self;
                auto _saved_bounds = current_type_bounds_[_self_key];
                TraitBound _tb; _tb.trait_name = _tn;
                _tb.canonical_trait = _tn;   // the registry key itself
                _tb.identity_trait  = impl_key_trait(_tn);
                _tb.trait_def       = _tit->def;
                current_type_bounds_[_self_key] = {_tb};
                auto* _saved_holder = holder_;
                if (m.default_holder) holder_ = m.default_holder;
                auto _body_scope = default_body_scope_(m.default_holder);
                std::vector<TypeParam> _tps;
                shadow_scope_ = &_tit->lifetime_params;
                // The trait's lifetimes are in scope for the body, as
                // an impl's are for its methods.
                auto _saved_ilp = current_impl_lifetime_params_;
                current_impl_lifetime_params_.assign(_tit->lifetime_params.begin(),
                                                     _tit->lifetime_params.end());
                logos::probe::census("trdef.lower." + _tn + "." + m.name);
                auto _fn = lower_fn(map_of(m.default_ast),
                                    "$traitdef$" + _tn, &_tps);
                logos::probe::census("trdef.lowered." + _tn + "." + m.name);
                current_impl_lifetime_params_ = _saved_ilp;
                shadow_scope_ = nullptr;
                holder_ = _saved_holder;
                _fn.flag(dk::IS_PUB, true);
                // GENERIC over `Self` (and the trait's own type
                // parameters): the pre-mono template pass checks it,
                // mono never instantiates it, codegen never sees it.
                {
                    TypeParam _stp; _stp.name = _self_key; _stp.bounds = {_tb};
                    std::vector<TypeParam> _all{_stp};
                    for (auto& tp : _tit->type_params) _all.push_back(tp);
                    for (auto& tp : _tps)
                        if (tp.name != _self_key &&
                            std::none_of(_all.begin(), _all.end(), [&](const TypeParam& x) { return x.name == tp.name; }))
                            _all.push_back(tp);
                    auto a = _fn.array(dk::TYPE_PARAMS);
                    for (auto& tp : _all) a.push_fn_tparam(tp);
                }
                // The trait's lifetime parameters are the body's own
                // universal regions (`trait Foo<'a>`: `'a` is fixed for
                // the whole impl, not late-bound per call).
                if (m.lifetime_params.empty() && !_tit->lifetime_params.empty()) {
                    auto a = _fn.array(dk::LIFETIME_PARAMS);
                    for (auto& l : _tit->lifetime_params) a.push_str(l);
                }
                // `trdefnogen` = the same check without the emit.
                if (_emit) prog.functions.push_back(_fn.view<lir_view::FunctionView>());
                current_type_bounds_[_self_key] = _saved_bounds;
                if (_had_self) current_type_params_[_self_key] = _saved_self;
                else current_type_params_.erase(_self_key);
                pop_type_params(_tit->type_params);
            }
        }
    }
}

void SemaChecker::lower_static_def_(TinyMapView item, lir::LProgram& prog) {
    // §6.2 statics (S25): real global storage. mlir-gen emits one
    // llvm.mlir.global per item (keyed by sym) instead of inlining
    // the value at each use like a const.
    namespace dk = lir_schema::decl_keys;
    auto [cb, value] = lower_const_def(item);
    bool is_mut    = item.has_key(la::IS_MUT);
    bool is_extern = !item.has_key(la::VALUE);
    std::string cname(cb.view<lir_view::ConstView>().name());
    cb.flag(dk::IS_STATIC, true);
    if (is_mut)    cb.flag(dk::IS_MUT, true);
    if (is_extern) cb.flag(dk::IS_EXTERN, true);
    // External: no initializer (omit VALUE == old null LConst.value).
    if (!is_extern) cb.expr(dk::VALUE, value);
    // Symbol was registered (module-qualified) in module_statics_ during
    // collect; non-static-collected statics fall back to pkg$name.
    auto sit = module_statics_.find(sema_key(cur_package_, cname));
    std::string sym = sit != module_statics_.end()
        ? sit->second
        : std::string(cur_package_) + "$" + cname;
    cb.str(dk::SYM, sym);
    cb.str(dk::DOC, take_pending_doc());
    prog.consts.push_back(cb.view<lir_view::ConstView>());
}

// The block-local fn items the enclosing fn queued (lower_nested_fn), each a
// fn of its own: lowered with no enclosing locals in scope (an item captures
// nothing), the enclosing bodies' items still named. Their own items queue in
// turn.
void SemaChecker::drain_nested_fns_(lir::LProgram& prog) {
    while (!pending_nested_fns_.empty()) {
        PendingNestedFn p = std::move(pending_nested_fns_.back());
        pending_nested_fns_.pop_back();
        auto saved_items = std::move(local_fn_items_);
        auto saved_types = std::move(local_type_scopes_);
        local_fn_items_ = std::move(p.scope);
        local_type_scopes_ = std::move(p.types);
        std::optional<ImportScope> saved_imports;
        if (p.imports) { saved_imports = std::move(cur_imports_); cur_imports_ = std::move(*p.imports); }
        auto fp = lower_fn(p.node, {}, nullptr, p.sym);
        prog.functions.push_back(fp.view<lir_view::FunctionView>());
        if (saved_imports) cur_imports_ = std::move(*saved_imports);
        local_fn_items_ = std::move(saved_items);
        local_type_scopes_ = std::move(saved_types);
    }
}

// The module-level registrations lowering makes before its items (source
// impls, mappings, containers); also run for a binary AST whose LIR is spliced.
void SemaChecker::lower_module_prescan_(TinyMapView mod) {
    if (!mod.has_key(la::ITEMS)) return;
    auto items = arr_of(mod.get(la::ITEMS.code));
    // ADR 0016 §6: built-in source impls (Writ/IncrRec) — seed once.
    seed_builtin_source_impls();

    // ── #[derive_graph_source] pre-scan (ADR 0016 case 2b, static) ─────
    // The derive's emitted impl arrives as a NEW AST one metaprog round LATER
    // than the deem! sites that read its source_rels — so the registration is
    // seeded by CONVENTION here: the vocabulary comes from the GraphSource
    // trait (collected from stdlib before lowering), the materializer name is
    // the derive's contract, `__gs_edges_<T>`. The emitted impl then registers
    // the SAME entry (collect dedup: identical rel, error on divergence).
    {
        bool pending_gs = false, pending_rs = false;
        // The WQL graph-source trait is a stdlib trait named here by the
        // compiler; resolve it in this file's scope like any other name.
        auto* gsi = resolve_trait("GraphSource");
        auto trit = gsi ? trait_rels_.find(gsi->def) : trait_rels_.end();
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto item = map_of(items.get(i));
            if (item.is_null()) continue;
            int32_t ic = code_of(item);
            if (ic == la::ANNOTATION) {
                if (item.has_key(la::NAME)
                        && str_of(item.get(la::NAME.code)) == "derive_graph_source")
                    pending_gs = true;
                if (item.has_key(la::NAME)
                        && str_of(item.get(la::NAME.code)) == "derive_rel_source")
                    pending_rs = true;
                continue;
            }
            if (ic == la::STRUCT && pending_rs && item.has_key(la::NAME))
                derive_rel_structs_.insert(std::string(str_of(item.get(la::NAME.code))));
            pending_rs = false;
            if (ic == la::STRUCT && pending_gs
                    && trit != trait_rels_.end() && item.has_key(la::NAME)) {
                std::string sname(str_of(item.get(la::NAME.code)));
                if (!sname.empty() && !source_impls_.count(sname)) {
                    for (const auto& ts : trit->second) {
                        SourceRelBind b;
                        b.trait_name = "GraphSource";
                        b.rel        = ts.rel;
                        b.mat_fn     = "__gs_edges_" + sname;
                        b.mat_module = std::string{};   // emitted into this package
                        b.cols       = ts.cols;
                        source_impls_[sname].push_back(std::move(b));
                    }
                }
            }
            pending_gs = false;
        }
    }

    // ── mapping pre-scan (ADR 0016 M2b-2) ──────────────────────────────
    // Register every `mapping` item's signature + canonical rule text BEFORE
    // lowering anything, so a deem! consumer may precede the mapping it
    // enriches from in the file — item order must not matter (think in Rust).
    // Invalid mappings register nothing here; lower_mapping_def reports them
    // moments later with the full diagnostics.
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto item = map_of(items.get(i));
        if (item.is_null()) continue;
        int32_t mc = code_of(item);
        // MAPPING_DEF_DONE = a consumed mapping from a BINARY module's AST —
        // its fns are compiled in the archive, but its RULES register here so
        // a consumer's deem!(w: M) can fuse them (ADR 0016 cross-module).
        // ADR 0020 wave-0: `container` declarations register in the same
        // pre-scan (CONTAINER_DEF_DONE = a consumed container from a BINARY
        // module's AST — re-registers so cross-module Canon reasoning sees
        // it). Invalid containers register nothing here; lower_container_def
        // reports them moments later with the full diagnostics.
        if (mc == la::CONTAINER_DEF || mc == la::CONTAINER_DEF_DONE) {
            ContainerInfo ci;
            std::string cerr;
            if (reconstruct_container_def(item, ci, cerr)) {
                ci.pending = (mc == la::CONTAINER_DEF);
                ci.def_node = item;
                std::string ckey =
                    (ci.package.empty() ? "" : ci.package + ".") + ci.name;
                containers_[ckey] = std::move(ci);
            }
            continue;
        }
        if (mc != la::MAPPING_DEF && mc != la::MAPPING_DEF_DONE) continue;
        MappingParts parts;
        if (!reconstruct_mapping_def(item, parts)) continue;
        MappingInfo mi;
        mi.src_param_name = parts.first_param_name;
        mi.src_param_type = parts.first_param_type;
        mi.body_text      = parts.body_text;
        mi.nrels          = parts.rel_names.size();
        mi.pub_mask       = parts.pub_mask;
        mi.enrichable     = true;   // scalars bind by name identity at the site
        for (size_t i = 1; i < parts.params.size(); ++i)
            mi.scalars.push_back(parts.params[i]);
        mi.type_param     = parts.type_param;
        mi.bound          = parts.bound;
        mi.vis            = parts.vis;
        mi.package        = cur_package_;
        mi.module_id      = cur_module_id_;
        mappings_[parts.name] = std::move(mi);
    }
}

void SemaChecker::lower_module_items(TinyMapView mod, lir::LProgram& prog) {
    if (!mod.has_key(la::ITEMS)) return;
    auto items = arr_of(mod.get(la::ITEMS.code));
    cur_prog_ = &prog;
    lower_module_prescan_(mod);

    // Annotations accumulate until the next non-annotation item, then are consumed.
    std::vector<TinyMapView> pending_annots;

    // Stage E direct-build: writes annotation-derived fields straight into the
    // open struct mirror (DeclBuilder) — in-place put, no Draft. ANNOTATIONS are
    // appended one at a time (each call opens/creates the array via push).
    auto apply_annots_to_struct = [&](DeclBuilder& sd) {
        std::vector<lir::LAnnotationInstance> annots;  // collect then push as a group
        for (auto& ann : pending_annots) {
            auto aname = std::string(str_of(ann.get(la::NAME.code)));
            if (aname == "type_code" && ann.has_key(la::VALUE)) {
                uint64_t code = read_annotation_u64(ann);
                sd.i64(lir_schema::struct_keys::TYPE_CODE, (int64_t)code);
                // Cache with fully-qualified key so type_code_of::<T>() works
                // across packages.  Bare name would collide if two packages
                // define the same struct name with different type_codes.
                auto sname = std::string(sd.view<lir_view::StructView>().name());
                auto fqn = cur_package_.empty() ? sname
                                                 : cur_package_ + "::" + sname;
                explicit_type_codes_[fqn] = code;
            } else if (aname == "annotation") {
                // Marker: this datatype is itself a user-annotation declaration.
                sd.flag(lir_schema::struct_keys::IS_ANNOTATION_TYPE, true);
            } else {
                // User annotation: NAME must resolve to a registered `#[annotation]` datatype.
                auto [pkg, info] = find_datatype_by_name(aname);
                if (info && info->is_annotation_type) {
                    if (auto inst = build_annotation_instance(ann, aname, pkg, *info))
                        annots.push_back(std::move(*inst));
                }
                // Unknown annotations silently ignored (future compiler-internal
                // keys, or forward-declared not-yet-seen).
            }
        }
        if (!annots.empty()) {
            auto aa = sd.array(lir_schema::struct_keys::ANNOTATIONS);
            for (auto& ai : annots) aa.push_annotation(ai);
        }
    };

    // Apply the STRUCTURAL boolean flags (#[zone_mut], #[zoned2], #[rel_ptr],
    // #[self_describing], #[borrow_carrying]) from the pending annotations onto an
    // StructDraft. For regular structs these flow collect → structs_ → lower_struct_def;
    // SPECIALISATIONS bypass structs_ (lower_spec_struct builds the StructDraft directly),
    // so without this they silently lose every struct-level attribute — e.g. a
    // `#[zone_mut] struct WMap<WString,V>` spec would clone with zone_mut=false, making
    // ref_repr_of treat `&mut` as thin and corrupting the zone-carrying receiver.
    auto apply_struct_flags = [&](DeclBuilder& sd) {
        auto f = parse_struct_attr_flags(pending_annots);
        // |= over a sparse flag = set-if-true (lower already set the base value;
        // a true here can only set, never clear — matches the old |= semantics).
        if (f.zone_mut)        sd.flag(lir_schema::struct_keys::ZONE_MUT, true);
        if (f.zoned)           sd.flag(lir_schema::struct_keys::ZONED2, true);
        if (f.rel_ptr)         sd.flag(lir_schema::struct_keys::REL_PTR, true);
        if (f.self_describing) sd.flag(lir_schema::struct_keys::SELF_DESCRIBING, true);
        if (f.borrow_carrying) sd.flag(lir_schema::struct_keys::BORROW_CARRYING, true);
        if (f.no_auto_drop)    sd.flag(lir_schema::struct_keys::NO_AUTO_DROP, true);   // #123
    };

    // Stage E direct-build: writes annotation-derived fields straight into the
    // open trait mirror (DeclBuilder) — in-place put, no Draft.
    auto apply_annots_to_trait = [&](DeclBuilder& td) {
        for (auto& ann : pending_annots) {
            auto aname = std::string(str_of(ann.get(la::NAME.code)));
            if (aname == "tag_dispatch" && ann.has_key(la::ARGS)) {
                // ARGS: { ITEMS: [ { NAME: "system_name" } ] }
                auto args_map = map_of(ann.get(la::ARGS.code));
                if (args_map.has_key(la::ITEMS)) {
                    auto arr = arr_of(args_map.get(la::ITEMS.code));
                    if (arr.size() > 0)
                        td.str(lir_schema::trait_keys::TAG_DISPATCH_SYSTEM,
                               str_of(map_of(arr.get(0)).get(la::NAME.code)));
                }
            }
            // #[type_code=N] on a trait makes it a genos: the code identifies
            // the logical datatype family, and each `impl Trait for Eidos`
            // propagates the code to its target struct during lowering.
            else if (aname == "type_code" && ann.has_key(la::VALUE)) {
                td.i64(lir_schema::trait_keys::TYPE_CODE,
                       (int64_t)read_annotation_u64(ann));
            }
        }
    };

    // §6.7: same flatten-EXTERN_BLOCK pass as sema_collect. lower_module_items
    // iterates the original module ITEMS to emit per-item LIR; an extern block
    // would otherwise be unhandled and its children skipped. Splice each
    // block's child EXTERN_FN entries into a flat worklist that lower_*
    // dispatch reads in order.
    std::vector<TinyMapView> flat_items;
    flat_items.reserve(items.size());
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto it = map_of(items.get(i));
        if (code_of(it) == la::EXTERN_BLOCK) {
            if (it.has_key(la::ITEMS)) {
                auto block_items = arr_of(it.get(la::ITEMS.code));
                for (uint64_t j = 0; j < block_items.size(); ++j)
                    flat_items.push_back(map_of(block_items.get(j)));
            }
            continue;
        }
        flat_items.push_back(it);
    }
    // Metaprog discovery: does THIS module still contain pending item-
    // position macro callsites? Then its plain fns may call items the
    // macros haven't synthesized yet — lower_fn stubs them so they never
    // enter the metaprog JIT slice (multi-module analog of the entry-ast
    // stub; see cur_ast_has_pending_item_mc_ in sema_impl.hpp).
    // EVERY item form the driver DONE-flips counts: the language-item
    // macros (deem/mapping/container) synthesize siblings exactly like
    // fn-macro / metacall items do.
    cur_ast_has_pending_item_mc_ = false;
    if (metaprog_mode_) {
        for (auto& it : flat_items) {
            int32_t cc = code_of(it);
            if (cc == la::FN_MACRO_CALL_ITEM || cc == la::METACALL_ITEM
                || cc == la::DEEM_DEF || cc == la::MAPPING_DEF
                || cc == la::CONTAINER_DEF) {
                cur_ast_has_pending_item_mc_ = true;
                break;
            }
        }
        // Pending-ness PROPAGATES along imports: the dispatch slice ERASES
        // metaprog-stub fns (run_metaprog_dispatch), so a fully-lowered fn
        // in THIS module calling a stubbed fn of a pending module would
        // leave a dangling func.call in the metaprog MLIR module ("does not
        // reference a valid function" — first hit: std.canon.container_item
        // calling std.canon.canon's canon_verdicts while canon's own deem
        // items are still pending in the std self-build). Modules lower in
        // dependency order, so membership against the accumulated pending
        // set is transitive.
        if (!cur_ast_has_pending_item_mc_ && !metaprog_pending_pkgs_.empty()
                && mod.has_key(la::USES)) {
            auto uses_av = mod.get(la::USES.code);
            if (!uses_av.is_null() && uses_av.is_pointer()) {
                auto uses = arr_of(uses_av);
                for (uint64_t ui = 0;
                     ui < uses.size() && !cur_ast_has_pending_item_mc_; ++ui) {
                    auto use_node = map_of(uses.get(ui));
                    if (use_node.is_null()) continue;
                    std::string dotted;
                    if (use_node.has_key(la::NAME))
                        dotted = std::string(str_of(use_node.get(la::NAME.code)));
                    if (use_node.has_key(la::mod::PATH_PARTS)) {
                        auto parts = arr_of(use_node.get(la::mod::PATH_PARTS.code));
                        for (uint64_t pi = 0; pi < parts.size(); ++pi) {
                            auto part = map_of(parts.get(pi));
                            if (part.is_null() || !part.has_key(la::NAME)) continue;
                            if (!dotted.empty()) dotted += '.';
                            dotted += std::string(str_of(part.get(la::NAME.code)));
                        }
                    }
                    if (dotted.empty()) continue;
                    for (const auto& p : metaprog_pending_pkgs_) {
                        if (dotted == p
                            || (dotted.size() > p.size()
                                && dotted.compare(0, p.size(), p) == 0
                                && dotted[p.size()] == '.')) {
                            cur_ast_has_pending_item_mc_ = true;
                            break;
                        }
                    }
                }
            }
        }
        for (const auto& ld : local_deems_)
            if (ld.ast_idx == cur_ast_idx_ && code_of(ld.node) == la::DEEM_DEF) cur_ast_has_pending_item_mc_ = true;
        if (cur_ast_has_pending_item_mc_ && !cur_package_.empty())
            metaprog_pending_pkgs_.insert(cur_package_);
    }
    // Block-local deems: items of this module under their collected symbols.
    for (const auto& ld : local_deems_)
        if (ld.ast_idx == cur_ast_idx_ && code_of(ld.node) == la::DEEM_DEF) lower_deem_def(ld.node, prog, ld.sym);
    // Block-local types, likewise, their types named as in their body.
    for (const auto& [key, lt] : local_type_items_) {
        if (lt.ast_idx != cur_ast_idx_) continue;
        auto saved_types = std::move(local_type_scopes_);
        local_type_scopes_ = lt.types;
        std::optional<ImportScope> saved_imports;
        if (lt.imports) { saved_imports = std::move(cur_imports_); cur_imports_ = *lt.imports; }
        {
            LocalTypeScope lts(*this);
            if (code_of(lt.node) == la::STRUCT) {
                auto sd = lower_struct_def(lt.node);
                sd.str(lir_schema::struct_keys::PKG, cur_package_);
                prog.structs.push_back(sd.view<lir_view::StructView>());
            } else if (code_of(lt.node) == la::ENUM) {
                prog.enums.push_back(lower_enum_def(lt.node));
            } else if (code_of(lt.node) == la::IMPL_BLOCK) {
                lower_impl_block(lt.node, prog);
                drain_nested_fns_(prog);
            } else if (code_of(lt.node) == la::STATIC_DEF) {
                lower_static_def_(lt.node, prog);
            } else if (code_of(lt.node) == la::TRAIT_DEF) {
                lower_named_trait_(lt.node, prog);
            } else {
                auto [aname, atype] = lower_type_alias_def(lt.node);
                auto mp = lir_mirror_emit_type_alias(prog, aname, atype, {}, cur_package_);
                prog.type_aliases.push_back(lir_view::TypeAliasView{lir_view::DeclRef(prog.type_pool.arena(), mp)});
            }
        }
        if (saved_imports) cur_imports_ = std::move(*saved_imports);
        local_type_scopes_ = std::move(saved_types);
    }
    // A doc emitted for a block-local type: its items were lowered just above.
    const bool homed = !home_of_(cur_ast_idx_).empty();
    for (uint64_t i = 0; !homed && i < flat_items.size(); ++i) {
        auto item = flat_items[i];
        int32_t c = code_of(item);
        if (c == la::ANNOTATION) {
            pending_annots.push_back(item);
            continue;
        }
        if (c == la::DOC_LINE_LIT) {
            // Mirror collect-phase doc accumulation: strip `/// ` prefix and
            // join with '\n'. Consumed by the next LXxx via take_pending_doc().
            append_doc_line(pending_doc_, str_of(item.get(la::VALUE.code)));
            continue;
        }
        if (c == la::DOC_BLOCK_LIT) {
            // Phase A.4: `/** ... */` outer block doc-comment.
            append_doc_block(pending_doc_,
                             str_of(item.get(la::VALUE.code)),
                             /*prefix_len=*/3);
            continue;
        }
        if (c == la::INNER_DOC_LIT) {
            // Phase A.3: `//!` lines accumulate into the module-level inner-
            // doc buffer; finalised after the items loop.
            std::string_view raw = str_of(item.get(la::VALUE.code));
            std::string_view stripped = raw.size() >= 3 ? raw.substr(3) : std::string_view{};
            if (!stripped.empty() && stripped.front() == ' ')
                stripped.remove_prefix(1);
            if (!module_inner_doc_.empty()) module_inner_doc_.push_back('\n');
            module_inner_doc_.append(stripped);
            continue;
        }
        if (c == la::INNER_DOC_BLOCK_LIT) {
            // Phase A.4: `/*! ... */` inner block doc-comment.
            append_doc_block(module_inner_doc_,
                             str_of(item.get(la::VALUE.code)),
                             /*prefix_len=*/3);
            continue;
        }
        // §6.8 / T0-6: same conditional-compilation gate as the collection
        // walk. Collection already dropped cfg-false items from funcs_/
        // structs_/…, but this loop still LOWERED them — the canonical
        // cfg(unix)/cfg(windows) same-name platform switch died with
        // "duplicate function body" at mlir-gen.
        if (cfg_attrs_drop_item(pending_annots)) {
            pending_annots.clear();
            take_pending_doc();
            continue;
        }
        if (c == la::IDL_EXPORT) {
            // ADR 0064 I3: `export I<A, ..>;` — an instantiation of an `#[interface]`
            // trait the description document carries (D5).
            node_line_ = get_line(item);
            pending_annots.clear();
            take_pending_doc();
            const std::string kw = item.has_key(la::REL_KW) ? std::string(str_of(item.get(la::REL_KW.code))) : "";
            if (kw != "export") {
                error(std::format("expected an item, found `{}`: the only item of the form `word Type;` is "
                                  "`export I<..>;` (ADR 0064 D5)", kw));
                continue;
            }
            auto tn = item.has_key(la::TYPE) ? map_of(item.get(la::TYPE.code)) : TinyMapView{};
            const int32_t tc = tn ? code_of(tn) : -1;
            const std::string iname = tn && tn.has_key(la::NAME) && (tc == la::GENERIC_INST || tc == la::TYPE_REF)
                                          ? std::string(str_of(tn.get(la::NAME.code))) : std::string();
            const SemaTraitInfo* ti = iname.empty() ? nullptr : resolve_trait(iname);
            if (!ti || !ti->is_interface) {
                error(std::format("`export {}`: an export names an `#[interface]` trait with its arguments, "
                                  "`export Container<UsersCfg>;`", iname.empty() ? std::string("..") : iname));
                continue;
            }
            IdlExportReq ex;
            ex.iface = ti->package + "::" + ti->name;
            ex.line = node_line_; ex.file = file_;
            if (tc == la::GENERIC_INST && tn.has_key(la::ITEMS)) {
                auto its = arr_of(tn.get(la::ITEMS.code));
                for (uint64_t k = 0; k < its.size(); ++k) ex.args.push_back(resolve_type(map_of(its.get(k))));
            }
            if (ex.args.size() != ti->type_params.size()) {
                error(std::format("`export {}`: the interface takes {} type argument(s), the export gives {}",
                                  iname, ti->type_params.size(), ex.args.size()));
                continue;
            }
            bool concrete = true;
            for (auto a : ex.args)
                if (!a || TypeRef(a).kind() == LogosType::Kind::Error) concrete = false;
                else if (type_contains_typevar(a)) {
                    error(std::format("`export {}`: `{}` names a type parameter; an export is one instantiation",
                                      iname, type_display(a)));
                    concrete = false;
                }
            if (concrete) idl_exports_.push_back(std::move(ex));
            continue;
        }
        if (c == la::INSTANTIATE_DECL) {
            // `instantiate Foo<T>;` / `pub instantiate Foo<T>;` — pre-instantiation
            // root pin (C++ `template class Foo<int>;` analog). Pushes an
            // LInstAnnotation that mono picks up via the existing path: it demands
            // struct instantiation, which in the current eager scheme clones every
            // method. When lazy method codegen lands (L1), the annotation will also
            // pin all methods as roots so the worklist transitively pulls everything
            // they call. `pub` is stored for L3 lib-site re-export semantics; until
            // separate codegen exists it's a marker.
            if (!item.has_key(la::TYPE.code)) {
                error("instantiate declaration missing type expression");
                pending_annots.clear();
                continue;
            }
            auto type_node = map_of(item.get(la::TYPE.code));
            TypeRef resolved = resolve_type(type_node);
            if (resolved && TypeRef(resolved).kind() != LogosType::Kind::Error) {
                if (TypeRef(resolved).kind() != LogosType::Kind::Struct &&
                    TypeRef(resolved).kind() != LogosType::Kind::ZonedStruct &&
                    TypeRef(resolved).kind() != LogosType::Kind::Enum) {
                    error("instantiate target must be a struct, datatype, or enum");
                } else if (TypeRef(resolved).type_args().empty()) {
                    // B-mt-02: `instantiate Foo;` on a non-generic type adds
                    // no information.  Reject with a clear diagnostic.
                    auto nm = (TypeRef(resolved).kind() == LogosType::Kind::Enum)
                                ? std::string(TypeRef(resolved).enum_name())
                                : std::string(TypeRef(resolved).struct_name());
                    error(std::format("'instantiate {0};': '{0}' is not generic — "
                                      "'instantiate' only applies to generic templates",
                                      nm));
                } else {
                    namespace iak = lir_schema::inst_annot_keys;
                    DeclBuilder ia(prog, lir_schema::decl::Code::InstAnnot, /*cap=*/8);
                    ia.str(iak::CANONICAL_NAME,
                           std::string(cur_package_) + "::" + type_str(resolved));
                    if ((TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                         TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct) &&
                        !TypeRef(resolved).type_args().empty()) {
                        ia.str(iak::MANGLED_NAME, concrete_struct_name(resolved));
                    } else if (TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                               TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct) {
                        ia.str(iak::MANGLED_NAME, TypeRef(resolved).struct_name());
                    } else {
                        ia.str(iak::MANGLED_NAME, TypeRef(resolved).enum_name());
                    }
                    ia.type(iak::STRUCT_TYPE, resolved);
                    ia.flag(iak::IS_ROOT_PIN, true);
                    ia.flag(iak::IS_PUB_REEXPORT,
                            item.has_key(la::IS_PUB) &&
                            item.get(la::IS_PUB.code).is_value() &&
                            item.get(la::IS_PUB.code).as_value<uint8_t>() != 0);
                    prog.inst_annotations.push_back(ia.view<lir_view::InstAnnotView>());
                }
            }
            pending_annots.clear();
            continue;
        }
        if (c == la::METACALL_ITEM) {
            // MC1.1: synthesise a void thunk that calls the metafn and
            // forwards the resulting QuoteItemBlob to logos_emit_item_blob_subst.
            // Driver invokes the thunk and marks this node consumed.
            lower_metacall_item(item, prog);
            pending_annots.clear();
            continue;
        }
        if (c == la::FN_MACRO_CALL_ITEM) {
            // Slice 6 of fn-macros: `name!{...}` at item position.
            // Parallel to METACALL_ITEM but routes through the fn-macro
            // pipeline (callee returns ItemList / QuoteItemBlob).
            lower_fn_macro_call_item(item, prog);
            pending_annots.clear();
            continue;
        }
        if (c == la::DEEM_DEF) {
            // `#[deem_source(w = "fn")]` — read from the annotations that
            // precede this item, consumed by lower_deem_def below.
            deem_source_override_.clear();
            deem_fusion_segs_.clear();   // provenance is per item (ADR 0024 S0)
            for (auto ann : pending_annots) {
                if (!ann.has_key(la::NAME.code)) continue;
                if (str_of(ann.get(la::NAME.code)) != "deem_source") continue;
                if (!ann.has_key(la::ARGS.code)) continue;
                auto am = map_of(ann.get(la::ARGS.code));
                if (!am.has_key(la::ITEMS.code)) continue;
                auto items_arr = arr_of(am.get(la::ITEMS.code));
                for (uint64_t kk = 0; kk < items_arr.size(); ++kk) {
                    auto a = map_of(items_arr.get(kk));
                    if (code_of(a) != la::ANNOT_KV) continue;
                    if (!a.has_key(la::NAME.code) || !a.has_key(la::VALUE.code)) continue;
                    auto v = map_of(a.get(la::VALUE.code));
                    if (code_of(v) != la::LIT_STR) continue;
                    std::string raw(str_of(v.get(la::VALUE.code)));
                    if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
                        raw = raw.substr(1, raw.size() - 2);
                    deem_source_override_[std::string(str_of(a.get(la::NAME.code)))] = raw;
                }
            }
            // ADR 0016: `pub? deem q(params) { <query> }` — the item form of
            // `resource q = deem!(params){…}`; same handler, same seam.
            lower_deem_def(item, prog);
            pending_annots.clear();
            continue;
        }
        if (c == la::MAPPING_DEF_DONE) {
            // Consumed in a prior compile (binary module) — already registered
            // by the pre-scan; nothing to lower or emit.
            pending_annots.clear();
            continue;
        }
        if (c == la::MAPPING_DEF) {
            // ADR 0016: `mapping M(…) { rel … }` — validate the item +
            // rel signatures, then route the canonicalised text through
            // the token-macro item seam (the node is DONE-flipped by the
            // driver exactly like FN_MACRO_CALL_ITEM).
            lower_mapping_def(item, prog);
            pending_annots.clear();
            continue;
        }
        if (c == la::CONTAINER_DEF_DONE) {
            // Consumed in a prior compile (binary module) — already registered
            // by the pre-scan; nothing to lower or emit.
            pending_annots.clear();
            continue;
        }
        if (c == la::CONTAINER_DEF) {
            // ADR 0020 wave-0: `container C<T…> for Ty { … }` — validate the
            // item, register it, and route the serialized spec through the
            // token-macro item seam (the node is DONE-flipped by the driver
            // exactly like MAPPING_DEF).
            lower_container_def(item, prog);
            pending_annots.clear();
            continue;
        }
        if (c == la::FN_MACRO_CALL_ITEM_DONE) {
            pending_annots.clear();
            continue;
        }
        if (c == la::METACALL_ITEM_DONE) {
            // Driver-set marker: this node has already been processed in
            // a prior round (its thunk has run, items have been spliced).
            // Silently skip.
            pending_annots.clear();
            continue;
        }
        // §6.1: route UNION_DEF through STRUCT-shaped lowering for
        // slice 1. The downstream type-checking sees the union as a
        // struct (same field shape); layout / unsafe-gating is the
        // follow-up soundness slice (see §6.1 catalog body).
        if (c == la::UNION_DEF) {
            // Synth the path by re-using STRUCT lower with the
            // union's NAME / FIELDS / TYPE_PARAMS slots — the
            // FIELD_DEF nodes have the same shape so lower_struct
            // accepts them verbatim.
            // For now just fall through: lower_module_items checks
            // STRUCT below; we need a STRUCT-equivalent code so the
            // existing handler fires. Treat UNION_DEF as STRUCT.
            c = la::STRUCT.code;
        }
        if (c == la::SCHEMA_DEF || c == la::SCHEMA_ENUM_DEF) {
            // ADR 0011: a `schema S {…}` / `schema enum E {…}` lowers as a Struct
            // whose only field is the synthetic `m: *const WMap<Wu6,WAny>` (already
            // in structs_ via collect_schema[_enum]). lower_struct_def sources fields
            // from sinfo->fields, not the AST, so declared fields/variants are NOT
            // emitted as struct fields.
            c = la::STRUCT.code;
        }
        if      (c == la::STRUCT) {
            // Explicit struct instantiation: `#[type_code=N] struct Pair<i32>;`
            // Has TYPE key, no NAME key — delegate to same logic as DATATYPE inst.
            if (!item.has_key(la::NAME.code)) {
                if (!item.has_key(la::TYPE.code)) {
                    error("struct instantiation declaration missing type expression");
                } else {
                    auto type_node = map_of(item.get(la::TYPE.code));
                    // B-it-08: `pub struct Foo<T>;` (forward-decl-style with bare
                    // type-vars at item scope) hits resolve_type with T unbound,
                    // which produces a misleading "unknown type 'T'" diagnostic.
                    // Detect the shape and surface a specific message.
                    if (code_of(type_node) == la::GENERIC_INST && type_node.has_key(la::ITEMS)) {
                        auto args = arr_of(type_node.get(la::ITEMS.code));
                        bool has_unbound_var = false;
                        for (uint64_t ai = 0; ai < args.size(); ++ai) {
                            auto a = map_of(args.get(ai));
                            if (code_of(a) == la::TYPE_REF && a.has_key(la::NAME)) {
                                std::string an(str_of(a.get(la::NAME.code)));
                                if (!try_resolve_as_known_type(an) &&
                                    current_type_params_.count(an) == 0) {
                                    has_unbound_var = true;
                                    break;
                                }
                            }
                        }
                        if (has_unbound_var) {
                            std::string nm(str_of(type_node.get(la::NAME.code)));
                            error(std::format(
                                "'struct {0}<...>;': explicit instantiation requires "
                                "concrete type arguments. For a generic struct "
                                "definition write the body directly: "
                                "`pub struct {0}<...> {{ ... }}` (B-it-08).",
                                nm));
                            pending_annots.clear();
                            continue;
                        }
                    }
                    TypeRef resolved = resolve_type(type_node);
                    // B-it-07: `struct Empty;` (no body, not a real instantiation)
                    // resolves to error_t and silently drops.  When the type
                    // expression is a bare ident with no type-args, surface
                    // a clear diagnostic.
                    if ((!resolved || TypeRef(resolved).kind() == LogosType::Kind::Error) &&
                        type_node.has_key(la::NAME) &&
                        !type_node.has_key(la::ITEMS)) {
                        std::string nm(str_of(type_node.get(la::NAME.code)));
                        error(std::format(
                            "'struct {0};': '{0}' is not defined — "
                            "did you mean 'struct {0} {{ ... }}' to declare a body?",
                            nm));
                        pending_annots.clear();
                        continue;
                    }
                    if (resolved && TypeRef(resolved).kind() != LogosType::Kind::Error) {
                        namespace iak = lir_schema::inst_annot_keys;
                        std::string ia_canonical =
                            std::string(cur_package_) + "::" + type_str(resolved);
                        std::string ia_mangled;
                        if ((TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                             TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct) &&
                            !TypeRef(resolved).type_args().empty()) {
                            ia_mangled = concrete_struct_name(resolved);
                        } else if (TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                                   TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct) {
                            ia_mangled = TypeRef(resolved).struct_name();
                        }
                        uint64_t ia_type_code = 0;
                        for (auto& ann : pending_annots) {
                            auto aname = std::string(str_of(ann.get(la::NAME.code)));
                            if (aname == "type_code" && ann.has_key(la::VALUE)) {
                                ia_type_code = read_annotation_u64(ann);
                            }
                        }
                        if (ia_type_code != 0)
                            explicit_type_codes_[ia_canonical] = ia_type_code;
                        DeclBuilder ia(prog, lir_schema::decl::Code::InstAnnot, /*cap=*/8);
                        ia.str(iak::CANONICAL_NAME, ia_canonical);
                        ia.str(iak::MANGLED_NAME, ia_mangled);
                        ia.i64(iak::TYPE_CODE, (int64_t)ia_type_code);
                        ia.type(iak::STRUCT_TYPE, resolved);
                        prog.inst_annotations.push_back(ia.view<lir_view::InstAnnotView>());
                    }
                }
                pending_annots.clear();
                continue;
            }
            // Check if #[zoned] annotation is present → treat as zoned struct.
            const bool has_zoned =
                parse_struct_attr_flags(pending_annots).promotes_to_datatype();
            std::string struct_doc = take_pending_doc();
            namespace stk = lir_schema::struct_keys;
            if (is_specialization_struct(item)) {
                auto sd = lower_spec_struct(item);
                // Structural flags (zone_mut/zoned2/rel_ptr/…) apply to EVERY spec,
                // not just #[zoned] ones — they bypass the collect→structs_ path that
                // carries them for regular structs.
                apply_struct_flags(sd);
                if (has_zoned) {
                    sd.flag(stk::IS_ZONED, true);
                    apply_annots_to_struct(sd);
                }
                sd.str(stk::DOC, struct_doc);
                prog.struct_specializations.push_back(sd.view<lir_view::StructView>());
            } else if (has_zoned) {
                auto sd = lower_struct_def(item);
                sd.flag(stk::IS_ZONED, true);
                sd.str(stk::PKG, cur_package_);
                auto sname2 = std::string(sd.view<lir_view::StructView>().name());
                { auto [pkg, dsi] = find_datatype_by_name(sname2); if (dsi) sd.bool_always(stk::IS_DATA_PLAIN, dsi->is_data_plain); }
                apply_annots_to_struct(sd);
                if (sd.view<lir_view::StructView>().type_params_empty()) {
                    std::string canon = std::string(cur_package_) + "::" + sname2;
                    auto th = type_hash_23(canon);
                    sd.str_always(stk::TYPE_HASH,
                                  std::string_view((const char*)th.data(), th.size()));
                    if (sd.view<lir_view::StructView>().type_code() == 0) {
                        uint64_t raw = type_hash_56bit(th);
                        sd.i64(stk::TYPE_CODE, (int64_t)((raw < 128) ? (raw + 128) : raw));
                    }
                }
                sd.str(stk::DOC, struct_doc);
                prog.structs.push_back(sd.view<lir_view::StructView>());
            } else {
                auto sd = lower_struct_def(item);
                sd.str(stk::PKG, cur_package_);
                sd.str(stk::DOC, struct_doc);
                prog.structs.push_back(sd.view<lir_view::StructView>());
            }
        }
        else if (c == la::DATATYPE) {
            if (!item.has_key(la::NAME.code)) {
                // Explicit instantiation declaration: #[type_code=N] datatype SomeType<T>;
                // Has TYPE key, no NAME key, no FIELDS key.
                if (!item.has_key(la::TYPE.code)) {
                    error("explicit instantiation declaration missing type expression");
                } else {
                    auto type_node = map_of(item.get(la::TYPE.code));
                    TypeRef resolved = resolve_type(type_node);
                    if (resolved && TypeRef(resolved).kind() != LogosType::Kind::Error) {
                        namespace iak = lir_schema::inst_annot_keys;
                        // Include package prefix for a globally unique canonical name.
                        std::string ia_canonical =
                            std::string(cur_package_) + "::" + type_str(resolved);
                        // Mangled name for matching against monomorphized struct defs.
                        std::string ia_mangled;
                        if ((TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                             TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct) &&
                            !TypeRef(resolved).type_args().empty()) {
                            ia_mangled = concrete_struct_name(resolved);
                        } else if (TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                                   TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct) {
                            ia_mangled = TypeRef(resolved).struct_name();
                        }
                        uint64_t ia_type_code = 0;
                        for (auto& ann : pending_annots) {
                            auto aname = std::string(str_of(ann.get(la::NAME.code)));
                            if (aname == "type_code" && ann.has_key(la::VALUE)) {
                                ia_type_code = read_annotation_u64(ann);
                            }
                        }
                        // Register into explicit_type_codes_ so sema-time queries
                        // (`type_code_of::<Foo<i32>>()`) resolve to the annotated code.
                        if (ia_type_code != 0)
                            explicit_type_codes_[ia_canonical] = ia_type_code;
                        // Store resolved type so mono can demand struct instantiation
                        // even when no Logos code references this type directly.
                        DeclBuilder ia(prog, lir_schema::decl::Code::InstAnnot, /*cap=*/8);
                        ia.str(iak::CANONICAL_NAME, ia_canonical);
                        ia.str(iak::MANGLED_NAME, ia_mangled);
                        ia.i64(iak::TYPE_CODE, (int64_t)ia_type_code);
                        ia.type(iak::STRUCT_TYPE, resolved);
                        prog.inst_annotations.push_back(ia.view<lir_view::InstAnnotView>());
                    }
                }
            } else if (is_specialization_struct(item)) {
                namespace stk = lir_schema::struct_keys;
                // Datatype specialization (e.g. `pub eidos Map<Bitmap, V> { ... }`).
                auto sd = lower_spec_struct(item);
                sd.flag(stk::IS_ZONED, true);
                auto sname2 = std::string(sd.view<lir_view::StructView>().name());
                auto spec_patterns = sd.view<lir_view::StructView>().spec_patterns(prog.type_pool.impl());
                // Apply #[type_code=N] annotations on full (all-concrete) specs.
                // Without this, `impl Trait for Map<i32, AnyVal>` has no way to
                // find the annotated code during dispatch-entry emission.
                bool all_concrete = !spec_patterns.empty();
                for (auto p : spec_patterns)
                    if (!p || TypeRef(p).kind() == LogosType::Kind::TypeVar) { all_concrete = false; break; }
                if (all_concrete) {
                    for (auto& ann : pending_annots) {
                        auto aname = std::string(str_of(ann.get(la::NAME.code)));
                        if (aname == "type_code" && ann.has_key(la::VALUE)) {
                            uint64_t code = read_annotation_u64(ann);
                            sd.i64(stk::TYPE_CODE, (int64_t)code);
                            // Register mangled fqn so dispatch-entry lookup
                            // (target = "Map$G2$i32$AnyVal") succeeds.
                            auto inst_type = make_generic_struct(sname2, spec_patterns);
                            std::string mangled = concrete_struct_name(inst_type);
                            std::string canon = type_str(inst_type);  // "Name<Args>"
                            auto fqn_mangled = cur_package_.empty()
                                ? mangled : cur_package_ + "::" + mangled;
                            auto fqn_canon = cur_package_.empty()
                                ? canon : cur_package_ + "::" + canon;
                            explicit_type_codes_[fqn_mangled] = code;
                            explicit_type_codes_[fqn_canon]   = code;
                            // Also register under the template's package (see
                            // matching note in the genos-spec annotation path).
                            std::string tmpl_pkg;
                            { auto [pkg, dsi] = find_datatype_by_name(sname2); if (dsi) tmpl_pkg = dsi->package; }
                            if (tmpl_pkg.empty()) { auto [pkg, ssi] = find_struct_by_name(sname2); if (ssi) tmpl_pkg = ssi->package; }
                            if (!tmpl_pkg.empty() && tmpl_pkg != cur_package_) {
                                explicit_type_codes_[tmpl_pkg + "::" + mangled] = code;
                                explicit_type_codes_[tmpl_pkg + "::" + canon]   = code;
                            }
                        }
                    }
                }
                sd.str(stk::DOC, take_pending_doc());
                prog.struct_specializations.push_back(sd.view<lir_view::StructView>());
            } else {
                namespace stk = lir_schema::struct_keys;
                // Normal datatype definition.
                auto sd = lower_struct_def(item);
                sd.flag(stk::IS_ZONED, true);
                sd.str(stk::PKG, cur_package_);
                sd.str(stk::DOC, take_pending_doc());
                auto sname2 = std::string(sd.view<lir_view::StructView>().name());
                // Propagate is_data_plain only for datatypes (not regular structs).
                { auto [pkg, dsi] = find_datatype_by_name(sname2); if (dsi) sd.bool_always(stk::IS_DATA_PLAIN, dsi->is_data_plain); }
                apply_annots_to_struct(sd);
                // Compute type_hash for concrete (non-generic) datatypes only.
                // Generic templates get their hash at instantiation time in mono_pass.
                if (sd.view<lir_view::StructView>().type_params_empty()) {
                    std::string canon = std::string(cur_package_) + "::" + sname2;
                    auto th = type_hash_23(canon);
                    sd.str_always(stk::TYPE_HASH,
                                  std::string_view((const char*)th.data(), th.size()));
                    // Auto-assign type_code from hash; ensure it's outside the reserved
                    // inline-AnyVal range 1-127 (those are for zone-stored types >= 128).
                    if (sd.view<lir_view::StructView>().type_code() == 0) {
                        uint64_t raw = type_hash_56bit(th);
                        sd.i64(stk::TYPE_CODE, (int64_t)((raw < 128) ? (raw + 128) : raw));
                    }
                }
                prog.structs.push_back(sd.view<lir_view::StructView>());
            }
        }
        else if (c == la::ENUM) {
            // Stage E direct-build: lower_enum_def builds the whole enum mirror
            // (incl. DOC via take_pending_doc) STRAIGHT into prog's WritCtr and
            // returns the EnumView — no Draft, no separate emit.
            prog.enums.push_back(lower_enum_def(item));
        }
        else if (c == la::FN || c == la::EXTERN_FN) {
            // lower_fn / lower_spec_fn read pending_doc_ at entry — no
            // post-hoc assignment needed.
            //
            // Translate `#[test]` / `#[should_panic]` / `#[ignore]` from
            // the pending_annots buffer to the SemaChecker pending_*
            // flags lower_fn consumes (sema_decl.cpp:88). Mirrors
            // sema_collect.cpp:1206-1217 — without this, lower_fn reads
            // residual flag state left over from the collect phase,
            // which mistakenly tags the first lower'd fn with
            // is_test=true if the last fn collect saw was #[test].
            pending_is_test_      = false;
            pending_should_panic_ = false;
            pending_ignore_       = false;
            pending_should_panic_expected_.clear();
            for (auto& ann : pending_annots) {
                auto nm = str_of(ann.get(la::NAME.code));
                if (nm == "test")    pending_is_test_      = true;
                if (nm == "ignore")  pending_ignore_       = true;
                if (nm == "should_panic") {
                    pending_should_panic_ = true;
                    if (ann.has_key(la::ARGS.code)) {
                        auto args_map = map_of(ann.get(la::ARGS.code));
                        if (args_map.has_key(la::ITEMS.code)) {
                            auto items_arr = arr_of(args_map.get(la::ITEMS.code));
                            for (uint64_t kk = 0; kk < items_arr.size(); ++kk) {
                                auto a = map_of(items_arr.get(kk));
                                if (code_of(a) != la::ANNOT_KV) continue;
                                if (!a.has_key(la::NAME.code) ||
                                    !a.has_key(la::VALUE.code)) continue;
                                auto kname = str_of(a.get(la::NAME.code));
                                if (kname != "expected") continue;
                                auto v = map_of(a.get(la::VALUE.code));
                                if (code_of(v) != la::LIT_STR) continue;
                                auto raw = str_of(v.get(la::VALUE.code));
                                if (raw.size() >= 2 && raw.front() == '"'
                                    && raw.back() == '"') {
                                    pending_should_panic_expected_.assign(
                                        raw.substr(1, raw.size() - 2));
                                }
                                break;
                            }
                        }
                    }
                }
            }
            if (is_specialization_fn(item)) {
                auto fp = lower_spec_fn(item);
                prog.specializations.push_back(fp.view<lir_view::FunctionView>());
            } else {
                auto fp = lower_fn(item);
                prog.functions.push_back(fp.view<lir_view::FunctionView>());
            }
            drain_nested_fns_(prog);
        }
        else if (c == la::CONST_DEF) {
            // Stage E direct-build: lower_const_def built NAME+TYPE into the
            // mirror; add VALUE + DOC here and store the ConstView (no Draft).
            namespace dk = lir_schema::decl_keys;
            auto [cb, value] = lower_const_def(item);
            cb.expr(dk::VALUE, value);
            cb.str(dk::DOC, take_pending_doc());
            prog.consts.push_back(cb.view<lir_view::ConstView>());
        }
        else if (c == la::STATIC_DEF) lower_static_def_(item, prog);
        else if (c == la::TYPE_ALIAS) {
            // Stage E: emit the alias's Writ mirror and store a TypeAliasView
            // (struct LTypeAlias is gone — the mirror is the sole representation).
            auto [aname, atype] = lower_type_alias_def(item);
            auto adoc = take_pending_doc();
            auto mp = lir_mirror_emit_type_alias(prog, aname, atype, adoc, cur_package_);
            prog.type_aliases.push_back(
                lir_view::TypeAliasView{lir_view::DeclRef(prog.type_pool.arena(), mp)});
        }
        else if (c == la::TRAIT_DEF) {
            // Explicit genos specialization decl: `#[type_code=N] pub genos Array<i32>;`.
            // No NAME on the decl (name lives inside TYPE node); type_ref is
            // `Bag<Args>` where Bag is a trait name, not a struct.  Don't call
            // resolve_type — traits aren't types.  Extract trait_name + args
            // manually and canonicalize.
            if (!item.has_key(la::NAME.code) && item.has_key(la::TYPE.code)) {
                auto type_node = map_of(item.get(la::TYPE.code));
                if (code_of(type_node) != la::GENERIC_INST) {
                    error("genos specialization decl must have type arguments");
                } else {
                    auto tname = std::string(str_of(type_node.get(la::NAME.code)));
                    std::string canon = std::string(cur_package_) + "::" + tname + "<";
                    bool arg_ok = true;
                    if (type_node.has_key(la::ITEMS.code)) {
                        auto items2 = arr_of(type_node.get(la::ITEMS.code));
                        for (uint64_t i = 0; i < items2.size(); ++i) {
                            auto at = resolve_type(map_of(items2.get(i)));
                            if (!at || TypeRef(at).kind() == LogosType::Kind::Error) { arg_ok = false; break; }
                            if (i) canon += ", ";
                            canon += type_str(at);
                        }
                    }
                    canon += ">";
                    if (!arg_ok) {
                        error(std::format("genos '{}': cannot resolve type arguments", tname));
                    } else {
                        namespace iak = lir_schema::inst_annot_keys;
                        std::string ia_canonical = canon;
                        std::string ia_mangled;
                        uint64_t ia_type_code = 0;
                        // Also compute the mangled eidos name ("Map$G2$Bitmap$AnyVal")
                        // for an eidos with the same name as the genos — this is the
                        // typical case where `genos Foo<X>` specialization's type_code
                        // should land on the like-named `eidos Foo<X>` struct.
                        auto items2 = arr_of(type_node.get(la::ITEMS.code));
                        std::vector<TypeRef> resolved_args;
                        for (uint64_t i = 0; i < items2.size(); ++i)
                            resolved_args.push_back(resolve_type_arg_(map_of(items2.get(i))));
                        // Find the template's kind (datatype or struct) using package-aware lookup.
                        TypeRef like_eidos = nullptr;
                        {
                            auto [dpkg, dsi] = find_datatype_by_name(tname);
                            if (dsi) like_eidos = make_generic_datatype(tname, resolved_args, {}, dpkg);
                        }
                        if (!like_eidos) {
                            auto [spkg, ssi] = find_struct_by_name(tname);
                            if (ssi) like_eidos = make_generic_struct(tname, resolved_args, {}, spkg);
                        }
                        // Legacy bare-name fallback for same-package structs
                        if (!like_eidos) {
                            if (datatypes_.count(type_id(cur_package_, tname)))
                                like_eidos = make_generic_datatype(tname, resolved_args);
                            else if (structs_.count(type_id(cur_package_, tname)))
                                like_eidos = make_generic_struct(tname, resolved_args);
                        }
                        if (like_eidos)
                            ia_mangled = concrete_struct_name(like_eidos);
                        for (auto& ann : pending_annots) {
                            auto aname = std::string(str_of(ann.get(la::NAME.code)));
                            if (aname == "type_code" && ann.has_key(la::VALUE)) {
                                ia_type_code = read_annotation_u64(ann);
                            }
                        }
                        if (ia_type_code != 0) {
                            explicit_type_codes_[ia_canonical] = ia_type_code;
                            // Register mangled fqn key too so the dispatch-entry
                            // emission (sema_decl.cpp) can find the type_code via
                            // mangled-target lookup.
                            if (!ia_mangled.empty())
                                explicit_type_codes_[std::string(cur_package_) + "::" + ia_mangled] = ia_type_code;
                            // Also register under the *template's* package, for both
                            // the canonical-name and mangled keys.  Every lookup site
                            // (dispatch-entry emission in sema_decl.cpp, type_code_of
                            // in sema_expr.cpp, etc.) resolves the package via
                            // `datatypes_[base].package` — the template's package.
                            // When a genos specialisation is declared in a *different*
                            // package from its template (e.g. `genos Map<Varchar,
                            // AnyVal>` lives in writ.objectmap while `datatype
                            // Map<K,V>` lives in writ.map), lookups keyed by the
                            // template's package would otherwise miss this annotation
                            // and fall back to the auto-hashed type_code, silently
                            // producing a different code at the use site than the
                            // one registered in the dispatch table.  Mirror both keys
                            // under the template's package to keep the two sides in
                            // agreement.
                            std::string tmpl_pkg;
                            { auto [pkg, dsi] = find_datatype_by_name(tname); if (dsi) tmpl_pkg = dsi->package; }
                            if (tmpl_pkg.empty()) { auto [pkg, ssi] = find_struct_by_name(tname); if (ssi) tmpl_pkg = ssi->package; }
                            if (!tmpl_pkg.empty() && tmpl_pkg != cur_package_) {
                                // Canonical form: "pkg::Name<Args>".  ia_canonical
                                // was built from cur_package_ at the top of this block
                                // (`canon = cur_package_ + "::" + tname + "<…>"`) so we
                                // reconstruct the template-package form by substring.
                                auto colon2 = ia_canonical.find("::");
                                if (colon2 != std::string::npos) {
                                    explicit_type_codes_[tmpl_pkg + ia_canonical.substr(colon2)] = ia_type_code;
                                }
                                if (!ia_mangled.empty())
                                    explicit_type_codes_[tmpl_pkg + "::" + ia_mangled] = ia_type_code;
                            }
                        }
                        DeclBuilder ia(prog, lir_schema::decl::Code::InstAnnot, /*cap=*/8);
                        ia.str(iak::CANONICAL_NAME, ia_canonical);
                        ia.str(iak::MANGLED_NAME, ia_mangled);
                        ia.i64(iak::TYPE_CODE, (int64_t)ia_type_code);
                        prog.inst_annotations.push_back(ia.view<lir_view::InstAnnotView>());
                    }
                }
            } else {
                lower_named_trait_(item, prog, apply_annots_to_trait);
            }
        }
        else if (c == la::IMPL_BLOCK) { lower_impl_block(item, prog); drain_nested_fns_(prog); }
        // Defensive: clear any unused doc from items that didn't consume it.
        pending_doc_.clear();
        pending_annots.clear();
    }
    // Phase A.3: commit per-module `//!` accumulator into LProgram and reset.
    if (!module_inner_doc_.empty()) {
        namespace mdk = lir_schema::module_doc_keys;
        DeclBuilder b(prog, lir_schema::decl::Code::ModuleInnerDoc, /*cap=*/4);
        b.str(mdk::MODULE, file_);
        b.str(mdk::DOC, module_inner_doc_);
        prog.module_inner_docs.push_back(b.view<lir_view::ModuleInnerDocView>());
        module_inner_doc_.clear();
    }
}

// ── B64: per-struct/enum variance via fixed-point ─────────────────────────────

namespace {

// Compute the variance with which `target` (a type-param or lifetime-param
// name, e.g. "T" or "'a") appears in `t`, given the in-progress variance
// table for other user defs and an `ambient` variance context (the variance
// at which `t`'s containing position is held).
Variance variance_in_type(TypeRef t,
                          const std::string& target,
                          bool target_is_lifetime,
                          const DefVarianceTable& table,
                          Variance ambient = Variance::Co)
{
    if (!t) return Variance::BiVar;
    using K = LogosType::Kind;
    switch (t.kind()) {
        case K::TypeVar:
            if (!target_is_lifetime && std::string(t.type_var_name()) == target)
                return ambient;
            return Variance::BiVar;
        case K::AssocType: {
            // `X::IntoIter` names a type `X` alone does not order: invariant in
            // its base and in a GAT's arguments (rustc's projection rule).
            Variance v = variance_in_type(t.assoc_base(), target, target_is_lifetime, table,
                                          variance_compose(ambient, Variance::Inv));
            for (auto a : t.gat_args())
                v = variance_meet(v, variance_in_type(a, target, target_is_lifetime, table,
                                                       variance_compose(ambient, Variance::Inv)));
            // A lifetime GAT's region argument (`P::Searcher<'a>`): invariant too.
            if (target_is_lifetime)
                for (auto& lt : t.lifetime_args())
                    if (std::string(lt) == target) v = variance_meet(v, variance_compose(ambient, Variance::Inv));
            return v;
        }
        case K::Ref: {
            Variance v = Variance::BiVar;
            if (target_is_lifetime && std::string(t.lifetime()) == target)
                v = variance_meet(v, ambient);  // Ref is Co in lt
            v = variance_meet(v, variance_in_type(t.pointee(), target,
                                                  target_is_lifetime, table, ambient));
            return v;
        }
        case K::MutRef: {
            Variance v = Variance::BiVar;
            if (target_is_lifetime && std::string(t.lifetime()) == target)
                v = variance_meet(v, ambient);  // MutRef is Co in lt
            // Inv in pointee.
            v = variance_meet(v, variance_in_type(t.pointee(), target,
                                                  target_is_lifetime, table,
                                                  variance_compose(ambient, Variance::Inv)));
            return v;
        }
        case K::Ptr:
            // B84: *const T is Co in pointee (matches Rust); *mut T is Inv.
            return variance_in_type(t.pointee(), target, target_is_lifetime, table,
                                    variance_compose(ambient,
                                        t.mut_ptr() ? Variance::Inv : Variance::Co));
        case K::Tuple: {
            Variance v = Variance::BiVar;
            for (auto e : t.tuple_elems())
                v = variance_meet(v, variance_in_type(e, target,
                                                       target_is_lifetime, table, ambient));
            return v;
        }
        case K::Array:
        case K::UnsizedSlice:   // `&[T]`'s pointee, a DST struct's `[T]` tail
            return variance_in_type(t.elem(), target, target_is_lifetime, table, ambient);
        case K::TaggedPtr: {
            // THE REGION SLOT (2026-08-31m) — `&'a tagged<TS> Trait`.
            Variance v = Variance::BiVar;
            if (target_is_lifetime && !std::string(t.lifetime()).empty() &&
                std::string(t.lifetime()) == target)
                v = variance_meet(v, ambient);
            return v;
        }
        case K::Struct:
        case K::ZonedStruct:
        case K::Enum: {
            // logos-core 2.2: `UnsafeCell<T>` is the interior-mutability
            // lang-item — Inv in T (Rust's invariance rule, since `&T`
            // can mutate the interior; a covariant relationship between
            // `UnsafeCell<&'long X>` and `UnsafeCell<&'short X>` would
            // be unsound). Recognised by qualified name.
            // `PhantomData<X>` varies as a field of type X would (Rust's).
            if (t.kind() == K::Struct && type_is_lang_item_exact(t, "phantom_data")) {
                Variance v = Variance::BiVar;
                for (auto a : t.type_args())
                    v = variance_meet(v, variance_in_type(a, target, target_is_lifetime, table, ambient));
                return v;
            }
            if (t.kind() == K::Struct && type_is_lang_item_exact(t, "unsafe_cell")) {
                Variance v = Variance::BiVar;
                for (auto a : t.type_args())
                    v = variance_meet(v, variance_in_type(a, target,
                                                           target_is_lifetime, table,
                                                           variance_compose(ambient, Variance::Inv)));
                return v;
            }
            std::string key = std::string(t.pkg_name()) +
                              (t.pkg_name().empty() ? "" : ".") +
                              std::string(t.kind() == K::Enum ? t.enum_name() : t.struct_name());
            auto it = table.find(key);
            const VarianceMap* vm = (it == table.end()) ? nullptr : &it->second;
            auto var_for = [&](size_t i, bool is_lt) -> Variance {
                if (!vm) return Variance::Co;
                std::string ikey = (is_lt ? "@" : "#") + std::to_string(i);
                auto vit = vm->find(ikey);
                return (vit == vm->end()) ? Variance::Co : vit->second;
            };
            Variance v = Variance::BiVar;
            size_t i = 0;
            for (auto a : t.type_args()) {
                Variance inner_ambient = variance_compose(ambient, var_for(i++, false));
                v = variance_meet(v, variance_in_type(a, target,
                                                       target_is_lifetime, table,
                                                       inner_ambient));
            }
            i = 0;
            for (auto& lt : t.lifetime_args()) {
                if (target_is_lifetime && std::string(lt) == target) {
                    Variance inner_ambient = variance_compose(ambient, var_for(i, true));
                    v = variance_meet(v, inner_ambient);
                }
                ++i;
            }
            return v;
        }
        case K::FnItem:
        case K::FnPtr: {
            Variance v = Variance::BiVar;
            for (auto p : t.closure_params())
                v = variance_meet(v, variance_in_type(p, target, target_is_lifetime, table,
                                                       variance_compose(ambient, Variance::Contra)));
            v = variance_meet(v, variance_in_type(t.closure_ret(), target,
                                                   target_is_lifetime, table, ambient));
            return v;
        }
        case K::Closure: {
            // `&'a dyn Fn(A) -> R` / `Box<dyn Fn(A) -> R + 'a>` (R12): the region
            // slot Co, as a trait object's; `A` and `R` are the trait's
            // arguments and binding, Invariant.
            Variance v = Variance::BiVar;
            if (target_is_lifetime && !std::string(t.lifetime()).empty() && std::string(t.lifetime()) == target)
                v = variance_meet(v, ambient);
            for (auto p : t.closure_params())
                v = variance_meet(v, variance_in_type(p, target, target_is_lifetime, table,
                                                       variance_compose(ambient, Variance::Inv)));
            return variance_meet(v, variance_in_type(t.closure_ret(), target, target_is_lifetime, table,
                                                      variance_compose(ambient, Variance::Inv)));
        }
        case K::UnsizedDyn: {   // `&'r dyn Tr` reaches its pointee through the Ref arm
            // `dyn Trait<T...> + 'a`: lifetime bound Co (ref-like — the
            // erased object's storage must outlive `'a`), each type
            // argument Invariant (Rust spec — without per-trait declared
            // variance, a dyn-trait param is invariant). Auto-trait
            // bounds (`+ Send` / `+ Sync`) are set-membership and
            // contribute nothing to variance over the lifetime/type
            // axes — they're checked separately at the unsize site.
            // Pre-fix this fell through to `default → BiVar`, which
            // accepts wrong directions silently (logos-core 2.3).
            Variance v = Variance::BiVar;
            if (target_is_lifetime && !std::string(t.lifetime()).empty() &&
                std::string(t.lifetime()) == target)
                v = variance_meet(v, ambient);
            // The trait's lifetime arguments (`dyn Store<'a>`, lifetime_args[1..]): invariant,
            // as its type arguments are.
            if (target_is_lifetime) {
                auto la = t.lifetime_args();
                for (size_t k = 1; k < la.size(); ++k)
                    if (la[k] == target || (!la[k].empty() && la[k][0] != '\'' && "'" + la[k] == target) ||
                        (!target.empty() && target[0] != '\'' && la[k] == "'" + target))
                        v = variance_meet(v, variance_compose(ambient, Variance::Inv));
            }
            for (auto a : t.type_args())
                v = variance_meet(v, variance_in_type(a, target,
                                                       target_is_lifetime, table,
                                                       variance_compose(ambient, Variance::Inv)));
            return v;
        }
        default:
            return Variance::BiVar;
    }
}

} // anonymous namespace

// ── A VARIANCE FOR A FN'S OWN BINDER (2026-08-31n) ──────────────────────────
// `compute_variances` computes a variance per TYPE DEFINITION, keyed "pkg.Name"
// / "@i". A FN's own lifetime binder has no entry anywhere, so the meet at a
// call could not be guarded and `build_call_lt_subst_` kept first-occurrence-
// wins. MEASURED at that site (`meet.call.multi.novariance`), the cost was an
// ordinary legal program:
//     fn pick<'a>(x:&'a i64, y:&'a i64) -> &'a i64
//     fn use2<'p,'q>(p:&'p i64, q:&'q i64) -> i64 { let r = pick(p,q); ... }
//
// The obligation is the struct binder's obligation: at a COVARIANT occurrence
// "the offered region outlives the binder" is discharged by shrinking, so a
// binder all of whose occurrences are covariant may be instantiated at the meet
// of the offered regions. An occurrence under `&mut`'s pointee, a `*mut`, or an
// invariant def position composes to Inv and demands EQUALITY, which no meet
// discharges — those keep first-wins.
//
// ⚠ THE RETURN TYPE IS PART OF THE ANSWER, not an optimisation. `-> Inv<'a>`
// pins 'a at the type the caller already named, and a meet there would shrink a
// region that is not ours to shrink. Both consumers of the map are handed the
// same return type for exactly this reason.
std::optional<Variance> SemaChecker::fn_binder_variance_(
        const std::vector<TypeRef>& param_types, TypeRef ret,
        const std::string& lt) {
    if (lt.empty()) return std::nullopt;
    Variance v = Variance::BiVar;
    for (auto pt : param_types)
        v = variance_meet(v, variance_in_type(pt, lt, /*target_is_lifetime=*/true,
                                              variance_table_, Variance::Co));
    if (ret)
        v = variance_meet(v, variance_in_type(ret, lt, /*target_is_lifetime=*/true,
                                              variance_table_, Variance::Co));
    return v;
}

void SemaChecker::compute_variances() {
    variance_table_.clear();
    auto seed = [&](const std::string& key,
                    const std::vector<TypeParam>& tps,
                    const std::vector<std::string>& lts) {
        VarianceMap m;
        for (size_t i = 0; i < tps.size(); ++i)
            m["#" + std::to_string(i)] = Variance::BiVar;
        for (size_t i = 0; i < lts.size(); ++i)
            m["@" + std::to_string(i)] = Variance::BiVar;
        variance_table_[key] = std::move(m);
    };
    // #438: the registries are keyed by DefId, so the name is a field; subtype
    // lookup wants "pkg.Name" (or the bare name for a package-less type).
    auto qkey = [&](const std::string& pkg, DefId d) {
        const std::string& name = defs_[d].name;
        return pkg.empty() ? name : pkg + "." + name;
    };
    for (auto& [d, si] : structs_)
        seed(qkey(si.package, d), si.type_params, si.lifetime_params);
    for (auto& [d, si] : datatypes_)
        seed(qkey(si.package, d), si.type_params, si.lifetime_params);
    for (auto& [d, ei] : enums_)
        seed(qkey(ei.package, d), ei.type_params, ei.lifetime_params);

    bool changed = true;
    int rounds = 0;
    const int MAX_ROUNDS = 32;
    while (changed && rounds++ < MAX_ROUNDS) {
        changed = false;
        auto update_def =
            [&](const std::string& key,
                const std::vector<TypeParam>& tps,
                const std::vector<std::string>& lts,
                auto field_types_fn) {
            VarianceMap& vm = variance_table_[key];
            for (size_t i = 0; i < tps.size(); ++i) {
                Variance v = Variance::BiVar;
                for (auto ft : field_types_fn()) {
                    v = variance_meet(v,
                        variance_in_type(ft, tps[i].name, /*lt=*/false,
                                         variance_table_, Variance::Co));
                }
                std::string ikey = "#" + std::to_string(i);
                if (vm[ikey] != v) { vm[ikey] = v; changed = true; }
            }
            for (size_t i = 0; i < lts.size(); ++i) {
                Variance v = Variance::BiVar;
                for (auto ft : field_types_fn()) {
                    v = variance_meet(v,
                        variance_in_type(ft, lts[i], /*lt=*/true,
                                         variance_table_, Variance::Co));
                }
                std::string ikey = "@" + std::to_string(i);
                if (vm[ikey] != v) { vm[ikey] = v; changed = true; }
            }
        };
        for (auto& [k, si] : structs_) {
            update_def(qkey(si.package, k), si.type_params, si.lifetime_params,
                       [&]() {
                           std::vector<TypeRef> ts;
                           for (auto& f : si.fields) ts.push_back(f.type);
                           return ts;
                       });
        }
        for (auto& [k, si] : datatypes_) {
            update_def(qkey(si.package, k), si.type_params, si.lifetime_params,
                       [&]() {
                           std::vector<TypeRef> ts;
                           for (auto& f : si.fields) ts.push_back(f.type);
                           return ts;
                       });
        }
        for (auto& [k, ei] : enums_) {
            update_def(qkey(ei.package, k), ei.type_params, ei.lifetime_params,
                       [&]() {
                           std::vector<TypeRef> ts;
                           for (auto& v : ei.variants)
                               for (auto pt : v.payload_types) ts.push_back(pt);
                           return ts;
                       });
        }
    }
    // E0392: a parameter no field reaches is BIVARIANT — the type says nothing
    // about it, so any argument substitutes for any other (`Foo<&'short T>` for
    // `Foo<&'static T>`). rustc refuses it at the declaration; a const generic
    // is exempt, and so is the marker that exists to mention one; so is a
    // variadic pack (a type-level list, which Rust has no counterpart of).
    auto e0392 = [&](const std::string& key, DefId d, const std::vector<TypeParam>& tps,
                     const std::vector<std::string>& lts) {
        auto pos = decl_pos_.find(d);
        if (pos == decl_pos_.end()) return;   // not declared in a source this run compiles
        auto& vm = variance_table_[key];
        auto report = [&](std::string msg) {
            std::string saved_file = file_, saved_ctx = ctx_;
            uint32_t saved_line = node_line_; uint64_t saved_span = node_span_;
            file_ = pos->second.first; node_line_ = pos->second.second; node_span_ = 0;
            ctx_ = std::format("{} {}", defs_[d].kind == DefKind::Enum ? "enum" : "struct", defs_[d].name);
            error(std::move(msg));
            file_ = saved_file; ctx_ = saved_ctx; node_line_ = saved_line; node_span_ = saved_span;
        };
        for (size_t i = 0; i < tps.size(); ++i)
            if (!tps[i].is_const && !tps[i].is_variadic && vm["#" + std::to_string(i)] == Variance::BiVar)
                report(std::format("type parameter `{}` is never used (E0392): use it in a field, or "
                                   "mention it through `PhantomData<{}>`", tps[i].name, tps[i].name));
        for (size_t i = 0; i < lts.size(); ++i)
            if (vm["@" + std::to_string(i)] == Variance::BiVar)
                report(std::format("lifetime parameter `{}` is never used (E0392): use it in a field, or "
                                   "mention it through `PhantomData<&{} ()>`", lts[i], lts[i]));
    };
    const LangItem* phantom = lang_item("phantom_data");
    for (auto& [k, si] : structs_)
        // A specialization BASE (`struct WMap<K, V> {}`) has no fields of its
        // own: each `struct WMap<WString, V> { .. }` lays one instantiation out.
        // A `#[rel_ptr]` type's parameter is its POINTEE: the language reads
        // the 8-byte offset as a `*T` (ref-repr §6), and the layout admits no
        // marker field.
        if (!(phantom && phantom->package == si.package && phantom->name == defs_[k].name) &&
            !struct_has_specs(defs_[k].name) && !si.rel_ptr)
            e0392(qkey(si.package, k), k, si.type_params, si.lifetime_params);
    for (auto& [k, ei] : enums_)
        e0392(qkey(ei.package, k), k, ei.type_params, ei.lifetime_params);
    // ── THE FIXPOINT'S OWN ANSWER, READABLE (LOGOS_CENSUS) ────────────────
    // The variance of a LIFETIME binder is what PROBES.md 2026-08-31k read
    // indirectly off the meet's behaviour (h1 Inv / h3 Co / h4 Co). Emitting
    // it here makes it a direct measurement instead of an inference from a
    // refusal, which is what the region-slot round needs to check itself.
    if (logos::probe::census_armed()) {
        auto vname = [](Variance v) {
            switch (v) {
                case Variance::Co:    return "Co";
                case Variance::Contra:return "Contra";
                case Variance::Inv:   return "Inv";
                default:              return "BiVar";
            }
        };
        for (auto& [key, vm] : variance_table_)
            for (auto& [ik, v] : vm)
                if (!ik.empty() && ik[0] == '@')
                    logos::probe::census(std::string("var.") + key + "." + ik +
                                         "=" + vname(v));
    }
}

struct SemaResolver::Impl {
    SemaOptions opts;
    std::vector<bool> is_lazy;
    std::vector<std::string> module_ids;
    lir::LProgram scratch;   // the checker's pool and program: what a query writes is dropped with the round
    std::unique_ptr<SemaChecker> checker;
    std::thread::id owner = std::this_thread::get_id();
    ~Impl() { if (checker) checker->mp_return_tables_(); }
    SemaChecker& at() {
        if (std::this_thread::get_id() != owner) {
            std::fprintf(stderr, "internal compiler error: a metaprogram type query off the round's thread\n");
            std::abort();
        }
        return *checker;
    }
};
// ── Entry point ───────────────────────────────────────────────────────────────

lir::LProgram sema_lower(const std::vector<logos::writ::Writ>& asts,
                          const std::vector<std::string>& filenames,
                          const std::vector<bool>& from_binary,
                          SemaOptions opts,
                          const std::vector<bool>& is_lazy,
                          const std::vector<std::string>& module_ids) {
    auto t_outer = std::chrono::steady_clock::now();
    const bool phase_dbg = []{
        const char* e = std::getenv("LOGOS_SEMA_PHASE_TIMING");
        return e && e[0] && e[0] != '0';
    }();
    // ADR 0059 R1c: a kept checker reads its options and per-AST vectors after this call returns.
    std::unique_ptr<SemaResolver::Impl> keep;
    if (opts.resolver_out) {
        keep = std::make_unique<SemaResolver::Impl>();
        keep->opts = std::move(opts);
        keep->is_lazy = is_lazy;
        keep->module_ids = module_ids;
    }
    SemaOptions& o = keep ? keep->opts : opts;
    auto checker_p = std::make_unique<SemaChecker>();
    SemaChecker& checker = *checker_p;
    checker.mp_kept_ = keep != nullptr;
    checker.set_metaprog_options(o.metaprog_mode, o.entry_ast_idx);
    checker.set_test_harness(o.test_harness);
    checker.set_metaprog_keep_fns(o.metaprog_keep_fns);
    checker.set_cache(o.cache);
    checker.set_delta_start_idx(o.delta_start_idx);
    checker.set_implicit_prelude(std::move(o.implicit_prelude));
    // Skeleton-skip gate: a from_binary fn whose symbol is already in a linked
    // archive's .o has its body skipped (forward-declared + linked). The set is
    // self-gating — a library build's own not-yet-compiled fns are absent, so
    // their bodies are lowered locally and mono's scan_fn sees their generics.
    checker.set_binary_symbols(&o.binary_symbols);
    checker.set_opt_level(o.opt_level);
    // Phase 2-4: ingest cfg flags. `feature=name` adds `name` to the
    // feature set, and so does a bare `name`. Equal sign is the discriminator.
    for (auto& f : o.cfg_flags) {
        auto eq = f.find('=');
        if (eq != std::string::npos) {
            auto key = f.substr(0, eq);
            auto val = f.substr(eq + 1);
            if (key == "feature") checker.add_cfg_feature(val);
        } else {
            // a bare flag sets that cfg name, as rustc's `--cfg name`
            // (`debug_assertions` arrives this way, main.cpp).
            checker.add_cfg_feature(f);
        }
    }
    // Phase 6: thread is_lazy[] through SemaChecker so lower_fn can stamp
    // LFunction.from_lazy_module. Default empty → all lazy_=false → no
    // behaviour change (back-compat).
    checker.set_is_lazy(keep ? &keep->is_lazy : &is_lazy);
    // Module system: per-AST owning-module id, parallel to from_binary.
    // Empty default → module_ids_ stays effectively unused (inert) and the
    // mangle is identical to the pre-module-system output.
    checker.set_module_ids(keep ? &keep->module_ids : &module_ids);
    // UnitGraph §1.2: per-AST compile-unit key. `opts` is a by-value parameter
    // that outlives run(), so borrowing its vector is safe.
    checker.set_ast_unit_key(&o.ast_unit_key);
    checker.set_ast_home(&o.ast_home);
    // §3: module NAME→id map for resolving `use pkg from <name>` clauses.
    checker.set_module_name_to_id(&o.module_name_to_id);
    checker.set_module_prelude(&o.module_prelude);
    auto prog = checker.run(asts, filenames, from_binary);
    if (keep) {
        keep->scratch.type_pool = prog.type_pool.shared_clone();
        keep->scratch.mirror_table = std::make_unique<::logos::compiler::LirMirrorTable>();
        checker.mp_bind_round_(keep->scratch);
        keep->checker = std::move(checker_p);
        auto* out = keep->opts.resolver_out;
        *out = std::make_unique<SemaResolver>(std::move(keep));
    }
    if (phase_dbg) {
        auto t_after_run = std::chrono::steady_clock::now();
        auto run_us = std::chrono::duration_cast<std::chrono::microseconds>(t_after_run - t_outer).count();
        std::fprintf(stderr, "[sema-outer] sema_lower (excl. dtor)  %6ld us\n",
                     (long)run_us);
    }
    return prog;
}

// ── ADR 0059 R1c: the round's checker as the metaprogram's resolver ────────────

SemaResolver::SemaResolver(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SemaResolver::~SemaResolver() = default;
TypeRef SemaResolver::type_at(TinyMapView node, const writ::MemHolder* file, const std::vector<std::string>& tparams,
                              const lir_view::ObjectMapRef* lang, std::vector<std::string>& errs) {
    return impl_->at().mp_type_at_(node, file, tparams, lang, errs);
}
std::string SemaResolver::trait_at(std::string_view path, const writ::MemHolder* file, std::vector<std::string>& errs,
                                   size_t* arity) {
    return impl_->at().mp_trait_at_(path, file, errs, arity);
}

std::string SemaResolver::item_at(TinyMapView node, const writ::MemHolder* file, bool value, std::vector<std::string>& errs) {
    return impl_->at().mp_item_at_(node, file, value, errs);
}
bool SemaResolver::fn_sig(const std::string& path, TypeRef self, FnSigRec& out, std::vector<std::string>& errs) {
    return impl_->at().mp_fn_sig_(path, self, out, errs);
}
bool SemaResolver::container_decl(const std::string& key, ContainerDeclRec& out, std::vector<std::string>& errs) {
    return impl_->at().mp_container_decl_(key, out, errs);
}
std::vector<SourceRelRec> SemaResolver::source_rels(TypeRef site, std::vector<std::string>& errs, std::vector<std::string>& refused) {
    return impl_->at().mp_source_rels_(site, errs, refused);
}

void SemaChecker::mp_bind_round_(lir::LProgram& scratch) {
    if (mp_round_bound_) mp_unload_round_();
    mp_round_bound_ = true;
    pool_ = &scratch.type_pool;
    funcs_.bind(pool_), generic_funcs_.bind(pool_);
    mp_load_marks_ = {funcs_.load_mark(), generic_funcs_.load_mark()};
    cur_prog_ = &scratch;
    result_.diags.clear();
    if (!cache_ || !cache_->impl()->snapshot) return;
    auto& c = *cache_->impl();
    mp_lent_shell_ = std::make_unique<SemaCheckerSnapshot>();
    mp_lent_shell_->wstatic_registry = std::move(c.snapshot->wstatic_registry);
    mp_lent_shell_->wstatic_cfgs = std::move(c.snapshot->wstatic_cfgs);
    scratch.opaque_hidden.insert(c.snapshot->opaque_hidden.begin(), c.snapshot->opaque_hidden.end());   // take_snapshot reads it back
    install_snapshot(std::move(c.snapshot));
    mp_load_marks_ = {funcs_.load_mark(), generic_funcs_.load_mark()};
    c.tables_lent = this;
}

// Archive entries a round's queries read are in its scratch pool, which does not outlive the round: they
// leave the tables (read again on demand), with the indexes that point into them.
void SemaChecker::mp_unload_round_() {
    funcs_.unload_since(mp_load_marks_[0]);
    generic_funcs_.unload_since(mp_load_marks_[1]);
    mp_load_marks_ = {funcs_.load_mark(), generic_funcs_.load_mark()};
    func_by_decl_size_ = SIZE_MAX;
    method_index_valid_ = false;
}

void SemaChecker::mp_return_tables_() {
    if (!cache_ || cache_->impl()->tables_lent != this) return;
    // A kept final run's tables are filtered as that run would have (no user state), whatever the
    // cache's mode is when they come back.
    auto& kus = cache_->impl()->keep_user_state;
    const bool s_kus = std::exchange(kus, kus && !mp_kept_whole_);
    mp_unload_round_();
    auto s = take_snapshot();
    kus = s_kus;
    s->wstatic_registry = std::move(mp_lent_shell_->wstatic_registry);
    s->wstatic_cfgs = std::move(mp_lent_shell_->wstatic_cfgs);
    mp_lent_shell_.reset();
    cache_->impl()->snapshot = std::move(s);
    cache_->impl()->tables_lent = nullptr;
}

template <class F>
auto SemaChecker::mp_query_(const writ::MemHolder* node_holder, const writ::MemHolder* file,
                            const std::vector<std::string>& tparams, const lir_view::ObjectMapRef* lang,
                            std::vector<std::string>& errs, F&& f) {
    TypeModuleScope tms(&pkg_module_ids_);
    std::optional<LangItemsScope> lis;
    if (lang) lis.emplace(lang);
    ImportScope s_imports = std::move(cur_imports_);
    std::string s_pkg = cur_package_, s_mod = cur_module_id_, s_file = file_, s_ctx = ctx_;
    auto* s_holder = holder_;
    auto s_tps = std::move(current_type_params_);
    const uint32_t s_line = node_line_;
    const int64_t s_span = node_span_;
    const size_t nd = result_.diags.size();
    // As written code reads a type in a file of this compile: every refusal said, an unsized type a type.
    const bool s_mp = std::exchange(metaprog_mode_, false), s_bin = std::exchange(cur_from_binary_, false),
               s_uok = std::exchange(unsized_ok_, true);
    cur_imports_ = {};
    // The root scope: a package no file declares, so only pub items are visible, and no imports.
    cur_package_ = "<metaprog root>";
    cur_module_id_.clear();
    if (file) {
        if (const ImportScope* is = file_imports_(file)) {
            cur_imports_ = *is;
            cur_package_ = read_package_name(holder_roots_.at(file));
            cur_module_id_ = pkg_module_(cur_package_);
        } else {
            error("internal compiler error: the scope node's zone is no file of this round");
        }
    }
    holder_ = const_cast<writ::MemHolder*>(node_holder);
    current_type_params_.clear();
    for (auto& n : tparams) current_type_params_[n] = make_typevar(n);
    file_.clear(); ctx_.clear(); node_line_ = 0; node_span_ = 0;
    auto r = f();
    for (size_t i = nd; i < result_.diags.size(); ++i)
        if (result_.diags[i].level == Diag::Level::Error) errs.push_back(result_.diags[i].message);
    result_.diags.resize(nd);
    cur_imports_ = std::move(s_imports);
    cur_package_ = std::move(s_pkg); cur_module_id_ = std::move(s_mod); file_ = std::move(s_file); ctx_ = std::move(s_ctx);
    holder_ = s_holder;
    current_type_params_ = std::move(s_tps);
    node_line_ = s_line; node_span_ = s_span;
    metaprog_mode_ = s_mp; cur_from_binary_ = s_bin; unsized_ok_ = s_uok;
    return r;
}

TypeRef SemaChecker::mp_type_at_(TinyMapView node, const writ::MemHolder* file, const std::vector<std::string>& tparams,
                                 const lir_view::ObjectMapRef* lang, std::vector<std::string>& errs) {
    // A type text is read as a container column (ADR 0059 R3a Class A): a top-level tuple is a row.
    return mp_query_(node.holder(), file, tparams, lang, errs, [&] { return resolve_column_type_(node); });
}

std::string SemaChecker::mp_trait_at_(std::string_view path, const writ::MemHolder* file, std::vector<std::string>& errs,
                                      size_t* arity) {
    return mp_query_(holder_, file, {}, nullptr, errs, [&]() -> std::string {
        size_t cut = path.rfind("::"), w = 2;
        if (cut == std::string_view::npos) cut = path.rfind('.'), w = 1;
        const SemaTraitInfo* ti = nullptr;
        std::string name(cut == std::string_view::npos ? path : path.substr(cut + w));
        if (cut == std::string_view::npos) {
            if (!(ti = resolve_trait(path))) error(std::format("unknown trait '{}'", path));
        } else {
            std::string pkg(path.substr(0, cut));
            if (!defs_.find(DefNs::Type, pkg, name))
                if (auto re = reexported_(pkg, name, DefNs::Type)) pkg = re->first, name = re->second;
            DefId d = defs_.find(DefNs::Type, pkg, name);
            if (!d) error(std::format("cannot find trait `{}` in package `{}`", name, pkg));
            else if (!(ti = trait_info(d))) error(std::format("`{}` is no trait", path));
        }
        if (!ti) return {};
        if (!item_visible_(ti->vis, ti->package)) {
            error(std::format("trait '{}' is private to package '{}'", name, ti->package));
            return {};
        }
        if (arity) *arity = ti->type_params.size();
        return ti->package + "::" + ti->name;
    });
}

// ADR 0059 R3: a source type's facts, its types as types; a type that does not resolve here is an
// error, not a guess. The declarations a type refuses are refused here too (mp_source_rels_).
bool SemaChecker::mp_fn_sig_(const std::string& path, TypeRef self, FnSigRec& out, std::vector<std::string>& errs) {
    return mp_query_(holder_, nullptr, {}, nullptr, errs, [&]() -> bool {
        // A nominal type's declaration: its package and bare name (an instance and its declaration are one).
        auto decl_of = [](TypeRef t) {
            while (t && (t.kind() == LogosType::Kind::Ref || t.kind() == LogosType::Kind::MutRef)) t = t.pointee();
            std::string n(t ? (t.kind() == LogosType::Kind::Enum ? t.enum_name() : t.struct_name()) : std::string_view{});
            if (auto cut = n.find_last_of(".:"); cut != std::string::npos) n.erase(0, cut + 1);
            return std::pair<std::string, std::string>(t ? std::string(t.pkg_name()) : std::string(), n);
        };
        std::vector<const SemaFuncInfo*> hits;
        std::string pkg, name = path;
        // The lookups calls use, which load an archived fn by its key (never every fn: materializing a whole
        // archive's registry in a hook read foreign types through an unbound pool, deem R5 census).
        if (self) {
            TypeRef owner = self;
            while (owner && (owner.kind() == LogosType::Kind::Ref || owner.kind() == LogosType::Kind::MutRef)) owner = owner.pointee();
            const auto want = decl_of(owner);
            if (want.second.empty()) { error(std::format("method_sig: `{}` is no struct or enum", type_str(self))); return false; }
            for (const SemaFuncInfo* fi : methods_of_(owner, path))
                if (fi->owner_self && decl_of(fi->owner_self) == want) hits.push_back(fi);
            pkg = want.first;
        } else {
            const size_t cut = path.rfind("::");
            if (cut == std::string::npos) { error(std::format("fn_sig: `{}` is no `pkg::name` path", path)); return false; }
            pkg = path.substr(0, cut), name = path.substr(cut + 2);
            if (!defs_.find(DefNs::Value, pkg, name))
                if (auto re = reexported_(pkg, name, DefNs::Value)) pkg = re->first, name = re->second;
            for (const SemaFuncInfo* fi : pkg_fn_candidates_(pkg, name))
                if (!fi->owner_self) hits.push_back(fi);
        }
        if (hits.empty()) {
            error(self ? std::format("method_sig: `{}` has no method `{}`", type_str(self), path)
                       : std::format("fn_sig: no fn `{}` in package `{}`", name, pkg));
            return false;
        }
        if (hits.size() > 1) {
            error(std::format("{}: `{}` names {} fns; name one (a method of one impl, or a free fn)",
                              self ? "method_sig" : "fn_sig", path, hits.size()));
            return false;
        }
        const SemaFuncInfo& fi = *hits[0];
        out = FnSigRec{};
        out.pkg = fi.package.empty() ? pkg : fi.package;
        out.name = self ? fi.method_name : name;
        out.is_method = fi.owner_self != nullptr;
        out.params = fi.param_types;
        out.ret = fi.rpit_written ? fi.rpit_written : fi.ret_type;
        for (const auto& tp : fi.type_params) {
            auto& g = out.generics.emplace_back(tp.name, std::vector<std::string>{});
            for (const auto& b : tp.bounds) g.second.push_back(b.identity_trait.empty() ? b.trait_name : b.identity_trait);
        }
        for (const auto& [t, b] : fi.concrete_where)
            out.where.emplace_back(t, b.identity_trait.empty() ? b.trait_name : b.identity_trait);
        return true;
    });
}
bool SemaChecker::mp_container_decl_(const std::string& key, ContainerDeclRec& out, std::vector<std::string>& errs) {
    return mp_query_(holder_, nullptr, {}, nullptr, errs, [&]() -> bool {
        std::string k = key;
        if (auto cut = k.rfind("::"); cut != std::string::npos) k.replace(cut, 2, ".");
        auto it = containers_.find(k);
        if (it == containers_.end() || it->second.def_node.is_null()) {
            error(std::format("no container `{}` is declared in this compile or an import", key));
            return false;
        }
        ContainerInfo info = it->second;
        const std::string s_pkg = std::exchange(cur_package_, info.package);
        const bool ok = resolve_container_types_(info.def_node, info);
        cur_package_ = s_pkg;
        if (ok) out = container_decl_rec_(info);
        return ok;
    });
}
std::vector<SourceRelRec> SemaChecker::mp_source_rels_(TypeRef site, std::vector<std::string>& errs, std::vector<std::string>& refused) {
    return mp_query_(holder_, nullptr, {}, nullptr, errs, [&]() {
        std::vector<SourceRelRec> out;
        while (site && (site.kind() == LogosType::Kind::Ref || site.kind() == LogosType::Kind::MutRef)) site = site.pointee();
        if (!site) return out;
        std::string sname(site.struct_name());
        if (auto cut = sname.find_last_of(".:"); cut != std::string::npos) sname.erase(0, cut + 1);
        // KEY-IDENTITY: the index is keyed by the impl target's bare name (impl_target_), as
        // has_source_impl_ reads it; a candidate whose impl is for a same-named type of another package is skipped below.
        auto it = source_impls_.find(sname.empty() ? type_str(site) : sname);
        if (it == source_impls_.end()) return out;
        const std::string spkg(site.pkg_name());
        const std::vector<TypeRef> site_args = site.type_args();
        // A generic producer's parameters, bound through its first parameter's type arguments.
        auto fn_of = [&](const std::string& name) {
            SourceRelRec::Fn f{.fn = name};
            const SemaFuncInfo* fi = producer_info_(name);
            if (!fi || !fi->ret_type) return f;
            f.ret = fi->ret_type;
            if (!fi->type_params.empty()) {
                TypeRef src = fi->param_types.empty() ? TypeRef() : fi->param_types[0];
                while (src && (src.kind() == LogosType::Kind::Ref || src.kind() == LogosType::Kind::MutRef)) src = src.pointee();
                const auto formals = src ? src.type_args() : std::vector<TypeRef>{};
                SemaSubst bind;
                if (formals.size() == site_args.size())
                    for (size_t i = 0; i < formals.size(); ++i)
                        if (formals[i].kind() == LogosType::Kind::TypeVar)
                            bind[std::string(formals[i].type_var_name())] = site_args[i];
                // The return type must resolve at the source's type; a parameter the handle does not
                // bind (a value's type, ADR 0020 §10 step 5) is the caller's, and may stay open.
                f.ret = subst_type_sema(f.ret, bind);
                if (type_contains_typevar(f.ret)) f.ret = TypeRef();
            }
            f.batch = producer_batches_(name);
            f.iter = f.batch || producer_streams_(name);
            if (!f.ret) error(std::format("source '{}': the return type of '{}' does not resolve at this type", type_str(site), name));
            return f;
        };
        for (const auto& b : it->second) {
            SourceRelRec r{.rel = b.rel, .trait = b.trait_key.empty() ? b.trait_name : b.trait_key, .module = b.mat_module};
            const SemaImplInfo* impl = find_impl_by_spelling_(r.trait, sname.empty() ? type_str(site) : sname);
            if (impl && !spkg.empty())
                if (TypeRef st = impl->self_type ? impl->self_type : impl->target_typeref;
                    st && !std::string(st.pkg_name()).empty() && std::string(st.pkg_name()) != spkg)
                    continue;
            if (auto ov = func_overloads_.find(b.mat_fn); ov != func_overloads_.end() && !ov->second.empty())
                if (auto fit = funcs_.find(ov->second.front()); fit != funcs_.end() && !fit->second.package.empty())
                    r.module = fit->second.package;
            r.mat = fn_of(b.mat_fn);
            r.ordered = producer_impls_trait_(b.mat_fn, "OrderedBy");
            r.bidir = producer_impls_trait_(b.mat_fn, "Bidirectional");
            r.randacc = producer_impls_trait_(b.mat_fn, "RandomAccess");
            r.rowmajor = producer_impls_trait_(b.mat_fn, "RowMajor");
            // A column typed by a trait parameter is the impl's trait argument for it, the impl's own
            // parameters bound from the site (`impl<K, V> MapSource<K, V> for HashMap<K, V>`).
            const SemaTraitInfo* trt = resolve_trait(r.trait);
            SemaSubst targs;
            if (trt && !trt->type_params.empty()) {
                SemaSubst bind;
                if (impl)
                    if (TypeRef pat = impl->self_type ? impl->self_type : impl->target_typeref) {
                        const auto formals = pat.type_args();
                        if (formals.size() == site_args.size())
                            for (size_t i = 0; i < formals.size(); ++i)
                                if (formals[i].kind() == LogosType::Kind::TypeVar)
                                    bind[std::string(formals[i].type_var_name())] = site_args[i];
                    }
                for (size_t i = 0; impl && i < trt->type_params.size() && i < impl->trait_type_args.size(); ++i)
                    targs[trt->type_params[i].name] = bind.empty() ? TypeRef(impl->trait_type_args[i])
                                                                  : subst_type_sema(impl->trait_type_args[i], bind);
            }
            const std::string tpkg = trt ? trt->package : std::string();
            for (const auto& c : b.cols) {
                TypeRef t;
                if (auto a = targs.find(c.ty); a != targs.end()) t = a->second;
                else {
                    // As the trait's file reads it: its package and its imports (`Option<i64>` names the
                    // prelude's), the column node being a node of that file.
                    const std::string s_pkg = std::exchange(cur_package_, tpkg.empty() ? cur_package_ : tpkg);
                    ImportScope s_imp = cur_imports_;
                    auto* s_h = holder_;
                    if (!c.node.is_null())
                        if (const ImportScope* is = file_imports_(c.node.holder())) cur_imports_ = *is, holder_ = const_cast<writ::MemHolder*>(c.node.holder());
                    t = !c.node.is_null() ? resolve_type(c.node) : lookup_type_by_name(c.ty);
                    cur_imports_ = std::move(s_imp);
                    holder_ = s_h;
                    cur_package_ = s_pkg;
                }
                if (!t || t.kind() == LogosType::Kind::Error || type_contains_typevar(t)) {
                    error(std::format("source '{}': rel '{}' column '{}: {}' does not resolve at this type",
                                      type_str(site), b.rel, c.name, c.ty));
                    t = nullptr;
                }
                r.cols.push_back({c.name, t});
            }
            for (const auto& o : b.ops) r.ops.push_back({o.col, o.cmp, o.exact, fn_of(o.fn)});
            // The declarations the types refuse. `order` over a materializer whose return type is not
            // `OrderedBy` would let a plan drop a Sort over unsorted rows (a wrong answer, ADR 0025 S3).
            if (!b.ord_col.empty() && !r.ordered)
                refused.push_back(std::format("impl for '{}': `order {} = {}` — but the materializer '{}' returns '{}', which "
                                  "does not implement `OrderedBy`. The declaration says WHICH column the order is "
                                  "over; the TYPE says whether there is an order at all, and it says there is none",
                                  type_str(site), b.rel, b.ord_col, b.mat_fn, r.mat.ret ? type_str(r.mat.ret) : "?"));
            if (r.ordered) r.ord = b.ord_col;
            r.uniq = b.uniq_cols;
            if (!b.size_fn.empty()) r.size = fn_of(b.size_fn);
            // A count reporter (distinct values, rows per key) returns an unsigned integer.
            auto counts = [&](const char* lead, const std::string& subj, const SourceRelRec::Fn& f, const char* what) {
                if (!f.ret || LogosType::is_unsigned_int_kind(f.ret.kind())) return true;
                refused.push_back(std::format("`{} {} = {}`: the reporter returns '{}' — a {} is an unsigned integer",
                                  lead, subj, f.fn, type_str(f.ret), what));
                return false;
            };
            for (const auto& [c, f] : b.ndv) {
                if (std::none_of(b.cols.begin(), b.cols.end(), [&](const auto& x) { return x.name == c; })) {
                    refused.push_back(std::format("`distinct {}.{}`: '{}' is not a column of rel '{}'", b.rel, c, c, b.rel));
                    continue;
                }
                if (auto fn = fn_of(f); counts("distinct", b.rel + "." + c, fn, "distinct-value count"))
                    r.ndv.push_back({c, std::move(fn)});
            }
            for (const auto& [c, f] : b.aggs)
                if (auto fn = fn_of(f); counts("agg", (c == "*" ? b.rel : b.rel + "." + c) + " count", fn, "row count"))
                    r.aggs.push_back({c, std::move(fn)});
            if (!b.est_fn.empty()) {
                // The source and an inclusive (lo, hi) per column in; (lo, point, hi), unsigned, out.
                const std::string subj = std::format("estimate {}(…) = {}", b.rel, b.est_fn);
                SourceRelRec::Fn fn = fn_of(b.est_fn);
                bool ok = true;
                if (const SemaFuncInfo* efi = producer_info_(b.est_fn); efi && efi->param_types.size() != 1 + 2 * b.est_cols.size()) {
                    refused.push_back(std::format("`{}`: the reporter takes {} parameters — it takes the source and a (lo, hi) "
                                      "pair per column, {}", subj, efi->param_types.size(), 1 + 2 * b.est_cols.size()));
                    ok = false;
                }
                if (fn.ret) {
                    const auto es = fn.ret.kind() == LogosType::Kind::Tuple ? fn.ret.tuple_elems() : std::vector<TypeRef>{};
                    if (es.size() != 3 || std::any_of(es.begin(), es.end(), [](TypeRef e) { return !LogosType::is_unsigned_int_kind(e.kind()); })) {
                        refused.push_back(std::format("`{}`: the reporter returns '{}' — an estimate is a triple of unsigned "
                                          "integers (lo, point, hi)", subj, type_str(fn.ret)));
                        ok = false;
                    }
                }
                if (ok) r.est = std::move(fn), r.est_cols = b.est_cols;
            }
            // The record is consumed by a metaprogram and appears in no artifact: a fire-count
            // instrument, so a fact built and never reached is told from one reached and ignored.
            if (std::getenv("LOGOS_TRACE_SOURCE_RELS")) {
                auto fn_s = [](const SourceRelRec::Fn& f) { return f.fn + ":" + (f.ret ? type_str(f.ret) : "?"); };
                std::string t = std::format("source_rels[{}] {} = {}(", type_str(site), r.rel, fn_s(r.mat));
                for (size_t i = 0; i < r.cols.size(); ++i)
                    t += std::format("{}{} {}", i ? "," : "", r.cols[i].name, r.cols[i].ty ? type_str(r.cols[i].ty) : "?");
                t += ")";
                for (const auto& o : r.ops) t += std::format(" op {} {} {} {}", o.col, o.cmp, o.f.fn, o.exact ? "e" : "s");
                if (!r.ord.empty()) t += " order " + r.ord;
                for (const auto& u : r.uniq) t += " unique " + u;
                if (!r.size.fn.empty()) t += " size " + fn_s(r.size);
                for (const auto& x : r.ndv) t += std::format(" distinct {} {}", x.col, fn_s(x.f));
                for (const auto& x : r.aggs) t += std::format(" agg {} {}", x.col, fn_s(x.f));
                if (!r.est.fn.empty()) {
                    t += " estimate ";
                    for (size_t i = 0; i < r.est_cols.size(); ++i) t += (i ? "," : "") + r.est_cols[i];
                    t += " " + fn_s(r.est);
                }
                std::fprintf(stderr, "%s\n", t.c_str());
            }
            out.push_back(std::move(r));
        }
        return out;
    });
}

std::string SemaChecker::mp_item_at_(TinyMapView node, const writ::MemHolder* file, bool value, std::vector<std::string>& errs) {
    return mp_query_(node.holder(), file, {}, nullptr, errs, [&]() -> std::string {
        const DefNs ns = value ? DefNs::Value : DefNs::Type;
        std::string name(str_of(node.get(la::NAME.code)));
        std::string pkg = qual_prefix_(name, node);
        if (!pkg.empty()) {
            auto parts = arr_of(node.get(la::QUAL_PARTS.code));
            name = std::string(str_of(map_of(parts.get(parts.size() - 1)).get(la::NAME.code)));
            if (!defs_.find(ns, pkg, name))
                if (auto re = reexported_(pkg, name, ns)) pkg = re->first, name = re->second;
        } else if (value) {
            const std::string p = resolve_value_path_(name);   // `<kind>:<pkg>::<name>`
            if (p.empty()) error(std::format("cannot find value `{}` in this scope (E0425)", name));
            return p.empty() ? std::string() : p.substr(p.find(':') + 1);
        } else if (const SemaTraitInfo* ti = resolve_trait(name)) {
            pkg = ti->package;
        } else {
            (void)resolve_type(node);   // the refusal written code gets here: unknown, private, ambiguous
            const std::string p = result_.ok() ? resolve_type_path_(name) : std::string();
            if (p.empty() && result_.ok()) error(std::format("unknown type '{}'", name));
            return p;
        }
        if (!defs_.find(ns, pkg, name)) {
            error(std::format("cannot find {} `{}` in package `{}`", value ? "value" : "type", name, pkg));
            return {};
        }
        if (auto v = item_vis_(ns, pkg, name); v && !item_visible_(*v, pkg)) {
            error(std::format("'{}' is private to package '{}'", name, pkg));
            return {};
        }
        return pkg + "::" + name;
    });
}

} // namespace logos::compiler
