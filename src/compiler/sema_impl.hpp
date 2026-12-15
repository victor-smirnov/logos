// Logos project — https://github.com/victor-smirnov/logos
//
// SemaChecker class definition — included by all sema_*.cpp translation units.
//
// All method bodies for large methods are defined in:
//   sema.cpp        — run(), primitives, helpers, type subst, resolve_type, lower_program
//   sema_collect.cpp — collect_*, collect_fn
//   sema_expr.cpp   — lower_expr, lower_*_expr, lower_call, lower_method_call, lower_*_lit
//   sema_stmt.cpp   — lower_stmt, lower_let, lower_assign, lower_*, build_pattern
//   sema_decl.cpp   — lower_fn, lower_struct_def, lower_enum_def, lower_*_def

#pragma once

#include <logos/compiler/op_lang_items.hpp>
#include "obligation.hpp"

namespace logos::compiler {
// KEY-IDENTITY: `Self` is a TYPE-PARAMETER name, scoped to the signature being
// lowered — the same namespace normalize_assoc_eq documents. Named once so no
// site adds a bare entity-name call argument (key-identity lint, FACT 5).
inline constexpr char kSelfTypeParamName[] = "Self";
}  // namespace logos::compiler
#include <logos/compiler/lir.hpp>
#include <logos/compiler/lir_builder.hpp>
#include <logos/compiler/lir_view.hpp>
#include <logos/compiler/lir_mirror.hpp>
#include <logos/compiler/ast.hpp>
#include <logos/compiler/ast_antiquote.hpp>
#include <logos/compiler/variance.hpp>
#include <logos/compiler/outlives.hpp>
#include <logos/compiler/probe.hpp>
#include <logos/compiler/subtype.hpp>
#include <logos/compiler/unit_graph.hpp>   // THE unit-key rule (§1.1)
#include "layout_law.hpp"
#include "mangled_name.hpp"
#include "ctfe.hpp"   // T2-14: ctfe_eval_const signature (CtfeValue/CtfeError)
#include <logos/compiler/sha256.hpp>
#include <logos/compiler/source_map.hpp>
#include "hir_lower.hpp"
#include <logos/compiler/str_map.hpp>
#include "lazy_fn_map.hpp"
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <format>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <string>
#include <cstdlib>   // strtod — parse_float_literal
#include <bit>
#include <charconv>
#include <cmath>
#include <cerrno>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace logos::compiler::ctfe { struct CtfeValue; }

namespace logos::compiler {

// ADR 0028: why a borrow node exists (lir_schema::expr::BorrowOrigin).
using BorrowOrigin = lir_schema::expr::BorrowOrigin;

// ── Forward declarations of free helpers used in inline class methods ─────
// (Full definitions are in sema.cpp / sema_impl.hpp bottom section.)

// Defined in sema.cpp (non-inline, single definition):
bool types_equal(TypeRef a, TypeRef b) noexcept;
// ⚠ ONE declaration, in `sema.hpp` — this re-declaration used to shadow it with
// a narrower signature, which is how a defaulted second parameter turns into an
// "ambiguous call" at every use site rather than into the default.
std::string type_str(TypeRef t, bool source_form);

// Diagnostic helper: when two types have the same bare struct/enum name but
// different packages (B-mv-02 / B-mv-09), prepend `pkg.` so the user can see
// which is which.  For all other cases (different bare names, no pkg, etc.)
// falls back to plain type_str.  Returns {expected_str, got_str}.
inline std::pair<std::string, std::string>
type_str_pair(TypeRef expected, TypeRef got) {
    if (!expected || !got) return {type_display(expected), type_display(got)};
    auto need_qual = [&](TypeRef a, TypeRef b) -> bool {
        auto ka = TypeRef(a).kind();
        auto kb = TypeRef(b).kind();
        if (ka != kb) return false;
        if (ka == LogosType::Kind::Struct || ka == LogosType::Kind::ZonedStruct) {
            return TypeRef(a).struct_name() == TypeRef(b).struct_name() &&
                   TypeRef(a).pkg_name()    != TypeRef(b).pkg_name();
        }
        if (ka == LogosType::Kind::Enum) {
            return TypeRef(a).enum_name() == TypeRef(b).enum_name() &&
                   TypeRef(a).pkg_name()  != TypeRef(b).pkg_name();
        }
        return false;
    };
    if (!need_qual(expected, got)) return {type_display(expected), type_display(got)};
    auto qualify = [](TypeRef t) {
        std::string r;
        auto pkg = TypeRef(t).pkg_name();
        if (!pkg.empty()) { r.append(pkg); r += '.'; }
        r += type_display(t);
        return r;
    };
    return {qualify(expected), qualify(got)};
}
std::string concrete_struct_name(TypeRef t);
bool types_compatible(TypeRef from, TypeRef to) noexcept;
// The type parameters of the body under check, SemaChecker::cur_fn_tparams_ (null outside one).
const std::vector<std::string>*& rigid_tparams_scope() noexcept;

// The stdlib container `logos.mem.collections.vec.Vec<T>` — the is_box
// idiom (bare name PLUS owner package). Free, not a class member, because one
// of its eleven call sites is the free `types_compatible` in sema.cpp.
// ⚠ RULE 9: the `pkg.empty()` tolerance is UNSEPARATED — the strict twin
// measured identical in every column; it is carried for is_box's stated
// reason (an internal path may strip the package), not because anything
// available justifies it. See PROBES.md 2026-09-10d.
inline bool is_stdlib_vec(TypeRef t) noexcept {
    if (!t) return false;
    auto k = TypeRef(t).kind();
    if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct)
        return false;
    if (TypeRef(t).struct_name() != "Vec") return false;
    auto pkg = TypeRef(t).pkg_name();
    return pkg.empty() || pkg == "logos.mem.collections.vec";
}

// Inline (defined below, after class, so visible in all TUs):
inline bool is_integer_kind(LogosType::Kind k) noexcept;
inline int64_t parse_int_literal(std::string_view sv) noexcept;
inline std::optional<int64_t> get_intlit_value(lir_view::ExprRef e) noexcept;
inline bool intlit_fits(int64_t v, LogosType::Kind k) noexcept;
inline bool can_widen_int(LogosType::Kind from, LogosType::Kind to) noexcept;

// Aliases used throughout SemaChecker method implementations.
// Placed here so all sema_*.cpp files get them automatically.
namespace sema_detail {
    namespace la = logos::compiler::ast;
    using writ::TinyMapView;
    using writ::ArrayView;
    using writ::StringView;
    using writ::AnyVal;
    using writ::MemHolder;
}

// `mut x` in a pattern (IS_MUT without IS_REF; `ref mut` is another mode) binds
// BY VALUE, mutable. THE ONE READER — every pattern binder's SLet AND define
// asks it, at the match/if-let/while-let/for doors (sema_stmt.cpp) and at the
// fn-param and closure-param doors (sema_decl.cpp / sema_expr.cpp).
// `patmutoff` = the control twin.
inline bool pat_byval_mut(writ::TinyMapView n) {
    auto flag = [&](const ast::Key& k) {
        return n.has_key(k) && n.get(k.code).is_value() &&
               n.get(k.code).as_value<uint8_t>() != 0;
    };
    return !logos::probe::on("patmutoff") &&
           flag(ast::IS_MUT) && !flag(ast::IS_REF);
}

// M5 step 3b: snapshot of all collect()-mutated symbol tables + the
// "already collected" holder set. Held by SemaCacheImpl across the
// 5+ sema_lower invocations per compile session. Defined in
// sema_impl.hpp where SemaChecker's private nested types are visible;
// friended so the fields below can spell `SemaChecker::SemaStructInfo`
// etc. directly. PIMPL-style: SemaChecker exposes only take/install
// methods, never the field types.
class SemaCheckerSnapshot;
namespace sema_persist { struct ArchiveSema; }

// Stage E: the LProgram::MetaprogHandler / MetaprogTarget structs were deleted
// (those tables now live as Writ mirror views — MetaprogHandlerView /
// MetaprogTargetView). Sema still needs transient C++ staging buffers while
// collecting handlers/targets (no LProgram host handy at collection time); the
// views are direct-built at the move-into-prog point. These PODs are
// sema-internal scaffolding, not part of LProgram.
// UnitGraph §1.4: def_ast_idx/def_source_file record WHERE the hook is defined.
// Both are in hand at the collect site; without them a Trigger edge has a
// consumer and no provider.
struct MetaprogHandlerStage { std::string trigger; std::string hook_fn;
                              int64_t def_ast_idx = -1; std::string def_source_file;
                              // `#[metaprog_handler("derive_eq", "logos.lang.cmp::Eq")]`: the
                              // trait (impl-registry identity) every target of this handler
                              // gains — a capability being synthesized is not absent (#723).
                              std::string implements;
                              // `attributes(rel)`: the helper attributes its target's
                              // fields may carry, as a Rust derive's `attributes(..)`.
                              std::vector<std::string> helpers = {}; };
struct MetaprogTargetStage  { size_t ast_idx; uint32_t item_offset; std::string trigger;
                              std::string target_name; std::string home = {}; };

class SemaChecker {
public:
    friend class SemaCheckerSnapshot;
    friend struct SemaPersistAccess;
    void sema_persist_check_(const SemaCheckerSnapshot& snap, TypePool& pool,
                             const std::vector<writ::Writ>& asts);
    // ADR 0045 R4c: the producer persists its packages' tables; a consumer
    // installs them for the binary ASTs they cover instead of collecting them.
    void persist_produce_(const std::vector<writ::Writ>& asts, lir::LProgram& prog);
    void persist_install_(const std::vector<writ::Writ>& asts, lir::LProgram& prog);
    // ADR 0045 R4d: an armed producer records each own AST's LIR contribution
    // (lir_capture_*); a consumer splices it for a binary AST instead of
    // lowering it (lir_install_, false = lower it). LOGOS_LIR_PERSIST=0: lower.
    struct LirOut;
    std::shared_ptr<LirOut> lir_out_;
    std::unordered_map<const void*, std::shared_ptr<writ::DeepCopyState>> lir_in_;
    std::unordered_set<std::string> lir_installed_wkeys_;
    std::unordered_set<uint64_t> lir_installed_slots_;   // CFG slot uids read from an archive
    std::unordered_set<const writ::MemHolder*> lir_covered_;   // the ASTs persist_install_ installed
    LirOut& lir_out_doc_(lir::LProgram& prog);
    uint32_t lir_type_rid_(lir::LProgram& prog, TypeRef t);   // R5j: its TYPE_RID in this archive
    void lir_capture_begin_(lir::LProgram& prog);
    void lir_capture_end_(lir::LProgram& prog);
    std::string lir_finish_(lir::LProgram& prog);
    bool lir_install_(lir::LProgram& prog);
    writ::DeepCopyState& lir_in_for_(const sema_persist::ArchiveSema& a, lir::LProgram& prog);
    void persist_dump_(const std::vector<writ::Writ>& asts);
    static bool node_key_parse_(std::string_view k, const writ::MemHolder*& h, const uint8_t*& node,
                                std::string_view& sfx);

    lir::LProgram run(const std::vector<writ::Writ>& asts,
                      const std::vector<std::string>& filenames,
                      const std::vector<bool>& from_binary = {});

    // M5: move-out all collect-mutated tables + the cached holder set
    // into an opaque snapshot. Called at the end of run() when cache is
    // bound; the cache stores the result and feeds it back via
    // install_snapshot on the next sema_lower invocation.
    std::unique_ptr<SemaCheckerSnapshot> take_snapshot(bool whole = false);
    // M5: move-in the snapshot — replaces this checker's symbol tables
    // wholesale. Called at start of run() when cache is bound and
    // already has a snapshot from a prior invocation.
    void install_snapshot(std::unique_ptr<SemaCheckerSnapshot> snap);

    void set_metaprog_options(bool mode, size_t entry_ast_idx) {
        metaprog_mode_ = mode;
        metaprog_entry_ast_idx_ = entry_ast_idx;
    }
    // Skeleton-skip gate: names already compiled into a linked archive's .o.
    // A from_binary fn whose symbol is here has its body in that .o, so sema
    // skips lowering it and the linker resolves the symbol (codegen
    // forward-declares it — same predicate as mlir_gen's is_binary_skip).
    void set_binary_symbols(const logos::compiler::SharedStrSet* s) { binary_symbols_ = s; }
    void set_opt_level(int o) { opt_level_ = o; }
    // G156-1: dependency-archive nominal decls (pkg,name) for the ambiguity universe.
    void set_metaprog_keep_fns(std::vector<std::string> names) {
        metaprog_keep_fns_ = std::move(names);
    }
    // M5: bind to a cache shared across multiple sema_lower invocations.
    // When set, run() seeds prog.type_pool from cache->shared_pool() instead
    // of allocating a fresh pool, so cached TypeRefs (Step 3+) stay valid.
    void set_cache(SemaCache* c) { cache_ = c; }
    // ADR 0059 R1c: this checker after run(), for a metaprogram's type queries (SemaResolver).
    // Its pool and program are `scratch`'s, and it borrows the tables run() handed to the cache
    // until mp_return_tables_ (the next run() on that cache, or the resolver's end).
    void mp_bind_round_(lir::LProgram& scratch);
    void mp_return_tables_();
    std::unique_ptr<SemaCheckerSnapshot> mp_lent_shell_;
    std::array<size_t, 2> mp_load_marks_{};   // funcs_ / generic_funcs_ load_mark at mp_bind_round_
    bool mp_round_bound_ = false;
    void mp_unload_round_();
    bool mp_kept_ = false;        // kept as a SemaResolver after run()
    bool mp_kept_whole_ = false;  // ...from a final run: its snapshot is whole, mp_return_tables_ filters it
    // `node` resolved in the scope of `file` (null: the root scope), `tparams` as type variables.
    template <class F> auto mp_query_(const writ::MemHolder* node_holder, const writ::MemHolder* file,
                                      const std::vector<std::string>& tparams, const lir_view::ObjectMapRef* lang,
                                      std::vector<std::string>& errs, F&& f);
    TypeRef mp_type_at_(writ::TinyMapView node, const writ::MemHolder* file, const std::vector<std::string>& tparams,
                        const lir_view::ObjectMapRef* lang, std::vector<std::string>& errs);
    std::string mp_trait_at_(std::string_view path, const writ::MemHolder* file, std::vector<std::string>& errs,
                             size_t* arity = nullptr);
    std::string mp_item_at_(writ::TinyMapView node, const writ::MemHolder* file, bool value, std::vector<std::string>& errs);
    std::vector<SourceRelRec> mp_source_rels_(TypeRef site, std::vector<std::string>& errs, std::vector<std::string>& refused);
    bool mp_container_decl_(const std::string& key, ContainerDeclRec& out, std::vector<std::string>& errs);
    bool mp_fn_sig_(const std::string& path, TypeRef self, FnSigRec& out, std::vector<std::string>& errs);
    TypeRef qualified_slot_type_(writ::TinyMapView node, std::string* pkg = nullptr, std::string* name = nullptr);
    // M6.1: when > 0, collect() and lower_program() skip asts[0..idx).
    // Their state is expected to be in the cache (which must be in
    // metaprog_delta mode — see SemaCache).
    void set_delta_start_idx(size_t idx) { delta_start_idx_ = idx; }
    // Phase 6 (multi-arena IR) item-level lazy: per-AST flag. Lifetime-
    // borrowed; caller (sema_lower) keeps the vector alive across run().
    // Null or empty → all asts treated as non-lazy (back-compat).
    void set_is_lazy(const std::vector<bool>* v) { is_lazy_ = v; }
    // Module system: per-AST owning-module id (mangle key). Parallel to
    // from_binary_/is_lazy_. Lifetime-borrowed; caller (sema_lower) keeps
    // the vector alive across run(). Null/empty or a per-index empty string
    // → no module-qualified mangling for that AST (plain user program).
    void set_module_ids(const std::vector<std::string>* v) { module_ids_ = v; }
    // UnitGraph §1.2: per-AST compile-unit key, parallel to filenames_. Set by
    // the EMITTER for a generated doc; empty for an ordinary source file, which
    // then keys on its own path. Lifetime-borrowed like the others.
    void set_ast_unit_key(const std::vector<std::string>* v) { ast_unit_key_ = v; }
    void set_ast_home(const std::vector<std::string>* v) { ast_home_ = v; }
    void set_module_name_to_id(const std::unordered_map<std::string, std::string>* m) { module_name_to_id_ = m; }
    // A free fn of the current AST that a metaprog handler or a kept callee
    // calls, directly or through other such fns: its body runs at compile time
    // (a proc-macro crate's helpers are compiled too), so it is never stubbed.
    // `method`: any method of an AST that holds a handler or a keep.
    bool fn_in_metaprog_reach_(std::string_view name, bool method = false);
    struct MetaprogReach { StrSet fns; bool methods = false; };
    bool fn_is_metaprog_keep(std::string_view name) const {
        // metacall_sites store the raw callee token (bare base name);
        // compare against the bare form of `name` (which may carry
        // `pkg$base__f__sig` mangling at this point).
        auto base = bare_fn_name(name);
        for (const auto& n : metaprog_keep_fns_) if (n == base) return true;
        return false;
    }

private:
    // ── Type pool and primitives ─────────────────────────────────

    // Bound to the TypePool living inside the LProgram constructed in run()
    // so eager mirror emits, type interning, and downstream stages share a
    // single arena identity (no late std::move out of the SemaChecker).
    TypePool* pool_ = nullptr;

    // prims_[int(Kind)] for primitive kinds.  TypeVar is not a primitive.
    // Size covers every Kind value (uses the LAST enumerator).
    std::array<TypeRef, int(LogosType::Kind::Str) + 1> prims_{};

    void init_primitives();

    TypeRef prim(LogosType::Kind k)  { return prims_[int(k)]; }
    TypeRef void_t()    { return prim(LogosType::Kind::Void); }
    TypeRef i32_t()     { return prim(LogosType::Kind::I32); }
    TypeRef bool_t()    { return prim(LogosType::Kind::Bool); }
    TypeRef u8_t()      { return prim(LogosType::Kind::U8); }
    TypeRef bytes_slice_t() { return make_slice_type(u8_t()); }   // `&[u8]`
    TypeRef str_t()     { return str_type_of(*pool_); }   // bare `str`
    // `&str` (`&'lt str`): the string slice, its own type — not `&[u8]`.
    TypeRef make_str_type(std::string lt = {}) { return ref_to(*pool_, false, str_t(), std::move(lt)); }
    // Two byte-unit slices of ONE identity — both `&str` or both `&[u8]` —
    // whose `==` / `<` lower to the byte-wise str_eq / str_cmp.
    static bool bytes_slice_pair_(TypeRef a, TypeRef b) {
        auto unit = [](TypeRef t) -> int {
            if (!slice_ref_pointee_of(t)) return 0;
            return is_str_type(t) ? 1 : is_byte_elem(seq_elem_of(t)) ? 2 : 0;
        };
        return unit(a) != 0 && unit(a) == unit(b);
    }
    // A bare unsized `str` / `[T]` (an alias names one) in a VALUE position —
    // itself, or a tuple / array element (not behind a reference, pointer or
    // generic argument): rustc E0277. Returns that unsized type, or null.
    static TypeRef bare_unsized_slice_value(TypeRef t) {
        if (!t) return nullptr;
        TypeRef tr(t);
        if (is_len_pointee(tr)) return t;
        if (tr.kind() == LogosType::Kind::Array) return bare_unsized_slice_value(tr.elem());
        if (tr.kind() == LogosType::Kind::Tuple)
            for (auto e : tr.tuple_elems()) if (TypeRef u = bare_unsized_slice_value(e)) return u;
        return nullptr;
    }
    // `t` is `!Sized` (Rust): `str` / `[T]`, a bare `dyn`, or a tuple whose LAST
    // element is — the only element that may be unsized.
    static bool type_is_unsized(TypeRef t) {
        if (!t) return false;
        TypeRef tr(t);
        if (is_len_pointee(tr) || tr.kind() == LogosType::Kind::UnsizedDyn) return true;
        if (tr.kind() != LogosType::Kind::Tuple) return false;
        auto es = tr.tuple_elems();
        return !es.empty() && type_is_unsized(es.back());
    }
    // What to take instead of the unsized `u`: `&str` for `str`, else `&[T]`.
    static std::string unsized_slice_ref_hint(TypeRef u) {
        return is_str_type(u) ? std::string("&str") : "&" + type_str(u);
    }
    // `t` is a string slice: `&str` / `&mut str` / `*const str`, or bare unsized `str`.
    TypeRef usize_t()   { return prim(LogosType::Kind::Usize); }
    TypeRef isize_t()   { return prim(LogosType::Kind::Isize); }
    TypeRef intlit_t()  { return prim(LogosType::Kind::IntLit); }
    TypeRef error_t()   { return prim(LogosType::Kind::Error); }
    TypeRef never_t()   { return prim(LogosType::Kind::Never); }
    TypeRef inferred_t(){ return prim(LogosType::Kind::InferredType); }

    // Single point of truth for the target's pointer size. Logos ships
    // 64-bit only today; if we ever target 32-bit, change this constant
    // and every Usize/Isize-sensitive site downstream will pick it up via
    // `target_pointer_bits()` rather than hardcoded U64/I64.
    static constexpr int target_pointer_bits() { return 64; }
    LogosType::Kind usize_underlying() const {
        return target_pointer_bits() == 32 ? LogosType::Kind::U32
                                            : LogosType::Kind::U64;
    }
    LogosType::Kind isize_underlying() const {
        return target_pointer_bits() == 32 ? LogosType::Kind::I32
                                            : LogosType::Kind::I64;
    }

    TypeRef make_ptr(bool mut, TypeRef pointee, bool zoned = false) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Ptr;
        t.mut_ptr = mut; t.pointee = pointee;
        // F3 (ref-repr-design §6/§8): `*zoned T` — a zoned pointer. Stored in the
        // free-for-Ptr const_val (bit 0), so it interns distinctly, serializes,
        // and equality-checks via the existing const_val plumbing (no MUT_PTR-style
        // per-site threading; sidesteps the P2-11 serialization trap). Deref/assign
        // of a `*zoned T` runs the zoned_enum_* (or RelOffset) storage↔compute bridge.
        if (zoned) t.const_val = 1;
        return pool_->alloc(t);
    }
    TypeRef make_ref(bool mut, TypeRef pointee, std::string lifetime = "") {
        // Phase 1B-11 canonicalisation: `&UnsizedSlice<T>` ↔ `Slice<T>`
        // and `&UnsizedDyn<Trait>` ↔ `TraitObject<Trait>` — done at
        // resolve_type (sema.cpp:3098) for explicit `&Type` syntax;
        // also done here so implicit `&self` for impl-on-str (Self =
        // UnsizedSlice<u8>) and impl-on-dyn collapse to the canonical
        // fat-ptr kind. Without this, param0 mangling diverges between
        // `&self` and `other: &Self` for the same impl (CP-cm-08b).
        // `&mut self` on `impl … for [T]` is a MUTABLE slice (it was built
        // shared, so the method's writes were invisible to the borrow checker).
        return ref_to(*pool_, mut, pointee, std::move(lifetime));
    }
    TypeRef make_array(TypeRef elem, uint64_t n, std::string_view symbolic = "") {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Array;
        t.elem = elem; t.arr_size = n;
        t.arr_size_var = std::string(symbolic);
        return pool_->alloc(std::move(t));
    }
    // Resolve a struct/datatype/enum's home package by name. Used by the
    // helpers below to auto-fill pkg_name when the caller doesn't supply it,
    // so types built away from a find_*_by_name call site still hash with
    // package identity in compute_type_uid.
    std::string resolve_struct_pkg_(std::string_view name) {
        auto [spkg, si] = find_struct_by_name(name);
        if (si) return spkg;
        auto [dpkg, di] = find_datatype_by_name(name);
        if (di) return dpkg;
        return {};
    }
    std::string resolve_enum_pkg_(std::string_view name) {
        auto [epkg, ei] = find_enum_by_name(name);
        if (ei) return epkg;
        return {};
    }
    // ── Compiler-SYNTHESISED types: the package is FIXED, never resolved ──────
    // task #102, the root under #99. resolve_struct_pkg_/resolve_enum_pkg_ go
    // through lookup_qualified_, whose FIRST tier is sema_key(cur_package_,name)
    // — the package of the MODULE BEING COMPILED, ahead of every import. So when
    // the compiler synthesised one of ITS OWN internal types inside a module
    // that happened to declare a homonym, the synthesised type was handed the
    // USER's package and BECAME the user's type: types_compatible then correctly
    // found the two equal (it does compare pkg_name) and the wrong lowering
    // followed with NO diagnostic — measured, a 4-line `struct WritStatic` +
    // `pub const SHAPE: WritStatic = @{...}` compiled rc 0 and ran to exit 2.
    //
    // The synth_* constructors below consult THIS table and never the
    // declaration tables, so the fallback to a user package is IMPOSSIBLE rather
    // than unlikely. The owner package is read from each declaration's `package`
    // LINE, never from its directory (the #99 brief got five of nine wrong that
    // way). A name ABSENT from the table is compiler-owned and its package is
    // EMPTY — which is exactly what is_anyval's `pkg.empty()` discriminator
    // already assumes and, before this, could not enforce: `AnyVal`, `WritArr`
    // and `WritMap` are declared in no .logos anywhere.
    //
    // ⚠ `Ident` is declared TWICE — stdlib/mem/core/compiler/tokens/tokens.logos
    // (logos.std.compiler.tokens) and stdlib/mem/core/compiler/metaprog/ast.logos
    // (logos.std.compiler.metaprog). Both live synthesis sites are the QUOTE
    // path, whose `IdentSpan.ptr` is declared `*const Ident` in metaprog's
    // emitter.logos, so metaprog is the one they mean. The two layouts are
    // byte-identical today (tokens.logos says so in a comment); that
    // coincidence is NOT the reason for the choice and must not become one.
    //
    // ⚠ AN EARLIER DRAFT OF THIS COMMENT SAID "a module importing both measured
    // green either way". THAT WAS FALSE, and it is corrected here rather than
    // softened: one import ORDER was measured and the result generalised to
    // both. Measured properly (task #105), the orders differ —
    //   `use logos.std.compiler.tokens;` BEFORE `use …metaprog;`  -> rc 1,
    //       `quote_expr!: '#foo' — expected Ident or ExprBlob`
    //   metaprog first, or tokens absent                          -> rc 0, and
    //       the antiquoted value flows (run exit 37)
    // The metaprog choice below is still the right one and is unaffected. What
    // is affected is the claim: a fact asserted in a comment that the tree
    // contradicts is worse than no comment, because the next reader spends the
    // measurement it saved them and then some.
    static std::string_view synth_owner_pkg_(std::string_view name) {
        struct SynthOwner { std::string_view name, pkg; };
        // Not a bare-name lookup KEY: the name here is a compile-time literal
        // written by the compiler at the synthesis site, and the value is the
        // qualification. This table is what makes those sites qualified.
        static constexpr SynthOwner tbl[] = {
            // stdlib/mem/core/compiler/metaprog/ast.logos, emitter.logos
            {"Type",          "logos.std.compiler.metaprog"},
            {"ExprBlob",      "logos.std.compiler.metaprog"},
            {"Ident",         "logos.std.compiler.metaprog"},
            {"QuoteItemBlob", "logos.std.compiler.metaprog"},
            {"IdentSpan",     "logos.std.compiler.metaprog"},
            // stdlib/lang/writ/*
            {"WritStatic",    "logos.lang.writ.wstatic"},
            {"Wu6",           "logos.lang.writ.wmap"},
            {"WSchemaH",      "logos.lang.writ.wmap"},
            {"WSlot",         "logos.lang.writ.wmap"},   // ADR 0065 W3: a schema field's slot
            {"WMap",          "logos.lang.writ.wmap"},
            {"WAny",          "logos.lang.writ.anyval"},
            {"Writ",          "logos.lang.writ.container"},
            {"WritZone",      "logos.lang.writ.allocator"},
            // stdlib/mem/core/collections/vec/vec.logos. Every
            // make_synth_generic_struct("Vec", …) in sema_expr.cpp means THIS
            // type; without the row a module declaring its own `Vec` got the
            // compiler's synthesised type handed the USER's package (#102's
            // root). See PROBES.md 2026-09-10d.
            {"Vec",           "logos.mem.collections.vec"},
            // compiler-owned, declared nowhere: AnyVal, WritArr, WritMap —
            // deliberately ABSENT, so they get the empty package.
        };
        for (const auto& e : tbl) if (e.name == name) return e.pkg;
        return {};
    }
    TypeRef make_synth_struct(std::string_view name) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Struct; t.struct_name = name;
        t.pkg_name = std::string(synth_owner_pkg_(name));
        return pool_->alloc(std::move(t));
    }
    // ADR 0060 D7: a `Type` value views T's document; mono substitutes T, mlir-gen emits the document.
    lir::LExprPtr type_value_(TypeRef t) {
        return builder().call("__type_value_of__", std::vector<TypeRef>{t}, {}, make_synth_struct("Type"));
    }
    TypeRef make_synth_datatype(std::string_view name) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::ZonedStruct; t.struct_name = std::string(name);
        t.pkg_name = std::string(synth_owner_pkg_(name));
        return pool_->alloc(std::move(t));
    }
    TypeRef make_synth_enum(std::string_view name) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Enum; t.enum_name = name;
        t.pkg_name = std::string(synth_owner_pkg_(name));
        return pool_->alloc(std::move(t));
    }
    TypeRef make_synth_generic_struct(std::string_view name,
                                      std::vector<TypeRef> args,
                                      std::vector<std::string> lt_args = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Struct;
        t.struct_name   = std::string(name);
        t.type_args     = std::move(args);
        t.lifetime_args = std::move(lt_args);
        t.pkg_name = std::string(synth_owner_pkg_(name));
        return pool_->alloc(std::move(t));
    }
    TypeRef make_struct_type(std::string_view name, std::string_view pkg = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Struct; t.struct_name = name;
        if (!pkg.empty()) t.pkg_name = std::string(pkg);
        else if (auto rp = resolve_struct_pkg_(name); !rp.empty()) t.pkg_name = std::move(rp);
        return pool_->alloc(std::move(t));
    }
    TypeRef make_datatype_type(std::string_view name, std::string_view pkg = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::ZonedStruct; t.struct_name = std::string(name);
        if (!pkg.empty()) t.pkg_name = std::string(pkg);
        else if (auto rp = resolve_struct_pkg_(name); !rp.empty()) t.pkg_name = std::move(rp);
        return pool_->alloc(std::move(t));
    }
    TypeRef make_generic_datatype(std::string_view name,
                                   std::vector<TypeRef> args,
                                   std::vector<std::string> lt_args = {},
                                   std::string_view pkg = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::ZonedStruct;
        t.struct_name   = std::string(name);
        t.type_args     = std::move(args);
        t.lifetime_args = std::move(lt_args);
        if (!pkg.empty()) t.pkg_name = std::string(pkg);
        else if (auto rp = resolve_struct_pkg_(name); !rp.empty()) t.pkg_name = std::move(rp);
        return pool_->alloc(std::move(t));
    }
    TypeRef make_generic_struct(std::string_view name,
                                 std::vector<TypeRef> args,
                                 std::vector<std::string> lt_args = {},
                                 std::string_view pkg = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Struct;
        t.struct_name   = std::string(name);
        t.type_args     = std::move(args);
        t.lifetime_args = std::move(lt_args);
        if (!pkg.empty()) t.pkg_name = std::string(pkg);
        else if (auto rp = resolve_struct_pkg_(name); !rp.empty()) t.pkg_name = std::move(rp);
        return pool_->alloc(std::move(t));
    }
    TypeRef make_enum_type(std::string_view name, std::string_view pkg = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Enum; t.enum_name = name;
        if (!pkg.empty()) t.pkg_name = std::string(pkg);
        else if (auto rp = resolve_enum_pkg_(name); !rp.empty()) t.pkg_name = std::move(rp);
        return pool_->alloc(std::move(t));
    }
    TypeRef make_generic_enum(std::string_view name,
                               std::vector<TypeRef> args,
                               std::vector<std::string> lt_args = {},
                               std::string_view pkg = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Enum;
        t.enum_name = std::string(name);
        t.type_args = std::move(args);
        t.lifetime_args = std::move(lt_args);
        if (!pkg.empty()) t.pkg_name = std::string(pkg);
        else if (auto rp = resolve_enum_pkg_(name); !rp.empty()) t.pkg_name = std::move(rp);
        return pool_->alloc(std::move(t));
    }
    // `t` (a literal of the self type, regions inferred) with the impl self
    // type's lifetime arguments: a literal spelled `Self` IS Self.
    TypeRef with_self_regions_(TypeRef t, TypeRef self) {
        if (!t || !self || TypeRef(t).kind() != TypeRef(self).kind() ||
            TypeRef(self).lifetime_args().empty())
            return t;
        if (TypeRef(t).kind() == LogosType::Kind::Enum && TypeRef(t).enum_name() == TypeRef(self).enum_name())
            return make_generic_enum(TypeRef(t).enum_name(), TypeRef(t).type_args(), TypeRef(self).lifetime_args(),
                                     TypeRef(t).pkg_name());
        if (TypeRef(t).kind() == LogosType::Kind::Struct && TypeRef(t).struct_name() == TypeRef(self).struct_name())
            return make_generic_struct(TypeRef(t).struct_name(), TypeRef(t).type_args(), TypeRef(self).lifetime_args(),
                                       TypeRef(t).pkg_name());
        return t;
    }
    TypeRef make_tuple_type(std::vector<TypeRef> elems) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Tuple;
        t.tuple_elems = std::move(elems);
        return pool_->alloc(std::move(t));
    }
    // ── THE ELISION ENGINE — MINT AND UNIFY (probes ltmintunify/ltmintsubst) ──
    // See src/compiler/PROBES.md 2026-08-31 (the minting round) and the
    // `lt_is_minted` comment in outlives.hpp. Minted names are LOCAL to the fn
    // being lowered; they are never written back into SemaFuncInfo, so a callee
    // signature read at a call site is unchanged by this.
    unsigned lt_mint_n_ = 0;
    std::vector<std::string> minted_lts_;   // this signature's minted regions
    std::string mint_lt_() {
        return std::string("'%") + std::to_string(++lt_mint_n_);
    }
    // The E0106 walks shared by every declaration site that carries a
    // signature: fn, fn-pointer type, Fn-family bound, impl assoc type.
    // WRITTEN elision only — read off the AST, so a substituted `Item := &T`
    // is never mistaken for an elision the user wrote. A fn-pointer type and
    // a `dyn`/`impl Fn(..) -> ..` sugar open their OWN elision scope: stop.
    bool ast_elided_ref_(writ::TinyMapView n, int d = 0) {
        using namespace sema_detail;
        if (n.is_null() || d > 24) return false;
        auto c = code_of(n);
        if (c == la::FN_PTR_TYPE) return false;
        if ((c == la::DYN_TYPE || c == la::IMPL_TYPE) &&
            (n.has_key(la::PARAMS) || n.has_key(la::RET_TYPE))) return false;
        if ((c == la::REF_TYPE || c == la::MUT_REF_TYPE) &&
            (!n.has_key(la::LIFETIME) || n.get(la::LIFETIME.code).is_null()))
            return true;
        // `&[T]` / `&mut [T]` is a SLICE_TYPE, a borrow as `&T` is (a raw
        // `*const [T]` carries RAW_PTR and borrows nothing). ADR 0028 O4's own
        // example, `-> Vec<&[u8]>`, went unrefused for want of this arm.
        if (c == la::SLICE_TYPE && !n.has_key(la::RAW_PTR) &&
            (!n.has_key(la::LIFETIME) || n.get(la::LIFETIME.code).is_null()))
            return true;
        for (auto key : {la::POINTEE.code, la::TYPE.code}) {
            if (!n.has_key(key)) continue;
            writ::AnyVal v = n.get(key);
            if (!v.is_null() && ast_elided_ref_(map_of(v), d + 1)) return true;
        }
        if (n.has_key(la::ITEMS)) {
            writ::AnyVal iv = n.get(la::ITEMS.code);
            if (!iv.is_null()) {
                auto items = arr_of(iv);
                for (uint64_t i = 0; i < items.size(); ++i) {
                    writ::AnyVal e = items.get(i);
                    if (!e.is_null() && ast_elided_ref_(map_of(e), d + 1)) return true;
                }
            }
        }
        return false;
    }
    // One entry per lifetime POSITION of `t`: a written name as itself, every
    // elided slot (`&`, `'_`, a missing ADT lifetime arg) as a fresh one. The
    // elision rules count DISTINCT lifetimes — `fn(&'a T, &'a T) -> &T` has one.
    void lt_names_(TypeRef t, std::vector<std::string>& out, int d = 0) {
        if (!t || d > 24) return;
        using K = LogosType::Kind;
        auto slot = [&](std::string_view lt) {
            if (lt.empty() || lt == "'_" || lt == "_") out.push_back("\x01" + std::to_string(out.size()));
            else out.push_back(std::string(lt));
        };
        auto k = t.kind();
        if (k == K::Ref || k == K::MutRef) slot(t.lifetime());
        // A SLICE IS A BORROW AND SO IS A LIFETIME POSITION. `str` and `&[T]`
        // are fat pointers into someone else's storage — Rust writes them
        // `&'a str` / `&'a [T]` and counts them for elision. Counting only
        // `Ref`/`MutRef` let `fn f(arena: &Writ, s: str) -> str` look like it
        // had ONE input region, so rule 2 fired and silently picked the wrong
        // source instead of asking for an annotation.
        // An OWNING trait object (`Box<dyn Tr>`) is no borrow: its object
        // lifetime defaults to 'static and it is no elision position.
        else if (t.fat_borrow())
            slot(t.lifetime());
        else if (k == K::Struct || k == K::ZonedStruct || k == K::Enum) {
            auto wr = t.lifetime_args();
            size_t n = std::max(decl_lt_arity_(t), wr.size());
            for (size_t i = 0; i < n; ++i) slot(i < wr.size() ? std::string_view(wr[i]) : std::string_view{});
        }
        // R5b: `*const [T]` is `Ptr([T])`, a raw pointer: the slice behind it is no borrow (its element may hold one).
        if (TypeRef sp = k == K::Ptr ? slice_pointee_of(t) : TypeRef{}) {
            lt_names_(sp.elem(), out, d + 1);
            return;
        }
        if (t.pointee()) lt_names_(t.pointee(), out, d + 1);
        if (t.elem())    lt_names_(t.elem(), out, d + 1);
        for (auto a : t.type_args())   lt_names_(a, out, d + 1);
        for (auto e : t.tuple_elems()) lt_names_(e, out, d + 1);
    }
    size_t distinct_input_lts_(const std::vector<TypeRef>& params) {
        std::vector<std::string> names;
        for (auto p : params) lt_names_(p, names);
        return std::set<std::string>(names.begin(), names.end()).size();
    }
    // E0195: the EARLY-BOUND binders of a method — those an outlives clause or a
    // `T: 'x` bound mentions. (rustc's other early-bound cause, a binder absent
    // from every input type, is not counted; the count is symmetric either way.)
    size_t early_bound_lts_(const std::vector<std::string>& binders,
                            const std::vector<std::pair<std::string, std::string>>& outlives,
                            const std::vector<TypeParam>& tps) {
        size_t n = 0;
        for (auto& b : binders) {
            bool early = false;
            for (auto& [l, s] : outlives) if (l == b || s == b) early = true;
            for (auto& tp : tps) for (auto& o : tp.lifetime_outlives) if (o == b) early = true;
            n += early;
        }
        return n;
    }
    // A trait DEFAULT method is lowered under each impl; its binders shadow the
    // TRAIT's, not the impl's. Null = the enclosing impl's binders.
    const std::vector<std::string>* shadow_scope_ = nullptr;
    void check_deferred_lt_arity_();
    void check_output_elision_(TypeRef ret_type, writ::TinyMapView ret_ast,
                               const std::vector<TypeRef>& ptypes, bool has_self_ref);
    size_t decl_lt_arity_(TypeRef t) {
        using K = LogosType::Kind;
        if (t.kind() == K::Enum) {
            auto [p, ei] = enum_of(t);
            (void)p; return ei ? ei->lifetime_params.size() : 0;
        }
        auto [sp, si] = struct_of(t);
        (void)sp;
        if (si) return si->lifetime_params.size();
        auto [dp, di] = datatype_of(t);
        (void)dp;
        return di ? di->lifetime_params.size() : 0;
    }
    // Give every ELIDED lifetime slot in `t` a fresh name; `out` collects every
    // region met, minted or written, in signature order (the elision rules
    // count those). When `fixed` is non-empty every elided slot takes THAT name
    // instead — elision rule 1/3's unification, the half `ltmintfresh` lacked.
    // `impl Foo<'_>` IS `impl<'x> Foo<'x>`: each header `'_` is an anonymous IMPL binder,
    // named `'__anonN` so collect_impl and lower_impl_block agree. PROBES.md 2026-09-13b.
    TypeRef name_impl_anon_lts_(TypeRef t, int& n) {
        if (!t) return t;
        using K = LogosType::Kind;
        auto anon = [](std::string_view l) { return l == "'_" || l == "_"; };
        switch (t.kind()) {
        case K::Ref:
        case K::MutRef: {
            std::string l(t.lifetime());
            TypeRef p = name_impl_anon_lts_(t.pointee(), n);
            bool ch = (p != t.pointee());
            // A reference ELIDED in the header (`impl Ord for &i32`) is the same
            // anonymous impl binder as a written `'_`: ONE region for every `Self`.
            if (anon(l) || l.empty()) { l = "'__anon" + std::to_string(n++); ch = true; }
            return ch ? make_ref(t.kind() == K::MutRef, p, l) : t;
        }
        case K::Struct:
        case K::ZonedStruct:
        case K::Enum: {
            std::vector<std::string> ls = t.lifetime_args();
            bool ch = false;
            for (auto& l : ls)
                if (anon(l)) { l = "'__anon" + std::to_string(n++); ch = true; }
            std::vector<TypeRef> as;
            for (auto a : t.type_args()) { auto na = name_impl_anon_lts_(a, n); ch |= (na != a); as.push_back(na); }
            if (!ch) return t;
            if (t.kind() == K::Enum)
                return make_generic_enum(t.enum_name(), std::move(as), std::move(ls), t.pkg_name());
            if (t.kind() == K::ZonedStruct)
                return make_generic_datatype(t.struct_name(), std::move(as), std::move(ls), t.pkg_name());
            return make_generic_struct(t.struct_name(), std::move(as), std::move(ls), t.pkg_name());
        }
        default:
            return t;
        }
    }
    // Elided (minted) regions renamed `'1`, `'2`, … in first-seen order over
    // one shared map, so two distinct elided regions stop printing alike
    // (`expected &i64, got &i64`) — rustc's own spelling for them.
    TypeRef number_minted_lts_(TypeRef t, std::unordered_map<std::string, std::string>& nm, int d = 0) {
        if (!t || d > 24) return t;
        using K = LogosType::Kind;
        auto num = [&](const std::string& l) -> std::string {
            if (!lt_is_minted(l)) return l;
            auto it = nm.find(l);
            if (it != nm.end()) return it->second;
            std::string n = "'" + std::to_string(nm.size() + 1);
            nm.emplace(l, n);
            return n;
        };
        switch (t.kind()) {
        case K::Ref:
        case K::MutRef: {
            std::string l = num(std::string(t.lifetime()));
            return make_ref(t.kind() == K::MutRef, number_minted_lts_(t.pointee(), nm, d + 1), l);
        }
        case K::Struct:
        case K::ZonedStruct:
        case K::Enum: {
            std::vector<std::string> ls = t.lifetime_args();
            for (auto& l : ls) l = num(l);
            std::vector<TypeRef> as;
            for (auto a : t.type_args()) as.push_back(number_minted_lts_(a, nm, d + 1));
            if (t.kind() == K::Enum)
                return make_generic_enum(t.enum_name(), std::move(as), std::move(ls), t.pkg_name());
            if (t.kind() == K::ZonedStruct)
                return make_generic_datatype(t.struct_name(), std::move(as), std::move(ls));
            return make_generic_struct(t.struct_name(), std::move(as), std::move(ls), t.pkg_name());
        }
        default:
            return t;
        }
    }
    TypeRef number_impl_anon_lts_(TypeRef t, int d = 0) {
        if (!t || d > 24) return t;
        using K = LogosType::Kind;
        auto num = [](const std::string& l) {
            return lt_is_impl_anon(l) ? "'_#" + std::to_string(std::stoi(l.substr(7)) + 1) : l;
        };
        switch (t.kind()) {
        case K::Ref:
        case K::MutRef:
            return make_ref(t.kind() == K::MutRef, number_impl_anon_lts_(t.pointee(), d + 1),
                            num(std::string(t.lifetime())));
        case K::Struct:
        case K::ZonedStruct:
        case K::Enum: {
            std::vector<std::string> ls = t.lifetime_args();
            for (auto& l : ls) l = num(l);
            std::vector<TypeRef> as;
            for (auto a : t.type_args()) as.push_back(number_impl_anon_lts_(a, d + 1));
            if (t.kind() == K::Enum)
                return make_generic_enum(t.enum_name(), std::move(as), std::move(ls), t.pkg_name());
            if (t.kind() == K::ZonedStruct)
                return make_generic_datatype(t.struct_name(), std::move(as), std::move(ls), t.pkg_name());
            return make_generic_struct(t.struct_name(), std::move(as), std::move(ls), t.pkg_name());
        }
        default:
            return t;
        }
    }
    static bool type_mentions_impl_anon_(TypeRef t, int d = 0) {
        if (!t || d > 24) return false;
        using K = LogosType::Kind;
        switch (t.kind()) {
        case K::Ref:
        case K::MutRef:
            return lt_is_impl_anon(std::string(t.lifetime())) || type_mentions_impl_anon_(t.pointee(), d + 1);
        case K::Struct:
        case K::ZonedStruct:
        case K::Enum:
            for (auto& l : t.lifetime_args()) if (lt_is_impl_anon(l)) return true;
            for (auto a : t.type_args()) if (type_mentions_impl_anon_(a, d + 1)) return true;
            return false;
        default:
            return false;
        }
    }
    TypeRef mint_type_lts_(TypeRef t, std::vector<std::string>& out,
                           const std::string& fixed = {}, int depth = 0) {
        if (!t || depth > 24) return t;
        using K = LogosType::Kind;
        auto fresh = [&]() {
            if (!fixed.empty()) return fixed;
            std::string n = mint_lt_();
            minted_lts_.push_back(n);
            return n;
        };
        switch (t.kind()) {
        case K::Ref:
        case K::MutRef: {
            std::string lt(t.lifetime());
            // `'_` IS AN ELIDED SLOT THAT WAS SPELLED. It is the placeholder,
            // not a name — `fn make<'a>(r:&'a i32) -> H<'_>` is legal and the
            // mint must give it a region like any other elided slot, or the
            // comparison is `'_` against `'a` by spelling (measured: 2 of
            // `ltmintfree`'s legal refusals).
            if ((logos::probe::on("ltmintimpl") || logos::probe::arm_inst()) && (lt == "'_" || lt == "_")) lt.clear();
            if (lt.empty()) { lt = fresh(); logos::probe::census("mint.ref.elided"); }
            else            { logos::probe::census("mint.ref.written"); }
            out.push_back(lt);
            TypeRef inner = mint_type_lts_(t.pointee(), out, fixed, depth + 1);
            return make_ref(t.kind() == K::MutRef, inner, lt);
        }
        case K::Tuple: {
            std::vector<TypeRef> es;
            bool changed = false;
            for (auto e : t.tuple_elems()) {
                auto ne = mint_type_lts_(e, out, fixed, depth + 1);
                changed |= (ne != e);
                es.push_back(ne);
            }
            return changed ? make_tuple_type(std::move(es)) : t;
        }
        case K::Struct:
        case K::ZonedStruct:
        case K::Enum: {
            std::vector<std::string> lts = t.lifetime_args();
            size_t arity = decl_lt_arity_(t);
            // DOOR 3: an elided `Ref` carries ZERO lifetime args while the
            // declaration has two, and BOTH comparators bail on the arity
            // mismatch (`if (sl.size() != pl.size()) return true;`) before any
            // lifetime is compared. Filling to the declared arity is what makes
            // the shape guard a comparison.
            if (lts.size() < arity) {
                logos::probe::census("mint.structarg.absent", arity - lts.size());
                lts.resize(arity);
            }
            for (auto& l : lts)
                if ((logos::probe::on("ltmintimpl") || logos::probe::arm_inst()) && (l == "'_" || l == "_")) l = fresh();
                else if (l.empty()) { l = fresh(); logos::probe::census("mint.structarg.elided"); }
                else           { logos::probe::census("mint.structarg.written"); }
            for (auto& l : lts) out.push_back(l);
            std::vector<TypeRef> as;
            for (auto a : t.type_args()) as.push_back(mint_type_lts_(a, out, fixed, depth + 1));
            if (t.kind() == K::Enum)
                return make_generic_enum(t.enum_name(), std::move(as), std::move(lts),
                                         t.pkg_name());
            if (t.kind() == K::ZonedStruct)
                return make_generic_datatype(t.struct_name(), std::move(as), std::move(lts),
                                             t.pkg_name());
            return make_generic_struct(t.struct_name(), std::move(as), std::move(lts),
                                       t.pkg_name());
        }
        case K::UnsizedSlice: {   // `&[T]`'s region is its Ref's (ADR 0055 D1)
            auto ne = mint_type_lts_(t.elem(), out, fixed, depth + 1);
            return ne == t.elem() ? t : make_unsized_slice_type(ne);
        }
        case K::Array: {
            auto ne = mint_type_lts_(t.elem(), out, fixed, depth + 1);
            return ne == t.elem() ? t
                                  : make_array(ne, t.arr_size(), t.arr_size_var());
        }
        // A raw pointer has no region of its own, but its pointee's elided
        // slots are the signature's like any others: `*mut &i64` and a second
        // `*mut &i64` are two regions (Rust elision), not one spelling.
        case K::Ptr: {
            auto ne = mint_type_lts_(t.pointee(), out, fixed, depth + 1);
            return ne == t.pointee() ? t : make_ptr(t.mut_ptr(), ne, t.zoned_ptr());
        }
        // `&dyn Tr<&T>`: the object's arguments (the `Fn(A) -> R` sugar's elided slots are its own, late-bound).
        case K::UnsizedDyn: {
            if (t.handle_kind().fn != TypeRef::FnFamily::Unstated) return t;
            std::vector<TypeRef> as;
            bool changed = false;
            for (auto a : t.type_args()) {
                auto na = mint_type_lts_(a, out, fixed, depth + 1);
                changed |= (na != a);
                as.push_back(na);
            }
            if (!changed) return t;
            auto b = t.to_builder();
            b.type_args = std::move(as);
            return pool_->alloc(std::move(b));
        }
        default:
            return t;
        }
    }

    // ── SUBSTITUTE AT THE CALL (probes ltsubstcall / ltmintsubst) ───────────
    // The METHOD path already builds a callee->caller lifetime map and applies
    // it to the return type (see `lt_subst` in sema_expr.cpp); the FREE-FN path
    // passes a TYPE substitution only, so a callee's `'a` reaches the caller as
    // the literal string `'a` and is compared against the caller's own `'a` by
    // SPELLING. `lifereg_callretlt` priced the crude form — rename every callee
    // lifetime to an unnameable token — and its cost 0 was refuted by the first
    // hand-written legal program (PROBES.md 2026-08-28: `fn pick<'a,T>(x:&'a T)
    // -> &'a T` called from `fn f<'a>(x:&'a i64)`). This is the substitution the
    // crude form skipped: a callee region SEEN at an argument becomes the
    // caller's actual region, and only a callee region seen NOWHERE becomes a
    // fresh unspellable one.
    // ── ONE MAP, TWO CONSUMERS: THE CALLEE'S BINDERS, INSTANTIATED ─────────
    // `build_call_lt_subst_` pairs each declared PARAMETER type against the
    // actual ARGUMENT type and reads the callee's own regions off the caller's.
    // The return type consumes it (`subst_call_ret_lts_`) and so does the
    // ARGUMENT COMPARISON (`inst_call_params_`) — a callee binder at an
    // argument position is UNIVERSALLY QUANTIFIED, so comparing the caller's
    // region against the literal name `'r` is comparing a region against a
    // BINDER (rule 12). Measured: `region-two-refs-same-region-pick-rg` and
    // `regions-infer-contravariance-due-to-ret` are refused with
    // "expected &'r BoxedInt, got &BoxedInt" for exactly that reason.
    //
    // ⚠ THREE OUTCOMES, NOT TWO. A callee region is
    //   MAPPED    — some argument gave it a region: use it.
    //   MENTIONED — it appears in a parameter type but that argument's own
    //               region is unnamed. It is NOT free: the caller does
    //               constrain it, we merely cannot name the constraint. It
    //               becomes ELIDED, which is the permissive answer the
    //               comparators already have for "no name".
    //   FREE      — it appears in NO parameter type at all. The caller
    //               instantiates it at any region it likes, `'static`
    //               included, and `'static` is what
    //               `stdlib/lang/writ/objdata.logos`'s `wod_view_array<'a>(p)
    //               -> &'a WArray` needs to compile.
    // Conflating MENTIONED with FREE is what put `B<'static>` into
    // `borrowck-unused-mut-locals` and refused it.
    void collect_param_regions_(TypeRef t, std::unordered_set<std::string>& out,
                                int depth = 0) {
        if (!t || depth > 24) return;
        using K = LogosType::Kind;
        switch (t.kind()) {
        case K::Ref: case K::MutRef:
            if (!t.lifetime().empty()) out.insert(std::string(t.lifetime()));
            collect_param_regions_(t.pointee(), out, depth + 1);
            return;
        case K::Struct: case K::ZonedStruct: case K::Enum:
            for (auto& l : t.lifetime_args()) if (!l.empty()) out.insert(l);
            for (auto a : t.type_args()) collect_param_regions_(a, out, depth + 1);
            return;
        case K::Tuple:
            for (auto e : t.tuple_elems()) collect_param_regions_(e, out, depth + 1);
            return;
        case K::UnsizedSlice: case K::Array:
            collect_param_regions_(t.elem(), out, depth + 1);
            return;
        // A region mentioned ONLY under a raw pointer or a fn pointer is still
        // MENTIONED. Without these two arms it was invisible here, the callee's
        // binder was called FREE, and FREE is instantiated at 'static — so the
        // call site read "variance mismatch — expected *mut &'static i64" and a
        // local borrow could never be passed. The PAIRING walk in this file
        // already has a K::Ptr arm and type_mentions_lt_ has Ptr plus the
        // fat-pointer kinds; this walk was the narrow one of the three.
        // ⚠ THE TWO ARMS ARE IN SERIES, MEASURED: the FnPtr half armed alone
        // moves no row and no hand program. See PROBES.md 2026-09-17j-ptrland2.
        case K::Ptr:
            collect_param_regions_(t.pointee(), out, depth + 1);
            return;
        case K::FnPtr: case K::Closure: case K::FnItem:
            for (auto p : t.closure_params()) collect_param_regions_(p, out, depth + 1);
            collect_param_regions_(t.closure_ret(), out, depth + 1);
            return;
        case K::UnsizedDyn: {   // `dyn Tr<'t> + 'b`: the bound and the trait's lifetimes (its type arguments
            // may name the object's own `for<'a>` binders, which are no callee's)
            if (std::string b(t.lifetime()); !b.empty() && b != "'_" && b != "_") out.insert(b);
            auto la = t.lifetime_args();
            for (size_t i = 1; i < la.size(); ++i)
                if (!la[i].empty() && la[i] != "'_" && la[i] != "_") out.insert(std::string(la[i]));
            return;
        }
        default: return;
        }
    }
    logos::compiler::StrMap<std::string> build_call_lt_subst_(const std::vector<TypeRef>& param_types,
                                           const std::vector<std::string>& lifetime_params,
                                           const std::vector<lir::LExprPtr>& args,
                                           TypeRef ret = {},
                                           std::unordered_set<std::string>* elided_out = nullptr) {
        SemaLifetimeSubst ls;
        LtCands cands;
        // Binders offered an ELIDED argument region (`&n` of a local): a region
        // local to the caller that every named candidate outlives.
        std::unordered_set<std::string> elided_offer;
        // Candidates offered at an INVARIANT position (behind `&mut` / `*mut`):
        // there the binder IS that region (Rust: equality), while a covariant
        // offer only has to outlive it.
        LtCands inv_cands;
        std::function<void(TypeRef, TypeRef, bool)> walk = [&](TypeRef pt, TypeRef at, bool inv) {
            if (!pt || !at) return;
            using K = LogosType::Kind;
            auto pk = pt.kind();
            auto offer = [&](const std::string& p, const std::string& a) {
                if (elided_out && lt_is_minted(a)) elided_out->insert(p);   // an unnamed region all the same
                cands[p].push_back(a);
                if (inv) inv_cands[p].push_back(a);
                if (!ls.count(p)) ls.emplace(p, a);
            };
            if ((pk == K::Ref || pk == K::MutRef) &&
                (at.kind() == K::Ref || at.kind() == K::MutRef)) {
                std::string p(pt.lifetime()), a(at.lifetime());
                if (!p.empty() && !a.empty()) offer(p, a);
                if (!p.empty() && a.empty()) elided_offer.insert(p);
                walk(pt.pointee(), at.pointee(), inv || pk == K::MutRef);
                return;
            }
            if ((pk == K::Struct || pk == K::ZonedStruct || pk == K::Enum) &&
                at.kind() == pk) {
                auto pl = pt.lifetime_args(); auto al = at.lifetime_args();
                for (size_t i = 0; i < pl.size() && i < al.size(); ++i)
                    if (!pl[i].empty() && !al[i].empty()) offer(std::string(pl[i]), std::string(al[i]));
                auto pa = pt.type_args(); auto aa = at.type_args();
                for (size_t i = 0; i < pa.size() && i < aa.size(); ++i) walk(pa[i], aa[i], inv);
                return;
            }
            if (pk == K::Tuple && at.kind() == K::Tuple) {
                auto pe = pt.tuple_elems(); auto ae = at.tuple_elems();
                for (size_t i = 0; i < pe.size() && i < ae.size(); ++i) walk(pe[i], ae[i], inv);
                return;
            }
            if ((pk == K::UnsizedSlice || pk == K::Array) && at.kind() == pk) {
                walk(pt.elem(), at.elem(), inv);
                return;
            }
            if (pk == K::Ptr && at.kind() == K::Ptr) {   // a raw pointer's pointee regions pair too
                walk(pt.pointee(), at.pointee(), inv || pt.mut_ptr());
                return;
            }
            if (pk == K::UnsizedDyn && at.kind() == K::UnsizedDyn) {   // the bound, then the trait's lifetimes
                std::string p(pt.lifetime()), a(at.lifetime());
                if (!p.empty() && !a.empty()) offer(p, a);
                auto pl = pt.lifetime_args(); auto al = at.lifetime_args();
                const bool saved = inv;
                inv = true;   // a trait's lifetime argument is invariant
                for (size_t i = 1; i < pl.size() && i < al.size(); ++i)
                    if (!pl[i].empty() && !al[i].empty()) offer(std::string(pl[i]), std::string(al[i]));
                inv = saved;
                return;
            }
        };
        for (size_t i = 0; i < param_types.size() && i < args.size(); ++i)
            if (args[i]) walk(param_types[i], expr_type(args[i]), false);
        // ONE invariant offer decides the binder: the covariant ones are then
        // checked as "outlives it" by the argument comparison (`walk(&v.f,
        // "f", out)` with `out: &mut Vec<Row<'a>>`: 'a is out's, not the
        // literal's 'static — first-occurrence-wins refused it).
        // A MINTED region ('%N, an inference stand-in) decides nothing.
        for (auto& [lp, ic] : inv_cands) {
            std::unordered_set<std::string> d(ic.begin(), ic.end());
            if (d.size() == 1 && !ic.front().starts_with("'%") && !ic.front().starts_with("%"))
                ls[lp] = ic.front();
        }
        if (elided_out) elided_out->insert(elided_offer.begin(), elided_offer.end());
        census_meet_("call", lifetime_params, cands, {});
        // ── THE MEET AT THE CALL (probe ltcallmeet / ltcallmeetany) ────────
        // A callee binder offered TWO DIFFERENT caller regions is instantiated
        // at the region both outlive when every occurrence of that binder in
        // the callee's signature is COVARIANT — the same obligation, and the
        // same discharge, as the struct literal's meet above. The difference is
        // where the variance comes from: `binder_variance_` reads the
        // per-DEFINITION table and a fn has no entry there, so the guard is
        // `fn_binder_variance_`, computed over the parameter types AND the
        // return type. Without it this walk keeps first-occurrence-wins and
        // refuses `pick(p, q)` for two distinct caller regions.
        if (logos::probe::arm_callmeet()) {
            for (auto& lp : lifetime_params) {
                auto it = cands.find(lp);
                if (it == cands.end()) continue;
                std::unordered_set<std::string> d(it->second.begin(), it->second.end());
                if (d.size() < 2) continue;
                auto v = fn_binder_variance_(param_types, ret, lp);
                // An invariant binder no invariant argument fixes (each offer there an
                // inference stand-in, `dx_atom(&mut cl, env, ..)` with a local `cl`) is
                // still the caller's free choice: the meet, as rustc's inference picks.
                bool inv_free = false;
                if (auto ii = inv_cands.find(lp); ii != inv_cands.end() && !ii->second.empty()) {
                    inv_free = true;
                    for (auto& c : ii->second) inv_free = inv_free && (c.starts_with("'%") || c.starts_with("%"));
                }
                const bool co = (v && (*v == Variance::Co || *v == Variance::BiVar)) || inv_free;
                logos::probe::census(co ? "meet.call.fnvar.co" : "meet.call.fnvar.inv");
                if (!logos::probe::callmeet_unguarded() && !co) continue;
                logos::probe::census("meet.call.applied");
                ls[lp] = mint_meet_token(it->second);   // the meet keeps its candidates (outlives.hpp::lt_is_meet)
            }
            // A covariant binder offered a named region AND an elided one
            // (`eqr(s, &n)` with `s: &'static i64`) meets at the elided, local
            // region — its only obligation, that each offered region outlive
            // it, holds by construction. First-wins pinned `'a` to `'static`
            // and refused the local.
            for (auto& lp : lifetime_params) {
                if (!elided_offer.count(lp) || !ls.count(lp) || ls[lp].empty()) continue;
                auto v = fn_binder_variance_(param_types, ret, lp);
                if (v && (*v == Variance::Co || *v == Variance::BiVar)) ls[lp] = "";
            }
        }
        // An INVARIANT binder offered only 'static (`p_new("")` for `P<'d>` holding
        // Vec<&'d str>): 'static is a lower bound, not the instantiation — pinned, a
        // later `&mut P<'d>` use could never shrink it. It stays inferred, as the
        // constrained-but-unnameable binders below (rustc infers it from the uses).
        for (auto& lp : lifetime_params) {
            auto it = cands.find(lp);
            if (it == cands.end() || it->second.empty() || !ls.count(lp)) continue;
            bool all_static = true;
            for (auto& c : it->second) all_static = all_static && outlives_is_static(c);
            if (!all_static) continue;
            auto v = fn_binder_variance_(param_types, ret, lp);
            if (!(v && *v != Variance::Co && *v != Variance::BiVar)) continue;
            // The expected result names the region (`let x: P<'static> = p_new("")`):
            // that is the instantiation. Otherwise it stays inferred.
            std::string hinted;
            if (TypeRef h = ret_hint_(); h && ret && TypeRef(h).kind() == TypeRef(ret).kind() &&
                (TypeRef(h).kind() == LogosType::Kind::Struct || TypeRef(h).kind() == LogosType::Kind::Enum)) {
                auto rl = TypeRef(ret).lifetime_args(); auto hl = TypeRef(h).lifetime_args();
                for (size_t i = 0; i < rl.size() && i < hl.size(); ++i)
                    if (rl[i] == lp && !hl[i].empty()) hinted = hl[i];
            }
            ls[lp] = hinted;
        }
        std::unordered_set<std::string> mentioned;
        const bool three_way_ = logos::probe::arm_inst() || logos::probe::arm_subst();
        if (three_way_)
            for (auto pt : param_types) collect_param_regions_(pt, mentioned);
        for (auto& lp : lifetime_params) {
            if (ls.count(lp)) { logos::probe::census("subst.call.mapped"); continue; }
            if (three_way_ && mentioned.count(lp)) {
                logos::probe::census("subst.call.mentioned");
                ls[lp] = "";                       // constrained, but unnameable
                continue;
            }
            // A callee region no argument mentions is INTERNAL to the callee.
            // It is not the caller's same-spelled binder, and it is not related
            // to anything the caller can name.
            logos::probe::census("subst.call.unmapped");
            // ⚠ THE TWO POLICIES, AND THE STDLIB PICKS BETWEEN THEM. A callee
            // region no argument mentions is FREE — the caller instantiates it,
            // so it is not a rigid region of anyone's scope. Treating it as a
            // fresh rigid one (`ltsubstcall`) is what refuses
            // `stdlib/lang/writ/objdata.logos`'s `wod_view_array<'a>(p) -> &'a
            // WArray`, the `&*(ptr as *const T)` view idiom: the method's own
            // return slot is minted, the callee's `'a` is rigid, and the two
            // cannot be related. Its upper bound is `'static` (a free region may
            // be instantiated at any region, `'static` included), and that is
            // the policy `ltsubstfree` / `ltmintfree` take.
            if (logos::probe::on("ltsubstfree") || logos::probe::on("ltmintfree") ||
                logos::probe::on("ltmintimpl") || three_way_) {
                // The expected result names the free region (`let s: S<'d> = mk()`,
                // `return mk()` in `-> S<'d>`): that is the instantiation. An
                // INVARIANT free binder with no such name stays inferred — 'static,
                // its upper bound, would pin it past any later use (rustc infers it).
                std::string hinted;
                bool named = false;
                if (TypeRef h = ret_hint_(); h && ret && TypeRef(h).kind() == TypeRef(ret).kind() &&
                    (TypeRef(h).kind() == LogosType::Kind::Struct || TypeRef(h).kind() == LogosType::Kind::Enum)) {
                    auto rl = TypeRef(ret).lifetime_args(); auto hl = TypeRef(h).lifetime_args();
                    for (size_t i = 0; i < rl.size() && i < hl.size(); ++i)
                        // Only a region this scope can name: 'static or a signature
                        // binder — a struct field's declared type (`e: E<'d>` in
                        // `R { e: e_new() }`) spells the struct's own `'d`.
                        if (rl[i] == lp && !hl[i].empty() && hl[i] != "'_" &&
                            (outlives_is_static(hl[i]) || current_lt_binders().count(outlives_norm(hl[i]))))
                            { hinted = hl[i]; named = true; }
                } else if (TypeRef h = ret_hint_(); h && ret && TypeRef(h).kind() == TypeRef(ret).kind() &&
                           (TypeRef(h).kind() == LogosType::Kind::Ref || TypeRef(h).kind() == LogosType::Kind::MutRef)) {
                    // The same at a reference: `return bar()` in `-> &'a i64`.
                    std::string hl(TypeRef(h).lifetime());
                    if (TypeRef(ret).lifetime() == lp && !hl.empty() && hl != "'_" &&
                        (outlives_is_static(hl) || current_lt_binders().count(outlives_norm(hl))))
                        { hinted = hl; named = true; }
                }
                ls[lp] = named ? hinted : "";
            } else
                ls[lp] = mint_lt_();
        }
        return ls;
    }
    // A formal used as a HINT must not carry the callee's binders into the
    // value it types (`put(s, None)`). PROBES.md 2026-09-01n §5.
    TypeRef elide_sig_lts_(TypeRef t) {
        if (!t) return t;
        std::unordered_set<std::string> rs;
        collect_param_regions_(t, rs);
        SemaLifetimeSubst ls;
        for (auto& r : rs) if (!outlives_is_static(r)) ls[r] = "";
        return ls.empty() ? t : subst_type_sema(t, {}, ls);
    }
    // The ARGUMENT side of the same map. Returns an empty vector when there is
    // nothing to instantiate, so the caller keeps its own `param_types`.
    std::vector<TypeRef> inst_call_params_(const std::vector<TypeRef>& param_types,
                                           const std::vector<std::string>& lifetime_params,
                                           const std::vector<lir::LExprPtr>& args,
                                           TypeRef ret = {},
                                           const logos::compiler::StrMap<std::string>* back = nullptr) {
        if (!(logos::probe::arm_inst() || logos::probe::arm_subst()))
            return {};
        if (param_types.empty() || lifetime_params.empty()) return {};
        logos::probe::census("inst.call.site");
        // ⚠ ONE MAP, TWO CONSUMERS (see build_call_lt_subst_): the ARGUMENT
        // comparison and the RETURN substitution must instantiate the callee's
        // binders IDENTICALLY, so the return type is handed to both.
        auto ls = build_call_lt_subst_(param_types, lifetime_params, args, ret);
        if (ls.empty()) return {};
        if (back) unapart_(ls, *back);   // apart_call_: an unbound binder keeps its own name
        std::vector<TypeRef> out;
        out.reserve(param_types.size());
        bool any = false;
        for (auto pt : param_types) {
            auto np = subst_type_sema(pt, {}, ls);
            any |= (np != pt);
            out.push_back(np);
        }
        if (any) logos::probe::census("inst.call.differs");
        return any ? out : std::vector<TypeRef>{};
    }
    // ── THE STRUCT'S BINDERS, INSTANTIATED AT THE LITERAL ──────────────────
    // The field-init `check_variance` already carries "permissive — struct's
    // lifetime args are inferred at this site", and permissive=true is enough
    // only while the VALUE's regions are elided. Once every elided slot has a
    // name, `Bcx<'a>{fcx: &'a Fcx<'a>}` compares the DECLARED `'a` against a
    // minted `'%1` by spelling.
    //
    // ⚠ AND ERASING THE BINDER IS NOT THE FIX — MEASURED, TWICE, BY THE `fail`
    // ORACLE. Substituting `'a` to the elided region makes the comparison
    // vacuous and un-refuses two PINNED illegal programs whose whole subject is
    // that one binder appears TWICE:
    //     account-for-lifetimes-in-closure-suggestion   SameLifetime<'a>{ t:
    //         TwoThings<'a,'a> } from a TwoThings<'a,'b>
    //     nondeterministic-lifetime-errors-15034        Parser<'a>{ lexer:
    //         &'a mut Lexer<'a> } from a `&'a mut Lexer` (E0621)
    // Neither is visible to a pass-only oracle (rule 15's neighbour: an
    // un-refusal in the `fail` half). So the binder is INSTANTIATED from the
    // values — first occurrence wins, and a second occurrence that disagrees is
    // the refusal those two fixtures pin.
    // ── TWO OR MORE REGIONS INTO ONE BINDER: THE CENSUS, THEN THE MEET ─────
    // Every binder-binding walk in this compiler is FIRST-OCCURRENCE-WINS, so
    // a binder offered two different regions silently keeps one and refuses
    // the other's field. `LtCands` keeps them all; `census_meet_` counts the
    // arrivals per site and splits the multi-candidate ones by the binder's
    // DECLARED VARIANCE. Prose in src/compiler/PROBES.md 2026-08-31k.
    using LtCands = logos::compiler::StrMap<std::vector<std::string>>;
    // `vkey` is the variance-table key ("pkg.Name") when the binders belong to
    // a TYPE DEFINITION; empty when they are a fn's own — nothing in this tree
    // computes a variance for a fn's binder, so the guard cannot be asked
    // there and the census says so in its own bucket.
    std::optional<Variance> binder_variance_(const std::string& vkey, size_t i) {
        if (vkey.empty()) return std::nullopt;
        auto it = variance_table_.find(vkey);
        if (it == variance_table_.end()) return std::nullopt;
        auto vit = it->second.find("@" + std::to_string(i));
        if (vit == it->second.end()) return std::nullopt;
        return vit->second;
    }
    // A binder EVERY one of whose occurrences is covariant may be instantiated
    // at the MEET of the regions offered for it: the meet's only obligation is
    // that each offered region outlive it, and for a covariant occurrence that
    // is discharged by construction — no region inference, no CFG point. An
    // INVARIANT occurrence demands EQUALITY instead and no meet discharges
    // that, which is exactly what account-for-lifetimes-in-closure-suggestion
    // (`&'a mut &'a i64`) and nondeterministic-lifetime-errors-15034
    // (`&'a mut Lexer<'a>`) pin.
    bool binder_is_covariant_(const std::string& vkey, size_t i) {
        auto v = binder_variance_(vkey, i);
        return v && (*v == Variance::Co || *v == Variance::BiVar);
    }
    // An enum literal's binder offered two or more distinct regions is instantiated at their meet token instead of
    // the first. No covariance guard: subtype() compares an enum's region args Co. PROBES.md 2026-09-14d-meetoblland.
    template <class Subst>
    void enumlit_meet_(const std::vector<std::string>& binders, const LtCands& cands, Subst& lt_subst) {
        for (auto& b : binders) {
            auto cit = cands.find(b);
            if (cit == cands.end()) continue;
            std::unordered_set<std::string> dd(cit->second.begin(), cit->second.end());
            dd.erase(std::string{});
            if (dd.size() < 2) continue;
            logos::probe::census("meet.enumlit.token");
            lt_subst[b] = mint_meet_token(cit->second);
        }
    }
    // A region as a sentence may name it: a written name, an elided parameter's slot, or a meet's members.
    std::string region_words_(const std::string& lt, int depth = 0) {
        if (lt_is_meet(lt) && depth < 8) {
            auto it = meet_members().find(lt);
            if (it != meet_members().end()) {
                std::string r;
                for (size_t i = 0; i < it->second.size(); ++i) {
                    if (i) r += (i + 1 == it->second.size()) ? " and " : ", ";
                    r += region_words_(it->second[i], depth + 1);
                }
                return r;
            }
        }
        if (lt_is_minted(lt)) {
            auto oit = minted_lt_origin().find(lt);
            return oit != minted_lt_origin().end() ? "the elided lifetime of " + oit->second
                                                   : std::string("an elided lifetime");
        }
        if (lt.empty()) return "an elided lifetime";
        return lt_is_impl_anon(lt) ? std::string("'_") : outlives_norm(lt);
    }
    static bool type_mentions_lt_(TypeRef t, const std::string& lt, int d = 0) {
        if (!t || d > 24) return false;
        using K = LogosType::Kind;
        switch (t.kind()) {
        case K::Ref: case K::MutRef:
            return t.lifetime() == lt || type_mentions_lt_(t.pointee(), lt, d + 1);
        case K::UnsizedSlice: return type_mentions_lt_(t.elem(), lt, d + 1);
        case K::UnsizedDyn:   // the `+ 'o` bound and the trait's arguments
            if (t.lifetime() == lt) return true;
            for (auto a : t.type_args()) if (type_mentions_lt_(a, lt, d + 1)) return true;
            return false;
        case K::Struct: case K::ZonedStruct: case K::Enum:
            for (auto& l : t.lifetime_args()) if (l == lt) return true;
            for (auto a : t.type_args()) if (type_mentions_lt_(a, lt, d + 1)) return true;
            return false;
        case K::Tuple:
            for (auto e : t.tuple_elems()) if (type_mentions_lt_(e, lt, d + 1)) return true;
            return false;
        case K::Array: return type_mentions_lt_(t.elem(), lt, d + 1);
        case K::Ptr: return type_mentions_lt_(t.pointee(), lt, d + 1);
        default: return false;
        }
    }
    void census_meet_(const char* site,
                      const std::vector<std::string>& binders,
                      const LtCands& cands,
                      const std::string& vkey) {
        if (!logos::probe::census_armed()) return;
        const std::string p = std::string("meet.") + site;
        for (size_t i = 0; i < binders.size(); ++i) {
            auto it = cands.find(binders[i]);
            if (it == cands.end() || it->second.empty()) continue;
            logos::probe::census(p + ".binder");
            std::unordered_set<std::string> d(it->second.begin(), it->second.end());
            if (d.size() < 2) continue;
            logos::probe::census(p + ".multi");
            auto v = binder_variance_(vkey, i);
            if (!v) { logos::probe::census(p + ".multi.novariance"); continue; }
            logos::probe::census(p + ((*v == Variance::Co || *v == Variance::BiVar)
                                      ? ".multi.co" : ".multi.inv"));
        }
    }
    // PROBES ltmintmeet / ltmeetco (the covariance-GUARDED meet, on the mint
    // and on the substitution half respectively) and ltmeetany (the SAME meet
    // with the guard removed — rule 9's second name for the inner predicate,
    // and the abuse direction of the exemption).
    // ⚠ LANDED 2026-08-31n — the MEET is the compiler's behaviour. `ltmeetany`
    // (no covariance guard), `ltmintmeetrg` (the region-opaque stand-in) and
    // `ltmintmeetamb` (the ambient stand-in) stay probes: the first is the
    // guard's abuse direction, the other two are 2026-08-31k/l's stand-ins
    // kept as this round's controls.
    static bool probe_meet_() {
        return true;
    }
    static bool probe_meet_retired_() {
        return logos::probe::on("ltmintmeet") || logos::probe::on("ltmeetco") ||
               logos::probe::on("ltmeetany") || logos::probe::on("ltmintmeetrg") ||
               logos::probe::on("ltmintmeetamb") ||
               // ltregmeet (2026-08-31m) — the meet under the COVARIANCE GUARD
               // ALONE. No opaque predicate, no ambient stand-in: with the
               // region slot the variance fixpoint reads `&'a str` / `&'a [T]`
               // in a recorded position, so its answer IS the evidence those
               // two stand-ins were substituting for.
               logos::probe::on("ltregmeet") ||
               logos::probe::on("ltcallmeet") || logos::probe::on("ltcallmeetany") ||
               logos::probe::on("ltregall") || logos::probe::on("ltregallany");
    }
    static bool probe_meet_unguarded_() { return logos::probe::on("ltmeetany"); }
    // PROBE ltmintmeetrg — THE SECOND INNER PREDICATE (rule 9). Measured on
    // this binary, one variable apart (h1/h3/h4 in PROBES.md 2026-08-31k):
    //   struct L<'a> { i: &'a i64 }  struct P<'a> { l: &'a mut L<'a> }  → Inv
    //   struct L<'a> { i: &'a str }  (or `&'a [i64]`) → the SAME P is **Co**
    // because `&'a str` canonicalises to `Kind::Slice` and the region is
    // dropped at resolve_type, so `'a` appears in NO recorded position of `L`
    // and the fixpoint calls it BiVar — which composes to Co under the `&mut`.
    // The variance table cannot tell "this binder appears nowhere" from "this
    // binder appears only where the type cannot record it" (rule 16), and that
    // is what un-refuses the pinned `nondeterministic-lifetime-errors-15034`
    // under a guard that is otherwise exactly right. A def with a region-losing
    // slot anywhere in its reachable field types is REGION-OPAQUE and its
    // declared variance is not evidence.
    static bool probe_meet_opaque_guard_() {
        return logos::probe::on("ltmintmeetrg");
    }
    bool type_region_opaque_(TypeRef t, std::unordered_set<std::string>& seen,
                             int depth = 0) {
        if (!t || depth > 12) return false;
        using K = LogosType::Kind;
        switch (t.kind()) {
        case K::TaggedPtr:
            return true;
        case K::Ref: case K::MutRef: case K::Ptr:
            if (dyn_pointee_of(t)) return true;   // `&dyn Tr`: what it erased
            return type_region_opaque_(t.pointee(), seen, depth + 1);
        case K::Array:
            return type_region_opaque_(t.elem(), seen, depth + 1);
        case K::Tuple:
            for (auto e : t.tuple_elems())
                if (type_region_opaque_(e, seen, depth + 1)) return true;
            return false;
        case K::FnPtr: case K::Closure:
            for (auto p : t.closure_params())
                if (type_region_opaque_(p, seen, depth + 1)) return true;
            return type_region_opaque_(t.closure_ret(), seen, depth + 1);
        case K::Struct: case K::ZonedStruct: case K::Enum: {
            for (auto a : t.type_args())
                if (type_region_opaque_(a, seen, depth + 1)) return true;
            std::string nm(t.kind() == K::Enum ? t.enum_name() : t.struct_name());
            if (nm.empty() || !seen.insert(nm).second) return false;
            if (t.kind() == K::Enum) {
                auto [ep, ei] = find_enum_by_name(nm);
                (void)ep;
                if (!ei) return true;   // cannot read it ⇒ cannot vouch for it
                for (auto& v : ei->variants)
                    for (auto pt : v.payload_types)
                        if (type_region_opaque_(pt, seen, depth + 1)) return true;
                return false;
            }
            auto [sp, si] = find_struct_by_name(nm);
            (void)sp;
            if (si) {
                for (auto& fl : si->fields)
                    if (type_region_opaque_(fl.type, seen, depth + 1)) return true;
                return false;
            }
            auto [dp, di] = find_datatype_by_name(nm);
            (void)dp;
            if (di) {
                for (auto& fl : di->fields)
                    if (type_region_opaque_(fl.type, seen, depth + 1)) return true;
                return false;
            }
            return true;                // unknown def ⇒ cannot vouch for it
        }
        default:
            return false;
        }
    }
    template <class DeclFields>
    bool decl_fields_region_opaque_(const DeclFields& decl_fields) {
        std::unordered_set<std::string> seen;
        for (auto& f : decl_fields)
            if (type_region_opaque_(f.type, seen)) return true;
        return false;
    }

    // PROBE ltmintmeetamb — THE SECOND INNER PREDICATE, SHARPENED (rule 9).
    //
    // `ltmintmeetrg` withholds the meet whenever a region-losing slot is
    // reachable AT ALL, and PROBES.md 2026-08-31k measured what that costs:
    //   m1  struct S<'a> { a: &'a i32, b: Option<&'a i32>, s: &'a str }
    // is LEGAL and rg refuses it — one field away from the subject fixture.
    //
    // THE SHARPENING. A region `resolve_type` drops is ALWAYS the region OF A
    // REFERENCE (`&'a [T]` / `&'a str` / `&'a dyn` / `&'a Dst` all canonicalise
    // to a kind with no region slot), and a reference's own region occurs
    // COVARIANTLY in its own position — so the contribution the variance
    // fixpoint OMITTED is exactly the AMBIENT at that position. Omitting a Co
    // contribution cannot move a def's variance in the PERMISSIVE direction:
    // variance_meet(V, Co) differs from V only by BiVar→Co, and
    // binder_is_covariant_ already reads BiVar as covariant. Omitting a NON-Co
    // one can, and does — that is the 15034 pin, where the lost slot sits
    // under a `&mut`:
    //   struct L<'a> { i: &'a str }   struct P<'a> { l: &'a mut L<'a> }
    // `'a` is recorded NOWHERE in L, the fixpoint calls it BiVar, BiVar
    // composes to Co under the `&mut`, and P's declared Co is not evidence.
    // Reached from P's own fields the lost slot's ambient is Inv, so this
    // predicate withholds the meet and the pin holds (measured: under
    // `ltmintmeet`, the covariance guard ALONE, 15034 goes rc 1 -> 0).
    //
    // ⚠ CONSERVATIVE WHEREVER THE AMBIENT IS NOT KNOWABLE: an unreadable def,
    // the depth cap, and a nested def's TYPE ARGUMENT whose declared variance
    // is missing or BiVar all compose as Inv. Withholding a meet REFUSES; it
    // never accepts. The losing kinds are the FULL set here (DstRef and the
    // two Unsized kinds included), which rg's list did not carry.
    static bool probe_meet_amb_guard_() {
        return logos::probe::on("ltmintmeetamb");
    }
    Variance def_lt_var_(TypeRef t, size_t i, bool is_lt) {
        using K = LogosType::Kind;
        std::string key = std::string(t.pkg_name()) +
                          (t.pkg_name().empty() ? "" : ".") +
                          std::string(t.kind() == K::Enum ? t.enum_name()
                                                          : t.struct_name());
        auto it = variance_table_.find(key);
        if (it == variance_table_.end()) return Variance::Inv;
        auto vit = it->second.find((is_lt ? "@" : "#") + std::to_string(i));
        if (vit == it->second.end()) return Variance::Inv;
        // BiVar here means "recorded nowhere" — which is the very confusion
        // this predicate exists to police (rule 16). It is not evidence.
        return vit->second == Variance::BiVar ? Variance::Inv : vit->second;
    }
    bool region_loss_noncov_(TypeRef t, Variance amb,
                             std::unordered_set<std::string>& seen,
                             int depth = 0) {
        if (!t) return false;
        if (depth > 12) return true;            // cannot know the ambient
        using K = LogosType::Kind;
        auto noncov = [&] { return amb != Variance::Co; };
        if (TypeRef o = t.kind() != K::Ptr ? dyn_pointee_of(t) : TypeRef{}) {   // `&dyn Tr`, `&mut dyn Tr`
            if (noncov()) return true;
            for (auto a : o.type_args())
                if (region_loss_noncov_(a, Variance::Inv, seen, depth + 1))
                    return true;
            return false;
        }
        switch (t.kind()) {
        case K::TaggedPtr:
        case K::UnsizedSlice:
        case K::UnsizedDyn:
            return noncov();
        case K::Ref:
            return region_loss_noncov_(t.pointee(), amb, seen, depth + 1);
        case K::MutRef:
            return region_loss_noncov_(t.pointee(),
                                       variance_compose(amb, Variance::Inv),
                                       seen, depth + 1);
        case K::Ptr:
            return region_loss_noncov_(
                t.pointee(),
                variance_compose(amb, t.mut_ptr() ? Variance::Inv : Variance::Co),
                seen, depth + 1);
        case K::Array:
            return region_loss_noncov_(t.elem(), amb, seen, depth + 1);
        case K::Tuple:
            for (auto e : t.tuple_elems())
                if (region_loss_noncov_(e, amb, seen, depth + 1)) return true;
            return false;
        case K::FnPtr: case K::Closure: case K::FnItem:
            for (auto p : t.closure_params())
                if (region_loss_noncov_(p, variance_compose(amb, Variance::Contra),
                                        seen, depth + 1)) return true;
            return region_loss_noncov_(t.closure_ret(), amb, seen, depth + 1);
        case K::Struct: case K::ZonedStruct: case K::Enum: {
            size_t i = 0;
            for (auto a : t.type_args()) {
                Variance inner = variance_compose(amb, def_lt_var_(t, i++, false));
                if (region_loss_noncov_(a, inner, seen, depth + 1)) return true;
            }
            std::string nm(t.kind() == K::Enum ? t.enum_name() : t.struct_name());
            if (nm.empty()) return true;
            // Keyed by name AND ambient: the same def reached covariantly and
            // under a `&mut` is two different questions.
            std::string mk = nm + "#" + std::to_string((int)amb);
            if (!seen.insert(mk).second) return false;
            if (t.kind() == K::Enum) {
                auto [ep, ei] = find_enum_by_name(nm);
                (void)ep;
                if (!ei) return true;      // cannot read it ⇒ cannot vouch
                for (auto& v : ei->variants)
                    for (auto pt : v.payload_types)
                        if (region_loss_noncov_(pt, amb, seen, depth + 1))
                            return true;
                return false;
            }
            auto [sp, si] = find_struct_by_name(nm);
            (void)sp;
            if (si) {
                for (auto& fl : si->fields)
                    if (region_loss_noncov_(fl.type, amb, seen, depth + 1))
                        return true;
                return false;
            }
            auto [dp, di] = find_datatype_by_name(nm);
            (void)dp;
            if (di) {
                for (auto& fl : di->fields)
                    if (region_loss_noncov_(fl.type, amb, seen, depth + 1))
                        return true;
                return false;
            }
            return true;                   // unknown def ⇒ cannot vouch
        }
        default:
            return false;
        }
    }
    template <class DeclFields>
    bool decl_fields_region_evidence_bad_(const DeclFields& decl_fields) {
        std::unordered_set<std::string> seen;
        for (auto& f : decl_fields)
            if (region_loss_noncov_(f.type, Variance::Co, seen)) return true;
        return false;
    }

    template <class DeclFields>
    logos::compiler::StrMap<std::string> structlit_lt_subst_(
            const std::vector<std::string>& lifetime_params,
            const DeclFields& decl_fields,
            const std::vector<std::pair<std::string, lir::LExprPtr>>& fields,
            const std::string& vkey = {},
            std::unordered_set<std::string>* static_only = nullptr,
            std::unordered_set<std::string>* elided_out = nullptr) {
        logos::compiler::StrMap<std::string> flt;
        LtCands cands;
        std::unordered_set<std::string> bare;
        // A binder a value meets COVARIANTLY with an elided region (`&local`: an
        // inference region, local to this body) is instantiated at a region no
        // one names: the meet of a named region and a local one is the local one.
        // Taking the OTHER field's name (`Pair { a: &local, b: self.x }` as
        // `Pair<'c>`) made the literal an `'c`-typed value the BIR ascribes, and
        // `&local` was then refused as escaping into `'c` (rustc accepts).
        std::unordered_set<std::string> elided;
        auto elided_ = [](const std::string& a) { return a.empty() || a == "'_"; };
        // A binder met in an INVARIANT position (under a `&mut` / raw pointer's
        // pointee) must EQUAL the region there; its covariant occurrences only
        // need to outlive it. `C { r: r, m: m }` for `C<'a> { r: &'a i64, m: &'a
        // mut &'a i64 }` takes `'a` from `m`, not from whichever field came first.
        logos::compiler::StrMap<std::string> inv_pick;
        if (lifetime_params.empty()) return flt;
        auto own_ = [&](const std::string& a) {
            return std::find(lifetime_params.begin(), lifetime_params.end(), a) != lifetime_params.end() &&
                   !current_lt_binders().count(outlives_norm(a));
        };
        bool inv = false;
        std::function<void(TypeRef, TypeRef)> walk = [&](TypeRef dt, TypeRef at) {
            if (!dt || !at) return;
            using K = LogosType::Kind;
            auto dk2 = dt.kind();
            if ((dk2 == K::Ref || dk2 == K::MutRef) &&
                (at.kind() == K::Ref || at.kind() == K::MutRef)) {
                std::string d(dt.lifetime()), a(at.lifetime());
                if (!d.empty() && !inv && elided_(a)) elided.insert(d);
                if (!d.empty() && !a.empty() && !own_(a)) {
                    cands[d].push_back(a);
                    if (!flt.count(d)) flt.emplace(d, a);
                    if (inv && !inv_pick.count(d)) inv_pick.emplace(d, a);
                }
                const bool saved_inv = inv;
                if (dk2 == K::MutRef) inv = true;
                walk(dt.pointee(), at.pointee());
                inv = saved_inv;
                return;
            }
            // `&'a dyn`: the trait object's region slot pairs like a `&`'s (`&[T]` is a Ref).
            if (dk2 == K::UnsizedSlice && at.kind() == dk2) { walk(dt.elem(), at.elem()); return; }
            if (dk2 == K::UnsizedDyn && at.kind() == dk2) {   // `&'a dyn Tr<..>`'s region is its Ref's
                auto da = dt.type_args(); auto aa = at.type_args();
                for (size_t i = 0; i < da.size() && i < aa.size(); ++i) walk(da[i], aa[i]);
                return;
            }
            if ((dk2 == K::Struct || dk2 == K::ZonedStruct || dk2 == K::Enum) &&
                at.kind() == dk2) {
                auto dl = dt.lifetime_args(); auto al = at.lifetime_args();
                for (size_t i = 0; i < dl.size() && i < al.size(); ++i)
                    if (!dl[i].empty() && !al[i].empty() && !own_(al[i])) {
                        cands[dl[i]].push_back(al[i]);
                        if (!flt.count(dl[i])) flt.emplace(dl[i], al[i]);
                    }
                // A BARE value type (`B` for `B<'a>`) spells its regions as
                // elided — inference variables. A binder met ONLY there is
                // instantiated to the elided region below (#465).
                if (al.empty())
                    for (auto& l : dl) if (!l.empty()) bare.insert(l);
                auto da = dt.type_args(); auto aa = at.type_args();
                for (size_t i = 0; i < da.size() && i < aa.size(); ++i) walk(da[i], aa[i]);
                return;
            }
            if (dk2 == K::Tuple && at.kind() == K::Tuple) {
                auto de = dt.tuple_elems(); auto ae = at.tuple_elems();
                for (size_t i = 0; i < de.size() && i < ae.size(); ++i) walk(de[i], ae[i]);
                return;
            }
            if (dk2 == K::Ptr && at.kind() == K::Ptr) {   // a raw pointer's pointee regions pair too
                const bool saved_inv = inv;
                inv = true;
                walk(dt.pointee(), at.pointee());
                inv = saved_inv;
                return;
            }
        };
        for (auto& f : decl_fields)
            for (auto& [fname, fval] : fields)
                if (fval && fname == f.name) { walk(f.type, expr_type(fval)); break; }
        census_meet_("structlit", lifetime_params, cands, vkey);
        // Only the struct's OWN binders are instantiated here; anything else in
        // a declared field type is a name from an enclosing scope.
        logos::compiler::StrMap<std::string> out;
        for (size_t i = 0; i < lifetime_params.size(); ++i) {
            const std::string& lp = lifetime_params[i];
            auto it = cands.find(lp);
            if (it == cands.end() || it->second.empty()) {
                if (bare.count(lp)) out[lp] = std::string{};
                continue;
            }
            if (auto ip = inv_pick.find(lp); ip != inv_pick.end()) { out[lp] = ip->second; continue; }
            if (elided.count(lp)) {
                out[lp] = std::string{};
                if (elided_out) elided_out->insert(lp);
                continue;
            }
            if (static_only && std::all_of(it->second.begin(), it->second.end(),
                                           [](const std::string& c) { return outlives_is_static(c); }))
                static_only->insert(lp);
            // A covariant `'static` candidate (a string literal in `&'d str`) only says
            // `'static: 'd`; `Rel { name: "lit", cols }` no longer pins `'d` to 'static.
            // Only where the binder ALSO meets an elided slot (a bare `Vec<Col>` for
            // `Col<'d>`): there the region is inferred, and 'static would pin it. A
            // binder met only by 'static keeps 'static (`let foo: Foo<'static> =
            // Foo { field: &SX }`); an empty binder means "a local region" here.
            if (bare.count(lp)) {
                std::vector<std::string> rest;
                for (auto& c : it->second) if (!outlives_is_static(c)) rest.push_back(c);
                if (rest.size() != it->second.size()) {
                    if (rest.empty()) { out[lp] = std::string{}; continue; }
                    it->second = std::move(rest);
                }
            }
            std::unordered_set<std::string> d(it->second.begin(), it->second.end());
            // THE MEET. Two DIFFERENT regions were offered for one binder and
            // the binder is covariant: it is instantiated at the region both
            // outlive. Nobody wrote that region down and it needs no name —
            // an elided slot is the comparators' existing spelling for "a
            // region whose only obligation is discharged here". Without the
            // guard this is R3's erasure, which un-refuses two pinned illegal
            // programs; with it, those two are Inv and keep first-wins.
            if (d.size() >= 2 && probe_meet_() &&
                (probe_meet_unguarded_() ||
                 (binder_is_covariant_(vkey, i) &&
                  !(probe_meet_opaque_guard_() &&
                    decl_fields_region_opaque_(decl_fields)) &&
                  !(probe_meet_amb_guard_() &&
                    decl_fields_region_evidence_bad_(decl_fields))))) {
                logos::probe::census("meet.structlit.applied");
                out[lp] = mint_meet_token(it->second);   // the meet keeps its candidates (outlives.hpp::lt_is_meet)
                continue;
            }
            out[lp] = it->second.front();
        }
        return out;
    }
    // A call result's binders: own lifetime params + every signature region. PROBES.md 2026-09-12r.
    std::vector<std::string> call_region_binders_(const std::vector<std::string>& own,
                                                  const std::vector<TypeRef>& param_types,
                                                  TypeRef ret_type) {
        std::vector<std::string> b = own;
        std::unordered_set<std::string> rb;
        for (auto p : param_types) collect_param_regions_(p, rb);
        collect_param_regions_(ret_type, rb);
        std::vector<std::string> rs(rb.begin(), rb.end());
        std::sort(rs.begin(), rs.end());
        for (auto& r : rs)
            if (!outlives_is_static(r) && std::find(b.begin(), b.end(), r) == b.end())
                b.push_back(r);
        return b;
    }
    // ── CAPTURE-AVOIDING INSTANTIATION AT A CALL ──────────────────────────
    // The callee's region binders are instantiated BY NAME over its signature. Substituting the
    // type arguments first (`spts = subst(decl, {T -> V<'a>})`) put the CALLER's regions into that
    // signature, and a caller region spelled as a callee binder was instantiated with it:
    // `impl<'a> B<'a> { fn take<T>(&mut self, v: &T) }` called from `impl<'a> W<'a>` with
    // `T = V<'a>` read `expected &V, got &V<'a>` (the caller's `'a` bound to the receiver's
    // region). Rust's binders are scoped: a colliding binder is renamed apart (`'a` -> `'a#1`)
    // in the DECLARED types before the arguments go in; one the instantiation leaves unbound is
    // renamed back, so a call with no collision is unchanged.
    struct ApartCall {
        std::vector<TypeRef> decl;                       // declared, renamed apart
        std::vector<TypeRef> pts;                        // declared, renamed apart, then substituted
        TypeRef ret;                                     // likewise
        TypeRef ret_decl;                                // declared, renamed apart, not substituted
        logos::compiler::StrMap<TypeRef> tsub;           // the type arguments substituted
        std::vector<std::string> binders;                // renamed apart
        logos::compiler::StrMap<std::string> back;       // renamed -> original
    };
    ApartCall apart_call_(const std::vector<TypeRef>& decl, TypeRef ret, const std::vector<std::string>& binders,
                          const logos::compiler::StrMap<TypeRef>& s) {
        ApartCall out;
        // Every region a type argument carries, a projection's too (`P::Searcher<'a>`: the region walk
        // of the binders stops at a projection, the capture does not).
        std::unordered_set<std::string> carried;
        std::function<void(TypeRef, int)> carry = [&](TypeRef t, int d) {
            if (!t || d > 24) return;
            collect_param_regions_(t, carried);
            if (t.kind() == LogosType::Kind::AssocType) {
                for (auto& l : t.lifetime_args()) if (!l.empty()) carried.insert(std::string(l));
                carry(t.assoc_base(), d + 1);
            }
            if (t.pointee()) carry(t.pointee(), d + 1);
            if (t.elem()) carry(t.elem(), d + 1);
            for (auto a : t.type_args()) carry(a, d + 1);
            if (t.kind() == LogosType::Kind::Tuple) for (auto e : t.tuple_elems()) carry(e, d + 1);
        };
        for (auto& [k, v] : s) carry(v, 0);
        logos::compiler::StrMap<std::string> ren;
        for (auto& b : binders) {
            if (carried.count(b)) {
                std::string nb = b + "#" + std::to_string(++apart_seq_);
                ren[b] = nb;
                out.back[nb] = b;
                out.binders.push_back(nb);
            } else out.binders.push_back(b);
        }
        for (auto p : decl) {
            TypeRef q = (p && !ren.empty()) ? subst_type_sema(p, {}, ren) : p;
            out.decl.push_back(q);
            out.pts.push_back(q && !s.empty() ? subst_type_sema(q, s) : q);
        }
        TypeRef r = (ret && !ren.empty()) ? subst_type_sema(ret, {}, ren) : ret;
        out.ret = r && !s.empty() ? subst_type_sema(r, s) : r;
        out.ret_decl = r;
        out.tsub = s;
        return out;
    }
    // A binder renamed apart that the instantiation left unbound keeps its own name.
    static void unapart_(logos::compiler::StrMap<std::string>& ls, const logos::compiler::StrMap<std::string>& back) {
        for (auto& [nb, b] : back) if (!ls.count(nb)) ls[nb] = b;
    }
    uint64_t apart_seq_ = 0;
    TypeRef subst_call_ret_lts_(const std::vector<TypeRef>& param_types,
                                const std::vector<std::string>& lifetime_params,
                                const std::vector<lir::LExprPtr>& args,
                                TypeRef ret,
                                const logos::compiler::StrMap<std::string>* back = nullptr,
                                const ApartCall* ac = nullptr) {
        if (!ret) return ret;
        // Elision fills the slots the DECLARED result leaves (`-> In<'a, C>` has none): a region a
        // type argument brings (`C = &'l T`, a body borrow) is the argument's, never the elided one.
        const bool decl_form = ac && ac->ret_decl && !ac->tsub.empty();
        if (!lifetime_params.empty()) {
            logos::probe::census("subst.call.site");
            auto ls = build_call_lt_subst_(param_types, lifetime_params, args, ret);
            if (back) unapart_(ls, *back);
            // A binder no argument fixes (`fn str_from_raw<'a>(p: *const u8, n: usize) -> &'a str`)
            // is the caller's free choice (rustc): an inference region at this call.
            for (auto& lp : lifetime_params) {
                const std::string n_ = lp.starts_with("'") ? lp : "'" + lp;
                if (ls.count(n_) || ls.count(n_.substr(1)) || n_ == "'static") continue;
                bool in_params = false;
                for (auto pt : param_types) in_params = in_params || type_mentions_lt_(pt, n_);
                if (in_params || !type_mentions_lt_(ret, n_)) continue;
                ls[n_] = mint_call_inst();
                ls[n_.substr(1)] = ls[n_];
            }
            if (!ls.empty()) ret = subst_type_sema(ret, {}, ls);
            if (decl_form && !ls.empty()) {
                std::vector<TypeRef> ats;
                for (auto& a : args) ats.push_back(a ? expr_type(a) : TypeRef{});
                return subst_type_sema(fill_elided_ret_(param_types, ats, subst_type_sema(ac->ret_decl, {}, ls),
                                                        /*self_first=*/false), ac->tsub);
            }
        }
        std::vector<TypeRef> ats;
        for (auto& a : args) ats.push_back(a ? expr_type(a) : TypeRef{});
        if (decl_form)
            return subst_type_sema(fill_elided_ret_(param_types, ats, ac->ret_decl, /*self_first=*/false), ac->tsub);
        return fill_elided_ret_(param_types, ats, ret, /*self_first=*/false);
    }
    // ── ELISION AT THE CALL (2026-09-02s) ──────────────────────────────────
    // The callee's own body sees its elided output region minted from the
    // single input region / from `self` (`mint_type_lts_`, sema_decl.cpp);
    // the CALLER saw an empty slot, so `let y: &'static T = id(&STATIC)` had
    // no region to compare. Same rule, read off the ACTUAL arguments: every
    // input region slot (written or elided) is paired with the argument's
    // region at that position; one slot, or `self`'s, is the source.
    void collect_input_regions_(TypeRef pt, TypeRef at,
                                std::vector<std::string>& out, int depth = 0) {
        if (!pt || depth > 24) return;
        using K = LogosType::Kind;
        auto ak = at ? at.kind() : K::Error;
        switch (pt.kind()) {
        case K::Ref: case K::MutRef:
            out.push_back((ak == K::Ref || ak == K::MutRef) ? std::string(at.lifetime())
                                                            : std::string{});
            collect_input_regions_(pt.pointee(), at ? at.pointee() : TypeRef{}, out, depth + 1);
            return;
        case K::Struct: case K::ZonedStruct: case K::Enum: {
            auto pl = pt.lifetime_args();
            auto al = (ak == pt.kind()) ? at.lifetime_args() : std::vector<std::string>{};
            size_t n = std::max(pl.size(), decl_lt_arity_(pt));
            for (size_t i = 0; i < n; ++i)
                out.push_back(i < al.size() ? al[i] : std::string{});
            auto pa = pt.type_args();
            auto aa = (ak == pt.kind()) ? at.type_args() : std::vector<TypeRef>{};
            for (size_t i = 0; i < pa.size(); ++i)
                collect_input_regions_(pa[i], i < aa.size() ? aa[i] : TypeRef{}, out, depth + 1);
            return;
        }
        case K::Tuple: {
            auto pe = pt.tuple_elems();
            auto ae = (ak == K::Tuple) ? at.tuple_elems() : std::vector<TypeRef>{};
            for (size_t i = 0; i < pe.size(); ++i)
                collect_input_regions_(pe[i], i < ae.size() ? ae[i] : TypeRef{}, out, depth + 1);
            return;
        }
        case K::UnsizedSlice: case K::Array:
            collect_input_regions_(pt.elem(), (ak == pt.kind()) ? at.elem() : TypeRef{}, out, depth + 1);
            return;
        default: return;
        }
    }
    TypeRef fill_elided_regions_(TypeRef t, const std::string& r, int depth = 0) {
        if (!t || depth > 24) return t;
        using K = LogosType::Kind;
        switch (t.kind()) {
        case K::Ref: case K::MutRef: {
            auto inner = fill_elided_regions_(t.pointee(), r, depth + 1);
            std::string lt(t.lifetime());
            if (!lt.empty() && inner == t.pointee()) return t;
            return make_ref(t.kind() == K::MutRef, inner, lt.empty() ? r : lt);
        }
        case K::Tuple: {
            std::vector<TypeRef> es; bool changed = false;
            for (auto e : t.tuple_elems()) {
                auto ne = fill_elided_regions_(e, r, depth + 1);
                changed |= (ne != e); es.push_back(ne);
            }
            return changed ? make_tuple_type(std::move(es)) : t;
        }
        case K::Struct: case K::ZonedStruct: case K::Enum: {
            std::vector<std::string> lts = t.lifetime_args();
            size_t arity = decl_lt_arity_(t);
            bool changed = lts.size() < arity;
            if (changed) lts.resize(arity);
            for (auto& l : lts) if (l.empty()) { l = r; changed = true; }
            std::vector<TypeRef> as;
            for (auto a : t.type_args()) {
                auto na = fill_elided_regions_(a, r, depth + 1);
                changed |= (na != a); as.push_back(na);
            }
            if (!changed) return t;
            if (t.kind() == K::Enum)
                return make_generic_enum(t.enum_name(), std::move(as), std::move(lts), t.pkg_name());
            if (t.kind() == K::ZonedStruct)
                return make_generic_datatype(t.struct_name(), std::move(as), std::move(lts), t.pkg_name());
            return make_generic_struct(t.struct_name(), std::move(as), std::move(lts), t.pkg_name());
        }
        default: return t;
        }
    }
    // A region an impl header elides (`impl Br<&str> for S`) is one of the
    // impl's own lifetime parameters (Rust's `'_` in a header). While a trait's
    // default method is collected or lowered for the impl, each trait parameter
    // whose argument elides one is bound with that region NAMED, so `key: K` and
    // `-> K` carry the impl's region rather than one elided again per position
    // of the default's signature (which tied `-> K` to `&self`). Restores the
    // bindings and the impl's lifetime list when the guard dies.
    struct ElidedHeaderRegions {
        SemaChecker* sc = nullptr;
        std::vector<std::pair<std::string, TypeRef>> saved;
        size_t lt_mark = 0;
        ElidedHeaderRegions() = default;
        ElidedHeaderRegions(ElidedHeaderRegions&& o) noexcept
            : sc(o.sc), saved(std::move(o.saved)), lt_mark(o.lt_mark) { o.sc = nullptr; }
        ElidedHeaderRegions& operator=(ElidedHeaderRegions&&) = delete;
        ~ElidedHeaderRegions() {
            if (!sc) return;
            for (auto& [n, t] : saved) sc->current_type_params_[n] = t;
            sc->current_impl_lifetime_params_.resize(lt_mark);
        }
    };
    ElidedHeaderRegions name_elided_header_regions_(const std::vector<TypeParam>& tparams,
                                                    const std::vector<TypeRef>& args) {
        ElidedHeaderRegions g;
        g.sc = this;
        g.lt_mark = current_impl_lifetime_params_.size();
        for (size_t pi = 0; pi < tparams.size() && pi < args.size(); ++pi) {
            if (!args[pi]) continue;
            std::string r = std::format("'__impl_elided{}", pi);
            TypeRef named = fill_elided_regions_(args[pi], r);
            if (named == args[pi]) continue;
            const std::string& pn = tparams[pi].name;
            auto it = current_type_params_.find(pn);
            g.saved.emplace_back(pn, it != current_type_params_.end() ? it->second : TypeRef(nullptr));
            current_type_params_[pn] = named;
            current_impl_lifetime_params_.push_back(r);
        }
        return g;
    }
    // A trait's parameters the impl header OMITS are their defaults, read with
    // `Self` the impl's type (`impl PartialEq for V` is `PartialEq<V>`): bound
    // while a default method's signature and body are read; restored after.
    struct TraitParamDefaults {
        SemaChecker* sc = nullptr;
        std::vector<std::pair<std::string, std::optional<TypeRef>>> saved;
        TraitParamDefaults() = default;
        TraitParamDefaults(TraitParamDefaults&& o) noexcept : sc(o.sc), saved(std::move(o.saved)) { o.sc = nullptr; }
        TraitParamDefaults& operator=(TraitParamDefaults&&) = delete;
        ~TraitParamDefaults() {
            if (!sc) return;
            for (auto& [n, t] : saved) {
                if (t) sc->current_type_params_[n] = *t;
                else sc->current_type_params_.erase(n);
            }
        }
    };
    // The trait parameters a bound left out (from index `given`) take their
    // defaults in `s`, read with `Self` = s["Self"] (`T: PartialEq` is `PartialEq<T>`).
    void subst_trait_param_defaults_(const std::vector<TypeParam>& tparams, size_t given,
                                     logos::compiler::StrMap<TypeRef>& s) {   // a SemaSubst
        SemaSubst self_s;
        if (auto st = s.find("Self"); st != s.end() && st->second) self_s["Self"] = st->second;
        for (size_t i = given; i < tparams.size(); ++i)
            if (tparams[i].default_type && !s.count(tparams[i].name))
                s[tparams[i].name] = subst_type_sema(tparams[i].default_type, self_s);
    }
    TraitParamDefaults bind_trait_param_defaults_(const std::vector<TypeParam>& tparams, size_t given) {
        TraitParamDefaults g;
        g.sc = this;
        SemaSubst self_s;
        if (auto st = current_type_params_.find("Self"); st != current_type_params_.end() && st->second)
            self_s["Self"] = st->second;
        for (size_t i = given; i < tparams.size(); ++i) {
            if (!tparams[i].default_type) continue;
            const std::string& pn = tparams[i].name;
            auto it = current_type_params_.find(pn);
            g.saved.emplace_back(pn, it != current_type_params_.end() ? std::optional<TypeRef>(it->second)
                                                                    : std::nullopt);
            current_type_params_[pn] = subst_type_sema(tparams[i].default_type, self_s);
        }
        return g;
    }
    TypeRef fill_elided_ret_(const std::vector<TypeRef>& param_types,
                             const std::vector<TypeRef>& arg_types,
                             TypeRef ret, bool self_first) {
        if (!ret) return ret;
        std::vector<std::string> regs;
        std::string src;
        for (size_t i = 0; i < param_types.size() && i < arg_types.size(); ++i) {
            collect_input_regions_(param_types[i], arg_types[i], regs);
            if (i == 0 && self_first && !regs.empty()) src = regs.front();
        }
        if (src.empty() && regs.size() == 1) src = regs.front();
        if (src.empty()) return ret;
        logos::probe::census("stland.call.elided_ret");
        return fill_elided_regions_(ret, src);
    }

    // `family` is TypeRef::FnFamily; Unstated (the default) interns exactly as
    // before, so the four synthesis callers are untouched. See FN_FAMILY_SHIFT.
    TypeRef make_closure_type(std::vector<TypeRef> params, TypeRef ret,
                              TypeRef::FnFamily family = TypeRef::FnFamily::Unstated,
                              uint32_t literal_id = 0,
                              std::vector<TypeRef> captures = {},
                              std::string def_path = {},
                              std::vector<TypeRef> parent_args = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::Closure;
        t.struct_name = std::move(def_path);   // ADR 0053 D3: a literal's def-path, `<item>$<index>`; the mangler's key
        t.type_args = std::move(parent_args);  // ADR 0053 N5: generic over its parent's parameters, as rustc's
        t.closure_params = std::move(params);
        t.closure_ret = ret;
        // ADR 0029 S2 — the env IS the type. Only a literal passes captures;
        // every erased form leaves the slot absent, which is how a consumer
        // tells "no env recorded" from "an empty env".
        t.closure_captures = std::move(captures);
        uint64_t cv = 0;
        if (family != TypeRef::FnFamily::Unstated)
            cv |= uint64_t(family) << TypeRef::FN_FAMILY_SHIFT;
        if (literal_id)
            cv |= (uint64_t(literal_id) << TypeRef::CLOSURE_ID_SHIFT) &
                  TypeRef::CLOSURE_ID_MASK;
        if (cv) t.const_val = int64_t(cv);
        return pool_->alloc(std::move(t));
    }
    // ADR 0052 D5: the signature of a `dyn Fn*` object, under any handle or as
    // the pointee, as a closure type: the trait's arguments are the parameters,
    // its `Output` binding the result. Null for any other type.
    TypeRef fn_object_sig_(TypeRef t) {
        const HandleKind h = t ? TypeRef(t).handle_kind() : HandleKind{};
        if (h.fn == TypeRef::FnFamily::Unstated) return nullptr;
        TypeRef ret = dyn_bound_assoc_(h.object, "Output");
        return make_closure_type(TypeRef(h.object).type_args(), ret ? ret : void_t());
    }
    // ADR 0053 D3: a literal's def-path, `<enclosing item's symbol>$<index>`: a link symbol, stable per item. The
    // item is escaped (`_` `_u`, `$` `_d`, `.` `_p`): its `__g__`, `$$` and `.` must not read as the outer symbol's.
    // ADR 0053 N5: the type parameters of the item whose body is lowered, as
    // type variables: a literal's type is generic over them (rustc), so each
    // instance of the item has its own closure type.
    std::vector<TypeRef> closure_parent_args_() {
        std::vector<TypeRef> r;
        for (auto& n : cur_fn_tparams_) r.push_back(make_typevar(n));
        return r;
    }
    std::string closure_def_path_() {
        const std::string& item = cur_fn_symbol_.empty() ? cur_package_ : cur_fn_symbol_;
        std::string r;
        for (char c : item) r += c == '_' ? "_u" : c == '$' ? "_d" : c == '.' ? "_p" : std::string(1, c);
        return r + "$" + std::to_string(closure_index_[item]++);
    }
    // ADR 0029 S1: a literal's type identity. FNV-1a over (package, closure id),
    // never a counter — the same ground def_table.hpp gives for DefId: a counter
    // is per-COMPILATION, and a closure arriving from an archive would collide
    // with a local one minted in the same order. Never 0: 0 means "no identity",
    // which is what the ERASED forms (`dyn Fn*`, a written `|T| -> R`) mint.
    static uint32_t closure_literal_identity(std::string_view pkg, std::string_view id) {
        uint64_t h = 1469598103934665603ull;
        auto mix = [&](uint8_t b) { h ^= b; h *= 1099511628211ull; };
        for (char c : pkg) mix(uint8_t(c));
        mix(0x1f);
        for (char c : id) mix(uint8_t(c));
        uint32_t v = uint32_t(h ^ (h >> 32));
        return v ? v : 1u;
    }
    TypeRef make_fn_ptr_type(std::vector<TypeRef> params, TypeRef ret) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::FnPtr;
        t.closure_params = std::move(params);
        t.closure_ret = ret ? ret : void_t();
        return pool_->alloc(std::move(t));
    }
    // Phase 1B-12: unsize coercion `&[T; N]` / `&mut [T; N]` / `*const [T; N]`
    // / `*mut [T; N]` → a pointer to `[T]`. Builds the fat-pointer payload
    // from the array reference's data ptr and the compile-time-known length N.
    // Returns true if coercion was applied.
    bool try_coerce_array_ref_to_slice(lir::LExprPtr& arg, TypeRef expected) {
        if (!arg || !expected) return false;
        TypeRef et(expected);
        // ADR 0055 D1: the target is a pointer to `[T]` (`&[T]`, `&mut [T]`, `*const [T]`, `*mut [T]`).
        const TypeRef raw_sp = slice_pointee_of(et);
        if (!raw_sp || raw_sp.kind() != LogosType::Kind::UnsizedSlice) return false;
        const bool raw_tgt = et.kind() == LogosType::Kind::Ptr;
        const bool et_mut = et.kind() == LogosType::Kind::MutRef || (raw_tgt && et.mut_ptr());
        TypeRef at(expr_type(arg));
        if (!at) return false;
        bool is_ref_or_ptr =
            at.kind() == LogosType::Kind::Ref ||
            at.kind() == LogosType::Kind::MutRef ||
            at.kind() == LogosType::Kind::Ptr;
        if (!is_ref_or_ptr) return false;
        TypeRef pointee = at.pointee();
        if (!pointee || pointee.kind() != LogosType::Kind::Array) return false;
        // ELEMENT IDENTITY, not compatibility. types_compatible allows the
        // scalar widening that is fine for values and fatal for memory:
        // `&[i32; N]` "compatible with" `&[i64]` would reinterpret the buffer
        // at the wrong stride and read garbage upper bits (T0-5). A slice
        // aliases raw memory, so its element type must match EXACTLY.
        //
        // A HOLE (`&[_]`) is not a comparison, it is a request: fill it from
        // the array's element. An IntLit element likewise adopts the hinted
        // concrete element (the literal has no committed width yet) — that is
        // value typing, not memory reinterpretation: the array is BUILT at
        // the adopted width, not viewed at a different one.
        TypeRef want_elem = raw_sp.elem();
        TypeRef have_elem = pointee.elem();
        if (want_elem && TypeRef(want_elem).kind() == LogosType::Kind::InferredType) {
            want_elem = have_elem;
        } else if (have_elem && want_elem &&
                   TypeRef(have_elem).kind() == LogosType::Kind::IntLit &&
                   is_integer_kind(TypeRef(want_elem).kind()) &&
                   TypeRef(want_elem).kind() != LogosType::Kind::IntLit) {
            // adopt below via the arg rewrite: the slice takes the hinted
            // element; codegen already widens IntLit array elements in place.
            // C-LIT: an array VARIABLE's element is an inference variable —
            // solve it, so the array itself is built at the slice's width.
            if (is_lit_var_(have_elem)) {
                lit_solve_(have_elem, want_elem);
                builder().retype_expr(arg, lit_zonk_(expr_type(arg)));
            }
        } else if (!types_equal(have_elem, want_elem)) {
            return false;
        }
        // A `&mut [T; N]` PLACE (`*m` at `m: &mut &mut [T; N]`, a binding) is reborrowed before it
        // decays, as Rust's coercion site does: the decay would move it out.
        if (at.kind() == LogosType::Kind::MutRef)
            try_implicit_reborrow_mut(arg, et_mut ? at : make_ref(false, pointee));
        int64_t n = static_cast<int64_t>(pointee.arr_size());
        // B6/P2-11: carry the source's mutability — `&mut [T;N]` (or `*mut`)
        // decays to a `&mut [T]` slice, `&[T;N]` to a shared `&[T]`. Without
        // this a `&mut arr` arg would become a shared slice and be (wrongly)
        // rejected against a `&mut [T]` param.
        bool src_mut = at.kind() == LogosType::Kind::MutRef ||
                       (at.kind() == LogosType::Kind::Ptr && at.mut_ptr());
        // Build a slice_lit using the ref/ptr value as the data ptr and N as
        // the length. arg holds the address expression; reuse it directly.
        // want_elem: the hole-filled element when expected was `&[_]`.
        // A SYMBOLIC length (`&[T; N]` in a `<const N: usize>` body) is the
        // const parameter's value, which mono bakes per instance
        // (`__const_param:N`, as a written `N` is). Its arr_size() is 0: the
        // literal made every such slice EMPTY — `a.iter()` over `&[i64; N]`
        // summed to 0.
        lir::LExprPtr len;
        if (std::string_view asv = pointee.arr_size_var(); !asv.empty() && pointee.arr_size() == 0 &&
            std::all_of(asv.begin(), asv.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '_'; }))
            len = builder().var_ref("__const_param:" + std::string(asv), prim(LogosType::Kind::I64));
        else
            len = builder().lit_int(n, prim(LogosType::Kind::I64));
        // The decayed slice keeps the SOURCE ref's region. `make_slice_type`
        // has always taken a lifetime; this call never passed one, so every
        // `&[T; N]` -> `&[T]` decay produced a region-less slice and the
        // comparison downstream had nothing to compare: a LOCAL array passed
        // to `fn want(x: &'static [i64])` was admitted in BOTH directions.
        if (raw_tgt && !src_mut && et_mut) return false;
        arg = builder().slice_lit(std::move(arg), std::move(len),
                                  raw_tgt ? make_ptr(et_mut, make_unsized_slice_type(want_elem))
                                          : make_slice_type(want_elem, src_mut, std::string(at.lifetime())));
        return true;
    }
    // Inverse of the above. `&arr` over an array *variable* is lowered
    // context-free to a fat-pointer slice `&[T]` (sema_expr.cpp `&array_var`
    // branch) — discarding the precise `&[T; N]` type. When the parameter
    // actually wants `&[T; N]` (a ref-to-array), recover it: the slice_lit's
    // base is the `addr_of(arr)`, so re-synthesize a fresh `&[T; N]` addr_of
    // from the array var's name. Soundness: re-look up the var to confirm it
    // is an array whose real size == N (else a `[T; M]` var would be retyped
    // to a wrong-length `&[T; N]`). Only the shared `&` case (Kind::Ref / Ptr);
    // a shared slice never satisfies a `&mut [T; N]` param.
    // Every coercion a WRITE to a typed place performs. `let x: T = e` grew
    // these one at a time; plain assignment, field writes and index/deref
    // writes grew NONE, so `s.f = &arr` (f: &[T]) was a type error while
    // `let f: &[T] = &arr` was not. Same target type, same source expression,
    // different answer depending on the statement form.
    // Returns true iff `rhs` was rewritten.

    bool try_coerce_slice_to_array_ref(lir::LExprPtr& arg, TypeRef expected) {
        if (!arg || !expected) return false;
        TypeRef et(expected);
        if (et.kind() != LogosType::Kind::Ref &&
            et.kind() != LogosType::Kind::Ptr) return false;
        TypeRef pointee = et.pointee();
        if (!pointee || pointee.kind() != LogosType::Kind::Array) return false;
        TypeRef at(expr_type(arg));
        TypeRef asp = at && at.kind() != LogosType::Kind::Ptr ? slice_pointee_of(at) : TypeRef{};
        if (!asp || !asp.elem()) return false;
        if (!types_compatible(asp.elem(), pointee.elem())) return false;
        auto xref = expr_ref_of(arg);
        if (!xref || xref.kind() != lir_schema::expr::Code::SliceLit) return false;
        auto base = lir_view::ESliceLitView{xref}.base();
        if (!base || base.kind() != lir_schema::expr::Code::AddrOf) return false;
        std::string var_name(lir_view::EAddrOfView{base}.var_name());
        if (var_name.empty()) return false;
        auto vt = lookup(var_name);
        if (!vt || TypeRef(vt).kind() != LogosType::Kind::Array) return false;
        if (TypeRef(vt).arr_size() != pointee.arr_size()) return false;
        arg = builder().addr_of(var_name, expected, lir_view::EAddrOfView{base}.origin());
        return true;
    }
    // G158-7: does an `&T` / `&mut T` argument satisfy a `&dyn Trait`
    // (TraitObject) parameter by an unsizing coercion? True when the pointee
    // is either (a) a TypeVar whose in-scope bound-closure includes the
    // trait, or (b) a concrete struct/enum that implements the trait. The arg
    // expr is NOT rewritten — mlir-gen's call-site `coerce_to_dyn` builds the
    // fat pointer (keying on the arg's still-`&T` type). Defined in
    // sema_expr.cpp (needs find_trait_iter_scoped / impls_).
    bool ref_arg_satisfies_dyn(TypeRef at, TypeRef pt);
    bool ref_arg_satisfies_dyn_impl_(TypeRef at, TypeRef pt);
    // `C` at `dyn P<Out = T>`: the first binding C's impl does not meet, as rustc's
    // E0271 sentence ("type mismatch resolving `<C as P>::Out == T`"); empty when all hold.
    std::string dyn_binding_mismatch_(TypeRef payload, TypeRef obj);
    // logos-core 2.4(c): enforce `+ Send` / `+ Sync` auto-trait bounds on a
    // dyn target at coercion sites. types_compatible's Struct→TraitObject
    // branch is a blanket-accept (impl check deferred), so this is the
    // soundness gate that emits a specific diagnostic when the source's
    // pointee doesn't structurally satisfy the bound.
    void check_dyn_auto_bounds_at_coercion(lir_view::ExprRef arg, TypeRef pt);
    void check_object_lifetime_bound(lir_view::ExprRef arg, TypeRef pt, TypeRef pdyn,
                                     const std::function<TypeRef(TypeRef)>& peel);

    // If param `pt` is a trait-object (`&dyn Trait` / `&mut dyn Trait`) and
    // `arg` is a `&Concrete`/`&mut Concrete` that satisfies the trait (directly
    // or via a blanket impl), wrap `arg` in an explicit dyn-coercion cast so it
    // unsizes to the fat pointer — Rust's implicit unsized coercion in argument
    // position. Returns true if it coerced. Generalises the array-element
    // coercion (a4d23821) to any call/method-arg position. No-op when `arg`
    // already fits `pt` or `pt` is not a trait object.
    bool unsize_coerce_(lir::LExprPtr& e, TypeRef pt);
    bool trait_reaches_(const std::string& sub, const std::string& super);
    // A TUPLE or ARRAY literal's slot types have no second source: mlir-gen
    // reads them off the LITERAL NODE's own type (tuple_llvm_type / gen_arr_lit's
    // `logos_elem`), unlike a struct field, whose type comes from the struct
    // declaration and is therefore right in every context. So an implicit unsize
    // (`&Concrete` into a `&dyn Trait` slot) inside one of those literals must be
    // recorded HERE, at the coercion site, or the literal keeps the thin type and
    // every consumer (layout, call ABI, `t.0.method()`, `arr[i].method()`) reads
    // a 16-byte fat pair out of an 8-byte object. Returns true iff it stamped.
    // One aggregate slot: does `tgt` accept `at` only via a `&Concrete` → `&dyn
    // Trait` unsize? (A pure type question — unsize_coerce_ cannot answer it:
    // it opens with a types_compatible early-out that blanket-accepts exactly
    // this pair.)
    bool aggregate_slot_needs_unsize(TypeRef at, TypeRef tgt);
    // Stamp `target` onto a tuple/array literal IN PLACE, walking match arms /
    // if branches / block results to reach the literal where it sits.
    bool retype_aggregate_lit_to(lir_view::ExprRef er, TypeRef target);
    // CoerceUnsized for a smart-pointer/wrapper struct: `Rc<A>` → `Rc<dyn Tr>`
    // (same struct, a field unsizes sized→DstRef/TraitObject/slice). Rebuilds
    // `e` in place via struct_lit, coercing the changed field. Returns true iff
    // applied. Shared by explicit `as` (lower_cast) and the implicit coercion
    // points (arg / let / return). One field changes type; a struct of several fields is cast whole.
    bool try_struct_unsize_coerce(lir::LExprPtr& e, TypeRef target);
    // ADR 0055 D5: the lang `CoerceUnsized` impl of a struct, read structurally; the unsize pairs to `pairs`.
    bool coerce_unsized_(TypeRef src, TypeRef tgt, std::vector<std::pair<TypeRef, TypeRef>>* pairs = nullptr);
    bool coerce_unsized_any_(TypeRef s, TypeRef t, std::vector<std::pair<TypeRef, TypeRef>>* pairs);
    bool unsize_shape_(TypeRef c, TypeRef d, std::vector<std::pair<TypeRef, TypeRef>>* pairs);
    bool user_struct_unsize_admit_(TypeRef src, TypeRef target);
    // NotGeneral: an impl answers, for one region where the object's `for<'a>` binder needs every one.
    enum class UnsizeOb : uint8_t { Holds, Trait, Send, Sync, NotGeneral };
    std::string not_general_msg_(TypeRef pointee, TypeRef obj) {
        return std::format("implementation of `{}` is not general enough: `{}` implements it for one region, and "
                           "`{}` needs it for every region its `for<..>` binds", TypeRef(obj).trait_name(),
                           type_display(pointee), type_display(obj));
    }
    UnsizeOb unsize_obligation_(TypeRef pointee, TypeRef pt);
    UnsizeOb auto_obligations_(TypeRef pointee, TypeRef pt);   // R4p deletes it (ADR 0055 D8)
    // The one argument node a by-value `IntoIterator::into_iter(v)` desugar
    // passes: a `&mut` there MOVES, so try_implicit_reborrow_mut leaves it be.
    const uint8_t* no_reborrow_arg_ = nullptr;
    bool try_implicit_reborrow_mut(lir::LExprPtr& arg, TypeRef pt,
                                   bool allow_downgrade = true);

    // Single chokepoint that binds a method receiver to its formal `self`
    // slot: implicit reborrow (Rust auto-reborrow at method-recv coercion
    // sites, downgrade DISABLED so `&mut Self` doesn't get downgraded to
    // `&Self` — that would dispatch through the wrong impl key for
    // `impl X for &mut M`-style ref-impls) and by-value-self move tracking.
    // Every method-dispatch path calls this so the pair can't drift.
    void bind_method_receiver(lir::LExprPtr& recv, TypeRef formal_self);

    // Canonical arg→param coercion pipeline. The 8 implicit coercions Logos
    // applies at coercion sites — `bare_enum → typed_enum`, closure literal
    // → fn-ptr, `&[T;N] ↔ &[T]`, `&dyn Sub → &dyn Super`, `&Concrete →
    // &dyn Trait`, `&mut T` auto-reborrow, integer widening — are all
    // individually-callable helpers, and the ORDER they run in is the
    // chokepoint that used to drift across ~15 hand-rolled call sites. This
    // helper enshrines the canonical order in one place; each call site
    // declares which coercions it wants via a flag mask (Standard = all 8,
    // Minimal = reborrow + widen for sites where the type-coerce surface is
    // intentionally narrow). Adding a new coercion in the future = one edit
    // here, not 15.
    //
    // Sites kept INLINE (deliberately not converted): struct-literal field
    // assignment (Rust MOVES — no reborrow), the `widen-first` struct-
    // method exact path which uses a different order, and the
    // `unsize_coerce_-after-widen` trait-method / generic-method-arg
    // sites — those orderings have been load-bearing under the suite and
    // pinning them with a comment is cheaper than provably-equivalent flag
    // expansion. Adding a flag to this helper to express them would defeat
    // the foundation's value (one canonical order).
    enum CoerceFlag : uint32_t {
        CFLAG_NONE             = 0,
        CFLAG_BARE_ENUM        = 1u << 0,  // try_retype_bare_enum_arg
        CFLAG_CLOSURE_TO_FNPTR = 1u << 1,
        CFLAG_ARRAY_TO_SLICE   = 1u << 2,  // try_coerce_array_ref_to_slice
        CFLAG_SLICE_TO_ARRAY   = 1u << 3,  // try_coerce_slice_to_array_ref
        CFLAG_DYN_UPCAST       = 1u << 4,  // unsize_coerce_ (an upcast)
        CFLAG_ARG_TO_DYN       = 1u << 5,  // unsize_coerce_
        CFLAG_IMPLICIT_REBORROW = 1u << 6, // try_implicit_reborrow_mut
        CFLAG_WIDEN_INT        = 1u << 7,
        // Side CHECKS, not coercions. They were unconditional in the pipeline
        // executor — argument-position semantics grafted onto every caller.
        // As flags they are table rows like everything else: an assignment
        // position must not get E0507 until the checker understands Copy
        // bounds there (stdlib iter.logos:1842 is the evidence:
        // `self.buf[j] = self.buf[j+1]` under a Copy-bounded T).
        CFLAG_CHECK_E0507      = 1u << 8,  // move-out-of-borrowed-place check
        CFLAG_CHECK_DYN_BOUNDS = 1u << 9,  // dyn auto-trait bound enforcement
        CFLAG_ACCEPT_REF_DYN   = 1u << 11, // accept ref_arg_satisfies_dyn (G158-7)
        CFLAG_SKIP_UNRESOLVED  = 1u << 12, // skip TypeVar/AssocType FORMALS —
                                           // call rows only: mono re-judges an
                                           // instantiated arg, but a let/GAT
                                           // annotation is judged HERE (the
                                           // gat_bounds_violation refusal
                                           // vanished when this was universal)
        CFLAG_DEREF_COERCE     = 1u << 13, // try_deref_coerce: `&&T` / `&Box<T>` → `&T` (Rust deref coercion)
        CFLAG_ACCEPT_SD_THIN   = 1u << 10, // accept sd_thin_compatible pairs
                                           // (thin one-repr receiver forms) —
                                           // the call family's extra acceptor
        CFLAG_STANDARD = CFLAG_BARE_ENUM | CFLAG_CLOSURE_TO_FNPTR |
                         CFLAG_ARRAY_TO_SLICE | CFLAG_SLICE_TO_ARRAY |
                         CFLAG_DYN_UPCAST | CFLAG_IMPLICIT_REBORROW |
                         CFLAG_WIDEN_INT |
                         CFLAG_CHECK_E0507 | CFLAG_CHECK_DYN_BOUNDS,
        CFLAG_MINIMAL  = CFLAG_IMPLICIT_REBORROW | CFLAG_WIDEN_INT,
    };
    // ── expect_type: the ONE judgment ───────────────────────────────────
    // WHERE an expression meets an expected type. The position is the only
    // thing allowed to vary coercion behaviour, and it does so through
    // mask_for()'s single table — never through per-site code. A syntax node
    // may CALL this; it may not re-implement any part of it.
    enum class CoercePos : uint8_t {
        CallArg,          // plain fn call argument
        GenericArg,       // call argument at a by-value type-parameter formal
                          // (`fn g<T>(x: T)`): no reborrow, Rust MOVES a `&mut`
        MethodArg,        // struct/trait method argument (order pinned by suite)
        ClosureArg,       // closure / fn-ptr call argument
        LetInit,          // let x: T = e
        PlaceWrite,       // x = e, s.f = e, a[i] = e, *p = e
        StructLitField,   // S { f: e } — no reborrow: Rust MOVES here
        TupleElem,        // tuple literal element under a hint
        ArrayElem,        // array literal element under a hint
        Return,           // return e / implicit tail (Box→dyn consume here)
        BranchArm,        // if/match arm against the surrounding expectation
        ConstInit,        // const/static initializer
        Operand,          // an operand of a larger construct (compound-assign
                          // RHS): verdict + widen only — reborrow/unsize make
                          // no sense for `place op rhs`
    };
    static uint32_t mask_for(CoercePos pos);
    bool try_deref_coerce(lir::LExprPtr& e, TypeRef pt);
    // No type variable / projection / error anywhere inside: usable as an
    // expected-type hint (`let` annotations, struct fields, call arguments).
    // An expected type's argument binds a parameter unless it holds a hole (`_`, an
    // inference variable not yet solved, an error): a rigid type parameter of the
    // enclosing item is a type like any other.
    static bool shape_arg_binds_(TypeRef t, int d = 0) {
        if (!t) return false;
        if (d > 12) return true;
        const auto k = TypeRef(t).kind();
        if (k == LogosType::Kind::Error || k == LogosType::Kind::InferredType) return false;
        if (k == LogosType::Kind::TypeVar && is_infer_var_name_(TypeRef(t).type_var_name())) return false;   // an inference variable
        if (TypeRef(t).pointee() && !shape_arg_binds_(TypeRef(t).pointee(), d + 1)) return false;
        if (TypeRef(t).elem() && !shape_arg_binds_(TypeRef(t).elem(), d + 1))
            return false;
        for (auto a : TypeRef(t).type_args()) if (!shape_arg_binds_(a, d + 1)) return false;
        if (k == LogosType::Kind::Tuple)
            for (auto e : TypeRef(t).tuple_elems()) if (!shape_arg_binds_(e, d + 1)) return false;
        return true;
    }
    // Does `t` mention a type parameter declared in scope (not an inference variable)?
    bool mentions_declared_param_(TypeRef t, int d = 0) const {
        if (!t || d > 12) return false;
        // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the signature being
        // checked — see SemaChecker::normalize_assoc_eq for the full ground.
        if (TypeRef(t).kind() == LogosType::Kind::TypeVar)
            return current_type_params_.count(std::string(TypeRef(t).type_var_name())) > 0;
        if (TypeRef(t).pointee() && mentions_declared_param_(TypeRef(t).pointee(), d + 1)) return true;
        if (TypeRef(t).elem() && mentions_declared_param_(TypeRef(t).elem(), d + 1)) return true;
        for (auto a : TypeRef(t).type_args()) if (mentions_declared_param_(a, d + 1)) return true;
        for (auto e : TypeRef(t).tuple_elems()) if (mentions_declared_param_(e, d + 1)) return true;
        return false;
    }
    static bool type_is_concrete(TypeRef t, int d = 0) {
        if (!t || d > 12) return true;
        const auto k = TypeRef(t).kind();
        if (k == LogosType::Kind::TypeVar || k == LogosType::Kind::AssocType ||
            k == LogosType::Kind::Error || k == LogosType::Kind::InferredType) return false;   // a `_` hole is not a type yet
        if (TypeRef(t).pointee() && !type_is_concrete(TypeRef(t).pointee(), d + 1)) return false;
        if ((k == LogosType::Kind::Array || k == LogosType::Kind::UnsizedSlice) &&
            !type_is_concrete(TypeRef(t).elem(), d + 1)) return false;
        for (auto a : TypeRef(t).type_args()) if (!type_is_concrete(a, d + 1)) return false;
        if (k == LogosType::Kind::Tuple)
            for (auto e : TypeRef(t).tuple_elems()) if (!type_is_concrete(e, d + 1)) return false;
        return true;
    }

    // Runs the coercion pipeline for `pos`, then verdicts. On mismatch emits
    //   "{ctx}: expected {}, got {}"
    // and returns false. The monopoly on that diagnostic lives HERE: a
    // position that forgets to route through expect_type cannot reject an
    // expression at all, so a new syntax node fails loudly in review, not
    // silently in a user's build.
    // `shown`, when set, is what the message names as expected (see
    // call_param_shown_); the check always uses `expected`.
    bool expect_type(lir::LExprPtr& e, TypeRef expected, CoercePos pos,
                     std::string_view ctx, TypeRef shown = {});
    // The argument judgment every call site shares: expect_type (the
    // position's coercions and verdict), variance of the COERCED argument
    // against `var_to` (the formal instantiated for this call; empty = not
    // asked), and every unsuffixed literal in it against the formal's width.
    // `at` names the slot ("call to 'f' arg 1").
    bool expect_arg_(lir::LExprPtr& e, TypeRef pt, CoercePos pos, const std::string& at,
                     TypeRef shown, TypeRef var_to);
    // The arguments of a call THROUGH a callable value (fn pointer, fn item,
    // closure) — `f(..)`, `(e)(..)`, `s.f(..)` alike: arity, then each argument
    // against the parameter. A C-variadic pointer takes more, each one an
    // argument C's default promotions pass (check_c_variadic_arg_).
    void check_callable_args_(TypeRef callee_t, std::vector<lir::LExprPtr>& args,
                              const char* kind_str, const logos::compiler::StrMap<std::string>& hr = {});
    // E0617: an argument in a C-variadic position must already be what C's
    // default argument promotions produce — no f32, i8/i16/u8/u16, bool, fn item.
    void check_c_variadic_arg_(const lir::LExprPtr& a, std::string_view callee);
    // The least upper bound of two arm types (Rust's CoerceMany without an
    // expectation): one type; fn items / non-capturing closures of one
    // signature → that fn pointer; `&mut T` and `&T` → `&T`; a numeric literal
    // and a number → the number. Empty when there is none.
    TypeRef lub2_(TypeRef a, TypeRef b);
    // `from as to` is in Rust's cast table (numeric, enum/bool/char to int,
    // u8 to char, pointer/address, reference to pointer, fn to pointer/int).
    bool cast_permitted_(TypeRef from, TypeRef to);
    // The one merge of if / match arms into their type. Each live arm is
    // coerced to `hint` (the position's expectation, BranchArm row); the type
    // is the arms' own when they agree, else `hint` when every arm reaches it,
    // else the LUB — closure arms are then cast to the fn pointer. A bare
    // literal arm must fit an integer result (`<what> K: value V does not fit`).
    // `refuse(i, acc, t)` reports arm i with no LUB against the arms before it;
    // `label(i)` names arm i in a fit error. Fn-item and closure arms are cast
    // to a fn-pointer result.
    TypeRef lub_arms_(const std::vector<lir::LExprPtr*>& arms, TypeRef hint,
                      const std::function<std::string(size_t)>& label,
                      const std::function<void(size_t, TypeRef, TypeRef)>& refuse,
                      LogosType::Kind parent = LogosType::Kind::Void);
    // "<at>: value V does not fit in T" for each unsuffixed literal of a
    // literal tree (scalar, array and tuple literals) whose slot in `t` is
    // narrower than its value. `parent` is the kind of the literal holding x:
    // x's own elements are "sub-element"s under a parent of x's kind.
    // `literal_word`: a top-level scalar says "literal value" (the let / return
    // wording), an element says "value".
    void lit_fit_check_(lir_view::ExprRef x, TypeRef t, const std::string& at,
                        LogosType::Kind parent = LogosType::Kind::Void, bool literal_word = false);
    // A literal lower_binop folded (`255 + 1`, B-ex-01): its value, operands and source text.
    struct FoldedLit { int64_t v, l, r; std::string text; };
    std::unordered_map<const uint8_t*, FoldedLit> folded_lits_;
    std::unordered_map<std::string, FoldedLit> folded_lit_vars_;   // by its inference variable `?lK`
    // Why folded literal `x` (value `v`) is out of `t`'s range, as rustc names it: an operand out of
    // range (overflowing_literals) or the operation (arithmetic_overflow). "" for any other literal.
    std::string folded_overflow_(lir_view::ExprRef x, int64_t v, TypeRef t) const {
        auto it = folded_lits_.find(x.addr());
        return it == folded_lits_.end() ? std::string() : folded_overflow_(it->second, v, t);
    }
    std::string folded_overflow_(const FoldedLit& o, int64_t v, TypeRef t) const {
        if (!t || o.v != v) return {};
        const auto k = TypeRef(t).kind();
        for (int64_t opnd : {o.l, o.r})
            if (!intlit_fits(opnd, k))
                return std::format("literal `{}` out of range for `{}` (overflowing_literals)", opnd, type_display(t));
        return std::format("this arithmetic operation will overflow: `{}` = {} does not fit in {} (arithmetic_overflow)",
                           o.text, v, type_display(t));
    }
    // "operator '+': <word> value V does not fit in T", or the folded literal's own reason.
    std::string operand_fit_msg_(std::string_view op, std::string_view word, lir_view::ExprRef x, int64_t v,
                                 TypeRef t) const {
        auto w = folded_overflow_(x, v, t);
        return w.empty() ? std::format("operator '{}': {} value {} does not fit in {}", op, word, v, type_display(t))
                         : std::format("operator '{}': {}", op, w);
    }
    // A value unsized to an expected `dyn` type by a cast (if/match arms, break
    // values, assignments). See the definition.
    TypeRef index_output_type_(TypeRef st);
    // Unsuffixed literal trees stamped with an expected type (also behind `&`).
    bool stamp_literal_tree_(lir_view::ExprRef e, TypeRef target);
    void stamp_literal_behind_ref_(lir::LExprPtr& e, TypeRef expected);

    void coerce_arg_to_param(lir::LExprPtr& arg, TypeRef pt,
                              uint32_t flags = CFLAG_STANDARD);

    // Synthesize a default value for `t` (the body of `<t>::default()`). For an
    // array `[E; N]` this builds `[E::default(); N]` (recursing on E); for a
    // primitive/struct it emits a call to `<t>::default()`'s resolved symbol.
    // Returns null if `t` (or an element) has no Default impl in scope.
    lir::LExprPtr default_value_for(TypeRef t);

    // Retype an incompletely-typed generic enum-literal argument to the
    // parameter's concrete enum spec. A bare `Opt::None` / partially-inferred
    // `Opt::Some(3)` passed directly as a call argument carries no (or
    // `<error>`) type-args, so mlir-gen emits a C-style i32 discriminant where
    // the heap-ptr enum is expected (operand-type mismatch). The parameter type
    // pins the missing args. Mirrors lower_assign's retype
    // ([[baghunt-replace-ref-option-cascade]]). Only fires when the literal's
    // known (non-error) type-args already match the target's, so a genuine
    // mismatch is still rejected downstream.
    // Recursively detect an "incomplete" type: itself a TypeVar/Error, or any
    // nested type-arg / element / pointee that is incomplete. A nested
    // payload-less enum literal `Option::Some(Option::None)` lowers the outer
    // to `Option<Option<TypeVar>>` — the top-level arg is a concrete Enum, but
    // its type-arg is incomplete, so a shallow check would miss it.
    bool enum_arg_unresolved(TypeRef t) {
        if (!t) return true;
        TypeRef tr(t);
        auto k = tr.kind();
        if (k == LogosType::Kind::Error || k == LogosType::Kind::TypeVar) return true;
        // A projection off a type parameter (`X::IntoIter`) pins no more than `X`.
        if (k == LogosType::Kind::AssocType && is_generic_projection(tr)) return true;
        if (k == LogosType::Kind::Enum) {
            auto args = tr.type_args();
            auto [pkg, esi] = enum_of(tr);
            (void)pkg;
            // A generic enum carrying fewer type-args than its declared params
            // (notably ZERO, e.g. a bare `Option`) is incomplete — the inner
            // payload-less variant never had its T pinned.
            if (esi && args.size() < esi->type_params.size()) return true;
            for (auto ta : args)
                if (enum_arg_unresolved(ta)) return true;
        }
        if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct) {
            auto args = tr.type_args();
            auto [pkg, ssi] = struct_of(tr);
            (void)pkg;
            if (ssi && args.size() < ssi->type_params.size()) return true;
            for (auto ta : args)
                if (enum_arg_unresolved(ta)) return true;
        }
        if (k == LogosType::Kind::Tuple)
            for (auto el : tr.tuple_elems())
                if (enum_arg_unresolved(el)) return true;
        if ((k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) && tr.pointee())
            return enum_arg_unresolved(tr.pointee());
        return false;
    }
    // K4-root: pin a (possibly nested) enum-literal expression to a concrete
    // enum type via the LIR mirror, then project the concrete type-args through
    // the matched variant's payload types and recurse into each payload
    // sub-expr that is itself an enum literal. Without recursion, the inner
    // `Option::None` of `Option::Some(Option::None)` stays a bare C-style enum
    // (inline i32) while the outer slot is a heap pointer — deref → SIGSEGV.
    void retype_enum_lit_recursive(lir_view::ExprRef e, TypeRef concrete) {
        using EC = lir_schema::expr::Code;
        auto ek = e.kind();
        if (ek != EC::EnumLit && ek != EC::EnumLitData) return;
        if (!concrete || TypeRef(concrete).kind() != LogosType::Kind::Enum) return;
        lir_mirror_retype_expr(*cur_prog_, e.addr(), concrete);
        if (ek != EC::EnumLitData) return;
        lir_view::EEnumLitDataView v{e};
        std::string en(v.enum_name());
        std::string vn(v.variant());
        auto [pkg, esi] = find_enum_by_name(en);
        (void)pkg;
        if (!esi) return;
        const SemaVariantInfo* vinfo = nullptr;
        for (auto& vv : esi->variants) if (vv.name == vn) { vinfo = &vv; break; }
        if (!vinfo) return;
        SemaSubst subst;
        auto cta = TypeRef(concrete).type_args();
        for (size_t i = 0; i < esi->type_params.size() && i < cta.size(); ++i)
            if (cta[i]) subst[esi->type_params[i].name] = cta[i];
        size_t idx = 0;
        v.each_payload([&](lir_view::ExprRef pe) {
            if (idx < vinfo->payload_types.size()) {
                TypeRef ptt = vinfo->payload_types[idx];
                if (ptt && !subst.empty()) ptt = subst_type_sema(ptt, subst);
                if (ptt && TypeRef(ptt).kind() == LogosType::Kind::Enum)
                    retype_enum_lit_recursive(pe, ptt);
            }
            ++idx;
        });
    }
    bool try_retype_bare_enum_arg(lir::LExprPtr& arg, TypeRef expected) {
        if (!arg || !expected) return false;
        TypeRef at(expr_type(arg)), pt(expected);
        // Peel `&Enum<T>` / `&mut Enum<T>` on the target so a `&Option::None`
        // arg vs `&Option<i32>` formal still triggers retype (the call-arg
        // coercion site may have wrapped pt in a ref). Pre-fix this peel
        // lived only in the local lambda at sema_expr.cpp:3417; folding it
        // here lets the lambda dissolve into the member fn (logos-core 1.2).
        if ((pt.kind() == LogosType::Kind::Ref ||
             pt.kind() == LogosType::Kind::MutRef) && pt.pointee())
            pt = pt.pointee();
        if (at.kind() != LogosType::Kind::Enum ||
            pt.kind() != LogosType::Kind::Enum) return false;
        if (pt.type_args().empty()) return false;
        if (at.enum_name() != pt.enum_name()) return false;
        auto rk = expr_ref_of(arg).kind();
        if (rk != lir_schema::expr::Code::EnumLit &&
            rk != lir_schema::expr::Code::EnumLitData) return false;
        auto aa = at.type_args();
        auto pa = pt.type_args();
        bool incomplete = aa.empty();
        if (!incomplete)
            for (auto ta : aa)
                if (enum_arg_unresolved(ta)) { incomplete = true; break; }
        if (!incomplete) return false;
        for (auto ta : pa)
            if (enum_arg_unresolved(ta)) return false;
        if (!aa.empty()) {
            if (aa.size() != pa.size()) return false;
            for (size_t i = 0; i < aa.size(); ++i)
                if (!enum_arg_unresolved(aa[i]) && !types_compatible(aa[i], pa[i])) return false;
        }
        // Retype the top node (keeps LExpr.type in sync for the post-call
        // compat check) then recurse into nested payload enum-lits. An open
        // inference variable in the old type is SOLVED by this, not dropped.
        if (has_infer_var_(at)) infer_unify_(pt, at);
        builder().retype_expr(arg, pt);
        retype_enum_lit_recursive(expr_ref_of(arg), pt);
        return true;
    }
    // Coerce a non-capturing closure to fn ptr when target type is FnPtr.
    // Returns true if coercion was applied (arg's type is changed to FnPtr).
    bool try_coerce_closure_to_fnptr(lir::LExprPtr& arg, TypeRef expected) {
        TypeRef er(expected);
        if (!arg || !er || er.kind() != LogosType::Kind::FnPtr) return false;
        TypeRef at(expr_type(arg));
        if (!at || at.kind() != LogosType::Kind::Closure) return false;
        auto xref = expr_ref_of(arg);
        if (!xref) return false;
        // A literal becomes the plain function itself; any other value of a
        // capture-free literal's type (a binding, a field) becomes a cast,
        // which codegen lowers to a thunk calling the literal with no env.
        bool literal = xref.kind() == lir_schema::expr::Code::ClosureBox;
        if (literal) {
            if (lir_view::EClosureBoxView{xref}.capture_count() != 0) return false;
        } else if (!at.closure_literal_id() || !at.closure_captures().empty()) {
            return false;
        }
        if (at.closure_params().size() != er.closure_params().size()) return false;
        for (size_t i = 0; i < at.closure_params().size(); ++i)
            if (!types_compatible(at.closure_params()[i], er.closure_params()[i])) return false;
        TypeRef fp_ty = make_fn_ptr_type(at.closure_params(), at.closure_ret());
        arg = literal ? builder().closure_to_fnptr(arg, fp_ty) : builder().cast(arg, fp_ty);
        return true;
    }
    // `lt` — THE REGION SLOT (PROBE ltregslot, PROBES.md 2026-08-31m). Empty
    // for every caller that does not write it, which is every caller unarmed;
    // the field is ignored by compute_type_uid (so `&'a [T]` and `&[T]` stay
    // types_equal, exactly as `&'a T` and `&T` already are) and DISTINGUISHED
    // by builder_equals_typeref (so the two get distinct pool entries and the
    // region survives, exactly as Ref's already does).
    // ADR 0055 D1: `&[elem]` / `&mut [elem]` is Ref / MutRef of `[elem]`.
    TypeRef make_slice_type(TypeRef elem, bool is_mut = false, std::string lt = {}) {
        return slice_ref_of(*pool_, elem, is_mut, std::move(lt));
    }
    // Bare `[T]` — the unsized form. Cannot appear as a value type; only
    // behind a pointer (ADR 0055 D1) or as a `T: ?Sized` substitution.
    TypeRef make_unsized_slice_type(TypeRef elem) { return unsized_slice_of(*pool_, elem); }
    // Phase 1B-4: bare `dyn Trait` — the unsized trait-object form. Mirror
    // of make_unsized_slice_type for dyn. Args may be empty.
    TypeRef make_unsized_dyn_type(std::string_view tname,
                                  std::vector<TypeRef> args = {},
                                  bool req_send = false,
                                  bool req_sync = false,
                                  std::string lt = {},   // lt = the `+ 'a` object-lifetime bound
                                  std::string_view pkg = {}) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::UnsizedDyn;
        t.trait_name = std::string(tname);
        t.pkg_name = std::string(pkg);   // a written name resolves here
        if (pkg.empty()) if (auto* ti = resolve_trait(tname)) t.pkg_name = ti->package;
        t.type_args = std::move(args);
        t.lifetime = std::move(lt);
        // `dyn Trait + Send/Sync`: carry the auto-bound bits in const_val
        // (TRAIT_BOUND_*_BIT) so the bound survives type construction and the
        // unsize-coercion check can enforce it (T1-12 residual — the bits were
        // dropped here, so `Box<dyn T + Send>` ≡ `Box<dyn T>`).
        uint64_t packed = 0;
        if (req_send) packed |= TRAIT_BOUND_SEND_BIT;
        if (req_sync) packed |= TRAIT_BOUND_SYNC_BIT;
        if (packed != 0)
            t.const_val = int64_t(packed);
        return pool_->alloc(std::move(t));
    }
    // Phase 1B-15: recursive sema-side ABI byte-size computation. Mirrors
    // mlir_gen_types.cpp::logos_abi_byte_size but operates over SemaStructInfo /
    // SemaEnumInfo / SemaDatatypeInfo. Used by tail-field-access codegen
    // (Phase 1B-14) to compute the prefix offset for ANY field-shape mix,
    // not just primitives. Returns 8 for unknown/unresolvable types (a
    // conservative pointer-size guess; later layout passes catch real
    // mismatches). Cycle-guarded via `seen` set keyed by struct name.
    uint64_t sema_abi_byte_size(TypeRef t,
                                logos::compiler::StrSet& seen);
    // {size, align} form — the actual computation; sema_abi_byte_size is the
    // size-only view of it. Leaf kinds come from LogosType::scalar_layout so
    // sema, mono and mlir-gen cannot disagree about a primitive's footprint.
    using AbiLayout = logos::compiler::layout::L;
    AbiLayout sema_abi_layout(TypeRef t, logos::compiler::StrSet& seen);
    size_t abi_unrevealed_ = 0;   // opaque types sema_abi_layout met before their hidden type was known
    // Sema's half of the niche rule — the two facts that need sema's registry
    // (`#[non_null]` 8-byte wrapper, a reference's pointee alignment). The
    // eligibility DECISION is `layout::classify_niche`, shared with mlir-gen.
    logos::compiler::layout::ArmDesc sema_niche_arm(TypeRef t,
                                                    logos::compiler::StrSet& seen);
    // `layout::nonnull_word` over sema's registry: the offset of a never-null word inside `t`, or -1.
    int sema_nonnull_word_(TypeRef t, logos::compiler::StrSet& seen);
    // Phase 2-1: cfg!() compile-time predicate evaluation. Walks the
    // ARGS items of a FN_MACRO_CALL with callee="cfg" and returns the
    // boolean truth value. Recursive on `all(...)`/`any(...)`/`not(...)`
    // combinators. Built-in keys (target_pointer_width, target_arch,
    // target_os, target_endian, target_family) resolved against
    // compile-target metadata. `feature = "name"` resolved against
    // `cfg_features_` (populated from --cfg flags / lforge manifest).
    bool evaluate_cfg_predicate(writ::TinyMapView fn_macro_call_node);
    // The single ARG of the cfg!() call is a predicate AST node — could
    // be a parenthesised IDENT (`target_os`), a key=value (e.g.
    // `target_os = "linux"`), or a combinator call (`all(...)`).
    // This helper interprets one predicate node.
    bool evaluate_cfg_node(writ::TinyMapView pred_node);
    // Phase 2-2: evaluate `#[cfg(...)]` attached to an item. Annotation
    // args parsed by the annotation grammar (ANNOT_KV / bare IDENT only
    // for MVP — combinators like `all(...)` not supported in attribute
    // form yet). Multi-arg list treats as conjunction.
    bool evaluate_cfg_annotation(writ::TinyMapView annotation_node);
    // §6.8: shared per-arg evaluator. Handles ANNOT_CALL (all/any/not
    // combinators — recursive), ANNOT_KV (key=lit), and bare-NAME
    // (flag). Called by evaluate_cfg_annotation for each entry of the
    // top-level annot_args list, and by itself for the children of an
    // ANNOT_CALL.
    bool evaluate_cfg_arg(writ::TinyMapView arg_node);
    // §6.8 / T0-6: the single conditional-compilation gate for an item's
    // accumulated annotation list — cfg_attr activation (mutates the list)
    // followed by cfg evaluation. Returns true when the item must be
    // dropped. Shared by the collection AND lowering walks.
    bool cfg_attrs_drop_item(std::vector<writ::TinyMapView>& pending_annots);
    // A LIST other than the item stream — a block's statements, a match's
    // arms, a struct's fields, an enum's variants — with its outer attributes
    // applied: an ANNOTATION entry attaches to the next entry, a false
    // `#[cfg(..)]` drops it (cfg_attrs_drop_item), every other attribute there
    // is inert; inner attributes are dropped. See sema.cpp.
    std::vector<writ::TinyMapView> cfg_live_entries_(writ::ArrayView items);
    // logos-core 1.3: fill `_` holes in a let-annotation from the RHS type.
    TypeRef fill_inferred_from_rhs(TypeRef ann, TypeRef rhs);
    // WF of a struct type in a SIGNATURE whose type argument is a type
    // parameter the struct bounds by a trait carrying the struct's own
    // lifetime (`struct H<'a, R: Tr<'a>>`): `H<'l, R>` needs `R: Tr<'l>` in
    // scope. An elided `'l` is a fresh region no declared `R: Tr<'a>` names
    // (rustc E0308, trait-method-return-lifetime-mismatch).
    void check_struct_bound_lifetimes_(TypeRef t, const std::string& where, int depth = 0) {
        using K = LogosType::Kind;
        if (!t || depth > 16) return;
        if (t.pointee()) check_struct_bound_lifetimes_(t.pointee(), where, depth + 1);
        if (t.elem()) check_struct_bound_lifetimes_(t.elem(), where, depth + 1);
        for (auto e : t.tuple_elems()) check_struct_bound_lifetimes_(e, where, depth + 1);
        if (t.kind() != K::Struct) return;
        for (auto a : t.type_args()) check_struct_bound_lifetimes_(a, where, depth + 1);
        auto [sp_, si] = struct_of(t);
        (void)sp_;
        if (!si || si->lifetime_params.empty()) return;
        auto la = t.lifetime_args();
        auto elided = [](std::string_view l) { return l.empty() || l == "'_" || l == "_" || lt_is_minted(l); };
        auto norm = [](std::string_view l) { std::string q(l); if (!q.empty() && q[0] != '\'') q = "'" + q; return q; };
        auto ta = t.type_args();
        for (size_t i = 0; i < si->type_params.size() && i < ta.size(); ++i) {
            TypeRef a = ta[i];
            if (!a || a.kind() != K::TypeVar) continue;
            std::string rn(a.type_var_name());
            auto bit = current_type_bounds_.find(rn);
            if (bit == current_type_bounds_.end()) continue;
            for (auto& need : si->type_params[i].bounds) {
                if (need.lifetime_args.empty()) continue;
                // The struct's lifetime params, as this use spells them.
                std::vector<std::string> want;
                bool any_elided = false, mapped = true;
                for (auto& nl : need.lifetime_args) {
                    auto pit = std::find(si->lifetime_params.begin(), si->lifetime_params.end(), nl);
                    if (pit == si->lifetime_params.end()) { mapped = false; break; }
                    size_t k = size_t(pit - si->lifetime_params.begin());
                    std::string u = k < la.size() ? std::string(la[k]) : std::string();
                    if (elided(u)) any_elided = true;
                    want.push_back(elided(u) ? std::string() : norm(u));
                }
                if (!mapped) continue;
                bool same_trait = false, ok = false;
                std::string have;
                for (auto& hb : bit->second) {
                    if (hb.trait_def != need.trait_def) continue;
                    same_trait = true;
                    if (hb.lifetime_args.size() != want.size()) continue;
                    bool eq = !any_elided;
                    for (size_t j = 0; eq && j < want.size(); ++j) eq = norm(hb.lifetime_args[j]) == want[j];
                    if (eq) { ok = true; break; }
                    if (have.empty()) for (auto& l : hb.lifetime_args) have += (have.empty() ? "" : ", ") + l;
                }
                if (same_trait && !ok)
                    error(std::format("{}: mismatched types (E0308) — `{}` requires `{}: {}<{}>`, and only "
                                      "`{}: {}<{}>` is in scope",
                                      where, type_str(t, true), rn, need.trait_name,
                                      any_elided ? std::string("'_") : want.front(), rn, need.trait_name, have));
            }
        }
    }
    unsigned alias_hole_n_ = 0;                                    // named `_` holes of generic aliases
    logos::compiler::StrMap<TypeRef> alias_hole_bind_;             // their bindings, per `let`
    // True when t contains a `_` (InferredType) hole at any depth.
    bool type_has_inferred(TypeRef t);

    // T2-14: CTFE-evaluate `node` with a ConstResolver bound to
    // module_const_values_, so a const PATH (`metacall { N }`, N a const)
    // folds. Use at every type/value-position CTFE site instead of a bare
    // ctfe::eval_expr — the resolver is what closes K10-co-06's PATH folding.
    logos::expected<logos::compiler::ctfe::CtfeValue,
                    logos::compiler::ctfe::CtfeError>
    ctfe_eval_const(writ::TinyMapView node, writ::MemHolder* h) noexcept;

    // ── array length ────────────────────────────────────────────────────
    // The resolved form of an ARR_LEN node. A length is EITHER concrete OR a
    // name — never both, and never neither: `ok == false` means it has been
    // diagnosed and the caller must not build a type from it.
    struct ArrayLen {
        bool        ok = true;
        uint64_t    value = 0;
        // A symbolic length: a plain const-param name, or (const-length-
        // overhaul) a deferred const EXPRESSION postfix-encoded under
        // ARR_LEN_EXPR_PFX. Either way it rides arr_size_var and folds to a
        // size at mono. Never a type.
        std::string symbolic;
    };
    // THE resolver. Every position that can carry a length calls this and
    // nothing else, so the type position and the expression position cannot
    // drift apart again.
    //
    // Zero is a legal length in EVERY position: `[T; 0]` is an empty array
    // type and `[v; 0]` is an empty array literal, exactly as in Rust. The
    // fill position used to reject it — an unregistered divergence that
    // survived only because the two positions had separate code.
    ArrayLen resolve_array_len(writ::TinyMapView len_node);

    // const-length-overhaul: encode a const-expression AST node (a BINOP /
    // UNARY / PAREN_EXPR tree over ARR_LEN leaves) as a postfix (RPN) string —
    // `#<int>` literal, `$<name>` const-param, arithmetic operators. Leaves are
    // resolved through resolve_array_len (reusing every atom path). Returns
    // nullopt on an unsupported form (a diagnostic is emitted). Shared by the
    // array-length position and the const-generic-argument position; the caller
    // folds it (eval_len_postfix) or defers it under ARR_LEN_EXPR_PFX.
    std::optional<std::string> build_const_expr_postfix(writ::TinyMapView node);

    // const-length-overhaul: the ctfe'd value of `<ct>::<const_name>` (inherent,
    // else the trait impl C-OBL selects), for folding a `C::CONST` projection in
    // a length / const-arg at sema-time substitution; mono's twin is
    // Mono::assoc_const_value_.
    std::optional<int64_t> sema_assoc_const_value(TypeRef ct, const std::string& const_name);

    // T2-29: is `t` an UNINHABITED type (no value can exist)? Never; an
    // empty enum or one whose every variant has an uninhabited payload; a
    // struct/tuple with an uninhabited field; `[T; N>0]` with uninhabited
    // T. Used to elide unconstructable match arms from exhaustiveness
    // (`match r { Ok(n) => … }` over `Result<i32, Void>`).
    bool is_type_uninhabited(TypeRef t, int depth = 0);

    // T1-8 (audit-v2, E0408 analog): every alternative of an or-pattern must
    // bind the same variable names. AST-level check, fired for TOP-LEVEL
    // match-arm alternations (`Some(x) | None => …`) from both match
    // lowering paths; the nested PatOr builder has its own equivalent.
    void check_or_alt_binding_consistency(writ::TinyMapView pat_or);
    // Is the AST pattern IRREFUTABLE by structure (binders, wildcards, `..`,
    // tuples / structs / `&` / `@` over irrefutable parts)? A literal, range,
    // variant (incl. a bare name naming a unit variant or const), or a
    // multi-alt or-pattern is refutable; an unknown form counts as refutable.
    bool ast_pat_irrefutable(writ::TinyMapView pat);
    // A bare pattern name that is a VALUE, not a binder: a no-payload variant of
    // `ty`'s enum (through `&` layers), a `use`-imported unit variant, or a
    // module const. Every container door asks it before minting a binder.
    bool bare_name_is_value_pattern_(std::string_view nm, TypeRef ty);
    // `fn f(x)` (no type): the grammar's implied `Self` is for a first `self` only.
    void refuse_misplaced_implied_self_(writ::TinyMapView p, uint64_t index);
    void collect_ast_pat_bindings(writ::TinyMapView pat,
                                  std::vector<std::string>& out);

    // Does this type variable's bound set give it the Fn family and ONLY the
    // FnOnce member of it? Extracted from lower_call's `fn_once_consume`
    // computation so the by-value-argument site can ask the same question.
    bool typevar_only_fn_once(TypeRef t) const {
        if (!t) return false;
        if (TypeRef(t).kind() != LogosType::Kind::TypeVar) return false;
        // KEY-IDENTITY: a TYPE-VARIABLE name is scoped to the signature that
        // declares it and is never an entity name, so there is no package to
        // qualify it with — the same carried decision as the sibling row for
        // this registry, and the same lookup lower_call's own `fn_once_consume`
        // computation makes three hundred lines away. `current_type_bounds_` is
        // saved and restored around each fn/method (where_saved_bounds), so the
        // map holds exactly the bounds in scope at this call.
        auto bit = current_type_bounds_.find(std::string(TypeRef(t).type_var_name()));
        if (bit == current_type_bounds_.end()) return false;
        bool has_fn_family = false, has_multi_call = false;
        for (auto& b : bit->second) {
            if (!b.is_fn_family) continue;
            has_fn_family = true;
            if (b.fn_level < 2) has_multi_call = true;
        }
        return has_fn_family && !has_multi_call;
    }
    // A callable value whose ONLY Fn-family capability is `FnOnce`. Rust
    // consumes such a value BOTH by calling it (`call_once` takes self by
    // value) and by passing it by value, so a second use of either kind is a
    // use-after-move — and, when the body moves a capture out, a DOUBLE FREE
    // rather than a diagnostic. The fact reaches this predicate by three
    // routes, one per naming form; `lower_call` applied it to the first only.
    //   (a) the dyn/boxed form names its family's lang trait (`Box<dyn FnOnce()->i64>`);
    //   (b) a local bound to a closure LITERAL is answered per literal;
    //   (c) a generic `F: FnOnce` parameter is answered by its bound set.
    // The Fn-family CALL MODE of a callable VALUE, by the same routes as
    // callable_is_fn_once below — which is this function narrowed to one bit.
    // A type PARAMETER is a different question (its bounds decide, weakest
    // first) and is answered where the bounds are in scope, in lower_call.
    lir_schema::expr::CallMode callable_call_mode(std::string_view name, TypeRef t) const {
        using CM = lir_schema::expr::CallMode;
        // ONE PLACE STATES THE FAMILY AND ONE READS IT: a literal's type in
        // const_val (ADR 0029 S1), a `dyn Fn*` object by the lang trait it names
        // (ADR 0052 D5). A type parameter's bound set is the route below (#440).
        const TypeRef::FnFamily fam = !t ? TypeRef::FnFamily::Unstated
            : TypeRef(t).kind() == LogosType::Kind::Closure ? TypeRef(t).closure_fn_family() : TypeRef(t).handle_kind().fn;
        switch (fam) {
            case TypeRef::FnFamily::Fn:       return CM::Shared;
            case TypeRef::FnFamily::FnMut:    return CM::Mut;
            case TypeRef::FnFamily::FnOnce:   return CM::Once;
            case TypeRef::FnFamily::Unstated: break;
        }
        // The BOUND route, the one `callable_is_fn_once` has and this lacked.
        if (typevar_only_fn_once(t)) return CM::Once;
        // A binding written with a bare `|T| -> R` (a family it cannot state)
        // and initialised by a literal: the literal's family (ADR 0029 S6).
        if (!name.empty())
            if (const VarInfo* vi = lookup_var_info(name); vi && vi->closure_family >= 0)
                return vi->closure_family == 0 ? CM::Shared
                     : vi->closure_family == 1 ? CM::Mut : CM::Once;
        return CM::Unknown;
    }
    // ONE ANSWER, NOT TWO. This was a hand copy of the switch above, narrowed
    // to a bit — and the copy went stale exactly where it mattered: it tested
    // `trait_name() == "FnOnce"`, which only a written `dyn FnOnce` carries,
    // and never the family bits a LITERAL's type carries since ADR 0029 S1. So
    // one call site read Once off the type while this one read false off the
    // same type: #440's Rust-shaped carrier had its consuming call correctly
    // moded Once and its callable never marked moved, and the second call
    // freed the capture again. Derived now, so the two cannot disagree.
    bool callable_is_fn_once(std::string_view name, TypeRef t) const {
        return callable_call_mode(name, t) == lir_schema::expr::CallMode::Once;
    }
    // Phase 2-3: predicate match against the active cfg-key set + features.
    // Lightweight wrappers around the file-static match_cfg_key_value /
    // match_cfg_flag so sema_collect's cfg_attr handling can call them
    // without exposing the file-static functions directly.
    bool match_cfg_predicate_kv(std::string_view key, std::string_view val);
    bool match_cfg_predicate_flag(std::string_view name);

    // Phase 2-1: feature flag set populated from `--cfg feature=foo`
    // CLI args. Initialised in SemaChecker ctor / main flag parsing.
    logos::compiler::StrSet cfg_features_;
    // Public mutator for cfg features (called by sema_lower entry).
public:
    void add_cfg_feature(const std::string& name) { cfg_features_.insert(name); }
    void set_test_harness(bool on) { test_harness_ = on; }
private:
    bool test_harness_ = false;   // `--test` (SemaOptions::test_harness)
public:
    // Three-layer split Phase 3.4: set the implicit-prelude package name
    // before collect() runs. Empty means "no implicit prelude" (legacy).
    // build_import_scope appends this to wildcard_packages for every
    // NON-binary AST that doesn't carry `#![no_implicit_prelude]`.
    void set_implicit_prelude(std::string p) { implicit_prelude_ = std::move(p); }
private:
    std::string implicit_prelude_;
    // Module id -> the prelude an archived module's files were resolved in.
    const std::unordered_map<std::string, std::string>* module_prelude_ = nullptr;
public:
    void set_module_prelude(const std::unordered_map<std::string, std::string>* m) { module_prelude_ = m; }
private:
    // The prelude the current file resolves names in: an archived file's is
    // its module's (recorded in the archive; a name must resolve as it did
    // when the archive was built), a file compiled in this run gets the run's.
    const std::string& current_prelude_() const {
        if (module_prelude_ && !cur_module_id_.empty())
            if (auto it = module_prelude_->find(cur_module_id_); it != module_prelude_->end())
                return it->second;
        return implicit_prelude_;
    }
    // Appends the current file's prelude to its wildcard imports unless the
    // file opts out, the file IS that prelude, or it is already imported.
    void inject_implicit_prelude_(sema_detail::TinyMapView root);
    bool file_no_main_ = false;   // the current file carries `#![no_main]`
    bool program_no_main_ = false;   // some file of the program does: LProgram::no_main

    // ADR 0055 D2: the metadata of a pointer to `t`, by the layout law over `struct_tail_`, the last field
    // of the struct instance `t` names (a custom-DST pointer names its pointee's) after substitution (null: none).
    logos::compiler::layout::Meta pointee_meta_(TypeRef t);
    bool dst_ptr_(TypeRef t);
    bool dst_self_describing_(TypeRef s);
    logos::compiler::layout::Meta dst_ptr_meta_(TypeRef t);
    TypeRef dst_pointee_(TypeRef inner);
    TypeRef struct_tail_(TypeRef t);
    uint64_t dst_static_align_(TypeRef t, int depth = 0);
    // ADR 0052 R4: a raw pointer type's width: 0 thin, 1 may be wide (a `?Sized` parameter in scope
    // reaches the pointee's tail), 2 wide. `pointee_width_` asks the pointee.
    int raw_ptr_width_(TypeRef t);
    int pointee_width_(TypeRef t, int depth = 0);
    // A #[rel_ptr] struct `RP<T>` is value-transparent to `*T`/`&T`/`&mut T`
    // (its compute form is an absolute thin ptr; only storage is a self-relative
    // offset). Accept the coercion both ways at value-flow sites.
    bool ptr_rel_compatible(TypeRef a, TypeRef b);
    // If `pointee` is a #[self_describing] custom-DST struct, return the fat
    // `DstRef` type for a `&`/`&mut` borrow of it (so `&*thin_ptr` types the
    // same as the `&Foo` annotation does via resolve_type); else null. The fat
    // len is materialized at codegen by calling `dst_len`. ref-repr §6.
    TypeRef self_describing_dst_ref(TypeRef pointee, bool is_mut);
    // `#[zone_mut]` fat-`&mut` contract (definitions in sema.cpp next to
    // self_describing_dst_ref; the rationale lives there).
    bool zone_mut_pointee(TypeRef pointee);
    bool reject_thin_zone_mut_ref(TypeRef pointee, TypeRef src_ref_t);
    bool reject_thin_zone_mut_nested(TypeRef expected, TypeRef actual, int depth = 0);
    // #95: a value ALREADY TYPED as a thin aggregate (`(&Sq, i64)`) arriving
    // where the fat one (`(&dyn Shape, i64)`) is wanted. An aggregate slot is
    // not a coercion site; a LITERAL at a coercion site has already been
    // stamped by retype_aggregate_lit_to before this runs, so what reaches
    // here has no literal to carry the expectation and is refused.
    bool reject_uncoerced_aggregate_unsize(TypeRef expected, TypeRef actual);
    // The same walk, asked as a QUESTION (no diagnostic). Needed because two
    // decision sites guard their `expect_type` with `!types_compatible(...)` —
    // and types_compatible is precisely what blanket-accepts this pair, so the
    // coercion/refusal would never be reached. Callers OR it into that guard.
    //
    // ⚠ THE TERMINATION GUARD IS A NODE BUDGET AND EXHAUSTING IT REFUSES.
    // The first cut of this walk carried `depth > 8 → return false`, i.e. it
    // answered "no uncoerced slot found" when it had merely STOPPED LOOKING —
    // the PERMISSIVE direction on a question whose `true` is a refusal. MEASURED
    // (/home/logos/sandbox/vfy95/d/dep01..dep12): nesting depth 1-8 refused,
    // depth ≥ 9 COMPILED AND SIGSEGVed (rc 139), and the same cap defeated the
    // impl check at depth (h2/g03_wrongtrait_deep.logos: depth 10 into
    // `&dyn Other` with `Sq: !Other`, rc 139). Depth is also the WRONG measure:
    // the walk's cost is the size of the type TREE, and type ALIASES make that
    // tree exponential in the source (`type A_{n} = (A_{n-1}, A_{n-1})` — 2^n
    // nodes from n lines; MEASURED, whole-compile 0.34 s at n=8, 1.83 s at
    // n=14). So the guard counts NODES, and running out of them is answered the
    // safe way: refuse, with its own diagnostic, rather than admit a value whose
    // fat half would be read out of a thin pointer.
    static constexpr int AGG_SLOT_NODE_BUDGET = 4096;
    bool find_uncoerced_aggregate_slot(TypeRef expected, TypeRef actual,
                                       const std::string& path,
                                       bool at_slot, std::string* out_path,
                                       TypeRef* out_exp, TypeRef* out_got,
                                       int* budget, bool* out_exhausted) const;
    bool aggregate_unsize_pending(TypeRef expected, TypeRef actual) const {
        int budget = AGG_SLOT_NODE_BUDGET;
        return find_uncoerced_aggregate_slot(expected, actual, "", false,
                                             nullptr, nullptr, nullptr,
                                             &budget, nullptr);
    }
    // Owning kind of the trait object (Borrow / Box / Rc / Arc). All four share
    // the fat-pair {data,vtable} layout and dispatch, but the owning kinds
    // differ in release semantics. The kind rides in the otherwise-unused
    // `const_val` slot (overloaded for TraitObject only — no schema change)
    // and is folded into TypeUID + equality so the four forms intern distinctly.
    // logos-core 2.4(c): the same const_val slot encodes auto-trait bounds in
    // its upper bits — bit 8 = `+ Send`, bit 9 = `+ Sync`. Folded into
    // TypeUID/equality so `&dyn T` and `&dyn T + Send` intern distinctly.
    static constexpr uint64_t TRAIT_BOUND_SEND_BIT = 1ull << 8;
    static constexpr uint64_t TRAIT_BOUND_SYNC_BIT = 1ull << 9;
    // ADR 0055 D1: `t` with its `dyn Tr` object (a pointer's pointee, or the bare object) rebuilt by `f`.
    template <class F> TypeRef on_dyn_obj_(TypeRef t, F&& f) {
        if (TypeRef p = dyn_pointee_of(t)) {
            TypeRef np = f(p);
            if (np == p) return t;
            LogosTypeBuilder b = t.to_builder();
            b.pointee = np;
            return pool_->alloc(std::move(b));
        }
        return t && t.kind() == LogosType::Kind::UnsizedDyn ? TypeRef(f(t)) : t;
    }
    // #741: the `&mut dyn Tr` form of a borrowed object; `t` unchanged when `m` is false.
    TypeRef dyn_mut_(TypeRef t, bool m) {
        if (!m || !t || t.kind() != LogosType::Kind::Ref || !dyn_pointee_of(t)) return t;
        return ref_to(*pool_, true, t.pointee(), std::string(t.lifetime()));
    }
    // An enum payload type that is an object (`&dyn Tr`, `Box<dyn Tr>`, `Rc<dyn Tr>`): a slot a
    // turbofish fixed concrete yields to it (lower_enum_lit's payload inference).
    bool payload_wraps_dyn_(TypeRef t) {
        if (!t) return false;
        if (dyn_pointee_of(t)) return true;   // `&dyn Tr`, `*const dyn Tr`
        TypeRef u(t);
        if ((u.kind() == LogosType::Kind::Ref || u.kind() == LogosType::Kind::MutRef) && u.pointee()) u = u.pointee();
        if (is_box(u)) u = u.type_args()[0];
        const HandleKind h = u.handle_kind();
        return h && h.form != HandleKind::Form::Pointee;
    }
    // A trait object's associated-type bindings (`dyn P<Out = i64>`: gat_args, in
    // the trait's associated-type order) carried onto a rebuilt object.
    // `<dyn P<Out = T> as P>::Out` is T: a trait object's binding for one of
    // its trait's associated types (through a reference to it). Null otherwise.
    TypeRef dyn_bound_assoc_(TypeRef base, std::string_view assoc) {
        TypeRef o = base;
        while (o && (TypeRef(o).kind() == LogosType::Kind::Ref || TypeRef(o).kind() == LogosType::Kind::MutRef))
            o = TypeRef(o).pointee();
        if (!o || TypeRef(o).kind() != LogosType::Kind::UnsizedDyn) return nullptr;
        return object_binding(o, assoc);
    }
    // A borrowed object's own lifetime bound, apart from the borrow's region (`&'r (dyn Tr + 'b)`): the
    // `dyn Tr`'s lifetime, written only where it differs from the borrow's (rustc's default for `&'r dyn Tr`
    // is `'r`). A rebuild carries it from its source.
    TypeRef with_obj_lt_(TypeRef o, std::string olt) {
        if (!o || !TypeRef(o).handle_kind().borrowed()) return o;
        if (olt == "'_" || olt == "_" || olt == TypeRef(o).lifetime()) olt.clear();
        return on_dyn_obj_(o, [&](TypeRef p) {
            if (p.lifetime() == olt) return p;
            auto b = p.to_builder();
            b.lifetime = olt;
            return pool_->alloc(std::move(b));
        });
    }
    // `o` with its trait lifetime arguments (dyn_trait_lts) set to `lts`; the head slot kept.
    TypeRef with_obj_trait_lts_(TypeRef o, const std::vector<std::string>& lts) {
        return on_dyn_obj_(o, [&](TypeRef p) {
            if (dyn_trait_lts(p) == lts) return p;
            auto b = p.to_builder();
            std::string head = b.lifetime_args.empty() ? std::string() : b.lifetime_args[0];
            b.lifetime_args.clear();
            if (!head.empty() || !lts.empty()) b.lifetime_args.push_back(std::move(head));
            b.lifetime_args.insert(b.lifetime_args.end(), lts.begin(), lts.end());
            return pool_->alloc(std::move(b));
        });
    }
    // `a OP b` over a TYPE PARAMETER is `<T as Trait<Rhs>>::Output` (Rust): the
    // bound's written `Output = X`, else the projection, resolved per instance by
    // the impl's `type Output`. Null when `tv` has no bound naming `trait` — the
    // caller keeps its old answer. (Before the ops traits had an `Output`, the
    // operand type WAS the result; with `Output` free, typing it `T` read an
    // `i64` result as a struct.)
    // The key a where-clause subject is recorded and asked by, its regions erased,
    // so `for<'x> &'x T` and an operand typed `&'a T` name one subject.
    // KEY-IDENTITY: a TYPE-PARAMETER name or a spelling over one, scoped to the
    // signature being checked (normalize_assoc_eq's ground) — not an entity name.
    std::string where_subject_key_(TypeRef subj) {
        return TypeRef(subj).kind() == LogosType::Kind::TypeVar ? std::string(TypeRef(subj).type_var_name())
                                                                : type_str_regions_erased(subj);
    }
    // A where-clause subject that is no bare parameter but mentions one (`&'a T` under
    // `where &'a T: Add<&'a T, Output = T>`) is asked by its spelling, as the method
    // probe's bound arm asks it.
    // `rhs`, when given, is the right operand: only a bound whose `Rhs` (default `Self`) is that
    // type, regions erased, answers (an integer literal fits an integer `Rhs`), so a where
    // subject's `S: Add<C>` does not take `x + 5u16`.
    TypeRef op_output_type_(TypeRef tv, std::string_view trait, TypeRef rhs = nullptr) {
        if (!tv) return nullptr;
        // A concrete subject too (`where S: Add<C, Output = i64>`): the predicate is in the
        // body's environment as a parameter's bound is (Rust's param-env candidate).
        // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the signature being
        // checked — see SemaChecker::normalize_assoc_eq for the full ground; a
        // projection's or a where subject's spelling in the signature's namespace.
        auto bit = current_type_bounds_.find(where_subject_key_(tv));
        if (bit == current_type_bounds_.end()) return nullptr;
        for (auto& b : bit->second) {
            if (b.trait_name != trait) continue;
            if (rhs) {
                TypeRef formal = b.type_args.empty() ? tv : TypeRef(b.type_args[0]);
                const bool lit = TypeRef(rhs).kind() == LogosType::Kind::IntLit;
                if (!formal || (lit ? !is_integer_kind(TypeRef(formal).kind())
                                    : type_str_regions_erased(formal) != type_str_regions_erased(rhs)))
                    continue;
            }
            for (auto& [n, ty] : b.assoc_eqs)
                if (n == "Output" && ty) return ty;
            LogosTypeBuilder t;
            t.kind            = LogosType::Kind::AssocType;
            t.assoc_base      = tv;
            t.trait_name      = std::string(trait);
            t.type_args       = b.type_args;
            if (auto* ti = resolve_trait(std::string(trait))) t.pkg_name = ti->package;
            t.assoc_type_name = "Output";
            return pool_->alloc(std::move(t));
        }
        return nullptr;
    }
    // ADR 0028: the raw-pointer twin of a fat reference type (`&[T]` /
    // TraitObject), `*mut` when `is_mut`, else `*const`. Anything else
    // is returned unchanged.
    TypeRef make_raw_fat(TypeRef fat, bool is_mut) {
        if (!fat) return fat;
        if (TypeRef sp = slice_pointee_of(fat)) return make_ptr(is_mut, sp);   // ADR 0055 D1
        if (TypeRef dp = dyn_pointee_of(fat)) return make_ptr(is_mut, dp);
        return fat;
    }
    TypeRef make_typevar(std::string_view name) {
        LogosTypeBuilder t; t.kind = LogosType::Kind::TypeVar;
        t.type_var_name = std::string(name);
        return pool_->alloc(t);
    }

    TypeRef lookup_type_by_name(std::string_view name);

    lir::LExprPtr error_expr() {
        return builder().lit_int(0, error_t());
    }

    // Stage 3f L-IR builder. Bound to cur_prog_ when sema is lowering a
    // module. ADR 0005: variant write-path verbatim today; Stage 3g
    // re-implementation flips this to direct Writ-zone emission with no
    // caller change.
    LirBuilder builder() {
        return LirBuilder(*cur_prog_, &call_obs_);
    }
    // ADR 0030 S8 row 1 — E0133 is judged on the CALL, once, where the builder
    // emits it: every dispatch path (free, static, method on any receiver kind,
    // generic, blanket) reaches it, and a re-lowered call is reported once.
    static void on_call_thunk_(void* ctx, std::string_view callee, std::string_view method,
                               std::string_view owner, TypeRef callee_type, bool is_method) {
        static_cast<SemaChecker*>(ctx)->on_call_(callee, method, owner, callee_type, is_method);
    }
    void on_call_(std::string_view callee, std::string_view method, std::string_view owner,
                  TypeRef callee_type, bool is_method);
    // The one sentence for a call to an unsafe callee outside an unsafe context.
    void require_unsafe_ctx_(const std::string& shown, bool is_method);
    // A call the COMPILER synthesizes into an expansion (quote glue into the
    // metaprog runtime's extern fns): the expansion's own unsafety, as rustc's
    // `#[allow_internal_unsafe]` — not the user's context.
    lir::LExprPtr glue_call_(std::string callee, std::vector<TypeRef> targs,
                             std::vector<lir::LExprPtr> args, TypeRef ty) {
        const bool was = inside_unsafe_;
        inside_unsafe_ = true;
        auto c = builder().call(std::move(callee), std::move(targs), std::move(args), ty);
        inside_unsafe_ = was;
        return c;
    }
    struct UnsafeCallee { std::string shown; bool is_method = false; bool is_unsafe = true;
                          std::vector<std::string> target_features; };
    const UnsafeCallee* unsafe_callee_(std::string_view symbol);
    static uint32_t slot_of_thunk_(void* ctx, std::string_view name) {
        return static_cast<SemaChecker*>(ctx)->lookup_slot(name);
    }
    CallObserver call_obs_{this, &SemaChecker::on_call_thunk_, &SemaChecker::slot_of_thunk_};
    std::unordered_map<std::string, UnsafeCallee> unsafe_index_;
    size_t unsafe_index_n_ = 0;
    std::set<std::tuple<std::string, std::string, uint32_t>> unsafe_reported_;

    // ── Mirror ref accessors (read-only view of just-built L-IR nodes) ──
    // Every LirBuilder-constructed node has mirror_ptr_ set, so these
    // never return a null Ref unless `e` was built outside the builder.
    // LExprPtr is now lir_view::ExprRef — the expression IS its own mirror view,
    // so expr_ref_of is the identity. Kept as a named chokepoint for clarity.
    lir_view::ExprRef expr_ref_of(lir_view::ExprRef e) const noexcept {
        return e;
    }
    // LStmt is now lir_view::StmtRef — the statement IS its own mirror view,
    // so stmt_ref_of is the identity. Kept as a named chokepoint for clarity.
    lir_view::StmtRef stmt_ref_of(const lir_view::StmtRef& s) const noexcept {
        return s;
    }
    // Stage D4.1 chokepoint: the type of an L-IR expression read from its Writ
    // mirror (replaces the husk LExpr::type cache field, which goes away with the
    // skeleton). Null-safe via lir::eref. The single place to memoize if the
    // per-read TinyObjectMap lookup ever shows up in a profile ("optimize later").
    TypeRef expr_type(lir_view::ExprRef e) const noexcept {
        return e.type(cur_prog_->type_pool.impl());
    }
    // E0507: is `e` a place from which a MOVE-typed value cannot be moved out by
    // value — `*r` (deref of a `&`/`&mut` reference VARIABLE), `v[i]`/`s[i]`
    // (index of a NON-raw container, incl. `v[i]` over a user Index trait which
    // lowers to `*(v.index(i))`). Raw-pointer deref/index is exempt (unsafe; the
    // programmer's job — this is how mem/ptr/Vec primitives legitimately move
    // out, e.g. `let old = p[0]; p[0] = new` with p:*mut T). A `Box` hop is
    // exempt (Box owns its content). ⚠ `bx.field` IS admitted and DOUBLE-FREES
    // at run time — the field case has no DerefMove lowering; PROBES.md
    // 2026-09-03k §9.1.
    bool is_unowned_move_source(const lir::LExprPtr& e) {
        if (!e) return false;
        auto r = expr_ref_of(e);
        if (!r) return false;
        using Code = lir_schema::expr::Code;
        const auto* pool = cur_prog_->type_pool.impl();
        // A place whose chain passes through a RAW-pointer hop (`(*p).f[i]`,
        // `self.data[i]` with self:*mut) is unsafe — aliasing is the
        // programmer's responsibility, exempt from E0507. Walks receivers.
        std::function<bool(lir_view::ExprRef)> roots_through_raw =
            [&](lir_view::ExprRef x) -> bool {
            while (x) {
                auto t = x.type(pool);
                if (t && t.kind() == LogosType::Kind::Ptr) return true;
                switch (x.kind()) {
                    case Code::FieldRead:  x = lir_view::EFieldReadView{x}.receiver(); break;
                    // ⚠ THE EXEMPTION WALK MUST BE AT LEAST AS WIDE AS THE RULE
                    // IT EXEMPTS. This is the SAME switch's omission in the
                    // OVER-REFUSING direction: with TupleIndex now refusing on a
                    // reference receiver, a chain hopping through `p.0.f[i]`
                    // (p: *mut) would stop the walk here, miss the raw hop and
                    // be refused — inside the mem/ptr/Vec idiom the stdlib is
                    // built on. A gate's exemption has to be checked in the
                    // ABUSE direction and in the STARVE direction both.
                    case Code::TupleIndex: x = lir_view::ETupleIndexView{x}.receiver(); break;
                    case Code::IndexRead:  x = lir_view::EIndexReadView{x}.receiver(); break;
                    case Code::SliceIndex: x = lir_view::ESliceIndexView{x}.slice();   break;
                    case Code::Deref:      x = lir_view::EDerefView{x}.operand();       break;
                    default: return false;
                }
            }
            return false;
        };
        // CEILING PROBES 2026-09-03j — the raw-pointer exemption is BLANKET and
        // the Deref arm's own type test excludes Ptr, so the mechanism is TWO
        // DOORS IN SERIES; both probes open BOTH. `mvrawptr` opens them only for
        // a DIRECT `*p` of a raw pointer, `mvrawany` for every raw hop.
        // PROBES.md 2026-09-03j.
        const bool raw_open_ = logos::probe::on("mvrawany") ||
                               logos::probe::on("mvrawptr");
        if (roots_through_raw(r)) {
            logos::probe::census("mvsrc.raw.exempt");
            bool direct_ = false;
            if (r.kind() == Code::Deref) {
                auto o_ = lir_view::EDerefView{r}.operand();
                auto ot_ = o_ ? o_.type(pool) : TypeRef(nullptr);
                direct_ = ot_ && ot_.kind() == LogosType::Kind::Ptr;
            }
            if (direct_) logos::probe::census("mvsrc.raw.direct");
            if (!(logos::probe::on("mvrawany") ||
                  (direct_ && logos::probe::on("mvrawptr"))))
                return false;
        }
        auto is_raw = [&](lir_view::ExprRef x) {
            auto t = x ? x.type(pool) : TypeRef(nullptr);
            return t && t.kind() == LogosType::Kind::Ptr;
        };
        // `v[i]` over a user Index lowers to `*(v.index(i))`, and `*x` over a
        // user Deref to `*(x.deref())` — Deref(MethodCall/Call
        // index|index_mut|deref|deref_mut). Moving a move-typed value out of any
        // of these is E0507: index/deref return `&Output`, so a by-value move
        // out of the pointee duplicates the owner (double-free). This includes
        // Box (`let s = *b`): Rust's `Box` has built-in DerefMove that Logos
        // does NOT implement — left unchecked it bit-copies the content and both
        // the copy and the Box's Drop free it (double-free, abort). Rejecting it
        // turns silent UB into a clear error (Rc/user-Deref move-out is E0507 in
        // Rust too; only Box is the exception, and only with real DerefMove
        // support — a separate codegen feature).
        auto is_deref_or_index_call = [&](lir_view::ExprRef op) {
            auto tail = [](std::string_view c, std::string_view suf) {
                return c.size() >= suf.size() &&
                       c.substr(c.size() - suf.size()) == suf;
            };
            if (!op) return false;
            if (op.kind() == Code::MethodCall) {
                auto m = lir_view::EMethodCallView{op}.method();
                return m == "index" || m == "index_mut" ||
                       m == "deref" || m == "deref_mut";
            }
            if (op.kind() == Code::Call) {
                std::string_view c = lir_view::ECallView{op}.callee();
                return tail(c, "__index") || tail(c, "__index_mut") ||
                       tail(c, "__deref") || tail(c, "__deref_mut");
            }
            return false;
        };
        // The receiver-CHAIN predicate — PROBES.md 2026-09-03k. A `Box`
        // deref-call hop is TRANSPARENT (Box owns its content), so the walk
        // CONTINUES past it: `&Holder { bx: Box<_> }` still refuses.
        auto call_recv_ = [&](lir_view::ExprRef op) -> lir_view::ExprRef {
            if (!op) return {};
            if (op.kind() == Code::MethodCall)
                return lir_view::EMethodCallView{op}.receiver();
            lir_view::ExprRef first{};
            if (op.kind() == Code::Call)
                lir_view::ECallView{op}.each_arg([&](lir_view::ExprRef a) {
                    if (!first) first = a;
                });
            return first;
        };
        auto is_box_deref_call_ = [&](lir_view::ExprRef op) -> bool {
            auto rv = call_recv_(op);
            auto t = rv ? rv.type(pool) : TypeRef(nullptr);
            while (t && (t.kind() == LogosType::Kind::Ref ||
                         t.kind() == LogosType::Kind::MutRef))
                t = t.pointee();
            return is_box(t);   // ADR 0047 D5: the lang item, not the name
        };
        std::function<bool(lir_view::ExprRef)> recv_unowned_ =
            [&](lir_view::ExprRef x) -> bool {
            while (x) {
                auto t = x.type(pool);
                if (t) {
                    auto k = t.kind();
                    if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef)
                        return true;
                    if (k == LogosType::Kind::Ptr) return false;
                }
                switch (x.kind()) {
                    case Code::FieldRead:  x = lir_view::EFieldReadView{x}.receiver(); break;
                    case Code::TupleIndex: x = lir_view::ETupleIndexView{x}.receiver(); break;
                    case Code::AddrOfTemp: x = lir_view::EAddrOfTempView{x}.inner();   break;
                    case Code::Deref: {
                        auto op = lir_view::EDerefView{x}.operand();
                        if (is_deref_or_index_call(op)) {
                            if (!is_box_deref_call_(op)) return true;
                            // PROBE bxfldmv (2026-09-04five, root 1): the Box hop is
                            // TRANSPARENT here and `bx.field` of a move-typed field
                            // then DOUBLE-FREES at run time (no DerefMove lowering for
                            // a FIELD). The crude arm turns the miscompile into a
                            // refusal by treating the Box hop as unowned.
                            if (logos::probe::on("bxfldmv")) return true;
                            x = call_recv_(op);
                            break;
                        }
                        x = op;
                        break;
                    }
                    default: return false;
                }
            }
            return false;
        };
        switch (r.kind()) {
            case Code::IndexRead:
                return !is_raw(lir_view::EIndexReadView{r}.receiver());
            case Code::SliceIndex:
                return !is_raw(lir_view::ESliceIndexView{r}.slice());
            case Code::Deref: {
                auto op = lir_view::EDerefView{r}.operand();
                if (op && op.kind() == Code::VarRef) {
                    auto ot = op.type(pool);
                    // 2026-09-03j: the SECOND door of the raw mechanism.
                    if (raw_open_ && ot && ot.kind() == LogosType::Kind::Ptr)
                        return true;
                    return ot && (ot.kind() == LogosType::Kind::Ref ||
                                  ot.kind() == LogosType::Kind::MutRef);
                }
                return is_deref_or_index_call(op);
            }
            case Code::FieldRead: {
                // Move a move-typed field out of a `&`/`&mut` receiver
                // (`fn f(r:&S)->T{r.field}`) — E0507. Owned receivers (by-value
                // self / locals) are partial moves (allowed) — their receiver
                // type is a Struct, not a reference.
                return recv_unowned_(lir_view::EFieldReadView{r}.receiver());
            }
            // ⚠ A TUPLE ELEMENT IS A FIELD WHOSE NAME IS ITS INDEX, and this
            // switch said so for `s.f` and not for `t.0`, so `fn f(r:&(S,i64))
            // -> S { return r.0; }` moved a Box owner out of a shared reference
            // and duplicated it. The struct spelling of the identical program
            // refused E0507.
            // ⚠ THE RECEIVER GATE IS LOAD-BEARING, NOT COPIED FOR SYMMETRY. A
            // bare `return true` here would refuse `fn f(t:(S,i64)) -> S
            // { return t.0; }` — an OWNED tuple partial move, which is legal
            // and compiles today. Measured both directions before and after.
            case Code::TupleIndex: {
                return recv_unowned_(lir_view::ETupleIndexView{r}.receiver());
            }
            default: return false;
        }
    }
    lir_view::PatRef pat_ref_of(const lir::Pattern& p) const noexcept {
        if (p.mirror_ptr_ == nullptr) return {};
        return lir_view::PatRef(cur_prog_->type_pool.arena(), p.mirror_ptr_);
    }

    template<typename K>
    lir_view::StmtRef make_stmt_emit(uint32_t line, K&& k) {
        struct { uint32_t line = 0; const uint8_t* mirror_ptr_ = nullptr; } s;
        s.line = line;
        if (cur_prog_) {
            using KT = std::decay_t<K>;
            auto& p = *cur_prog_;
            if constexpr (std::is_same_v<KT, lir::SLet>) {
                // Phase-1: resolve the binding's dense slot here (single SLet→
                // mirror chokepoint), so every lower_let* site is covered at
                // once. define() ran before this for the binding, so lookup_slot
                // returns the just-assigned slot; NO_SLOT for un-define()'d
                // synthetic temps (downstream name-keys those).
                s.mirror_ptr_ = lir_mirror_emit_let(p, line, k.name, k.type, k.value,
                                                       k.is_mut, lookup_slot(k.name),
                                                       k.compiler_glue, k.destructure_tmp,
                                                       k.annot_lifetime, k.exit_value);
            } else if constexpr (std::is_same_v<KT, lir::SAssign>) {
                s.mirror_ptr_ = lir_mirror_emit_assign(p, line, k.name, k.value);
                lir_mirror_set_root_slot(p, s.mirror_ptr_, lookup_slot(k.name));
            } else if constexpr (std::is_same_v<KT, lir::SReturn>) {
                s.mirror_ptr_ = lir_mirror_emit_return(p, line, k.value);
            } else if constexpr (std::is_same_v<KT, lir::SIf>) {
                lir_view::BlockRef eb = k.else_.has_value() ? *k.else_ : lir_view::BlockRef{};
                s.mirror_ptr_ = lir_mirror_emit_if_stmt(p, line, k.cond, k.then_, eb);
            } else if constexpr (std::is_same_v<KT, lir::SLoop>) {
                s.mirror_ptr_ = lir_mirror_emit_loop(p, line, k.body, k.label, k.break_slot, k.result_type);
            } else if constexpr (std::is_same_v<KT, lir::SBreak>) {
                s.mirror_ptr_ = lir_mirror_emit_break(p, line, k.value, k.label);
            } else if constexpr (std::is_same_v<KT, lir::SContinue>) {
                s.mirror_ptr_ = lir_mirror_emit_continue(p, line, k.label);
            } else if constexpr (std::is_same_v<KT, lir::SBlock>) {
                s.mirror_ptr_ = lir_mirror_emit_block_stmt(p, line, k.body, k.transparent);
            } else if constexpr (std::is_same_v<KT, lir::SFieldWrite>) {
                s.mirror_ptr_ = lir_mirror_emit_field_write(p, line, k.receiver, k.field, k.value);
                lir_mirror_set_root_slot(p, s.mirror_ptr_, lookup_slot(k.receiver));
            } else if constexpr (std::is_same_v<KT, lir::SIndexWrite>) {
                s.mirror_ptr_ = lir_mirror_emit_index_write(p, line, k.arr, k.index, k.value);
                lir_mirror_set_root_slot(p, s.mirror_ptr_, lookup_slot(k.arr));
            } else if constexpr (std::is_same_v<KT, lir::SFieldIndexWrite>) {
                s.mirror_ptr_ = lir_mirror_emit_field_index_write(p, line, k.receiver, k.field, k.index, k.value);
                lir_mirror_set_root_slot(p, s.mirror_ptr_, lookup_slot(k.receiver));
            } else if constexpr (std::is_same_v<KT, lir::SExprStmt>) {
                s.mirror_ptr_ = lir_mirror_emit_expr_stmt(p, line, k.expr);
            } else if constexpr (std::is_same_v<KT, lir::SDerefWrite>) {
                s.mirror_ptr_ = lir_mirror_emit_deref_write(p, line, k.ptr, k.value);
            } else if constexpr (std::is_same_v<KT, lir::SDrop>) {
                s.mirror_ptr_ = lir_mirror_emit_drop(p, line, k.var_name, k.drop_fn, k.type, k.drop_fields, k.moved_fields);
            } else if constexpr (std::is_same_v<KT, lir::SDerefFieldWrite>) {
                s.mirror_ptr_ = lir_mirror_emit_deref_field_write(p, line, k.receiver, k.type_name, k.field, k.value);
                lir_mirror_set_root_slot(p, s.mirror_ptr_, lookup_slot(k.receiver));
            } else if constexpr (std::is_same_v<KT, lir::STupleWrite>) {
                s.mirror_ptr_ = lir_mirror_emit_tuple_write(p, line, k.receiver, k.index, k.value, k.recv_type);
                lir_mirror_set_root_slot(p, s.mirror_ptr_, lookup_slot(k.receiver));
            } else if constexpr (std::is_same_v<KT, lir::SLetElse>) {
                s.mirror_ptr_ = lir_mirror_emit_let_else(p, line, k.pat, k.scrut, k.else_block);
            } else if constexpr (std::is_same_v<KT, lir::SChainFieldWrite>) {
                s.mirror_ptr_ = lir_mirror_emit_chain_field_write(p, line, k.receiver, k.mid_field, k.extras, k.field, k.value);
                lir_mirror_set_root_slot(p, s.mirror_ptr_, lookup_slot(k.receiver));
            } else {
                static_assert(sizeof(K) == 0, "make_stmt_emit: unknown stmt kind");
            }
        }
        (void)k;  // payload swallowed — only mirror_ptr_ matters now
        if (s.mirror_ptr_ == nullptr) return lir_view::StmtRef{};
        return lir_view::StmtRef(cur_prog_->type_pool.arena(), s.mirror_ptr_);
    }

    template<typename K>
    lir::WritValPtr alloc_hv_emit(K&& k) {
        using KT = std::decay_t<K>;
        auto& p = *cur_prog_;
        const uint8_t* mo = nullptr;
        if constexpr (std::is_same_v<KT, lir::WVNull>) {
            mo = lir_mirror_emit_hv_null(p);
        } else if constexpr (std::is_same_v<KT, lir::WVBool>) {
            mo = lir_mirror_emit_hv_bool(p, k.value);
        } else if constexpr (std::is_same_v<KT, lir::WVInt>) {
            mo = lir_mirror_emit_hv_int(p, k.value);
        } else if constexpr (std::is_same_v<KT, lir::WVFloat>) {
            mo = lir_mirror_emit_hv_float(p, k.value);
        } else if constexpr (std::is_same_v<KT, lir::WVStr>) {
            mo = lir_mirror_emit_hv_str(p, k.value);
        } else if constexpr (std::is_same_v<KT, lir::WVMap>) {
            mo = lir_mirror_emit_hv_map(p, k.entries, k.key_type);
        } else if constexpr (std::is_same_v<KT, lir::WVArray>) {
            mo = lir_mirror_emit_hv_array(p, k.elements, k.elem_type);
        } else if constexpr (std::is_same_v<KT, lir::WVCapture>) {
            mo = lir_mirror_emit_hv_capture(p, k.param_index, k.value_index);
        } else if constexpr (std::is_same_v<KT, lir::WVType>) {
            mo = lir_mirror_emit_hv_type(p, k.kind, k.uid, k.name, k.type);
        } else {
            static_assert(sizeof(K) == 0, "alloc_hv_emit: unknown WritVal payload");
        }
        (void)k;  // payload consumed by per-kind dispatch above
        auto* hv = lir::alloc_writ_val(*cur_prog_);
        hv->mirror_ptr_ = mo;
        return hv;
    }

    // ── File / line tracking ─────────────────────────────────────

    const std::vector<std::string>* filenames_    = nullptr;
    const std::vector<bool>*        from_binary_  = nullptr;
    // Phase 6 (multi-arena IR) item-level lazy. Parallel to from_binary_;
    // per-AST flag indicating the source archive shipped only parsed AST
    // (no .o, no LIR blob — see ModuleManifest::lazy). Stamped onto
    // FunctionDraft.from_lazy_module; consumed by post-mono reach analysis to
    // skip mlir-gen for lazy fns not reached from any non-lazy caller.
    const std::vector<bool>*        is_lazy_      = nullptr;
    // Module system: per-AST owning-module id, parallel to from_binary_.
    // Empty/null → no module (plain user program); a non-empty id is baked
    // into the symbol mangle so same-named packages from different modules
    // (or versions) get distinct symbols (C++ module-linkage model).
    const std::vector<std::string>* module_ids_   = nullptr;
    // UnitGraph §1.2: per-AST compile-unit key, parallel to filenames_.
    const std::vector<std::string>* ast_unit_key_ = nullptr;
    // SemaOptions::ast_home: a doc emitted for a block-local trigger target.
    const std::vector<std::string>* ast_home_ = nullptr;
    std::string_view home_of_(size_t ai) const {
        return ast_home_ && ai < ast_home_->size() ? std::string_view((*ast_home_)[ai]) : std::string_view{};
    }
    // Module system: package dotted-name → owning-module id, accumulated across
    // all files (own + binary). Copied into LProgram::pkg_module_ids so mono
    // can module-qualify synthesised method-call symbols. One package maps to
    // one module in a coherent build.
    std::unordered_map<std::string, std::string> pkg_module_ids_;
    // G156-1: bare nominal names declared in ≥2 DISTINCT packages across the full
    // transitive type universe (own + binary deps). Built post-collect from
    // structs_/enums_ and threaded via set_ambiguous_type_names so the type-arg
    // manglers tag ONLY genuine cross-package collisions. Lives on the checker so
    // the installed pointer stays valid through lower_program's mangling.
    // §3: module canonical NAME → id (from SemaOptions; resolves `use pkg from
    // <name>`). nullptr/empty → `from` clauses can't resolve.
    const std::unordered_map<std::string, std::string>* module_name_to_id_ = nullptr;
    std::string  file_;
    std::string  cur_package_;
    lir::LProgram* cur_prog_ = nullptr;  // set during lower_module_items, used by lower_generic_call
    bool         cur_from_binary_ = false;   // current file is from a binary module
    // A struct / enum declared in a source this run compiles: its file and line
    // (a declaration-site diagnostic after collection, E0392).
    std::unordered_map<DefId, std::pair<std::string, uint32_t>> decl_pos_;
    std::string  cur_module_id_;             // owning-module id of the current file (mangle key)
    // UnitGraph §1.2: compile-unit key of the current file. Kept in lockstep
    // with file_ at every place file_ is assigned — a fn stamped with a stale
    // key would be scheduled into the wrong object, so the two move together.
    std::string  cur_unit_key_;
    // The unit key for ast index `ai`. Delegates to THE rule in unit_graph.hpp
    // — sema stamps functions with it and UnitGraph::build creates nodes with
    // it, so a function can never be stamped into a unit the graph never made.
    // Sema never stamps an empty key, so an EMPTY UNIT_KEY on a function means
    // exactly "undeclared, owner derived" (mono clone / dependency body).
    std::string unit_key_for_ast(size_t ai) const {
        static const std::vector<std::string> kEmpty;
        return logos::compiler::unit_key_for_ast(filenames_ ? *filenames_ : kEmpty,
                                                 ast_unit_key_ ? *ast_unit_key_ : kEmpty,
                                                 ai);
    }
    bool         cur_from_lazy_   = false;   // current file is from a lazy archive
    uint32_t     node_line_ = 0;
    int64_t      node_span_ = 0;   // SRC_SPAN of the node node_line_ came from (0 = none)

    // Per-file import scope (wildcard: `use foo.bar;` makes all pub symbols of foo.bar visible)
    struct ImportScope {
        std::vector<std::string> wildcard_packages;
        // §3: `use pkg from <module>;` — package dotted-name → REQUIRED owning
        // module id. A candidate for such a package is visible only if its
        // fi->module_id matches. Absent ⇒ plain `use pkg;` (any module).
        std::unordered_map<std::string, std::string> pkg_from_module_id;
        // CP-cm-02: `use pkg.Path.Type.{V1, V2, …};` brings enum variants
        // into bare scope. Map keyed by the bare variant name → the dotted
        // enum-type qualifier so lookup paths can resolve `V1` as if it
        // were written `Type::V1`. Last-write-wins on name collision.
        std::unordered_map<std::string, std::string> variant_aliases;
        // `use pkg.path.Item as Alias;` — Alias → (package, item name). A
        // type-namespace binding: it answers a type / trait lookup of Alias
        // and shadows every wildcard import of that name.
        std::unordered_map<std::string, std::pair<std::string, std::string>> item_aliases;
        // `use pkg.path.f;` naming no type: a value item (fn / const / static)
        // under its own name. Resolved by the value resolver after the
        // package's own items; checked once every value is interned
        // (check_value_imports_), since collect interns fns as it walks.
        struct ValueImport { std::string pkg, item; uint32_t line; int64_t span; bool reexported = false; };
        std::unordered_map<std::string, ValueImport> value_aliases;
        // Every `[pub] use pkg.Item [as A];` of this scope, for its own checks.
        struct NamedImport { std::string pkg, item; uint32_t line; int64_t span; Visibility vis; };
        std::vector<NamedImport> named;
    };
    ImportScope cur_imports_;
    // A body lowered away from where it is written (a trait's default method or const, an associated
    // const's value) is judged where it is WRITTEN, as rustc checks it once there: its names resolve in
    // that file's imports and package, and privacy is that package's and module's. Each AST zone's file
    // root, recorded as the lang-item pass walks every ast, and that file's scope, built on first ask.
    // The guard restores the scope; what the body emits (a closure) stays the lowering package's.
    std::unordered_map<const writ::MemHolder*, writ::TinyMapView> holder_roots_;
    std::unordered_map<const writ::MemHolder*, ImportScope> holder_imports_;
    struct DefaultBodyScope {
        SemaChecker* s = nullptr;
        std::optional<ImportScope> saved;
        bool saved_in_default = false;
        std::string saved_pkg, saved_mod, saved_emit, saved_emit_mod;
        ~DefaultBodyScope() {
            if (!saved) return;
            s->cur_imports_ = std::move(*saved);
            s->in_default_body_ = saved_in_default;
            s->cur_package_ = std::move(saved_pkg);
            s->cur_module_id_ = std::move(saved_mod);
            s->emit_pkg_override_ = std::move(saved_emit);
            s->emit_mod_override_ = std::move(saved_emit_mod);
        }
    };
    // The package and module what a body declares or emits (its fn, a closure) belongs to: the lowering
    // one, also inside a DefaultBodyScope.
    std::string emit_pkg_override_, emit_mod_override_;
    const std::string& emit_pkg_() const { return emit_pkg_override_.empty() ? cur_package_ : emit_pkg_override_; }
    const std::string& emit_mod_() const { return emit_pkg_override_.empty() ? cur_module_id_ : emit_mod_override_; }
    // The zone holding an AST value (an associated const's value), for its DefaultBodyScope.
    const writ::MemHolder* holder_of_ast_(writ::AnyVal v) const;
    // An associated const's value folded at a use site, judged where it is written.
    auto ctfe_def_site_(writ::AnyVal init) {
        auto scope = default_body_scope_(holder_of_ast_(init));
        return ctfe_eval_const(map_of(init), holder_);
    }
    // Set while a default body is read in its trait's scope: its type parameters were declared there, so
    // the implementing file's types do not shadow them (collect_fn's B-gn-05 warning).
    bool in_default_body_ = false;
    // While a trait's default method is lowered for an impl: its trait's const
    // parameters' declared types, by name (lower_var_ref reads one as the impl's
    // argument, current_type_params_ holding it).
    logos::compiler::StrMap<TypeRef> dm_const_param_types_;
    DefaultBodyScope default_body_scope_(const writ::MemHolder* h);
    // That file's import scope (built on first ask); null for a zone that is no file root.
    const ImportScope* file_imports_(const writ::MemHolder* h);
    // An operator (`*x`, autoderef) names its lang-item trait whatever the scope imports (rustc): while
    // its call resolves, that trait's methods are candidates (filter_visible_). A method call written
    // as one (`x.deref()`) still needs the trait in scope.
    std::string_view lang_op_trait_;
    lir::LExprPtr lang_op_call_(lir::EMethodCall mc, TypeRef ret, std::string_view trait) {
        const auto saved = std::exchange(lang_op_trait_, trait);
        auto call = method_call_resolved_(std::move(mc), ret);
        lang_op_trait_ = saved;
        return call;
    }
    // An import's own checks, once every item is interned: E0603 (an item not
    // visible here), E0364 (a `pub use` re-exporting an item beyond its
    // visibility; ADR 0054 D4, V7), E0432, E0255, a renamed const.
    void check_value_imports_() { check_imports_of_(cur_imports_); }
    void check_imports_of_(const ImportScope& scope) {
        auto at = [&](uint32_t line, int64_t span, const std::string& msg) {
            const uint32_t saved_line = node_line_;
            const auto saved_span = node_span_;
            const auto saved_ctx = ctx_;
            node_line_ = line; node_span_ = span; ctx_.clear();
            error(msg);
            node_line_ = saved_line; node_span_ = saved_span; ctx_ = saved_ctx;
        };
        for (auto& ni : scope.named) {
            const DefNs ns = defs_.find(DefNs::Type, ni.pkg, ni.item) ? DefNs::Type : DefNs::Value;
            if (auto v = item_vis_(ns, ni.pkg, ni.item); !v) continue;
            else if (!visible_from_(ns, ni.pkg, ni.item, cur_package_))
                at(ni.line, ni.span, vis_denial_(*v, ni.item, ni.pkg) + " (E0603)");
            else if (!v->is_public && (ni.vis.is_public || !pkg_within(ni.vis.scope, v->scope)))
                at(ni.line, ni.span, v->scope.empty()
                    ? std::format("`{}` is only public within its module, and cannot be re-exported outside (E0364)", ni.item)
                    : std::format("`{}` is private, and cannot be re-exported (E0364)", ni.item));
        }
        for (auto& [name, vi] : scope.value_aliases)
            if (vi.reexported) continue;
            else if (DefId d = defs_.find(DefNs::Value, vi.pkg, vi.item);
                     d && name != vi.item && defs_[d].kind != DefKind::Fn)
                at(vi.line, vi.span, std::format("`use {}.{} as {};`: renaming a constant or static is not supported "
                                                 "(import it by its own name)", vi.pkg, vi.item, name));
            else if (!defs_.find(DefNs::Value, vi.pkg, vi.item))
                at(vi.line, vi.span, std::format("unresolved import `{}.{}`: package `{}` declares no `{}` (E0432)",
                                                 vi.pkg, vi.item, vi.pkg, vi.item));
            else if (vi.pkg != cur_package_ && defs_.find(DefNs::Value, cur_package_, vi.item))
                at(vi.line, vi.span, std::format("the name `{}` is defined multiple times: imported and declared "
                                                 "in this package (E0255)", vi.item));
    }
    ImportScope build_import_scope_(writ::TinyMapView root, bool diagnose);

    // Qualified key: "pkg::name" or "name" if pkg empty
    //
    // ⚠ THE PACKAGE HALF IS CHECKED HERE. Eleven sites across sema.cpp /
    // sema_collect.cpp / this header take a symbol-table key apart again at
    // `::` — `SemaCache::reset_user_state`, `take_snapshot`, `install_snapshot`,
    // `run` (×3), `compute_auto_copy_types`, the StableLayout field check, the
    // B-at-01 annotation census, `check_recursive_value_types` (×2). Every one
    // of them cuts to recover the PACKAGE half, and every one is correct only
    // while the key holds AT MOST ONE separator. That is a whole-program
    // property, and a whole-program property defended by a comment is exactly
    // how `Mono::concrete_impls_` stayed a latent miscompile for as long as it
    // did: its `k.find("::")` rested on a comment asserting the left operand is
    // a bare trait name. So: a CHECK, not a comment.
    //
    // Package spellings cannot contain `::` by construction —
    // `SemaChecker::read_package_name` joins `la::mod::PATH_PARTS` with `"."` —
    // and this asserts that where a future qualified package would first
    // arrive. Always-on (not NDEBUG-gated): a check that vanishes in the
    // shipping build is not the instrument this class needs.
    //
    // ⚠ AND THE `name` HALF IS **NOT** CHECKED HERE — MEASURED, not assumed.
    // Checking it aborts the stdlib build immediately:
    //   sema_key(pkg='logos.lang.fabric', name='PrimVec$G1$DT::Prim')
    // from `lookup_qualified_` ← `find_struct_by_name` ← `lower_field_read`.
    // sema_key is BOTH the key composer (at the ~20 collect/insert sites) and
    // the PROBE composer (`lookup_qualified_` builds a candidate key per
    // package), and the probe's `name` is a user-written type spelling, which
    // for an un-normalised associated-type projection legitimately contains
    // `::`. Such a probe never matches and never inserts, so it is harmless —
    // but it means "no operand is qualified" is FALSE as a global statement.
    // The property the splitters actually need is about the keys that are
    // STORED, and it is enforced over the stored keys by
    // `check_symbol_key_separators` (called from `run`), which is blind to who
    // composed them and therefore also covers keys built by raw `+ "::" +`.
    [[noreturn]] static void sema_key_qualified_operand(
            const char* which, std::string_view pkg, std::string_view name) {
        std::fprintf(stderr,
            "logosc INTERNAL: sema_key(%s) operand is already qualified: "
            "pkg='%.*s' name='%.*s'\n"
            "  The symbol-table key \"pkg::name\" is split back apart at `::` by "
            "eleven sites in sema; a qualified operand makes every one of those "
            "splits cut in the wrong place. Carry the parts (a pair/tuple key) "
            "instead of composing a string that must be re-parsed.\n",
            which, (int)pkg.size(), pkg.data(), (int)name.size(), name.data());
        std::abort();
    }
    static std::string sema_key(std::string_view pkg, std::string_view name) {
        if (pkg.find("::") != std::string_view::npos)
            sema_key_qualified_operand("pkg", pkg, name);
        if (pkg.empty()) return std::string(name);
        std::string r;
        r.reserve(pkg.size() + 2 + name.size());
        r.append(pkg); r.append("::"); r.append(name);
        return r;
    }

    // THE STORED-KEY INVARIANT the `rfind("::")` splitters depend on.
    //
    // Two different cuts are in use over these tables and they only agree while
    // a key holds AT MOST ONE separator:
    //   * FIRST cut (`key.find("::")`) — `SemaCache::reset_user_state` and
    //     `take_snapshot`'s `erase_pkg_key`; wants only a separator-free PACKAGE
    //     half, which `sema_key`'s own check above already guarantees.
    //   * LAST cut (`key.rfind("::")`) — `install_snapshot`'s const-index
    //     rebuild over `module_consts_`, `run`'s `bare_of` over
    //     `structs_`/`enums_`, `run`'s layout-recording sweep and
    //     `compute_auto_copy_types` and the StableLayout field scan over
    //     `structs_`, `sema_collect`'s B-at-01 census over `datatypes_`, and
    //     `check_recursive_value_types` over `structs_`/`enums_`.
    // A key with TWO separators makes those two cuts disagree — the first cut
    // yields the real package, the last yields `pkg::Outer` as the "package"
    // and a fragment as the "bare name". That is the `Mono::concrete_impls_`
    // failure mode exactly, and nothing about the text of either call site
    // reveals it; only the population of the map does. So the check is over the
    // POPULATION, not over the call sites, and it is therefore blind to which
    // composer built the key — including keys built by a raw `+ "::" +` rather
    // than by `sema_key`.
    //
    // NOT audited, deliberately: `explicit_type_codes_` (keyed
    // `pkg::Name<Args>`, whose `<Args>` may legitimately carry `::`) and
    // `type_aliases_`/`generic_consts_`, which are only ever FIRST-cut; and
    // `traits_`, whose one `::` site (`resolve_trait_query_name`) is a
    // `== npos` presence test that extracts no substring.
    void check_symbol_key_separators() const {
        auto audit = [](const char* which, const auto& map) {
            for (auto& kv : map) {
                std::string_view k(kv.first);
                auto a = k.find("::");
                if (a == std::string_view::npos) continue;
                if (k.find("::", a + 2) == std::string_view::npos) continue;
                std::fprintf(stderr,
                    "logosc INTERNAL: %s key '%.*s' carries more than one `::`\n"
                    "  Sema recovers the package half of these keys with BOTH "
                    "find(\"::\") and rfind(\"::\"); with two separators the two "
                    "cuts disagree and the bare name silently becomes a fragment. "
                    "Carry the parts (a pair/tuple key) instead of a string that "
                    "must be re-parsed.\n",
                    which, (int)k.size(), k.data());
                std::abort();
            }
        };
        // #438 step 10: structs_, enums_ and datatypes_ are keyed by DefId, so
        // their halves are fields and cannot be miscut. What is left string-keyed
        // and split is module_consts_.
        audit("module_consts_", module_consts_);
    }

    // (#438 step 4) The dual-key invariant that stood here is retired with the
    // second key space: an impl is filed under ONE key — the trait's IDENTITY
    // plus the target — so there is nothing left for the two spellings to drift
    // between, and the bare-text probes ask through `impl_trait_id`, which
    // resolves a compiler-spelled lang item to the same identity.

    // B-mv-03: the GROUND for a bound refusal — WHICH trait the written name
    // denotes here and WHERE the registry was consulted. Empty when the bound's
    // trait owns the bare slot: there is no homonym to disambiguate and the
    // message would only add noise.
    std::string bound_lookup_ground(const TraitBound& b) const {
        if (b.canonical_trait.empty() || b.canonical_trait == b.trait_name)
            return {};
        // #438: say WHICH trait the written name denotes, and name the others
        // only when there are others — the registry has no bare slot for one of
        // them to "own", so claiming that was a message outliving its mechanism.
        std::string others;
        for (auto& [id, ti] : traits_) {
            if (ti.name != b.trait_name || id == b.trait_def) continue;
            others += others.empty() ? "" : ", ";
            others += defs_.path(id);
        }
        return others.empty()
            ? std::format(
                " — here '{}' denotes the trait registered as '{}', and the impl "
                "registry was searched under that identity",
                b.trait_name, b.canonical_trait)
            : std::format(
                " — here '{}' denotes the trait registered as '{}', and the impl "
                "registry was searched under that identity; the same name also "
                "names {} and its impls do NOT satisfy this bound",
                b.trait_name, b.canonical_trait, others);
    }

    // #114 — A TYPEVAR ARGUMENT IS A MOVE UNLESS ITS PARAMETER IS `Copy`-BOUND.
    //
    // The three INDIRECT-call arms (`f(args)` through a callable variable, and
    // the two expression-as-callee arms) used to skip EVERY TypeVar argument
    // when marking by-value args moved, on the ground that "`T: Copy` → passed
    // by copy, reused after the call". That blanket skip bought the suppression
    // of one over-refusal at the price of a DOUBLE FREE for every non-Copy `T`.
    // MEASURED at 93e123df with a heap-owning payload:
    //     fn go<Item>(v: Item, f: fn(Item) -> bool) { f(v); }
    //     go::<Inner>(mk(1), pred)
    //   -> `DROP n=1` twice, `free(): double free detected in tcache 2`, rc 134.
    // The direct-call path (`track_args_moved`) has no such skip, which is why
    // the same program with `eat::<Item>(v)` is clean — the two paths disagreed.
    // That two-line program is the whole of #114: `Iterator::any`/`all`/
    // `position`/`fold` reach it because a trait default calls its `FnMut`
    // parameter with a by-value `Item`.
    //
    // The question decidable AT SEMA is not "will the instantiation be Copy"
    // (it is a TypeVar; it is not known here) but Rust's own rule: does the
    // PARAMETER carry a `Copy` bound. An unbounded `T` is a move type at the
    // generic site even when some instantiation happens to be Copy — Rust
    // refuses reuse-after-move there too. So: skip only the Copy-BOUNDED ones.
    bool typevar_param_is_copy_bounded(TypeRef t) const {
        if (!t || TypeRef(t).kind() != LogosType::Kind::TypeVar) return false;
        // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the signature being
        // checked — see SemaChecker::normalize_assoc_eq for the full ground.
        auto it = current_type_bounds_.find(
            std::string(TypeRef(t).type_var_name()));
        if (it == current_type_bounds_.end()) return false;
        // ⚠ A TRAILING SEGMENT IS NOT AN IDENTITY: this site compared
        // `last_seg(...) == "Copy"`, blind to a user's own `trait Copy`.
        for (auto& b : it->second)
            if (bound_is_copy_lang_item(b.trait_name, b.canonical_trait))
                return true;
        return false;
    }

    uint32_t     tmp_var_count_ = 0;   // for generating unique internal names

    int64_t get_span(writ::TinyMapView node) noexcept {
        using namespace sema_detail;
        if (node.is_null()) return 0;
        AnyVal av = node.get(la::SRC_SPAN.code);
        if (av.is_null() || !av.is_value()) return 0;
        return av.as_i56();
    }
    // The position a node's diagnostics carry. Inside a spliced fragment a node
    // with none (a macro template's) keeps the enclosing one: the invocation.
    void enter_node_pos_(writ::TinyMapView node) noexcept {
        uint32_t l = get_line(node);
        if (l == 0 && fragment_depth_ > 0) return;
        node_line_ = l;
        node_span_ = get_span(node);
    }
    uint32_t get_line(writ::TinyMapView node) noexcept {
        using namespace sema_detail;
        if (node.is_null()) return 0;
        AnyVal av = node.get(la::SRC_LINE.code);
        if (av.is_null() || !av.is_value()) return 0;
        return av.as_value<uint32_t>();
    }

    // ── meta @{} helpers ─────────────────────────────────────────


    // ── Writ helpers ───────────────────────────────────────────

    writ::MemHolder* holder_ = nullptr;

    // Slice 7 of metaprog-quote: lower_writ_blob may build a Writ doc
    // from blob bytes (when the blob carries an AST fragment) and recurse
    // into lower_expr while pointing holder_ at the new doc's holder.
    // The Writ objects must outlive the recursion AND any LIR mirror
    // back-fill that runs later — keep them alive for the SemaChecker's
    // lifetime by stashing here.
    std::vector<writ::Writ> blob_docs_;
    // Nonzero while lowering a spliced fragment. A metacall site records an
    // offset into the file's AST document, and a fragment is not in it: the
    // driver's splice would write through a foreign offset.
    int fragment_depth_ = 0;
    bool site_in_fragment_(std::string_view callee) {
        if (fragment_depth_ == 0) return false;
        error(std::format("macro '{}!' inside another macro's expansion is not supported "
                          "(only the format family, assert!, matches! and dbg! expand there)",
                          callee));
        return true;
    }

    // ── SYNTHESIZED AST — a desugaring lowers BY DELEGATION ─────────────
    // `if let` is `match VALUE { PAT [if GUARD] => THEN, _ => ELSE }`,
    // `while let` is `loop { match … { … , _ => break } }`, a let-chain is
    // that nested once per segment. Each builds the node the ONE lowering
    // that owns the ownership protocol reads (lower_match / lower_match_expr
    // / lower_loop) and hands it over; the second copy of the arm shape had
    // no temp hoist, no scrutinee move and no arm drop (PROBES.md 2026-09-06c
    // §1c) and is gone. Nodes live in this never-move arena and reference
    // the ORIGINAL subtrees by AnyVal — a self-relative ref resolves across
    // arenas, so no source node is copied and a side table keyed on a source
    // node's address (extending_borrow_nodes_) stays valid.
    writ::Writ synth_doc_;
    writ::AnyVal synth_node(int32_t code, uint32_t line,
                            std::initializer_list<std::pair<uint8_t, writ::AnyVal>> keys);
    writ::AnyVal synth_array(const std::vector<writ::AnyVal>& items);
    // A copy of `n` with `key` replaced by `v` (every other key referenced as is).
    writ::AnyVal synth_with_key(writ::TinyMapView n, uint8_t key, writ::AnyVal v);
    // `R.f[i] = v` whose place chain is rooted in an RVALUE `R` (an array /
    // tuple / struct literal, a call): `{ let __v = v; let mut __t = R;
    // __t.f[i] = __v; }` — Rust's order (the value first), and the temporary
    // drops at the end of the statement. Null when the root is a place.
    void check_index_mut_value_(lir::LExprPtr& val, TypeRef ref_out, const std::string& arr_name);
    std::optional<lir_view::StmtRef> lower_temp_rooted_place_assign_(writ::TinyMapView node,
                                                                    writ::TinyMapView place);
    writ::AnyVal synth_str(std::string_view text);
    // A generic trait impl's `const N: T = v;` — written, or the trait's
    // default it omits — as the receiver-less method `fn kassoc_N() -> T {
    // return v; }` of the impl: one node per (item or impl, const), made at
    // collection and lowered from the same node.
    std::map<std::pair<const void*, std::string>, writ::AnyVal> const_accessor_fns_;
    writ::TinyMapView const_accessor_fn_(const void* owner, const std::string& name, writ::AnyVal type,
                                         writ::AnyVal value, uint32_t line);
    // `place op= v` over a type parameter bounded by `<Op>Assign`: the trait
    // method call `place.op_assign(v)` (it desugared to `place = place op v`,
    // which calls `Op` — another method, or a refusal without Copy).
    std::optional<lir_view::StmtRef> typevar_op_assign_(TypeRef t, writ::AnyVal recv_av, writ::AnyVal val_av,
                                                        const std::string& base_op);
    writ::AnyVal synth_block(const std::vector<writ::AnyVal>& stmts, uint32_t line);

    int32_t code_of(writ::TinyMapView node) noexcept {
        using namespace sema_detail;
        if (node.is_null()) return -1;
        AnyVal av = node.get(la::CODE.code);
        return av.is_null() ? -1 : av.as_value<int32_t>();
    }

    std::string_view str_of(writ::AnyVal av) noexcept {
        using namespace sema_detail;
        if (av.is_null()) return {};
        check_view_kind_(av, logos::writ::type_hash::WritString, "str_of", "a string");
        return StringView(av, holder_).view();
    }
    // A typed read of a value of another type is an internal error, not a view over foreign bytes.
    void check_view_kind_(writ::AnyVal av, uint64_t want, const char* reader, const char* what) const noexcept {
        const uint8_t* p = av.is_ref() ? av.resolve() : nullptr;
        const uint64_t tc = p ? logos::writ::TypeTag::read_before(p).type_code() : 0;
        if (p && tc == want) return;
        std::fprintf(stderr, "internal compiler error: %s: the value is not %s (%s %llu) at %s:%u [%s]\n", reader, what,
                     p ? "type code" : "an inline value, bits", p ? (unsigned long long)tc : (unsigned long long)av.raw(),
                     file_.c_str(), node_line_, ctx_.c_str());
        std::abort();
    }

    writ::TinyMapView map_of(writ::AnyVal av) noexcept {
        using namespace sema_detail;
        if (av.is_null()) return TinyMapView{};
        // Type-checked: a non-TOM pointee (string / array — e.g. `$...`
        // collector junk or antiquot leftovers in post-subst synth docs)
        // yields the null view instead of a garbage map over foreign bytes.
        // Callers already handle null; before this, walking an arbitrary
        // emitted doc (--gen-dir render) could segfault on such elements.
        if (!av.is_pointer()) return TinyMapView{};
        const uint8_t* p = av.resolve();
        if (!p || logos::writ::TypeTag::read_before(p).type_code()
                      != logos::writ::type_hash::TinyObjectMap)
            return TinyMapView{};
        return TinyMapView(av, holder_);
    }

    // ADR 0054 D2: an item decl's visibility, from IS_PUB and the VIS sub-node
    // (grammar `pub_vis`; the `pub(#v)` antiquote builds the same node),
    // resolved against the declaring package cur_package_. `pub(in path)` is
    // NAME "in", VALUE the first segment, ITEMS the rest.
    Visibility read_vis(writ::TinyMapView node) {
        using namespace sema_detail;
        const Visibility own{false, cur_package_};
        bool pub = false;
        if (node.has_key(la::IS_PUB)) {
            AnyVal pv = node.get(la::IS_PUB.code);
            pub = !pv.is_null() && pv.is_value() && pv.as_value<uint8_t>() != 0;
        }
        writ::TinyMapView vis;
        if (node.has_key(la::VIS) && node.get(la::VIS.code).is_pointer()) {
            vis = map_of(node.get(la::VIS.code));
            pub = true;
        }
        if (!pub) return own;
        if (vis.is_null() || !vis.has_key(la::NAME)) return {true, {}};
        std::string w(str_of(vis.get(la::NAME.code)));
        std::vector<std::string> path;
        if (w.empty()) return {true, {}};
        if (w == "crate") return {false, {}};
        if (w == "self") return own;
        if (w == "super") path = {"super"};
        else if (w == "in") {
            path.emplace_back(str_of(vis.get(la::VALUE.code)));
            auto parts = arr_of(vis.has_key(la::ITEMS) ? vis.get(la::ITEMS.code) : writ::AnyVal{});
            for (uint64_t i = 0; i < parts.size(); ++i)
                path.emplace_back(str_of(map_of(parts.get(i)).get(la::NAME.code)));
        } else {
            error(std::format("unsupported visibility `pub({})` — Rust's `pub(crate)` / "
                              "`pub(super)` / `pub(self)` / `pub(in path)` are recognised", w));
            return own;
        }
        // Rust's path rules: `crate` / `self` lead, `super` climbs; any other lead
        // is the absolute dotted package path (DIVERGENCES A9).
        std::string scope = path[0] == "self" || path[0] == "super" ? cur_package_ : std::string{};
        size_t i = path[0] == "crate" || path[0] == "self" ? 1 : 0;
        for (; i < path.size() && path[i] == "super"; ++i) {
            if (scope.empty()) {
                error("failed to resolve: there are too many leading `super` keywords (E0433)");
                return own;
            }
            const auto dot = scope.rfind('.');
            scope.resize(dot == std::string::npos ? 0 : dot);
        }
        for (; i < path.size(); ++i) scope += (scope.empty() ? "" : ".") + path[i];
        if (pkg_within(cur_package_, scope)) return {false, scope};
        auto mit = pkg_module_ids_.find(scope);
        error(loaded_pkgs_.count(scope) && (mit == pkg_module_ids_.end() || mit->second == cur_module_id_)
            ? std::format("visibilities can only be restricted to ancestor packages: '{}' is not an "
                          "ancestor of '{}' (E0742)", scope, cur_package_)
            : std::format("failed to resolve: no package `{}` in this module (E0433)", scope));
        return own;
    }

    writ::ArrayView arr_of(writ::AnyVal av) noexcept {
        using namespace sema_detail;
        if (!av.is_null()) check_view_kind_(av, logos::writ::type_hash::Array, "arr_of", "an array");
        return ArrayView(av, holder_);
    }

    // ── Call/method argument parsing ──────────────────────────────
    // A call/method-call node's ARGS appears in one of three shapes, which
    // were re-parsed inline at every dispatch site in lower_method_call /
    // lower_call / lower_generic_call:
    //   - absent / null            → no args
    //   - turbofish form `{ITEMS:[…]}` (a map carrying the arg list under
    //     ITEMS, emitted by the turbofish-bearing CALL/METHOD_CALL alt)
    //   - legacy flat ObjectArray  → the arg nodes directly
    // collect_arg_asts returns the arg AST nodes in source order; callers
    // apply their own lowering policy (lower_expr vs lower_arg_with_hint).
    // The shape probe order (ITEMS first, else pointer-array) matches the
    // historical inline logic exactly.
    std::vector<writ::TinyMapView> collect_arg_asts(writ::TinyMapView node) noexcept {
        using namespace sema_detail;
        std::vector<writ::TinyMapView> out;
        if (!node.has_key(la::ARGS)) return out;
        auto args_av = node.get(la::ARGS.code);
        if (args_av.is_null()) return out;
        auto args_list = map_of(args_av);
        if (args_list.has_key(la::ITEMS)) {
            auto items = arr_of(args_list.get(la::ITEMS.code));
            for (uint64_t i = 0; i < items.size(); ++i)
                out.push_back(map_of(items.get(i)));
        } else if (args_av.is_pointer()) {
            auto arr = arr_of(args_av);
            for (uint64_t i = 0; i < arr.size(); ++i)
                out.push_back(map_of(arr.get(i)));
        }
        return out;
    }

    // collect_arg_asts + lower each via lower_expr. Replaces the common
    // "parse the args and lower them" idiom (no per-arg type hint).
    std::vector<lir::LExprPtr> lower_call_args(writ::TinyMapView node) {
        std::vector<lir::LExprPtr> args;
        for (auto an : collect_arg_asts(node)) {
            args.push_back(lower_expr(an));
            refuse_unsized_rvalue_(an, args.back());
        }
        return args;
    }
    // A `*x` that yielded an unsized place (`dyn Tr`, `[T]`, `str`) taken BY VALUE
    // (a `let` initializer, an argument, a returned value): rustc E0277. The flag
    // is the deref's own when `n` is that deref (lower_deref resets it first).
    bool refuse_unsized_rvalue_(writ::TinyMapView n, const lir::LExprPtr& e);

    // ── Diagnostics ──────────────────────────────────────────────

    SemaResult result_;
    std::string ctx_;
    int         closure_counter_ = 0;
    std::string cur_fn_symbol_;                         // ADR 0053 D3: the symbol of the fn whose body is lowered
    std::vector<std::string> cur_fn_tparams_;           // ADR 0053 N5: and its (impl's and own) type parameters
    logos::compiler::StrMap<uint32_t> closure_index_;   // and the next literal index per such item

    // ── Stdlib-intrinsic type predicates (catalog-cleanup Step 5) ──────
    // Replaces ad-hoc `t.struct_name() == "X"` patterns scattered across
    // sema.  Centralising helps when the stdlib renames a type or when
    // pkg-qualification gets stricter (today these checks are pkg-blind,
    // matching any struct with the bare name; that's intentional for
    // stdlib intrinsics that have a single canonical type).
    static bool is_named_struct(TypeRef t, std::string_view name) {
        if (!t) return false;
        auto k = TypeRef(t).kind();
        return (k == LogosType::Kind::Struct ||
                k == LogosType::Kind::ZonedStruct) &&
               TypeRef(t).struct_name() == name;
    }
    static bool is_named_enum(TypeRef t, std::string_view name) {
        if (!t) return false;
        return TypeRef(t).kind() == LogosType::Kind::Enum &&
               TypeRef(t).enum_name() == name;
    }
    // The `dyn` inside `&Box<dyn Tr>` / `&Rc<dyn Tr>` / `&Arc<dyn Tr>` (the owner STRUCTS, ADR 0052,
    // ADR 0055 D3) when `want` is a borrowed trait object; nullptr otherwise.
    static TypeRef shared_owner_dyn_pointee_(TypeRef got, TypeRef want) {
        using K = LogosType::Kind;
        if (!got || !want || !TypeRef(want).handle_kind().borrowed()) return nullptr;
        if (TypeRef(got).kind() != K::Ref && TypeRef(got).kind() != K::MutRef) return nullptr;
        TypeRef p = TypeRef(got).pointee();
        if (!p || !(is_box(p) || type_is_lang_item_exact(p, "rc") || type_is_lang_item_exact(p, "arc")) ||
            TypeRef(p).type_args().empty()) return nullptr;
        TypeRef d = TypeRef(p).type_args()[0];
        return d && TypeRef(d).kind() == K::UnsizedDyn ? d : TypeRef(nullptr);
    }
    // FQN-checked, the same shape and for the same reason as is_box.
    // `AnyVal` is the one member of this family with NO declaration anywhere:
    // MEASURED over stdlib/, tests/ and the 6132 generated units under
    // build/tests/logos/facts/*/gen/, `struct AnyVal` occurs exactly ONCE
    // tree-wide — in tests/logos/ir/param_attrs_freeze_lattice.logos, as a USER
    // struct. Its only producer is the compiler's own make_struct_type("AnyVal")
    // on the writ path, and that carries NO package: a census over a full 53-
    // target stdlib+examples build saw `is_anyval` answer YES with an EMPTY pkg
    // and with nothing else. So `pkg.empty()` here is the DISCRIMINATOR, not a
    // tolerance hatch — a user `struct AnyVal` always carries its declaring
    // package, and before this it was accepted, lowered to an i32 (mlir_gen_types
    // getI32Type / {4,4} / "no interior pointers") and its i64 field read back as
    // garbage that varied run to run, with no diagnostic (task #99).
    // ⚠ RESIDUAL, unproven: make_struct_type resolves an omitted pkg from the
    // declaration table BY BARE NAME, so a module that BOTH declares its own
    // `struct AnyVal` AND drives the writ path would hand the synthesised type
    // the user's package and be refused here. That direction is an over-refusal,
    // not a wrong answer, and no program in the corpus takes it.
    static bool is_anyval(TypeRef t) {
        return is_named_struct(t, "AnyVal") && TypeRef(t).pkg_name().empty();
    }
    // FQN-checked (task #99). `WritStatic` is declared ONCE tree-wide, in
    // stdlib/lang/writ/wstatic.logos, package `logos.lang.writ.wstatic` — NOT
    // `logos.lang.writ` and not the directory path; the `package` line is the
    // truth. A census over a full 53-target stdlib+examples build and over all
    // 7406 corpus .logos files (5887 of which compile) saw this predicate answer
    // YES for that package and for NOTHING else — never for an empty package —
    // so there is no `pkg.empty()` tolerance here to argue about: it would be a
    // hatch with no measured user.
    static bool is_writ_static(TypeRef t) {
        return is_named_struct(t, "WritStatic") &&
               TypeRef(t).pkg_name() == "logos.lang.writ.wstatic";
    }
    // FQN-checked (task #99). Declared once, stdlib/lang/writ/container.logos:29,
    // package `logos.lang.writ.container`.
    // ⚠ CELL: UNEXERCISED, not dead — same argument as is_string_view. The
    // census never saw it answer YES, and its own call site says why: the live
    // runtime container is `Rc<Writ>`, matched at sema_expr by a SEPARATE
    // disjunct, and the bare `Writ` spelling this predicate names is the legacy
    // one. The type is live in stdlib, so the arm is qualified, not deleted; the
    // B-he-05 `WritStatic ← Writ` diagnostic it gates stays reachable in
    // principle. No fixture can see it either way.
    static bool is_writ(TypeRef t) {
        return is_named_struct(t, "Writ") &&
               TypeRef(t).pkg_name() == "logos.lang.writ.container";
    }
    // FQN-checked (task #99). Declared once, stdlib/lang/writ/wstatic.logos:36,
    // package `logos.lang.writ.wstatic` (the same module as WritStatic).
    // ⚠ CELL: UNEXERCISED, not dead. The census over a full stdlib+examples
    // build and all 7406 corpus .logos never saw this predicate answer YES —
    // but the TYPE is live (wstatic.logos uses it); what no corpus program does
    // is capture a StringView into a writ `${…}`, which is this predicate's one
    // call site (the capture-legality switch in sema_expr). So the arm is
    // QUALIFIED rather than deleted: deleting it would silently retire a
    // capability, while a bare name here would let a user `struct StringView`
    // acquire varchar-capture semantics. No fixture can see either direction —
    // the program that tried is recorded in the task notes.
    static bool is_string_view(TypeRef t) {
        return is_named_struct(t, "StringView") &&
               TypeRef(t).pkg_name() == "logos.lang.writ.wstatic";
    }
    // FQN-checked (task #99). ⚠ `Ident` is declared TWICE in stdlib — at
    // stdlib/mem/core/compiler/tokens/tokens.logos:79 (package
    // `logos.std.compiler.tokens`) and at
    // stdlib/mem/core/compiler/metaprog/ast.logos:158 (package
    // `logos.std.compiler.metaprog`) — so the owning package could not be read
    // off the directory tree; the `package` line and a census were both needed.
    // MEASURED over a full stdlib+examples build and all 7406 corpus .logos:
    // this predicate answers YES for `logos.std.compiler.metaprog` and NOTHING
    // else, never for the tokens `Ident` and never for an empty package. That is
    // consistent with its two call sites, which type quote-placeholder variables.
    static bool is_ident(TypeRef t) {
        return is_named_struct(t, "Ident") &&
               TypeRef(t).pkg_name() == "logos.std.compiler.metaprog";
    }
    // FQN-checked (task #99). Declared once, stdlib/mem/core/compiler/metaprog/
    // ast.logos:203, package `logos.std.compiler.metaprog` (NOT the directory
    // path). Census over a full stdlib+examples build and all 7406 corpus
    // .logos: that package and nothing else, never empty. A user `struct
    // ExprBlob` had already been met once as a live wrong answer (task #59).
    static bool is_exprblob(TypeRef t) {
        return is_named_struct(t, "ExprBlob") &&
               TypeRef(t).pkg_name() == "logos.std.compiler.metaprog";
    }
    // The tag a value antiquote packs with (kAqTypeH ...); 0: not a value.
    static uint8_t antiquote_value_tag_(TypeRef t) {
        if (!t) return 0;
        if (is_named_struct(t, "TypeH") && t.pkg_name() == "logos.std.compiler.metaprog") return kAqTypeH;
        if (t.kind() == LogosType::Kind::Bool) return kAqBool;
        if (is_str_type(t)) return kAqStr;   // `&str` / `&mut str` (a raw `*const str` reads alike)
        if (is_named_struct(t, "String") && t.pkg_name() == "logos.mem.string") return kAqStr;
        for (uint8_t i = 0; i < std::size(kAqIntKinds); ++i)
            if (kAqIntKinds[i].kind == t.kind()) return uint8_t(kAqInt0 + i);
        return 0;
    }
    // What an antiquoted value is, by its type: ONE table for the quote_item!
    // and quote_expr! walks; each keeps its own list of what it admits where.
    // ADR 0059 R2: TypeH splices a type tree, Lit (an integer, bool, &str, String) a literal.
    // R2b: VecTypeH / VecVecTypeH repeat a TypeH into a type position (`#(#t),*`, `#(#(#t),*);*`).
    enum class AqKind : uint8_t { None, Ident, ExprBlob, IdentArray, VecIdent, VecVecIdent, VecExprBlob,
                                  TypeH, Lit, VecTypeH, VecVecTypeH };
    static AqKind classify_antiquote_value_(TypeRef t) {
        auto is_struct = [](TypeRef x) { return x && x.kind() == LogosType::Kind::Struct; };
        if (is_struct(t) && is_ident(t)) return AqKind::Ident;
        if (is_struct(t) && is_exprblob(t)) return AqKind::ExprBlob;
        if (uint8_t g = antiquote_value_tag_(t)) return g == kAqTypeH ? AqKind::TypeH : AqKind::Lit;
        if (t && t.kind() == LogosType::Kind::Array && is_struct(t.elem()) && is_ident(t.elem()))
            return AqKind::IdentArray;
        if (!is_stdlib_vec(t) || t.type_args().size() != 1) return AqKind::None;
        switch (classify_antiquote_value_(t.type_args()[0])) {
        case AqKind::Ident:    return AqKind::VecIdent;
        case AqKind::ExprBlob: return AqKind::VecExprBlob;
        case AqKind::VecIdent: return AqKind::VecVecIdent;
        case AqKind::TypeH:    return AqKind::VecTypeH;
        case AqKind::VecTypeH: return AqKind::VecVecTypeH;
        default:               return AqKind::None;
        }
    }
    // Where a value antiquote may land, by the placeholder node's CODE: null, or why not (follows the `#v`).
    static const char* antiquote_value_misplaced_(AqKind k, int32_t code, uint8_t tag = 0) {
        if (code == sema_detail::la::FIELD_READ.code)   // `x.#i`: a tuple index, as Rust's `syn::Index`
            return k == AqKind::Lit && tag >= kAqInt0 && unsigned(tag - kAqInt0) < std::size(kAqIntKinds)
                   && !kAqIntKinds[tag - kAqInt0].is_signed
                 ? nullptr : "— a field selector takes an Ident or an unsigned integer (a tuple index)";
        if (code == sema_detail::la::WRIT_ANTIQUOT.code)   // an Ident is the Writ string of its text
            return k == AqKind::TypeH || k == AqKind::Lit || k == AqKind::Ident ? nullptr
                 : "in a Writ value — expected an integer, bool, &str, String, Ident or TypeH";
        if (k == AqKind::TypeH)
            return code == sema_detail::la::TYPE_REF.code ? nullptr : "— a TypeH splices into a type position only";
        // An integer in a type position is a const generic argument (`f::<#n>()`, `[T; #n]` aside).
        if (code == sema_detail::la::TYPE_REF.code)
            return tag >= kAqInt0 && unsigned(tag - kAqInt0) < std::size(kAqIntKinds) ? nullptr
                 : "— a literal splices into an expression position, or an integer into a const generic argument";
        return code == sema_detail::la::VAR_REF.code ? nullptr : "— a literal splices into an expression position, or an integer into a const generic argument";
    }
    // `#v` of a Writ literal that no quote substitutes.
    std::string writ_antiquote_outside_(writ::TinyMapView n) {
        writ::AnyVal nv = n.get(sema_detail::la::NAME_VAR.code);
        const bool named = nv.is_pointer()
            && writ::TypeTag::read_before(nv.resolve()).type_code() == writ::type_hash::WritString;
        return std::format("`#{}` in a Writ literal is an antiquote: valid only inside quote_item! / quote_expr!",
                           named ? std::string(str_of(nv)) : std::string("(…)"));
    }
    // ── DELETED (task #99): `is_dataref`, and both arms it gated. ──────────
    // Unlike its eight siblings, this predicate's SUBJECT does not exist:
    // `struct DataRef` is declared in NO .logos anywhere — not in stdlib/, not
    // in tests/, not in any of the 6132 generated units under
    // build/tests/logos/facts/*/gen/ — and the compiler never synthesises one
    // (no make_struct_type("DataRef") site). The only three mentions left in the
    // tree are prose: a docs line, a `type_diag_2` .expected, and two pass
    // fixtures whose comments call `Held<T>` "the writ successor of DataRef".
    // An instrumented census over a full 53-target stdlib+examples build and all
    // 7406 corpus .logos confirmed it answered YES zero times. So this was not
    // an unexercised path (is_writ / is_string_view's cell — their types are
    // live) but an arm no program can reach, kept alive only by a bare name that
    // a user `struct DataRef` could have walked into: the ergonomic-deref write
    // and read would then have fired on a stranger's struct, in unsafe context,
    // through a `.mut_ptr()` / `.ptr()` method it does not have. Deleted rather
    // than shipped guarded.
    // FQN-checked (task #99). Declared once, stdlib/mem/core/compiler/metaprog/
    // ast.logos:189, package `logos.std.compiler.metaprog`. Census: that package
    // and nothing else, never empty.
    static bool is_quote_item_blob(TypeRef t) {
        return is_named_struct(t, "QuoteItemBlob") &&
               TypeRef(t).pkg_name() == "logos.std.compiler.metaprog";
    }
    // FQN-checked (task #99). Declared once, stdlib/mem/core/compiler/metaprog/
    // itemlist.logos:18 — package `logos.std.compiler.metaprog`, NOT
    // `…metaprog.itemlist`: the file sits in its own directory but declares the
    // same package as ast.logos. Census: that package and nothing else, never
    // empty.
    static bool is_item_list(TypeRef t) {
        return is_named_struct(t, "ItemList") &&
               TypeRef(t).pkg_name() == "logos.std.compiler.metaprog";
    }

    // Sema goes through 3 phases:
    //   Init     — primitives populated, no user ASTs touched
    //   Collect  — collect_module phase 1+2; struct/enum/fn declarations
    //              registered. type_params_ may be incomplete during
    //              forward-decl prepass.
    //   Lower    — lower_module_items; full type-info available.
    // Validation that requires fully-populated type-params (e.g. detecting
    // type-args on a non-generic) must check phase_ == Lower.  Earlier
    // checks would wrongly fire on prepass forward-references where
    // type_params haven't been read yet.
    enum class SemaPhase { Init, Collect, Lower };
    SemaPhase phase_ = SemaPhase::Init;
    // E0407, checked once collection ends (an impl may precede its trait).
    struct PendingImplMembers {
        DefId trait;
        std::string trait_name;
        std::vector<std::pair<std::string, uint32_t>> methods;   // name, line
        std::vector<std::pair<std::string, uint32_t>> types;     // associated types, name, line
        std::string ctx, file;
    };
    std::vector<PendingImplMembers> pending_impl_members_;
    void check_impl_members_();
    void read_impl_more_bounds_(writ::TinyMapView impl_node, TypeParam& tp);
    // The type parameters a method call's turbofish WROTE (finish_generic_call reads, then clears).
    std::set<std::string> finish_call_written_names_;

    void error(std::string msg) {
        result_.diags.push_back({Diag::Level::Error, ctx_, std::move(msg), file_, node_line_, node_col_()});
    }
    void warn(std::string msg) {
        // Dedup happens at Diags::print time (B-li-01) — multi-phase sema
        // legitimately revisits the same source site.
        result_.diags.push_back({Diag::Level::Warning, ctx_, std::move(msg), file_, node_line_, node_col_()});
    }
    // ADR 0030 H0: the column of the node being lowered, from its SRC_SPAN,
    // when the span and node_line_ describe the SAME node (a synthesized node
    // carries a line and no span, and node_line_ can be restored without the
    // span) and the file's line table is known.
    uint32_t node_col_() const {
        if (!node_span_ || file_.empty()) return 0;
        SrcSpan sp = unpack_src_span(node_span_);
        uint32_t l = 0, c = 0;
        if (!SourceMap::global().line_col(file_, sp.start, l, c) || l != node_line_) return 0;
        return c;
    }

    // ── Centralized validation primitives (Meta-Sprint M0.1) ────────────
    // See ~/.claude/projects/-home-victor-devel-logos/memory/cluster_index.md
    // and antipat_list_no_dup_check.md / invariants.md (I-6, I-7).

    // Emit "duplicate <kind> '<name>' in <container>" for any name that appears
    // twice in the parallel-named-items list.  Empty names are skipped (anonymous
    // bindings such as `_` are deliberately allowed to repeat).
    template <class Items, class GetName>
    void check_unique_names(const Items& items, GetName get_name,
                            std::string_view kind_label,
                            std::string_view container) {
        logos::compiler::StrSet seen;
        for (auto& item : items) {
            std::string name(get_name(item));
            if (name.empty() || name == "_") continue;
            if (!seen.insert(name).second) {
                error(std::format("duplicate {} '{}' in {}",
                                  kind_label, name, container));
            }
        }
    }

    // Validate that a generic instantiation supplies exactly one type-arg per
    // type parameter.  Variadic packs (`T...`) match ≥0 args at the trailing
    // slot; otherwise arity must be exact.
    //
    // Defensive: when params is empty we *don't* error on extra args, because
    // SemaStructInfo lookups during the prepass / forward-decl phase may
    // legitimately see an empty type_params list before the real definition
    // populates it. The spec/canonical lookups elsewhere will catch the
    // genuine "type args on non-generic" case (B-ty-05). Phase 5 fact-base
    // will replace this defensive carve-out with a proper graph query.
    void check_type_arg_arity(std::string_view template_name,
                              const std::vector<TypeParam>& params,
                              const std::vector<TypeRef>& args,
                              std::string_view context,
                              const std::vector<writ::TinyMapView>* nodes = nullptr) {
        if (params.empty()) {
            // B-ty-05: non-generic target receiving type-args.  Only error
            // in Lower phase; in Collect phase forward-decl/prepass lookups
            // may legitimately see empty type_params before the real def
            // populates them.
            if (phase_ == SemaPhase::Lower && !args.empty()) {
                error(std::format(
                    "{} '{}': not generic — cannot accept {} type arg(s)",
                    context, template_name, args.size()));
            }
            return;
        }
        bool last_variadic = params.back().is_variadic;
        if (last_variadic) {
            // Variadic pack absorbs trailing args.  Need at least (params.size()-1) concrete args.
            if (args.size() + 1 < params.size()) {
                error(std::format("{} '{}': expected at least {} type arg(s), got {}",
                                  context, template_name, params.size() - 1, args.size()));
            }
            return;
        }
        if (params.size() != args.size()) {
            error(std::format("{} '{}': expected {} type arg(s), got {}",
                              context, template_name, params.size(), args.size()));
        }
        for (size_t i = 0; i < params.size() && i < args.size(); ++i)
            check_const_arg_(params[i], args[i], nodes && i < nodes->size() ? (*nodes)[i] : writ::TinyMapView{});
    }

    // Read the VALUE of an annotation as an integer.  Accepts two AST shapes:
    //   #[name = 123]           → VALUE: { CODE: LIT_INT, VALUE: "123" }
    //   #[name = Enum::Variant] → VALUE: { CODE: ENUM_LIT, NAME: "Enum", FIELD: "Variant" }
    // Caller must have verified ann.has_key(la::VALUE).
    uint64_t read_annotation_u64(writ::TinyMapView ann) {
        using namespace sema_detail;
        auto vmap = map_of(ann.get(la::VALUE.code));
        int32_t vc = code_of(vmap);
        if (vc == la::LIT_INT) {
            auto sv = str_of(vmap.get(la::VALUE.code));
            return (uint64_t)parse_int_literal(sv);
        }
        if (vc == la::ENUM_LIT) {
            auto ename = std::string(str_of(vmap.get(la::NAME.code)));
            auto vname = std::string(str_of(vmap.get(la::FIELD.code)));
            auto [epkg, esi] = find_enum_by_name(ename);
            auto it = esi ? enums_.find(esi->def) : enums_.end();
            if (it == enums_.end()) {
                error(std::format("enum '{}' not found in annotation value", ename));
                return 0;
            }
            for (auto& var : it->second.variants) {
                if (var.name == vname) return (uint64_t)(int64_t)var.value;
            }
            error(std::format("enum '{}' has no variant '{}'", ename, vname));
            return 0;
        }
        error("annotation value must be an integer literal or enum variant");
        return 0;
    }

    // ── Attribute spec registry (Meta-Sprint M0.3) ──────────────────────
    // Closes B-at-01 (unknown attr), B-at-02 (#[type_code] on generic),
    // B-at-04 (#[tag_dispatch] on non-trait), B-at-05 (#[zoned] on enum),
    // B-at-07 (#[type_code] in reserved system range).
    //
    // Phase 5 successor: a single fact-base query "annotation X applied to
    // target of kind Y where (X.targets ∌ Y)" replaces this in-tree pass.
    enum class AttrTarget { Struct, Datatype, Enum, Trait, Fn, Const };

    // ── Lang items (ADR 0030 L0) ─────────────────────────────────────────
    // The stdlib items the compiler names itself, bound by `#[lang = "…"]` on
    // the item (Rust's lang items): a name the compiler asks for resolves to
    // that item's identity, never to a spelling a user's homonym could take.
    // The vocabulary is fixed here; an unknown name is E0522, two items for
    // one name E0152.
    struct LangItem {
        std::string package;
        std::string name;
        AttrTarget  target = AttrTarget::Struct;
    };
    logos::compiler::StrMap<LangItem> lang_items_;
    static bool known_lang_item(std::string_view lang) noexcept;
    void register_lang_item_(writ::TinyMapView ann, AttrTarget target, std::string_view name);
    const LangItem* lang_item(std::string_view lang) const {
        auto it = lang_items_.find(lang);
        return it == lang_items_.end() ? nullptr : &it->second;
    }

    static const char* attr_target_name(AttrTarget t) {
        switch (t) {
            case AttrTarget::Struct:   return "struct";
            case AttrTarget::Datatype: return "datatype";
            case AttrTarget::Enum:     return "enum";
            case AttrTarget::Trait:    return "trait";
            case AttrTarget::Fn:       return "fn";
            case AttrTarget::Const:    return "const";
        }
        return "?";
    }

    // Built-in compiler-recognised attributes.  Each entry: name → bitset of
    // valid AttrTargets (1<<int(AttrTarget)).  Anything not here is treated
    // as a user `#[annotation]` lookup (and warned if unresolved).
    // ── Struct/enum attribute FLAGS — the single point of truth ─────────────
    // Every phase that needs these flags (collect, datatype lowering, the
    // SPECIALIZATION path that bypasses structs_) parses through HERE. Adding
    // a flag attribute = one field + one branch below; never a bare string
    // compare at a call site (three drifting parsers caused the zoned2-spec
    // segfault class).
    struct StructAttrFlags {
        bool datatype        = false;  // #[datatype] — promote to the datatype pipeline
        bool annotation      = false;  // #[annotation] — annotation datatype (promotes)
        bool zoned           = false;  // #[zoned] — self-relative ptr fields / niche Ref arm
        bool zone_mut        = false;  // #[zone_mut] — fat zone-carrying &mut
        bool rel_ptr         = false;  // #[rel_ptr]
        bool self_describing = false;  // #[self_describing] — thin-*Self DST
        bool pinned          = false;  // #[pinned] — non-movable
        bool borrow_carrying = false;  // #[borrow_carrying] — value may hold an arena Ref
        bool no_auto_drop    = false;  // #[no_auto_drop]
        bool non_null        = false;  // #[non_null] — single 8B ptr field never null (Box/Rc/Arc); enables Option<T> NullPtr niche
        bool non_exhaustive  = false;  // #[non_exhaustive] (Rust): outside its module no literal, no exhaustive match/pattern
        bool promotes_to_datatype() const { return datatype || annotation; }
    };
    template <typename Annots>
    StructAttrFlags parse_struct_attr_flags(const Annots& anns) {
        StructAttrFlags f;
        for (auto& ann : anns) {
            auto n = str_of(ann.get(sema_detail::la::NAME.code));
            if      (n == "datatype")        f.datatype        = true;
            else if (n == "annotation")      f.annotation      = true;
            else if (n == "zoned")           f.zoned           = true;
            else if (n == "zone_mut")        f.zone_mut        = true;
            else if (n == "rel_ptr")         f.rel_ptr         = true;
            else if (n == "self_describing") f.self_describing = true;
            else if (n == "pinned")          f.pinned          = true;
            else if (n == "borrow_carrying") f.borrow_carrying = true;
            else if (n == "no_auto_drop")    f.no_auto_drop    = true;
            else if (n == "non_null")        f.non_null        = true;
            else if (n == "non_exhaustive")  f.non_exhaustive  = true;
        }
        return f;
    }

    // An attribute nothing knows: rustc refuses it ("cannot find attribute").
    // A Rust attribute whose EFFECT Logos does not implement is refused too —
    // ignoring `#[link]` would compile a program that
    // means something else.
    void unknown_attribute_(const std::string& aname) {
        static constexpr std::pair<std::string_view, std::string_view> kUnsupported[] = {
            {"link",             "names a native library the linker must add"},
            {"link_name",        "renames the linked symbol"},
            {"link_section",     "places the item in a named object-file section"},
            {"export_name",      "renames the exported symbol"},
        };
        for (auto& [n, what] : kUnsupported)
            if (n == aname) {
                error(std::format("`#[{}]` is not supported: in Rust it {}, and Logos would compile the "
                                  "program without that effect", aname, what));
                return;
            }
        error(std::format("cannot find attribute `{}` in this scope: not a builtin, not a registered "
                          "metaprog-handler trigger, and not an `#[annotation]` datatype (a typo, or a "
                          "missing `use` of the package that registers it?)", aname));
    }
    // Rust's registered tools: `#[rustfmt::skip]`, `#[allow(clippy::x)]`.
    static bool rust_tool_(std::string_view t) {
        static constexpr std::string_view tools[] = {"clippy", "rustdoc", "rustc", "rustfmt", "diagnostic",
                                                     "miri", "rust_analyzer"};
        return std::find(std::begin(tools), std::end(tools), t) != std::end(tools);
    }
    // A tool-path attribute of a registered tool: inert, as rustc keeps it.
    bool tool_attr_(writ::TinyMapView ann) {
        return ann.has_key(sema_detail::la::attr::TOOL_PATH) && rust_tool_(str_of(ann.get(sema_detail::la::NAME.code)));
    }
    static unsigned attr_builtin_targets(std::string_view name) {
        auto bit = [](AttrTarget t) { return 1u << unsigned(t); };
        if (name == "type_code")
            return bit(AttrTarget::Struct) | bit(AttrTarget::Datatype) |
                   bit(AttrTarget::Enum)   | bit(AttrTarget::Trait);
        if (name == "zoned")           return bit(AttrTarget::Struct) | bit(AttrTarget::Enum);
        if (name == "datatype")        return bit(AttrTarget::Struct);
        // A custom-DST (`[T]` tail) marked self-describing: its tail length /
        // metadata is recoverable from its own bytes (a prefix field / header),
        // so a RAW pointer to it (`*mut/*const T`) is THIN (8B) and the fat
        // metadata is recovered in-band at deref — vs a non-self-describing DST
        // (bare `[T]` tail, e.g. Wrap<[u8]>) whose raw pointer must stay a fat
        // DstRef carrying the length. See docs/internals/ref-repr-design.md §6.
        if (name == "self_describing") return bit(AttrTarget::Struct);
        if (name == "rel_ptr")         return bit(AttrTarget::Struct);
        if (name == "pinned")          return bit(AttrTarget::Struct);
        if (name == "zone_mut")        return bit(AttrTarget::Struct);
        if (name == "borrow_carrying") return bit(AttrTarget::Struct) | bit(AttrTarget::Enum);
        if (name == "non_exhaustive")  return bit(AttrTarget::Struct) | bit(AttrTarget::Enum);
        if (name == "no_auto_drop")    return bit(AttrTarget::Struct);
        if (name == "non_null")        return bit(AttrTarget::Struct);
        // `#[deem_source(param = "fn")]` on a deem item: read by sema
        // (deem_source_override_), never a handler trigger.
        if (name == "deem_source")     return bit(AttrTarget::Fn) | bit(AttrTarget::Struct);
        if (name == "annotation")      return bit(AttrTarget::Struct) | bit(AttrTarget::Datatype);
        if (name == "tag_dispatch")    return bit(AttrTarget::Trait);
        if (name == "metaprog_handler")return bit(AttrTarget::Fn);
        if (name == "no_mangle")       return bit(AttrTarget::Fn);
        if (name == "linkage")         return bit(AttrTarget::Fn);
        if (name == "target_feature")  return bit(AttrTarget::Fn);
        if (name == "fn_macro")        return bit(AttrTarget::Fn);
        if (name == "define_opaque")   return bit(AttrTarget::Fn);   // ADR 0058 D2
        // ADR 0030 L0: `#[lang = "name"]` binds a stdlib item to a name the
        // compiler knows it by (lang_items_).
        if (name == "lang")
            return bit(AttrTarget::Struct) | bit(AttrTarget::Enum) |
                   bit(AttrTarget::Trait)  | bit(AttrTarget::Fn);
        if (name == "token_macro")     return bit(AttrTarget::Fn);
        // Test harness attrs (Phase #[test]). `#[test]` marks a free fn as a
        // test case; `#[should_panic]` and `#[ignore]` are modifiers (only
        // valid in combination with `#[test]`, enforced downstream).
        if (name == "test")            return bit(AttrTarget::Fn);
        if (name == "should_panic")    return bit(AttrTarget::Fn);
        if (name == "ignore")          return bit(AttrTarget::Fn);
        // Phase 2: conditional compilation. cfg applies to all item kinds
        // (drops the item when predicate is false). cfg_attr applies a
        // wrapped attribute when predicate is true.
        if (name == "cfg" || name == "cfg_attr")
            return bit(AttrTarget::Struct) | bit(AttrTarget::Datatype) |
                   bit(AttrTarget::Enum)   | bit(AttrTarget::Trait) |
                   bit(AttrTarget::Fn)     | bit(AttrTarget::Const);
        // logos-core 1.5: `#[repr(...)]` minimal. Recognised on structs
        // (`transparent`) and enums (integer discriminant width). Other
        // modes parse-then-reject so silent drift is impossible.
        if (name == "repr")
            return bit(AttrTarget::Struct) | bit(AttrTarget::Enum);
        // Rust's built-in hint and lint attributes: accepted, as rustc does.
        // Code-generation hints (`inline`, `cold`, `track_caller`) have no
        // observable effect; lint levels and `deprecated` / `must_use` carry no
        // diagnostics of their own here yet.
        const unsigned any_item = bit(AttrTarget::Struct) | bit(AttrTarget::Datatype) |
                                  bit(AttrTarget::Enum) | bit(AttrTarget::Trait) |
                                  bit(AttrTarget::Fn) | bit(AttrTarget::Const);
        if (name == "inline" || name == "cold" || name == "track_caller" || name == "no_builtins")
            return bit(AttrTarget::Fn);
        if (name == "allow" || name == "warn" || name == "deny" || name == "forbid" || name == "expect" ||
            name == "deprecated" || name == "doc")
            return any_item;
        if (name == "must_use")
            return bit(AttrTarget::Fn) | bit(AttrTarget::Struct) | bit(AttrTarget::Enum) | bit(AttrTarget::Trait);
        if (name == "used" || name == "global_allocator") return bit(AttrTarget::Const);
        if (name == "rustc_no_implicit_autorefs" || name == "rustc_intrinsic") return bit(AttrTarget::Fn);
        return 0u;  // not a builtin
    }

    // Validate `pending_annots` for an item of kind `target` named `target_name`.
    // `has_type_params` controls B-at-02 (no `#[type_code]` on generic templates).
    // ── Recursive by-value cycle detection (Meta-Sprint Sprint 1.2) ──────
    // Closes B-it-01 (recursive struct → SEGFAULT in mlir_gen register_struct)
    // and B-it-02 (recursive enum, latent — silent compile).
    //
    // Walks structs_/enums_ following only by-value field/payload edges
    // (Struct, ZonedStruct, Enum). Pointer/Ref/MutRef break the cycle
    // since they lower to a fixed-size pointer.
    //
    // Phase 5 successor: Datalog
    //   cycle(t) :- by_value_field(t, t).
    //   cycle(t) :- by_value_field(t, u), cycle(u, t).
    // Walks a TypeRef collecting all TypeVar names and lifetime args.
    // Used by unused-type-param / unused-lifetime lints (B-gn-07/09).
    void collect_type_var_uses(TypeRef t,
                                logos::compiler::StrSet& tv_names,
                                logos::compiler::StrSet& lt_names) {
        if (!t) return;
        TypeRef tr = t;
        auto k = tr.kind();
        if (k == LogosType::Kind::TypeVar) {
            tv_names.insert(std::string(tr.type_var_name()));
        }
        if (k == LogosType::Kind::ConstVar) {
            tv_names.insert(std::string(tr.type_var_name()));
        }
        // A fat reference (`&'a [T]`, `&'a str`, `&'a dyn Tr`) carries its region too.
        if ((k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) && !tr.lifetime().empty()) {
            lt_names.insert(std::string(tr.lifetime()));
        }
        for (auto& lt : tr.lifetime_args()) {
            if (!lt.empty()) lt_names.insert(lt);
        }
        // An array's LENGTH is a use of whatever names it. `fn f<const N: i64>(
        // a: [T; N])` uses N — the walk did not look here, so N counted as
        // unused and the lint fired on correct code (and, worse, would have
        // stayed silent about a genuinely unused one for the wrong reason).
        if (k == LogosType::Kind::Array) {
            auto asv = tr.arr_size_var();
            if (!asv.empty()) {
                std::string nm(asv);
                if (nm.rfind(ARR_LEN_PACK_PFX, 0) == 0)
                    nm = nm.substr(ARR_LEN_PACK_PFX.size());
                if (!nm.empty()) tv_names.insert(nm);
            }
        }
        for (auto a : tr.type_args())   collect_type_var_uses(a, tv_names, lt_names);
        for (auto e : tr.tuple_elems()) collect_type_var_uses(e, tv_names, lt_names);
        if (tr.elem())     collect_type_var_uses(tr.elem(), tv_names, lt_names);
        if (tr.pointee())  collect_type_var_uses(tr.pointee(), tv_names, lt_names);
        for (auto p : tr.closure_params()) collect_type_var_uses(p, tv_names, lt_names);
        if (tr.closure_ret()) collect_type_var_uses(tr.closure_ret(), tv_names, lt_names);
    }

    // Post-collect: warn about declared type-params / lifetimes that don't
    // appear in the fn signature (closes B-gn-07 / B-gn-09).  Conservative:
    // only fires for fns currently; struct/enum unused-param checks need
    // more thought (phantom-data convention may legitimately exist).
    void check_unused_generics_in_funcs() {
        for (auto& [_k, fi] : generic_funcs_.materialized()) {
            if (fi.from_archive) continue;
            // Skip synthetic blanket-impl methods — the typeparam is
            // implicit from the impl bound and intentionally absent from
            // the signature when the method only forwards to a trait fn.
            if (fi.base_name.rfind("$blanket$", 0) == 0) continue;
            logos::compiler::StrSet tv_uses;
            logos::compiler::StrSet lt_uses;
            for (auto pt : fi.param_types) collect_type_var_uses(pt, tv_uses, lt_uses);
            collect_type_var_uses(fi.ret_type, tv_uses, lt_uses);
            // Trait bounds count as a use — `fn f<T: Foo>(x: i32)` may
            // legitimately have T not in signature when f only calls
            // T-static methods.  Also walk bound type-args: in
            // `<I: Iterator<T>, T>`, T appears inside I's bound only.
            for (auto& tp : fi.type_params) {
                if (!tp.bounds.empty()) tv_uses.insert(tp.name);
                for (auto& b : tp.bounds) {
                    for (auto ba : b.type_args)
                        collect_type_var_uses(ba, tv_uses, lt_uses);
                    for (auto& [_n, ty] : b.assoc_eqs)
                        collect_type_var_uses(ty, tv_uses, lt_uses);
                }
            }
            ctx_ = std::format("fn {}", fi.base_name);
            for (auto& tp : fi.type_params) {
                if (tp.is_variadic) continue;
                // const-generic params (e.g. `const CFG: WritStatic`) are
                // typically consumed in the body via expression-level uses
                // (`CFG.as_view()`, `f::<CFG>(...)`) which the
                // signature-walking check doesn't track. Skipping them
                // avoids systematic false positives in pmap/CFG-driven code.
                if (tp.is_const) continue;
                // The fix-it suggestion below recommends `_`; honour that as
                // an explicit "intentionally unused" marker. Also covers
                // names that begin with `_` (Rust convention).
                if (tp.name == "_" || (!tp.name.empty() && tp.name[0] == '_'))
                    continue;
                if (tv_uses.count(tp.name) == 0) {
                    warn(std::format(
                        "type parameter '{}' is unused in fn '{}'; "
                        "consider removing or replacing with `_`",
                        tp.name, fi.base_name));
                }
            }
            // B-gn-09: same lint for declared lifetime parameters.
            for (auto& lt : fi.lifetime_params) {
                if (lt_uses.count(lt) == 0) {
                    warn(std::format(
                        "lifetime parameter '{}' is unused in fn '{}'; "
                        "consider removing it",
                        lt, fi.base_name));
                }
            }
        }
    }

    // Post-collect validation of trait bounds (Sprint catalog-sweep).
    // Closes B-gn-03 (unknown trait in bound) and B-gn-04 (bound arity).
    // Walks every recorded TypeParam.bounds across funcs/structs/enums/
    // traits and emits errors at the *definition* site.
    void check_trait_bounds_well_formed() {
        auto check_bounds = [&](const std::vector<TypeParam>& tps,
                                std::string_view ctx) {
            for (auto& tp : tps) {
                for (auto& b : tp.bounds) {
                    // Sprint 5.7: Fn / FnMut / FnOnce are recognised as
                    // compiler-builtin traits — no user-space
                    // `trait Fn { ... }` declaration required. The
                    // parenthesized form carries fn_params / fn_ret
                    // (see read_trait_bound_args).
                    if (b.is_fn_family) continue;
                    // M7-mt-03: `Sized` is a compiler-builtin marker
                    // (auto-implemented for every size-known type). Logos
                    // has no unsized types yet, so `T: Sized` is a no-op
                    // bound — accept and skip the trait-lookup. `?Sized`
                    // (opt-out) isn't grammatically expressible yet.
                    if (b.trait_name == "Sized") continue;
                    // #100: QUALIFIED KEY FIRST, BARE SLOT LAST.
                    // ⚠ `find_trait_by_name` IS scope-aware — and this sweep
                    // has NO SCOPE. It runs from `SemaChecker::collect` AFTER
                    // the module loop sets `cur_package_ = {}` (sema_collect.cpp,
                    // two statements above the call), so `cur_package_` is empty
                    // and `cur_imports_` is whatever the LAST module left behind.
                    // Every probe therefore fell straight through to the bare
                    // slot, i.e. to whichever homonym registered first — the
                    // stdlib one. MEASURED: 27 of the 127 stdlib trait names
                    // (Borrow, Iterator, From, Index, Try, …) refused a 6-line
                    // user trait of the same name with the STDLIB trait's arity
                    // ("expected 1 type arg(s), got 0"), while the `dyn` spelling
                    // of the identical trait compiled and ran — the asymmetry
                    // that let a dyn-only probe certify this cell as closed.
                    // The bound already CARRIES the answer: `canonical_trait` is
                    // the traits_ key the name resolved to IN THE SCOPE WHERE THE
                    // BOUND WAS WRITTEN, captured by `read_trait_bound_args`
                    // (B-mv-03), which is the only thing that still knows the
                    // scope by the time this sweep runs.
                    // The bare fallback is NOT deleted: a bound built outside
                    // `read_trait_bound_args` has an empty `canonical_trait`, and
                    // for it the behaviour is byte-identical to before.
                    SemaTraitInfo* ti = trait_info(b.trait_def);
                    if (!ti) ti = find_trait_by_name(b.trait_name).second;
                    if (ti && b.unresolved_in_scope) {
                        ctx_ = std::string(ctx);
                        error(std::format("trait bound '{}: {}': cannot find trait `{}` in this scope (E0405)",
                                          tp.name, b.trait_name, b.trait_name));
                        continue;
                    }
                    if (!ti) {
                        ctx_ = std::string(ctx);
                        error(std::format(
                            "trait bound '{}: {}': unknown trait",
                            tp.name, b.trait_name));
                        continue;
                    }
                    // Arity check (variadic last param absorbs trailing).
                    auto& tps2 = ti->type_params;
                    if (tps2.empty()) continue;  // no type params → no arity
                    bool last_var = tps2.back().is_variadic;
                    size_t got = b.type_args.size();
                    // Trailing parameters with a DEFAULT (`trait Add<Rhs = Self>`)
                    // may be omitted: `T: Add` is `T: Add<T>`.
                    size_t required = tps2.size();
                    while (required > 0 && tps2[required - 1].default_type) --required;
                    bool ok;
                    if (last_var) ok = got + 1 >= tps2.size();
                    else          ok = got >= required && got <= tps2.size();
                    if (!ok) {
                        ctx_ = std::string(ctx);
                        error(std::format(
                            "trait bound '{}: {}': expected {} type arg(s), got {}",
                            tp.name, b.trait_name,
                            last_var ? tps2.size() - 1 : tps2.size(), got));
                    }
                }
            }
        };
        // An archive's functions were checked by its producer, against the same traits.
        for (auto& [_k, fi] : generic_funcs_.materialized())
            if (!fi.from_archive) check_bounds(fi.type_params, std::format("fn {}", fi.base_name));
        for (auto& [_d, si] : structs_)      check_bounds(si.type_params,
            std::format("struct {}", defs_.path(_d)));
        for (auto& [_d, ei] : enums_)        check_bounds(ei.type_params,
            std::format("enum {}", defs_.path(_d)));
        for (auto& [_d, dt] : datatypes_)    check_bounds(dt.type_params,
            std::format("datatype {}", defs_.path(_d)));
    }

    // E0204: every `impl Copy for T` names a type whose fields (variant
    // payloads) are all Copy — checked after collection, when field types are
    // known. A field that mentions a type parameter is the impl's bound's
    // business (`impl<P: Copy> Copy for Pin<P>`), not this check's.
    struct CopyImplSite { DefId def; std::string name, file; uint32_t line = 0; };
    std::vector<CopyImplSite> copy_impl_sites_;
    void check_copy_impls_();

    void check_recursive_value_types() {
        enum Color { White, Gray, Black };
        // #438: colour by IDENTITY. The keys used to be registry strings and the
        // diagnostics cut the package half back off with rfind("::").
        std::map<DefId, Color> sc, ec;
        for (auto& [d, _] : structs_) sc[d] = White;
        for (auto& [d, _] : enums_)   ec[d] = White;

        auto struct_def = [&](TypeRef t) -> DefId {
            DefId d = type_id(TypeRef(t).pkg_name(), TypeRef(t).struct_name());
            return structs_.count(d) ? d : DefId{};
        };
        auto enum_def = [&](TypeRef t) -> DefId {
            DefId d = type_id(TypeRef(t).pkg_name(), TypeRef(t).enum_name());
            return enums_.count(d) ? d : DefId{};
        };

        std::function<bool(DefId)> visit_struct;
        std::function<bool(DefId)> visit_enum;
        std::function<bool(TypeRef)> walk;
        int inst_depth = 0;
        walk = [&](TypeRef t) -> bool {
            if (!t) return false;
            auto k = TypeRef(t).kind();
            // A generic INSTANCE holds its arguments where its definition holds
            // its parameters: `Option<Bad>` holds a Bad by value. Its fields are
            // walked substituted (rustc E0072); the definition's own colour is
            // its unsubstituted check. It walked the TypeVar and missed it,
            // and the backend recursed until the stack overflowed.
            if ((k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct ||
                 k == LogosType::Kind::Enum) && !TypeRef(t).type_args().empty()) {
                const bool is_enum = k == LogosType::Kind::Enum;
                DefId d = is_enum ? enum_def(t) : struct_def(t);
                if (!d || inst_depth > 32) return false;
                const auto& tps = is_enum ? enums_[d].type_params : structs_[d].type_params;
                const auto args = TypeRef(t).type_args();
                StrMap<TypeRef> m;
                for (size_t i = 0; i < tps.size() && i < args.size(); ++i) m[tps[i].name] = args[i];
                std::vector<TypeRef> held;
                if (is_enum) { for (auto& v : enums_[d].variants) for (auto pt : v.payload_types) held.push_back(pt); }
                else         { for (auto& f : structs_[d].fields) held.push_back(f.type); }
                ++inst_depth;
                bool hit = false;
                for (auto ft : held)
                    if (walk(subst_type_sema(ft, m))) { hit = true; break; }
                --inst_depth;
                return hit;
            }
            if (k == LogosType::Kind::Struct ||
                k == LogosType::Kind::ZonedStruct) {
                DefId d = struct_def(t);
                return d && visit_struct(d);
            }
            if (k == LogosType::Kind::Enum) {
                DefId d = enum_def(t);
                return d && visit_enum(d);
            }
            if (k == LogosType::Kind::Tuple) {
                for (auto e : TypeRef(t).tuple_elems())
                    if (walk(e)) return true;
            }
            return false;
        };
        visit_struct = [&](DefId d) -> bool {
            auto& col = sc[d];
            if (col == Black) return false;
            if (col == Gray) {
                const std::string& nm = defs_[d].name;
                error(std::format("infinite-size type '{}' (cannot contain "
                                  "itself by value); use a pointer or '&{}'",
                                  nm, nm));
                col = Black;
                return true;
            }
            col = Gray;
            auto& sd = structs_[d];
            for (auto& f : sd.fields) {
                if (walk(f.type)) { col = Black; return true; }
            }
            col = Black;
            return false;
        };
        visit_enum = [&](DefId d) -> bool {
            auto& col = ec[d];
            if (col == Black) return false;
            if (col == Gray) {
                const std::string& nm = defs_[d].name;
                error(std::format("infinite-size enum '{}' (variant payload "
                                  "contains itself by value); box the payload "
                                  "with '*const {}'", nm, nm));
                col = Black;
                return true;
            }
            col = Gray;
            auto& ed = enums_[d];
            for (auto& v : ed.variants) {
                for (auto& pt : v.payload_types)
                    if (walk(pt)) { col = Black; return true; }
            }
            col = Black;
            return false;
        };
        for (auto& [d, _] : structs_) if (sc[d] == White) visit_struct(d);
        for (auto& [d, _] : enums_)   if (ec[d] == White) visit_enum(d);
    }

    void check_annotations(AttrTarget target, std::string_view target_name,
                           bool has_type_params,
                           const std::vector<writ::TinyMapView>& annots) {
        using namespace sema_detail;
        unsigned target_bit = 1u << unsigned(target);
        for (auto& ann : annots) {
            auto aname = std::string(str_of(ann.get(la::NAME.code)));
            if (aname.empty()) continue;
            // B-at-06: Rust-style `#[derive(Trait, ...)]` is not Logos
            // surface; Logos uses `#[derive_<trait>]` triggers registered by
            // `#[metaprog_handler("derive_<trait>")]`. Detect the Rust shape
            // and surface a specific diagnostic.
            if (aname == "derive" && ann.has_key(la::ARGS)) {
                error(std::format(
                    "'#[derive(...)]' on {} '{}' is not Logos syntax. Logos "
                    "uses one trigger annotation per derive: write "
                    "`#[derive_<trait>]` for each trait you want, and ensure a "
                    "`#[metaprog_handler(\"derive_<trait>\")]` fn is in scope",
                    attr_target_name(target), target_name));
                continue;
            }
            if (aname == "global_allocator") {   // rustc's text, on any item but a static
                ctx_ = std::format("{} {}", attr_target_name(target), target_name);
                node_line_ = get_line(ann);
                node_span_ = get_span(ann);
                error("allocators must be statics");
                continue;
            }
            unsigned tgts = attr_builtin_targets(aname);
            if (tgts == 0) {
                // Not a builtin.  Could be:
                //   - a user `#[annotation]` datatype (resolved in apply_annots_to_*)
                //   - a metaprog-handler trigger registered cross-module
                //   - genuinely unknown (typo)
                // Cross-module ordering means we cannot reliably warn here; the
                // unknown-typo diagnostic (B-at-01) is deferred to a Phase 5
                // whole-program fact-base query.
                continue;
            }
            if ((tgts & target_bit) == 0) {
                error(std::format("attribute '#[{}]' is not valid on {} '{}'{}",
                                  aname, attr_target_name(target), target_name,
                                  aname == "inline" ? " (E0518)" : ""));
                continue;
            }
            // Per-attribute extra checks:
            if (aname == "lang") continue;   // registered by the lang pre-pass (sema_collect.cpp)
            if (aname == "type_code") {
                if (has_type_params) {
                    error(std::format("attribute '#[type_code]' cannot be applied to "
                                      "generic {} '{}' (apply on each instantiation)",
                                      attr_target_name(target), target_name));
                }
                // B-at-07: codes 1..128 are reserved for the stdlib's
                // runtime tag system (TypeTagSystem).  User code (i.e. not
                // in `std.*` package) should not use them.
                if (ann.has_key(la::VALUE)) {
                    uint64_t tc = read_annotation_u64(ann);
                    bool is_stdlib = cur_package_.starts_with("std.") ||
                                     cur_package_ == "std";
                    if (!is_stdlib && tc >= 1 && tc <= 128) {
                        warn(std::format(
                            "'#[type_code={}]' on '{}' is in the reserved "
                            "range [1..128] used by stdlib primitives; "
                            "user types should use codes ≥129", tc, target_name));
                    }
                }
            }
        }
    }

    // True iff the pattern is an unconditional catch-all (`_` or bare
    // identifier binding without a guard).  Used by reachability lint
    // (Sprint 5.2 — closes B-pt-07: arm-after-catchall).
    bool is_catchall_pat(writ::TinyMapView arm) {
        using namespace sema_detail;
        if (arm.has_key(ast::GUARD)) return false;
        if (!arm.has_key(ast::LHS)) return false;
        auto p = map_of(arm.get(ast::LHS.code));
        // Unwrap a single-alt PAT_OR
        if (code_of(p) == ast::PAT_OR && p.has_key(ast::ITEMS)) {
            auto arr = arr_of(p.get(ast::ITEMS.code));
            if (arr.size() == 1) p = map_of(arr.get(0));
            else return false;  // multiple alts: not unconditional unless all wild
        }
        if (code_of(p) != ast::PAT_WILD) return false;
        if (!p.has_key(ast::NAME)) return true;       // anonymous `_`
        return str_of(p.get(ast::NAME.code)) == "_";  // explicit `_`
    }

    // True iff ANY arm of this match binds by `ref mut`. That puts the
    // SCRUTINEE PLACE in a mutable use position: `match *b { E::V(ref mut y) =>
    // … }` over a `Box` must cross `deref_mut`, not `deref`, or the binding is
    // a mutable borrow of a place reached through a `&`. The arms are already
    // in hand where the scrutinee is lowered, so this is a QUESTION NOBODY
    // ASKED, not a phase-ordering problem.
    // It reuses `collect_ast_pat_bindings` — the tree's one pattern walker —
    // rather than growing a second one that would have to be kept in agreement
    // with it; the walker sets `pat_scan_saw_ref_mut_` as it goes.
    bool arms_bind_ref_mut(writ::TinyMapView node) {
        using namespace sema_detail;
        if (!node.has_key(ast::ITEMS)) return false;
        auto arms = arr_of(node.get(ast::ITEMS.code));
        std::vector<std::string> names;
        for (uint64_t i = 0; i < arms.size(); ++i) {
            auto arm = map_of(arms.get(i));
            if (code_of(arm) != ast::MATCH_ARM || !arm.has_key(ast::LHS)) continue;
            names.clear();
            pat_scan_saw_ref_mut_ = false;
            collect_ast_pat_bindings(map_of(arm.get(ast::LHS.code)), names);
            if (pat_scan_saw_ref_mut_) return true;
        }
        return false;
    }

    // Set by `collect_ast_pat_bindings` when the pattern it walked carries a
    // `ref mut` binding. Valid only immediately after a call: reset it, call,
    // read it. (A member instead of an out-parameter so the walker's twelve
    // recursive call sites stay unchanged — the property is recorded at the
    // single entry check every sub-pattern passes through.)
    bool pat_scan_saw_ref_mut_ = false;

    // True iff the item AST node carries a non-empty TYPE_PARAMS list.
    bool item_has_type_params(writ::TinyMapView node) {
        using namespace sema_detail;
        if (!node.has_key(la::TYPE_PARAMS)) return false;
        auto av = node.get(la::TYPE_PARAMS.code);
        if (av.is_null()) return false;
        auto tplist = map_of(av);
        if (!tplist.has_key(la::ITEMS)) return false;
        return arr_of(tplist.get(la::ITEMS.code)).size() > 0;
    }

    // ── Scope management ─────────────────────────────────────────

    struct VarInfo { TypeRef type; bool is_mut = false;
                     uint32_t slot = 0xFFFFFFFFu;  // no slot unless a frame record assigns one (0 is binding 0)
                     std::string closure_id;  // set when the binding's RHS is a closure literal
                     int closure_family = -1; // …and that literal's Fn family (0 Fn, 1 FnMut, 2 FnOnce)
                     bool regions_inferred = false;  // a `let` whose type names no region: inference variables (#465)
                     bool deferred_init = false;  // `let x: T;` — its writes are judged by the borrow checker (E0384)
                     bool upvar = false; };  // a closure frame's copy of an enclosing binding its body names (adopt_upvar_)
    // Is `name` (the binding it denotes NOW) a declared-uninitialised `let x: T;`?
    // Per binding: a shadow's initialisation must not answer for the outer one.
    int64_t decode_char_lit_(std::string_view sv);
    bool raw_byte_string_bytes_(std::string_view sv, std::vector<uint8_t>& out);
    bool ast_has_break_or_continue(writ::TinyMapView root);
    bool ast_has_exit(writ::TinyMapView root);
    // Any call (fn / method / static / generic) in the subtree, closures excluded.
    // `index_too`: an index runs code as well (its bounds check; a const's initializer, A2).
    bool ast_has_call(writ::TinyMapView root, bool index_too = false);
    // A compound assignment's place that must be evaluated ONCE (Rust): one that calls, or holds any
    // expression beyond a pure place / operator chain (`a[{ i += 1; i }]`, `v[(i += 1, i).1]`,
    // `*{ ..; &mut x }`) — the read-twice desugar would run its effects twice.
    bool place_evaluates_once_(writ::TinyMapView place);
    // Rust evaluates a primitive compound assignment's RHS BEFORE its place
    // (`a[f()] += g()` runs g first); the place of a non-primitive one first.
    // Hoists `rhs` into a statement temporary ahead of the place when the order
    // is observable (the RHS or the place calls).
    lir::LExprPtr compound_rhs_first(lir::LExprPtr rhs, TypeRef pt,
                                     writ::TinyMapView rhs_node, bool place_calls);
    // AN EVALUATED OPERAND IS OWNED BEFORE A LATER SIBLING CAN EXIT. Operands of
    // a binary operator, a call, a struct / tuple / array literal evaluate left
    // to right; a sibling that `return`s / `break`s / `continue`s / `?`s after
    // an earlier one produced a droppable temporary must drop that temporary on
    // its way out (Rust). The earlier operands of such a list (by AST node) are
    // owned by a statement temp the moment they are lowered, so the exit's
    // scope drops include it; the temp is released (marked moved) once the
    // whole list is lowered, and the consumer takes the value over.
    std::unordered_set<const void*> own_on_sibling_exit_;
    std::vector<std::string> sibling_owned_temps_;
    bool is_deferred_init(std::string_view name) const {
        const VarInfo* vi = lookup_var_info(name);
        return vi && vi->deferred_init;
    }
    // A closure LITERAL's captures, by closure_id (per literal). By-ref capture of a SHARED reference is the reborrow `&'a T`
    // itself; any other by-ref capture is `&T` with no region (a borrow of the
    // local). Second of the pair = the captured binding's own closure_id.
    std::unordered_map<std::string, std::vector<std::pair<TypeRef, std::string>>> closure_caps_by_id_;
    const VarInfo* lookup_var_info(std::string_view name) const {
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
            auto f = it->vars.find(std::string(name));
            if (f != it->vars.end()) return &f->second;
        }
        return nullptr;
    }
    VarInfo* lookup_var_info_mut_(std::string_view name) {
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
            auto f = it->vars.find(std::string(name));
            if (f != it->vars.end()) return &f->second;
        }
        return nullptr;
    }
    struct Frame {
        logos::compiler::StrMap<VarInfo> vars;  // O(1) lookup
        std::vector<std::string> var_order;              // declaration order
        // G156-7: a closure body's own frame is a DROP boundary. The enclosing
        // function's frames stay on the stack (so the body can `lookup` captured
        // names for type resolution), but a `return` inside the closure must NOT
        // drop the enclosing function's locals — only the closure's own frames.
        // collect_all_drops stops after a boundary frame.
        bool closure_boundary = false;
        // G167-4: the lower_block scope that IS a loop's body. A `break`/
        // `continue` nested inside the body (e.g. in an `if`) exits via the loop
        // edge WITHOUT falling through the body block's normal end-of-scope
        // drops — so collect_drops_to_loop() must drop every frame from the
        // statement down to AND INCLUDING this one. Set by lower_block when
        // pending_loop_body_scope_ is armed by the loop lowering.
        bool loop_boundary = false;
        // #118 — the frame `lower_block` pushes for a `{ ... }` statement
        // list. Only such a frame HAS a statement list to splice a hidden
        // `let` into, so it is the only kind that can host a drop flag; every
        // other frame (params, a match arm, an if-expression branch) retargets
        // to its nearest block frame.
        bool block_frame = false;
        // #118 — CONDITIONAL-MOVE DROP FLAGS. A local moved on SOME reaching
        // path and not on others has an ownership state that is not a static
        // fact, so its scope-exit destructor needs a runtime carrier. Maps the
        // local's name to the name of the hidden `bool` that carries it (true
        // = still owned). Lives in the frame that DECLARES the local, so it
        // dies with that frame — a sibling block that reuses the name is not
        // confused by it, and the flag `let` is always in scope at the drop.
        logos::compiler::StrMap<std::string> cond_move_flags;
        // #121-A — PATHS UNDER A LOCAL OF THIS FRAME THAT A BRANCH MERGE
        // DETERMINED ARE MOVED ON *EVERY* REACHING PATH. Such a path gets no
        // flag (the static suppression is exact) and `moved_vars_` normally
        // carries it to the drop as a skip — but a merge inside a LOOP BODY
        // has its per-branch move set reverted before the enclosing frame's
        // drops are emitted, so the witness is gone and the container (or a
        // flagged ANCESTOR of the path) destroys the place a second time.
        // Recorded here instead, on the frame that owns the root, so it
        // survives exactly as long as the local it describes.
        std::set<std::string> cond_move_static_moves;
        // (outer frame, name, hidden key) of an outer binding this frame shadows; restored at pop_scope.
        std::vector<std::tuple<size_t, std::string, std::string>> shadow_outer_renames;
        // The enclosing binding's moved paths when its body first named it (adopt_upvar_): pop_scope
        // erases the moves under a frame's names, and these belong to the enclosing function.
        std::vector<std::string> upvar_premoved;
    };
    std::vector<Frame> scope_;
    // #118 — hidden `let mut __df_N: bool = true;` statements waiting to be
    // spliced into the block of the frame whose local they guard. The move
    // that needs a flag is discovered at a BRANCH MERGE, arbitrarily deep
    // inside the statement being lowered, while the flag must be declared in
    // the ENCLOSING block of the local it guards — `lower_block` flushes the
    // entries addressed to its own frame just before it appends the statement
    // that produced them, so the declaration always precedes every use.
    std::vector<std::pair<size_t, lir_view::StmtRef>> pending_frame_lets_;
    // Phase-1 string-interning: per-function dense variable SLOT counter. Each
    // call to define() (let / param / pattern / for / closure binding — the
    // single registrar) hands out the next slot; the final value is the
    // function's local_count. Reset per function in lower_fn. Shadowing gives a
    // NEW slot, so slots uniquely identify bindings and downstream (borrow,
    // mlir) can key var state on the integer instead of the name string.
    uint32_t next_slot_ = 0;
    // G167-4: armed by while/loop/for right before lowering the body block;
    // consumed by the next push_scope (lower_block) to tag its frame as the
    // loop body for break/continue drop-glue.
    bool pending_loop_body_scope_ = false;
    // One-shot: run right after lower_block pushes the loop BODY frame, so a
    // by-value for-each's loop variable is a local OF THAT FRAME — dropped at
    // the end of every iteration and on break / continue / return.
    std::function<void()> pending_loop_body_init_;

    std::set<std::string> moved_vars_;   // variables consumed by move
    // §7.1 follow-up: EVER-moved across branches (lifted per-fn). Per-branch
    // save/restore reverts moved_vars_ on diverging paths but mlir-gen
    // merges branches; param drops at fn epilogue must consult this set so a
    // conditional move (e.g. `if b { return f(x); }`) doesn't trigger a
    // drop on the merge that re-frees a moved-out heap.
    std::set<std::string> body_ever_moved_;
    // B8 drop-before-replace: vars declared WITHOUT an initializer (`let mut
    // x: T;`). Such a var is not definitely-initialized at a later assignment
    // (a conditional path may have left it uninit), so we must NOT drop the
    // old value on reassignment (that would free garbage). A var declared WITH
    // a value is omitted here → it IS definitely-init at every reassignment
    // (branches don't de-initialize) → safe to drop-before-replace.
    // B8: vars declared WITHOUT an initializer (`let mut x: T;`). mlir-gen gives
    // each a runtime drop flag that decides drop-before-replace + scope-exit drop
    // exactly; sema only uses this set to suppress the static drop_old hint.
    std::set<std::string> decl_uninit_vars_;
    // logos-core 2.7: definite-assignment tracker — vars CURRENTLY uninitialised
    // at this program point. Parallel to decl_uninit_vars_ but DROPS the var on
    // first assignment (so subsequent reads see "init"). Reading a var in this
    // set is a hard error ("use of possibly uninitialised binding"). At a
    // CFG-merge (if/else, match), the post-merge state is the UNION of the
    // branches — i.e. uninit if uninit on ANY incoming path. Diverging branches
    // (the ones whose tail is a return/break/continue/panic) contribute nothing.
    // Loops are conservative: vars assigned only inside the body do not become
    // init at the outer scope. Closures get their own (saved+restored) tracker.
    // Shared per-frame drop emission (group-aware) — the single inner loop
    // behind collect_drops / collect_all_drops / collect_drops_to_loop and
    // the fn-epilogue param walk (was 4 drifting copies).
    void emit_frame_drops(const Frame& frame, std::vector<lir_view::StmtRef>& drops,
                          const std::set<std::string>* extra_skip = nullptr) const;
    // #438: by identity. A primitive (`impl Copy for i32`) has no package and
    // gets the ROOT's id, which is what a package-less TypeRef asks with.
    std::set<DefId> copy_types_;         // types with impl Copy — never move-only
    // T1-13: extern-block statics (declaration only, foreign storage) —
    // every access requires `unsafe`.
    std::set<std::string> module_extern_statics_;
    // Conditional Copy (`impl<P: Copy> Copy for Pin<P>`, Rust-style): target
    // name → target type-arg positions bound to a Copy-bounded impl param.
    // An instance is Copy iff every recorded position's arg is itself Copy
    // (struct_type_is_copy evaluates via is_move_type recursion). The blanket
    // `impl<P> Copy for Pin<P>` made Pin<Box<T>> Copy → a "move" bitwise-
    // copied and BOTH bindings dropped (double free, adversarial t03).
    std::map<DefId, std::vector<size_t>> conditional_copy_;
    bool struct_type_is_copy(TypeRef x) const;
    // WF of a written type — `&'y X` ⇒ X: 'y at let / field / payload / turbofish (PROBES.md 2026-09-03a).
    void check_written_type_wf(TypeRef t, const std::string& ctx,
                               const std::vector<std::pair<std::string, std::string>>& graph,
                               bool decl_site);
    // RFC 2093 inferred predicates of a struct / enum: subject (tp index if is_tv, else lt index) : region (lt index, -1 = 'static).
    struct WfPred { int subject; int region; bool is_tv; };
    std::unordered_map<std::string, std::vector<WfPred>> wf_preds_;
    std::set<std::string> wf_preds_inflight_;
    const std::vector<WfPred>& datatype_wf_preds(TypeRef t);
    // A mention's predicates instantiated: on_tv(actual type arg, region) / on_lt(long, short).
    void expand_wf_preds(TypeRef x,
                         const std::function<void(TypeRef, const std::string&)>& on_tv,
                         const std::function<void(const std::string&, const std::string&)>& on_lt,
                         bool minted_ok = false);
    static bool wf_lt_usable(std::string_view r) {
        return !r.empty() && !lt_is_minted(r) && r != "'_" && r != "_";
    }
    // The impl header's self type + trait args and its declared pairs: the method BODY's graph, not a caller's.
    std::vector<TypeRef> current_impl_self_types_;
    std::vector<std::pair<std::string, std::string>> current_impl_lifetime_outlives_;
    std::vector<std::pair<std::string, std::string>> impl_scope_outlives_;

    int destruct_counter_ = 0;           // unique-name source for `let (...)` temps

    // Phase 7 slice 12: derive-style handler registry, collected from
    // `#[metaprog_handler("name")]` annotations on hook fns.
    std::vector<MetaprogHandlerStage> metaprog_handlers_;
    std::vector<MetaprogTargetStage>  metaprog_targets_;
    // Type names carrying a metaprog-handler annotation whose emission has not
    // happened yet this round. A deferred capability check must not read the
    // ABSENCE of a synthesized impl as the type lacking the capability.
    logos::compiler::StrSet           metaprog_annotated_types_;

    // Phase 7 slice 17: metaprog-compile mode. When metaprog_mode_ is true,
    // lower_fn skips body lowering for non-handler fns in the entry ast
    // (cur_ast_idx_ == metaprog_entry_ast_idx_). Errors inside skipped
    // bodies don't reach result_.diags. Set via sema_lower's SemaOptions.
    bool   metaprog_mode_           = false;
    size_t metaprog_entry_ast_idx_  = static_cast<size_t>(-1);
    // The entry-ast gate above under-generalizes for multi-module CUs
    // (emit_module passes entry_ast_idx = -1: N modules, no single entry):
    // ANY module with a still-pending item-position macro callsite
    // (FN_MACRO_CALL_ITEM / METACALL_ITEM, not yet *_DONE) may reference
    // items the macro hasn't synthesized yet, so its plain fn bodies must
    // be stubbed out of the metaprog JIT slice exactly like the entry
    // ast's. Computed per module at the top of lower_module_items.
    bool   cur_ast_has_pending_item_mc_ = false;
    // Packages flagged pending-item this sema run (see lower_module_items'
    // discovery block): pending-ness propagates to importing modules so the
    // dispatch slice never keeps a fully-lowered caller of an erased stub.
    std::set<std::string> metaprog_pending_pkgs_;

    // E0121 analog (audit-v2 T0-3): `_` is not allowed within types on item
    // signatures (fn params / return type / const item type). Set while
    // resolve_type runs on a signature position; resolve_type's TYPE_REF "_"
    // case errors instead of yielding InferredType. resolve_type recurses
    // through generic args / elems itself, so nested `_` (Vec<_>, &_,
    // [_; N]) is caught at the same single chokepoint. RAII guard below.
    bool in_item_signature_ = false;
    // Set while a fn BODY is lowered (not its signature, not a nested item's):
    // there an elided object lifetime with no container default is inferred.
    bool body_objlt_infer_ = false;
    // Set while a type ALIAS's RHS is resolved at declaration time. A failure
    // there is not a user error: the alias keeps its AST and its use sites
    // re-resolve it (collect_type_alias / lookup_type_by_name), so the
    // diagnostic must wait for the use site — where the name is actually
    // wanted and the metaprog round that defines it has had its chance.
    bool alias_decl_resolve_ = false;
    struct ItemSignatureGuard {
        bool& flag; bool saved;
        explicit ItemSignatureGuard(bool& f) : flag(f), saved(f) { f = true; }
        ~ItemSignatureGuard() { flag = saved; }
    };
    std::vector<std::string> metaprog_keep_fns_;
    std::unordered_map<size_t, MetaprogReach> metaprog_reach_;   // per AST index
    size_t cur_ast_idx_             = static_cast<size_t>(-1);
    // Each package's LAST AST index in this lowering: a struct whose package is
    // still ahead of cur_ast_idx_ is lowered later in this program.
    StrMap<size_t> pkg_last_ast_;

    // Skeleton-skip gate: symbol names already compiled into a linked
    // archive's .o (nm --defined-only). Caller-owned; outlives sema. When a
    // from_binary fn's name is in here, lower_fn skips its body (mlir_gen
    // forward-declares it on the same predicate; the linker resolves it).
    const logos::compiler::SharedStrSet* binary_symbols_ = nullptr;
    // G156-1: dep-archive nominal decls (pkg,name) from the v3 exports trailer.
    // How many from_binary fn bodies were skeleton-skipped this run. Surfaced
    // under LOGOS_SEMA_PHASE_TIMING as an observability hook for the skip path.
    size_t skel_skip_count_         = 0;
    // Undefined calls a metaprog round left silent (the final pass reports
    // them). lower_fn reads the delta across a body: such a body is a stub,
    // and its diagnostics go to LProgram::metaprog_deferred_by_decl.
    size_t metaprog_deferred_calls_ = 0;
    std::vector<Diag> metaprog_deferred_pending_;
    void defer_metaprog_error(std::string msg) {
        ++metaprog_deferred_calls_;
        metaprog_deferred_pending_.push_back({Diag::Level::Error, ctx_, std::move(msg), file_, node_line_, node_col_()});
    }
    size_t tmpl_ext_ref_count_      = 0;  // generic templates routed to a published blob body

    // M5: optional cache for binary-AST sema state, shared across
    // multiple sema_lower invocations in one compile session.
    SemaCache* cache_               = nullptr;

    // M6.1: delta start — collect()+lower_program() skip asts[0..idx).
    // 0 means "process all" (current behavior). Set by sema_lower from
    // SemaOptions::delta_start_idx.
    size_t delta_start_idx_         = 0;

    // M5 step 3b: persistent set of holders whose collect_module()
    // contribution is already in the symbol tables. Survives across
    // sema_lower invocations via install/take_snapshot. Each per-AST
    // loop in collect() checks this set and skips already-processed
    // holders (re-walking would just be deduped by the existing ODR
    // logic, but the walk itself is the cost we want to avoid).
    std::unordered_set<const writ::MemHolder*> collected_holders_;

    // M5 step 5c: packages declared by non-binary (user) ASTs. Used
    // by take_snapshot to drop user-pkg entries before persisting —
    // user ASTs always re-walk every call, so caching their tables
    // would just trip "duplicate" diagnostics on re-insertion.
    // Populated at top of each per-AST loop in collect when
    // cur_from_binary_ is false; reset across runs.
    StrSet user_pkgs_;
    // Every loaded AST's package, read before collect walks them: `use a.b.C;`
    // names the item `C` of package `a.b` exactly when `a.b.C` is no package.
    StrSet loaded_pkgs_;
    // `full` (a `use` path) as an item import: {package, item} when `full` is
    // not a loaded package and its prefix is; nullopt otherwise.
    std::optional<std::pair<std::string, std::string>> item_import_(const std::string& full) const {
        auto dot = full.rfind('.');
        if (dot == std::string::npos || loaded_pkgs_.count(full) ||
            !loaded_pkgs_.count(std::string_view(full).substr(0, dot)))
            return std::nullopt;
        return std::pair{full.substr(0, dot), full.substr(dot + 1)};
    }
    // Bare-key maps (no pkg in key) — record user-origin keys at insert
    // time so take_snapshot can drop them. Map-keyed-by-name doesn't
    // give us the pkg from the key alone; the value's .package field
    // (where present) handles symbol_name maps separately.
    StrSet user_module_const_keys_;
    StrSet user_generic_const_keys_;
public:
    // ── AN IMPL IS KEYED BY WHAT IT IMPLEMENTS, NOT BY HOW IT WAS SPELLED ──
    // #438: the trait half is the trait's IDENTITY (its DefId), so two packages'
    // same-named traits are two key spaces and no impl of one can answer for the
    // other. The target half is still the type's SPELLING (the mangled
    // `type_str`, `$ref_X`, `$tuple$N`, …) — nominal types get their own DefIds
    // in a later step, and #88 (`Copy::TypeId` of two packages on one key) closes
    // with them, not here.
    // A trait no declaration provides (a builtin marker in a freestanding build)
    // still gets an id, interned in the root namespace, so two undeclared names
    // cannot share one key either.
    struct ImplKey {
        DefId       trait_def;
        std::string target;
        bool operator==(const ImplKey&) const = default;
    };
    struct ImplKeyHash {
        size_t operator()(const ImplKey& k) const noexcept {
            return std::hash<uint64_t>{}(k.trait_def.v) * 1099511628211ull
                 ^ logos::compiler::StringHash{}(k.target);
        }
    };
    template <class V> using ImplMap = std::unordered_map<ImplKey, V, ImplKeyHash>;
    // ── AN ASSOCIATED ITEM BELONGS TO AN IMPL, SO IT IS KEYED LIKE ONE ─────
    // #438: `Trait::Target::Name` as a string put two homonym traits' assoc
    // types in one space, and split on `::` at every reader. The key carries
    // the trait's IDENTITY, the trait-arg suffix that distinguishes two
    // `Trait<T>` impls of one target (G156-1), the target's spelling and the
    // item's name. `trait_def` is empty for an INHERENT const (`impl Type {
    // const C … }`), which belongs to no trait.
    struct AssocKey {
        DefId       trait_def;
        std::string targs;    // "$G1$i64" (G156-1); empty = the plain key
        std::string target;
        std::string name;
        bool operator==(const AssocKey&) const = default;
    };
    struct AssocKeyHash {
        size_t operator()(const AssocKey& k) const noexcept {
            size_t h = std::hash<uint64_t>{}(k.trait_def.v);
            for (auto* p : {&k.targs, &k.target, &k.name})
                h = h * 1099511628211ull ^ logos::compiler::StringHash{}(*p);
            return h;
        }
    };
    template <class V> using AssocMap = std::unordered_map<AssocKey, V, AssocKeyHash>;
    // ⚠ A TRAIT SPELLING MAY CARRY ITS ARG SUFFIX INLINE. Callers pass either
    // ("Producer", "$G1$i64") or the single spelling "Producer$G1$i64" (what a
    // projection's baked trait name looks like). Splitting here keeps the two
    // forms one key — the registration and the lookup cannot drift apart by
    // which form the caller happened to hold.
    AssocKey assoc_key(std::string_view trait_key, std::string_view targs,
                       std::string_view target, std::string_view name) const {
        std::string_view tname = trait_key;
        std::string inline_targs;
        if (auto d = trait_key.find('$'); d != std::string_view::npos) {
            inline_targs = std::string(trait_key.substr(d));
            tname = trait_key.substr(0, d);
        }
        if (targs.empty() && !inline_targs.empty()) targs = inline_targs;
        return AssocKey{tname.empty() ? DefId{} : impl_trait_id(tname),
                        std::string(targs), std::string(target), std::string(name)};
    }
    AssocKey assoc_key(std::string_view trait_key, std::string_view target,
                       std::string_view name) const {
        return assoc_key(trait_key, {}, target, name);
    }
    // An INHERENT associated const: no trait.
    AssocKey inherent_key(std::string_view target, std::string_view name) const {
        return AssocKey{DefId{}, {}, std::string(target), std::string(name)};
    }
private:
    std::unordered_set<ImplKey, ImplKeyHash> user_impl_keys_;   // impls added by user code
    std::unordered_set<AssocKey, AssocKeyHash> user_assoc_const_impl_keys_;
    std::set<DefId> user_trait_defs_;    // traits declared by user code (snapshot reset)
    StrSet user_type_alias_keys_;        // bare type alias names from user code
    StrSet user_blanket_mangled_;        // BlanketImpl.mangled_name from user code
    // M6.1: user holders added to collected_holders_ under keep_user_state
    // mode (so reset_user_state can drop them again).
    std::unordered_set<const writ::MemHolder*> user_holders_;

    // Current AST root, set by lower_program at each iteration. Used by
    // sema-side intrinsics (e.g. `template_of::<X>()`) that need to walk
    // the user-root MODULE's ITEMS to bake an AST-node arena offset.
    writ::TinyMapView cur_root_;

    bool fn_is_metaprog_handler(std::string_view name) const {
        auto base = bare_fn_name(name);
        for (const auto& mh : metaprog_handlers_)
            if (mh.hook_fn == base) return true;
        return false;
    }

    void push_scope() { scope_.emplace_back(); }
    void push_closure_scope() { scope_.emplace_back(); scope_.back().closure_boundary = true; }
    void pop_scope() {
        if (!scope_.empty()) {
            // Remove popped variables from moved set — and every PATH rooted at
            // one (`t.0`): a later binding of the same name in a sibling block
            // would inherit it and skip dropping that part (a leak).
            for (auto& name : scope_.back().var_order)
                for (auto it = moved_vars_.lower_bound(name);
                     it != moved_vars_.end() && it->compare(0, name.size(), name) == 0;)
                    it = shadow_is_path_of(*it, name) ? moved_vars_.erase(it) : std::next(it);
            auto shadow_ren = std::move(scope_.back().shadow_outer_renames);
            auto premoved = std::move(scope_.back().upvar_premoved);
            scope_.pop_back();
            moved_vars_.insert(premoved.begin(), premoved.end());
            for (auto it = shadow_ren.rbegin(); it != shadow_ren.rend(); ++it) {
                auto& [i, sname, hid] = *it;
                if (i >= scope_.size()) continue;
                auto& of = scope_[i];
                auto h = of.vars.find(hid);
                if (h == of.vars.end() || of.vars.count(sname)) continue;
                shadow_forget(sname);  // the popped inner binding's state dies with it
                VarInfo keep = h->second;
                of.vars.erase(h);
                of.vars[sname] = keep;
                for (auto& e : of.var_order) if (e == hid) { e = sname; break; }
                shadow_rekey(of, hid, sname);
            }
        }
    }

    bool is_move_type(TypeRef t) const;
    // `M::Out`, `<M::It as Tr>::X`: an associated-type projection whose base
    // is (through projections) a type parameter — opaque until mono.
    static bool is_generic_projection(TypeRef t) {
        for (int d = 0; t && d < 8; ++d) {
            if (TypeRef(t).kind() != LogosType::Kind::AssocType) return d > 0 && TypeRef(t).kind() == LogosType::Kind::TypeVar;
            t = TypeRef(t).assoc_base();
        }
        return false;
    }
    // Gap-4: normalize an associated-type projection `T::A` to a concrete type
    // when T carries an equality bound `Trait<A = V>` in scope. Returns t
    // unchanged if it isn't a normalizable projection. Non-recursive (one hop).
    TypeRef normalize_assoc_eq(TypeRef t) const;
    TypeRef normalize_assoc_deep_(TypeRef t, int d = 0) const;   // each projection inside `t` normalized
    // Auto-Copy pass — populates copy_types_ for structs whose every field
    // is a Copy type and which have no `impl Drop`. Called after
    // check_supertrait_impls so manual `impl Copy` entries are already in.
    void compute_auto_copy_types();
    // E0507 "cannot move out of `x` in pattern guard": while an arm's guard
    // is lowered, the frame holding that arm's bindings (-1 otherwise). A
    // guard runs before its arm is chosen, so it sees the bindings by
    // reference; moving one (or a closure capturing one by value) is refused.
    int guard_binding_frame_ = -1;
    // An `if let` guard (GUARD_LET_COMMIT): the match statement's temp
    // collector and frame, where each binding the guard's chain made is stored
    // (hidden, uninitialised, drop-flagged), and the stores made for the arm
    // being lowered: its name, the storage, its type, `mut`.
    std::vector<std::tuple<std::string, TypeRef, lir::LExprPtr, bool>>* guard_let_hoist_ = nullptr;
    size_t guard_let_hoist_frame_ = SIZE_MAX;
    struct GuardLet { std::string name, storage; TypeRef type; bool is_mut; };
    std::vector<GuardLet>* guard_lets_ = nullptr;
    // …and the guard's scrutinee temporaries (stored like the bindings,
    // drop-flagged): dropped where the guard fails and at the end of the arm.
    std::vector<std::string>* guard_temps_ = nullptr;
    void guard_temp_drops_(const std::vector<std::string>& temps, std::vector<lir_view::StmtRef>& out) {
        for (auto it = temps.rbegin(); it != temps.rend(); ++it) {
            const std::string& nm = *it;
            if (moved_vars_.count(nm)) continue;
            std::string flag;
            TypeRef t = nullptr;
            for (size_t fi = scope_.size(); fi-- > 0 && (flag.empty() || !t); ) {
                if (auto f = scope_[fi].cond_move_flags.find(nm); f != scope_[fi].cond_move_flags.end()) flag = f->second;
                if (auto v = scope_[fi].vars.find(nm); v != scope_[fi].vars.end()) t = v->second.type;
            }
            if (flag.empty() || !t) continue;
            auto d = make_drop_stmt(nm, VarInfo{t, true});
            if (!d) continue;
            lir::SAssign fa; fa.name = flag;
            fa.value = builder().lit_bool(false, prim(LogosType::Kind::Bool));
            lir::SIf sif;
            sif.cond  = builder().var_ref(flag, prim(LogosType::Kind::Bool));
            sif.then_ = lir_mirror_block(*cur_prog_, {*d, make_stmt_emit(node_line_, std::move(fa))});
            out.push_back(make_stmt_emit(node_line_, std::move(sif)));
        }
    }
    lir_view::StmtRef lower_guard_let_commit_();
    // `nm` resolves to a binding of the guarded arm; `through_closure` asks
    // across closure boundaries (a capture), else the guard's own code only.
    bool guard_binding_(const std::string& nm, bool through_closure) const {
        if (guard_binding_frame_ < 0) return false;
        for (size_t i = scope_.size(); i-- > 0;) {
            if (auto f = scope_[i].vars.find(nm); f != scope_[i].vars.end() && !f->second.upvar)
                return int(i) == guard_binding_frame_;
            if (scope_[i].closure_boundary && !through_closure) return false;
        }
        return false;
    }
    // AN FnOnce BODY OWNS WHAT IT MOVES, AS A LOCAL. Rust's call_once(self) drops at each exit the parts of
    // its by-value upvars it did not move out, by the body's own drop elaboration (per path, per part). A
    // droppable binding of an enclosing function that the body names is copied into the innermost closure
    // frame (`upvar`), so the body's moves of it, their flags and the partial-move skips are a local's;
    // make_drop_stmt drops it through an env read, and the literal keeps that drop only for a whole capture
    // the body moves (the closure's drop glue owns every other by-value capture, a borrow none).
    void adopt_upvar_(std::string_view nm) {
        size_t b = SIZE_MAX;
        for (size_t i = scope_.size(); i-- > 0;) {
            if (auto f = scope_[i].vars.find(std::string(nm)); f != scope_[i].vars.end()) {
                if (b == SIZE_MAX) return;   // the body's own binding (or already adopted)
                VarInfo vi = f->second;
                // Not a value with a destructor: a borrow, or a Copy type. A type the body's literals are still
                // solving (`Some(D { .. })` before the `let` settles) is adopted; its drop is asked of it later.
                if (!vi.type || is_ref_like(TypeRef(vi.type).kind())) return;
                if (!has_infer_var_(vi.type) && !has_lit_var_(vi.type) &&
                    (!is_move_type(vi.type) || (drop_fn_for(vi.type).empty() && !has_droppable_fields(vi.type))))
                    return;
                vi.upvar = true;
                auto& bf = scope_[b];
                const std::string n(nm);
                for (auto& m : moved_vars_) if (shadow_is_path_of(m, n)) bf.upvar_premoved.push_back(m);
                bf.vars[n] = vi;
                // Ahead of the frame's earlier names: the frame drops in reverse order, so the body's
                // arguments first, then its upvars in the order the body names them (call_once's self, its
                // first parameter, last; its fields in declaration order).
                bf.var_order.insert(bf.var_order.begin(), n);
                return;
            }
            if (scope_[i].closure_boundary && b == SIZE_MAX) b = i;
        }
    }
    // An FnOnce body's drop of an upvar (make_drop_stmt): the `if` that holds it, its name, its closure frame.
    // An FnOnce body's exit drop of an upvar (emit_frame_drops): the `if` that holds it, the upvar, its
    // closure frame, and that exit's state of it — its moved paths, flags, paths moved on every path.
    struct UpvarDrop { const uint8_t* stmt = nullptr; std::string name; VarInfo info; size_t frame = 0; uint32_t line = 0;
                       std::set<std::string> moved; std::map<std::string, std::string> flags; std::set<std::string> statics; };
    std::vector<UpvarDrop> upvar_drops_;
    std::string filling_upvar_;   // the whole capture fill_upvar_drop_ is dropping (make_drop_stmt reads it)
    void fill_upvar_drop_(const UpvarDrop& d, const std::vector<std::string>& paths, const std::vector<TypeRef>& place_types,
                          const std::function<lir::LExprPtr(size_t)>& place);
    void mark_moved(const std::string& name) {
        moved_vars_.insert(name);
        // §7.1 follow-up: track EVER-moved across branches. per-branch
        // save/restore (lower_if / lower_match) reverts moved_vars_ on
        // diverging branches, but Logos's mlir-gen merges branches into a
        // single CFG block — a drop emitted in the merge fires for ALL
        // incoming branches, including the one that moved the var. To
        // avoid double-free on conditional-move shapes (e.g. recursion-
        // tail-call-no-arg-leak), fn-epilogue param drops consult this
        // ever-set, NOT just the post-merge moved_vars_. (Proper fix is
        // B8-style drop-flag elaboration extended to params — tracked.)
        body_ever_moved_.insert(name);
    }

    // #118 — allocate (once) the drop flag for a conditionally-moved local,
    // declaring it in the frame that OWNS the local. Returns "" when no flag
    // is possible or needed: a dotted field path, a name not visible in a live
    // frame below a closure boundary, or a local whose scope exit runs no
    // destructor at all (nothing to guard). Idempotent per (frame, name): an
    // inner merge that already armed the flag makes every enclosing merge a
    // no-op, which is what keeps `if c { if d { consume(a); } }` to ONE flag
    // and one clear.
    // #121 — the type of ONE segment of a moved-path spelling. `moved_vars_`
    // writes a tuple element the same way it writes a struct field (`t.0`),
    // but `field_type_of_for_type` answers only for structs, so a tuple
    // segment has to be resolved here or the whole path silently declines its
    // flag (and the pre-#121 leak stands for exactly that spelling).
    TypeRef path_segment_type(TypeRef base, const std::string& seg) {
        if (!base) return nullptr;
        // `*` — the built-in deref of a Box is a step of the place (ADR 0028).
        if (seg == "*") {
            return is_box(base) ? builtin_deref(base) : TypeRef(nullptr);
        }
        if (TypeRef(base).kind() == LogosType::Kind::Tuple) {
            if (seg.empty() ||
                seg.find_first_not_of("0123456789") != std::string::npos)
                return nullptr;
            auto es = TypeRef(base).tuple_elems();
            size_t i = std::stoul(seg);
            return i < es.size() ? es[i] : TypeRef(nullptr);
        }
        return field_type_of_for_type(base, seg);
    }

    // #121-A — remember that `name` (a dotted path) is moved on every reaching
    // path of a merge, on the frame that OWNS its root. See the field's comment.
    void note_static_move(const std::string& name) {
        auto dot = name.find('.');
        if (dot == std::string::npos) return;   // a whole local needs no skip
        std::string root = name.substr(0, dot);
        for (size_t i = scope_.size(); i-- > 0; ) {
            if (scope_[i].vars.count(root)) {
                scope_[i].cond_move_static_moves.insert(name);
                return;
            }
            if (scope_[i].closure_boundary) return;
        }
    }

    // `place op= rhs` over a STRUCT place: the `<Op>Assign` impl's method on
    // `&mut place` (`make_recv()` builds it, only when the impl exists). The rhs
    // is a call argument of that method (`s += &t` derefs `&String` to `&str`)
    // and is consumed when taken by value. Rust has no `place = place op rhs`
    // fallback: a struct without the impl is E0368. nullopt: not a struct place
    // (the primitive path applies); a null call: refused.
    std::optional<lir::LExprPtr> op_assign_call_(TypeRef pt, const std::function<lir::LExprPtr()>& make_recv,
                                                 lir::LExprPtr& rhs, std::string_view base_op,
                                                 const std::string& what);
    // The local a lowered place is rooted at, through fields, tuple elements,
    // indices and derefs (`(*p).a[i].b` → `p`); empty for a place rooted at a
    // call or a temporary.
    std::string place_root_name_(lir_view::ExprRef e) const {
        using C = lir_schema::expr::Code;
        for (int d = 0; e && d < 64; ++d) {
            switch (e.kind()) {
            case C::VarRef: return std::string(lir_view::EVarRefView{e}.name());
            case C::FieldRead: e = lir_view::EFieldReadView{e}.receiver(); continue;
            case C::TupleIndex: e = lir_view::ETupleIndexView{e}.receiver(); continue;
            case C::IndexRead: e = lir_view::EIndexReadView{e}.receiver(); continue;
            case C::SliceIndex: e = lir_view::ESliceIndexView{e}.slice(); continue;
            case C::Deref: e = lir_view::EDerefView{e}.operand(); continue;
            default: return {};
            }
        }
        return {};
    }
    // A PLACE expression: a use of it reads (or moves) storage that lives on,
    // as opposed to an rvalue whose value is a fresh temporary.
    static bool is_place_expr_(lir_view::ExprRef e) {
        using C = lir_schema::expr::Code;
        if (!e) return false;
        auto k = e.kind();
        return k == C::VarRef || k == C::FieldRead || k == C::IndexRead || k == C::Deref ||
               k == C::TupleIndex || k == C::SliceIndex;
    }
    // A DISCARDED rvalue (`make(p);`, `let _ = make(p);`) of a type with a
    // destructor drops at the end of its statement (Rust): `{ let t = e; drop t }`,
    // a transparent block. Empty when the type has none (its death is
    // unobservable) — the caller keeps its ordinary lowering.
    std::optional<lir_view::StmtRef> drop_discarded_rvalue_(lir::LExprPtr& e, TypeRef t) {
        if (!e || !t || !is_move_type(t)) return std::nullopt;
        std::string synth = std::format("__stmt_tmp_{}", destruct_counter_++);
        auto drop = make_drop_stmt(synth, VarInfo{t, false});
        if (!drop) return std::nullopt;
        std::vector<lir_view::StmtRef> blk;
        lir::SLet sl;
        sl.name = synth; sl.type = t; sl.is_mut = false; sl.value = std::move(e);
        blk.push_back(make_stmt_emit(node_line_, std::move(sl)));
        blk.push_back(std::move(*drop));
        lir::SBlock sb; sb.body = lir_mirror_block(*cur_prog_, blk);
        sb.transparent = true;  // sema-synthesized wrapper (see stmt_keys::TRANSPARENT)
        return make_stmt_emit(node_line_, std::move(sb));
    }
    // An exit's value (a `return` / `break` operand, a match arm's value) is
    // computed while the scope's locals live and they drop after: `let t = v;
    // <drops>; t`. Appends the let and the drops to `out` and returns `t`'s
    // reference; with no drops, the drops (none) and `v` itself.
    lir::LExprPtr bind_then_drop_(lir::LExprPtr v, std::vector<lir_view::StmtRef>& drops,
                                  std::vector<lir_view::StmtRef>& out, const char* prefix) {
        if (drops.empty() || !v) {
            for (auto& d : drops) out.push_back(std::move(d));
            return v;
        }
        TypeRef t = expr_type(v);
        std::string tmp = std::format("{}{}", prefix, tmp_var_count_++);
        lir::SLet sl;
        sl.name = tmp; sl.type = t; sl.is_mut = false; sl.value = std::move(v);
        sl.exit_value = true;
        out.push_back(make_stmt_emit(node_line_, std::move(sl)));
        for (auto& d : drops) out.push_back(std::move(d));
        return builder().var_ref(tmp, t);
    }
    std::string cond_move_flag_for(const std::string& name, bool initially_live = true) {
        // #121 — A DOTTED PATH IS HALF THE KEYSPACE OF THE MAP THIS ELABORATES,
        // and it used to be dropped on the floor here (`if (name.find('.') !=
        // npos) return {}`), so `if c { consume(h.p); }` leaked `h.p` on the
        // path that did not move it — exactly the plain-local shape #118 fixed,
        // one dot away. The path's ROOT owns the frame; the path's own TYPE
        // decides droppability.
        std::string root = name.substr(0, name.find('.'));
        size_t fi = SIZE_MAX;
        for (size_t i = scope_.size(); i-- > 0; ) {
            if (scope_[i].vars.count(root)) { fi = i; break; }
            if (scope_[i].closure_boundary) return {};
        }
        if (fi == SIZE_MAX) return {};
        // The flag DECLARATION must land in a statement list that encloses
        // both every clear and the guarded drop. That is the nearest block
        // frame at or below the declaring frame — or, for the params frame
        // (which has none below it), the function's body block just above.
        // A `for` item binding's frame is a loop boundary with no statement
        // list of its own and is re-entered every iteration: its flag is
        // declared in the body block, so each iteration re-arms it (declared
        // below the loop it was armed once, and the first move leaked every
        // later item).
        size_t target = SIZE_MAX;
        // Outward, but never past a closure boundary: a closure's params frame
        // has no block below it inside the closure, and the enclosing fn's
        // body block is another function (`__df_0` declared in `main`,
        // cleared in the lifted closure body — an undefined local there).
        if (!(scope_[fi].loop_boundary && !scope_[fi].block_frame))
            for (size_t j = fi + 1; j-- > 0; ) {
                if (scope_[j].block_frame) { target = j; break; }
                if (scope_[j].closure_boundary) break;
            }
        if (target == SIZE_MAX)
            for (size_t j = fi + 1; j < scope_.size(); ++j)
                if (scope_[j].block_frame) { target = j; break; }
        if (target == SIZE_MAX) return {};
        auto& fr = scope_[fi];
        if (auto it = fr.cond_move_flags.find(name); it != fr.cond_move_flags.end())
            return it->second;
        auto vit = fr.vars.find(root);
        if (vit == fr.vars.end()) return {};
        const VarInfo& info = vit->second;
        // #121 — the droppability question is about the PATH, not the root: it
        // is `h.p`'s destructor the flag guards, and `h` itself may well have
        // none. Walk the segments; an unresolvable one (an array element, a
        // deref, a projection this predicate cannot name) declines the flag,
        // which leaves the pre-#121 behaviour for that shape rather than
        // inventing a drop for a place the emitter cannot address.
        TypeRef pt = info.type;
        // An enum payload path (`e.#<disc>.<i>`) guards a pair of WHOLE drops of
        // `e` (emit_frame_drops), never a place drop: `e`'s own type decides.
        const bool enum_payload_path = name.find(".#") != std::string::npos &&
                                       TypeRef(pt).kind() == LogosType::Kind::Enum;
        for (size_t p = enum_payload_path ? name.size() : root.size(); p < name.size(); ) {
            size_t e = name.find('.', p + 1);
            if (e == std::string::npos) e = name.size();
            std::string seg = name.substr(p + 1, e - p - 1);
            if (!pt) return {};
            pt = path_segment_type(pt, seg);
            p = e;
        }
        if (!pt) return {};
        bool droppable =
            (!drop_fn_for(pt).empty() || has_droppable_fields(pt));
        if (!droppable || !cur_prog_) return {};
        std::string fl = std::format("__df_{}", tmp_var_count_++);
        lir::SLet sl;
        sl.name = fl;
        sl.type = prim(LogosType::Kind::Bool);
        sl.is_mut = true;
        sl.value = builder().lit_bool(initially_live, prim(LogosType::Kind::Bool));
        pending_frame_lets_.emplace_back(target, make_stmt_emit(node_line_, std::move(sl)));
        fr.cond_move_flags[name] = fl;
        return fl;
    }

    // A field / tuple / deref chain whose root binding lies outside the innermost closure body.
    bool place_root_is_upvar_(lir_view::ExprRef r) const {
        using C = lir_schema::expr::Code;
        while (r && (r.kind() == C::FieldRead || r.kind() == C::TupleIndex || r.kind() == C::Deref))
            r = r.kind() == C::FieldRead ? lir_view::EFieldReadView{r}.receiver()
              : r.kind() == C::TupleIndex ? lir_view::ETupleIndexView{r}.receiver() : lir_view::EDerefView{r}.operand();
        if (!r || r.kind() != C::VarRef) return false;
        const std::string n(lir_view::EVarRefView{r}.name());
        bool crossed = false;
        for (size_t i = scope_.size(); i-- > 0; ) {
            if (auto f = scope_[i].vars.find(n); f != scope_[i].vars.end()) return crossed || f->second.upvar;
            crossed |= scope_[i].closure_boundary;
        }
        return false;
    }
    // Register `name` under an existing flag `fl` (a sibling enum payload path
    // moved on the same branches — elaborate_cond_moves), on the frame that
    // owns its root. False when no frame owns it.
    bool alias_cond_move_flag(const std::string& name, const std::string& fl) {
        std::string root = name.substr(0, name.find('.'));
        for (size_t i = scope_.size(); i-- > 0; ) {
            if (scope_[i].vars.count(root)) { scope_[i].cond_move_flags[name] = fl; return true; }
            if (scope_[i].closure_boundary) return false;
        }
        return false;
    }

    // Every local for which a flag CLEAR has been spliced, in emission order.
    // A merge snapshots its size before lowering a branch: the names appended
    // while that branch was lowered are the ones an INNER merge already
    // handled inside it, and must not be cleared a second time at the outer
    // merge (the inner clear is conditional on the inner path; an outer one
    // would fire on the whole branch).
    std::vector<std::string> flag_clear_log_;
    bool has_cond_move_flag(const std::string& name) const {
        // #121 — the flag for a dotted path is keyed by the FULL path but
        // stored in the frame that owns its ROOT, so the walk must stop on the
        // root's frame, not on a frame that happens to hold the whole name
        // (none ever does).
        std::string root = name.substr(0, name.find('.'));
        for (size_t i = scope_.size(); i-- > 0; ) {
            if (scope_[i].cond_move_flags.count(name)) return true;
            if (scope_[i].vars.count(root)) return false;
            if (scope_[i].closure_boundary) return false;
        }
        return false;
    }

    // Wrap a drop in `if <flag> { ... }` (see cond_move_flag_for).
    lir_view::StmtRef guard_with_flag(const std::string& flag,
                                      lir_view::StmtRef d) const;

    // One alternative path through a branch construct that REACHES the
    // enclosing frame's scope-exit drops. `blk` is null for a synthesised
    // fall-through (a missing `else`, an unmatched tail) — such a path moves
    // nothing, so it never needs a clear spliced into it.
    struct CondMoveBranch {
        std::vector<lir_view::StmtRef>* blk = nullptr;
        // An EXPRESSION-form arm (match-expr / if-expr) has no statement list
        // to splice into; its clear is appended by rebuilding the arm value as
        // `{ let t = <val>; __df = false; t }`.
        lir::LExprPtr*                  val = nullptr;
        std::set<std::string> moves;
        size_t clear_mark = 0;   // flag_clear_log_ size before this branch
        size_t clear_end  = 0;   // ... and after it
    };
    void elaborate_cond_moves(const std::set<std::string>& pre,
                              std::vector<CondMoveBranch>& reaching);

    // ── ONE JOIN (ADR 0030 S5.3) ─────────────────────────────────────────
    // Every construct whose branches rejoin — `if` (statement and expression),
    // `match` — tracks moves the same way: each branch starts from the state
    // before the construct; a branch that falls through contributes its moves
    // to the union; one that `return`s leaves the frame (no drop point sees
    // it); one that `break`s / `continue`s reaches the loop's drops, so it
    // still counts for the drop flags; the flags are then elaborated over the
    // reaching branches. The branch lists / arm values it records must outlive
    // `finish()`.
    enum class BranchExit { FallsThrough, Returns, LeavesLoop };
    struct JoinBuilder {
        SemaChecker& s;
        std::set<std::string> pre, post;
        std::vector<CondMoveBranch> reaching;
        bool any_falls_through = false;
        size_t mark = 0;
        explicit JoinBuilder(SemaChecker& sc)
            : s(sc), pre(sc.moved_vars_) {}
        // The frames' every-path moves, per branch as moved_vars_ is: each branch starts from the construct's,
        // and the join keeps those of the branches that reach it. A branch that returns takes its own with it
        // (an `if let Some(d) = s { eat(d); }` in it proved `s.#1.0` moved on ITS paths, and the frame's other
        // exits skipped the payload; rustc's drop elaboration has the paths that reach each exit only).
        std::vector<std::set<std::string>> statics_pre, statics_post;
        void statics_set_(const std::vector<std::set<std::string>>& v) {
            for (size_t i = 0; i < v.size() && i < s.scope_.size(); ++i) s.scope_[i].cond_move_static_moves = v[i];
        }
        void begin() {
            s.moved_vars_ = pre;
            mark = s.flag_clear_log_.size();
            if (statics_pre.empty()) {
                for (auto& f : s.scope_) statics_pre.push_back(f.cond_move_static_moves);
                statics_post.assign(statics_pre.size(), {});
            } else statics_set_(statics_pre);
        }
        void end(std::vector<lir_view::StmtRef>* blk, lir::LExprPtr* val, BranchExit ex) {
            if (ex != BranchExit::Returns)
                for (size_t i = 0; i < statics_post.size() && i < s.scope_.size(); ++i)
                    statics_post[i].insert(s.scope_[i].cond_move_static_moves.begin(),
                                           s.scope_[i].cond_move_static_moves.end());
            if (ex != BranchExit::Returns)
                reaching.push_back({blk, val, s.moved_vars_, mark, s.flag_clear_log_.size()});
            if (ex == BranchExit::FallsThrough) {
                any_falls_through = true;
                post.insert(s.moved_vars_.begin(), s.moved_vars_.end());
            }
        }
        // A path that runs no branch (an `if` without `else`); `blk`, when given, becomes that path's block.
        void fall_through_unchanged(std::vector<lir_view::StmtRef>* blk = nullptr) {
            size_t m = s.flag_clear_log_.size();
            reaching.push_back({blk, nullptr, pre, m, m});
            any_falls_through = true;
            post.insert(pre.begin(), pre.end());
            if (statics_pre.empty()) {
                for (auto& f : s.scope_) statics_pre.push_back(f.cond_move_static_moves);
                statics_post.assign(statics_pre.size(), {});
            } else statics_set_(statics_pre);
            for (size_t i = 0; i < statics_post.size(); ++i) statics_post[i].insert(statics_pre[i].begin(), statics_pre[i].end());
        }
        void merge() {
            s.moved_vars_ = any_falls_through ? post : pre;
            if (!statics_pre.empty()) statics_set_(reaching.empty() ? statics_pre : statics_post);
        }
        void elaborate() { s.elaborate_cond_moves(pre, reaching); }
        void finish() { merge(); elaborate(); }
    };
    // An arm VALUE's exit: `!` is a `return` (or panic) unless it leaves a loop.
    BranchExit value_exit_kind(const lir::LExprPtr& v) const {
        if (!v || TypeRef(expr_type(v)).kind() != LogosType::Kind::Never) return BranchExit::FallsThrough;
        return expr_arm_div_kind(v) == 2 ? BranchExit::LeavesLoop : BranchExit::Returns;
    }
    BranchExit block_exit_kind(const std::vector<lir_view::StmtRef>& b) const {
        if (b.empty()) return BranchExit::FallsThrough;
        auto br = stmt_ref_of(b.back());
        if (!br) return BranchExit::FallsThrough;
        auto k = br.kind();
        if (k == lir_schema::stmt::Code::Return) return BranchExit::Returns;
        if (k == lir_schema::stmt::Code::Break || k == lir_schema::stmt::Code::Continue)
            return BranchExit::LeavesLoop;
        return BranchExit::FallsThrough;
    }

    // #118 — append a statement AFTER an expression's evaluation without
    // changing its value: `{ let t = <v>; <s>; t }`. Used to clear a drop flag
    // on an expression-form arm, where there is no statement list to splice
    // into. Same shape lower_match_expr already uses for its arm drops.
    lir::LExprPtr append_stmt_to_value(lir::LExprPtr v, lir_view::StmtRef st) {
        // #122 — AN ARM THAT LEAVES BY THE LOOP EDGE ENDS IN A TERMINATOR, and
        // a statement appended AFTER it is dead code: the flag would stay set
        // on exactly the path that performed the move, and the enclosing
        // frame's guarded drop would then destroy a value already moved out.
        // Rebuild the block with the clear spliced BEFORE the terminator —
        // the same placement `splice_flag_clear` gives the statement form.
        if (v && v.kind() == lir_schema::expr::Code::BlockExpr) {
            auto bv = lir_view::EBlockExprView{v};
            std::vector<lir_view::StmtRef> stmts;
            bool terminated = false;
            if (auto b = bv.block())
                b.each_stmt([&](lir_view::StmtRef s) {
                    stmts.push_back(s);
                    if (!s) return;
                    auto k = s.kind();
                    terminated = (k == lir_schema::stmt::Code::Return ||
                                  k == lir_schema::stmt::Code::Break ||
                                  k == lir_schema::stmt::Code::Continue);
                });
            if (terminated) {
                splice_flag_clear(stmts, std::move(st));
                return builder().block_expr(lir_mirror_block(*cur_prog_, stmts),
                                            bv.result(), TypeRef(expr_type(v)));
            }
        }
        TypeRef vt = v ? TypeRef(expr_type(v)) : TypeRef(void_t());
        std::vector<lir_view::StmtRef> blk;
        if (!v || TypeRef(vt).kind() == LogosType::Kind::Void) {
            if (v) {
                lir::SExprStmt es; es.expr = std::move(v);
                blk.push_back(make_stmt_emit(node_line_, std::move(es)));
            }
            blk.push_back(std::move(st));
            return builder().block_expr(lir_mirror_block(*cur_prog_, blk),
                                        nullptr, vt);
        }
        std::string tmp = std::format("__dfv_{}", tmp_var_count_++);
        lir::SLet sl;
        sl.name = tmp; sl.type = vt; sl.is_mut = false; sl.value = std::move(v);
        blk.push_back(make_stmt_emit(node_line_, std::move(sl)));
        blk.push_back(std::move(st));
        return builder().block_expr(lir_mirror_block(*cur_prog_, blk),
                                    builder().var_ref(tmp, vt), vt);
    }

    // `__df_N = false;` — emitted on the path that performed the move.
    lir_view::StmtRef cond_move_clear_stmt(const std::string& flag, bool live = false) {
        lir::SAssign sa;
        sa.name  = flag;
        sa.value = builder().lit_bool(live, prim(LogosType::Kind::Bool));
        return make_stmt_emit(node_line_, std::move(sa));
    }

    // Scope-exit drop glue: a drop, a compiler-glue `let` (the move-and-drop
    // temp of a path drop), or an `if <flag> { glue }` guarding either.
    static bool is_exit_drop_glue(lir_view::StmtRef st) {
        using C = lir_schema::stmt::Code;
        if (!st) return false;
        switch (st.kind()) {
        case C::Drop: return true;
        case C::Let:  return lir_view::SLetView{st}.compiler_glue();
        case C::If: {
            lir_view::SIfView v{st};
            bool any = false, all = true;
            if (auto e = v.else_block()) e.each_stmt([&](lir_view::StmtRef) { all = false; });
            if (auto b = v.then_block())
                b.each_stmt([&](lir_view::StmtRef s) { any = true; all = all && is_exit_drop_glue(s); });
            return any && all;
        }
        default: return false;
        }
    }
    // Splice a flag clear into a branch's statement list, BEFORE a trailing
    // `return`/`break`/`continue` and the drop glue lower_block already
    // inserted ahead of it — appending after a terminator would be dead code,
    // and the loop-exit path is exactly the one that needs it. The glue
    // includes GUARDED drops: stopping at `if <flag> { drop g }` left this
    // branch's clear after it, so `if i == 2 { eat(g); break; }` (g flagged by
    // an earlier `continue` arm) destroyed g a second time on its way out.
    void splice_flag_clear(std::vector<lir_view::StmtRef>& blk,
                           lir_view::StmtRef clear) const {
        using C = lir_schema::stmt::Code;
        size_t at = blk.size();
        while (at > 0) {
            auto br = stmt_ref_of(blk[at - 1]);
            if (!br) break;
            auto k = br.kind();
            if (k == C::Return || k == C::Break || k == C::Continue ||
                is_exit_drop_glue(br)) { --at; continue; }
            break;
        }
        blk.insert(blk.begin() + (ptrdiff_t)at, std::move(clear));
    }

    // Writing a move-type RHS into a memory cell (deref, indexed, field, …)
    // is a move. Mark the source so its scope-exit auto-drop is suppressed
    // — the byte pattern now lives in the destination, and the destination
    // owns the Drop responsibility.
    void track_write_move(const lir::LExprPtr& val) {
        if (!val) return;
        if (!is_move_type(expr_type(val))) return;
        mark_moved_expr(expr_ref_of(val));
    }

    // Mark a moved expression — handles VarRef + nested FieldRead chains.
    // For `outer.field` (move-type) inserts "outer.field" into moved_vars_;
    // for `outer.a.b` inserts "outer.a.b". make_drop_stmt extracts the
    // first-level field name and passes to SDrop.moved_fields so the
    // mlir-gen field-drop loop skips that field. No-op if not a move type
    // or not a recognised l-value chain.
    // Zone Step 4 (pin): is `t` a NON-MOVABLE (location-anchored) type, so a
    // by-value move (memcpy of its storage) would be unsound? Two anchoring
    // sources, transitive through struct / tuple / array fields but NOT through a
    // pointer or reference (inline storage only):
    //   (1) an inline `#[rel_ptr]` field — its stored i64 is a self-relative
    //       offset (target − &field); memcpy carries it to a wrong anchor.
    //   (2) a `#[pinned]` type (e.g. the at-rest WAnyRel) — bits anchored to
    //       its slot; accessed in place and materialised to a movable value form.
    // Asymmetry: a `#[rel_ptr]` type ITSELF is movable (its value-form is the
    // resolved absolute pointer — flagged only when embedded as a field); a
    // `#[pinned]` type itself IS non-movable (no implicit value-form).
    bool is_non_movable_type(TypeRef t, int depth = 0) {
        using K = LogosType::Kind;
        if (!t || depth > 16) return false;
        auto k = TypeRef(t).kind();
        if (k == K::Tuple) {
            for (auto e : TypeRef(t).tuple_elems())
                if (is_non_movable_type(e, depth + 1)) return true;
            return false;
        }
        if (k == K::Array) return is_non_movable_type(TypeRef(t).elem(), depth + 1);
        if (k == K::Struct || k == K::ZonedStruct) {
            auto [pkg, ssi] = struct_of(TypeRef(t));
            if (!ssi) return false;
            // SEMANTICALLY both `#[rel_ptr]` and `#[pinned]` are non-movable (a
            // memcpy-move of the location-anchored relative bits breaks the
            // anchor); duplication is a COPY via the absolute intermediate
            // (materialise → lower, re-anchoring). But the COMPILER flags them
            // asymmetrically, because of HOW each is read:
            //  • `#[pinned]` (WAnyRel): accessed via `*mut` + an EXPLICIT
            //    materialise to a different value type — the bare type never
            //    appears as a read-out value, so flagging it here is safe and
            //    correct (it IS non-movable).
            //  • `#[rel_ptr]`: a field read AUTO-materialises and the result is
            //    transiently typed `RelPtr<T>` before coercing to `*T` — flagging
            //    the bare type here would trip the move-check on that very read.
            //    So it is flagged only when embedded as a FIELD (below), where a
            //    whole-struct memcpy WOULD carry the delta. In practice rel_ptr is
            //    non-movable anyway: you always materialise to `*T` or keep it in a
            //    slot. (Flagging the bare rel_ptr type too needs field reads to
            //    produce `*T` directly — a follow-up, not needed for the container.)
            if (ssi->pinned) return true;
            // `#[zoned2]`: self-relative pointer fields are anchored to their own
            // slot — a whole-struct memcpy would carry stale deltas, so the struct
            // is non-movable (can't occupy a by-value stack slot).
            if (ssi->zoned2) return true;
            for (auto& f : ssi->fields) {
                TypeRef ft = f.type;
                auto fk = TypeRef(ft).kind();
                if (fk == K::Struct || fk == K::ZonedStruct) {
                    auto [fp, fssi] = struct_of(TypeRef(ft));
                    if (fssi && (fssi->rel_ptr || fssi->pinned)) return true;  // (1) rel_ptr / (2) pinned field
                    if (is_non_movable_type(ft, depth + 1)) return true;       // nested inline
                } else if (fk == K::Tuple || fk == K::Array) {
                    if (is_non_movable_type(ft, depth + 1)) return true;
                }
                // pointer / reference fields are NOT followed — only inline storage.
            }
            return false;
        }
        return false;
    }

    // #121-A — THE MOVE-PATH SPELLING, ENUMERATED BY THE PROPERTY INSTEAD OF
    // BY THE NODE. A place is a projection CHAIN of segments rooted at a local;
    // `moved_vars_` spells a struct field and a tuple element the SAME way
    // (`o.i`, `t.0`), but the two readers are different nodes (FieldRead /
    // TupleIndex) and the two walkers below used to be separate — each one
    // bottoming out only at a VarRef. So a chain that MIXES them was recorded
    // as moved by NEITHER: `consume(t.0.p)` (FieldRead over TupleIndex) and
    // `consume(o.i.0)` (TupleIndex over FieldRead) left `moved_vars_` empty,
    // the container's scope-exit drop had nothing to skip, and the value was
    // destroyed a SECOND time. MEASURED with no conditional anywhere in the
    // program: `M1 M2 D1 D2 D1`, rc 0, silent — a genuine double free of a
    // heap-owning payload, pre-existing and independent of the drop flags.
    // One walker over both segment kinds; returns "" when the chain does not
    // bottom out in a VarRef (a deref, an index, a call result — not a stable
    // l-value path this set can name).
    std::string move_path_of(lir_view::ExprRef er) const {
        using C = lir_schema::expr::Code;
        std::vector<std::string> segs;
        lir_view::ExprRef cur = er;
        while (cur) {
            if (cur.kind() == C::FieldRead) {
                lir_view::EFieldReadView v{cur};
                segs.emplace_back(std::string(v.field()));
                cur = v.receiver();
            } else if (cur.kind() == C::TupleIndex) {
                lir_view::ETupleIndexView v{cur};
                segs.emplace_back(std::to_string(v.index()));
                cur = v.receiver();
            } else if (cur.kind() == C::Deref &&
                       is_box(lir_view::EDerefView{cur}.operand().type(cur_prog_->type_pool.impl()))) {
                // The built-in `*b` of a Box is a step of the place under `b`
                // (ADR 0028): `(*b).s` is `b.*.s`.
                segs.emplace_back("*");
                cur = lir_view::EDerefView{cur}.operand();
            } else if (auto [f, r] = lir_view::dst_field_of(cur); r) {
                // A field of an owning `Box<Dst>` is `b.*.f`, as a sized Box's; a field of its
                // nested tail `b.*.t.f` (the tail projection is that place, not a reference to it).
                segs.emplace_back(std::string(f));
                if (!lir_view::dst_field_of(r).second) {
                    // `&*b` of a `Box<S<dyn Tr>>` (box_reborrow_) is `b.*`.
                    lir_view::ExprRef c = lir_view::dst_place_of_fat_ref_(r, cur_prog_->type_pool.impl());
                    if (!c) break;
                    segs.emplace_back("*");
                    r = lir_view::EDerefView{c}.operand();
                }
                cur = r;
            } else break;
        }
        if (!cur || cur.kind() != C::VarRef) return {};
        std::string path(lir_view::EVarRefView{cur}.name());
        for (auto it = segs.rbegin(); it != segs.rend(); ++it) {
            path.push_back('.');
            path += *it;
        }
        return path;
    }

    // Does this type mention a closure type anywhere in its structure? Used by
    // expect_type to choose the SOURCE rendering, which is the only one that
    // states a `dyn Fn*`'s spelling and a literal's Fn-family.
    static bool type_mentions_closure(TypeRef t, int depth = 0) {
        if (!t || depth > 8) return false;
        TypeRef v(t);
        if (v.kind() == LogosType::Kind::Closure) return true;
        if (type_mentions_closure(v.pointee(), depth + 1)) return true;
        if (type_mentions_closure(v.elem(), depth + 1)) return true;
        if (type_mentions_closure(v.closure_ret(), depth + 1)) return true;
        for (auto a : v.type_args())       if (type_mentions_closure(a, depth + 1)) return true;
        for (auto a : v.tuple_elems())     if (type_mentions_closure(a, depth + 1)) return true;
        for (auto a : v.closure_params())  if (type_mentions_closure(a, depth + 1)) return true;
        return false;
    }
    void mark_moved_expr(lir_view::ExprRef er) {
        if (!er) return;
        using C = lir_schema::expr::Code;
        // Zone Step 4 (pin): reject moving — by value — a PLACE of a non-movable
        // (location-anchored) type: one inlining a `#[rel_ptr]` field, or a
        // `#[pinned]` at-rest type. Borrows, in-place writes, and method autoref
        // never reach mark_moved_expr; reading a rel_ptr field materialises to an
        // absolute pointer — so only a genuine by-value move of the anchored
        // storage trips this.
        if (er.kind() == C::VarRef || er.kind() == C::FieldRead ||
            er.kind() == C::TupleIndex || er.kind() == C::IndexRead) {
            auto mt = er.type(cur_prog_->type_pool.impl());
            if (mt && is_non_movable_type(mt)) {
                error(std::format(
                    "cannot move a value of type `{}` by value: it is location-"
                    "anchored (a self-relative `#[rel_ptr]` field, or a `#[pinned]` "
                    "type) — use it in place (through `&`, `&mut`, or `*mut`)",
                    type_str(mt)));
                return;
            }
        }
        if (er.kind() == C::VarRef) {
            std::string nm(lir_view::EVarRefView{er}.name());
            auto vt_ = er.type(cur_prog_->type_pool.impl());
            // ⚠ NOT THE SITE FOR "`&mut T` IS AFFINE, NOT Copy". A probe on
            // exactly this arm fired ZERO times over 324 ledger programs while
            // the arm itself fired 9854 — every caller pre-gates on
            // `is_move_type` (sema_stmt.cpp 1001, 1049, 1082, 1798, 2661, 7409,
            // 8869, 8899), so a `&mut` operand never arrives. The four rows
            // that need it (reborrow-sugg-move-then-borrow,
            // moved-value-suggest-reborrow-issue-127285--r32 / --t32,
            // issue-83924) have to be priced at those CALLER GATES; the
            // correction itself is already written once, at
            // `SemaChecker::struct_type_is_copy`. Recorded 2026-08-30.
            // A callable whose only Fn-family capability is `FnOnce` is
            // affine for the same reason an owning `Box<dyn>` is: `call_once`
            // takes self BY VALUE, so passing it by value hands the callee the
            // sole right to run the body — and the body destroys a capture.
            // `is_move_type` answers FALSE for Kind::Closure, which is why
            // `apply(f); apply(f);` with `F: FnOnce` compiled and ran the
            // capture's destructor TWICE on the base binary. Same rule, same
            // predicate, as the call form in lower_call.
            // A BORROWED trait object is not an owner — PROBES.md 2026-09-11b
            // "A BORROW OF AN OWNING `Box<dyn>` IS THE OWNER'S OWN VarRef".
            // ADR 0047 D4: a `&mut dyn Tr` is an exclusive borrow, handled as `&mut T`.
            const bool borrowed_dyn = vt_ && TypeRef(vt_).trait_object_copy();
            if (!borrowed_dyn && guard_binding_(nm, false) &&
                (is_move_type(vt_) || (vt_ && TypeRef(vt_).exclusive_borrow()))) {
                error(std::format("cannot move out of `{}` in pattern guard: a guard sees its arm's "
                                  "bindings by reference (rustc E0507)", nm));
                return;
            }
            if (!borrowed_dyn &&
                (is_move_type(vt_) || callable_is_fn_once(nm, vt_)))
                mark_moved(nm);
            // A `&mut` used by value moves it (the borrow checker's question,
            // not sema's) — but a closure body's use of a CAPTURED one decides
            // the capture: `|| { let bar = b; }` takes `b` by value, as rustc
            // does, not by reference (a `&mut` copied out of a shared borrow).
            else if (vt_ && TypeRef(vt_).exclusive_borrow())
                for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
                    if (it->vars.count(nm)) break;
                    if (it->closure_boundary) {
                        for (auto ot = std::next(it); ot != scope_.rend(); ++ot)
                            if (ot->vars.count(nm)) { body_ever_moved_.insert(nm); break; }
                        break;
                    }
                }
            return;
        }
        // G154-4: moving a struct field or a tuple element out by value
        // (`consume(h.p)`, `consume(t.0)`) marks `<name>.<seg>` so the
        // container's scope-end Drop (SDrop struct / tuple branch) skips it —
        // else it is dropped twice (double-free). #121-A: ONE walker for both
        // segment kinds, so a MIXED chain (`t.0.p`, `o.i.0`) is recorded too.
        if (er.kind() == C::FieldRead || er.kind() == C::TupleIndex || er.kind() == C::Deref) {
            // THE SAME DISJUNCT THE VarRef ARM ONE SCREEN UP ALREADY CARRIES,
            // for the same reason its own comment gives: `is_move_type` answers
            // FALSE for Kind::Closure, so a callable whose only Fn-family
            // capability is FnOnce is affine and is not caught by it. The arm
            // above got the route; this one did not, and a callable reached
            // through a FIELD was therefore never marked moved by its consuming
            // call — MEASURED as a live double free on three carriers
            // (`f: || -> String`, `f: dyn FnOnce() -> String`, and
            // `struct H<F> where F: FnOnce() -> String`), each compiling rc 0
            // and aborting 134. #440.
            TypeRef et_ = er.type(cur_prog_->type_pool.impl());
            if (!is_move_type(et_) && !callable_is_fn_once({}, et_)) return;
            std::string path = move_path_of(er);
            if (!path.empty()) mark_moved(path);
        }
        // Moving a Drop-bearing element OUT of a fixed-size array by index
        // (`let s = arr[i]`, `return arr[i]`, `f(arr[i])`) aliases the array's
        // storage: Logos can't mark a single array slot moved, so the array
        // still drops the element at scope end → DOUBLE-FREE. Rust rejects this
        // ("cannot move out of index"). Only reject when the element actually
        // needs a Drop — plain value structs / primitives (e.g. metaprog `Type`)
        // shallow-copy safely. Borrows / autoref (`&arr[i]`, `arr[i].m()`) do
        // not move and never reach mark_moved_expr, so they are unaffected.
        // ⚠ SliceIndex IS THE SAME STEP, and its absence made `match sl[0]`
        // over a Drop-bearing element the one shape that still double-freed
        // after #110 R2 closed the array spelling. The gates below are NOT
        // decorative and are copied unchanged: the concreteness triple exists
        // because generic stdlib iterators legitimately move an element out
        // while managing the container's drop, and slice iterators are that
        // same family. `needs_drop` keeps a Copy element compiling — pinned as
        // the admit half, exactly as #110 R2 pinned its own.
        // The receiver test differs by one kind and one kind only: an array
        // receiver is Kind::Array (possibly behind &/&mut/*), a slice receiver
        // is a pointer to `[T]`, which owns nothing — the backing storage does.
        if (er.kind() == C::SliceIndex) {
            auto et = er.type(cur_prog_->type_pool.impl());
            if (et && TypeRef(et).kind() != LogosType::Kind::TypeVar &&
                TypeRef(et).kind() != LogosType::Kind::AssocType &&
                TypeRef(et).kind() != LogosType::Kind::ImplTrait &&
                needs_drop(et)) {
                lir_view::ESliceIndexView sv{er};
                auto recv = sv.slice();
                auto rt = recv ? recv.type(cur_prog_->type_pool.impl()) : TypeRef{};
                if (slice_pointee_of(rt))
                    error(std::format(
                        "cannot move out of type `{}`, a non-copy slice",
                        type_str(rt)));
            }
        }
        if (er.kind() == C::IndexRead) {
            auto et = er.type(cur_prog_->type_pool.impl());
            // Only CONCRETE Drop-bearing elements. A generic `[T; N]` (TypeVar
            // element) can't be classified at sema — and generic stdlib code
            // legitimately moves `arr[i]` out while managing the array's drop
            // (ArrayIntoIter / MapWindowsIter consume the whole array). Defer
            // those; reject only the unmanaged concrete `let s = arr[i]` move.
            if (et && TypeRef(et).kind() != LogosType::Kind::TypeVar &&
                TypeRef(et).kind() != LogosType::Kind::AssocType &&
                TypeRef(et).kind() != LogosType::Kind::ImplTrait &&
                needs_drop(et)) {
                lir_view::EIndexReadView iv{er};
                auto recv = iv.receiver();
                auto rt = recv ? recv.type(cur_prog_->type_pool.impl()) : TypeRef{};
                bool from_array = rt &&
                    (TypeRef(rt).kind() == LogosType::Kind::Array ||
                     ((TypeRef(rt).kind() == LogosType::Kind::Ref ||
                       TypeRef(rt).kind() == LogosType::Kind::MutRef ||
                       TypeRef(rt).kind() == LogosType::Kind::Ptr) &&
                      TypeRef(rt).pointee() &&
                      TypeRef(TypeRef(rt).pointee()).kind() == LogosType::Kind::Array));
                if (from_array) {
                    // Use the bare array type (peel any &/&mut/* prefix the
                    // receiver came in with) so the message reads `[T; N]`,
                    // matching rustc's E0508 wording exactly.
                    TypeRef arr_t = (TypeRef(rt).kind() == LogosType::Kind::Array)
                        ? rt : TypeRef(rt).pointee();
                    error(std::format(
                        "cannot move out of type `{}`, a non-copy array",
                        type_str(arr_t)));
                }
            }
        }
    }

    std::string drop_fn_for(TypeRef t) const;
    // #123 — `#[no_auto_drop]` on the struct behind `t` (see sema.cpp).
    bool type_no_auto_drop(TypeRef t) const;
    bool has_droppable_fields(TypeRef t) const;
    bool needs_drop(TypeRef t) const {
        return !drop_fn_for(t).empty() || has_droppable_fields(t);
    }

    // `extra_moved` is UNIONED into the `moved_vars_`-derived skip list
    // (relative paths). Two callers need it, for the same reason:
    //   • #121-A, the ancestor's guarded drop — emitted through a fresh temp
    //     (`__cmfd_N`), a name `moved_vars_` has never heard of, so the derived
    //     list is empty by construction and the drop destroys the subtree AS A
    //     UNIT, including a descendant the taken path already moved out;
    //   • #121-A, the CONTAINER's own drop — a path that carries a drop FLAG is
    //     owned by that flag's guarded drop, and the container must never
    //     recurse into it. `moved_vars_` says so only when the merge happened
    //     to leave the path in it, which a merge INSIDE A LOOP BODY does not
    //     (the per-branch save/restore reverts it), so the field was destroyed
    //     once unguarded by the container and once by its flag.
    // The two rules are one rule: a subtree's ownership is not one bit, and
    // whoever holds the bit for a sub-place owns it alone.
    // `not_moved`: relative paths that are NOT skipped even when recorded moved
    // (an enum payload path whose flag says it is still owned on this branch).
    std::optional<lir_view::StmtRef> make_drop_stmt(
        const std::string& name, const VarInfo& info,
        const std::vector<std::string>* extra_moved = nullptr,
        const std::set<std::string>* not_moved = nullptr) const;

    // #121-A — the paths under `root` that no ENCLOSING drop may recurse into,
    // spelled RELATIVE to `root`: those carrying their OWN drop flag (destroyed
    // by that flag's guarded drop in `emit_cond_move_field_drops`), and those a
    // merge proved moved on every reaching path (destroyed by whoever took
    // them). Both are witnesses `moved_vars_` cannot be trusted to still hold —
    // it is reverted per branch, and a merge inside a loop body loses it.
    std::vector<std::string> flagged_descendants(const Frame& frame,
                                                 const std::string& root) const {
        std::vector<std::string> out;
        std::string pre = root + ".";
        auto add = [&](const std::string& q) {
            if (q.size() <= pre.size()) return;
            if (q.compare(0, pre.size(), pre) != 0) return;
            std::string rel = q.substr(pre.size());
            for (auto& o : out) if (o == rel) return;
            out.push_back(std::move(rel));
        };
        for (auto& [q, _f] : frame.cond_move_flags) add(q);
        for (auto& q : frame.cond_move_static_moves) add(q);
        return out;
    }
    // #121 — the guarded destructors for conditionally-moved FIELD PATHS
    // rooted at `root`. See the definition in sema.cpp.
    void emit_cond_move_field_drops(const Frame& frame, const std::string& root,
                                    std::vector<lir_view::StmtRef>& drops) const;
    // Rust drop elaboration for a local with flagged descendant paths: opened
    // along them, destroyed in declaration order. See the definition.
    bool emit_open_drop(const Frame& frame, const std::string& root, const VarInfo& info,
                        std::vector<lir_view::StmtRef>& drops) const;
    std::vector<lir_view::StmtRef> collect_drops() const;
    std::vector<lir_view::StmtRef> collect_all_drops() const;
    // G167-4: drops for a `break`/`continue` — every frame from the innermost
    // down to AND INCLUDING the enclosing loop-body frame (loop_boundary), so a
    // break/continue nested in an `if` still runs the loop body's destructors.
    // `cross` = how many loop-body frames a LABELED break/continue passes
    // through before the one it leaves (0 = the innermost loop).
    std::vector<lir_view::StmtRef> collect_drops_to_loop(size_t cross = 0) const;

    // A coercion that REBUILDS its operand must record the move first — the
    // rebuilt node is not a place, so mark_moved_expr cannot see it. PROBES.md
    // "COERCION REWRITES LOSE THE MOVE".
    void mark_coercion_source_moved(const lir::LExprPtr& e) {
        if (e) mark_moved_expr(expr_ref_of(e));
    }

    // Recursive variant of mark_moved_expr that descends into composite
    // producer expressions (Call args, StructLit fields, TupleLit elems,
    // EnumLitData payloads, BlockExpr result). Used by lower_return and
    // by lower_match's arm-value consumer position so any move-typed
    // VarRef carried into the produced value is taken off the
    // collect_drops list — preventing double-drop / use-after-move.
    void mark_moved_in_expr_recursive(lir_view::ExprRef er) {
        if (!er) return;
        using C = lir_schema::expr::Code;
        switch (er.kind()) {
            // A place: the one consume door (its own copy of the VarRef rule
            // missed an owning `Box<dyn>`, an FnOnce-only callable and a
            // location-anchored type).
            case C::VarRef:
            case C::FieldRead:
            case C::Deref:   // a Box's `*b` (ADR 0055 R2c: the place `b.*` is moved, `b` keeps its block)
                mark_moved_expr(er);
                return;
            // #110 R1 — `return t.0;` DROPPED THE ELEMENT TWICE. This switch
            // had a FieldRead case and no TupleIndex one, so the tuple-element
            // path that `mark_moved_expr` has held since G154-4 was simply not
            // reached from the two consumer positions that route through here
            // (lower_return, lower_match's arm value). `t`'s scope-exit SDrop
            // then got no `moved_fields=["0"]` and freed element 0 that the
            // returned value already owned. MEASURED 2026-08-22: `fn prod() ->
            // W { let t: (W,i64) = (W{..}, 1); return t.0; }` printed two
            // destructor lines; the byte-identical `let d: W = t.0; return d;`
            // (which goes through lower_let, not this switch) printed one, and
            // `return h.f;` on a STRUCT field printed one. Concrete carrier, no
            // enum and no generics — so this is NOT the auto-Copy root above.
            case C::TupleIndex:
                mark_moved_expr(er);
                return;
            case C::EnumLitData:
                lir_view::EEnumLitDataView{er}.each_payload(
                    [&](lir_view::ExprRef a) { mark_moved_in_expr_recursive(a); });
                return;
            case C::Call:
                lir_view::ECallView{er}.each_arg(
                    [&](lir_view::ExprRef a) { mark_moved_in_expr_recursive(a); });
                return;
            // #110 — AN INDIRECT CALL CONSUMES ITS ARGUMENTS TOO. Only the
            // direct `Call` code was walked, so `return pred(v);` with `pred:
            // fn(T) -> bool` left `v` unmarked and the payload was dropped by
            // BOTH the callee and the arm. MEASURED 2026-08-22: the generic
            // `fn isa<T>(s: Option<T>, pred: fn(T)->bool) { match s { Some(v)
            // => return pred(v), … } }` printed two destructor lines; swapping
            // the fn-POINTER for a direct generic call `eat(v)` printed one,
            // and so did binding the result first — the difference is exactly
            // this expression code. `logos.lang.option.Option::is_some_and` is
            // that body, so the stdlib combinator double-dropped its payload.
            // (A method call's by-value args are marked at their own site —
            // MEASURED one drop both concretely and through a generic body —
            // so MethodCall is deliberately NOT added here.)
            case C::FnPtrCall:
                lir_view::EFnPtrCallView{er}.each_arg(
                    [&](lir_view::ExprRef a) { mark_moved_in_expr_recursive(a); });
                return;
            case C::ClosureCall:
                lir_view::EClosureCallView{er}.each_arg(
                    [&](lir_view::ExprRef a) { mark_moved_in_expr_recursive(a); });
                return;
            case C::StructLit:
                lir_view::EStructLitView{er}.each_field(
                    [&](std::string_view, lir_view::ExprRef v) {
                        mark_moved_in_expr_recursive(v);
                    });
                return;
            case C::TupleLit:
                lir_view::ETupleLitView{er}.each_elem(
                    [&](lir_view::ExprRef a) { mark_moved_in_expr_recursive(a); });
                return;
            case C::BlockExpr:
                mark_moved_in_expr_recursive(lir_view::EBlockExprView{er}.result());
                return;
            default:
                return;
        }
    }

    // Phase-1: pattern bindings reserve their slot at BUILD time (before the
    // pat node is emitted, since define() runs after via define_bindings).
    // Build-local name→slot map; cleared at each top-level pattern build entry
    // so Or-pattern alternatives (`Some(x)|Other(x)`) share ONE slot for `x`.
    std::unordered_map<std::string, uint32_t> pat_bind_slots_;
    uint32_t pattern_build_depth_ = 0;  // 0 at top-level pattern build (clear point)
    uint32_t reserve_pat_slot(std::string_view name) {
        std::string sn(name);
        auto it = pat_bind_slots_.find(sn);
        if (it != pat_bind_slots_.end()) return it->second;  // Or-dedup
        uint32_t s = next_slot_++;
        pat_bind_slots_.emplace(std::move(sn), s);
        return s;
    }
    void clear_pat_bind_slots() { pat_bind_slots_.clear(); }

    // reuse_slot != NO_SLOT → bind reuses an already-reserved slot (pattern
    // bindings, set at build time) instead of consuming a fresh one.
    void define(std::string_view name, TypeRef t, bool is_mut = false,
                uint32_t reuse_slot = 0xFFFFFFFFu) {
        // Zone Step 4 (pin): a non-movable (location-anchored) type may never
        // occupy a by-value slot — a `let` local, a parameter, or a `match` /
        // `for` / closure / destructure binding. define() is the SINGLE registrar
        // for all of them, so this one check covers every by-value slot uniformly.
        // (The two remaining by-value positions are handled at their own choke
        // points: a by-value RETURN in sema_decl::lower_fn, and a by-value CONSUME
        // into a non-slot destination — field-write / assignment — in
        // mark_moved_expr.) The backing SEGMENT is a `[u8; N]` buffer (not anchored)
        // and pointers/refs are unflagged, so `*mut T` slots and field-wise
        // in-place construction through a pointer stay legal — the value just never
        // lives by value on the stack, where its self-relative anchor would break.
        if (t && is_non_movable_type(t))
            error(std::format(
                "cannot bind `{}`: type `{}` is location-anchored (a self-relative "
                "`#[rel_ptr]` field, or a `#[pinned]` type) and may not occupy a "
                "by-value slot — it must live behind a pointer, in place (e.g. an "
                "arena / `[u8; N]` buffer), built through a `*mut {}`)",
                std::string(name), type_str(t), type_str(t)));
        check_type_privacy_(t);
        if (!scope_.empty()) {
            auto sname = std::string(name);
            // Phase-1: fresh dense slot per binding (shadowing → new slot),
            // unless a pattern pre-reserved one at build time.
            uint32_t slot = (reuse_slot == 0xFFFFFFFFu) ? next_slot_++ : reuse_slot;
            shadow_prepare(sname, slot);
            if (!scope_.back().vars.count(sname))
                scope_.back().var_order.push_back(sname);
            scope_.back().vars[sname] = {t, is_mut, slot};
            if (!fn_mentions_opaque_ && mentions_opaque_(t)) fn_mentions_opaque_ = true;
        }
    }

    // A shadowed binding is kept under `name\x1f<slot>` with every name-keyed record of it. PROBES.md 2026-09-14p-shadowslot.
    void shadow_prepare(const std::string& sname, uint32_t slot) {
        auto& fr = scope_.back();
        auto hidden = [&](uint32_t s) { return sname + std::string(1, '\x1f') + std::to_string(s); };
        auto keep_as = [&](Frame& f, const std::string& hid) {
            auto it = f.vars.find(sname);
            VarInfo keep = it->second;
            for (auto& e : f.var_order) if (e == sname) { e = hid; break; }
            f.vars.erase(it);
            f.vars[hid] = keep;
            shadow_rekey(f, sname, hid);
        };
        if (auto old = fr.vars.find(sname); old != fr.vars.end()) {
            if (old->second.slot != slot) keep_as(fr, hidden(old->second.slot));
            return;
        }
        for (size_t i = scope_.size() - 1; i-- > 0;) {
            auto oit = scope_[i].vars.find(sname);
            if (oit == scope_[i].vars.end()) continue;
            std::string hid = hidden(oit->second.slot);
            keep_as(scope_[i], hid);
            fr.shadow_outer_renames.emplace_back(i, sname, hid);
            return;
        }
    }
    static bool shadow_is_path_of(const std::string& m, const std::string& root) {
        return m == root || (m.size() > root.size() && m[root.size()] == '.' && m.compare(0, root.size(), root) == 0);
    }
    // Re-key ONE binding's name-keyed records (move state); tools/dlog/shadow_binding_state.dl.
    void shadow_rekey(Frame& f, const std::string& from, const std::string& to) {
        auto rk = [&](const std::string& m) { return to + m.substr(from.size()); };
        auto rekey_set = [&](std::set<std::string>& st) {
            std::vector<std::string> v;
            for (auto& m : st) if (shadow_is_path_of(m, from)) v.push_back(m);
            for (auto& m : v) { st.erase(m); st.insert(rk(m)); }
        };
        rekey_set(moved_vars_);
        rekey_set(f.cond_move_static_moves);
        rekey_set(body_ever_moved_);
        std::vector<std::pair<std::string, std::string>> fl;
        for (auto& [k, v] : f.cond_move_flags) if (shadow_is_path_of(k, from)) fl.emplace_back(k, v);
        for (auto& [k, v] : fl) { f.cond_move_flags.erase(k); f.cond_move_flags[rk(k)] = v; }
    }
    // The popped inner binding's records die with its frame.
    void shadow_forget(const std::string& name) {
        auto erase_paths = [&](std::set<std::string>& st) {
            for (auto it = st.begin(); it != st.end();) it = shadow_is_path_of(*it, name) ? st.erase(it) : std::next(it);
        };
        erase_paths(moved_vars_);
        erase_paths(body_ever_moved_);
    }
    static std::string shadow_user_name(const std::string& n) {
        auto p = n.find('\x1f');
        return p == std::string::npos ? n : n.substr(0, p);
    }

    TypeRef lookup(std::string_view name) const {
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
            auto f = it->vars.find(std::string(name));
            if (f != it->vars.end()) return f->second.type;
        }
        // G156-1: package-scoped const — resolve current-package first.
        std::string ck = resolve_const_key(name);
        if (!ck.empty()) {
            auto cit = module_consts_.find(ck);
            if (cit != module_consts_.end()) return cit->second;
        }
        return nullptr;
    }

    bool is_local_binding_(std::string_view name) const {
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it)
            if (it->vars.count(std::string(name))) return true;
        return false;
    }

    // Phase-1: resolve a NAME to its current in-scope variable slot (innermost
    // wins → shadowing-correct). Returns UINT32_MAX for names that aren't a
    // local binding (module consts, unresolved/synthesized refs); such EVarRefs
    // carry no slot and downstream falls back to name-keying.
    static constexpr uint32_t NO_SLOT = 0xFFFFFFFFu;
    uint32_t lookup_slot(std::string_view name) const {
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
            auto f = it->vars.find(std::string(name));
            if (f != it->vars.end()) return f->second.slot;
        }
        return NO_SLOT;
    }

    // `name` resolves to a module `static mut` (no local or type parameter of
    // that name shadows it). Static muts live in no local scope, so
    // `lookup_is_mut` alone reports them immutable.
    bool names_static_mut(std::string_view name) const {
        if (!static_is_mut_(name)) return false;
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it)
            if (it->vars.count(std::string(name))) return false;
        return !current_type_params_.count(std::string(name));
    }

    bool lookup_is_mut(std::string_view name) const {
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
            auto f = it->vars.find(std::string(name));
            if (f != it->vars.end()) return f->second.is_mut;
        }
        return false;
    }

    // Returns true when a type acts as a pointer/reference (Ptr, Ref, or MutRef).
    static bool is_ref_like(LogosType::Kind k) noexcept {
        return k == LogosType::Kind::Ptr ||
               k == LogosType::Kind::Ref ||
               k == LogosType::Kind::MutRef;
    }

    std::string struct_name_of(std::string_view var_name);
    std::string struct_name_from_type(TypeRef t);

    // ── Module-level symbol tables ───────────────────────────────

    struct SemaFieldInfo  { std::string_view name; TypeRef type; Visibility vis; bool is_variadic = false; std::string doc; };
    // ADR 0065 W1: a schema view's one lifetime parameter, the region of the
    // Writ it reads (`S<'w>`); its field `m` is `&'w WMap<Wu6, WAny>`.
    static constexpr std::string_view kSchemaRegion = "'w";
    struct SemaStructInfo { std::vector<SemaFieldInfo> fields; std::vector<TypeParam> type_params;
                            std::vector<std::string> lifetime_params;
                            // B77: declared `where 'a: 'b` outlives pairs on the
                            // struct itself. Caller's outlives graph must satisfy
                            // these (under arg-type substitution) at construction.
                            std::vector<std::pair<std::string, std::string>> lifetime_outlives;
                            Visibility vis;  // ADR 0054 D2
                            std::string source_file;
                            std::string package;
                            std::string module_id;  // owning-module id (mangle key); empty = no module
                            bool non_exhaustive = false;  // #[non_exhaustive]
                            bool is_data_plain = true;  // false if any field is Kind::ZonedStruct
                            bool is_annotation_type = false;  // #[annotation] datatype (see StructDraft::is_annotation_type)
                            std::optional<std::string> must_use;   // `#[must_use]` / `#[must_use = "why"]`
                            DefId def;   // #438: this declaration's identity
                            bool is_tuple_struct = false;  // B-ts-01: `struct Foo(T1, T2);` — positional fields, ctor is `Foo(a, b)` and pattern is `Foo(x, y)`
                            bool no_auto_drop = false;  // `#[no_auto_drop]` — compiler emits NO auto-Drop (user drop + field drop) for this struct. ManuallyDrop<T> lang-item shape.
                            // `#[self_describing]`: a custom-DST whose tail
                            // length/metadata is recoverable in-band, so raw
                            // `*mut/*const T` is a THIN pointer (meta recovered
                            // at deref) rather than a fat DstRef. (ref-repr §6)
                            bool self_describing = false;
                            // `#[rel_ptr]`: a self-relative pointer type — stored as
                            // an 8B i64 byte-offset from the field's own address,
                            // materialized to an absolute thin ptr on load (RefRepr
                            // RelOffset). Opaque (no field access); transparent to
                            // `*Pointee` at the value level. (ref-repr §6 / zone-as-parameter)
                            bool rel_ptr = false;
                            // `#[pinned]`: a location-anchored at-rest type (e.g. the
                            // relative WAnyRel) that must NOT be moved by value —
                            // its bits are anchored to its storage slot; it is accessed
                            // in place and materialised explicitly to a movable value
                            // form. Non-movable itself (unlike #[rel_ptr], whose value
                            // form is the resolved absolute pointer). Drives the
                            // is_non_movable_type pin check. (writ minimal-container)
                            bool pinned = false;
                            // `#[zone_mut]`: a `&mut T` to this type is a FAT ref
                            // {data, zone=*mut WritZone} carrying its Writ zone, so
                            // grow methods reach the allocator from &mut self. Read
                            // `&T` stays thin. (writ-zone-mut-fat-ref §)
                            bool zone_mut = false;
                            // `#[zoned2]`: all thin pointer fields of this struct are
                            // stored SELF-RELATIVE (RelOffset i64) and materialize to
                            // absolute pointers in compute — the untagged zoned-ref
                            // case (ref-repr §6). Non-movable (can't be stack-allocated;
                            // offsets are anchored to the slot). (writ ptr foundation)
                            bool zoned2 = false;
                            // `#[borrow_carrying]`: a value type whose value may
                            // contain a borrow — an absolute Ref into an arena (e.g.
                            // WAny). The borrow checker tracks such values' ESCAPE
                            // like a reference: a method/ctor returning one ties the
                            // result to its ref receiver/arg, so returning it past
                            // the source's scope is rejected unless laundered through
                            // a holder (HeldAny). (writ WAny escape safety)
                            bool borrow_carrying = false;
                            // `#[non_null]`: this struct is a single 8-byte pointer
                            // wrapper whose pointer is GUARANTEED non-null (Box/Rc/Arc).
                            // Lets `Option<ThisStruct>` use the NullPtr niche (None =
                            // the null pointer, so the enum is pointer-sized). Opt-in
                            // soundness contract — the struct author asserts no live
                            // value holds a null pointer.
                            bool non_null = false;
                            // logos-core §6.1: this type was declared as `union NAME { … }`
                            // rather than `struct`. Layout is max-of-fields aligned to
                            // max-alignment (vs struct's sum-of-fields); every field READ
                            // requires enclosing `unsafe` (Rust soundness contract — only
                            // one field is "active" at a time and the active one is
                            // implementation-defined). Set in `collect_struct` when the
                            // dispatching item code is `UNION_DEF`.
                            bool is_union = false;
                            // logos-core 1.5: `#[repr(transparent)]` — single-field
                            // wrapper inherits its field's layout exactly
                            // (size + align + niche). Set by sema_collect when
                            // the annotation is seen; layout consumed by
                            // layout-aware passes (mlir-gen `logos_abi_byte_size`,
                            // niche optimization). Other `#[repr(...)]` modes
                            // (`C`/`packed`/`align`) are NOT covered yet —
                            // they parse-then-reject so silent drift is
                            // impossible.
                            bool repr_transparent = false;
                            // Partial-spec support: when this is a specialization,
                            // base_name is the generic template (e.g. "Map") and
                            // spec_patterns holds one entry per type-param slot
                            // (either concrete types or TypeVars for partial specs).
                            std::string base_name;
                            std::vector<TypeRef> spec_patterns;
                            std::string doc;     // outer `///` doc-comment
                            // ── ADR 0011: Writ schemas ──
                            // Declared via `schema S {…}` — a typed VIEW over a
                            // map-like Writ object (backing = WMap<Wu6,WAny> TOM).
                            // The ONLY real struct field (in `fields`) is the
                            // synthetic `m: *const WMap<Wu6,WAny>`; the user's
                            // declared sugar fields live in schema_fields/_keys and
                            // are accessed via desugared get/set (NOT struct fields).
                            bool is_schema = false;
                            uint64_t schema_type_code = 0;             // `code(expr)` value; 0 = none
                            std::vector<SemaFieldInfo> schema_fields;  // declared fields (name+type)
                            std::vector<uint8_t> schema_keys;          // parallel TOM key (0..51)
                            // ADR 0065 W2: parallel `#[default(expr)]`, the const
                            // encoded by encode_schema_default ("" = no default).
                            std::vector<std::string> schema_defaults;
                            // ADR 0065 W6: parallel `#[retired]` (1): the field is
                            // declared only to keep its code taken; never read or written.
                            std::vector<uint8_t> schema_retired;
                            // `schema enum E { V(S), … }` — closed union over schemas.
                            // The view is the same {m} struct; the concrete schema is
                            // recovered at `match` from the pointee's schema_type_code.
                            bool is_schema_enum = false;
                            std::vector<std::pair<std::string, TypeRef>> schema_variants; // variant name → concrete schema view type
                          };
    // ADR 0030 S9b row 1: a method's OWNER by identity — a nominal type's DefId
    // (struct / enum / datatype; a generic one by its template), `&` / `&mut`
    // of one, or, for an owner with no nominal (slice, dyn, primitive, tuple),
    // its shape's spelling, which carries no package.
    struct OwnerId {
        DefId       nominal;
        uint8_t     ref = 0;      // 0 by value, 1 `&`, 2 `&mut`
        std::string shape;
        explicit operator bool() const noexcept { return bool(nominal) || !shape.empty(); }
        auto operator<=>(const OwnerId&) const = default;
    };
    struct SemaFuncInfo   { std::vector<TypeRef> param_types; TypeRef ret_type;
                            OwnerId owner_id;   // S9b row 1: a method's owner; empty for a free fn
                            DefId   def;        // Q1 row 1: a free fn's OVERLOAD SET (package + name)
                            std::string method_name;   // its declared name (base_name may be trait-qualified)
                            uint64_t    reg_seq = 0;   // registration order: methods_of_ answers in it
                            TypeRef     owner_self = nullptr;   // the impl's (struct body's) Self, its parameters as type variables
                            std::vector<TypeParam> type_params; bool is_vararg = false;
                            std::string decl_key;   // ADR 0030 S9 row 1: see decl_symbols_
                            TypeRef rpit_written = nullptr;   // ADR 0041: the return type as written; ret_type holds the opaque types
                            // CP-cm-16 follow-up: full impl-target pattern (with
                            // TypeVars unsubstituted) for impl-block-derived
                            // methods on partial-spec impls
                            // (`impl<T,E> Trait for Foo<Vec<T>, E>`).
                            // finish_generic_call unifies this against the
                            // concrete receiver to bind impl-level T,E
                            // correctly instead of positional binding of
                            // type_args. Null otherwise.
                            TypeRef impl_target_pattern = nullptr;
                            // `impl … for &[T]` / `&mut [T]`: the written reference
                            // (Self is the unsized `[T]`); the probe matches its mutability.
                            TypeRef written_ref_slice = nullptr;
                            // How many of type_params are the impl's (they come
                            // first): a turbofish names the method's own.
                            uint32_t impl_tparam_count = 0;
                            std::vector<std::string> lifetime_params;  // for B-gn-09 lint
                            // B69: declared `where 'a: 'b` outlives pairs.
                            // Used by call-site cross-check: caller must
                            // satisfy callee's where-bounds under the lifetime
                            // substitution induced by arg-type matching.
                            std::vector<std::pair<std::string, std::string>> lifetime_outlives;
                            Visibility vis;  // ADR 0054 D2
                            bool is_unsafe = false;
                            // `#[target_feature(enable = "...")]`: the features a call outside
                            // `unsafe` must already have (rustc E0133).
                            std::vector<std::string> target_features;
                            // `where X: Tr<T>` on a concrete X (no parameter of
                            // this fn as the subject): checked at each call with
                            // the call's type arguments (rustc E0277).
                            std::vector<std::pair<TypeRef, TraitBound>> concrete_where;
                            bool is_extern = false;
                            // The fn's ABI as its fn-pointer type spells it (FnPtr struct_name): "" for
                            // Rust's, else "C" / "system" / ...; an extern declaration's defaults to "C".
                            std::string abi;
                            bool is_fn_macro = false;  // #[fn_macro] callee for name!(...)
                            int64_t fn_hints = 0;      // ADR 0044 D1: lir_schema::decl_keys::FnHint bits
                            bool is_token_macro = false; // #[token_macro] callee (str RAW_TEXT)
                            std::string base_name;
                            // SEPARATOR CLASS — the two facts every consumer
                            // used to re-derive from `base_name.find("__")`.
                            // A free fn may legally be named `a__b`, and a
                            // method `b` on struct `a` mangles to the SAME
                            // `a__b`; the string cannot tell them apart, and
                            // asking it produced a wrong "duplicate function"
                            // rejection of legal code (measured). Both are
                            // known at collect_fn/lower_fn — carry them.
                            std::string owner_struct;   // == struct_ctx; "" for a free fn
                            bool        is_method = false;   // the FACT, not a spelling
                            std::string signature_key;
                            std::string symbol_name;
                            std::string source_file; std::string package;
                            // UnitGraph §1.2: the compile UNIT this fn was
                            // DECLARED into — the emitter's key for a generated
                            // chunk, the file for an ordinary source fn. Never
                            // empty for a sema-lowered fn; mono clones do not
                            // inherit it (absence ⟺ derived owner).
                            std::string unit_key;
                            std::string module_id;  // owning-module id (mangle key); empty = no module
                            std::string doc;     // outer `///` doc-comment
                            // Trait-aware method mangling: the trait this
                            // method implements (`impl Trait for X`), empty for
                            // inherent impls / free fns. When two traits define
                            // the same method on the same type+signature, the
                            // colliding methods are lazily re-keyed under the
                            // trait-qualified base `<target>__<trait>__<method>`
                            // (see collided_method_bases_).
                            std::string trait_name;
                            // THE PACKAGE THE IMPL'S TRAIT WAS DECLARED IN.
                            // `trait_name` is a SPELLING: two packages may each
                            // declare `trait Drop` and both arrive here as the
                            // string "Drop". `drop_fn_for` must select the
                            // lang item BY IDENTITY, so carry the qualifier the
                            // trait registry already holds on SemaTraitInfo.
                            // Empty = inherent / free fn / trait unresolved.
                            std::string trait_package;
                            // G156-1: the impl's concrete trait type-args
                            // (`impl Trait<u64> for X` → [u64]). Two impls of the
                            // same trait name for one type at distinct args mangle
                            // their methods by these so they coexist + dispatch.
                            std::vector<TypeRef> trait_type_args;
                            // …and its lifetime arguments (`impl<'x> Mk<'x> for W<'x>` → ['x]): what a written
                            // `Mk::<'a>::m()` / `<W<'a> as Mk<'a>>::m()` binds.
                            std::vector<std::string> trait_lifetime_args;
                            // logos-core 1.1: Rust-2024 `!`-fallback for
                            // inference vars unified ONLY against Never.
                            // Discriminator: did the callee's body always
                            // diverge (panic-tail / loop {}-tail)? If yes
                            // AND a type-param is otherwise unbound at the
                            // callsite, fall back to `!`. Computed by
                            // `body_always_diverges_simple` at collect time.
                            // Distinguishes `fn f<T>() -> T { panic(); }`
                            // (T → ! via fallback) from `fn f<T>() -> T
                            // { return 0; }` (T unbound → ambiguous error).
                            bool body_always_diverges = false;
                            // ADR 0061 D1: a trait impl's `default fn` — a more specific
                            // impl may override it, so a call at a generic Self is the
                            // trait item, picked at the instance (D5).
                            bool spec_default = false;
                            // ADR 0045: installed from an archive's snapshot, whose producer
                            // already ran the collect sweeps over it. Not persisted.
                            bool from_archive = false;
                          };
    struct SemaVariantInfo{
        std::string_view name; int64_t value;
        std::vector<TypeRef> payload_types;  // empty = no payload
        // P4-pm-01: struct-shape variant `V { x: T, y: U }` — parallel
        // names array (same size as payload_types). Empty for
        // tuple-shape and unit variants. Downstream callers can detect
        // struct-shape via `!payload_field_names.empty()` and resolve
        // user-written field names → positional indices.
        std::vector<std::string> payload_field_names;
        bool is_variadic = false;                     // variadic pack payload (...T)
        bool is_struct_shape = false;                 // P4-pm-01: marker for struct-shape variants
        std::string doc;     // Phase A.2: outer `///` doc-comment
    };
    struct SemaEnumInfo   {
        std::vector<SemaVariantInfo> variants;
        Visibility vis;                      // ADR 0054 D2
        std::string package;                 // pkg this enum was declared in
        DefId def;                           // #438: this declaration's identity
        std::string module_id;               // owning-module id (mangle key); empty = no module
        std::vector<TypeParam> type_params;  // for generic enums
        std::vector<std::string> lifetime_params;  // B65: enum lifetime params
        TypeRef backing_type = nullptr;  // null = default (i32)
        bool explicit_disc = false;      // some variant states `= value`
        std::string doc;     // outer `///` doc-comment
        bool zoned2 = false; // #[zoned2]: niche enum's Ref arm self-relative at-rest (F3)
        std::optional<std::string> must_use;   // `#[must_use]` / `#[must_use = "why"]`
        bool borrow_carrying = false; // #[borrow_carrying]: a value (WAny) may hold a Ref into an arena
        bool non_exhaustive = false;  // #[non_exhaustive]
    };
    // E0107 deferred: lifetime args written to a type that declared none when
    // the reference was resolved (check_deferred_lt_arity_).
    struct DeferredLtArity {
        const SemaStructInfo* ssi; const SemaEnumInfo* esi; std::string name; size_t written;
        std::string file; uint32_t line; int64_t span; std::string ctx;
    };
    std::vector<DeferredLtArity> deferred_lt_arity_;

    // ── Trait info ───────────────────────────────────────────────
    struct SemaTraitMethodInfo {
        std::string name;
        std::vector<TypeParam> type_params;  // method-level: `fn hash<H: Hasher>(...)` has [H]
        std::vector<TypeRef> param_types;  // includes self
        TypeRef ret_type = nullptr;
        bool has_default = false;   // trait method has a default body
        bool is_unsafe = false;     // declared unsafe fn in trait
        std::vector<std::string> lifetime_params;
        std::vector<std::pair<std::string, std::string>> lifetime_outlives;  // the declaration's own `'b: 'x` clauses, header + where
        // `X: 'a`, X = Self, a trait parameter or the method's own (inline + where): a call and an impl inherit it.
        std::vector<std::pair<std::string, std::string>> tparam_outlives;
        bool has_self_receiver = false;  // first param is `self`/`&self`/`&mut self`/`self: …`
        // ADR 0064: an `#[interface]` method's parameter names (self excluded) and
        // its command schema, as the declaration wrote them: an importer describes
        // the interface from the archived trait (I5), not from the trait's AST.
        std::vector<std::string> idl_param_names;
        std::string idl_command;
        bool requires_sized_self = false;  // `where Self: Sized` → excluded from the
                                            // vtable (ignored for object-safety, P2-15)
        // §8.5: per-method where-clause bounds whose subject is a TRAIT
        // type-param (e.g. `where Item: Ord` on `fn max()` in
        // Iterator<Item>). Captured here for the per-impl default-method
        // gating in lower_target — when an impl substitutes Item with a
        // concrete type, the bound is rewritten and looked up in impls_
        // (C-OBL). A failing bound skips default synth
        // for that impl (the method is simply unavailable, matching
        // Rust's conditional-default-method semantics). Self-side bounds
        // (`where Self: Sized`) live in `requires_sized_self` above.
        struct ParamBound {
            std::string param_name;   // the trait type-param being bounded (Item)
            std::string trait_name;   // the required trait (Ord), as written
            // What `trait_name` denotes in the TRAIT's scope (resolve_bound_trait_);
            // the impls that consume this bound live in other scopes.
            std::string canonical_trait;
            std::string identity_trait;
            DefId       trait_def;
        };
        std::vector<ParamBound> where_param_bounds;
        // `where Self::Name: Bound` (the Rust shape of the gate above): the
        // associated item named, and its bound — per-impl synthesis gating.
        std::vector<std::pair<std::string, TraitBound>> self_proj_bounds;
        writ::AnyVal default_ast{};    // AST node for default method (valid when has_default)
        writ::MemHolder* default_holder = nullptr;  // zone that owns default_ast
        int64_t fn_hints = 0;   // ADR 0044 D1: the default body's hints
        std::string doc;     // Phase A.2: outer `///` doc-comment
    };
    struct SemaAssocTypeInfo {
        std::string name;              // e.g. "Item"
        std::vector<TraitBound> bounds;
        std::vector<TypeParam>  type_params;  // GAT params: type Item<T> has [T]
        TypeRef default_type = nullptr; // §3 c13: `type Item = i32;` default
        std::string doc;     // Phase A.3: outer `///` doc-comment
    };
    struct SemaAssocConstInfo {
        std::string      name;         // e.g. "MAX"
        TypeRef type = nullptr;
        bool has_default = false;      // §6 f1: `const X: i32 = 42;` default
        // T2-14: the default value's AST node (when has_default) — projected
        // into `assoc_const_impls_` for each `impl Trait for T {}` that omits
        // the const, so `T::CONST` resolves to the trait default.
        writ::AnyVal   default_value_ast;
        writ::AnyVal   type_ast;       // the written type, for a default's accessor
        std::string doc;     // Phase A.3: outer `///` doc-comment
    };
    struct SemaTraitInfo {
        std::string name;
        Visibility vis;                       // ADR 0054 D2
        std::string package;                  // pkg this trait was declared in (for B-mv-02 diag)
        std::vector<TypeParam> type_params;  // e.g. trait Into<T> has T
        std::vector<std::string> lifetime_params;
        std::vector<SemaTraitMethodInfo> methods;
        std::vector<SemaAssocTypeInfo>   assoc_types;
        std::vector<SemaAssocConstInfo>  assoc_consts;
        std::vector<TraitBound> supertraits;  // e.g. [{Display,[]}, {Into,[i32]}] for trait Foo: Display + Into<i32>
        bool is_unsafe = false;               // declared as `unsafe trait`
        bool is_auto   = false;               // declared with `auto trait`
        std::optional<std::string> must_use;   // `#[must_use]` / `#[must_use = "why"]` on the trait
        bool is_interface = false;          // ADR 0064 D3: `#[interface]`: each method is a command
        bool is_writ = false;               // trait carries #[type_code] —
                                              // Writ-tagged datatype family;
                                              // reflect::<T>() routes through
                                              // Writ path
        std::string doc;     // outer `///` doc-comment
        // Three-layer split fix: pass0 pre-registers trait NAMES (predeclared=true)
        // so collect_impl in pass2 finds them regardless of iteration order
        // between the impl's file and the trait's defining file. pass2's
        // collect_trait sees the predeclared entry and overwrites it with
        // the real body (vs treating it as a duplicate-trait error).
        bool predeclared = false;
        // #438: this trait's identity; defs_[def] is (package, name).
        DefId def;
    };
    // The associated types a `dyn Tr<..>` binds: Tr's own, then those of its supertrait
    // closure (rustc: E0191 asks every one, E0220 accepts any), each with the trait that
    // declares it and that trait's arguments in terms of the object's.
    struct DynAssocItem { const SemaTraitInfo* decl; std::vector<TypeRef> args; std::string name; };
    std::vector<DynAssocItem> dyn_assoc_items_(const SemaTraitInfo* ti, std::vector<TypeRef> args) {
        std::vector<DynAssocItem> out;
        std::vector<std::pair<const SemaTraitInfo*, std::vector<TypeRef>>> work{{ti, std::move(args)}};
        StrSet seen;
        for (size_t w = 0; w < work.size(); ++w) {
            const SemaTraitInfo* t = work[w].first;
            if (!t || !seen.insert(trait_path(*t)).second) continue;
            for (auto& at : t->assoc_types)
                if (std::none_of(out.begin(), out.end(), [&](const DynAssocItem& i) { return i.name == at.name; }))
                    out.push_back({t, work[w].second, at.name});
            SemaSubst sub;
            for (size_t i = 0; i < t->type_params.size() && i < work[w].second.size(); ++i)
                sub[t->type_params[i].name] = work[w].second[i];
            for (auto& s : t->supertraits) {
                const SemaTraitInfo* st = s.trait_def ? trait_info(s.trait_def)
                                                      : trait_by_key(s.canonical_trait.empty() ? s.trait_name : s.canonical_trait);
                std::vector<TypeRef> sa;
                for (auto a : s.type_args) sa.push_back(sub.empty() ? a : subst_type_sema(a, sub));
                work.push_back({st, std::move(sa)});
            }
        }
        return out;
    }
    struct SemaImplInfo {
        std::string trait_name;
        std::string target_type;
        bool        is_unsafe = false;        // declared as `unsafe impl`
        bool        is_negative = false;      // `impl !Trait for X {}`
        // For generic-target impls like `unsafe impl<T: Send> Send for Mutex<T>`:
        // full target pattern (TypeVars unsubstituted) + impl-level type params
        // with bounds. Both empty for non-generic impls.
        TypeRef                target_typeref = nullptr;
        std::vector<TypeParam> impl_type_params;
        // B62: trait-arg lifetimes from `impl Trait<&'a T> for X` — needed at
        // bound-check time to detect HRTB satisfaction mismatch (impl provides
        // concrete region where bound demands universal).
        std::vector<TypeRef>        trait_type_args;
        std::vector<std::string>    trait_lifetime_args;
        // B62: impl-level lifetime params from `impl<'a, T> ...`. A trait_type_arg
        // whose lifetime string is in this set is "generic" (universally quantified
        // at impl site) and can satisfy a HRTB-bound generic lifetime.
        std::vector<std::string>    impl_lifetime_params;
        // B65: outlives bounds on impl-level lifetime params, e.g.
        // `impl<'a, 'b: 'a> ...` → [("'b", "'a")].
        std::vector<std::pair<std::string, std::string>> impl_lifetime_outlives;
        std::string doc;     // outer `///` doc-comment on the impl block
        // B-mv-02: canonical (scope-resolved) registry key of the implemented
        // trait, captured at collect time when cur_package_ is the impl's own
        // package. Lets later GLOBAL passes (supertrait verification) that
        // iterate impls_ without per-impl scope resolve to the SAME trait the
        // impl actually targets, instead of whatever same-name trait holds the
        // bare slot. Empty ⇒ fall back to bare trait_name (non-colliding).
        std::string canonical_trait;
        // #438: the implemented trait, resolved in the impl's own scope.
        DefId trait_def;
        // ── A LOOKUP KEY IS NOT AN IDENTITY: THE TARGET HALF (#88) ───────
        // The impls_ key is `Trait::Target` with a BARE target, so the stdlib's
        // `Copy::TypeId` and a user package's `Drop::TypeId` land on one key.
        // `target_typeref` cannot answer: it is documented as set only for
        // GENERIC-target impls, and MEASURED 2026-08-21 it is null for every
        // plain `impl Drop for X` (the resolve has not run yet at collect time).
        // So the identity is captured HERE, at the one moment cur_package_ is
        // the impl's own package AND the local declaration registry can be
        // asked: non-empty exactly when THIS package declares a type of that
        // name, i.e. when `target` denotes a LOCAL type rather than a foreign
        // one. Empty ⇒ the target is whatever owns the bare slot, unchanged.
        std::string target_pkg;
        // ADR 0030 S9 row 3: the impl's Self as a type (a pattern over its
        // generics; a bare generic for a blanket impl), set for EVERY impl —
        // `target_typeref` is null for a plain nominal target.
        TypeRef self_type = nullptr;
        // `impl Tr for &[T]` (Logos registers it as the `[T]` impl's twin, Self
        // `[T]` for its methods): the reference Rust's Self is, for C-OBL.
        TypeRef written_ref_slice = nullptr;
        // ADR 0030 S9 row 5: the impl's associated types (`type Item = T;`, or
        // the trait's default), over its generics — the C-OBL fact's items.
        std::vector<obl::AssocItem> assoc_types;
        // The header's `where` bounds on a projection (`where I::Item: Clone`),
        // which no type parameter carries: what the impl assumes of that type.
        std::vector<std::pair<TypeRef, TraitBound>> proj_where;
        // The impl's associated constants (written or the trait's default), by
        // name: indices into impl_assoc_consts_.
        std::vector<std::pair<std::string, uint32_t>> assoc_consts;
        // ADR 0061 D1: the items the impl writes itself (fn / type / const), each
        // with whether it is `default`. An item it inherits from the trait is final.
        std::vector<std::pair<std::string, bool>> own_items;
        std::string impl_node;   // node_key_ of the impl block: the impl's identity
        std::string file;        // where the impl is written (diagnostics)
        uint32_t    line = 0;
        bool        from_binary = false;   // collected from an archive (checked at its own build)
        std::string module_id;             // the module (crate) the impl is written in
    };
    std::vector<std::pair<std::string, uint32_t>> collecting_assoc_consts_;   // collect_impl's
    std::vector<obl::AssocItem> collecting_assoc_types_;   // collect_impl's

    // Type params in scope for the function/struct currently being processed.
    // Maps type param name → TypeVar LogosType*.
    logos::compiler::StrMap<TypeRef> current_type_params_;
    // Pass-0 only: set of every bare type name (struct/datatype/enum) declared
    // across ALL modules in this emit, pre-scanned before name registration so
    // that specialization-vs-base classification (is_specialization_fn) does
    // not depend on inter-module processing order. nullptr outside pass 0.
    const logos::compiler::StrSet* pass0_decl_names_ = nullptr;
    // Set by collect_impl/lower_impl_block for `impl<T>` blocks so that
    // collect_fn/lower_fn include the impl-level type params in the function.
    std::vector<TypeParam> impl_type_params_;
    // g4/K5: `impl Trait` parameter desugar. When active (set around a
    // function's param-type resolution in collect_fn / lower_fn), resolve_type
    // turns each top-level `impl <bound>` param type into a fresh synthetic
    // generic type-param (collected in pending_impl_trait_params_) and returns
    // its TypeVar — the param is then an ordinary generic. Each site drains the
    // pending params into the function's type_params. `impl Trait` in RETURN
    // position keeps the existing ImplTrait handling (flag is false there).
    bool impl_param_desugar_active_ = false;
    std::vector<TypeParam> pending_impl_trait_params_;
    // CP-cm-16 follow-up: full impl-target pattern of the enclosing impl
    // block (set by collect_impl/lower_impl_block, cleared at block end).
    // Propagated to SemaFuncInfo::impl_target_pattern for impl methods so
    // finish_generic_call can pattern-unify against concrete receivers.
    TypeRef impl_target_typeref_ = nullptr;
    TypeRef impl_written_ref_slice_ = nullptr;   // `impl … for &[T]` / `&mut [T]`: the written reference
    // ADR 0030 S9b: the base an impl's METHODS register under (collect_impl and
    // lower_impl_block alike): the target's spelling, except that a plain
    // nominal struct (no type arguments) is spelled by concrete_struct_name —
    // the encoder every lookup composes with.
    std::string impl_method_base_(writ::TinyMapView tnode, const std::string& target, TypeRef target_resolved) {
        if (target_resolved || tnode.is_null()) return target;
        return method_owner_base_(target);
    }
    // The method-registry base of a WRITTEN nominal name (a static call's
    // `Type::`, an impl target): a non-generic struct by concrete_struct_name,
    // anything else as written. A quiet lookup — no diagnostic.
    // `impl Tr for &S` / `&mut S` (collect_impl and lower_impl_block alike): a
    // generic pointee keys by its base, a concrete one — a non-generic struct
    // included — by concrete_struct_name.
    std::string ref_impl_target_(const std::string& prefix, TypeRef pointee) {
        for (auto a : TypeRef(pointee).type_args())
            if (a && TypeRef(a).kind() == LogosType::Kind::TypeVar)
                return prefix + std::string(TypeRef(pointee).struct_name());
        return prefix + concrete_struct_name(pointee);
    }
    // `in_pkg` pins the package (a macro expansion's lang item, ADR 0030 L0)
    // instead of resolving the name from the current one.
    std::string method_owner_base_(const std::string& name, std::string_view in_pkg = {}) {
        if (name.empty() || name[0] == '$' || name.find('$') != std::string::npos) return name;
        if (!in_pkg.empty()) {
            auto it = structs_.find(type_id(in_pkg, name));
            if (it == structs_.end() || !it->second.type_params.empty()) return name;
            return concrete_struct_name(make_struct_type(name, std::string(in_pkg)));
        }
        auto [spkg, si] = lookup_qualified_<false>(structs_, name);   // no privacy check: a key, not a use
        if (!si || !si->type_params.empty()) return name;
        return concrete_struct_name(make_struct_type(name, spkg));
    }
    // Set when the upcoming collect_fn/lower_fn carries `#[no_mangle]` on
    // its annotation list. Reset to false at the end of each collect_fn /
    // lower_fn invocation so the flag never leaks across items.
    bool pending_no_mangle_ = false;
    std::vector<std::string> pending_target_features_;
    // The target features of the fn being lowered (`#[target_feature]`).
    std::vector<std::string> cur_target_features_;
    // `#[link_name = "x"]` on a foreign fn / `#[export_name = "x"]` on a defined one:
    // the symbol is x (rustc).
    std::string pending_link_name_;
    // The ABI of the extern block the item being collected sits in (collect_items).
    std::string pending_extern_block_abi_;

    // Set when the upcoming collect_fn carries `#[fn_macro]`. Reset after
    // collect_fn consumes it onto SemaFuncInfo.is_fn_macro. Function-style
    // macros `name!(...)` resolve only callees with this flag set.
    bool pending_fn_macro_ = false;
    int64_t pending_fn_hints_ = 0;   // ADR 0044 D1: `#[inline]` / `#[cold]` before the next fn
    int64_t fn_hint_of_(writ::TinyMapView ann);
    // A `deem` item's `#[inline]` / `#[cold]`, keyed `<package>$<name>`: the query fn the handler emits a round
    // later carries them (collect_fn). Read off the item, DONE or not, so every round sees them.
    StrMap<int64_t> deem_fn_hints_;
    void note_deem_attrs_(writ::TinyMapView item, const std::vector<writ::TinyMapView>& annots,
                          std::string_view sym);
    std::optional<std::string> must_use_attr_(const std::vector<writ::TinyMapView>& annots);
    std::string must_use_type_desc_(TypeRef t, std::string* why, bool plural = false);
    void check_unused_must_use_(writ::TinyMapView stmt, lir_view::ExprRef e, TypeRef t);
    // Lint levels as rustc's: `#[allow|expect|warn|deny|forbid(lint, ..)]` on an item, impl, trait, member or
    // statement, and `#![..]` in a module or block; the innermost on the site's ancestors wins, a `forbid` holds.
    // A site inside a lint attribute (a lint name) sees the attributes before it, earlier names of its own
    // attribute included.
    enum class LintLevel : uint8_t { Allow, Warn, Deny };
    std::unordered_map<const writ::MemHolder*, writ::TinyMapView> ast_roots_;   // each AST holder's module root
    // Where the level came from: a `forbid`, and whether set through a group (`warnings` too).
    // `at`: the name that set it, when an `expect`. `whole`: a site inside a lint attribute sees every attribute
    // of its node (where rustc levels unfulfilled_lint_expectations).
    struct LintSrc { bool forbid = false, group = false; writ::TinyMapView expect_at; };
    LintLevel lint_level_(std::string_view lint, LintLevel dflt, writ::TinyMapView site, LintSrc* src = nullptr,
                          bool whole = false);
    void lint_(std::string_view lint, LintLevel dflt, writ::TinyMapView site, std::string msg);
    // rustc's lint attribute checks over the non-binary ASTs (not in a metaprog round): `unknown lint` (unknown_lints), E0710, E0453 (a
    // level under a `forbid`; under a group's `forbid` the forbidden_lint_groups warning, and the level applies).
    void check_lint_attrs_(const std::vector<writ::Writ>& asts);
    void check_lint_attr_(writ::TinyMapView ann);
    // rustc's unfulfilled_lint_expectations, for the lints sema implements: an `#[expect(unused_must_use)]` no
    // diagnostic under it met. Not given after a non-lint error (rustc stops before the check), nor in a metaprog round.
    struct LintExpect { writ::MemHolder* holder; std::string file, ctx; writ::TinyMapView at; std::string name, reason; };
    std::vector<LintExpect> lint_expects_;
    std::set<std::pair<const writ::MemHolder*, int64_t>> lint_fulfilled_;   // (holder, span) of a met `expect` name
    size_t lint_errors_ = 0;
    void check_lint_expectations_();
    // rustc's KnownPanicsLint (unconditional_panic, arithmetic_overflow) over a lowered body: the source
    // node of each array index, arithmetic op and negation (by its LIR node), and the pass itself.
    std::unordered_map<const void*, writ::TinyMapView> kp_sites_;
    lir::LExprPtr kp_site_(lir::LExprPtr e, writ::TinyMapView node) {
        if (e && !cur_from_binary_ && !metaprog_mode_) kp_sites_[e.mirror()] = node;
        return e;
    }
    void known_panics_lint_(lir_view::BlockRef body);
    // dangerous_implicit_autorefs: the `*p` AST nodes over a raw pointer.
    std::unordered_set<const void*> raw_deref_nodes_;
    lir::LExprPtr raw_autoref_lint_(lir::LExprPtr e, writ::TinyMapView node);
    // Set when the upcoming collect_fn carries `#[token_macro]`. Reset
    // after collect_fn consumes it. Token-macros receive their raw
    // source text directly as a `str` arg (slice 3b of fn-macros);
    // future slice 3c lifts this to a structured TokenStream.
    bool pending_token_macro_ = false;
    // Test-harness attribute flags. Consumed by collect_fn / lower_fn; reset
    // after the function-collection consumes them.
    bool pending_is_test_      = false;
    bool pending_should_panic_ = false;
    bool pending_ignore_       = false;
    // `#[should_panic(expected = "msg")]` — TH-th-02. Empty when no expected
    // arg supplied. Consumed by collect_fn / lower_fn alongside the booleans.
    std::string pending_should_panic_expected_;
    // Outer doc-comment buffer accumulated from `///` lines preceding the
    // next real item. Cleared by each collect_* after consuming. Joined with
    // '\n'; each line has had its leading `/// ` (or `///`) stripped.
    std::string pending_doc_;
    // Phase A.3: per-module `//!` inner-doc accumulator. Reset at the start
    // of each lower_module_items / collect_module pass; finalised onto
    // LProgram.module_inner_docs at the end of lower_module_items.
    std::string module_inner_doc_;
    // Consume the accumulated outer doc-comment buffer: move it out and
    // clear the buffer so the next collect_*/lower_* call starts fresh.
    std::string take_pending_doc() {
        std::string d = std::move(pending_doc_);
        pending_doc_.clear();
        return d;
    }
    // Phase A.2: append a single `///` line (raw token text, prefix
    // included) to the supplied buffer. Strips `///` + one optional space
    // and joins with `\n`. Used by the field/variant/method/impl-item
    // iteration loops where doc-lines are interleaved with real members.
    static void append_doc_line(std::string& buf, std::string_view raw) {
        std::string_view stripped = raw.size() >= 3 ? raw.substr(3) : std::string_view{};
        if (!stripped.empty() && stripped.front() == ' ')
            stripped.remove_prefix(1);
        if (!buf.empty()) buf.push_back('\n');
        buf.append(stripped);
    }
    // Phase A.4: try to consume a doc-node (DOC_LINE_LIT or DOC_BLOCK_LIT)
    // into the supplied buffer. Returns true on consume; callers use this
    // in iteration loops where doc-nodes are interleaved with real members.
    bool try_append_doc(std::string& buf, writ::TinyMapView node) {
        int32_t c = code_of(node);
        if (c == sema_detail::la::DOC_LINE_LIT) {
            append_doc_line(buf, str_of(node.get(sema_detail::la::VALUE.code)));
            return true;
        }
        if (c == sema_detail::la::DOC_BLOCK_LIT) {
            append_doc_block(buf, str_of(node.get(sema_detail::la::VALUE.code)), 3);
            return true;
        }
        return false;
    }
    // Phase A.4: append a `/** ... */` (or `/*! ... */`) block-doc body
    // to buf. Strips the `/**` / `/*!` envelope and the trailing `*/`,
    // then for each line strips a leading run of whitespace + optional
    // `*` indent (common rust-doc shape:
    //     /** First line.
    //      *  Second line.
    //      *  Third line.
    //      */
    // becomes "First line.\nSecond line.\nThird line."). `prefix_len`
    // is 3 for both outer (`/**`) and inner (`/*!`) — caller picks.
    static void append_doc_block(std::string& buf, std::string_view raw,
                                 std::size_t prefix_len)
    {
        if (raw.size() < prefix_len + 2) return;          // need `*/`
        std::string_view body = raw.substr(prefix_len);
        if (body.size() >= 2) body.remove_suffix(2);      // drop `*/`
        // Split into lines and strip per-line leading whitespace + `*`.
        std::string_view rest = body;
        bool first = true;
        while (!rest.empty()) {
            auto nl = rest.find('\n');
            std::string_view line = (nl == std::string_view::npos)
                ? rest : rest.substr(0, nl);
            // Per-line strip: leading whitespace, then optional `*`, then
            // one optional space. Trailing whitespace untouched (caller
            // can render preformatted text if desired).
            std::size_t i = 0;
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
                ++i;
            if (i < line.size() && line[i] == '*') {
                ++i;
                if (i < line.size() && line[i] == ' ') ++i;
            }
            std::string_view stripped = line.substr(i);
            // Drop trailing whitespace.
            while (!stripped.empty() &&
                   (stripped.back() == ' ' || stripped.back() == '\t'))
                stripped.remove_suffix(1);
            // Skip empty first/last lines that arise from the envelope's
            // own newlines (`/**\n ... \n*/`).
            bool drop_empty = stripped.empty() &&
                              (first || nl == std::string_view::npos);
            if (!drop_empty) {
                if (!buf.empty()) buf.push_back('\n');
                buf.append(stripped);
            }
            first = false;
            if (nl == std::string_view::npos) break;
            rest = rest.substr(nl + 1);
        }
    }
    // Set true when the trait being collected has a `#[type_code]` annotation.
    // collect_trait reads + clears it; SemaTraitInfo.is_writ carries the
    // result through to reflect::<T>() dispatch.
    bool pending_trait_is_writ_ = false;
    bool pending_trait_is_interface_ = false;   // ADR 0064: `#[interface]` on the trait being collected
    // ADR 0064 I1: a method of an `#[interface]` trait, as declared; judged once
    // every declaration is collected (check_interfaces_), keyed trait::method
    // (collect_trait runs more than once per trait).
    struct IdlMethod {
        std::string trait, method, file, ctx;
        uint32_t line = 0; int64_t span = 0;
        bool has_receiver = false, has_default = false;
        TypeRef receiver = nullptr;
        std::vector<std::string> param_names;   // after the receiver
        std::vector<TypeRef> param_types;       // after the receiver
        TypeRef ret_type = nullptr;
        std::vector<std::string> lifetime_params;
        std::string command;                    // `#[command(S)]`: S as written
        std::string package;
        uint32_t order = 0;                     // declaration order (the map is by name)
        std::vector<TypeParam> type_params;     // the method's own
    };
    std::map<std::string, IdlMethod> idl_methods_;
    void check_interfaces_();
    // ADR 0064 I3: each interface as judged (by `pkg::Trait`), its methods in
    // declaration order, for the description of the exports.
    struct IdlIface {
        std::string pkg, name;
        std::vector<std::string> type_params;
        struct Method {
            std::string name;
            std::vector<std::string> type_params;
            std::vector<std::pair<std::string, TypeRef>> params;
            TypeRef ret = nullptr;
            std::string command_pkg, command;   // the schema
        };
        std::vector<Method> methods;
    };
    std::map<std::string, IdlIface> idl_ifaces_;
    struct IdlExportReq { std::string iface; std::vector<TypeRef> args; uint32_t line = 0; std::string file; };
    std::vector<IdlExportReq> idl_exports_;
    std::set<std::string> idl_schema_seen_;   // ADR 0064 I4: the description's schemas, by display name
    void describe_idl_exports_(lir::LProgram& prog);
    bool is_lang_struct_(TypeRef t, const LangItem* li);
    std::optional<std::string> pending_trait_must_use_;
    // Mangled name of the currently-being-lowered fn. Used by make_drop_stmt
    // to skip auto-drop on the `self` parameter of a Drop fn (would be
    // infinite self-recursion).
    std::string current_fn_mangled_;

    // Re-export graph: pkg_reexports_["a.b"] = ["x.y", "z"] means `pub use x.y; pub use z;`
    // is declared in package a.b. Used by find_* helpers for transitive import resolution.
    logos::compiler::StrMap<std::vector<Reexport>> pkg_reexports_;
    // `pub use pkg.Enum.{V, …};` — a package's re-exported variants: the bare
    // variant name → the enum's path (`pkg::Enum`).
    logos::compiler::StrMap<StrMap<std::string>> pub_variant_aliases_;
    // `pub use pkg.Item [as A];` — a package's re-exported items: A (or Item)
    // → (package, item). A module importing the package binds A as if it
    // had imported the item itself; `pkg.A` names it too.
    logos::compiler::StrMap<StrMap<Reexport>> pub_item_aliases_;
    const Reexport* pub_item_alias_(std::string_view pkg, std::string_view name) const {
        auto pit = pub_item_aliases_.find(pkg);
        if (pit == pub_item_aliases_.end()) return nullptr;
        auto it = pit->second.find(name);
        return it == pit->second.end() || !reexport_here_(pkg, it->second) ? nullptr : &it->second;
    }
    // `pkg` re-exports `name`, restricted to a scope this package is not in.
    bool reexport_denied_(std::string_view pkg, std::string_view name) const {
        auto pit = pub_item_aliases_.find(pkg);
        auto it = pit == pub_item_aliases_.end() ? decltype(pit->second.end()){} : pit->second.find(name);
        return pit != pub_item_aliases_.end() && it != pit->second.end() && !reexport_here_(pkg, it->second);
    }
    // A re-export declared in `owner` reaches this package (ADR 0054 D4).
    bool reexport_here_(std::string_view owner, const Reexport& r) const {
        return r.vis.is_public || is_accessible_from(r.vis, pkg_module_(owner), cur_package_, cur_module_id_);
    }

    // #438: nominal types by identity. A struct, a Writ datatype and an enum
    // share Rust's TYPE namespace, so one (package, name) is one DefId whichever
    // registry holds the record.
    std::map<DefId, SemaStructInfo>           structs_;
    std::map<DefId, SemaStructInfo>           datatypes_;  // Writ datatypes
    // Explicit type_code from #[type_code=N] annotations; populated in lower_module_items.
    logos::compiler::StrMap<uint64_t>         explicit_type_codes_;
    // concrete_name (e.g. "Pair__i32") → SemaStructInfo for explicit specializations.
    logos::compiler::StrMap<SemaStructInfo>   struct_specs_sema_;
    // True when ANY (partial) specialization is registered for this struct
    // base name — a spec may govern instantiations the base's params would
    // reject (unsized args at a slice-pattern position), so gates that
    // consult the base's type_params relax when this holds.
    // Identity of each struct name's FIRST declaration (pass-0), so the
    // bounded-pattern spec rule in is_specialization_struct can tell "the
    // base decl revisited in a later pass" (its own bounds are ordinary
    // param bounds) from "a genuine SECOND decl" (a bound-discriminated
    // specialization).
    logos::compiler::StrMap<writ::TinyMapView> first_struct_decl_;
    bool struct_has_specs(std::string_view base_name) const {
        for (auto& [k, info] : struct_specs_sema_)
            if (info.base_name == base_name) return true;
        return false;
    }
    // Any spec of this struct discriminated by pattern-var BOUNDS?
    // (Symbol disambiguation for same-signature impl methods keys off this.)
    bool struct_has_bounded_spec(std::string_view base_name) const {
        for (auto& [k, info] : struct_specs_sema_) {
            if (info.base_name != base_name) continue;
            for (auto& tp : info.type_params)
                if (!tp.bounds.empty()) return true;
        }
        return false;
    }
    // NAME-ONLY bound reader for spec patterns: TRAIT_BOUND names per
    // TYPE_PARAM, relaxed (`?Trait`) markers dropped, NO type resolution —
    // spec patterns may carry parametrized bounds whose args (assoc types
    // etc.) can't resolve in this context; the bound-spec gate only needs
    // trait names.
    std::vector<TypeParam> read_spec_pattern_bounds(writ::TinyMapView node) {
        std::vector<TypeParam> out;
        if (!node.has_key(sema_detail::la::TYPE_PARAMS)) return out;
        writ::AnyVal tpav = node.get(sema_detail::la::TYPE_PARAMS.code);
        if (tpav.is_null()) return out;
        auto tplist = map_of(tpav);
        if (!tplist.has_key(sema_detail::la::ITEMS)) return out;
        auto items = arr_of(tplist.get(sema_detail::la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto n = map_of(items.get(i));
            if (code_of(n) != sema_detail::la::TYPE_PARAM) continue;
            TypeParam tp;
            tp.name = std::string(str_of(n.get(sema_detail::la::NAME.code)));
            if (n.has_key(sema_detail::la::ITEMS)) {
                auto bs = arr_of(n.get(sema_detail::la::ITEMS.code));
                for (uint64_t b = 0; b < bs.size(); ++b) {
                    auto bn = map_of(bs.get(b));
                    if (code_of(bn) != sema_detail::la::TRAIT_BOUND) continue;
                    writ::AnyVal rv = bn.get(sema_detail::la::RELAXED.code);
                    if (!rv.is_null() && rv.is_value() &&
                        rv.as_value<uint8_t>() != 0) continue;
                    TraitBound tb;
                    tb.trait_name = trait_slot_name_(bn);
                    resolve_bound_trait_(tb);
                    tp.bounds.push_back(std::move(tb));
                }
            }
            out.push_back(std::move(tp));
        }
        return out;
    }
    std::map<DefId, SemaEnumInfo>             enums_;
    LazyFnMap<SemaFuncInfo>                   funcs_;
    // base name -> concrete overload symbols stored in funcs_.
    logos::compiler::StrMap<std::vector<std::string>> func_overloads_;
    // symbol_name -> generic function info.
    LazyFnMap<SemaFuncInfo>                   generic_funcs_;
    // base name -> generic overload symbols stored in generic_funcs_.
    logos::compiler::StrMap<std::vector<std::string>> generic_overloads_;
    // Trait-aware method mangling: the plain bases `<target>__<method>` on
    // which collect_fn met a collision; every later trait method on one is
    // filed under its trait-qualified base `<target>__<trait>__<method>`.
    logos::compiler::StrSet collided_method_bases_;
    // Generic type alias entry: non-generic aliases have type_params empty.
    struct TypeAliasEntry {
        TypeRef         type;
        std::vector<TypeParam>   type_params;
        std::vector<std::string> lifetime_params;  // e.g. ["'z"] for type Foo<'z, T> = ...
        std::string     package;  // B-mv-02: owning package for cross-pkg coexistence
        Visibility      vis{true, {}};  // ADR 0054 D3
        DefId           def;      // ADR 0030 Q1 row 1: the alias's identity
        // ADR 0021 Phase 4a: RHS AST, retained for GENERIC aliases only. When
        // the RHS instantiates a generic const (`type PMap<K,V> =
        // CtrClass<PMapCfg<K,V>>`), decl-time resolution erases the
        // typevars into one WStaticLit hash (typevar NAMES get hashed) — every
        // instantiation would share it. Use sites therefore RE-RESOLVE the
        // saved RHS under the concrete bindings (exactly the generic-const
        // mechanism), yielding a fresh per-instantiation identity. Gated at
        // use time on the RHS actually mentioning a generic const.
        writ::TinyMapView rhs_node{};
        writ::MemHolder*  holder = nullptr;   // module-of-decl holder
    };

    // Lifetime substitution map: "'z" → "'a"  (name → name, erased at codegen).
    using SemaLifetimeSubst = logos::compiler::StrMap<std::string>;
    logos::compiler::StrMap<TypeAliasEntry> type_aliases_;
    // B-mv-02 probe order (cur_package_ :: name, bare, wildcard imports), once.
    // Bare-first hands a FOREIGN same-name alias to the reader — PROBES.md 2026-09-11i.
    // ADR 0054 D3: a path or a named import reaches an inaccessible alias and
    // reports it; a glob does not import it.
    auto alias_find(std::string_view name) {
        auto named = [&](auto it) {
            if (it != type_aliases_.end() && it->second.package != cur_package_)
                check_pub_access(it->second.vis, it->second.package, name);
            return it;
        };
        if (const std::string* ppkg = pinned_type_pkg_(name)) {
            auto it = type_aliases_.find(sema_key(*ppkg, name));   // else the bare slot, if its owner's
            if (it == type_aliases_.end() && (it = type_aliases_.find(name)) != type_aliases_.end() &&
                it->second.package != *ppkg)
                it = type_aliases_.end();
            return named(it);
        }
        if (!cur_package_.empty()) {
            auto it = type_aliases_.find(sema_key(cur_package_, name));
            if (it != type_aliases_.end()) return it;
        }
        if (auto ait = cur_imports_.item_aliases.find(std::string(name));
            ait != cur_imports_.item_aliases.end())
            return named(type_aliases_.find(sema_key(ait->second.first, ait->second.second)));
        auto globbed = [&](auto it) { return it != type_aliases_.end() && item_visible_(it->second.vis, it->second.package); };
        auto it = type_aliases_.find(name);
        if (globbed(it) && alias_owner_visible_(it->second.package)) return it;
        for (auto& pkg : cur_imports_.wildcard_packages) {
            auto qit = type_aliases_.find(sema_key(pkg, name));
            if (globbed(qit)) return qit;
        }
        return type_aliases_.end();
    }
    // The bare alias slot holds the FIRST alias of that name from ANY package;
    // it answers only where its owner is visible — this package or an import.
    // A user crate's `type T = i64;` is not in scope inside a stdlib body (it
    // used to replace `swap<T>`'s own `T`, and made the declaration look like a
    // specialisation), as in Rust.
    bool alias_owner_visible_(const std::string& owner) const {
        if (owner.empty() || owner == cur_package_) return true;
        for (auto& pkg : cur_imports_.wildcard_packages)
            if (pkg == owner) return true;
        return false;
    }
    // G156-1: package-scoped consts (Rust parity). module_consts_ /
    // module_const_values_ are keyed by the PACKAGE-QUALIFIED key
    // sema_key(pkg, name) so two `pub const FOO` in different packages coexist.
    // Resolution of a bare `FOO` is by scope (resolve_const_key). const_pkg_of_
    // maps a bare const name → a package declaring it (the "is it a const
    // anywhere" question).
    logos::compiler::StrMap<TypeRef> module_consts_;
    // P4-pm-06: AST node of each module-const initializer, retained so
    // `match x { CONST => … }` can ctfe-eval CONST and lower as a value
    // pattern (PAT_INT/PAT_BOOL/PAT_CHAR) instead of silently binding
    // the scrutinee to a fresh local named CONST.
    logos::compiler::StrMap<writ::TinyMapView> module_const_values_;
    std::unordered_map<std::string, std::string> const_pkg_of_;   // bare name → a pkg

    void const_index_add(std::string_view pkg, std::string_view name) {
        const_pkg_of_.emplace(std::string(name), std::string(pkg));
    }
    // Resolve a bare const name to its package-qualified map key: this package,
    // a `use p.C;`, the one import supplying it, the root. Empty ⇒ not a const
    // in scope, or ambiguous.
    std::string resolve_const_key(std::string_view name) const {
        // An identity `pkg::C` the lowering already resolved.
        if (name.find("::") != std::string_view::npos)
            return module_consts_.count(std::string(name)) ? std::string(name) : std::string{};
        // A block-local const of an enclosing body (`<outer>$N`) is the nearer item.
        if (std::string li = local_fn_item_(name); !li.empty())
            if (std::string lq = sema_key(cur_package_, li); module_consts_.count(lq)) return lq;
        std::string q = sema_key(cur_package_, name);
        if (module_consts_.count(q)) return q;
        // `use pkg.C;` names that package's const (an explicit import settles a
        // name several packages declare).
        if (auto vit = cur_imports_.value_aliases.find(std::string(name));
            vit != cur_imports_.value_aliases.end() && vit->second.item == name)
            if (std::string k = sema_key(vit->second.pkg, name);
                module_consts_.count(k) && value_item_visible_(vit->second.pkg, name)) return k;
        auto [k, n] = glob_const_(name);
        if (n == 1) return k;
        return n == 0 && module_consts_.count(std::string(name)) ? std::string(name) : std::string{};
    }
    // In scope or not at all (Q1 row 4): the consts of the imported packages
    // (and their re-exports) visible here (D4, V11), as {key, how many}.
    std::pair<std::string, int> glob_const_(std::string_view name) const {
        std::string hit;
        int n = 0;
        for (const auto& pkg : effective_import_pkgs())
            if (std::string k = sema_key(pkg, name); !pkg.empty() && pkg != cur_package_ && k != hit &&
                                                    module_consts_.count(k) && value_item_visible_(pkg, name))
                hit = k, ++n;
        return {hit, n};
    }
    // True iff a bare use of `name` is ambiguous here: two imports supply it
    // and neither this package nor a `use p.C;` settles it (rustc E0659).
    bool const_name_ambiguous_here(std::string_view name) const {
        return resolve_const_key(name).empty() && glob_const_(name).second > 1;
    }
    // Resolve a bare const name to its value-initializer AST (current package
    // first). Null view ⇒ not found / ambiguous.
    writ::TinyMapView resolve_const_value(std::string_view name) const {
        std::string k = resolve_const_key(name);
        if (k.empty()) return {};
        auto it = module_const_values_.find(k);
        return it != module_const_values_.end() ? it->second : writ::TinyMapView{};
    }
    // §6.2: names of `static mut` items declared in this module —
    // var-reads and place-assigns require an enclosing `unsafe` block
    // per Rust spec `items.static.mut.safety`. Populated by
    // `collect_const` when the routing layer sees a STATIC_DEF code.
    std::unordered_set<std::string> module_static_muts_;

    // §6.2 statics (S25): ALL `static [mut]` items of this module, name →
    // link symbol ("<pkg>$<NAME>"; extern-block decls keep the bare name).
    // Reads lower as Deref(VarRef("__static_addr:<sym>", *T)) and writes as
    // SDerefWrite through the same address expr, so the whole class rides
    // the canonical place machinery; mlir-gen's only special case is the
    // "__static_addr:" prefix → llvm.mlir.addressof of the global.
    logos::compiler::StrMap<std::string> module_statics_;

    // True iff `name` is a module static NOT shadowed by a local binding or
    // a type/const-generic param (mirrors the module_static_muts_ S18 rule).
    // ── ONE NAME FOR "DOES NAMING THIS STATIC HERE REQUIRE `unsafe`" ────────
    // `lower_var_ref` (a READ) and `lower_place_assign` (a WRITE) each asked
    // this and each carried its own copy of the three exemptions — module-scope
    // shadowing, const-generic name pollution (§6.2 S18), and extern-vs-`mut`.
    // The two BORROW paths (`&S` / `&mut S`) route around `lower_var_ref`
    // entirely, so they asked it NOWHERE and a `&mut` of a mutable static —
    // strictly stronger than either a read or a write — was admitted outside
    // `unsafe` while both weaker forms refused. This predicate is that question
    // asked once; the callers supply only the NOUN for the diagnostic.
    // `is_extern` distinguishes the two upstream rules
    // (items.extern.static vs items.static.mut.safety).
    bool static_access_needs_unsafe(std::string_view name, bool& is_extern) const {
        std::string n(name);
        const bool ext = static_is_extern_(n);
        if (!ext && !static_is_mut_(n)) return false;
        // Shadowed by a LOCAL in any frame: the name denotes the binding, not
        // the global. A SET OF STRINGS CANNOT SAY WHICH BINDING A NAME DENOTES.
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it)
            if (it->vars.count(n)) return false;
        // Const-generic parameters share the name namespace with statics.
        if (current_type_params_.count(n)) return false;
        is_extern = ext;
        return true;
    }


    // A const or static of `pkg` is visible here (Rust E0603): the root, this
    // package, or its visibility admits this package (ADR 0054 D2).
    bool value_item_visible_(std::string_view pkg, std::string_view name) const {
        if (pkg.empty() || pkg == cur_package_) return true;
        DefId d = defs_.find(DefNs::Value, pkg, name);
        return !d || is_accessible_from(defs_[d].vis, pkg_module_(pkg), cur_package_, cur_module_id_);
    }
    // Statics are filed by identity `pkg::NAME`, as consts are (a static is
    // also a const entry); a written name resolves as a const name does —
    // in scope (this package, the root, an import) and visible, or not at all.
    std::string static_key_(std::string_view name) const {
        std::string k = resolve_const_key(name);
        return !k.empty() && module_statics_.count(k) ? k : std::string{};
    }
    bool static_is_mut_(std::string_view name) const {
        std::string k = static_key_(name);
        return !k.empty() && module_static_muts_.count(k);
    }
    bool static_is_extern_(std::string_view name) const {
        std::string k = static_key_(name);
        return !k.empty() && module_extern_statics_.count(k);
    }
    bool is_module_static_unshadowed(std::string_view name) const {
        if (static_key_(name).empty()) return false;
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it)
            if (it->vars.count(std::string(name))) return false;
        if (current_type_params_.count(std::string(name))) return false;
        return true;
    }

    // The address-expr name for a static: "__static_addr:<sym>".
    std::string static_addr_name(std::string_view name) const {
        auto it = module_statics_.find(static_key_(name));
        return "__static_addr:" + (it != module_statics_.end()
                                       ? it->second : std::string(name));
    }

    // §6.1: transient flag set by `lower_place_assign` (and similar
    // write-path lowerings) before calling `lower_expr` on the LHS
    // place. `lower_field_read` consults it to skip the union-field
    // unsafe gate for WRITES — Rust spec writes to union fields are
    // safe (`items.union.fields.write-safety`), only READS need
    // `unsafe` (`items.union.fields.read-safety`). The flag is
    // RAII-restored at the end of each write-path lowering.
    bool in_place_write_lhs_ = false;

    // The field auto-deref step in `lower_field_read` must cross a user
    // `Deref` impl MUTABLY when the field is being borrowed mutably —
    // `&mut b.f` on a `Box<S>` is `&mut (*b).f` and `*b` there is
    // `b.deref_mut()`. The method sibling asks the same question with
    // `target_method_wants_mut_self`; a field has no method to ask about, so
    // the use context has to be carried in. The same channel answers the same
    // question for an EXPLICIT deref: a `match *b { … ref mut y … }` scrutinee
    // (see `arms_bind_ref_mut`).
    // SET at every mutable-use position through `lower_mut_place` (the LHS of
    // `=` / `op=`, the operand of `&mut`, a deref-write) and by the match
    // scrutinee; CONSUMED and cleared by each place projection (`lower_deref`,
    // `lower_field_read`, `lower_index_read`, TUPLE_INDEX), which re-arm it
    // for a base that is itself a place node (`is_place_node`) so `&mut **bb`
    // / `(*b).f = v` / `*v[i] = v` step mutably at every level. Every other
    // position lowers with it FALSE — an over-eager mutable step would refuse
    // `&mut f(a.b)` for a non-`mut` `a`. A `Deref`-only / `Index`-only step
    // under it is REFUSED (`refuse_deref_only`), never degraded to the shared one.
    bool mut_place_ctx_ = false;
    // The shared twin, SET through `lower_shared_place` at a place READ by reference (the operand of `&`,
    // a method receiver, an index base) and carried down a field chain: a custom DST's unsized tail read
    // there is borrowed shared even through `&mut` — only a bare `p.t` value keeps the receiver's `&mut`.
    bool shared_place_ctx_ = false;

    // B-ts-01: synth tuple-struct field names "0", "1", … interned in
    // a long-lived list of unique_ptrs so SemaFieldInfo::name (a
    // `string_view`) stays valid for the lifetime of `structs_`.
    // unique_ptr ensures the underlying std::string never moves on
    // pool growth (vector reallocations would invalidate views).
    std::vector<std::unique_ptr<std::string>> synth_field_name_pool_;
    std::string_view intern_synth_field_name(size_t i) {
        while (synth_field_name_pool_.size() <= i)
            synth_field_name_pool_.push_back(
                std::make_unique<std::string>(std::to_string(synth_field_name_pool_.size())));
        return *synth_field_name_pool_[i];
    }

    // Generic compile-time consts: `pub const X<T1, T2, …>: WritStatic =
    // @{ … <type:T1> … };`. Stores the templated value-AST node + type-params
    // declaration. At each use-site `X<concrete1, concrete2>` sema pushes the
    // type-args into current_type_params_ and re-resolves the value-AST under
    // that scope — slot lookups (`<type:T1>` WRIT_TYPE_LIT) hit the bound
    // type, and the FNV hash of the AST walk substitutes the TypeVar name
    // for the concrete type's str representation, yielding a fresh
    // per-instantiation WStaticLit identity.
    struct GenericConstEntry {
        std::vector<TypeParam>  type_params;
        writ::TinyMapView     value_node;   // AST of the RHS writ_lit
        writ::MemHolder*      holder = nullptr;  // module-of-decl holder
    };
    logos::compiler::StrMap<GenericConstEntry> generic_consts_;
    // A Writ document is a TEMPLATE when a `<type:T>` slot still holds an open
    // parameter: `@{ "key": <type:K>, "value": <type:V> }` under generic K/V.
    // Such a document has CONTENT but no VALUE — and everything downstream of
    // a config doc keys on its content HASH, so hashing one anyway mints a
    // perfectly well-formed identity for a configuration that does not exist.
    // (Measured before this existed: `typeof(Map::<K, V>)` generated a family
    // for the literal type name "K" and died as `unknown type '<error>'`.)
    // hash → the open parameter names, in document order, for the diagnostic.
    std::unordered_map<uint64_t, std::string> parametric_wstatic_;
    // Hashes already reported as templates — one diagnostic per document, not
    // one per use site.
    std::unordered_set<uint64_t> parametric_reported_;
    // #438: traits by identity. A trait is found by its DefId, by its path
    // (`pkg::Name`, or `Name` for a package-less file's), or by resolving a
    // written name in the current scope (resolve_trait); never by a bare
    // spelling from anywhere.
    std::map<DefId, SemaTraitInfo>            traits_;
    // #438: every declaration's identity. Moves with the SemaCache snapshot, so
    // ids recorded on cached records stay valid across metaprog rounds.
    // mutable: interning is idempotent and only ever adds, so a const query may
    // mint the identity of a name it is asked about.
    mutable DefTable defs_;
    // Mints (or finds) the DefId of a trait record and stamps it.
    DefId stamp_trait_def_(SemaTraitInfo& info) {
        info.def = defs_.intern(DefKind::Trait, info.package, info.name);
        return info.def;
    }
    // The trait record of a DefId. The registry still stores a trait under its
    // bare name when it owns the bare slot and under `pkg::Name` otherwise; the
    // record whose own (package, name) matches is the one.
    SemaTraitInfo* trait_info(DefId id) {
        auto it = traits_.find(id);
        return it == traits_.end() ? nullptr : &it->second;
    }
    const SemaTraitInfo* trait_info(DefId id) const {
        auto it = traits_.find(id);
        return it == traits_.end() ? nullptr : &it->second;
    }
    // Resolves a bound's written trait name in the current scope and records
    // what it denotes: the registry key, the impl-registry identity and the
    // DefId. Every TraitBound whose name was written in this scope goes through
    // here, so later passes never re-resolve the spelling in another scope.
    void resolve_bound_trait_(TraitBound& tb) {
        if (tb.trait_name.empty()) return;
        refuse_ambiguous_trait_(tb.trait_name);
        tb.trait_name = dealias_trait_name_(tb.trait_name);
        tb.unresolved_in_scope = !resolve_trait(tb.trait_name);
        tb.canonical_trait = canonical_trait_name(tb.trait_name);
        tb.identity_trait  = impl_key_trait(tb.canonical_trait);
        tb.trait_def       = trait_def_of_key(tb.canonical_trait);
    }
    // The package of the lang-item TRAIT named `name` (ADR 0030 L0): a probe
    // spelled in C++ ("Drop", "Copy", the auto markers) reaches the stdlib
    // trait bound by `#[lang]`, never a user's homonym.
    std::string_view lang_trait_package(std::string_view name) const noexcept {
        for (auto& [lang, li] : lang_items_)
            if (li.target == AttrTarget::Trait && li.name == name) return li.package;
        return {};
    }
    // The trait a key names. A PATH (`pkg::Name`) names it outright — that is
    // what canonical_trait / identity_trait / the L-IR identity fields hold. A
    // BARE name reaches a trait only when the answer cannot be in doubt: the
    // root package's, a lang item's, or the single trait of that name in the
    // whole compilation. Two same-named traits and a bare key ⇒ no answer, and
    // the caller must ask by identity.
    DefId trait_def_of_key(std::string_view path) const {
        auto p = path.rfind("::");
        if (p != std::string_view::npos) {
            DefId id = defs_.find(DefNs::Type, path.substr(0, p), path.substr(p + 2));
            return traits_.count(id) ? id : DefId{};
        }
        if (DefId id = defs_.find(DefNs::Type, {}, path); traits_.count(id)) return id;
        if (auto pkg = lang_trait_package(path); !pkg.empty())
            if (DefId id = defs_.find(DefNs::Type, pkg, path); traits_.count(id)) return id;
        DefId only{};
        for (auto& [id, ti] : traits_) {
            if (ti.name != path) continue;
            if (only) return {};        // ambiguous: ask by identity
            only = id;
        }
        return only;
    }
    SemaTraitInfo* trait_by_key(std::string_view path) { return trait_info(trait_def_of_key(path)); }
    // #438: the identity of a nominal type. `type_id` only LOOKS UP (empty when
    // nothing of that path was ever declared); `intern_type` mints on first
    // sight, for a registration.
    DefId type_id(std::string_view pkg, std::string_view name) const {
        return defs_.find(DefNs::Type, pkg, name);
    }
    DefId intern_type(DefKind kind, std::string_view pkg, std::string_view name) {
        return defs_.intern(kind, pkg, name);
    }
    const SemaTraitInfo* trait_by_key(std::string_view path) const { return trait_info(trait_def_of_key(path)); }
    std::string trait_path(const SemaTraitInfo& ti) const { return defs_.path(ti.def); }
    // Always-on: the DefTable and the string registry agree. Every trait record
    // has an id naming its own (package, name), and every impl whose trait
    // resolved names the same trait by id as by its canonical key.
    void check_trait_def_identity();
    // Q1 row 1, always-on: every free fn's DefId names its own (package, name).
    void check_value_def_identity();
    // Q1 row 1: intern a value item (fn / const / static) or an alias; a name
    // already defined in that namespace of the package as ANOTHER kind is
    // E0428, as in Rust (a fn's overloads are one kind, one entity).
    DefId intern_item_(DefKind kind, std::string_view name, uint32_t line) {
        DefId have = defs_.find(def_ns(kind), cur_package_, name);
        if (have && defs_[have].kind != kind) {
            const auto saved = node_line_;
            node_line_ = line;
            error(std::format("the name `{}` is defined multiple times (E0428)", name));
            node_line_ = saved;
            return have;
        }
        return defs_.intern(kind, cur_package_, name);
    }
    // The identity to file an impl of `key` (a path, a written name resolved in
    // scope, or a compiler-spelled lang item) under.
    DefId impl_trait_id(std::string_view trait_key) const {
        if (trait_key.empty()) return {};
        if (DefId id = trait_def_of_key(trait_key)) return id;
        if (auto* ti = resolve_trait(trait_key)) return ti->def;
        // Nothing declares it: an identity of its own, so two undeclared names
        // stay apart. The root namespace, because a builtin marker belongs to no
        // package.
        auto seg = trait_last_seg(trait_key);
        return defs_.intern(DefKind::Trait, {}, seg);
    }
    // The target is filed by its owner base (ADR 0030 S9b, impl_method_base_):
    // a bare non-generic struct name asked here is normalized the same way.
    ImplKey impl_key(std::string_view trait_key, std::string_view target) const {
        return ImplKey{impl_trait_id(trait_key),
                       const_cast<SemaChecker*>(this)->method_owner_base_(std::string(target))};
    }
    bool has_impl(std::string_view trait_key, std::string_view target) const {
        return impls_.count(impl_key(trait_key, target)) != 0;
    }
    SemaImplInfo* find_impl(std::string_view trait_key, std::string_view target) {
        auto it = impls_.find(impl_key(trait_key, target));
        return it == impls_.end() ? nullptr : &it->second;
    }
    // ADR 0030 S9b row 1: the owner identity of a type, and the METHOD INDEX —
    // (owner, method name) -> the registry keys (funcs_ / generic_funcs_) of the
    // methods declared on that owner. A cache over the registries, so it
    // follows their snapshots and package erasure: appended on registration,
    // rebuilt in full when the registries were replaced.
    OwnerId owner_id_of_(TypeRef t) const {
        using K = LogosType::Kind;
        OwnerId o;
        if (!t) return o;
        TypeRef b = t;
        if (b.kind() == K::Ref || b.kind() == K::MutRef) {
            o.ref = b.kind() == K::Ref ? 1 : 2;
            b = b.pointee();
            if (!b) return {};
        }
        const auto k = b.kind();
        if (k == K::Struct || k == K::ZonedStruct) o.nominal = type_id(b.pkg_name(), b.struct_name());
        else if (k == K::Enum)                     o.nominal = type_id(b.pkg_name(), b.enum_name());
        if (!o.nominal) o.shape = shape_head_(b);
        return o;
    }
    // A non-nominal owner by its type CONSTRUCTOR, not its arguments: `impl<T>
    // Tr for [T]` and a `[i64]` receiver meet at `[]`; `impl<T> Tr for &T`
    // owns `&_`. The arguments are the candidates' business (unification).
    static std::string shape_head_(TypeRef b) {
        using K = LogosType::Kind;
        switch (b.kind()) {
        case K::TypeVar:                         return "_";
        case K::UnsizedSlice:                    return "[]";
        case K::Array:                           return "[;]";
        case K::Tuple:                           return "(" + std::to_string(b.tuple_elems().size()) + ")";
        case K::UnsizedDyn:                      return "dyn " + std::string(b.trait_name());
        case K::Ptr:                             return b.mut_ptr() ? "*mut" : "*const";
        default:                                 return type_str_regions_erased(b);
        }
    }
    struct MethodRef { std::string key; bool generic = false; };
    // ADR 0045 R5l: an archive's functions are read on demand; what a sweep of
    // the registries would index is in the archive's indexes, by these names.
    static std::string method_index_name_(const OwnerId& o, std::string_view m) {
        return std::format("{:016x}{}{}\x1f{}", o.nominal.v, int(o.ref), o.shape, m);
    }
    static bool unsafe_fn_(const SemaFuncInfo& fi) { return fi.is_unsafe || !fi.target_features.empty(); }
    static bool raw_self_fn_(const SemaFuncInfo& fi) {
        return fi.is_method && !fi.param_types.empty() && fi.param_types[0] &&
               TypeRef(fi.param_types[0]).kind() == LogosType::Kind::Ptr;
    }
    // (generic, key) of what an archive's index `kind` names `name`.
    std::vector<std::pair<bool, std::string>> archive_index_(char kind, std::string_view name) const {
        std::vector<std::pair<bool, std::string>> r;
        if (auto* s = funcs_.source()) s->index(kind, name, r);
        return r;
    }
    // An index names it, so it resolves, unless the program erased it.
    const SemaFuncInfo* archive_fn_(bool generic, const std::string& key) const {
        auto& reg = generic ? generic_funcs_ : funcs_;
        if (auto f = reg.find(key); f != reg.end()) return &f->second;
        if (reg.erased(key)) return nullptr;
        std::fprintf(stderr, "internal compiler error: an archive index names `%s`, which does not resolve\n", key.c_str());
        std::abort();
    }
    std::map<std::pair<OwnerId, std::string>, std::vector<MethodRef>> method_index_;
    bool method_index_valid_ = false;
    uint64_t reg_seq_next_ = 0;   // SemaFuncInfo::reg_seq   // false after the registries were replaced (restore)
    void index_method_(const SemaFuncInfo& fi, const std::string& key, bool generic) {
        if (!fi.owner_id || fi.method_name.empty()) return;
        auto& v = method_index_[{fi.owner_id, fi.method_name}];
        for (auto& r : v) if (r.key == key && r.generic == generic) return;
        v.push_back({key, generic});
    }
    void ensure_method_index_() {
        if (method_index_valid_) return;
        method_index_.clear();
        // R5l: an archive's methods are in its index (archive_index_).
        for (auto& [k, fi] : funcs_.materialized()) if (!fi.from_archive) index_method_(fi, k, false);
        for (auto& [k, fi] : generic_funcs_.materialized()) if (!fi.from_archive) index_method_(fi, k, true);
        method_index_valid_ = true;
    }
    // A registration: appended while the index is live (a stale key — an
    // erased fn — resolves to nothing in methods_of_).
    void note_registered_(const SemaFuncInfo& fi, const std::string& key, bool generic) {
        if (method_index_valid_) index_method_(fi, key, generic);
    }
    // A comparison operator's method: `==` is `PartialEq::eq`, `<` `PartialOrd`'s — an inherent
    // `eq` (the historic shape) or one of the comparison traits', never another trait's homonym
    // (`Iterator::eq` compares two iterables: a `Box<I>` has it and no `PartialEq`).
    bool cmp_op_method_(const SemaFuncInfo* c) {
        if (!c) return false;
        if (c->trait_name.empty()) return true;
        for (const char* l : {"partial_eq", "eq", "partial_ord", "ord"})
            if (const LangItem* li = lang_item(l);
                li && li->name == c->trait_name && (c->trait_package.empty() || li->package == c->trait_package))
                return true;
        return false;
    }
    // The methods named `m` declared on `owner` (its inherent and trait impls).
    std::vector<const SemaFuncInfo*> methods_of_(TypeRef owner, std::string_view m) {
        return methods_of_id_(owner_id_of_(owner), m);
    }
    std::vector<const SemaFuncInfo*> methods_of_id_(const OwnerId& o, std::string_view m) {
        std::vector<const SemaFuncInfo*> out;
        if (!o) return out;
        ensure_method_index_();
        auto take = [&](const OwnerId& q) {
            if (auto it = method_index_.find({q, std::string(m)}); it != method_index_.end())
                for (auto& r : it->second) {
                    if (r.generic) { if (auto g = generic_funcs_.find(r.key); g != generic_funcs_.end()) out.push_back(&g->second); }
                    else if (auto f = funcs_.find(r.key); f != funcs_.end()) out.push_back(&f->second);
                }
            for (auto& [g, key] : archive_index_('m', method_index_name_(q, m)))
                if (auto* fi = archive_fn_(g, key); fi && std::find(out.begin(), out.end(), fi) == out.end())
                    out.push_back(fi);
        };
        take(o);
        // A `Box<dyn Tr>` receiver reaches `impl … for dyn Tr` through its deref.
        if (o.shape.rfind("Box<dyn ", 0) == 0)
            take(OwnerId{{}, o.ref, o.shape.substr(4, o.shape.size() - 5)});
        // `impl<T> Tr for &T` / `&mut T` owns every reference.
        if (o.ref && o.shape != "_") take(OwnerId{{}, o.ref, "_"});
        // `impl<A...> Tr for (A...)` owns every tuple.
        if (o.shape.size() > 2 && o.shape[0] == '(' && o.shape != "(..)") take(OwnerId{{}, o.ref, "(..)"});
        // Declaration order, not the registries' hash order (an overload set's
        // diagnostics cite its first member).
        std::stable_sort(out.begin(), out.end(), [](auto* a, auto* b) { return a->reg_seq < b->reg_seq; });
        return out;
    }
    // ADR 0030 S9b row 2: a resolved fn's symbol. Every registration names one
    // (collect_fn), so an empty symbol is an unresolved callee — an ICE, never
    // a composed `<owner>__<method>` spelling standing in for it.
    static const std::string& symbol_of_(const SemaFuncInfo& fi) {
        if (fi.symbol_name.empty()) {
            std::fprintf(stderr, "internal compiler error: fn `%s` resolved without a symbol\n", fi.base_name.c_str());
            std::abort();
        }
        return fi.symbol_name;
    }
    // Does a candidate's declared self (its impl's parameters as type variables)
    // match `act` structurally? (sema_expr.cpp)
    // The element of a `str` (a str is the unsized slice of it): no type parameter is one, so `[T]`
    // never takes a str (unify_types, self_pattern_match_).
    static bool self_pattern_match_(TypeRef pat, TypeRef act, int depth = 0);
    // A non-generic method of `self_t` itself: `arity` parameters, no type
    // parameters, and the receiver (by value or through `&` / `&mut`) exactly
    // `self_t` — the index also answers the owner's other instances' impls.
    static bool concrete_self_method_(const SemaFuncInfo* c, TypeRef self_t, size_t arity) {
        if (!c || c->param_types.size() != arity || !c->type_params.empty() || arity == 0) return false;
        TypeRef p0 = c->param_types[0];
        if (p0 && is_ref_like(TypeRef(p0).kind()) && TypeRef(p0).pointee()) p0 = TypeRef(p0).pointee();
        return p0 && types_equal(p0, self_t);
    }
    // `impl<A...> Tr for (A...)`: a method whose receiver is the pack tuple
    // `(A)` (the impl's one, variadic, parameter).
    static bool variadic_tuple_self_(const SemaFuncInfo* c) {
        if (!c || c->type_params.size() != 1 || !c->type_params[0].is_variadic || c->param_types.empty()) return false;
        TypeRef p0 = c->param_types[0];
        if (p0 && is_ref_like(TypeRef(p0).kind()) && TypeRef(p0).pointee()) p0 = TypeRef(p0).pointee();
        if (!p0 || TypeRef(p0).kind() != LogosType::Kind::Tuple) return false;
        auto e = TypeRef(p0).tuple_elems();
        return e.size() == 1 && e[0] && TypeRef(e[0]).kind() == LogosType::Kind::TypeVar &&
               TypeRef(e[0]).type_var_name() == c->type_params[0].name;
    }
    // The tuple under `t`'s references, or null.
    static TypeRef tuple_under_refs_(TypeRef t) {
        while (t && is_ref_like(TypeRef(t).kind()) && TypeRef(t).kind() != LogosType::Kind::Ptr) t = TypeRef(t).pointee();
        return t && TypeRef(t).kind() == LogosType::Kind::Tuple ? t : TypeRef(nullptr);
    }
    // ADR 0030 S9b row 2: impls by (trait identity, owner identity) — a cache
    // over impls_, rebuilt when impls_gen_ moves. find_impl_ answers the impl
    // of `trait_key` for `t`: an exact Self first, else one whose Self pattern
    // matches (`impl<T> Tr for W<T>` at `W<i64>`).
    std::map<std::pair<uint64_t, OwnerId>, std::vector<std::pair<ImplKey, size_t>>> impl_index_;
    uint64_t impl_index_gen_ = ~0ull;
    // Every impl of `trait_key` whose owner is `t`'s (all of impls_all_, which
    // keeps the impls one spelled key holds several of — Pin<&T> / Pin<&mut
    // T> / Pin<Box<T>>). Pointers are valid until the next registration.
    std::vector<const SemaImplInfo*> impls_for_(std::string_view trait_key, TypeRef t) {
        std::vector<const SemaImplInfo*> out;
        if (!t || trait_key.empty()) return out;
        if (impl_index_gen_ != impls_gen_) {
            impl_index_.clear();
            for (auto& [k, infos] : impls_all_)
                for (size_t i = 0; i < infos.size(); ++i) {
                    TypeRef st = infos[i].self_type ? infos[i].self_type : infos[i].target_typeref;
                    if (OwnerId o = owner_id_of_(st)) impl_index_[{k.trait_def.v, o}].push_back({k, i});
                }
            impl_index_gen_ = impls_gen_;
        }
        const DefId tid = impl_trait_id(trait_key);
        auto take = [&](const OwnerId& o) {
            auto it = impl_index_.find({tid.v, o});
            if (it == impl_index_.end()) return;
            for (auto& [k, i] : it->second)
                if (auto ait = impls_all_.find(k); ait != impls_all_.end() && i < ait->second.size())
                    out.push_back(&ait->second[i]);
        };
        OwnerId o = owner_id_of_(t);
        if (!o) return out;
        take(o);
        if (o.ref && o.shape != "_") take(OwnerId{{}, o.ref, "_"});
        return out;
    }
    // The same, for a lang trait named by its lang key (`index`, `deref`) — its
    // identity, never a bare spelling a homonym trait could answer.
    std::string lang_trait_key_(std::string_view lang) const {
        const LangItem* li = lang_item(lang);
        if (!li) return {};
        return li->package.empty() ? li->name : li->package + "::" + li->name;
    }
    std::vector<const SemaImplInfo*> impls_for_lang_(std::string_view lang, TypeRef t) {
        return impls_for_(lang_trait_key_(lang), t);
    }
    const SemaImplInfo* find_lang_impl_(std::string_view lang, TypeRef t) {
        return find_impl_(lang_trait_key_(lang), t);
    }
    const SemaImplInfo* find_impl_(std::string_view trait_key, TypeRef t) {
        const SemaImplInfo* by_pattern = nullptr;
        for (auto* info : impls_for_(trait_key, t)) {
            if (info->is_negative) continue;
            TypeRef st = info->self_type ? info->self_type : info->target_typeref;
            if (!st) continue;
            if (types_equal(st, t)) return info;
            if (!by_pattern && self_pattern_match_(st, t)) by_pattern = info;
        }
        return by_pattern;
    }
    // An impl asked by a SPELLED target only (the deem pipeline matches sources
    // by their type's text): the exact key, else the impls of this trait whose
    // target is that spelling under its package fold — a type declared in a
    // package the asking one does not import (`logos.gen`'s factory families)
    // folds by its own package. More than one is an internal error.
    SemaImplInfo* find_impl_by_spelling_(std::string_view trait_key, std::string_view target) {
        ImplKey k = impl_key(trait_key, target);
        if (auto it = impls_.find(k); it != impls_.end()) return &it->second;
        SemaImplInfo* hit = nullptr;
        for (auto& [ik, info] : impls_) {
            if (ik.trait_def != k.trait_def || SemaResult::strip_fold_codes(ik.target) != target) continue;
            if (hit) {
                std::fprintf(stderr, "internal compiler error: impl %.*s for `%.*s`: more than one package's "
                             "type answers the spelling\n", (int)trait_key.size(), trait_key.data(),
                             (int)target.size(), target.data());
                std::abort();
            }
            hit = &info;
        }
        return hit;
    }
    ImplMap<SemaImplInfo>                     impls_;
    // ADR 0030 S9 rows 3-4: the C-OBL impl table built from impls_all_ (the
    // impl behind each fact in obl_infos_) and the environment sema answers.
    obl::ImplTable obl_table_;
    std::vector<const SemaImplInfo*> obl_infos_;   // by ImplFact::source
    uint64_t       impls_gen_ = 0;            // bumped wherever impls_all_ changes
    uint64_t       obl_table_gen_ = UINT64_MAX;
    std::optional<obl::Env> obl_env_cache_;
    size_t         obl_env_langs_ = SIZE_MAX;
    size_t         obl_no_self_ = 0;
    std::optional<SemaImplInfo> obl_pending_impl_;   // the impl collect_impl is checking
    logos::compiler::StrMap<std::string> obl_trait_of_node_;   // impl node -> its fact's trait
    // The table grows with each registered impl (impls_log_) and is rebuilt
    // only when impls_all_ is replaced (impls_full_gen_); the pending impl's
    // facts sit last and are cut off when it changes.
    uint64_t impls_full_gen_ = 0;
    uint64_t obl_full_gen_ = UINT64_MAX;
    std::vector<std::pair<DefId, const SemaImplInfo*>> impls_log_;
    size_t obl_log_n_ = 0;
    std::unordered_set<std::string> obl_seen_;
    struct OblPendingMark { size_t facts, infos, no_self; std::string seen, node; };
    std::optional<OblPendingMark> obl_pending_mark_;
    void obl_add_fact_(const SemaImplInfo& info, DefId trait_def, OblPendingMark* mark);
    void log_impl_(const ImplKey& k) { impls_log_.emplace_back(k.trait_def, &impls_all_[k].back()); ++impls_gen_; }
    const obl::ImplTable& obl_table_now_();
    const obl::Env& obl_env_();
    void obl_str_facts_(obl::ImplFact f);
    // `<self as trait<args>>::name` by C-OBL; null when no impl answers.
    TypeRef project_assoc_(std::string_view trait_id, TypeRef self, const std::vector<TypeRef>& args,
                           std::string_view name, const std::vector<TypeRef>& item_args = {},
                           const std::vector<std::string>& item_lts = {}) {
        auto r = obl::project(obl_table_now_(), obl_env_(), trait_id, self, args, name, item_args, item_lts);
        return r ? *r : TypeRef{};
    }
    // `self: trait<args>` by C-OBL, the trait named as written in this scope.
    bool implements_(std::string_view trait, TypeRef self, const std::vector<TypeRef>& args = {});
    bool default_proj_bounds_hold_(const SemaTraitMethodInfo& m, const SemaTraitInfo* tit, TypeRef self_type,
                                   const std::vector<TypeRef>& impl_trait_args,
                                   std::vector<std::pair<TypeRef, std::string>>* deferred,
                                   std::vector<std::pair<TypeRef, TraitBound>>* assumed = nullptr,
                                   std::pair<TypeRef, std::string>* failed = nullptr,
                                   const logos::compiler::StrMap<TypeRef>* method_args = nullptr);
    // `method_args`: the call's arguments for the method's own parameters, when known, so a
    // bound over them (`Self::Item: PartialEq<O::Item>`) is judged at them.
    bool default_where_refused_(std::string_view trait, std::string_view method, TypeRef self_type,
                                const logos::compiler::StrMap<TypeRef>* method_args = nullptr);
    // The same for a lang item (`#[lang = "index_mut"]`), by its identity.
    bool implements_lang_(std::string_view lang, TypeRef self) {
        const LangItem* li = lang_item(lang);
        if (!li || !self) return false;
        return obl::select(obl_table_now_(), obl_env_(), li->package.empty() ? li->name : li->package + "::" + li->name,
                           self, {}).holds();
    }
    std::string bound_identity_(const TraitBound& b) const {
        if (b.trait_def) return defs_.path(b.trait_def);
        if (!b.identity_trait.empty()) return b.identity_trait;
        return b.canonical_trait.empty() ? b.trait_name : b.canonical_trait;
    }
    // ADR 0030 S9 row 1: the symbol collect gave each declaration, by the
    // declaration's identity (its AST node and the owner it was collected
    // under, with the impl's trait arguments — a trait default is one node
    // collected once per impl). lower_fn
    // reads it; nothing re-searches the candidates by name.
    logos::compiler::LazyKeyMap<std::string> decl_symbols_;
    // ADR 0030 S9 row 3: each impl's Self (its C-OBL fact), by the impl's node,
    // for lower_impl_block to put on the L-IR.
    logos::compiler::StrMap<TypeRef> impl_self_by_node_;
    // Each trait impl's associated types and constants, by the impl's node,
    // for lower_impl_block to put on the L-IR.
    struct ImplItems {
        std::vector<obl::AssocItem> types;
        std::vector<std::pair<std::string, uint32_t>> consts;   // into impl_assoc_consts_
        logos::compiler::StrMap<std::string> methods;           // trait item -> its declaration (decl_key)
        std::vector<TypeRef> trait_type_args;
        std::vector<std::string> lifetime_params;
        std::vector<std::pair<std::string, std::string>> lifetime_outlives;
    };
    logos::compiler::StrMap<std::string> collecting_method_keys_;   // collect_impl's
    logos::compiler::StrMap<ImplItems> impl_items_by_node_;
    // The impls (by node) whose Self is unsized as collect saw it (`impl … for
    // str` is Self = `[u8]`): lowering synthesizes no `Self: Sized` default for
    // them, as collect registers none.
    logos::compiler::StrSet impl_unsized_self_;
    // ADR 0045 R4a: a node is named by its AST's id, never by the holder's
    // address. An archive's AST (the state a producer persists and a consumer
    // installs): the FNV hash of its file name, `.<k>` for the k-th repeat of
    // the name — the same in every process. Any other document (the program's
    // ASTs, an emission): `u<n>`, n in first-seen order. The map is the
    // process's, as the address was: a document keeps its id across metaprog
    // rounds (each round's SemaChecker installs the previous one's keys). The
    // id lives in the holder's ResourceIds (`unit`), so it dies with the holder.
    static inline size_t units_ = 0;
    void index_holders_(const std::vector<writ::Writ>& asts) {
        std::unordered_map<std::string_view, size_t> seen;
        for (size_t ai = 0; ai < asts.size(); ++ai) {
            const bool bin = from_binary_ && ai < from_binary_->size() && (*from_binary_)[ai];
            const std::string& fname = (filenames_ && ai < filenames_->size()) ? (*filenames_)[ai] : std::string();
            auto& rids = const_cast<writ::MemHolder*>(asts[ai].holder())->resource_ids();
            if (!bin || fname.empty() || !rids.unit.empty()) continue;
            const size_t k = seen[fname]++;
            std::string id = std::format("{:016x}", writ::fnv1a_hash(fname));
            if (k) id += std::format(".{}", k);
            ++units_;
            rids.name(std::move(id));
        }
    }
    const std::string& holder_id_(const writ::MemHolder* h) const {
        auto& rids = const_cast<writ::MemHolder*>(h)->resource_ids();
        if (rids.unit.empty()) rids.name(std::format("u{}", ++units_));
        return rids.unit;
    }
    const std::string& holder_id_() const { return holder_id_(holder_); }
    // The AST holding `node` (its view's, else `h`) and the node's ResourceID there.
    static std::pair<const writ::MemHolder*, uint64_t> node_at_(sema_detail::TinyMapView node,
                                                              const writ::MemHolder* h) {
        const writ::MemHolder* nh = h;
        if (node.holder() && node.holder()->arena().contains(node.ptr())) nh = node.holder();
        return {nh, const_cast<writ::MemHolder*>(nh)->resource_ids().id_of(node.ptr())};
    }
    // The node `node` of the AST `h` (default: the current one).
    std::string node_key_(sema_detail::TinyMapView node, const writ::MemHolder* h) const {
        auto [nh, id] = node_at_(node, h);
        return std::format("{}:{}", holder_id_(nh), id);
    }
    std::string node_key_(sema_detail::TinyMapView node) const { return node_key_(node, holder_); }
    std::string decl_key_(sema_detail::TinyMapView node, std::string_view struct_ctx,
                          const std::vector<TypeRef>& trait_args) const {
        auto [nh, id] = node_at_(node, holder_);
        return std::format("{}:{}:{}{}", holder_id_(nh), id, struct_ctx,
                           struct_ctx.empty() || struct_ctx.starts_with("$traitdef$")
                               ? std::string() : trait_targ_suffix(trait_args));
    }
    // Same key, but ALL impls (impls_ is single-valued / last-wins, so two
    // `Trait<A>` impls of one Self — `From<i32>` AND `From<i16>` for `i64`, or
    // `Iterator<i32>` vs the generic `Iterator<&T> for VecIter<T>` — collide).
    // Used by check_type_bounds to verify a parametrized bound `T: Trait<Args>`
    // against the impls' actual trait-args (single-valued impls_ can't, which
    // let `I: Iterator<i32>` be satisfied by an `Iterator<&i32>` impl).
    ImplMap<std::deque<SemaImplInfo>> impls_all_;   // a deque: obl_infos_ points into it

    // "TraitName::TypeName::ConstName" → assoc const type (value evaluated lazily at call site)
    struct AssocConstEntry {
        TypeRef  type;
        writ::AnyVal    value_ast;  // AST expr node for the constant value
        mutable lir::LExprPtr cached_value = nullptr;  // lowered once, reused at every access site
        std::string doc;     // Phase A.4: outer `///`/`/** */` doc-comment
        Visibility  vis{true, {}};   // an inherent one's (ADR 0054 D3); a trait's is public
        std::string package;
    };
    AssocMap<AssocConstEntry> assoc_const_impls_;
    // Each trait impl's own constants (SemaImplInfo::assoc_consts indexes them):
    // two `Tr<A>` / `Tr<B>` impls of one type hold two entries.
    std::deque<AssocConstEntry> impl_assoc_consts_;
    // `Type::NAME` of a trait `self` implements (Rust's associated-item lookup):
    // the constant of the impl C-OBL selects; null when none.
    // `generic_trait`: the trait, when the impl selected is generic (its const
    // is read through its accessor, const_accessor_fn_).
    AssocConstEntry* trait_assoc_const_(TypeRef self, const std::string& name,
                                        std::string* generic_trait = nullptr);
    // ... lowered once per entry.
    lir::LExprPtr assoc_const_value_(const AssocConstEntry& e);

    // Current trait being defined (set during collect_trait for Self::Item resolution)
    std::string current_trait_name_;
    std::vector<std::string> current_trait_tparams_;   // ... and its type parameters
    // `where i32: Show` — a predicate on a concrete type: it must hold (E0277),
    // checked once every impl is collected (check_concrete_where_).
    struct ConcreteWhere { TypeRef subject; TraitBound bound; std::string ctx, file; uint32_t line; };
    std::vector<ConcreteWhere> concrete_where_;
    void check_concrete_where_();
    // Coherence (rustc E0119): no two impls of one trait may apply to one type.
    void check_impl_overlap_();
    // ADR 0061 D3: why impl `lo` is not region-blind relative to `up` (the impl it
    // specializes; null: relative to nothing, a region-blind trait's impl); empty when it is.
    std::string region_blind_refusal_(const obl::ImplFact& lo, const std::vector<TypeRef>& lo_args,
                                      const obl::ImplFact* up, const std::vector<TypeRef>& up_args, int depth = 0);
    std::unordered_map<std::string, bool> region_blind_trait_;
    // Coherence (rustc E0117 / E0210): an impl's trait or a type of its header is
    // the impl's own module's.
    void check_orphan_rule_();
    // ADR 0057 D2: a declared `self: R` must reach `Self` by the Receiver chain (rustc check_method_receiver).
    // Recorded at collection, checked once every impl is known.
    struct RecvDecl { TypeRef self_ty, recv; std::vector<std::string> method_tparams; std::string file, ctx; uint32_t line; };
    std::vector<RecvDecl> recv_decls_;
    std::unordered_set<std::string> recv_seen_;
    void note_receiver_decl_(TypeRef self_ty, TypeRef recv, const std::vector<TypeParam>& method_tparams);
    void check_receivers_();
    bool type_local_to_module_(TypeRef t, const std::string& module_id);
    logos::compiler::StrSet overlap_reported_;
    // ADR 0061 D5: a trait item an impl omits (no default body in the trait),
    // judged once every impl is collected: a less specific impl it specializes
    // may define it, and the impl then inherits that one.
    struct OmittedItem { std::string impl_node, trait_name, target, item, ctx, file; uint32_t line = 0; };
    std::vector<OmittedItem> omitted_items_;
    bool defer_omitted_items_ = false;   // inside the module-level collection (check_impl_overlap_ drains)
    // ADR 0061 D5: per trait (its last path segment), how many impl blocks write each
    // item, and the traits some impl of which marks an item `default` (they take
    // part in specialization). Read off the module ASTs before any impl is collected.
    StrMap<StrMap<uint32_t>> spec_impl_writes_;
    StrSet spec_traits_;
    void index_impl_writes_(writ::TinyMapView root);
    // An impl of a specializing trait that omits an item another impl writes: it may
    // inherit that impl's item, so it is collected after the others (with the impls
    // that precede their trait).
    bool impl_awaits_spec_parent_(writ::TinyMapView node);
    // The impl block `node` (being collected) specializes a collected impl that writes `item`.
    bool inherits_spec_item_(writ::TinyMapView node, const std::string& item);
    void record_concrete_where_(sema_detail::TinyMapView constraint, TypeRef subj, const std::string& tname);
    void record_concrete_where_clauses_(sema_detail::TinyMapView node);
    // Phase 6 (GAT projection): current impl's trait name, set during
    // collect_impl + lower_impl_block. Lets `Self::Item<X>` inside an
    // impl method body resolve through the impl's trait (the impl
    // itself isn't yet in impls_ when method signatures are being
    // type-checked during collect_impl).
    std::string current_impl_trait_name_;
    // Package of `current_impl_trait_name_`'s trait, resolved ONCE in
    // collect_impl through find_trait_iter_scoped (which probes
    // `cur_package_::Name` first — Rust's own shadowing order) and copied onto
    // every SemaFuncInfo collect_fn mints inside the block.
    std::string current_impl_trait_package_;
    // ADR 0061: the impl whose items are being collected (node key), and the impl
    // each collected generic method's symbol came from: two impls of one chain may
    // write one head (`impl<T: Clone> Tr for [T]` / `impl<T: Copy> Tr for [T]`).
    std::string current_impl_node_;
    std::unordered_map<std::string, std::string> sym_impl_node_;
    // The lifetime params declared on the ENCLOSING impl header
    // (`impl<'a> H<'a> { fn get(self: &H<'a>) ... }`). Set/restored in
    // lower_impl_block; read by compute_fn_lifetime_outlives, whose `known()`
    // scope is "the fn's own <'a> PLUS the impl's". Landed 2026-08-28 — the
    // narrower scope cost 65 legal programs on the borrow-check corpus.
    std::vector<std::string> current_impl_lifetime_params_;
    // G156-1: the impl's CONCRETE trait type-args (`impl Trait<u64> for X` → [u64]),
    // set during collect_impl. Two impls of the same trait NAME for one type at
    // distinct concrete args mangle their methods with these args so they coexist.
    std::vector<TypeRef> current_impl_trait_args_;
    std::vector<std::string> current_impl_trait_lts_;   // the same impl's trait lifetime arguments
    // Bounds per type param name (set alongside current_type_params_ during push_type_params)
    logos::compiler::StrMap<std::vector<TraitBound>> current_type_bounds_;
    // Phase 1B-9: names of currently-in-scope type params that carry `?Sized`
    // (i.e. have implicit_sized=false). Consulted at substitution-time
    // sized-enforcement: when a `T` in this set is passed as a type-arg to
    // a callee that requires Sized on the corresponding param, emit the
    // same diagnostic as for explicit unsized substitutions.
    logos::compiler::StrSet current_type_relaxed_sized_;

    // Blanket impls: `impl<T: Bound> Trait for T { fn method(…) … }`.  Stored
    // here during collect; consulted at method-call sites when direct lookup
    // on the concrete receiver type fails.  Each entry records one method of
    // one blanket impl.  mangled_name is "T__method" — the generic function
    // lives in generic_funcs_ under this name.
    struct BlanketImpl {
        std::string trait_name;                 // e.g. "Datatype"
        std::string target_typevar;             // e.g. "T"
        std::string bound_trait;                // primary bound, e.g. "Primitive"
        std::vector<std::string> extra_bounds;  // bounds[1..] for AND-filter
        // B-mv-03: trait IDENTITIES for `trait_name` / `bound_trait` /
        // `extra_bounds`, captured in collect_impl where the DECLARING scope is
        // live. Empty ⇒ not captured; the query helpers below fall back to the
        // raw spelling, i.e. the pre-B-mv-03 behaviour.
        // ⚠ `bound_trait` itself must stay RAW: it is spelled into the
        // `$blanket$<trait>$<bound>$<target>` registration key at three sites in
        // collect_impl and read back by the assoc-type resolver in sema.cpp and
        // by the completeness check. Canonicalising THAT string would desync the
        // key from its own registration. The identity lives in a sibling field.
        std::string canonical_trait;
        std::string canonical_bound_trait;
        std::vector<std::string> canonical_extra_bounds;
        // The name to ASK the impl registry with.
        const std::string& query_trait() const {
            return canonical_trait.empty() ? trait_name : canonical_trait;
        }
        const std::string& query_bound_trait() const {
            return canonical_bound_trait.empty() ? bound_trait : canonical_bound_trait;
        }
        const std::string& query_extra_bound(size_t i) const {
            return (i < canonical_extra_bounds.size() &&
                    !canonical_extra_bounds[i].empty())
                       ? canonical_extra_bounds[i] : extra_bounds[i];
        }
        std::string method_name;                // e.g. "storage_new"
        std::string mangled_name;               // target_typevar + "__" + method_name
        std::string impl_node;                  // SemaImplInfo::impl_node of the impl
        // ADR 0008: associated-type equality clauses on the primary bound and
        // each extra bound, parallel to bound_trait/extra_bounds. Keyed by
        // bound trait name so the dispatcher can re-find them.
        // (bound_trait_name, [(assoc_name, expected_type)]) for primary + extras.
        std::vector<std::pair<std::string, TypeRef>> primary_assoc_eqs;
        std::vector<std::pair<std::string,
            std::vector<std::pair<std::string, TypeRef>>>> extra_assoc_eqs;
    };
    std::vector<BlanketImpl> blanket_impls_;

    // ── Package-qualified symbol lookup helpers ───────────────────

    // Look up struct/datatype/enum by LogosType (uses pkg_name if set, else unqualified fallback)
    // ── TYPE → DECLARATION, by the type's own identity (#438) ─────────────
    // A resolved type already names its declaration: (package, name). Going
    // back to the declaration must not RE-RESOLVE the spelled name in the
    // current package's scope (find_*_by_name does that, with a bare
    // fallback), or a `Vec` of package A reached from package B finds B's `Vec`.
    // Same pair shape as find_*_by_name; no visibility check (the type was
    // checked where it was written).
    std::pair<std::string, SemaStructInfo*> struct_of(TypeRef tr) {
        return {tr ? std::string(tr.pkg_name()) : std::string{}, get_struct_si(tr)};
    }
    std::pair<std::string, SemaStructInfo*> datatype_of(TypeRef tr) {
        return {tr ? std::string(tr.pkg_name()) : std::string{}, get_datatype_si(tr)};
    }
    std::pair<std::string, SemaEnumInfo*> enum_of(TypeRef tr) {
        return {tr ? std::string(tr.pkg_name()) : std::string{}, get_enum_si(tr)};
    }
    // #438: a resolved type names its declaration by (package, name); these
    // three take it to the record by identity. A package-less type is the
    // ROOT's, which is an identity like any other — the old bare fallback,
    // which answered from any package, is gone.
    SemaStructInfo* get_struct_si(TypeRef tr) {
        if (!tr) return nullptr;
        auto it = structs_.find(type_id(tr.pkg_name(), tr.struct_name()));
        return it != structs_.end() ? &it->second : nullptr;
    }
    SemaStructInfo* get_datatype_si(TypeRef tr) {
        if (!tr) return nullptr;
        auto it = datatypes_.find(type_id(tr.pkg_name(), tr.struct_name()));
        return it != datatypes_.end() ? &it->second : nullptr;
    }
    SemaEnumInfo* get_enum_si(TypeRef tr) {
        if (!tr) return nullptr;
        auto it = enums_.find(type_id(tr.pkg_name(), tr.enum_name()));
        return it != enums_.end() ? &it->second : nullptr;
    }
    const SemaStructInfo* get_struct_si(TypeRef tr) const {
        return const_cast<SemaChecker*>(this)->get_struct_si(tr);
    }
    const SemaStructInfo* get_datatype_si(TypeRef tr) const {
        return const_cast<SemaChecker*>(this)->get_datatype_si(tr);
    }
    const SemaEnumInfo* get_enum_si(TypeRef tr) const {
        return const_cast<SemaChecker*>(this)->get_enum_si(tr);
    }

    // Collect all packages reachable from `pkg` via pub use re-exports (transitive, cycle-safe).
    void collect_reexports(const std::string& pkg,
                           StrSet& visited,
                           std::vector<std::string>& out) const {
        auto it = pkg_reexports_.find(pkg);
        if (it == pkg_reexports_.end()) return;
        for (auto& r : it->second) {
            if (reexport_here_(pkg, r) && visited.insert(r.pkg).second) {
                out.push_back(r.pkg);
                collect_reexports(r.pkg, visited, out);
            }
        }
    }

    // Build the full set of packages to search when resolving a name in context of cur_imports_.
    // Includes directly imported packages AND their transitive pub-use re-exports.
    // Memoised on the import list and the re-export graph's generation — asked
    // by every qualified type lookup (method_owner_base_ / impl_key among them).
    const std::vector<std::string>& effective_import_pkgs() const {
        if (eip_gen_ == reexports_gen_ && eip_pkg_ == cur_package_ && eip_key_ == cur_imports_.wildcard_packages)
            return eip_cache_;
        std::vector<std::string> result;
        StrSet visited;
        for (auto& pkg : cur_imports_.wildcard_packages) {
            if (visited.insert(pkg).second) {
                result.push_back(pkg);
                collect_reexports(pkg, visited, result);
            }
        }
        eip_cache_ = std::move(result);
        eip_key_ = cur_imports_.wildcard_packages;
        eip_pkg_ = cur_package_;
        eip_gen_ = reexports_gen_;
        return eip_cache_;
    }
    mutable std::vector<std::string> eip_cache_, eip_key_;
    mutable std::string eip_pkg_, xip_pkg_;
    mutable uint64_t eip_gen_ = ~0ull;
    uint64_t reexports_gen_ = 0;   // bumped whenever pkg_reexports_ changes

    // Find struct by user-written name (searches cur_package_ then imports+reexports then unqualified)
    // Generic lookup: try cur_package_ → imported packages → bare key.
    // `pub_access_check` flips on for kinds where SemaInfo carries `is_pub`
    // and `package` (struct/datatype). Enum/trait don't enforce pub on
    // lookup at present (see B-mv-02 family — same arc as cross-pkg
    // resolution rework).
    // Generic qualified lookup. PubCheck=true triggers check_pub_access on
    // imported-pkg hits; the branch is `if constexpr` so SemaEnumInfo /
    // SemaTraitInfo (no is_pub field) compile cleanly with PubCheck=false.
    // E0659: a bare type-namespace name that two imported packages declare as
    // DISTINCT public items is ambiguous at the use — rustc refuses a glob-glob
    // conflict when the name is used, and the prelude yields to any explicit
    // import. `first` is the hit the caller is about to return from `first_pkg`.
    bool type_def_pub_(DefId id) {
        auto here = [&](const auto& info) {
            return is_accessible_from(info.vis, pkg_module_(info.package), cur_package_, cur_module_id_);
        };
        if (auto it = structs_.find(id); it != structs_.end()) return here(it->second);
        if (auto it = datatypes_.find(id); it != datatypes_.end()) return here(it->second);
        if (auto it = enums_.find(id); it != enums_.end()) return here(it->second);
        if (auto* ti = trait_info(id)) return here(*ti);
        return true;
    }
    // ADR 0054 D5, rustc's type privacy: a value's type may not name a type or trait
    // that is not accessible here. Walks as rustc's DefIdVisitor does: arguments,
    // pointees, elements, a fn type's signature; not fields, not an opaque type's
    // hidden type. Memoised per interned type and package.
    void check_type_privacy_(TypeRef t) {
        if (!t || cur_package_.empty()) return;
        if (tpriv_pkg_ != cur_package_ || tpriv_emit_ != emit_pkg_()) {
            tpriv_memo_.clear();
            tpriv_pkg_ = cur_package_;
            tpriv_emit_ = emit_pkg_();
        }
        auto [it, fresh] = tpriv_memo_.try_emplace(t.addr());
        if (fresh) it->second = type_private_in_(t);
        if (!it->second.empty() && tpriv_said_.insert({node_line_, it->second}).second) error(it->second);
    }
    std::string type_private_in_(TypeRef t) {
        return type_names_(t, [&](const auto& info, std::string_view what, std::string_view name) -> std::string {
            // In a default body a type may also be the implementing package's, through `Self`: rustc
            // checks that body once, generic over `Self`.
            if (info.package.empty() || info.package == cur_package_ ||
                is_accessible_from(info.vis, pkg_module_(info.package), cur_package_, cur_module_id_) ||
                (!emit_pkg_override_.empty() &&
                 is_accessible_from(info.vis, pkg_module_(info.package), emit_pkg_(), emit_mod_()))) return {};
            return std::format("{} {}", what, vis_denial_(info.vis, name, info.package));
        }, false);
    }
    // The first refusal `deny(info, "type"|"trait", name)` gives of a type or trait `t` names;
    // an opaque type's bounds are walked when `opaque`.
    template <class F> std::string type_names_(TypeRef t, const F& deny, bool opaque) {
        using K = LogosType::Kind;
        if (!t) return {};
        const auto k = t.kind();
        std::string r;
        if (k == K::Struct || k == K::ZonedStruct || k == K::Enum) {
            auto n = k == K::Enum ? t.enum_name() : t.struct_name();
            DefId d = type_id(t.pkg_name(), n);
            if (auto s = structs_.find(d); s != structs_.end()) r = deny(s->second, "type", n);
            else if (auto z = datatypes_.find(d); z != datatypes_.end()) r = deny(z->second, "type", n);
            else if (auto e = enums_.find(d); e != enums_.end()) r = deny(e->second, "type", n);
        } else if (k == K::UnsizedDyn || k == K::TaggedPtr) {
            if (auto* ti = trait_by_key(t.trait_name())) r = deny(*ti, "trait", ti->name);
        }
        if (k == K::ImplTrait) return r;
        if (opaque && is_opaque_(t))   // KEY-IDENTITY: the opaque type's key (make_opaque_), not a name.
            if (auto d = opaque_defs_.find(std::string(t.struct_name())); d != opaque_defs_.end())
                for (auto& b : d->second.bounds) if (r.empty()) r = bound_names_(b, deny);
        for (TypeRef a : t.type_args()) if (r.empty()) r = type_names_(a, deny, opaque);
        for (TypeRef e : t.tuple_elems()) if (r.empty()) r = type_names_(e, deny, opaque);
        if (k == K::FnPtr || k == K::FnItem) {
            for (TypeRef p : t.closure_params()) if (r.empty()) r = type_names_(p, deny, opaque);
            if (r.empty()) r = type_names_(t.closure_ret(), deny, opaque);
        }
        if (r.empty() && (k == K::Ref || k == K::MutRef || k == K::Ptr)) r = type_names_(t.pointee(), deny, opaque);
        if (r.empty() && (k == K::Array || k == K::UnsizedSlice)) r = type_names_(t.elem(), deny, opaque);
        return r;
    }
    template <class F> std::string bound_names_(const TraitBound& b, const F& deny) {
        std::string r;
        if (const SemaTraitInfo* ti = b.trait_def ? trait_info(b.trait_def) : nullptr) r = deny(*ti, "trait", ti->name);
        for (TypeRef a : b.type_args) if (r.empty()) r = type_names_(a, deny, true);
        return r;
    }
    static Visibility narrower_(const Visibility& a, const Visibility& b) {
        return a.is_public ? b : b.is_public || pkg_within(a.scope, b.scope) ? a : b;
    }
    // ADR 0054 D6 (V13), rustc's private_interfaces (`b` null: a type of the item's signature,
    // field, alias or const) and private_bounds (a bound): an item reachable at `vis` names a
    // type or trait of this module usable only more narrowly. `kind` and `name` describe it.
    void lint_private_iface_(writ::TinyMapView site, const Visibility& vis, std::string_view kind,
                             std::string_view name, TypeRef t, const TraitBound* b = nullptr) {
        // A handler's output is a proc macro's, whose lints rustc does not report (an external macro).
        if (cur_from_binary_ || metaprog_mode_ || cur_package_.empty() || (!vis.is_public && vis.scope == cur_package_) ||
            file_ == "<metaprog-blob-subst>" || file_.ends_with(".gen.logos"))
            return;
        auto spell = [](const Visibility& v, std::string_view pkg) {
            return v.is_public ? std::string("pub") : v.scope.empty() ? std::string("pub(crate)")
                 : v.scope == pkg ? std::string("pub(self)") : "pub(in " + v.scope + ")";
        };
        auto deny = [&](const auto& info, std::string_view what, std::string_view n) -> std::string {
            if (info.package.empty() || pkg_module_(info.package) != cur_module_id_ || info.vis.is_public ||
                (!vis.is_public && pkg_within(vis.scope, info.vis.scope))) return {};
            return std::format("{0} `{1}` is more private than the item `{2}`: {3} `{2}` is reachable at visibility "
                               "`{4}`, but {0} `{1}` is only usable at visibility `{5}`", what, n, name, kind,
                               spell(vis, cur_package_), spell(info.vis, info.package));
        };
        const std::string m = b ? bound_names_(*b, deny) : type_names_(t, deny, true);
        if (m.empty()) return;
        const auto saved_line = node_line_;
        const auto saved_span = node_span_;
        std::string saved_ctx = std::exchange(ctx_, std::format("{} {}", kind, name));
        enter_node_pos_(site);
        const std::string_view lint = b ? "private_bounds" : "private_interfaces";
        if (tpriv_said_.insert({node_line_, m}).second) lint_(lint, LintLevel::Warn, site, std::format("{} ({})", m, lint));
        node_line_ = saved_line;
        node_span_ = saved_span;
        ctx_ = std::move(saved_ctx);
    }
    void lint_private_bounds_(writ::TinyMapView site, const Visibility& vis, std::string_view kind,
                              std::string_view name, const std::vector<TypeParam>& tps, size_t from = 0) {
        for (size_t i = from; i < tps.size(); ++i)
            for (auto& b : tps[i].bounds) lint_private_iface_(site, vis, kind, name, nullptr, &b);
    }
    std::unordered_map<const uint8_t*, std::string> tpriv_memo_;
    std::string tpriv_pkg_, tpriv_emit_;
    std::set<std::pair<uint32_t, std::string>> tpriv_said_;
    // The packages imported other than by the prelude, with their re-exports;
    // memoised as effective_import_pkgs is.
    const StrSet& explicit_import_pkgs_() const {
        const auto& prelude = current_prelude_();
        if (xip_gen_ == reexports_gen_ && xip_prelude_ == prelude && xip_pkg_ == cur_package_ &&
            xip_key_ == cur_imports_.wildcard_packages)
            return xip_cache_;
        StrSet explicit_pkgs;
        std::vector<std::string> out;
        for (auto& pkg : cur_imports_.wildcard_packages)
            if (pkg != prelude && explicit_pkgs.insert(pkg).second)
                collect_reexports(pkg, explicit_pkgs, out);
        xip_cache_ = std::move(explicit_pkgs);
        xip_key_ = cur_imports_.wildcard_packages;
        xip_prelude_ = prelude;
        xip_pkg_ = cur_package_;
        xip_gen_ = reexports_gen_;
        return xip_cache_;
    }
    mutable StrSet xip_cache_;
    mutable std::vector<std::string> xip_key_;
    mutable std::string xip_prelude_;
    mutable uint64_t xip_gen_ = ~0ull;
    void refuse_ambiguous_import_(std::string_view name, DefId first, const std::string& first_pkg) {
        const StrSet& explicit_pkgs = explicit_import_pkgs_();
        const bool first_explicit = explicit_pkgs.count(first_pkg) > 0;
        for (auto& pkg : effective_import_pkgs()) {
            if (pkg == first_pkg) continue;
            if (first_explicit && !explicit_pkgs.count(pkg)) continue;
            DefId d = defs_.find(DefNs::Type, pkg, name);
            if (!d || d == first || !type_def_pub_(d)) continue;
            error(std::format("`{}` is ambiguous (E0659): it is imported from both `{}` and `{}` — "
                              "import the one meant explicitly, `use {}.{} as {};`",
                              name, defs_.path(first), defs_.path(d), first_pkg, name, name));
            return;
        }
    }
    // A type head whose package the source names: a qualified path
    // `pkg.path.Type`, or a renamed import `use pkg.Type as Alias;` (the head
    // is rewritten to `Type`). While pinned, the head's name answers from that
    // package alone, before any scope tier; a type argument under the head
    // suspends the pin (an empty entry), so a bare `Type` written there
    // resolves by scope again.
    std::vector<std::pair<std::string, std::string>> type_pins_;
    struct TypePin {
        SemaChecker* s;
        TypePin(SemaChecker* sc, std::string name, std::string pkg) : s(sc) {
            s->type_pins_.emplace_back(std::move(name), std::move(pkg));
        }
        ~TypePin() { s->type_pins_.pop_back(); }
        TypePin(const TypePin&) = delete;
        TypePin& operator=(const TypePin&) = delete;
    };
    const std::string* pinned_type_pkg_(std::string_view name) const {
        if (type_pins_.empty() || name.empty() || type_pins_.back().first != name) return nullptr;
        return &type_pins_.back().second;
    }
    // The package a type head names, rewriting `name` to the item's own name:
    // `qual_pkg` (the dotted prefix of a qualified path, `name` already its last
    // segment), or a renamed import's target. nullopt: the head resolves by scope.
    std::optional<std::string> type_head_pkg_(std::string& name, std::string qual_pkg) {
        if (!qual_pkg.empty()) {
            if (!defs_.find(DefNs::Type, qual_pkg, name)) {
                if (auto re = reexported_(qual_pkg, name, DefNs::Type)) {   // a `pub use` in qual_pkg
                    name = re->second;
                    return re->first;
                }
                error(std::format("cannot find type `{}` in package `{}` (E0412)", name, qual_pkg));
            }
            return qual_pkg;
        }
        if (renamed_alias_(name)) {
            const auto target = cur_imports_.item_aliases[name];
            if (trait_info(defs_.find(DefNs::Type, target.first, target.second))) return std::nullopt;
            name = target.second;
            return target.first;
        }
        return std::nullopt;
    }
    // `.seg` for every QUAL_PARTS segment of a node ("" when unqualified).
    std::string qual_suffix_(writ::TinyMapView node) {
        std::string s;
        if (!node.has_key(sema_detail::la::QUAL_PARTS)) return s;
        auto parts = arr_of(node.get(sema_detail::la::QUAL_PARTS.code));
        for (uint64_t i = 0; i < parts.size(); ++i)
            s += "." + std::string(str_of(map_of(parts.get(i)).get(sema_detail::la::NAME.code)));
        return s;
    }
    // The dotted package prefix of a qualified node: `first` + every QUAL_PARTS
    // segment but the last (the item); "" when the node is not qualified.
    std::string qual_prefix_(std::string_view first, writ::TinyMapView node) {
        if (!node.has_key(sema_detail::la::QUAL_PARTS)) return {};
        auto parts = arr_of(node.get(sema_detail::la::QUAL_PARTS.code));
        if (parts.size() == 0) return {};
        std::string pkg(first);
        for (uint64_t i = 0; i + 1 < parts.size(); ++i)
            pkg += "." + std::string(str_of(map_of(parts.get(i)).get(sema_detail::la::NAME.code)));
        return pkg;
    }
    // A node's type head `name` (its NAME, unrewritten): for a qualified path
    // the last QUAL_PARTS segment, for a renamed import the item; pinned to the
    // package either names.
    void pin_type_head_(writ::TinyMapView node, std::string& name, std::optional<TypePin>& pin) {
        const std::string qp = qual_prefix_(name, node);
        if (!qp.empty()) {
            auto parts = arr_of(node.get(sema_detail::la::QUAL_PARTS.code));
            name = std::string(str_of(map_of(parts.get(parts.size() - 1)).get(sema_detail::la::NAME.code)));
        }
        if (auto hp = type_head_pkg_(name, qp)) pin.emplace(this, name, *hp);
    }
    // A pattern's enum / struct must be the (reference-peeled) scrutinee's, by
    // identity: a homonym in another package is another type (rustc E0308).
    // Homonyms are named with their packages.
    // G168-B (DIVERGENCES A17): `Vec::get(i) -> T` reads `self.ptr[i]` BY VALUE
    // behind a shared `&self`. For a move/Drop element that is a move-OUT of a
    // borrow (Rust's "cannot move out of index"): the copy aliases the still-owned
    // element, so the binding's Drop and the Vec's both free it. Judged on the
    // receiver of the method PICKED, so every road to `Vec::get` meets it: a
    // `Vec`/`&Vec`, one reached through a user `Deref` (`cell.borrow().get(i)`),
    // and the path call `Vec::get(&v, i)`. True when refused (reported).
    bool refuse_vec_get_move_(TypeRef recv_t) {
        TypeRef v = recv_t ? peel_refs_(recv_t) : recv_t;
        if (!v || !is_stdlib_vec(v) || TypeRef(v).type_args().size() != 1) return false;
        TypeRef elem = TypeRef(v).type_args()[0];
        if (!elem || !is_move_type(elem)) return false;
        error(std::format("cannot move a non-Copy element out of `Vec` via `get` (element type `{}` is not `Copy`): "
                          "this would alias the Vec's storage and double-free on drop. Use `.borrow(i)` for a "
                          "`&{}` reference, or `.remove(..)` / `.pop()` to take ownership.",
                          type_display(elem), type_display(elem)));
        return true;
    }
    static TypeRef peel_refs_(TypeRef t) {
        while (t && (t.kind() == LogosType::Kind::Ref || t.kind() == LogosType::Kind::MutRef) && t.pointee())
            t = t.pointee();
        return t;
    }
    void check_pattern_enum_scrut_(const SemaEnumInfo& pat_enum, std::string_view pat_name, TypeRef scrut) {
        const TypeRef st = peel_refs_(scrut);
        if (!st || st.kind() != LogosType::Kind::Enum) return;
        const SemaEnumInfo* se = enum_of(st).second;
        if (se ? se == &pat_enum : st.enum_name() == pat_name) return;
        if (st.enum_name() == pat_name)
            error(std::format("pattern: enum '{}.{}' != scrutinee '{}.{}'", pat_enum.package, pat_name,
                              st.pkg_name(), st.enum_name()));
        else
            error(std::format("pattern: enum '{}' != scrutinee '{}'", pat_name, type_str(scrut)));
    }
    template <bool PubCheck, class Map>
    auto lookup_qualified_(Map& m, std::string_view name)
        -> std::pair<std::string, typename Map::mapped_type*>
    {
        auto probe = [&](std::string_view pkg) -> typename Map::mapped_type* {
            DefId d = type_id(pkg, name);
            if (!d) return nullptr;
            auto it = m.find(d);
            return it == m.end() ? nullptr : &it->second;
        };
        if (const std::string* ppkg = pinned_type_pkg_(name)) {
            auto* v = probe(*ppkg);
            if (!v) return {std::string{}, nullptr};
            if constexpr (PubCheck)
                if (*ppkg != cur_package_) check_pub_access(v->vis, v->package, name, pkg_module_(*ppkg));
            return {*ppkg, v};
        }
        if (!cur_package_.empty())
            if (auto* v = probe(cur_package_)) return {cur_package_, v};
        if (auto ait = cur_imports_.item_aliases.find(std::string(name));
            ait != cur_imports_.item_aliases.end()) {
            const auto& [apkg, aitem] = ait->second;
            auto it = m.find(type_id(apkg, aitem));
            if (it == m.end()) return {std::string{}, nullptr};
            if constexpr (PubCheck) check_pub_access(it->second.vis, it->second.package, aitem, pkg_module_(apkg));
            return {apkg, &it->second};
        }
        // A type of ANOTHER kind this package declares under the name shadows
        // every import of it (Rust: one type namespace, the local item wins):
        // a local `enum Slot` is not an imported private `struct Slot`.
        if (!cur_package_.empty() && defs_.find(DefNs::Type, cur_package_, name))
            return {std::string{}, nullptr};
        // D4, V11: a glob brings in the types visible here; an inaccessible one
        // stands only when no other does, and then reports its privacy.
        const std::string* hidden = nullptr;
        for (auto& pkg : effective_import_pkgs()) {
            auto* v = probe(pkg);
            if (!v) continue;
            if (!item_visible_(v->vis, v->package)) { if (!hidden) hidden = &pkg; continue; }
            // §3.2b: `use pkg from <module>;` restricts a package's TYPES /
            // enums / traits (not just its free fns) to the named module —
            // skip a match imported `from` a different module than the one
            // owning this package. (pkg_module_ids_[pkg] is the package's
            // owning module.) Empty restriction map ⇒ no-op (common case).
            if (auto rit = cur_imports_.pkg_from_module_id.find(pkg);
                rit != cur_imports_.pkg_from_module_id.end()) {
                auto mit = pkg_module_ids_.find(pkg);
                std::string pkg_mod =
                    (mit != pkg_module_ids_.end()) ? mit->second : std::string{};
                if (pkg_mod != rit->second) continue;
            }
            if constexpr (PubCheck) refuse_ambiguous_import_(name, type_id(pkg, name), pkg);
            if constexpr (PubCheck) check_pub_access(v->vis, v->package, name, pkg_module_(pkg));
            return {pkg, v};
        }
        // #438: the ROOT (a declaration with no package) — a package-less file's
        // own items, which is where a `cur_package_`-less file finds itself, and
        // the compiler's built-in declarations. It is an identity like any
        // other, not the old "answer from whatever package registered first".
        if (auto* v = probe(std::string_view{})) return {std::string{}, v};
        if (hidden) {
            auto* v = probe(*hidden);
            if constexpr (PubCheck) check_pub_access(v->vis, v->package, name, pkg_module_(*hidden));
            return {*hidden, v};
        }
        return {std::string{}, nullptr};
    }
    std::pair<std::string, SemaStructInfo*> find_struct_by_name(std::string_view name) {
        return lookup_qualified_<true>(structs_, name);
    }
    // Pub-check-FREE struct lookup, for internal representation decisions (e.g.
    // the #[self_describing] flag) that may be consulted from a FOREIGN
    // package's monomorphisation/substitution context. The pub-checking
    // find_struct_by_name would emit a spurious "X is private" diagnostic when
    // such a query lands on a non-pub struct (e.g. ArcInner in logos.mem.sync)
    // — visibility is irrelevant to a layout/repr question. Prefers the
    // package-qualified key; falls back to the bare legacy slot.
    SemaStructInfo* find_struct_repr_(std::string_view pkg, std::string_view name) {
        auto it = structs_.find(type_id(pkg, name));
        if (it != structs_.end()) return &it->second;
        // #438: a package-less (root) declaration of the same name — the
        // builtin case. NOT another package's: that is the aliasing this class
        // is about.
        if (!pkg.empty()) {
            it = structs_.find(type_id({}, name));
            if (it != structs_.end()) return &it->second;
        }
        return nullptr;
    }
    // Same, for `#[zoned]` datatypes — the second registry a struct-kind
    // TypeRef can resolve into. LAYOUT queries take this path too: asking the
    // pub-checking, bare-name lookup makes a foreign package's private type
    // answer "unknown" (→ the {8,8} default) and makes two same-named types
    // from different packages alias onto whichever registered first.
    SemaStructInfo* find_datatype_repr_(std::string_view pkg, std::string_view name) {
        auto it = datatypes_.find(type_id(pkg, name));
        if (it != datatypes_.end()) return &it->second;
        if (!pkg.empty()) {
            it = datatypes_.find(type_id({}, name));
            if (it != datatypes_.end()) return &it->second;
        }
        return nullptr;
    }
    std::pair<std::string, SemaStructInfo*> find_datatype_by_name(std::string_view name) {
        return lookup_qualified_<true>(datatypes_, name);
    }
    // Pub-check-FREE, pkg-qualified enum lookup — the layout counterpart of
    // find_struct_repr_. Asking the pub-checking bare-name lookup made every
    // foreign package's enum answer "unknown": `Option<Location>` was sized
    // {8,8} instead of {32,8} and `PanicInfo` came out 24 against the object
    // file's 48. Found by the ledger check, not by a program.
    SemaEnumInfo* find_enum_repr_(std::string_view pkg, std::string_view name) {
        auto it = enums_.find(type_id(pkg, name));
        if (it != enums_.end()) return &it->second;
        if (!pkg.empty()) {
            it = enums_.find(type_id({}, name));
            if (it != enums_.end()) return &it->second;
        }
        return nullptr;
    }
    // The Rust prelude's variant names and the enum each belongs to (`None` /
    // `Some` of Option, `Ok` / `Err` of Result), or null. ONE table: every bare
    // prelude-variant route (expression and pattern) reads it, and each is taken
    // only when no fn or local of that name shadows it.
    static const char* prelude_variant_enum_(std::string_view name) {
        if (name == "None" || name == "Some") return "Option";
        if (name == "Ok" || name == "Err") return "Result";
        return nullptr;
    }
    // Pins a prelude variant's enum `en` to its lang item for the pin's scope:
    // the prelude's `Some` is logos.lang's, never a homonym `enum Option` in
    // scope (as in Rust, where a local `Option` shadows only the type name).
    void prelude_pin_(std::optional<TypePin>& pin, const char* en) {
        if (const LangItem* li = lang_item(en)) pin.emplace(this, en, li->package);
    }
    // The enum a lang item names (ADR 0030 L0), by identity — never a homonym in scope.
    std::pair<std::string, SemaEnumInfo*> lang_enum_(std::string_view lang) {
        const LangItem* li = lang_item(lang);
        if (!li) return {};
        auto it = enums_.find(defs_.find(DefNs::Type, li->package, li->name));
        return it == enums_.end() ? std::pair<std::string, SemaEnumInfo*>{}
                                  : std::pair<std::string, SemaEnumInfo*>{li->package, &it->second};
    }
    // A pattern's enum written as a path `pkg::Enum` (the HIR names lang items
    // so): that enum by identity, and `name` becomes its bare name. end() for
    // a single name.
    auto path_enum_(std::string& name) -> decltype(enums_.end()) {
        auto p = name.rfind("::");
        if (p == std::string::npos) return enums_.end();
        auto it = enums_.find(defs_.find(DefNs::Type, std::string_view(name).substr(0, p),
                                         std::string_view(name).substr(p + 2)));
        if (it != enums_.end()) name = name.substr(p + 2);
        return it;
    }
    std::pair<std::string, SemaEnumInfo*> find_enum_by_name(std::string_view name) {
        return lookup_qualified_<true>(enums_, name);
    }
    std::pair<std::string, SemaTraitInfo*> find_trait_by_name(std::string_view name) {
        // Unchecked: introspective probes ask it too; a WRITTEN trait name is
        // checked where it is written (trait_slot_name_, UFCS).
        SemaTraitInfo* ti = resolve_trait(name);
        return {ti ? ti->package : std::string{}, ti};
    }
    // P2-15 object-safety (dyn-compatibility, Rust E0038): a trait used as a
    // trait object (`&dyn`/`*dyn`/`Box<dyn>`) must be object-safe, else a method
    // has no vtable slot → crash on dispatch. Checked when a `dyn Trait` type is
    // resolved; reported once per offending trait (dedup set).
    std::set<std::string> dyn_safety_reported_;
    void check_trait_object_safe(const std::string& trait_name);
    std::string dyn_incompatibility_(const SemaTraitInfo& ti,
                                     std::set<const SemaTraitInfo*>& seen);
    // ADR 0057 D4. `r[Self]: DispatchFromDyn<r[dyn Tr]>`: `&Self` / `&mut Self` / a raw pointer to
    // Self, or a type whose lang `dispatch_from_dyn` impl takes Self as its pointee (`Box<Self>`)
    // or forwards to a dispatchable argument (`Pin<P>`).
    bool dispatch_from_dyn_(TypeRef r);
    // A vtable slot whose declared receiver is such a handle by value takes that handle (its
    // value with the metadata dropped), not a reference to the object.
    static bool dyn_slot_owns_receiver_(TypeRef self_formal);
    // `x` is the declared receiver `r` at Self = the object `x` holds (`Rc<dyn Tr>` for `Rc<Self>`).
    bool dyn_receiver_is_(TypeRef r, TypeRef x);
    // Scope-aware iterator into traits_: probes `cur_package_::name`, then each
    // imported/re-exported package, then the bare name (legacy slot). Same
    // resolution order as find_trait_by_name / lookup_qualified_, but returns
    // the map iterator so call sites that need the SemaTraitInfo in place
    // (collect_impl validation, method/assoc registration) keep working after
    // the B-mv-02 fix made a user trait that collides with an imported
    // same-name trait register under its package-qualified key only.
    // Resolves a WRITTEN trait name in the current scope, as Rust resolves a
    // path: a path (`pkg::Name`) names its trait; a single name is looked up
    // in the current package, then in each import (the prelude among them).
    // A package-less file's traits are the root's and are found by the first
    // step there. Nothing answers from a scope the name was not written in.
    const SemaTraitInfo* resolve_trait(std::string_view name) const {
        if (name.empty()) return nullptr;
        if (name.find("::") != std::string_view::npos) return trait_by_key(name);
        // A renamed alias (a block-local trait's `<outer>$T`, `use p.T as U`)
        // is the nearer name, as resolve_type_path_ takes it.
        if (renamed_alias_(name)) {
            const auto& target = cur_imports_.item_aliases.at(std::string(name));
            auto id = defs_.find(DefNs::Type, target.first, target.second);
            return id ? trait_info(id) : nullptr;
        }
        if (auto id = defs_.find(DefNs::Type, cur_package_, name); id)
            if (auto* ti = trait_info(id)) return ti;
        if (auto ait = cur_imports_.item_aliases.find(std::string(name));
            ait != cur_imports_.item_aliases.end()) {
            auto id = defs_.find(DefNs::Type, ait->second.first, ait->second.second);
            return id ? trait_info(id) : nullptr;
        }
        for (auto& pkg : effective_import_pkgs())
            if (auto id = defs_.find(DefNs::Type, pkg, name); id)
                if (auto* ti = trait_info(id)) return ti;
        return nullptr;
    }
    SemaTraitInfo* resolve_trait(std::string_view name) {
        if (name.empty()) return nullptr;
        if (name.find("::") != std::string_view::npos) return trait_by_key(name);
        // A renamed alias (a block-local trait's `<outer>$T`, `use p.T as U`)
        // is the nearer name, as resolve_type_path_ takes it.
        if (renamed_alias_(name)) {
            const auto& target = cur_imports_.item_aliases.at(std::string(name));
            auto id = defs_.find(DefNs::Type, target.first, target.second);
            return id ? trait_info(id) : nullptr;
        }
        if (auto id = defs_.find(DefNs::Type, cur_package_, name); id)
            if (auto* ti = trait_info(id)) return ti;
        if (auto ait = cur_imports_.item_aliases.find(std::string(name));
            ait != cur_imports_.item_aliases.end()) {
            auto id = defs_.find(DefNs::Type, ait->second.first, ait->second.second);
            return id ? trait_info(id) : nullptr;
        }
        SemaTraitInfo* hidden = nullptr;   // D4, V11: as lookup_qualified_'s glob tier
        for (auto& pkg : effective_import_pkgs())
            if (auto id = defs_.find(DefNs::Type, pkg, name); id)
                if (auto* ti = trait_info(id)) {
                    if (item_visible_(ti->vis, ti->package)) return ti;
                    if (!hidden) hidden = ti;
                }
        return hidden;
    }
    SemaTraitInfo* find_trait_iter_scoped(std::string_view name) { return resolve_trait(name); }
    // ADR 0030 Q1: the trait a trait slot names (impl header, bound, `dyn`,
    // `impl Trait`). NAME is the first segment, QUAL_PARTS the TRAIT_QUAL_SEG
    // rest (empty for a bare name); the last segment is the trait. A path that
    // names the trait the bare name resolves to here is spelled bare, as every
    // registry spells it; one naming another trait (a homonym's, or none) is
    // its key `pkg.path::Name`, which resolve_trait reads as a path.
    std::string trait_slot_name_(writ::TinyMapView n) {
        std::string out(str_of(n.get(sema_detail::la::NAME.code)));
        auto parts = arr_of(n.has_key(sema_detail::la::QUAL_PARTS) ? n.get(sema_detail::la::QUAL_PARTS.code)
                                                                   : writ::AnyVal{});
        if (parts.size() != 0) {
            std::string pkg = out;
            for (uint64_t i = 0; i + 1 < parts.size(); ++i)
                pkg += "." + std::string(str_of(map_of(parts.get(i)).get(sema_detail::la::NAME.code)));
            std::string name(str_of(map_of(parts.get(parts.size() - 1)).get(sema_detail::la::NAME.code)));
            std::string key = pkg + "::" + name;
            auto* named = resolve_trait(key);
            out = named && named == resolve_trait(name) ? name : key;
        }
        check_trait_access_(resolve_trait(out));
        return out;
    }
    // ADR 0054 D3: a trait named at a site, rustc E0603 "trait `Tr` is private".
    void check_trait_access_(const SemaTraitInfo* ti) {
        if (ti) check_pub_access(ti->vis, ti->package, ti->name, pkg_module_(ti->package));
    }
    // Canonical registry key for a trait NAME as resolved in the current scope:
    // the bare name for a trait that uniquely owns the bare slot (no behaviour
    // change vs the legacy registry), or `pkg::Name` for a same-name trait that
    // a B-mv-02 collision pushed under its package-qualified key. Use this
    // wherever a trait name is composed into a registry key (impls_, coherence,
    // assoc) or looked up, so a user trait and a same-named stdlib/prelude trait
    // route to DISTINCT entries. Falls back to the bare name when unresolved
    // (forward refs / not-yet-collected) — callers then behave as before.
    // ── The IMPL-REGISTRY identity of a trait, ALWAYS package-qualified ──
    //
    // ⚠ A REGISTRY KEY IS NOT AN IDENTITY, and conflating them was a live
    // defect. `canonical_trait_name` returns the traits_ KEY, which is the BARE
    // name for whichever homonym owns the bare slot. Using that as the impl-key
    // identity means the incumbent's identity key is `Hash::i64` — the exact
    // string every OTHER homonym's impl is also filed under as its raw
    // bare-text alias. So a bound over the incumbent hit the newcomer's alias,
    // and vice versa.
    // MEASURED: an archive declaring `trait Hash` + `pub fn ord2_tag<T: Hash>`,
    // consumer calls `ord2_tag(5i64)` ⇒ admitted, then
    //   error: 'func.call' op 'i64__tag' does not reference a valid function
    // while the control (archive trait renamed `MyHash`) refuses cleanly, rc 1.
    // The identity below is `pkg::Name` for EVERY trait that resolves, so it
    // can never equal another trait's bare alias, and the raw key keeps serving
    // the ~50 bare-text probes untouched.
    // Composed structurally from the trait's own `package` + `name`, NOT by
    // probing the key for a `::` substring — a substring test over a key space
    // is the shape that produced the separator-class bug.
    std::string impl_key_trait(std::string_view regkey) const {
        const auto* ti = trait_by_key(regkey);
        if (!ti || ti->package.empty() || ti->name.empty()) return std::string(regkey);
        return sema_key(ti->package, ti->name);
    }
    // ── THE `Copy` MARKER IS A LANG ITEM, NOT A SPELLING ────────────────
    // `logos.lang.clone::Copy`. A user's own `trait Copy` conferred Copy-ness
    // at eleven sites in five layers — the same identity argument that landed
    // for `Drop` in 72c072095. ⚠ AN UNRESOLVABLE KEY IS A WILDCARD: this test
    // may only ever NARROW, because losing a real seed is an OVER-REFUSAL and
    // A16/A17 are one knot. Ground, doors and measurements: PROBES.md
    // 2026-09-10f.
    static std::string_view trait_last_seg(std::string_view s) noexcept {
        auto p = s.find_last_of(":.");
        return p == std::string_view::npos ? s : s.substr(p + 1);
    }
    // Is the trait a registry key names the lang item `lang` (ADR 0030 L0)?
    // NARROW-ONLY: an unresolvable key matches on the item's NAME alone (a
    // wildcard — losing a real seed is an over-refusal); an undeclared lang
    // item is no trait at all.
    bool trait_key_is_lang_item(std::string_view regkey, std::string_view lang) const {
        const LangItem* li = lang_item(lang);
        if (!li || li->target != AttrTarget::Trait) return false;
        const auto* ti = trait_by_key(regkey);
        if (!ti) return trait_last_seg(regkey) == li->name;
        return ti->name == li->name && (ti->package.empty() || ti->package == li->package);
    }
    // The Fn family's lang names, by the trait's written name.
    static std::string_view fn_family_lang(std::string_view name) noexcept {
        return name == "Fn" ? "fn" : name == "FnMut" ? "fn_mut" : name == "FnOnce" ? "fn_once" : "";
    }
    // A written name plus the identity captured for it at collect time
    // (`TraitBound::canonical_trait`, `SemaImplInfo::canonical_trait`). The
    // canonical half is the registry KEY, which is bare for whichever homonym
    // holds the bare slot — so the resolution above still decides.
    bool bound_is_copy_lang_item(std::string_view written,
                                 std::string_view canonical) const {
        if (trait_last_seg(written) != "Copy" &&
            trait_last_seg(canonical) != "Copy") return false;
        return trait_key_is_lang_item(canonical.empty() ? written : canonical, "copy");
    }

    // `logos.lang.ops::Deref`/`DerefMut`. PROBES.md 2026-09-10h.
    bool bound_is_deref_lang_item(std::string_view written,
                                  std::string_view canonical,
                                  std::string_view item) const {
        if (trait_last_seg(written) != item &&
            trait_last_seg(canonical) != item) return false;
        return trait_key_is_lang_item(canonical.empty() ? written : canonical,
                                      item == "Deref" ? "deref" : "deref_mut");
    }

    // The path of the trait a written name denotes here, or the name itself
    // when it denotes none (the bound then refuses as unknown).
    // E0659 for a trait name the USER wrote (impl header, bound, `dyn`):
    // resolve_trait itself also answers the compiler's own spelled probes.
    void refuse_ambiguous_trait_(std::string_view name) {
        if (name.empty() || name.find("::") != std::string_view::npos) return;
        if (defs_.find(DefNs::Type, cur_package_, name)) return;
        if (cur_imports_.item_aliases.count(std::string(name))) return;
        for (auto& pkg : effective_import_pkgs())
            if (auto id = defs_.find(DefNs::Type, pkg, name); id && trait_info(id) && type_def_pub_(id)) {
                refuse_ambiguous_import_(name, id, pkg);
                return;
            }
    }
    // The trait a trait-object type names — by the package the type carries,
    // else by its name in this scope.
    SemaTraitInfo* trait_of_object_(TypeRef t) {
        std::string n(TypeRef(t).trait_name());
        if (n.empty()) return nullptr;
        if (auto pk = TypeRef(t).pkg_name(); !pk.empty())
            if (auto* ti = trait_info(trait_def_of_key(std::string(pk) + "::" + n))) return ti;
        return resolve_trait(n);
    }
    // A trait is in scope through `use pkg.Trait as Alias;` too (Rust).
    bool trait_aliased_(const std::string& pkg, std::string_view trait) const {
        if (auto sep = trait.rfind("::"); sep != std::string_view::npos) trait = trait.substr(sep + 2);
        for (auto& [alias, target] : cur_imports_.item_aliases)
            if (target.first == pkg && target.second == trait) return true;
        return false;
    }
    // `use pkg.Trait as Alias;`: a site that keys the impl / bound registries
    // by the written trait name takes the alias's target registry key instead.
    // A same-name `use pkg.Trait as Trait;` needs nothing: the bare name
    // resolves through the alias wherever it is looked up.
    std::string dealias_trait_name_(std::string_view name) {
        if (auto it = cur_imports_.item_aliases.find(std::string(name));
            it != cur_imports_.item_aliases.end() && it->second.second != name)
            if (auto* ti = resolve_trait(name)) return trait_path(*ti);
        return std::string(name);
    }
    bool renamed_alias_(std::string_view name) const {
        auto it = cur_imports_.item_aliases.find(std::string(name));
        return it != cur_imports_.item_aliases.end() && it->second.second != name;
    }
    std::string canonical_trait_name(std::string_view name) {
        if (auto* ti = resolve_trait(name)) return trait_path(*ti);
        return std::string(name);
    }
    // ── Trait identity for the mono-time trait QUERY intrinsics ──────────
    // `has_trait::<T, Tr>()` and `has_trait_of::<Tr>(t)` carry the trait to
    // mono as a STRING argument. That string is now the trait's IDENTITY — the
    // traits_ registry key — not the spelling written at the query site, and
    // mono's fact table is keyed by the same identity (impl_keys::
    // CANONICAL_TRAIT → Mono::concrete_impls_, a PAIR). So two packages that
    // each declare `trait Hash` are two traits with two fact sets, and a query
    // naming one cannot read the other's impls.
    // What is still refused, and why:
    //   · a name that denotes NO trait anywhere — it would otherwise be
    //     answered `false`, or even `true` when some unrelated impl happens to
    //     be keyed under that spelling;
    //   · a name that denotes SEVERAL traits and does not resolve to any of
    //     them in this scope (neither local, nor imported, nor the bare slot).
    // ⚠ THE "RESIDUAL" THAT USED TO BE CLAIMED HERE WAS RE-MEASURED AND IS
    // GONE. It read: mono also inserts each fact under the impl's BARE
    // spelling as an alias, so a query naming the bare-slot trait still sees a
    // homonym's impls. That alias was retired in Mono::Mono after
    // tests/logos/pass/trait_ident_pkg_chain.logos (three packages, two binary
    // archives) measured the mirror direction ANSWERING CORRECTLY with the
    // alias still in place. What the same probe DID reproduce is on the BOUND
    // side and does not pass through this function: `impls_` is keyed by the
    // RAW trait spelling in SemaChecker::collect_impl, so one key space holds
    // two homonym traits and a generic bound admits the wrong trait's
    // concretes. See that fixture's header and the comment at the retired
    // alias in mono.cpp.
    // ⚠ NOT an import check. Resolution falls back to the bare slot exactly
    // as find_trait_iter_scoped does, so a module that does NOT import the
    // trait's package keeps answering — capability is a property of the type,
    // not of the asker's import view (tests/logos/pass/
    // meta_trait_query_without_import.logos and ..._emit_import_view.logos
    // pin that, and both must stay green).
    // Every traits_ key spelling `name` bare or as `pkg::name`.
    std::vector<std::string> trait_keys_spelling(std::string_view name) const {
        std::vector<std::string> out;
        if (name.empty()) return out;
        for (auto& [id, ti] : traits_)
            if (ti.name == name) out.push_back(trait_path(ti));
        // traits_ is a hash map: sort so the DIAGNOSTIC is byte-stable across
        // runs and a fail fixture can pin the trait list it names.
        std::sort(out.begin(), out.end());
        return out;
    }
    // Resolve the trait NAME written at a query site to the trait IDENTITY that
    // mono's fact table is keyed by, or refuse loudly. `intrinsic` is spelled
    // into the message. Returns nullopt iff a diagnostic was emitted.
    std::optional<std::string>
    resolve_trait_query_name(std::string_view intrinsic, std::string_view name) {
        auto keys = trait_keys_spelling(name);
        if (keys.size() == 1) {
            // Unique spelling: use THAT key even when scoped resolution would
            // miss it (a trait living only under `pkg::Name` whose package the
            // asker does not import). Import-invariant by construction.
            return keys[0];
        }
        if (!keys.empty()) {
            // Several traits share the bare spelling. Resolve exactly as any
            // other trait name in this scope does — local package, then
            // imports, then the bare slot.
            std::string canon = canonical_trait_name(name);
            if (std::find(keys.begin(), keys.end(), canon) != keys.end())
                return canon;
        }
        if (keys.empty()) {
            std::string where = cur_package_.empty()
                ? std::string("the global trait registry")
                : std::format("package '{}'", cur_package_);
            std::string imps;
            for (auto& p : effective_import_pkgs()) {
                if (!imps.empty()) imps += ", ";
                imps += p;
            }
            error(std::format(
                "{}: '{}' does not name a trait; looked in {}, imported packages [{}], "
                "and the global trait registry",
                intrinsic, name, where, imps));
            return std::nullopt;
        }
        // keys.size() > 1 and none of them is what the name resolves to here:
        // the query names several traits and no scope rule picks one.
        //
        // ⚠ BELIEVED UNREACHABLE, AND THAT BELIEF IS ARGUED, NOT MEASURED — which
        // is why the branch stays. The argument: `collect_trait` (sema_collect.cpp,
        // the B-mv-02 block) registers a `pkg::Name` key ONLY when a bare incumbent
        // already holds the slot, so whenever `trait_keys_spelling` returns >1 the
        // bare key is among them; and `canonical_trait_name`'s last step is
        // `traits_.find(name)` on exactly that bare key, which therefore succeeds.
        // No input was constructed that reaches here, and nothing asserts the
        // message below.
        // ⚠ A green corpus is the ABSENCE OF A WITNESS, not a proof — this arc
        // already shipped one false unreachability claim ("there is no char fixture
        // that reds this line"; there was). So: do NOT delete this on the strength
        // of a green run. If it ever fires, the invariant above has changed —
        // some path now registers a `pkg::Name` trait with no bare incumbent —
        // and THAT is the thing to go and read, not this diagnostic.
        std::string list;
        for (auto& k : keys) {       // paths: `pkg::Name`
            if (!list.empty()) list += ", ";
            list += k;
        }
        error(std::format(
            "{}: trait name '{}' is ambiguous — it names {} distinct traits ({}) "
            "and resolves to none of them in this scope",
            intrinsic, name, keys.size(), list));
        return std::nullopt;
    }
    bool has_struct(std::string_view name)   { return find_struct_by_name(name).second   != nullptr; }
    bool has_datatype(std::string_view name) { return find_datatype_by_name(name).second != nullptr; }
    bool has_enum(std::string_view name)     { return find_enum_by_name(name).second     != nullptr; }

    // ── Type parameter helpers ────────────────────────────────────

    // B64: compute per-struct/enum variance via fixed-point over field types.
    // Populates variance_table_ keyed by "pkg.Name" with VarianceMap entries
    // using `#i` (type param i) and `@i` (lifetime param i) as keys.
    void compute_variances();
    // The fixpoint's answer for one type definition, as lir VARIANCES spells it
    // ("cx|i": type params, '|', lifetime params); empty when it has none.
    std::string variance_code_(const std::string& pkg, const std::string& name) const {
        auto it = variance_table_.find(pkg.empty() ? name : pkg + "." + name);
        if (it == variance_table_.end()) return {};
        auto ch = [](Variance v) { return v == Variance::Co ? 'c' : v == Variance::Contra ? 'x'
                                        : v == Variance::Inv ? 'i' : 'b'; };
        std::string tps, lts;
        for (size_t i = 0;; ++i) { auto v = it->second.find("#" + std::to_string(i)); if (v == it->second.end()) break; tps += ch(v->second); }
        for (size_t i = 0;; ++i) { auto v = it->second.find("@" + std::to_string(i)); if (v == it->second.end()) break; lts += ch(v->second); }
        if (tps.empty() && lts.empty()) return {};
        return tps + "|" + lts;
    }

    // THE CALL'S OWN BINDER (2026-08-31n). `compute_variances` answers per TYPE
    // DEFINITION; a fn's binder has no entry, which is why the meet at the call
    // could not be guarded. Composes `variance_in_type` over the parameter
    // types and the return type at ambient Co. Defined beside compute_variances
    // in sema.cpp — `variance_in_type` is file-local there.
    std::optional<Variance> fn_binder_variance_(const std::vector<TypeRef>& param_types,
                                                TypeRef ret, const std::string& lt);

    std::vector<std::string> read_lifetime_params(writ::TinyMapView node);
    // B65: read declared outlives bounds. Returns (long, short) pairs from
    // `'long: 'short` clauses (in fn/struct/enum/impl header or where).
    // Scans node.TYPE_PARAMS items (LIFETIME_PARAM with non-empty ITEMS).
    std::vector<std::pair<std::string, std::string>>
        read_lifetime_outlives(writ::TinyMapView node);
    std::vector<std::pair<std::string, std::string>>
        read_lifetime_outlives_from(writ::TinyMapView node, int32_t field_code);
    std::vector<TypeParam> read_type_params_from(writ::TinyMapView node, int32_t field_code);
    std::vector<TypeParam> read_type_params(writ::TinyMapView node);
    bool tuple_dst_tail_ok_ = false;   // the next TUPLE_TYPE is a reference's pointee (its last field may be unsized)
    void fill_bound_trait_defaults_(std::vector<TypeParam>& tps);
    void fold_where_bounds(writ::TinyMapView node, std::vector<TypeParam>& result);
    void check_generic_param_order_(writ::TinyMapView tplist, writ::ArrayView tpitems);
    void read_hrtb_binders_(writ::TinyMapView owner, std::vector<std::string>& out);
    void fold_projection_where_(writ::TinyMapView proj, writ::TinyMapView constraint,
                                std::vector<TypeParam>& result);
    void check_drop_impl_wf(const std::string& target, TypeRef target_resolved,
                            const std::vector<TypeParam>& impl_tps, writ::TinyMapView node);
    bool explicit_destructor_call(TypeRef recv_type);
    // Read type_args + assoc_eqs from a TRAIT_BOUND node's TYPE_PARAMS slot.
    // ASSOC_EQ_BIND items go to assoc_eqs; everything else is resolved as a type.
    void read_trait_bound_args(writ::TinyMapView bnode, TraitBound& tb);
    // Phase 1: post-process collected bounds. Walks `tp.bounds` and:
    //   - for each bound with `is_relaxed=true`, validates `trait_name=="Sized"`
    //     (otherwise emits an error: only `?Sized` is permitted);
    //   - clears `tp.implicit_sized` when `?Sized` was seen;
    //   - removes the relaxed entries from `tp.bounds` so downstream code
    //     sees only positive bounds.
    // Call this once per type param after all bounds (including `where`
    // clause additions) have been collected.
    void finalize_relaxed_bounds(TypeParam& tp);


    // Save-and-restore stack so shadowing (e.g. trait<T> + method<T>) doesn't
    // wipe the outer binding on pop. Each push records the old value (if any)
    // keyed by call site (vector address); pop restores in reverse order.
    struct ShadowFrame {
        std::string name;
        TypeRef old_type = nullptr;
        bool had_type = false;
        std::vector<TraitBound> old_bounds;
        bool had_bounds = false;
        // Phase 1B-9: shadow the `?Sized` flag too — without this, popping
        // a frame whose param had relaxed-Sized would leave the outer
        // binding (if any) clobbered.
        bool was_relaxed_sized = false;
        std::vector<std::string> old_lt_outlives;
        bool had_lt_outlives = false;
        bool was_variadic = false;
    };
    std::vector<std::vector<ShadowFrame>> type_param_shadow_stack_;
    // The in-scope type params that are variadic packs (`T...`).
    StrSet current_variadic_tps_;
    // The in-scope type params' LIFETIME bounds (`T: 'a`), keyed by param name.
    // The trait half of a bound has ridden `current_type_bounds_` since Phase 1B;
    // the lifetime half was read by nobody, so a callee's `T: 'a` obligation at a
    // bare-TypeVar type argument — which is the CALLER's to discharge — had no
    // caller env to consult. Read by check_type_bounds' caller-env arm.
    logos::compiler::StrMap<std::vector<std::string>> current_type_lt_outlives_;
    // Implied `T: 'a` bounds of the impl header whose trait defaults are being
    // synthesised; not shadowed by push/pop_type_params.
    logos::compiler::StrMap<std::vector<std::string>> implied_type_lt_outlives_;

    // ── THE IMPLIED TYPE-OUTLIVES BOUND: `x: &'a T` MEANS `T: 'a` ───────
    // Rust does not make a caller write `where T: 'a` when its own signature
    // already forces it: a parameter of type `&'a T` is well-formed only if
    // `T: 'a`, so the bound is IMPLIED, and it discharges a callee's `T: 'x`
    // exactly like a written one. `compute_fn_lifetime_outlives`' walk_implied
    // reads this same shape but emits only REGION pairs (`'a: 'b`) and drops
    // the type-param half, so a type param bounded solely by a reference in
    // the signature looked to every consumer like a param with no bound.
    // Without this,
    //     fn caller<'a, T>(v: &'a T) { callee(v); }   // callee wants `T: 'x`
    // is refused, and it is legal Rust.
    //
    // ⚠ MUST RUN BEFORE `push_type_params`, which is what captures the env.
    // An ELIDED lifetime deposits `'_`: the bound EXISTS — which is what the
    // consumer asks — but names no region, which is exactly the state of
    // knowledge here. The direction is permissive by construction: an implied
    // bound can only discharge an obligation, never create one.
    void deposit_implied_type_outlives(const std::vector<TypeRef>& ptypes,
                                       TypeRef ret,
                                       std::vector<TypeParam>& tps) {
        if (tps.empty()) return;
        std::function<void(TypeRef, const std::string&)> walk =
            [&](TypeRef t, const std::string& under) {
            if (!t) return;
            auto kind = t.kind();
            if (kind == LogosType::Kind::TypeVar) {
                if (under.empty()) return;
                std::string tvn(t.type_var_name());
                for (auto& tp : tps) {
                    if (tp.name != tvn) continue;
                    for (auto& e : tp.lifetime_outlives) if (e == under) return;
                    tp.lifetime_outlives.push_back(under);
                    return;
                }
                return;
            }
            if (kind == LogosType::Kind::Ref || kind == LogosType::Kind::MutRef) {
                std::string my_lt(t.lifetime());
                std::string next = my_lt.empty() ? std::string("'_") : my_lt;
                if (next == "'_" && !under.empty()) next = under;
                walk(t.pointee(), next);
                return;
            }
            if (kind == LogosType::Kind::Struct || kind == LogosType::Kind::ZonedStruct ||
                kind == LogosType::Kind::Enum)
                expand_wf_preds(t, [&](TypeRef ty, const std::string& r) { walk(ty, r); },
                                [](const std::string&, const std::string&) {}, /*minted_ok=*/true);
            if (t.pointee()) walk(t.pointee(), under);
            if (t.elem())    walk(t.elem(), under);
            for (auto a : t.type_args())      walk(a, under);
            for (auto e : t.tuple_elems())    walk(e, under);
            for (auto c : t.closure_params()) walk(c, under);
            if (t.closure_ret()) walk(t.closure_ret(), under);
        };
        for (auto& pt : ptypes) walk(pt, "");
        walk(ret, "");
    }

    // A trait default's own type parameters renamed apart from the impl's
    // (spelling -> name) while that default is collected or lowered INTO the
    // impl: `fn mp<B, F>` under `impl<I, F, B> It for Mp<I, F, B>` names two
    // other parameters (Rust: the trait's scope never sees the impl's).
    logos::compiler::StrMap<std::string> dm_tparam_alias_;
    std::string dm_alias_of_(std::string_view spelled) const {
        auto it = dm_tparam_alias_.find(std::string(spelled));
        return it == dm_tparam_alias_.end() ? std::string(spelled) : it->second;
    }
    // The default's own type parameters that a spelling of the impl would
    // capture — an impl parameter, or a parameter the target struct declares
    // (the method-call path binds the receiver's by its declared names) —
    // renamed apart for its synthesis into that impl.
    logos::compiler::StrMap<std::string> dm_alias_for_(const std::vector<TypeParam>& own,
                                                       const std::vector<TypeParam>& impl_tps,
                                                       TypeRef self_t) const {
        logos::compiler::StrMap<std::string> out;
        const SemaStructInfo* si = self_t ? get_struct_si(self_t) : nullptr;
        auto taken = [&](const std::string& n) {
            for (auto& itp : impl_tps) if (itp.name == n) return true;
            if (si) for (auto& stp : si->type_params) if (stp.name == n) return true;
            return false;
        };
        for (auto& tp : own)
            if (!tp.is_const && taken(tp.name)) out[tp.name] = tp.name + "__dflt";
        return out;
    }
    void push_type_params(const std::vector<TypeParam>& tps) {
        type_param_shadow_stack_.emplace_back();
        auto& frames = type_param_shadow_stack_.back();
        frames.reserve(tps.size());
        for (auto& tp : tps) {
            ShadowFrame f;
            f.name = tp.name;
            auto it = current_type_params_.find(tp.name);
            if (it != current_type_params_.end()) { f.had_type = true; f.old_type = it->second; }
            auto bit = current_type_bounds_.find(tp.name);
            if (bit != current_type_bounds_.end()) { f.had_bounds = true; f.old_bounds = bit->second; }
            f.was_relaxed_sized = current_type_relaxed_sized_.count(tp.name) != 0;
            f.was_variadic = current_variadic_tps_.count(tp.name) != 0;
            if (tp.is_variadic) current_variadic_tps_.insert(tp.name);
            else                current_variadic_tps_.erase(tp.name);
            {
                auto lit = current_type_lt_outlives_.find(tp.name);
                if (lit != current_type_lt_outlives_.end()) {
                    f.had_lt_outlives = true; f.old_lt_outlives = lit->second;
                }
            }
            frames.push_back(std::move(f));
            if (tp.is_const) {
                LogosTypeBuilder c; c.kind = LogosType::Kind::ConstVar;
                c.type_var_name = tp.name;
                c.pointee = tp.const_type;
                current_type_params_[tp.name] = pool_->alloc(std::move(c));
            } else {
                current_type_params_[tp.name] = make_typevar(tp.name);
            }
            if (!tp.bounds.empty()) {
                current_type_bounds_[tp.name] = tp.bounds;
            } else {
                current_type_bounds_.erase(tp.name);
            }
            if (auto ait = assumed_param_bounds_.find(tp.name); ait != assumed_param_bounds_.end()) {
                auto& v = current_type_bounds_[tp.name];
                v.insert(v.end(), ait->second.begin(), ait->second.end());
            }
            // Phase 1B-9: track `?Sized` opt-out per name. `implicit_sized`
            // was cleared by finalize_relaxed_bounds when `T: ?Sized` is
            // parsed.
            if (!tp.implicit_sized)
                current_type_relaxed_sized_.insert(tp.name);
            else
                current_type_relaxed_sized_.erase(tp.name);
            if (!tp.lifetime_outlives.empty())
                current_type_lt_outlives_[tp.name] = tp.lifetime_outlives;
            else
                current_type_lt_outlives_.erase(tp.name);
        }
        // A renamed parameter answers to its spelling too (its own TypeVar), pushed after
        // the names: a trait default's `B` shadows the impl's `B` it was renamed apart from.
        for (auto& tp : tps) {
            if (tp.spelling.empty()) continue;
            ShadowFrame f;
            f.name = tp.spelling;
            auto it = current_type_params_.find(tp.spelling);
            if (it != current_type_params_.end()) { f.had_type = true; f.old_type = it->second; }
            auto bit = current_type_bounds_.find(tp.spelling);
            if (bit != current_type_bounds_.end()) { f.had_bounds = true; f.old_bounds = bit->second; }
            f.was_relaxed_sized = current_type_relaxed_sized_.count(tp.spelling) != 0;
            f.was_variadic = current_variadic_tps_.count(tp.spelling) != 0;
            if (auto lit = current_type_lt_outlives_.find(tp.spelling); lit != current_type_lt_outlives_.end()) {
                f.had_lt_outlives = true; f.old_lt_outlives = lit->second;
            }
            frames.push_back(std::move(f));
            current_type_params_[tp.spelling] = make_typevar(tp.name);
        }
    }
    // An impl header's `where` clause folded onto its (already pushed) type
    // parameters: `impl<X, Y> Tr for P<X, Y> where X: A` bounds X exactly as
    // `impl<X: A, Y>` does. The params must be in scope first so a bound's
    // arguments can name a sibling. Refreshes the pushed frame's bounds in place.
    // A header's `where` items whose subject is a projection (`I::Item: Clone`),
    // resolved with the impl's parameters in scope.
    bool proj_where_holds_(const SemaImplInfo& impl, TypeRef proj, const std::string& trait);
    bool assumed_bound_implies_(const std::vector<TraitBound>& assumed, const std::string& trait);
    void check_member_attr_(writ::TinyMapView ann);
    writ::AnyVal const_struct_as_pattern_(writ::TinyMapView e, int32_t name_pat_code, int d);
    const std::vector<TraitBound> no_bounds_;
    std::vector<std::pair<TypeRef, TraitBound>> read_proj_where_(writ::TinyMapView node);
    std::vector<std::pair<TypeRef, TraitBound>> read_concrete_where_(writ::TinyMapView node,
                                                                    const std::vector<TypeParam>& tps);
    void check_concrete_where_at_call_(const std::string& callee, const SemaFuncInfo& fi,
                                       const std::vector<TypeRef>& type_args);
    void fold_impl_where_bounds_(writ::TinyMapView node, std::vector<TypeParam>& tps) {
        // A subject that is not one of these params (`where Self: Sized`) is
        // not this fold's question.
        const bool saved_defer = where_subject_check_deferred_;
        where_subject_check_deferred_ = true;
        fold_where_bounds(node, tps);
        where_subject_check_deferred_ = saved_defer;
        for (auto& tp : tps) {
            finalize_relaxed_bounds(tp);
            if (!tp.bounds.empty()) current_type_bounds_[tp.name] = tp.bounds;
            if (!tp.implicit_sized) current_type_relaxed_sized_.insert(tp.name);
            if (!tp.lifetime_outlives.empty())
                current_type_lt_outlives_[tp.name] = tp.lifetime_outlives;
        }
    }
    // The type parameters and the regions a type is made of, for `Self: 'a`.
    void collect_outlives_components_(TypeRef t, std::vector<std::string>& tvars, std::vector<std::string>& regions,
                                      int d = 0) {
        if (!t || d > 16) return;
        auto add = [&](std::string_view lt) {
            if (!lt.empty() && lt != "'_" && lt != "_" && !outlives_is_static(std::string(lt)))
                regions.emplace_back(lt);
        };
        if (t.kind() == LogosType::Kind::TypeVar) { tvars.emplace_back(t.type_var_name()); return; }
        if (t.kind() == LogosType::Kind::Ref || t.kind() == LogosType::Kind::MutRef) add(t.lifetime());
        for (auto& lt : t.lifetime_args()) add(lt);
        if (t.pointee()) collect_outlives_components_(t.pointee(), tvars, regions, d + 1);
        if (t.elem()) collect_outlives_components_(t.elem(), tvars, regions, d + 1);
        for (auto a : t.type_args()) collect_outlives_components_(a, tvars, regions, d + 1);
        for (auto e : t.tuple_elems()) collect_outlives_components_(e, tvars, regions, d + 1);
    }
    // A method lowered with its impl's parameters in front: `tps` keeps the
    // method's own, and the impl's list is returned with the lifetime bounds
    // the method adds to them (`where A: 'a`), which mono carries to the instance.
    std::vector<TypeParam> split_inherited_tparams_(std::vector<TypeParam>& tps,
                                                    const std::vector<TypeParam>& inherited) {
        std::vector<TypeParam> out = inherited, own;
        for (auto& tp : tps) {
            auto it = std::find_if(out.begin(), out.end(), [&](const TypeParam& i) { return i.name == tp.name; });
            if (it == out.end()) { own.push_back(tp); continue; }
            for (auto& lt : tp.lifetime_outlives)
                if (std::find(it->lifetime_outlives.begin(), it->lifetime_outlives.end(), lt) ==
                    it->lifetime_outlives.end())
                    it->lifetime_outlives.push_back(lt);
        }
        tps = std::move(own);
        return out;
    }
    void pop_type_params(const std::vector<TypeParam>& /*tps*/) {
        if (type_param_shadow_stack_.empty()) return;
        auto& frames = type_param_shadow_stack_.back();
        for (auto rit = frames.rbegin(); rit != frames.rend(); ++rit) {
            if (rit->had_type) current_type_params_[rit->name] = rit->old_type;
            else               current_type_params_.erase(rit->name);
            if (rit->had_bounds) current_type_bounds_[rit->name] = rit->old_bounds;
            else                 current_type_bounds_.erase(rit->name);
            if (rit->was_relaxed_sized) current_type_relaxed_sized_.insert(rit->name);
            else                        current_type_relaxed_sized_.erase(rit->name);
            if (rit->was_variadic) current_variadic_tps_.insert(rit->name);
            else                   current_variadic_tps_.erase(rit->name);
            if (rit->had_lt_outlives) current_type_lt_outlives_[rit->name] = rit->old_lt_outlives;
            else                      current_type_lt_outlives_.erase(rit->name);
        }
        type_param_shadow_stack_.pop_back();
    }

    // ── Sema-side type substitution (TypeVar → concrete) ────────────

    using SemaSubst = logos::compiler::StrMap<TypeRef>;

    // The expected type an ARGUMENT mismatch names. The callee's region binders
    // are instantiated at the call (Rust: fresh region variables), so the caller
    // never sees the callee's `'a`: rustc prints `&Vec<i64>` for a formal
    // declared by `impl<'a, T> IntoIterator for &'a Vec<T>`. They print elided.
    // Erased on the DECLARED formal, before the type substitution, so a region
    // the caller wrote inside a type argument keeps its name. Display only; the
    // check keeps the formal it was given.
    TypeRef call_param_shown_(TypeRef declared, const std::vector<std::string>& lifetime_params,
                              const std::vector<TypeRef>& param_types, TypeRef ret,
                              const SemaSubst& s = {}) {
        if (!declared) return declared;
        SemaLifetimeSubst ls;
        for (auto& r : call_region_binders_(lifetime_params, param_types, ret)) ls[r] = "";
        TypeRef t = ls.empty() ? declared : subst_type_sema(declared, {}, ls);
        return s.empty() ? t : subst_type_sema(t, s);
    }

    TypeRef subst_type_sema(TypeRef t, const SemaSubst& s,
                                      const SemaLifetimeSubst& ls = {});

    // ── Compatibility ────────────────────────────────────────────
    bool compat(TypeRef from, TypeRef to) const {
        return types_compatible(from, to);
    }
    // B64: post-compat variance gate. Returns true when `from` is variance-
    // compatible with `to`. `permissive` (default true) forwards to outlives()
    // — false at body sites where lifetimes are fn-scope-fixed.
    bool variance_ok(TypeRef from, TypeRef to, bool permissive = true) const {
        if (!from || !to) return true;
        auto adj = outlives_adj(current_outlives_);
        return subtype(from, to, adj, variance_table_, /*depth=*/0, permissive);
    }
    // A static item's elided regions are 'static (Rust items.static). PROBES.md 2026-09-13d-staticdemand.
    // `through_adts`: an associated const's `Option<&str>` too (2026-09-13f-declarrivalland).
    TypeRef static_item_regions_(TypeRef t, bool through_adts = false) {
        if (!t) return t;
        using K = LogosType::Kind;
        const auto k = TypeRef(t).kind();
        auto fill = [](std::string_view lt) {
            return (lt.empty() || lt_is_minted(lt)) ? std::string("'static") : std::string(lt);
        };
        if (k == K::Ref || k == K::MutRef)
            return make_ref(k == K::MutRef, static_item_regions_(TypeRef(t).pointee(), through_adts),
                            fill(TypeRef(t).lifetime()));
        if (k == K::Array)
            return make_array(static_item_regions_(TypeRef(t).elem(), through_adts), TypeRef(t).arr_size(),
                              std::string_view(TypeRef(t).arr_size_var()));
        if (k == K::Tuple) {
            std::vector<TypeRef> es;
            for (auto e : TypeRef(t).tuple_elems()) es.push_back(static_item_regions_(e, through_adts));
            return make_tuple_type(std::move(es));
        }
        if (k == K::UnsizedSlice) return make_unsized_slice_type(static_item_regions_(TypeRef(t).elem(), through_adts));
        if (through_adts && (k == K::Struct || k == K::ZonedStruct || k == K::Enum)) {
            std::vector<std::string> ls = TypeRef(t).lifetime_args();
            if (ls.size() < decl_lt_arity_(t)) ls.resize(decl_lt_arity_(t));
            for (auto& l : ls) l = fill(l);
            std::vector<TypeRef> as;
            for (auto a : TypeRef(t).type_args()) as.push_back(static_item_regions_(a, true));
            if (k == K::Enum) return make_generic_enum(TypeRef(t).enum_name(), std::move(as), std::move(ls), TypeRef(t).pkg_name());
            if (k == K::ZonedStruct)
                return make_generic_datatype(TypeRef(t).struct_name(), std::move(as), std::move(ls), TypeRef(t).pkg_name());
            return make_generic_struct(TypeRef(t).struct_name(), std::move(as), std::move(ls), TypeRef(t).pkg_name());
        }
        return t;
    }
    // ── THREE DECLARATION CHECKS AT THE ARRIVALS THAT NEVER ASKED THEM. PROBES.md 2026-09-13f-declarrivalland ──
    // E0412 at a where clause no fold reads: every NAME subject must resolve. An impl header defers
    // it until `Self` is bound (collect_impl).
    bool where_subject_check_deferred_ = false;
    void check_where_subjects_resolve_(sema_detail::TinyMapView node) {
        using namespace sema_detail;
        if (where_subject_check_deferred_ || !node.has_key(la::WHERE)) return;
        AnyVal wav = node.get(la::WHERE.code);
        if (wav.is_null() || !map_of(wav).has_key(la::ITEMS)) return;
        auto wi = arr_of(map_of(wav).get(la::ITEMS.code));
        for (uint64_t i = 0; i < wi.size(); ++i) {
            auto c = map_of(wi.get(i));
            if (code_of(c) != la::TYPE_PARAM || !c.has_key(la::NAME)) continue;
            std::string nm(str_of(c.get(la::NAME.code)));
            if (!lookup_type_by_name(nm)) error(std::format("unknown type '{}'", nm));
        }
    }
    // E0107 at a VALUE path: a turbofish's lifetime args against the declaration (complete at lowering).
    // A struct literal's region arguments are its OWN only when written — a
    // turbofish `Pair::<'a, 'b> { .. }` or an annotated expectation. Otherwise
    // they are fresh inference regions that shrink to what the values allow, so
    // a declared `where 'b: 'a` always holds of them (rustc accepts `W { lo: x,
    // hi: z }` for any `x`, `z`); the obligation lands where the type is named.
    bool struct_lit_regions_written_(sema_detail::TinyMapView node) {
        using namespace sema_detail;
        if (struct_region_shape_() && !TypeRef(struct_region_shape_()).lifetime_args().empty()) return true;
        if (!node.has_key(la::TYPE_PARAMS)) return false;
        AnyVal tpav = node.get(la::TYPE_PARAMS.code);
        if (tpav.is_null() || !tpav.is_pointer() || !map_of(tpav).has_key(la::ITEMS)) return false;
        auto its = arr_of(map_of(tpav).get(la::ITEMS.code));
        for (uint64_t i = 0; i < its.size(); ++i)
            if (code_of(map_of(its.get(i))) == la::LIFETIME_PARAM) return true;
        return false;
    }
    void check_turbofish_lifetime_arity_(sema_detail::TinyMapView node, std::string_view name,
                                         const std::vector<std::string>& decl_lts) {
        using namespace sema_detail;
        if (!node.has_key(la::TYPE_PARAMS)) return;
        AnyVal tpav = node.get(la::TYPE_PARAMS.code);
        if (tpav.is_null() || !tpav.is_pointer() || !map_of(tpav).has_key(la::ITEMS)) return;
        auto its = arr_of(map_of(tpav).get(la::ITEMS.code));
        size_t n = 0;
        for (uint64_t i = 0; i < its.size(); ++i)
            if (code_of(map_of(its.get(i))) == la::LIFETIME_PARAM) ++n;
        if (n > 0 && n != decl_lts.size())
            error(std::format("'{}': expected {} lifetime arg(s), got {}", name, decl_lts.size(), n));
    }
    // A trait item's type with the trait's binders renamed POSITIONALLY to the impl's trait-reference
    // lifetime args; nullptr when the counts differ (not decided here).
    // An enum's declared lifetime params onto a (peeled) scrutinee's lifetime
    // ARGUMENTS; an omitted or elided argument maps nothing.
    SemaLifetimeSubst enum_region_subst_(const SemaEnumInfo& einfo, TypeRef scrut) {
        SemaLifetimeSubst ls;
        if (!scrut || TypeRef(scrut).kind() != LogosType::Kind::Enum) return ls;
        auto args = TypeRef(scrut).lifetime_args();
        for (size_t k = 0; k < einfo.lifetime_params.size() && k < args.size(); ++k) {
            if (args[k].empty()) continue;
            ls[einfo.lifetime_params[k]] = std::string(args[k]);
            ls[outlives_norm(einfo.lifetime_params[k])] = std::string(args[k]);
        }
        return ls;
    }
    TypeRef rename_trait_regions_(TypeRef t, const std::vector<std::string>& trait_lts,
                                  const std::vector<std::string>& trait_lt_args) {
        if (!t || trait_lts.size() != trait_lt_args.size()) return nullptr;
        SemaLifetimeSubst ls;
        for (size_t i = 0; i < trait_lts.size(); ++i) {
            ls[trait_lts[i]] = trait_lt_args[i];
            ls[outlives_norm(trait_lts[i])] = trait_lt_args[i];
        }
        return ls.empty() ? t : subst_type_sema(t, {}, ls);
    }
    // An impl item's type against the (renamed) trait's by REGION: subtype() under the impl's outlives.
    bool impl_regions_conform_(TypeRef have, TypeRef want,
                               const std::vector<std::pair<std::string, std::string>>& impl_outlives) {
        const auto adj = outlives_adj(impl_outlives);
        return subtype(have, want, adj, variance_table_, 0, false);
    }
    // How many region positions a type carries, a struct's lifetime ARGUMENTS
    // included: an omitted `Subject<T>` against `Subject<'a, T>` differs here
    // though regions_all_impl_header_ sees no elided region on either side.
    static size_t region_positions_(TypeRef t, int d = 0) {
        using K = LogosType::Kind;
        if (!t || d > 24) return 0;
        switch (t.kind()) {
        case K::Ref: case K::MutRef: return 1 + region_positions_(t.pointee(), d + 1);
        case K::Array: case K::UnsizedSlice: return region_positions_(t.elem(), d + 1);
        case K::Tuple: { size_t n = 0; for (auto e : t.tuple_elems()) n += region_positions_(e, d + 1); return n; }
        case K::Struct: case K::ZonedStruct: case K::Enum: {
            size_t n = t.lifetime_args().size();
            for (auto x : t.type_args()) n += region_positions_(x, d + 1);
            return n;
        }
        default: return 0;
        }
    }
    // Every region either side names is an impl-header binder or 'static, and none is elided.
    static bool regions_all_impl_header_(TypeRef a, TypeRef b, const std::vector<std::string>& impl_lts) {
        std::vector<std::string> seen;
        std::function<void(TypeRef, int)> walk = [&](TypeRef t, int d) {
            using K = LogosType::Kind;
            if (!t || d > 24) return;
            switch (t.kind()) {
            case K::Ref: case K::MutRef: seen.emplace_back(t.lifetime()); walk(t.pointee(), d + 1); return;
            case K::Array: case K::UnsizedSlice: walk(t.elem(), d + 1); return;
            case K::Tuple: for (auto e : t.tuple_elems()) walk(e, d + 1); return;
            case K::Struct: case K::ZonedStruct: case K::Enum:
                for (auto& l : t.lifetime_args()) seen.push_back(l);
                for (auto x : t.type_args()) walk(x, d + 1);
                return;
            default: return;
            }
        };
        walk(a, 0);
        walk(b, 0);
        if (seen.empty()) return false;
        for (auto& l : seen) {
            if (l.empty()) return false;
            const auto n = outlives_norm(l);
            if (n == "'static") continue;
            if (std::none_of(impl_lts.begin(), impl_lts.end(),
                             [&](const std::string& h) { return outlives_norm(h) == n; }))
                return false;
        }
        return true;
    }
    // "argument 2 `u`" / "the receiver" — for a call-site sentence.
    std::string describe_call_arg_(const std::vector<lir::LExprPtr>& args, size_t i,
                                   bool first_is_receiver) {
        std::string what = (first_is_receiver && i == 0)
            ? std::string("the receiver")
            : std::format("argument {}", first_is_receiver ? i : i + 1);
        if (i < args.size() && args[i]) {
            auto er = expr_ref_of(args[i]);
            if (er.kind() == lir_schema::expr::Code::VarRef) {
                std::string nm(lir_view::EVarRefView{er}.name());
                // A synthesized binding (`_`-led, or an address token with `:`) is not named.
                if (!nm.empty() && nm.front() != '_' && nm.find(':') == std::string::npos)
                    what += std::format(" `{}`", nm);
            }
        }
        return what;
    }
    // PROBES 2026-09-16e-cooutretv: does region `r` occur ANYWHERE in `t` at an
    // INVARIANT position? Everything under a `&mut`'s pointee is invariant, so a
    // callee region spelt `&mut &'a i64` is rigidly the caller's region and the
    // caller must prove the bound. The OUTER lifetime of a `&mut` is covariant
    // (a `&mut` argument is reborrowed), which is why k03 and m01/m02 stay legal.
    // PROBES 2026-09-16f (hand program n02): a STRUCT PARAMETER CAN CARRY THE
    // INVARIANCE ITSELF. `Inv<'a> { p: &'a mut &'a i64 }` is invariant in 'a, so
    // a callee region passed as its lifetime argument is rigidly the caller's
    // region even at a covariant position and even when it never reaches the
    // return type. Reading only the `&mut`s spelt in the PARAMETER LIST misses
    // it — measured: base refuses n02 (rustc REFUSES it too) and the
    // return-type-plus-&mut reading ADMITS it. Fails CLOSED: an unresolvable
    // declaration keeps the refusal, which is exactly base's behaviour.
    bool struct_invariant_in_lifetime_(TypeRef t, size_t idx, int depth) {
        if (depth > 12) return true;
        auto* si = get_struct_si(t);
        if (si == nullptr || idx >= si->lifetime_params.size()) return true;
        const std::string decl = si->lifetime_params[idx];
        for (auto& f : si->fields)
            if (region_invariantly_pinned_(f.type, decl, false, depth + 1)) return true;
        return false;
    }

    bool region_invariantly_pinned_(TypeRef t, const std::string& r, bool inv,
                                    int depth = 0) {
        if (!t || depth > 24) return false;
        using K = LogosType::Kind;
        switch (t.kind()) {
        case K::Ref:
            if (inv && !t.lifetime().empty() && outlives_norm(t.lifetime()) == r) return true;
            return region_invariantly_pinned_(t.pointee(), r, inv, depth + 1);
        case K::MutRef:
            if (inv && !t.lifetime().empty() && outlives_norm(t.lifetime()) == r) return true;
            // The POINTEE of a `&mut` is invariant.
            return region_invariantly_pinned_(t.pointee(), r, true, depth + 1);
        case K::Tuple:
            for (auto e : t.tuple_elems())
                if (region_invariantly_pinned_(e, r, inv, depth + 1)) return true;
            return false;
        case K::UnsizedSlice: case K::Array:
            return region_invariantly_pinned_(t.elem(), r, inv, depth + 1);
        case K::Struct: case K::ZonedStruct: case K::Enum: {
            size_t i_ = 0;
            for (auto& l : t.lifetime_args()) {
                if (!l.empty() && outlives_norm(l) == r &&
                    (inv || struct_invariant_in_lifetime_(t, i_, depth)))
                    return true;
                ++i_;
            }
            for (auto a : t.type_args())
                if (region_invariantly_pinned_(a, r, inv, depth + 1)) return true;
            return false;
        }
        default: return false;
        }
    }

    // B69: caller cross-check of callee's `where 'a: 'b` bounds.
    // Walks param_types parallel to arg_types and extracts a callee→caller
    // lifetime substitution map. For each pair in callee_outlives,
    // substitutes via the map and verifies the caller's current_outlives_
    // graph satisfies the resulting (caller_long, caller_short) relation.
    // Permissive on empty source lifetimes (caller may elide).
    void check_call_outlives(
        const std::string& callee_name,
        const std::vector<TypeRef>& callee_param_types,
        const std::vector<lir::LExprPtr>& arg_exprs,
        const std::vector<std::pair<std::string, std::string>>& callee_outlives,
        std::string_view callee_display = {},
        bool first_arg_is_receiver = false,
        TypeRef callee_ret = {}) {
        if (callee_outlives.empty()) return;
        // Build callee_lt → caller_lt substitution by walking matched
        // param/arg type pairs.
        std::unordered_map<std::string, std::string> subst;
        // Every caller region a callee region met, with the argument it came from.
        std::unordered_map<std::string, std::vector<std::pair<std::string, size_t>>> met;
        size_t cur_arg = 0;
        auto record = [&](std::string_view callee_lt, std::string_view caller_lt) {
            if (callee_lt.empty() || caller_lt.empty()) return;
            std::string ck = outlives_norm(callee_lt);
            std::string vk = outlives_norm(caller_lt);
            met[ck].emplace_back(vk, cur_arg);
            auto it = subst.find(ck);
            if (it == subst.end()) subst.emplace(ck, vk);
            // If already present and different — conflict, but caller-region
            // inference would unify; skip strict enforcement here.
        };
        std::function<void(TypeRef, TypeRef)> walk =
            [&](TypeRef pt, TypeRef at) {
            if (!pt || !at) return;
            using K = LogosType::Kind;
            auto pk = pt.kind();
            if ((pk == K::Ref || pk == K::MutRef) &&
                (at.kind() == K::Ref || at.kind() == K::MutRef)) {
                record(pt.lifetime(), at.lifetime());
                walk(pt.pointee(), at.pointee());
                return;
            }
            if (pk == K::Struct || pk == K::ZonedStruct || pk == K::Enum) {
                if (at.kind() == pk) {
                    auto pl = pt.lifetime_args(); auto al = at.lifetime_args();
                    for (size_t i = 0; i < pl.size() && i < al.size(); ++i)
                        record(pl[i], al[i]);
                    auto pa = pt.type_args(); auto aa = at.type_args();
                    for (size_t i = 0; i < pa.size() && i < aa.size(); ++i)
                        walk(pa[i], aa[i]);
                }
                return;
            }
            if (pk == K::Tuple && at.kind() == K::Tuple) {
                auto pe = pt.tuple_elems(); auto ae = at.tuple_elems();
                for (size_t i = 0; i < pe.size() && i < ae.size(); ++i)
                    walk(pe[i], ae[i]);
                return;
            }
            if ((pk == K::UnsizedSlice || pk == K::Array) && at.kind() == pk) {
                walk(pt.elem(), at.elem());
                return;
            }
            if (pk == K::Ptr && at.kind() == K::Ptr) {
                walk(pt.pointee(), at.pointee());
                return;
            }
        };
        size_t n = std::min(callee_param_types.size(), arg_exprs.size());
        for (size_t i = 0; i < n; ++i) {
            cur_arg = i;
            if (arg_exprs[i]) walk(callee_param_types[i], expr_type(arg_exprs[i]));
        }
        auto adj = outlives_adj(current_outlives_);
        // The callee's pairs, closed transitively (`'a: 'b, 'b: 'static` demands `'a: 'static`).
        std::vector<std::pair<std::string, std::string>> pairs = callee_outlives;
        for (bool grew = true; grew;) {
            grew = false;
            const auto snap = pairs;
            for (auto& [l1, s1] : snap)
                for (auto& [l2, s2] : snap) {
                    if (outlives_norm(s1) != outlives_norm(l2)) continue;
                    bool have = false;
                    for (auto& [l3, s3] : pairs)
                        if (outlives_norm(l3) == outlives_norm(l1) &&
                            outlives_norm(s3) == outlives_norm(s2)) { have = true; break; }
                    if (!have) { pairs.emplace_back(l1, s2); grew = true; }
                }
        }
        const std::string callee_name_shown =
            callee_display.empty() ? callee_name : std::string(callee_display);
        for (auto& [c_long, c_short] : pairs) {
            // 'static is reserved — always satisfies; skip checking.
            if (outlives_is_static(c_long)) continue;
            // `'x: 'static` names no second argument region: it is asked of the
            // caller region the argument carries. PROBES.md 2026-09-13d-staticdemand.
            if (outlives_is_static(c_short)) {
                auto it_m = met.find(outlives_norm(c_long));
                if (it_m == met.end()) continue;
                for (auto& [caller_lt, ai] : it_m->second) {
                    if (outlives(caller_lt, "'static", adj, /*permissive_empty=*/false))
                        continue;
                    error(std::format(
                        "call to '{}': borrowed data escapes — {} does not live for "
                        "'static, which the callee's bound `{}: 'static` requires",
                        callee_name_shown,
                        describe_call_arg_(arg_exprs, ai, first_arg_is_receiver), c_long));
                    break;
                }
                continue;
            }
            // PROBES 2026-09-16e-cooutret: a callee region the caller cannot
            // observe is instantiated AT THE CALL POINT, so a bound between two
            // such regions is satisfied trivially and B69's demand on the
            // caller's DECLARED graph is an over-refusal. Only a region PINNED
            // FROM ABOVE constrains the caller, and the return type is the
            // carrier this function is never given.
            // TWO NAMES FOR THE INNER PREDICATE (rule 9): `cooutret` pins on the
            // SHORT side only — the side the bound constrains from below —
            // while `cooutretls` pins on EITHER side. m03 / m05 separate them:
            // both carry the LONG side in the return type and rustc ACCEPTS
            // both, so the either-side reading is the cruder one.
            // PROBES 2026-09-16e-cooutretv: the STRICT EXTENSION of `cooutret`.
            // `cooutret` alone is REFUTED by its own fail-text column — it
            // un-refuses regions-lifetime-bounds-fn-c and
            // region-multiple-lifetime-bounds-on-fns-where-clause--b, whose
            // regions sit behind a `&mut` (an INVARIANT position) and so are
            // pinned to the caller's regions even though they never reach the
            // return type. A region is FREE only when every occurrence is
            // COVARIANT and it is absent from the return type.
            {
                std::unordered_set<std::string> retr_;
                collect_param_regions_(callee_ret, retr_);
                const auto cs_ = outlives_norm(c_short);
                bool pinned_ = false;
                for (auto& r_ : retr_)
                    if (outlives_norm(r_) == cs_) { pinned_ = true; break; }
                if (!pinned_)
                    for (auto& pt_ : callee_param_types)
                        if (region_invariantly_pinned_(pt_, cs_, false)) { pinned_ = true; break; }
                if (!pinned_) continue;
            }
            auto it_l = subst.find(outlives_norm(c_long));
            auto it_s = subst.find(outlives_norm(c_short));
            // Only enforce when BOTH callee lifetimes are visible at arg
            // positions and mapped to concrete caller lifetimes. Otherwise
            // the lifetime is either internal to the callee or elided at
            // the call site — caller's region inference handles it.
            if (it_l == subst.end() || it_s == subst.end()) continue;
            const std::string& caller_long  = it_l->second;
            const std::string& caller_short = it_s->second;
            if (caller_long == caller_short) continue;
            if (!outlives(caller_long, caller_short, adj, /*permissive_empty=*/false)) {
                error(std::format(
                    "call to '{}': caller does not satisfy callee's "
                    "outlives bound `{}: {}` (under arg-type substitution: "
                    "`{}: {}` required)",
                    callee_name_shown, c_long, c_short, caller_long, caller_short));
            }
        }
    }

    // B77: at a struct literal `S { ... }` (or tuple-struct ctor), verify that
    // the caller's outlives graph satisfies S's declared `where 'a: 'b` clauses
    // under the substitution induced by (a) explicit lt args, when present,
    // and (b) walking field-type pairs.
    void check_struct_lit_outlives(
        const std::string& sname,
        const std::vector<std::string>& sinfo_lt_params,
        const std::vector<std::pair<std::string, std::string>>& sinfo_outlives,
        const std::vector<std::string>& concrete_lt_args,
        const std::vector<SemaFieldInfo>& sinfo_fields = {},
        const std::vector<std::pair<std::string, lir::LExprPtr>>& lit_fields = {}) {
        if (sinfo_outlives.empty() || sinfo_lt_params.empty()) return;
        std::unordered_map<std::string, std::string> subst;
        auto record = [&](std::string_view callee_lt, std::string_view caller_lt) {
            if (callee_lt.empty() || caller_lt.empty()) return;
            std::string ck = outlives_norm(callee_lt);
            std::string vk = outlives_norm(caller_lt);
            if (ck.empty() || vk.empty()) return;
            auto it = subst.find(ck);
            if (it == subst.end()) subst.emplace(ck, vk);
        };
        // Seed from explicit lt args (e.g. `Pair::<'x, 'y> { ... }` or
        // hinted by the binding site).
        for (size_t i = 0; i < sinfo_lt_params.size() && i < concrete_lt_args.size(); ++i)
            record(sinfo_lt_params[i], concrete_lt_args[i]);
        // Walk paired field type / value type — extract lifetimes from
        // refs and recurse through nested aggregates.
        std::function<void(TypeRef, TypeRef)> walk =
            [&](TypeRef pt, TypeRef at) {
            if (!pt || !at) return;
            using K = LogosType::Kind;
            auto pk = pt.kind();
            if ((pk == K::Ref || pk == K::MutRef) &&
                (at.kind() == K::Ref || at.kind() == K::MutRef)) {
                record(pt.lifetime(), at.lifetime());
                walk(pt.pointee(), at.pointee());
                return;
            }
            if (pk == K::Struct || pk == K::ZonedStruct || pk == K::Enum) {
                if (at.kind() == pk) {
                    auto pl = pt.lifetime_args(); auto al = at.lifetime_args();
                    for (size_t i = 0; i < pl.size() && i < al.size(); ++i)
                        record(pl[i], al[i]);
                    auto pa = pt.type_args(); auto aa = at.type_args();
                    for (size_t i = 0; i < pa.size() && i < aa.size(); ++i)
                        walk(pa[i], aa[i]);
                }
                return;
            }
            if (pk == K::Tuple && at.kind() == K::Tuple) {
                auto pe = pt.tuple_elems(); auto ae = at.tuple_elems();
                for (size_t i = 0; i < pe.size() && i < ae.size(); ++i)
                    walk(pe[i], ae[i]);
                return;
            }
            if ((pk == K::UnsizedSlice || pk == K::Array) && at.kind() == pk) {
                walk(pt.elem(), at.elem());
                return;
            }
            if (pk == K::Ptr && at.kind() == K::Ptr) {
                walk(pt.pointee(), at.pointee());
                return;
            }
        };
        for (auto& [fname, fval] : lit_fields) {
            if (!fval) continue;
            TypeRef fdecl = nullptr;
            for (auto& fi : sinfo_fields) {
                if (fi.name == fname) { fdecl = fi.type; break; }
            }
            if (fdecl) walk(fdecl, expr_type(fval));
        }
        auto adj = outlives_adj(current_outlives_);
        for (auto& [c_long, c_short] : sinfo_outlives) {
            if (outlives_is_static(c_long)) continue;
            auto it_l = subst.find(outlives_norm(c_long));
            auto it_s = subst.find(outlives_norm(c_short));
            if (it_l == subst.end() || it_s == subst.end()) continue;
            const std::string& caller_long  = it_l->second;
            const std::string& caller_short = it_s->second;
            if (caller_long == caller_short) continue;
            if (!outlives(caller_long, caller_short, adj, /*permissive_empty=*/false)) {
                if (lt_is_meet(caller_long) || lt_is_meet(caller_short)) {   // a meet token has no spelling
                    auto side_ = [&](const std::string& l) {
                        return lt_is_meet(l) ? "the region built from " + region_words_(l) : l;
                    };
                    error(std::format("struct literal '{}': caller does not satisfy declared outlives bound "
                                      "`{}: {}` (under lifetime substitution: {} must outlive {})",
                                      sname, c_long, c_short, side_(caller_long), side_(caller_short)));
                    continue;
                }
                error(std::format(
                    "struct literal '{}': caller does not satisfy declared "
                    "outlives bound `{}: {}` (under lifetime substitution: "
                    "`{}: {}` required)",
                    sname, c_long, c_short, caller_long, caller_short));
            }
        }
    }

    // ── A FN VALUE'S OWN REGIONS AT A FN-POINTER COERCION. PROBES.md 2026-09-14k-fnptrbinderland ──
    // Every region slot of a type in one fixed pre-order, through f; a nested fn value keeps its own (not descended).
    template <class F>
    TypeRef fpv_walk_(TypeRef t, F& f, int d = 0) {
        if (!t || d > 24) return t;
        using K = LogosType::Kind;
        const auto k = TypeRef(t).kind();
        if (k == K::Ref || k == K::MutRef) {
            std::string lt_ = f(std::string_view(TypeRef(t).lifetime()));
            return make_ref(k == K::MutRef, fpv_walk_(TypeRef(t).pointee(), f, d + 1), lt_);
        }
        if (k == K::Array)
            return make_array(fpv_walk_(TypeRef(t).elem(), f, d + 1), TypeRef(t).arr_size(),
                              std::string_view(TypeRef(t).arr_size_var()));
        if (k == K::Tuple) {
            std::vector<TypeRef> es_;
            for (auto e : TypeRef(t).tuple_elems()) es_.push_back(fpv_walk_(e, f, d + 1));
            return make_tuple_type(std::move(es_));
        }
        if (k == K::UnsizedSlice) return make_unsized_slice_type(fpv_walk_(TypeRef(t).elem(), f, d + 1));
        if ((k == K::Struct || k == K::ZonedStruct || k == K::Enum) &&
            (!TypeRef(t).lifetime_args().empty() || !TypeRef(t).type_args().empty())) {
            std::vector<std::string> ls_;
            for (auto& l : TypeRef(t).lifetime_args()) ls_.push_back(f(std::string_view(l)));
            std::vector<TypeRef> as_;
            for (auto a : TypeRef(t).type_args()) as_.push_back(fpv_walk_(a, f, d + 1));
            if (k == K::Enum)
                return make_generic_enum(TypeRef(t).enum_name(), std::move(as_), std::move(ls_), TypeRef(t).pkg_name());
            if (k == K::ZonedStruct)
                return make_generic_datatype(TypeRef(t).struct_name(), std::move(as_), std::move(ls_), TypeRef(t).pkg_name());
            return make_generic_struct(TypeRef(t).struct_name(), std::move(as_), std::move(ls_), TypeRef(t).pkg_name());
        }
        return t;
    }
    // A closure parameter's elided regions were minted for it alone: they are
    // the closure's own binders (Rust: an annotated `&T` parameter is
    // higher-ranked), each taken at the argument's region by a call — erased in
    // the formal a call checks against, so only a region the user NAMED relates
    // the argument to anything.
    TypeRef closure_call_formal_(TypeRef pt) {
        auto own_ = [&](std::string_view lt) -> std::string {
            return closure_minted_lts().count(std::string(lt)) ? std::string() : std::string(lt);
        };
        return fpv_walk_(pt, own_);
    }
    TypeRef fpv_fn_(TypeRef t, std::vector<TypeRef> ps, TypeRef r) {
        LogosTypeBuilder nt;
        nt.kind = TypeRef(t).kind();
        nt.closure_params = std::move(ps);
        nt.closure_ret = r;
        nt.struct_name = std::string(TypeRef(t).struct_name());   // FnPtr ABI tag / FnItem identity / a literal's def-path
        if (nt.kind == LogosType::Kind::Closure) {
            nt.trait_name = std::string(TypeRef(t).trait_name());
            nt.const_val = TypeRef(t).const_val();
            nt.lifetime = std::string(TypeRef(t).lifetime());
        } else {
            nt.enum_name = std::string(TypeRef(t).enum_name());       // FnPtr C-variadic mark
            nt.mut_ptr = TypeRef(t).mut_ptr();                        // `unsafe fn`
        }
        if (nt.kind == LogosType::Kind::FnItem || nt.kind == LogosType::Kind::Closure)
            for (auto a : TypeRef(t).type_args()) nt.type_args.push_back(a);
        if (nt.kind == LogosType::Kind::Closure) nt.closure_captures = TypeRef(t).closure_captures();
        return pool_->alloc(std::move(nt));
    }
    static bool fpv_elided_(std::string_view lt) { return lt.empty() || lt == "'_"; }
    static bool fpv_mentions_fnptr_(TypeRef t, int d = 0) {
        if (!t || d > 24) return false;
        const auto k = TypeRef(t).kind();
        if (k == LogosType::Kind::FnPtr) return true;
        if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) return fpv_mentions_fnptr_(TypeRef(t).pointee(), d + 1);
        if (k == LogosType::Kind::Array) return fpv_mentions_fnptr_(TypeRef(t).elem(), d + 1);
        if (k == LogosType::Kind::Tuple) {
            for (auto e : TypeRef(t).tuple_elems()) if (fpv_mentions_fnptr_(e, d + 1)) return true;
            return false;
        }
        if (k == LogosType::Kind::Struct || k == LogosType::Kind::Enum)
            for (auto a : TypeRef(t).type_args()) if (fpv_mentions_fnptr_(a, d + 1)) return true;
        return false;
    }
    // ADR 0053 D4: a non-generic fn or method named as a value has a zero-sized
    // type unique to the item; `struct_name` is its symbol.
    TypeRef fn_item_type_(const SemaFuncInfo& fi, const SemaSubst* s = nullptr, std::vector<TypeRef> targs = {}) {
        LogosTypeBuilder ft;
        ft.kind = LogosType::Kind::FnItem;
        ft.mut_ptr = fi.is_unsafe;   // an `unsafe fn` item
        ft.struct_name = symbol_of_(fi);
        note_fn_item_name(ft.struct_name, fi.owner_struct.empty() ? fi.base_name
            : fi.owner_struct.substr(0, fi.owner_struct.find('$')) + "::" + (fi.method_name.empty() ? fi.base_name : fi.method_name), fi.abi);
        ft.type_args = std::move(targs);   // ADR 0053 N3: a generic item's instance
        if (fi.is_vararg) ft.enum_name = std::string(TypeRef::C_VARIADIC_MARK);
        for (auto pt : fi.param_types) ft.closure_params.push_back(s ? subst_type_sema(pt, *s) : pt);
        ft.closure_ret = fi.ret_type ? (s ? subst_type_sema(fi.ret_type, *s) : fi.ret_type) : void_t();
        return pool_->alloc(std::move(ft));
    }
    // The type a variance check relates for `e`: a fn item's coercion to a fn
    // pointer (coerce_arg_to_param) is judged on the item, whose lifetimes the
    // target's are checked against.
    TypeRef variance_from_(const lir::LExprPtr& e) {
        TypeRef t = expr_type(e);
        if (TypeRef(t).kind() != LogosType::Kind::FnPtr) return t;
        auto er = expr_ref_of(e);
        if (er.kind() != lir_schema::expr::Code::Cast) return t;
        auto op = lir_view::ECastView{er}.operand();
        if (op && TypeRef(expr_type(op)).kind() == LogosType::Kind::FnItem) return expr_type(op);
        return t;
    }
    // A fn pointer minted from a fn ITEM's signature: the item's own lifetime parameters (`own`, or with none given every
    // written non-'static name) become binder tokens of the pointer.
    TypeRef fnptr_item_binders_(TypeRef fp, const std::vector<std::string>* own) {
        if (!fp || TypeRef(fp).kind() != LogosType::Kind::FnPtr) return fp;
        SemaLifetimeSubst ls_;
        auto add_ = [&](std::string_view lt) {
            if (fpv_elided_(lt) || lt_is_minted(lt) || outlives_is_static(lt)) return;
            const std::string n_ = outlives_norm(lt);
            if (ls_.count(n_)) return;
            const std::string tok_ = mint_fnptr_binder(n_);
            ls_[n_] = tok_;
            if (n_.size() > 1) ls_[n_.substr(1)] = tok_;
        };
        if (own) {
            for (auto& l : *own) add_(l);
        } else {
            auto rec_ = [&](std::string_view lt) -> std::string { add_(lt); return std::string(lt); };
            for (auto p : TypeRef(fp).closure_params()) fpv_walk_(p, rec_);
            fpv_walk_(TypeRef(fp).closure_ret(), rec_);
        }
        if (ls_.empty()) return fp;
        logos::probe::census("fnptr.item.binders");
        std::vector<TypeRef> ps_;
        for (auto p : TypeRef(fp).closure_params()) ps_.push_back(subst_type_sema(p, {}, ls_));
        return fpv_fn_(fp, std::move(ps_), subst_type_sema(TypeRef(fp).closure_ret(), {}, ls_));
    }
    // SUP: each elided slot is a fresh rigid placeholder; an elided return is the sole elided input's, else its own.
    TypeRef fnptr_sup_view_(TypeRef to) {
        static unsigned fpn_ = 0;
        size_t n_in_ = 0;
        std::string sole_;
        auto tok_ = [&](std::string_view lt) -> std::string {
            if (!fpv_elided_(lt)) return std::string(lt);
            ++n_in_;
            sole_ = "'%f" + std::to_string(++fpn_);
            return sole_;
        };
        std::vector<TypeRef> ps_;
        for (auto p : TypeRef(to).closure_params()) ps_.push_back(fpv_walk_(p, tok_));
        const size_t n_ = n_in_;
        const std::string s_ = sole_;
        auto rtok_ = [&](std::string_view lt) -> std::string {
            if (!fpv_elided_(lt)) return std::string(lt);
            return n_ == 1 ? s_ : "'%f" + std::to_string(++fpn_);
        };
        TypeRef r_ = fpv_walk_(TypeRef(to).closure_ret(), rtok_);
        return fpv_fn_(to, std::move(ps_), r_);
    }
    // SUB: the value's OWN regions — an elided slot, a binder token, a closure-minted region, every non-'static name of a
    // fn ITEM — are existential: each takes the sup's region at its position, the MEET of them when offered two.
    TypeRef fnptr_sub_view_(TypeRef from, TypeRef sup) {
        using K = LogosType::Kind;
        const auto fk_ = TypeRef(from).kind();
        auto sp_ = TypeRef(from).closure_params();
        auto pp_ = TypeRef(sup).closure_params();
        if (sp_.size() != pp_.size()) return from;
        auto is_b_ = [&](std::string_view lt) {
            if (fpv_elided_(lt) || lt_is_fnptr_binder(lt)) return true;
            if (outlives_is_static(lt)) return false;
            return fk_ == K::FnItem || closure_minted_lts().count(std::string(lt)) != 0;
        };
        std::vector<std::string> acc_;
        auto rec_ = [&](std::string_view lt) -> std::string { acc_.push_back(std::string(lt)); return std::string(lt); };
        std::vector<std::vector<std::string>> Pi_, Si_;
        for (auto p : pp_) { acc_.clear(); fpv_walk_(p, rec_); Pi_.push_back(acc_); }
        for (auto s : sp_) { acc_.clear(); fpv_walk_(s, rec_); Si_.push_back(acc_); }
        std::unordered_map<std::string, std::string> m_;
        std::unordered_map<std::string, std::vector<std::string>> offers_;
        std::vector<std::string> order_;
        size_t n_slots_ = 0;
        for (size_t i = 0; i < sp_.size(); ++i) {
            n_slots_ += Si_[i].size();
            if (Si_[i].size() != Pi_[i].size()) continue;
            for (size_t j = 0; j < Si_[i].size(); ++j)
                if (is_b_(Si_[i][j]) && !fpv_elided_(Si_[i][j])) {
                    auto& v_ = offers_[Si_[i][j]];
                    if (v_.empty()) order_.push_back(Si_[i][j]);
                    if (std::find(v_.begin(), v_.end(), Pi_[i][j]) == v_.end()) v_.push_back(Pi_[i][j]);
                }
        }
        for (auto& k_ : order_) {
            auto& v_ = offers_[k_];
            m_[k_] = v_.size() > 1 ? mint_meet_token(v_) : v_[0];
        }
        std::string sole_;
        std::vector<TypeRef> ps_;
        for (size_t i = 0; i < sp_.size(); ++i) {
            size_t j_ = 0;
            const bool aligned_ = Si_[i].size() == Pi_[i].size();
            auto sub_ = [&](std::string_view lt) -> std::string {
                const size_t jj = j_++;
                std::string out(lt);
                if (is_b_(lt)) {
                    if (fpv_elided_(lt)) { if (aligned_) out = Pi_[i][jj]; }
                    else if (auto it = m_.find(std::string(lt)); it != m_.end()) out = it->second;
                }
                if (n_slots_ == 1) sole_ = out;
                return out;
            };
            ps_.push_back(fpv_walk_(sp_[i], sub_));
        }
        acc_.clear(); fpv_walk_(TypeRef(sup).closure_ret(), rec_); const auto Pr_ = acc_;
        acc_.clear(); fpv_walk_(TypeRef(from).closure_ret(), rec_); const auto Sr_ = acc_;
        size_t jr_ = 0;
        auto rsub_ = [&](std::string_view lt) -> std::string {
            const size_t jj = jr_++;
            if (!is_b_(lt)) return std::string(lt);
            if (!fpv_elided_(lt)) {
                auto it = m_.find(std::string(lt));
                if (it != m_.end()) return it->second;
                // A fn item's binder met only in its RESULT (`fn nop<'a>() -> S<'a>`)
                // is early-bound (rustc): the pointer it reifies to names it.
                if (fk_ == K::FnItem && Sr_.size() == Pr_.size() && !fpv_elided_(Pr_[jj])) {
                    m_[std::string(lt)] = Pr_[jj];
                    return Pr_[jj];
                }
                return std::string(lt);
            }
            if (n_slots_ == 1) return sole_;
            return Sr_.size() == Pr_.size() ? Pr_[jj] : std::string(lt);
        };
        TypeRef r_ = fpv_walk_(TypeRef(from).closure_ret(), rsub_);
        if (!m_.empty()) logos::probe::census("fnptr.sub.binder");
        return fpv_fn_(from, std::move(ps_), r_);
    }
    // `for<'r> ` for a FnPtr whose binder's written name is also a free name of the pair: one spelling, two regions.
    std::string fnptr_binder_prefix_(TypeRef t, TypeRef other) {
        if (!t || TypeRef(t).kind() != LogosType::Kind::FnPtr) return {};
        std::vector<std::string> toks_, free_;
        auto rec_ = [&](std::string_view lt) -> std::string {
            if (lt_is_fnptr_binder(lt)) {
                const std::string w_ = lt_written(lt);
                if (std::find(toks_.begin(), toks_.end(), w_) == toks_.end()) toks_.push_back(w_);
            } else if (!lt.empty() && !lt_is_minted(lt)) {
                free_.push_back(outlives_norm(lt));
            }
            return std::string(lt);
        };
        for (auto p : TypeRef(t).closure_params()) fpv_walk_(p, rec_);
        fpv_walk_(TypeRef(t).closure_ret(), rec_);
        const auto own_ = toks_;
        if (other && LogosType::is_fn_value_kind(TypeRef(other).kind())) {
            for (auto p : TypeRef(other).closure_params()) fpv_walk_(p, rec_);
            fpv_walk_(TypeRef(other).closure_ret(), rec_);
        }
        bool clash_ = false;
        for (auto& w : own_)
            if (std::find(free_.begin(), free_.end(), w) != free_.end()) clash_ = true;
        if (!clash_) return {};
        std::string r_ = "for<";
        for (size_t i = 0; i < own_.size(); ++i) r_ += (i ? ", " : "") + own_[i];
        return r_ + "> ";
    }

    // Emit an "X: variance mismatch …" error if from ↛ to under variance.
    // `permissive` should be false at body sites (return / let-init) where
    // both lifetimes are fn-scope-fixed; true at call-site arg-pass where
    // caller's region inference fills in unresolved regions.
    // `decl_form` is the caller's UNINSTANTIATED spelling of `to`, supplied
    // only where instantiation is what erased the region names (the method-call
    // receiver sites). It is read at ONE place: the es == gs tail below.
    void check_variance(TypeRef from, TypeRef to, const std::string& ctx,
                        bool permissive = true, TypeRef decl_form = {}) {
        if (!from || !to) return;
        to = tait_reveal_(to);   // ADR 0058 D3: a defined opaque type is its hidden type here
        // PROBE (the oracle of "regions: BIR only"): sema's region variance
        // check off, so a fail fixture that then compiles names a BIR hole.
        static const bool no_sema_variance = std::getenv("LOGOS_PROBE_NO_SEMA_VARIANCE") != nullptr;
        if (no_sema_variance) return;
        // Integer inference variables (C-LIT): this use fixes them too.
        if (has_lit_var_(from) || has_lit_var_(to)) { lit_solve_struct_(from, to); from = lit_zonk_(from); to = lit_zonk_(to); }
        if (TypeRef(from).kind() == LogosType::Kind::Error ||
            TypeRef(to).kind() == LogosType::Kind::Error) return;
        // A FN POINTER WHOSE PARAMETER NAMES ONE OF THIS FUNCTION'S OWN LIFETIMES
        // (`g: fn(&'r i64)`) given where the target's parameter is elided (`fn(&i64)`
        // — `for<'a>`): not general enough (rustc E0308), at any site. Only a
        // declared binder of the enclosing scope counts, so a target elided by
        // instantiation (`Item = &i32`) is not mistaken for a binder.
        // (A fn ITEM's named parameter lifetime is its own binder, whatever the
        // enclosing fn also calls one — `fn ida<'a>(x: &'a i64)` reifies to any region.)
        if (permissive && TypeRef(to).kind() == LogosType::Kind::FnPtr &&
            TypeRef(from).kind() == LogosType::Kind::FnPtr) {
            auto tp = TypeRef(to).closure_params(), fp = TypeRef(from).closure_params();
            for (size_t i = 0; i < tp.size() && i < fp.size(); ++i) {
                TypeRef a = tp[i], b = fp[i];
                if (!a || !b) continue;
                const bool ar = a.kind() == LogosType::Kind::Ref || a.kind() == LogosType::Kind::MutRef;
                const bool br = b.kind() == LogosType::Kind::Ref || b.kind() == LogosType::Kind::MutRef;
                if (!ar || !br || !a.lifetime().empty()) continue;
                std::string bl(b.lifetime());
                if (bl.empty() || lt_is_minted(bl) || outlives_is_static(bl) || bl == "'_") continue;
                if (!current_lt_binders().count(outlives_norm(bl))) continue;
                error(std::format("{}: variance mismatch — expected {}, got {} — a fn pointer over `{}` is not "
                                  "general enough for one over any region (E0308)",
                                  ctx, type_str(to), type_str(from), bl));
                return;
            }
        }
        // These two `permissive` flags are not two mechanisms: they are two
        // doors onto ONE line in include/logos/compiler/outlives.hpp, and a
        // careful round belongs at that line, not here. The adjudication and
        // every number are in src/compiler/PROBES.md (measured 2026-08-27 on
        // a 423-row ledger, RE-MEASURED 2026-08-31 on the 310-row one).
        // PROBE lifereg_callargstrict: every call-argument site passes the
        // default permissive=true, whose tail declares two named lifetimes
        // that appear in NO outlives clause compatible.
        if (logos::probe::on("lifereg_callargstrict") &&
            !ctx.starts_with("struct literal"))
            permissive = false;
        // PROBE lifereg_structlitstrict: the struct-literal field-init sites
        // pass permissive=true EXPLICITLY, for a stated and DIFFERENT reason
        // (struct-scope binding), so it is priced separately.
        if (logos::probe::on("lifereg_structlitstrict") &&
            ctx.starts_with("struct literal"))
            permissive = false;
        if (!types_compatible(from, to)) return;  // outer check handles it
        last_rigid_mismatch() = {};
        last_meet_refusal() = {};
        TypeRef vfrom_ = from, vto_ = to;
        if (TypeRef(to).kind() == LogosType::Kind::FnPtr && LogosType::is_fn_value_kind(TypeRef(from).kind())) {
            logos::probe::census(permissive ? "fnptr.cv.arrive.permissive" : "fnptr.cv.arrive.strict");
            vto_ = fnptr_sup_view_(to);
            vfrom_ = fnptr_sub_view_(from, vto_);
        } else if (fpv_mentions_fnptr_(to)) {   // the same views at a fn pointer NESTED in a covariant-shaped position
            std::function<bool(TypeRef&, TypeRef&, int)> nest_ = [&](TypeRef& f_, TypeRef& t_, int d_) -> bool {
                using K = LogosType::Kind;
                if (!f_ || !t_ || d_ > 24) return false;
                const auto k_ = TypeRef(t_).kind();
                if (k_ == K::FnPtr && LogosType::is_fn_value_kind(TypeRef(f_).kind())) {
                    logos::probe::census("fnptr.cv.nested.view");
                    t_ = fnptr_sup_view_(t_);
                    f_ = fnptr_sub_view_(f_, t_);
                    return true;
                }
                if (TypeRef(f_).kind() != k_) return false;
                if (k_ == K::Ref || k_ == K::MutRef) {
                    TypeRef fp_ = TypeRef(f_).pointee(), tp_ = TypeRef(t_).pointee();
                    if (!nest_(fp_, tp_, d_ + 1)) return false;
                    f_ = make_ref(k_ == K::MutRef, fp_, std::string(TypeRef(f_).lifetime()));
                    t_ = make_ref(k_ == K::MutRef, tp_, std::string(TypeRef(t_).lifetime()));
                    return true;
                }
                if (k_ == K::Tuple && TypeRef(f_).tuple_elems().size() == TypeRef(t_).tuple_elems().size()) {
                    std::vector<TypeRef> fe_, te_;
                    bool any_ = false;
                    for (size_t i = 0; i < TypeRef(t_).tuple_elems().size(); ++i) {
                        TypeRef a_ = TypeRef(f_).tuple_elems()[i], b_ = TypeRef(t_).tuple_elems()[i];
                        any_ |= nest_(a_, b_, d_ + 1);
                        fe_.push_back(a_);
                        te_.push_back(b_);
                    }
                    if (!any_) return false;
                    f_ = make_tuple_type(std::move(fe_));
                    t_ = make_tuple_type(std::move(te_));
                    return true;
                }
                if (k_ == K::Array) {
                    TypeRef a_ = TypeRef(f_).elem(), b_ = TypeRef(t_).elem();
                    if (!nest_(a_, b_, d_ + 1)) return false;
                    f_ = make_array(a_, TypeRef(f_).arr_size(), std::string_view(TypeRef(f_).arr_size_var()));
                    t_ = make_array(b_, TypeRef(t_).arr_size(), std::string_view(TypeRef(t_).arr_size_var()));
                    return true;
                }
                if ((k_ == K::Enum || k_ == K::Struct) && TypeRef(f_).type_args().size() == TypeRef(t_).type_args().size() &&
                    !TypeRef(t_).type_args().empty()) {
                    std::vector<TypeRef> fa_, ta_;
                    bool any_ = false;
                    for (size_t i = 0; i < TypeRef(t_).type_args().size(); ++i) {
                        TypeRef a_ = TypeRef(f_).type_args()[i], b_ = TypeRef(t_).type_args()[i];
                        any_ |= nest_(a_, b_, d_ + 1);
                        fa_.push_back(a_);
                        ta_.push_back(b_);
                    }
                    if (!any_) return false;
                    if (k_ == K::Enum) {
                        f_ = make_generic_enum(TypeRef(f_).enum_name(), std::move(fa_), TypeRef(f_).lifetime_args(), TypeRef(f_).pkg_name());
                        t_ = make_generic_enum(TypeRef(t_).enum_name(), std::move(ta_), TypeRef(t_).lifetime_args(), TypeRef(t_).pkg_name());
                    } else {
                        f_ = make_generic_struct(TypeRef(f_).struct_name(), std::move(fa_), TypeRef(f_).lifetime_args(), TypeRef(f_).pkg_name());
                        t_ = make_generic_struct(TypeRef(t_).struct_name(), std::move(ta_), TypeRef(t_).lifetime_args(), TypeRef(t_).pkg_name());
                    }
                    return true;
                }
                return false;
            };
            nest_(vfrom_, vto_, 0);
        }
        if (variance_ok(vfrom_, vto_, permissive)) return;
        auto [es, gs] = type_str_pair(to, from);
        // A meet token is hidden by type_str: name the regions the value was built from and the one that fails.
        if (auto [mt_, mm_, mo_] = last_meet_refusal();
            !mt_.empty() && (type_mentions_lt_(from, mt_) || type_mentions_lt_(to, mt_)) &&
            (mm_.empty() || region_words_(mm_) != region_words_(mo_))) {   // two slots one sentence cannot tell apart
            SemaLifetimeSubst hide_;   // the token's slot prints as `'_`, not as a missing argument
            hide_[mt_] = "";
            const std::string es_ = type_display(subst_type_sema(to, {}, hide_), true),
                              gs_ = type_display(subst_type_sema(from, {}, hide_), true);
            if (!mm_.empty())
                error(std::format("{}: lifetime may not live long enough — a {} built from {} is used as {}, "
                                  "and {} does not outlive {}",
                                  ctx, gs_, region_words_(mt_), es_, region_words_(mm_), region_words_(mo_)));
            else
                error(std::format("{}: lifetime may not live long enough — a {} built from {} is used as {}, "
                                  "and {} outlives none of them",
                                  ctx, gs_, region_words_(mt_), es_, region_words_(mo_)));
            return;
        }
        // Two spellings that agree carry the difference in a region the
        // short form hides (`Foo<'static>` vs `Foo`): print the source form.
        if (es == gs) es = type_str(to, true), gs = type_str(from, true);
        // Still one spelling twice: `to` is an INSTANTIATED signature and the
        // written region names died in the instantiation. The declared form is
        // the only spelling that names them. PROBES.md, round 2026-09-04d.
        if (es == gs && decl_form) {
            auto ds_ = type_str(decl_form, true);
            if (ds_ != gs) es = ds_;
        }
        // A minted region is unspellable and `type_str` hides it, so a refusal
        // between two ELIDED slots printed one spelling twice and named no
        // region at all. Name the parameters they were minted for.
        auto& rm_ = last_rigid_mismatch();
        auto& org_ = minted_lt_origin();
        auto ox_ = org_.find(rm_.first), oy_ = org_.find(rm_.second);
        if (!rm_.first.empty() && rm_.first != rm_.second &&
            ox_ != org_.end() && oy_ != org_.end() && ox_->second != oy_->second) {
            error(std::format("{}: the elided lifetime of {} and the elided "
                              "lifetime of {} are two distinct regions of this "
                              "signature and no bound relates them — give them "
                              "one name (e.g. `fn f<'a>(.. &'a ..)`)",
                              ctx, oy_->second, ox_->second));
            return;
        }
        // LANDED 2026-09-03b — ONE side is a CLOSURE parameter's elided slot and
        // the other a name the user WROTE. Naming the slot and the binder is the
        // whole content of the refusal; `expected &'a i64, got &i64` states
        // neither. Keyed on closure_minted_lts(), not on lt_is_minted: the
        // unrestricted form re-words 46 pinned diagnostics for 0 extra rows
        // (measured, src/compiler/PROBES.md 2026-09-03b).
        if (logos::probe::arm_closmint() && !rm_.first.empty() &&
            rm_.first != rm_.second &&
            closure_minted_lts().count(rm_.first) !=
                closure_minted_lts().count(rm_.second)) {
            const bool fm_ = closure_minted_lts().count(rm_.first) != 0;
            const std::string& mn_ = fm_ ? rm_.first : rm_.second;
            const std::string& wn_ = fm_ ? rm_.second : rm_.first;
            auto om_ = org_.find(mn_);
            if (om_ != org_.end() && !wn_.empty() && !lt_is_minted(wn_)) {
                if (lt_is_impl_anon(wn_))  // an impl header's `'_` has no name to write
                    error(std::format("{}: the elided lifetime of {} is a region distinct "
                                      "from the anonymous lifetime `'_` of the impl's self "
                                      "type, and no bound relates them",
                                      ctx, om_->second));
                else
                    error(std::format("{}: the elided lifetime of {} is a region "
                                      "distinct from {}, and no bound relates them "
                                      "— name it {}",
                                      ctx, om_->second, wn_, wn_));
                return;
            }
        }
        const bool impl_anon_ = type_mentions_impl_anon_(from) || type_mentions_impl_anon_(to);
        // Several anonymous impl binders print as one spelling (`'_`): number them.
        const bool numbered_ = impl_anon_ && es == gs;
        if (numbered_)
            es = type_str(number_impl_anon_lts_(to), true), gs = type_str(number_impl_anon_lts_(from), true);
        // Two DISTINCT elided regions still print alike: number them (`'1`, `'2`).
        bool minted_numbered_ = false;
        if (!numbered_ && es == gs) {
            std::unordered_map<std::string, std::string> nm_;
            auto to_n = number_minted_lts_(to, nm_);
            auto from_n = number_minted_lts_(from, nm_);
            if (nm_.size() >= 2) {
                es = type_str(to_n, true); gs = type_str(from_n, true);
                minted_numbered_ = es != gs;
            }
        }
        es = fnptr_binder_prefix_(to, from) + es;
        gs = fnptr_binder_prefix_(from, to) + gs;
        if (minted_numbered_) {
            error(std::format("{}: variance mismatch — expected {}, got {} — `'1`, `'2`, … are "
                              "the elided lifetimes, in order of appearance: distinct regions, "
                              "and no bound relates them", ctx, es, gs));
            return;
        }
        error(std::format("{}: variance mismatch — expected {}, got {} — "
                          "lifetime structure incompatible "
                          "(check &mut invariance / contravariance rules){}",
                          ctx, es, gs,
                          numbered_ ? " — `'_#1`, `'_#2`, … are the anonymous lifetimes of the impl's "
                                      "self type, in order: each is a region of the whole impl"
                          : impl_anon_ ? " — `'_` in the impl's self type is a region of the whole "
                                         "impl, not an elided lifetime of this function"
                          : ""));
    }

    // ── Type resolution ──────────────────────────────────────────

    TypeRef resolve_type(writ::TinyMapView node);
    TypeRef resolve_type_node_(writ::TinyMapView node);   // resolve_type without the R1b sink
    // Hash a bare writ_lit AST (WRIT_MAP / _ARRAY / scalars) and register
    // its lowered LIR WritVal in cur_prog_->wstatic_registry_; return the
    // corresponding WStaticLit TypeRef. Shared between the LIT_WSTATIC type-
    // arg handler in resolve_type and `pub const X: WritStatic = @{...};`
    // recognition in collect_const.
    TypeRef resolve_wstatic_value(writ::TinyMapView val_node);
    // ADR 0021 C1 — canonical CFG value-column representation. A value column
    // whose type cannot ride `<type:T>` (an unsized / VLE column — `str`, the
    // Slice<u8> shape, today) is represented in the config document as a bare
    // string TAG ("str"), identically on BOTH arrival paths: the concrete-decl
    // path (emit_cfg_doc) emits the literal tag, and a generic `<type:V>`
    // substituted at V=str must canonicalize to the SAME tag. Without this, a
    // generic `Map<u64,str>` (WRIT_TYPE_LIT → `<type:&[u8]>`) and a concrete
    // str-map (WRIT_STR `"str"`) hash to DIFFERENT families — an identity
    // split. Returns the tag text WITHOUT quotes ("str"), or "" when T is
    // sized and rides `<type:T>`. ONE definition, consumed by the identity
    // hash (resolve_wstatic_value) AND the source render (render_writ_val_inner_
    // / render_expr_src), so a value type has ONE CFG representation.
    std::string cfg_str_tag_(TypeRef t) const;
    // ADR 0030 R0 M6: the CFG document handed to the container factory, as a
    // compacted Writ doc (root LIT_WSTATIC) instead of rendered text. The copy
    // is CANONICAL: a `<type:T>` slot becomes WRIT_TYPE_LIT{NAME: type_str(T),
    // VALUE: T's spelling} (or WRIT_STR "str" for an unsized slot), so it
    // re-hashes to `hash` with no type in scope. `rehash` is the identity walk;
    // a copy that hashes differently is an ICE, never a look-alike family.
    std::string wstatic_cfg_doc_(writ::TinyMapView val_node, uint64_t hash,
                                 const std::function<uint64_t(writ::TinyMapView)>& rehash);
    // ADR 0021: the metaclass wrapper type over a config document —
    // `CtrClass<@hs(CFG)>`. Canonical construction site (pkg threaded).
    TypeRef make_metaclass_wrapper(TypeRef cfg) {
        LogosTypeBuilder wt;
        wt.kind = LogosType::Kind::Struct;
        wt.struct_name = "CtrClass";
        wt.pkg_name = "logos.lcm.canon.metaclass";
        wt.type_args.push_back(cfg);
        return pool_->alloc(std::move(wt));
    }
    // Generic compile-time const under CONCRETE args (ADR 0021: shared by the
    // type-position use site and the typeof(<container-decl>) bridge).
    TypeRef resolve_generic_wstatic_const(const std::string& name,
                                          const std::vector<TypeRef>& args);

    // ── Collection phase ─────────────────────────────────────────

    void collect(const std::vector<writ::Writ>& asts);
    void simplify_all_types();
    void check_supertrait_impls();
    // Supertrait-closure vtable layout — single source of truth for dyn-Trait
    // slot ordering (see LTraitDef.vtable_method_order / upcast_supertraits).
    void trait_vtable_layout(
        const std::string& trait,
        std::vector<std::pair<std::string, const SemaTraitMethodInfo*>>& method_order,
        std::vector<std::string>& upcast_supers);
    std::string read_package_name(writ::TinyMapView mod);
    void check_ctor_fields_pub_(const SemaStructInfo& si, std::string_view sname);
    void check_pub_access(const Visibility& vis, const std::string& def_package,
                          std::string_view item_name, const std::string& def_module_id);
    void check_pub_access(const Visibility& vis, const std::string& def_package, std::string_view item_name) {
        check_pub_access(vis, def_package, item_name, pkg_module_(def_package));
    }
    // ADR 0054 D2 without a diagnostic: what a glob import brings in.
    bool item_visible_(const Visibility& vis, const std::string& pkg) const {
        return pkg.empty() || cur_package_.empty() || pkg == cur_package_ ||
               is_accessible_from(vis, pkg_module_(pkg), cur_package_, cur_module_id_);
    }
    // The Visibility of item `name` of `pkg` in namespace `ns` (a fn: its
    // widest overload; Value also answers a tuple / unit struct's constructor).
    std::optional<Visibility> item_vis_(DefNs ns, const std::string& pkg, std::string_view name) const {
        DefId d = defs_.find(ns, pkg, name);
        if (d && defs_[d].kind == DefKind::Fn) {
            std::optional<Visibility> v;
            for (auto* tbl : {&func_overloads_, &generic_overloads_})
                if (auto oit = tbl->find(std::string(name)); oit != tbl->end())
                    for (const auto& sym : oit->second) {
                        auto& fns = tbl == &func_overloads_ ? funcs_ : generic_funcs_;
                        if (auto fit = fns.find(sym); fit != fns.end() && fit->second.package == pkg &&
                            (!v || fit->second.vis.is_public || (!v->is_public && fit->second.vis.scope.size() < v->scope.size())))
                            v = fit->second.vis;
                    }
            return v;
        }
        if (d && ns == DefNs::Value) return defs_[d].vis;
        const DefId t = type_id(pkg, name);
        if (auto it = structs_.find(t); it != structs_.end()) return it->second.vis;
        if (auto it = datatypes_.find(t); it != datatypes_.end()) return it->second.vis;
        if (auto it = enums_.find(t); it != enums_.end()) return it->second.vis;
        if (auto* ti = trait_info(t)) return ti->vis;
        if (auto it = type_aliases_.find(sema_key(pkg, name)); it != type_aliases_.end()) return it->second.vis;
        return std::nullopt;
    }
    // D4: that item is visible from package `from`: a glob there brings it in
    // (V11), a glob re-export there re-exports it.
    bool visible_from_(DefNs ns, const std::string& pkg, std::string_view name, const std::string& from) const {
        auto v = item_vis_(ns, pkg, name);
        return !v || pkg.empty() || pkg == from || is_accessible_from(*v, pkg_module_(pkg), from, pkg_module_(from));
    }
    // `pkg.name` named through `pkg`'s re-exports, `pub use p.Item [as A];` or a
    // glob `pub use p;` (transitively): the item's {package, name}.
    std::optional<std::pair<std::string, std::string>> reexported_(const std::string& pkg, std::string_view name,
                                                                   DefNs ns) const {
        if (const auto* re = pub_item_alias_(pkg, name)) return std::pair{re->pkg, re->item};
        StrSet seen;
        seen.insert(pkg);
        std::vector<std::string> via;
        collect_reexports(pkg, seen, via);
        for (const auto& p : via) {
            if (const auto* re = pub_item_alias_(p, name)) return std::pair{re->pkg, re->item};
            if ((defs_.find(ns, p, name) || (ns == DefNs::Value && structs_.count(type_id(p, name)))) &&
                visible_from_(ns, p, name, pkg))
                return std::pair{p, std::string(name)};
        }
        return std::nullopt;
    }
    // An inherent associated constant named by a path (ADR 0054 D3, rustc E0624).
    void check_assoc_const_vis_(const AssocConstEntry& e, std::string_view name) {
        if (!item_visible_(e.vis, e.package))
            error(std::format("associated constant `{}` is private (E0624)", name));
    }
    std::string vis_denial_(const Visibility& vis, std::string_view item_name, const std::string& def_package) const;
    bool no_reachable_method_(TypeRef self, std::string_view name);
    const std::string& pkg_module_(std::string_view pkg) const {
        static const std::string kNone;
        auto it = pkg_module_ids_.find(std::string(pkg));
        return it != pkg_module_ids_.end() ? it->second : kNone;
    }
    void check_type_bounds(const std::string& target_name,
                           const std::vector<TypeParam>& type_params,
                           const std::vector<TypeRef>& args);
    void check_impl_trait_ret_bound(writ::TinyMapView ret_node, TypeRef hidden,
                                    std::string_view fn_name);
    // ── ADR 0021 Phase 4a: factory-backed marker deferral ────────
    // `CtrClass<WStaticLit>` from logos.lcm.canon.metaclass is the
    // (wave-0, only) factory-backed metaclass marker: its CtrFamily impl is
    // GENERATED by the driver's mono→factory drain, which runs after this
    // sema round. A trait-bound failure or an unresolved assoc-type
    // projection against such a marker is therefore deferred, not diagnosed:
    // the deferral records a REQUIRED factory demand on cur_prog_ and the
    // post-drain re-sema re-checks strictly (the impl exists by then; a
    // still-deferring round is escalated to a hard error by the driver).
    // Returns the CFG doc's content hash when `t` is such a marker.
    std::optional<uint64_t> factory_backed_marker_hash(TypeRef t) const;
    // Record the required demand (dedup by hash); false when `t` is not a
    // factory-backed marker or no program is being lowered (stay strict).
    bool defer_factory_backed(TypeRef t);
    // As defer_factory_backed, for a type that IS or CONTAINS (`QueueClass<
    // CtrClass<CFG>, T>`, `<…>::Handle`) a marker whose family is still OWED:
    // once the drain has emitted its `impl CtrFamily` a missing trait item is
    // the program's own E0277, not the factory's.
    bool defer_factory_pending(TypeRef t);
    TypeRef pending_factory_marker_in_(TypeRef t);
    // True when the type AST subtree contains a GENERIC_INST of a registered
    // generic const (probed lazily at alias USE time — generic_consts_ is
    // fully populated by then, unlike at alias-collect time).
    bool type_ast_mentions_generic_const(writ::TinyMapView n);
    // Quiet-probe mode for check_type_bounds: bound-based partial-spec
    // selection (a `struct S<T: Bounds>` spec matches only when the concrete
    // arg SATISFIES the bounds) must test satisfaction without emitting
    // diagnostics. The probe flag turns every failure site in
    // check_type_bounds into `bounds_probe_ok_ = false` instead of error().
    bool bounds_probe_    = false;
    bool bounds_probe_ok_ = true;
    // At a call, a type parameter's `T: 'x` with a named region is judged by
    // check_call_tparam_outlives_, which instantiates 'x; check_type_bounds keeps 'static.
    bool tp_outlives_at_call_ = false;
    struct TpOutlivesAtCall {
        SemaChecker& s; bool was;
        explicit TpOutlivesAtCall(SemaChecker& s_) : s(s_), was(s_.tp_outlives_at_call_) { s.tp_outlives_at_call_ = true; }
        ~TpOutlivesAtCall() { s.tp_outlives_at_call_ = was; }
    };
    void check_trait_call_outlives_(const std::string& callee, const SemaTraitMethodInfo& m,
                                    const SemaSubst& subst, const std::vector<lir::LExprPtr>& args);
    void check_call_tparam_outlives_(const std::string& callee, const SemaFuncInfo& fi,
                                     const std::vector<TypeRef>& type_args, const std::vector<lir::LExprPtr>& args);
    bool type_bounds_satisfied_quiet(const std::string& target_name,
                                     const std::vector<TypeParam>& type_params,
                                     const std::vector<TypeRef>& args) {
        bool was = bounds_probe_, wok = bounds_probe_ok_;
        bounds_probe_ = true; bounds_probe_ok_ = true;
        check_type_bounds(target_name, type_params, args);
        bool ok = bounds_probe_ok_;
        bounds_probe_ = was; bounds_probe_ok_ = wok;
        return ok;
    }
    void collect_module(writ::TinyMapView mod, int phase);
    void collect_annotated_type_item_(writ::TinyMapView item, const std::vector<writ::TinyMapView>& pending_annots);
    // ADR 0021: container-decl registration split from collect phase 2 —
    // also runs for cache-skipped binary holders (containers_ is not cached).
    void register_container_decls(writ::TinyMapView mod);
    void collect_enum(writ::TinyMapView node);
    void collect_type_alias(writ::TinyMapView node);
    void collect_const(writ::TinyMapView node);
    void collect_static_(writ::TinyMapView item);
    // `#[global_allocator]` (ADR 0056 D3): on a static, once per program, of a GlobalAlloc type.
    void check_global_allocator_(writ::TinyMapView item, const std::vector<writ::TinyMapView>& annots);
    bool global_allocator_seen_ = false;
    void lower_static_def_(writ::TinyMapView item, lir::LProgram& prog);
    void lower_named_trait_(writ::TinyMapView item, lir::LProgram& prog,
                            const std::function<void(DeclBuilder&)>& annots = {});
    void collect_trait(writ::TinyMapView node);
    void collect_impl(writ::TinyMapView node);
    void collect_struct_spec(writ::TinyMapView node,
                             const StructAttrFlags* attr_flags = nullptr);
    void collect_struct(writ::TinyMapView node);
    void collect_schema(writ::TinyMapView node);        // ADR 0011: `schema S {…}`
    void collect_schema_enum(writ::TinyMapView node);   // ADR 0011: `schema enum E {…}`
    void collect_datatype(writ::TinyMapView node, bool is_annotation_type = false);
    TypeRef try_resolve_as_known_type(std::string_view name);
    bool is_known_type_name(std::string_view name) const;
    void extract_typevars_from_type_node(writ::TinyMapView node,
                                         std::vector<TypeParam>& out);
    bool is_specialization_fn(writ::TinyMapView node);
    bool is_specialization_struct(writ::TinyMapView node);
    DeclBuilder lower_spec_struct(writ::TinyMapView node);
    DeclBuilder lower_spec_fn(writ::TinyMapView node);
    void collect_fn(writ::TinyMapView node, std::string_view struct_ctx = {},
                    std::string_view trait_ctx = {}, std::string_view name_override = {});
    // ── BLOCK-LOCAL FN ITEMS (`fn inner() {..}` in a body; Rust items of a
    // block scope) ── registered at collect under `<outer>$<inner>`, visible
    // in their whole enclosing body (a forward use, recursion, siblings), and
    // lowered after the enclosing fn as fns of their own: an item captures
    // nothing (rustc E0434). Keyed (outer, name, line): the HIR rewrites the
    // node, so its address is no key.
    StrMap<std::string> nested_fn_sym_;
    std::vector<StrMap<std::string>> local_fn_items_;   // the enclosing bodies' name -> symbol
    struct PendingNestedFn { writ::TinyMapView node; std::string sym; std::vector<StrMap<std::string>> scope;
                             std::vector<StrMap<std::string>> types; std::optional<ImportScope> imports; };
    // Block-local TYPE items (`struct P {..}` in a body): registered at collect
    // under `<outer>$P` (a copy of the node carrying that name), lowered as
    // items of their module, and named `P` in the enclosing body — its
    // statements, its other local items, its nested fns — through a scoped
    // item alias, as a `use … as P` names a type (LocalTypeScope).
    struct LocalTypeItem { size_t ast_idx; writ::TinyMapView node; std::vector<StrMap<std::string>> types;
                           std::optional<ImportScope> imports; };
    std::map<std::string, LocalTypeItem> local_type_items_;  // nested_fn_key_ -> the hoisted copy
    // The attributes before the statement item being collected, and every
    // attribute seen in a body (ast index, node) for the unknown-attribute walk.
    std::vector<writ::TinyMapView> local_item_annots_;
    std::vector<std::pair<size_t, writ::TinyMapView>> local_annots_;
    // A block-local type with attributes: a handler trigger among them makes it
    // a metaprog target whose emitted docs live in its block (SemaOptions::
    // ast_home = `home`, the "<ast>:<offset>" of the item).
    struct LocalAnnotated { size_t ast_idx; writ::TinyMapView item; std::vector<writ::TinyMapView> annots;
                            std::string home, sym; };
    std::vector<LocalAnnotated> local_annotated_;
    // home -> the block a local type was collected in: its fn, its local types
    // in scope, its block imports. A homed doc's items are collected there.
    struct LocalHome { std::string outer; std::vector<StrMap<std::string>> types; std::optional<ImportScope> imports; };
    std::map<std::string, LocalHome> local_homes_;
    static std::string local_home_key_(size_t ai, writ::TinyMapView n) {
        return std::to_string(ai) + ":" + std::to_string(n.offset().value());
    }
    void collect_homed_items_(writ::TinyMapView mod);
    std::vector<StrMap<std::string>> local_type_scopes_;     // the enclosing bodies' name -> symbol
    // `seen`: the local type names of the block being walked (a second one is
    // E0428); `nested`: inside an inner block of the body.
    // A block-local type item: a named struct, enum, type alias or trait.
    bool local_type_item_(writ::TinyMapView n) {
        using namespace sema_detail;
        const int32_t c = code_of(n);
        return (c == la::STRUCT || c == la::ENUM || c == la::TYPE_ALIAS || c == la::TRAIT_DEF) && n.has_key(la::NAME);
    }
    void assign_local_type_syms_(writ::AnyVal v, const std::string& outer, StrMap<uint32_t>& seen,
                                 bool nested = false, int depth = 0);
    void local_types_of_(writ::AnyVal v, const std::string& outer, StrMap<std::string>& out, int depth = 0);
    struct LocalTypeScope {
        SemaChecker& s;
        std::vector<std::pair<std::string, std::optional<std::pair<std::string, std::string>>>> saved;
        explicit LocalTypeScope(SemaChecker& sc) : s(sc) {
            for (const auto& m : s.local_type_scopes_)
                for (const auto& [name, sym] : m) {
                    auto it = s.cur_imports_.item_aliases.find(name);
                    saved.emplace_back(name, it == s.cur_imports_.item_aliases.end()
                                                 ? std::nullopt : std::optional(it->second));
                    s.cur_imports_.item_aliases[name] = {s.cur_package_, sym};
                }
        }
        ~LocalTypeScope() {
            for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
                if (it->second) s.cur_imports_.item_aliases[it->first] = *it->second;
                else s.cur_imports_.item_aliases.erase(it->first);
            }
        }
    };
    // An inner block's own local items (fns, consts, types) are in scope in
    // that block only, as Rust's are (the walkers stop at an inner block);
    // `local_item_outer_`: the enclosing fn's symbol base, as they key them.
    std::vector<std::string> local_item_outer_;
    // A block's `use` declarations: merged into the import scope while the
    // block is collected (`diagnose`: its import errors) and lowered (its value
    // imports checked); an item hoisted out of the block keeps that scope.
    int block_imports_active_ = 0;
    // Building a block's import scope: a `pub use` there exports nothing
    // (no package re-export is recorded), as in Rust.
    int block_import_scope_ = 0;
    std::optional<ImportScope> block_imports_snapshot_() const {
        return block_imports_active_ ? std::optional<ImportScope>(cur_imports_) : std::nullopt;
    }
    struct BlockItemScope {
        SemaChecker& s;
        bool fns = false, types = false;
        std::optional<ImportScope> saved_imports;
        std::optional<LocalTypeScope> lts;
        BlockItemScope(SemaChecker& sc, writ::TinyMapView block, std::string outer = {}, bool diagnose = false,
                       bool check_values = true)
            : s(sc) {
            using namespace sema_detail;
            if (block.is_null() || !block.has_key(la::ITEMS) || !s.block_has_items_(block)) return;
            std::vector<writ::AnyVal> uses;
            auto items = s.arr_of(block.get(la::ITEMS.code));
            for (uint64_t i = 0; i < items.size(); ++i)
                if (auto u = s.map_of(items.get(i));
                    !u.is_null() && (s.code_of(u) == la::USE || s.code_of(u) == la::USE_VARIANTS))
                    uses.push_back(items.get(i));
            if (!uses.empty()) {
                const uint32_t saved_line = s.node_line_;
                const auto saved_ctx = s.ctx_;
                auto root = s.map_of(s.synth_node(la::MODULE.code, s.node_line_, {{la::USES.code, s.synth_array(uses)}}));
                ++s.block_import_scope_;
                ImportScope add = s.build_import_scope_(root, diagnose);
                --s.block_import_scope_;
                if (!diagnose && check_values) s.check_imports_of_(add);
                s.node_line_ = saved_line;
                s.ctx_ = saved_ctx;
                saved_imports = s.cur_imports_;
                auto& ci = s.cur_imports_;
                for (auto& p : add.wildcard_packages) ci.wildcard_packages.push_back(std::move(p));
                for (auto& [k, v] : add.pkg_from_module_id) ci.pkg_from_module_id[k] = std::move(v);
                for (auto& [k, v] : add.variant_aliases) ci.variant_aliases[k] = std::move(v);
                for (auto& [k, v] : add.item_aliases) { ci.value_aliases.erase(k); ci.item_aliases[k] = std::move(v); }
                for (auto& [k, v] : add.value_aliases) { ci.item_aliases.erase(k); ci.value_aliases[k] = std::move(v); }
                ++s.block_imports_active_;
            }
            if (outer.empty() && !s.local_item_outer_.empty()) outer = s.local_item_outer_.back();
            if (outer.empty()) return;
            StrMap<std::string> f, t;
            s.nested_fn_items_of_(block.get(la::ITEMS.code), outer, f, 1);
            s.local_types_of_(block.get(la::ITEMS.code), outer, t, 1);
            if (!f.empty()) { s.local_fn_items_.push_back(std::move(f)); fns = true; }
            if (!t.empty()) { s.local_type_scopes_.push_back(std::move(t)); types = true; lts.emplace(s); }
        }
        ~BlockItemScope() {
            lts.reset();
            if (types) s.local_type_scopes_.pop_back();
            if (fns) s.local_fn_items_.pop_back();
            if (saved_imports) { s.cur_imports_ = std::move(*saved_imports); --s.block_imports_active_; }
        }
    };
    std::vector<std::unique_ptr<BlockItemScope>> hir_block_scopes_;   // the blocks the HIR walk is inside
    std::vector<PendingNestedFn> pending_nested_fns_;
    void drain_nested_fns_(lir::LProgram& prog);
    static std::string nested_fn_key_(std::string_view outer, std::string_view name, uint32_t line) {
        return std::string(outer) + "|" + std::string(name) + "|" + std::to_string(line);
    }
    // The symbol of the block-local item `name` of `outer`: `<outer>$<name>`,
    // its line appended when another item already has that symbol. Its
    // diagnostics say `name`, as rustc's do (hoisted_names_global).
    std::string hoist_local_sym_(const std::string& outer, const std::string& name, uint32_t line) {
        const std::string key = nested_fn_key_(outer, name, line);
        if (auto it = nested_fn_sym_.find(key); it != nested_fn_sym_.end()) return it->second;
        std::string sym = outer + "$" + name;
        for (auto& [k, sv] : nested_fn_sym_) if (sv == sym) { sym += "$" + std::to_string(line); break; }
        hoisted_names_global()[sym] = name;
        nested_fn_sym_[key] = sym;
        return sym;
    }
    void collect_nested_fns_(writ::AnyVal v, const std::string& outer, int depth = 0);
    void nested_fn_items_of_(writ::AnyVal v, const std::string& outer, StrMap<std::string>& out, int depth = 0);
    // Does the subtree declare a block-local item (or a block `use`)? The walks
    // above and BlockItemScope act only on such nodes, so a body without one —
    // nearly every stdlib body — skips them. Answering yes too often is safe.
    // Blocks are memoized by node.
    bool has_block_items_(writ::AnyVal v, int depth = 0);
    bool small_leaf_body_(writ::AnyVal v, int& budget);
    int opt_level_ = 0;   // SemaOptions::opt_level
    bool block_has_items_(writ::TinyMapView block, int depth = 0);
    std::unordered_map<const void*, bool> block_items_memo_;
    std::string local_fn_item_(std::string_view name) const {
        for (auto it = local_fn_items_.rbegin(); it != local_fn_items_.rend(); ++it)
            if (auto f = it->find(name); f != it->end()) return f->second;
        return {};
    }

    // ── Auto trait satisfaction ───────────────────────────────────

    // Recursively checks whether type T satisfies auto trait `trait_name`
    // (e.g. "Send" or "Sync"). Returns true if satisfied.
    bool is_auto_trait_satisfied(TypeRef tv, std::string_view trait_name,
                                  StrSet& visited);

    // Set by is_auto_trait_satisfied when it finds a non-satisfying field.
    struct AutoTraitOffender {
        std::string      field_name;
        TypeRef field_ty = nullptr;
    };
    AutoTraitOffender last_offender_;

    // ── Loop depth / return type ─────────────────────────────────

    int loop_depth_ = 0;
    // Stack of currently-active labelled loops. Only non-empty labels are
    // pushed. Used by `break 'label` / `continue 'label` to validate that
    // the label is in scope (closes B-st-05 — break with bad label leaked
    // to mlir-gen).
    std::vector<std::string> active_loop_labels_;
    bool inside_unsafe_ = false;
    // Phase 1B: when resolving a type AST node, only contexts that genuinely
    // permit an unsized result set this flag (e.g. a turbofish type argument
    // bound for a `T: ?Sized` parameter, or an impl-self-type at a `?Sized`
    // position). Default OFF: bare `[T]` / `dyn Trait` standalone produce
    // an error so unsized types never slip into value positions silently.
    bool unsized_ok_ = false;
    TypeRef ret_type_ = nullptr;
    // `-> impl Fn(A) -> R`: the ImplTrait keeps only the trait name; the
    // signature is the returned value's SHAPE (a closure literal's params).
    // Valid while ret_type_ is still `ret_shape_of_`.
    TypeRef ret_shape_ = nullptr, ret_shape_of_ = nullptr;
    // B64/B65: outlives graph of the currently-lowering fn, used by the
    // variance-aware subtype check at coercion sites.
    std::vector<std::pair<std::string, std::string>> current_outlives_;
    // B64: per-struct/enum variance table, computed once via fixed-point
    // over the program's user defs and consulted by the subtype check.
    DefVarianceTable variance_table_;
    TypeRef break_value_type_ = nullptr;  // type yielded by break <expr>
    bool break_without_value_ = false;
    // Per-active-loop break-value attribution frame. A `break 'label v`
    // attributes its value-type to the frame matching the label (an unlabeled
    // break targets the innermost frame), so a value breaking to an OUTER
    // labeled loop is no longer stolen by an inner `loop`. One frame is pushed
    // per active loop of any kind (for / while / loop). Only `loop` reads its
    // frame's value_type to become a value-yielding expression.
    struct LoopBreakFrame {
        std::string label;
        TypeRef value_type = nullptr;
        bool without_value = false;
        // "for" / "while": a loop that yields `()` — `break` with a value is
        // E0571 (only `loop` carries one). Null for `loop`.
        const char* no_value_kind = nullptr;
        // The `loop` expression's expected type: every `break` value is a
        // coercion site to it (`let b: Box<dyn Tr> = loop { break Box::new(s) }`).
        TypeRef expected = nullptr;
    };
    std::vector<LoopBreakFrame> loop_break_frames_;
    std::string pending_loop_label_;  // set by LABELED_LOOP before lowering inner loop
    // Set by `lower_loop` to communicate "no `break` reached this loop's
    // frame" back to the LOOP-as-expression caller. `loop { /* no break */ }`
    // is a diverging expression — its type is `!`, not `()`. Reset on every
    // call to `lower_loop` so a sibling loop with no diverging shape doesn't
    // poison the next one. (See logos-core item 1.1.)
    bool last_loop_diverged_ = false;
    // ADR 0030 S2: the `match` STATEMENTS that sit in a fn / closure body's
    // tail position — the body's last statement, and recursively the last
    // statement of a tail `if`'s branches, a tail block, a tail match arm's
    // block. Their EXPR arms are the return value. A set of nodes, not a
    // flag: a flag leaked into every match lowered while it was up (a
    // statement `match` inside a tail arm returned from its arms too) and
    // did not reach a `match` at the end of a tail `if` branch at all.
    std::unordered_set<const void*> tail_match_nodes_;
    // ADR 0030: the core layer. Every body sema lowers goes through
    // hir_body_ first; sema then never meets a surface form (hir_gate_).
    hir::Lowering hir_;
    // `fragment`: text parsed after the body walk (a macro's arguments, a
    // reparsed tail, include!, a spliced quote) — the loops around it are not
    // the pass's to see (hir_lower.hpp).
    writ::TinyMapView hir_body_(writ::AnyVal body, bool fragment = true) {
        hir_.set_file(file_);
        hir_.set_lang_paths([this](std::string_view l) -> std::string {
            const LangItem* li = lang_item(l);
            return li ? (li->package.empty() ? li->name : li->package + "::" + li->name) : std::string();
        });
        hir_.set_type_resolver([this](std::string_view n) { return resolve_type_path_(n); });
        hir_.set_value_resolver([this](std::string_view n) { return resolve_value_path_(n); });
        hir_.set_qual_type_probe([this](std::string_view pkg, std::string_view name) {
            const auto dot = pkg.rfind('.');
            if (dot == std::string_view::npos) return false;
            const std::string pre(pkg.substr(0, dot)), last(pkg.substr(dot + 1));
            if (defs_.find(DefNs::Type, pre, last) || reexported_(pre, last, DefNs::Type).has_value()) return false;
            return bool(defs_.find(DefNs::Type, pkg, name)) || reexported_(std::string(pkg), name, DefNs::Type).has_value();
        });
        hir_.set_local_probe([this](std::string_view n) { return is_local_binding_(n); });
        hir_.set_const_bound([this](std::string_view n) -> std::optional<std::string> {
            writ::TinyMapView cv = resolve_const_value(n);
            if (!cv) return std::nullopt;
            auto r = ctfe_eval_const(cv, holder_);
            if (!r) return std::nullopt;
            using K = LogosType::Kind;
            const K k = r.value().kind;
            if (k == K::F32 || k == K::F64 || k == K::FloatLit) {
                // Shortest round-trip text, kept a FLOAT spelling (`1` -> `1.0`).
                std::string t = std::format("{}", r.value().f);
                if (t.find_first_of(".eEna") == std::string::npos) t += ".0";
                return t;
            }
            return std::to_string(r.value().i);
        });
        hir_.set_const_expr([this](writ::TinyMapView e) -> std::optional<int64_t> {
            auto r = ctfe_eval_const(e, holder_);
            using K = LogosType::Kind;
            if (!r || r.value().kind == K::Bool || r.value().kind == K::F32 || r.value().kind == K::F64 ||
                r.value().kind == K::FloatLit || r.value().kind == K::Str || r.value().kind == K::Error ||
                r.value().kind == K::Char)
                return std::nullopt;
            return r.value().i;
        });
        hir_.set_block_scope([this](writ::TinyMapView b, bool enter) {
            if (enter) hir_block_scopes_.push_back(std::make_unique<BlockItemScope>(*this, b, std::string(), false, false));
            else hir_block_scopes_.pop_back();
        });
        writ::AnyVal core = hir_.lower_body(body, /*stmt=*/false, fragment);
        hir_report_();
        return map_of(core);
    }
    static bool lookup_type_by_name_prim_(std::string_view n) { return is_builtin_type_name(n); }
    // ADR 0030 Q1: the written name of a nominal impl target (`pkg.path.S` →
    // `S`). `denoted`: the item a qualified path or a renamed import names, as
    // {pkg, name}; untouched when the bare name resolves by scope. A qualified
    // GENERIC target is refused. `report`: collect_impl says it once;
    // lower_impl_block only keys.
    // One impl target: its registry key, the type `Self` binds to (null for a
    // plain nominal target, recovered by name), and for `impl Tr for &[T]` the
    // reference as written (the C-OBL fact's Self).
    struct ImplTarget { std::string key; TypeRef self = nullptr; TypeRef written_ref_slice = nullptr; };
    ImplTarget impl_target_(writ::TinyMapView tnode, const std::vector<TypeParam>& impl_tps, bool report);
    // A qualified generic target `pkg.W<…>` whose head the bare name denotes
    // here: keyed as the written `W<…>` is.
    bool qual_generic_target_denoted_(writ::TinyMapView tnode) {
        using namespace sema_detail;
        if (code_of(tnode) != la::QUAL_TYPE || !tnode.has_key(la::TYPE)) return false;
        const std::string pkg = std::string(str_of(tnode.get(la::NAME.code))) + qual_suffix_(tnode);
        const std::string head(str_of(map_of(tnode.get(la::TYPE.code)).get(la::NAME.code)));
        return defs_.find(DefNs::Type, pkg, head) && resolve_type_path_(head) == pkg + "::" + head;
    }
    // `pkg.path.W<..>` whose bare name another type holds here.
    bool qual_generic_target_shadowed_(writ::TinyMapView tnode) {
        using namespace sema_detail;
        if (code_of(tnode) != la::QUAL_TYPE || !tnode.has_key(la::TYPE)) return false;
        const std::string pkg = std::string(str_of(tnode.get(la::NAME.code))) + qual_suffix_(tnode);
        const std::string head(str_of(map_of(tnode.get(la::TYPE.code)).get(la::NAME.code)));
        if (resolve_type_path_(head) == pkg + "::" + head) return false;
        return structs_.count(type_id(pkg, head)) || enums_.count(type_id(pkg, head));
    }
    std::string impl_target_name_(writ::TinyMapView tnode, bool report,
                                  std::pair<std::string, std::string>& denoted) {
        using namespace sema_detail;
        std::string first(str_of(tnode.get(la::NAME.code)));
        if (report) { node_line_ = get_line(tnode); node_span_ = get_span(tnode); }
        if (code_of(tnode) == la::QUAL_TYPE) {   // qual_generic_target_denoted_ took the rest
            if (report) error(std::format("cannot find type `{}` in package `{}` (E0412)",
                              str_of(map_of(tnode.get(la::TYPE.code)).get(la::NAME.code)),
                              first + qual_suffix_(tnode)));
            return first;
        }
        auto parts = tnode.has_key(la::QUAL_PARTS) ? arr_of(tnode.get(la::QUAL_PARTS.code)) : writ::ArrayView{};
        if (parts.size() == 0) {
            std::string n = first;
            if (auto p = type_head_pkg_(n, {})) denoted = {*p, n};
            return first;
        }
        std::string pkg = first;
        for (uint64_t i = 0; i + 1 < parts.size(); ++i)
            pkg += "." + std::string(str_of(map_of(parts.get(i)).get(la::NAME.code)));
        std::string last(str_of(map_of(parts.get(parts.size() - 1)).get(la::NAME.code)));
        std::string n = last;
        if (report || defs_.find(DefNs::Type, pkg, n))   // E0412 is said once
            if (auto p = type_head_pkg_(n, pkg)) denoted = {*p, n};
        return last;
    }
    // Q1 row 3: the item a bare type name denotes here — an alias, or a
    // struct / datatype / enum ranked PER SCOPE (lookup_type_by_name's rule) —
    // as its path; "" for a primitive, a type parameter, `Self`, or nothing.
    std::string resolve_type_path_(std::string_view name) {
        if (name.empty() || name == "Self" || name == "_" || current_type_params_.count(std::string(name))) return {};
        if (lookup_type_by_name_prim_(name)) return {};
        auto path = [](const std::string& pkg, std::string_view n) { return pkg + "::" + std::string(n); };
        if (renamed_alias_(name)) {
            const auto& target = cur_imports_.item_aliases.at(std::string(name));
            return path(target.first, target.second);
        }
        if (auto ait = alias_find(std::string(name)); ait != type_aliases_.end() && ait->second.type_params.empty())
            return path(ait->second.package, name);
        auto rank = [&](const std::string& pkg) { return pkg == cur_package_ ? 0 : pkg.empty() ? 2 : 1; };
        auto [sp, s0] = lookup_qualified_<false>(structs_, name);
        auto [dp, d0] = lookup_qualified_<false>(datatypes_, name);
        auto [ep, e0] = lookup_qualified_<false>(enums_, name);
        const int rs = s0 ? rank(sp) : 9, rd = d0 ? rank(dp) : 9, re = e0 ? rank(ep) : 9;
        const int best = std::min({rs, rd, re});
        if (best == 9) return {};
        return path(rs == best ? sp : rd == best ? dp : ep, name);
    }
    // Q1 row 3, values: the item a bare value name denotes here, Rust's
    // per-scope order — the package's own items, then the imported packages
    // (and `use E.{V}` variants), then the root package and the prelude
    // variants — as `<kind>:<path>`; "" for nothing, a type or const
    // parameter, or a name two imports supply alike.
    std::string resolve_value_path_(std::string_view name) {
        std::string r = resolve_value_path_ns_(name);
        return r.empty() ? resolve_macro_fn_path_(name) : r;
    }
    // A #[fn_macro] / #[token_macro] fn called as a function (a metacall
    // thunk calls its handler so): the macro namespace, asked only when the
    // value namespace has nothing — a value fn of the name always wins.
    std::string resolve_macro_fn_path_(std::string_view name) {
        if (name.empty()) return {};
        auto oit = func_overloads_.find(std::string(name));
        if (oit == func_overloads_.end()) return {};
        auto has = [&](const std::string& pkg) {
            for (const auto& sym : oit->second)
                if (auto fit = funcs_.find(sym); fit != funcs_.end() && fit->second.package == pkg &&
                    (fit->second.is_fn_macro || fit->second.is_token_macro)) return true;
            return false;
        };
        if (has(cur_package_)) return "fn:" + cur_package_ + "::" + std::string(name);
        std::string hit;
        for (const auto& pkg : effective_import_pkgs())
            if (pkg != cur_package_ && has(pkg)) {
                if (!hit.empty()) return {};
                hit = "fn:" + pkg + "::" + std::string(name);
            }
        return hit;
    }
    std::string resolve_value_path_ns_(std::string_view name) {
        if (name.empty() || current_type_params_.count(std::string(name))) return {};
        auto item = [&](const std::string& pkg) -> std::string {
            const std::string path = pkg + "::" + std::string(name);
            if (DefId d = defs_.find(DefNs::Value, pkg, name)) {
                switch (defs_[d].kind) {
                case DefKind::Fn:     return "fn:" + path;
                case DefKind::Const:  return "const:" + path;
                case DefKind::Static: return "static:" + path;
                default: break;
                }
            }
            auto sit = structs_.find(type_id(pkg, name));
            if (sit != structs_.end() && (sit->second.fields.empty() || sit->second.is_tuple_struct))
                return "ctor:" + path;
            return {};
        };
        if (auto r = item(cur_package_); !r.empty()) return r;
        // `use pkg.f;` names that item; it shadows every wildcard import.
        if (auto vit = cur_imports_.value_aliases.find(std::string(name)); vit != cur_imports_.value_aliases.end()) {
            const auto& vi = vit->second;
            if (vi.item == name) return item(vi.pkg);
            DefId d = defs_.find(DefNs::Value, vi.pkg, vi.item);   // `use p.f as g;`: `g` is p's `f`
            return d && defs_[d].kind == DefKind::Fn ? "fn:" + vi.pkg + "::" + vi.item : std::string();
        }
        std::string hit;
        // Extern declarations of one C symbol are one function wherever they
        // were declared (filter_visible_ collapses them the same way).
        auto extern_of = [&](const std::string& r) -> const SemaFuncInfo* {
            if (!r.starts_with("fn:")) return nullptr;
            const auto sep = r.rfind("::");
            auto fit = funcs_.find(sema_key(r.substr(3, sep - 3), name));
            return fit != funcs_.end() && fit->second.is_extern ? &fit->second : nullptr;
        };
        auto take = [&](std::string r) {
            if (r.empty() || r == hit) return true;
            if (!hit.empty()) {
                const SemaFuncInfo* a = extern_of(hit);
                const SemaFuncInfo* b = extern_of(r);
                return a && b && a->symbol_name == b->symbol_name;
            }
            hit = std::move(r);
            return true;
        };
        if (auto vit = cur_imports_.variant_aliases.find(std::string(name)); vit != cur_imports_.variant_aliases.end()) {
            auto [epkg, esi] = find_enum_by_name(vit->second);
            if (esi) take("variant:" + epkg + "::" + vit->second + "::" + std::string(name));
        }
        // `use pkg from <module>`: the package's functions from that module only.
        auto from_module_ok = [&](const std::string& pkg, const std::string& r) {
            auto mit = cur_imports_.pkg_from_module_id.find(pkg);
            if (mit == cur_imports_.pkg_from_module_id.end() || !r.starts_with("fn:")) return true;
            auto oit = func_overloads_.find(std::string(name));
            if (oit == func_overloads_.end()) return false;
            for (const auto& sym : oit->second)
                if (auto fit = funcs_.find(sym); fit != funcs_.end() &&
                    fit->second.package == pkg && fit->second.module_id == mit->second)
                    return true;
            return false;
        };
        std::vector<std::string> fn_pkgs;   // imports supplying overloads of a free fn
        bool other_kind = false, fn_conflict = false;
        for (const auto& pkg : effective_import_pkgs()) {
            if (pkg == cur_package_) continue;
            std::string r = item(pkg);
            if (!from_module_ok(pkg, r) || r.empty() || !visible_from_(DefNs::Value, pkg, name, cur_package_)) continue;
            if (r.starts_with("fn:")) { if (std::find(fn_pkgs.begin(), fn_pkgs.end(), pkg) == fn_pkgs.end()) fn_pkgs.push_back(pkg); }
            else other_kind = true;
            if (!take(std::move(r))) {
                if (!other_kind) { fn_conflict = true; continue; }   // overloads across imports: below
                return {};
            }
            if (auto pit = pub_variant_aliases_.find(pkg); pit != pub_variant_aliases_.end())
                if (auto vit = pit->second.find(std::string(name)); vit != pit->second.end() &&
                                                                     !take("variant:" + vit->second + "::" + std::string(name)))
                    return {};
        }
        // Several imports supply overloads of the name (Logos overloads by
        // signature; the prelude's option/result both export unwrap_or_i32):
        // the union of exactly those packages' sets, chosen among by the call.
        if (fn_conflict && !other_kind) {
            std::string r = "fns:";
            for (size_t i = 0; i < fn_pkgs.size(); ++i) r += (i ? "," : "") + fn_pkgs[i];
            return r + "::" + std::string(name);
        }
        if (!hit.empty()) return hit;
        return item("");
    }
    // The pass's diagnostics, each at its own line.
    void hir_report_() {
        for (auto& d : hir_.diags()) {
            const uint32_t saved_line = node_line_;
            const auto saved_span = node_span_;
            if (d.line) { node_line_ = d.line; node_span_ = 0; }
            error(d.message);
            node_line_ = saved_line; node_span_ = saved_span;
        }
        hir_.diags().clear();
    }
    // A surface form reached sema: some body entry point did not go through
    // hir_body_. Loud, never a fallback — a silent fallback is two
    // implementations of one rule again.
    hir::Origin hir_origin_(writ::TinyMapView n) {
        using namespace sema_detail;
        if (n.is_null() || !n.has_key(la::ORIGIN)) return hir::Origin::User;
        writ::AnyVal ov = n.get(la::ORIGIN.code);
        return ov.is_value() ? static_cast<hir::Origin>(ov.as_value<int64_t>()) : hir::Origin::User;
    }
    void hir_gate_(writ::TinyMapView n) {
        error(std::format("internal: a surface form (AST code {}) reached sema without "
                          "the HIR pass (ADR 0030) — a body entry point misses hir_body_",
                          code_of(n)));
    }
    void collect_tail_matches_(writ::TinyMapView block);
    // B-fn-06: when true, TAIL_EXPR statements act as implicit returns.
    // Set around fn-body lowering; cleared inside block-as-expression
    // contexts (match-arm-body, unsafe-block-as-expr, if-as-expr).
    bool tail_as_return_ = false;
    // A statement that is not its block's last: its value is discarded, so a
    // tail inside it (an `if`/`match` branch's, a nested block's) is not the
    // fn's return and must be `()` (rustc E0308). Cleared wherever a tail's
    // value is consumed (block expressions, arms, fn and closure bodies).
    bool discard_tail_ = false;
    // `-> Option<impl Tr>`: an `impl Trait` NESTED in the return type. Each hole is its
    // own opaque type (rustc): hole i (pre-order, as count_impl_positions_ /
    // opaque_positions_ number them) takes ONE hidden type, read off the returns at its
    // position, then substituted.
    static bool contains_impl_trait_(TypeRef t, int d = 0) {
        if (!t || d > 24) return false;
        if (t.kind() == LogosType::Kind::ImplTrait) return true;
        for (auto a : t.type_args()) if (contains_impl_trait_(a, d + 1)) return true;
        for (auto e : t.tuple_elems()) if (contains_impl_trait_(e, d + 1)) return true;
        return contains_impl_trait_(t.pointee(), d + 1) || contains_impl_trait_(t.elem(), d + 1);
    }
    // False at the first hole whose earlier hidden type `val` disagrees with; `bad` is its index.
    bool bind_nested_impl_hidden_(TypeRef pat, TypeRef val, std::vector<TypeRef>& hidden, size_t& at,
                                  size_t& bad, int d = 0) {
        if (!pat || d > 24) return true;
        using K = LogosType::Kind;
        if (pat.kind() == K::ImplTrait) {
            const size_t i = at++;
            if (hidden.size() <= i) hidden.resize(i + 1);
            const auto vk = val ? val.kind() : K::Error;
            if (vk == K::ImplTrait || vk == K::Never || vk == K::Error || vk == K::InferredType ||
                is_own_opaque_(val) ||
                (vk == K::TypeVar && !is_opaque_(val) && std::string_view(val.type_var_name()).starts_with("?")))
                return true;
            if (!hidden[i]) { hidden[i] = val; return true; }
            if (types_equal(val, hidden[i])) return true;
            bad = i;
            return false;
        }
        // A subtree the value does not mirror still numbers its holes.
        if (!val || pat.kind() != val.kind()) { at += count_impl_positions_(pat); return true; }
        auto pa = pat.type_args(); auto va = val.type_args();
        for (size_t i = 0; i < pa.size(); ++i)
            if (!bind_nested_impl_hidden_(pa[i], i < va.size() ? va[i] : TypeRef{}, hidden, at, bad, d + 1)) return false;
        auto pe = pat.tuple_elems(); auto ve = val.tuple_elems();
        for (size_t i = 0; i < pe.size(); ++i)
            if (!bind_nested_impl_hidden_(pe[i], i < ve.size() ? ve[i] : TypeRef{}, hidden, at, bad, d + 1)) return false;
        return bind_nested_impl_hidden_(pat.pointee(), val.pointee(), hidden, at, bad, d + 1) &&
               bind_nested_impl_hidden_(pat.elem(), val.elem(), hidden, at, bad, d + 1);
    }
    // Hole i becomes hidden[i]; a hole with none yet becomes `fill` (or stays).
    TypeRef subst_nested_impl_(TypeRef t, const std::vector<TypeRef>& hidden, size_t& at,
                               TypeRef fill = nullptr, int d = 0) {
        if (!t || d > 24 || !contains_impl_trait_(t)) return t;
        if (t.kind() == LogosType::Kind::ImplTrait) {
            const size_t i = at++;
            TypeRef h = i < hidden.size() && hidden[i] ? hidden[i] : fill;
            return h ? h : t;
        }
        auto b = t.to_builder();
        for (auto& a : b.type_args) a = subst_nested_impl_(a, hidden, at, fill, d + 1);
        for (auto& e : b.tuple_elems) e = subst_nested_impl_(e, hidden, at, fill, d + 1);
        if (b.pointee) b.pointee = subst_nested_impl_(b.pointee, hidden, at, fill, d + 1);
        if (b.elem) b.elem = subst_nested_impl_(b.elem, hidden, at, fill, d + 1);
        return pool_->alloc(std::move(b));
    }
    TypeRef subst_nested_impl_(TypeRef t, const std::vector<TypeRef>& hidden, TypeRef fill = nullptr) {
        size_t at = 0;
        return subst_nested_impl_(t, hidden, at, fill);
    }
    TypeRef impl_ret_type_inferred_ = nullptr;
    std::vector<TypeRef> nested_impl_hidden_;   // per hole of a NESTED `impl Trait` return
    // ADR 0041: a return-position `impl Trait` at a use site is an OPAQUE type: a
    // TypeVar keyed `impl#<fn>#<i>` (struct_name), named `impl Tr@<fn><args>`, whose bounds are the written ones, registered in
    // current_type_bounds_ under its name, so every question sema asks of a bounded
    // type variable answers from the bounds. Mono reveals it (LProgram::opaque_hidden).
    static bool is_opaque_(TypeRef t) {
        return t && t.kind() == LogosType::Kind::TypeVar &&
               std::string_view(t.struct_name()).starts_with("impl#");
    }
    // `captures_regions`: a lifetime is in scope where it is defined (Rust 2024 captures every one,
    // written or elided); without one the opaque type outlives what its type arguments outlive.
    struct OpaqueDef { std::vector<std::string> params; std::vector<TraitBound> bounds; std::string shown;
                       bool captures_regions = true; };
    // A region slot anywhere in `t` (written or elided), a fn type's own binders aside.
    bool type_has_region_slot_(TypeRef t, int d = 0) {
        if (!t || d > 24) return false;
        using K = LogosType::Kind;
        switch (t.kind()) {
        case K::Ref: case K::MutRef: return true;
        case K::UnsizedSlice: return type_has_region_slot_(t.elem(), d + 1);
        case K::Struct: case K::ZonedStruct: case K::Enum:
            if (!t.lifetime_args().empty() || decl_lt_arity_(t) > 0) return true;
            for (auto a : t.type_args()) if (type_has_region_slot_(a, d + 1)) return true;
            return false;
        case K::Tuple: for (auto e : t.tuple_elems()) if (type_has_region_slot_(e, d + 1)) return true; return false;
        case K::Array: return type_has_region_slot_(t.elem(), d + 1);
        case K::Ptr: return type_has_region_slot_(t.pointee(), d + 1);
        default: return false;
        }
    }
    logos::compiler::StrMap<OpaqueDef> opaque_defs_;
    // The hidden type an opaque type reveals to, its arguments substituted; null
    // while the defining fn's body is not lowered yet.
    TypeRef reveal_opaque_(TypeRef t) {
        if (!cur_prog_) return nullptr;
        auto hit = cur_prog_->opaque_hidden.find(std::string(t.struct_name()));
        if (hit == cur_prog_->opaque_hidden.end()) return nullptr;
        SemaSubst s;
        auto ta = t.type_args();
        for (size_t i = 0; i < hit->second.first.size() && i < ta.size(); ++i) s[hit->second.first[i]] = ta[i];
        return subst_type_sema(hit->second.second, s);
    }
    // An auto trait asked of an opaque type before its hidden type is known:
    // answered yes, and asked again once every body is lowered (Rust leaks the
    // hidden type's auto traits). The diagnostic is the one the site would give.
    struct DeferredOpaqueAuto { TypeRef opaque; std::string trait; Diag diag; };
    std::vector<DeferredOpaqueAuto> deferred_opaque_auto_;
    void check_deferred_opaque_auto_();
    static std::string trait_opaque_key_(std::string_view pkg, std::string_view trait,
                                         std::string_view method, size_t i) {
        return "impl#" + sema_key(pkg, trait) + "::" + std::string(method) + "#" + std::to_string(i);
    }
    bool fn_mentions_opaque_ = false;   // a local of the fn being lowered has an opaque type in its type
    static bool mentions_opaque_(TypeRef t, int d = 0) {
        if (!t || d > 24) return false;
        if (is_opaque_(t)) return true;
        for (auto a : t.type_args()) if (mentions_opaque_(a, d + 1)) return true;
        for (auto e : t.tuple_elems()) if (mentions_opaque_(e, d + 1)) return true;
        return mentions_opaque_(t.pointee(), d + 1) || mentions_opaque_(t.elem(), d + 1);
    }
    std::string own_opaque_prefix_;   // `impl#<fn>#` of the fn being lowered; "" when it has none
    bool is_own_opaque_(TypeRef t) const {
        return !own_opaque_prefix_.empty() && is_opaque_(t) &&
               std::string_view(t.struct_name()).starts_with(own_opaque_prefix_);
    }
    std::vector<TypeParam>* rpit_bounds_sink_ = nullptr;   // set while a signature's return type resolves
    // ADR 0058 D1/D2: `type X<P..> = impl B;` is the opaque type keyed `impl#<pkg::X>#i` over P..; an item
    // carrying `#[define_opaque(X)]` infers its hidden type against the written `impl`.
    struct TaitDef { std::string alias; TypeRef written; std::string file; uint32_t line = 0; bool user = false; };
    logos::compiler::StrMap<TaitDef> tait_defs_;                       // opaque key -> its alias
    logos::compiler::StrMap<std::vector<std::string>> define_opaque_;  // defining fn key -> the keys it defines
    std::vector<std::string> pending_define_opaque_;                   // the item's `#[define_opaque(..)]` names
    std::vector<std::string> tait_active_;                             // the keys the fn being lowered defines
    logos::compiler::StrMap<TypeRef> tait_rec_;                        // its hidden types, over its own parameters
    logos::compiler::StrMap<std::string> tait_definer_;                // key -> the fn opaque_hidden took it from
    const SemaFuncInfo* tait_fn_ = nullptr;
    bool tait_defining_(TypeRef t) const {
        return is_opaque_(t) && std::find(tait_active_.begin(), tait_active_.end(),
                                          std::string(t.struct_name())) != tait_active_.end();
    }
    void tait_record_(TypeRef use, TypeRef hidden);
    // ADR 0058 D3: inside an item that defines X, X stands for its hidden type in every position (a field, a
    // `let`, an argument, nested in another type). Each such X in `want` that `got` meets is a defining use;
    // the result is `want` with them revealed.
    TypeRef tait_define_(TypeRef want, TypeRef got, int d = 0) {
        if (tait_active_.empty() || !want || !got || d > 24 || !mentions_opaque_(want)) return want;
        if (tait_defining_(want)) {
            if (is_opaque_(got) && got.struct_name() == want.struct_name()) return want;
            tait_record_(want, got);
            return tait_reveal_(want);
        }
        if (want.kind() == LogosType::Kind::TypeVar || got.kind() != want.kind() ||
            got.struct_name() != want.struct_name() || got.type_args().size() != want.type_args().size() ||
            got.tuple_elems().size() != want.tuple_elems().size()) return tait_reveal_(want);
        auto b = want.to_builder();
        for (size_t i = 0; i < b.type_args.size(); ++i) b.type_args[i] = tait_define_(b.type_args[i], got.type_args()[i], d + 1);
        for (size_t i = 0; i < b.tuple_elems.size(); ++i) b.tuple_elems[i] = tait_define_(b.tuple_elems[i], got.tuple_elems()[i], d + 1);
        if (b.pointee) b.pointee = tait_define_(b.pointee, got.pointee(), d + 1);
        if (b.elem) b.elem = tait_define_(b.elem, got.elem(), d + 1);
        return pool_->alloc(std::move(b));
    }
    // `t` with each opaque type the current item defines replaced by its hidden type so far.
    TypeRef tait_reveal_(TypeRef t, int d = 0) {
        if (tait_active_.empty() || !t || d > 24 || !mentions_opaque_(t)) return t;
        if (tait_defining_(t)) {
            // KEY-IDENTITY: the opaque type's key `impl#<package-qualified alias>#i` (make_opaque_), not a name.
            auto it = tait_rec_.find(std::string(t.struct_name()));
            return it == tait_rec_.end() ? t : it->second;
        }
        if (t.kind() == LogosType::Kind::TypeVar) return t;
        auto b = t.to_builder();
        for (auto& a : b.type_args) a = tait_reveal_(a, d + 1);
        for (auto& e : b.tuple_elems) e = tait_reveal_(e, d + 1);
        if (b.pointee) b.pointee = tait_reveal_(b.pointee, d + 1);
        if (b.elem) b.elem = tait_reveal_(b.elem, d + 1);
        return pool_->alloc(std::move(b));
    }
    // E0720: a hidden type that contains its own opaque type, directly or through another one's hidden type.
    bool opaque_cycle_(TypeRef t, std::string_view key, int d = 0) {
        if (!t || d > 24 || !cur_prog_) return false;
        if (is_opaque_(t)) {
            if (std::string_view(t.struct_name()) == key) return true;
            auto hit = cur_prog_->opaque_hidden.find(std::string(t.struct_name()));
            if (hit != cur_prog_->opaque_hidden.end() && opaque_cycle_(hit->second.second, key, d + 1)) return true;
        }
        for (auto a : t.type_args()) if (opaque_cycle_(a, key, d + 1)) return true;
        for (auto e : t.tuple_elems()) if (opaque_cycle_(e, key, d + 1)) return true;
        return opaque_cycle_(t.pointee(), key, d + 1) || opaque_cycle_(t.elem(), key, d + 1);
    }
    void read_define_opaque_(writ::TinyMapView ann);
    // `ret` with each opaque type of `keys` replaced by its written `impl` (pre-order, as the holes number).
    TypeRef tait_written_ret_(TypeRef ret, const std::vector<std::string>& keys, std::vector<TypeRef>& uses, int d = 0) {
        if (!ret || d > 24 || !mentions_opaque_(ret)) return ret;
        if (is_opaque_(ret) && std::find(keys.begin(), keys.end(), std::string(ret.struct_name())) != keys.end()) {
            uses.push_back(ret);
            // KEY-IDENTITY: the opaque type's key `impl#<package-qualified alias>#i` (make_opaque_), not a name.
            const auto& td = tait_defs_[std::string(ret.struct_name())];
            SemaSubst s;
            const auto& ps = opaque_defs_[std::string(ret.struct_name())].params;
            for (size_t i = 0; i < ps.size() && i < ret.type_args().size(); ++i) s[ps[i]] = ret.type_args()[i];
            return subst_type_sema(td.written, s);
        }
        if (ret.kind() == LogosType::Kind::TypeVar) return ret;
        auto b = ret.to_builder();
        for (auto& a : b.type_args) a = tait_written_ret_(a, keys, uses, d + 1);
        for (auto& e : b.tuple_elems) e = tait_written_ret_(e, keys, uses, d + 1);
        if (b.pointee) b.pointee = tait_written_ret_(b.pointee, keys, uses, d + 1);
        if (b.elem) b.elem = tait_written_ret_(b.elem, keys, uses, d + 1);
        return pool_->alloc(std::move(b));
    }
    TraitBound subst_bound_(const TraitBound& b, const SemaSubst& s) {
        TraitBound r = b;
        for (auto& a : r.type_args) a = subst_type_sema(a, s);
        for (auto& e : r.assoc_eqs) e.second = subst_type_sema(e.second, s);
        for (auto& p : r.fn_params) p = subst_type_sema(p, s);
        if (r.fn_ret) r.fn_ret = subst_type_sema(r.fn_ret, s);
        for (auto& ab : r.assoc_bounds) for (auto& x : ab.second) x = subst_bound_(x, s);
        return r;
    }
    TypeRef make_opaque_(const std::string& key, std::vector<TypeRef> args) {
        auto dit = opaque_defs_.find(key);
        if (dit == opaque_defs_.end()) return nullptr;
        // Shown as written plus its defining fn: `impl Display@pkg::mk__i64` (a name must be one type).
        std::string name = "impl " + dit->second.shown + "@" + key.substr(5);
        if (name.ends_with("#0")) name.resize(name.size() - 2);
        if (!args.empty()) {
            name += "<";
            for (size_t i = 0; i < args.size(); ++i) name += (i ? ", " : "") + type_str(args[i]);
            name += ">";
        }
        LogosTypeBuilder t; t.kind = LogosType::Kind::TypeVar;
        t.type_var_name = name;
        t.struct_name = key;
        t.trait_name = dit->second.shown;
        t.type_args = std::move(args);
        // A `+ Copy` bound, for the borrow checker, which sees no bounds: the TypeVar's mut_ptr slot.
        for (auto& b : dit->second.bounds)
            if (bound_is_copy_lang_item(b.trait_name, b.canonical_trait)) t.mut_ptr = true;
        TypeRef r = pool_->alloc(std::move(t));
        if (!current_type_bounds_.count(name)) {
            SemaSubst s;
            auto ta = r.type_args();
            for (size_t i = 0; i < dit->second.params.size() && i < ta.size(); ++i) s[dit->second.params[i]] = ta[i];
            std::vector<TraitBound> bs;
            for (auto& b : dit->second.bounds) bs.push_back(subst_bound_(b, s));
            current_type_bounds_[name] = std::move(bs);
        }
        return r;
    }
    // The written return type with its i-th `impl` position replaced by the
    // function's i-th opaque type (pre-order, the order resolve_type met them).
    TypeRef opaque_positions_(TypeRef t, const std::vector<TypeRef>& ops, size_t& i, int d = 0) {
        if (!t || d > 24 || !contains_impl_trait_(t)) return t;
        if (t.kind() == LogosType::Kind::ImplTrait) return i < ops.size() ? ops[i++] : t;
        auto b = t.to_builder();
        for (auto& a : b.type_args) a = opaque_positions_(a, ops, i, d + 1);
        for (auto& e : b.tuple_elems) e = opaque_positions_(e, ops, i, d + 1);
        if (b.pointee) b.pointee = opaque_positions_(b.pointee, ops, i, d + 1);
        if (b.elem) b.elem = opaque_positions_(b.elem, ops, i, d + 1);
        return pool_->alloc(std::move(b));
    }
    static size_t count_impl_positions_(TypeRef t, int d = 0) {
        if (!t || d > 24) return 0;
        if (t.kind() == LogosType::Kind::ImplTrait) return 1;
        size_t n = 0;
        for (auto a : t.type_args()) n += count_impl_positions_(a, d + 1);
        for (auto e : t.tuple_elems()) n += count_impl_positions_(e, d + 1);
        return n + count_impl_positions_(t.pointee(), d + 1) + count_impl_positions_(t.elem(), d + 1);
    }
    static void collect_impl_positions_(TypeRef t, std::vector<TypeRef>& out, int d = 0) {
        if (!t || d > 24) return;
        if (t.kind() == LogosType::Kind::ImplTrait) { out.push_back(t); return; }
        for (auto a : t.type_args()) collect_impl_positions_(a, out, d + 1);
        for (auto e : t.tuple_elems()) collect_impl_positions_(e, out, d + 1);
        collect_impl_positions_(t.pointee(), out, d + 1);
        collect_impl_positions_(t.elem(), out, d + 1);
    }
    // CP-cm-14: when lowering a closure-arg whose params lack type
    // annotations (`|x| body` rather than `|x: T| body`), check this
    // hint. Set by the call-site path (lower_call / lower_method_call)
    // when the corresponding formal is a `fn(T,...)->R` / `Closure`.
    // An `impl Trait` fn whose body ENDS in `if … else …`: that if is the
    // returned VALUE (an if-expression, one hidden type after the branches'
    // LUB), not two returns. Set by lower_fn for the body's last statement.
    const void* impl_tail_if_node_ = nullptr;
    writ::AnyVal impl_tail_if_av_{};

    // ── LOCAL TYPE INFERENCE ────────────────────────────────────────────
    // A generic call that leaves a type argument unbound outside a generic
    // context (`Vec::new()` with no hint) takes a fresh INFERENCE VARIABLE
    // `?iN` (a TypeVar by that name) instead of leaking the callee's own
    // parameter. A later use that fixes it — an argument, an annotated `let`,
    // any expect_type — solves it (infer_unify_); the variables in scope are
    // refreshed (so later expressions see the concrete type); at the end of
    // the function an unsolved one is E0282 and the solutions go to mono
    // (LProgram::infer_substs), which substitutes them in every node.
    std::unordered_map<std::string, TypeRef> infer_solved_;   // ?iN -> solution (null: open)
    std::unordered_map<std::string, std::string> infer_origin_;  // ?iN -> what minted it
    std::unordered_map<std::string, std::string> infer_trait_self_;  // ?iN -> `Tr::m` whose Self it is (E0790 open)
    uint32_t infer_counter_ = 0;
    static bool is_infer_var_name_(std::string_view n) { return n.starts_with("?i"); }
    bool has_infer_var_(TypeRef t, int d = 0) const {
        if (!t || d > 24) return false;
        TypeRef tr(t);
        if (tr.kind() == LogosType::Kind::TypeVar) return is_infer_var_name_(tr.type_var_name());
        if (tr.pointee() && has_infer_var_(tr.pointee(), d + 1)) return true;
        if (tr.elem() && has_infer_var_(tr.elem(), d + 1)) return true;
        for (auto a : tr.type_args()) if (has_infer_var_(a, d + 1)) return true;
        for (auto e : tr.tuple_elems()) if (has_infer_var_(e, d + 1)) return true;
        for (auto p : tr.closure_params()) if (has_infer_var_(p, d + 1)) return true;
        if (tr.closure_ret() && has_infer_var_(tr.closure_ret(), d + 1)) return true;
        return false;
    }
    // `t` names the type variable `name` anywhere (an assoc projection's base included).
    static bool type_mentions_var_(TypeRef t, std::string_view name, int d = 0) {
        if (!t || d > 24) return false;
        TypeRef tr(t);
        if (tr.kind() == LogosType::Kind::TypeVar) return tr.type_var_name() == name;
        if (tr.kind() == LogosType::Kind::AssocType && type_mentions_var_(tr.assoc_base(), name, d + 1)) return true;
        if (tr.pointee() && type_mentions_var_(tr.pointee(), name, d + 1)) return true;
        if (tr.elem() && type_mentions_var_(tr.elem(), name, d + 1)) return true;
        for (auto a : tr.type_args()) if (type_mentions_var_(a, name, d + 1)) return true;
        for (auto e : tr.tuple_elems()) if (type_mentions_var_(e, name, d + 1)) return true;
        return false;
    }
    TypeRef mint_infer_var_(std::string origin) {
        std::string n = "?i" + std::to_string(infer_counter_++);
        infer_solved_[n] = nullptr;
        infer_origin_[n] = std::move(origin);
        // The same AST node lowered AGAIN (a nullary ctor re-lowered under an
        // array element's hint, a call argument lowered twice) mints its k-th
        // variable again: the earlier one, if still open, is an alias of this
        // one — whichever lowering is kept, the solution is shared, and a
        // discarded lowering leaves no orphan to report as E0282.
        if (infer_mint_node_) {
            auto key = std::make_pair(infer_mint_node_, infer_mint_k_++);
            auto [it, fresh] = infer_node_vars_.emplace(key, n);
            if (!fresh) {
                auto os = infer_solved_.find(it->second);
                if (os != infer_solved_.end() && !os->second) os->second = make_typevar(n);
                it->second = n;
            }
        }
        return make_typevar(n);
    }
    const void* infer_mint_node_ = nullptr;
    int infer_mint_k_ = 0;
    std::map<std::pair<const void*, int>, std::string> infer_node_vars_;
    // The solutions applied (to a fixed point: a solution may name another var).
    TypeRef zonk_(TypeRef t) {
        if (!t || infer_solved_.empty() || !has_infer_var_(t)) return t;
        SemaSubst sub;
        for (auto& [n, v] : infer_solved_) if (v) sub[n] = v;
        if (sub.empty()) return t;
        for (int i = 0; i < 8 && has_infer_var_(t); ++i) {
            TypeRef nt = subst_type_sema(t, sub);
            if (nt == t) break;
            t = nt;
        }
        return t;
    }
    // Solve the open variables `a` and `b` disagree on (either side may carry
    // them). Returns true when something new was solved.
    bool infer_unify_(TypeRef a, TypeRef b);
    bool infer_unify_rec_(TypeRef a, TypeRef b, int d);
    // Concrete but for open inference variables: a later use may still solve them.
    bool concrete_but_infer_(TypeRef t, int d = 0) const {
        if (!t || d > 12) return true;
        TypeRef tr(t);
        if (tr.kind() == LogosType::Kind::TypeVar) return is_infer_var_name_(tr.type_var_name());
        if (tr.kind() == LogosType::Kind::AssocType || tr.kind() == LogosType::Kind::Error ||
            tr.kind() == LogosType::Kind::InferredType) return false;
        if (tr.pointee() && !concrete_but_infer_(tr.pointee(), d + 1)) return false;
        if (tr.elem() && !concrete_but_infer_(tr.elem(), d + 1)) return false;
        for (auto a : tr.type_args()) if (!concrete_but_infer_(a, d + 1)) return false;
        for (auto e : tr.tuple_elems()) if (!concrete_but_infer_(e, d + 1)) return false;
        return true;
    }
    // Solve `want`'s open variables only where `have` is concrete at the same
    // position: an impl's own (rigid) parameter in `have` solves nothing
    // (`Result<i32, ?E>` against `Result<A, String>` gives ?E = String).
    bool infer_solve_from_concrete_(TypeRef want, TypeRef have, int d = 0) {
        want = zonk_(want);
        if (!want || !have || d > 24 || !has_infer_var_(want)) return false;
        TypeRef w(want), h(have);
        // A borrowed object or slice is its own kind (`&dyn Tr`, `&[T]`): `&?S` at it is `?S` at its pointee.
        if (w.kind() == LogosType::Kind::Ref || w.kind() == LogosType::Kind::MutRef)
            if (TypeRef up = fat_ref_pointee_(have);
                up && (w.kind() == LogosType::Kind::Ref || h.exclusive_borrow()))
                return infer_solve_from_concrete_(w.pointee(), up, d + 1);
        if (type_is_concrete(have)) return infer_unify_(want, have);
        if (w.kind() != h.kind()) return false;
        bool solved = false;
        if (w.pointee() && h.pointee()) solved |= infer_solve_from_concrete_(w.pointee(), h.pointee(), d + 1);
        if (w.elem() && h.elem()) solved |= infer_solve_from_concrete_(w.elem(), h.elem(), d + 1);
        auto xa = w.type_args(), xb = h.type_args();
        if (xa.size() == xb.size())
            for (size_t i = 0; i < xa.size(); ++i) solved |= infer_solve_from_concrete_(xa[i], xb[i], d + 1);
        auto ea = w.tuple_elems(), eb = h.tuple_elems();
        if (ea.size() == eb.size())
            for (size_t i = 0; i < ea.size(); ++i) solved |= infer_solve_from_concrete_(ea[i], eb[i], d + 1);
        return solved;
    }
    lir::LExprPtr lower_typed_const_(sema_detail::TinyMapView ast, TypeRef declared);
    // `e` names a module const whose value is a promotable constant
    // (const_promote::is_const_value): that value, lowered under the declared type.
    lir::LExprPtr promotable_const_of_(lir::LExprPtr e);
    // `&[E; N]` payload under a hint that pins the parameter to `&[E]`: the
    // payload is coerced (unsized) to the hint; true when it was.
    // `&S<A>` / `Box<S<A>>` under a hint `&S<dyn Tr>` / `Box<S<dyn Tr>>`: the
    // custom-DST unsize, as at any coercion site (ADR 0052 D4).
    bool unsize_payload_to_hint_(lir::LExprPtr& e, TypeRef inferred, TypeRef hint) {
        if (!e || !inferred || !hint || types_equal(inferred, hint)) return false;
        if (unsize_coerce_(e, hint)) return true;
        // An object hint the payload does not unsize to because its obligation fails (`Some(&a)` at
        // `Option<&dyn Other>`, `Sq: !Other`): the variant takes the hint, the payload's check reports E0277.
        if (payload_wraps_dyn_(hint) && !payload_wraps_dyn_(inferred) && types_compatible(inferred, hint)) return true;
        if (TypeRef(hint).kind() == LogosType::Kind::Ptr || !slice_pointee_of(hint)) return false;
        TypeRef it(inferred);
        if ((it.kind() != LogosType::Kind::Ref && it.kind() != LogosType::Kind::MutRef) || !it.pointee() ||
            TypeRef(it.pointee()).kind() != LogosType::Kind::Array) return false;
        coerce_arg_to_param(e, hint, mask_for(CoercePos::LetInit));
        return bool(slice_pointee_of(expr_type(e)));
    }
    // Close the function: E0282 for an open variable, the solutions to mono.
    void infer_close_fn_(const std::string& fn_name);

    // ── C-LIT: INTEGER INFERENCE VARIABLES (ADR 0030 S7.1) ──────────────
    // An unsuffixed integer literal an unannotated `let` binds, or a generic
    // argument an integer literal fixes (`Some(7)`, `v.push(1)`), is an
    // `{integer}` NAMED `?lK`: every IntLit rule still applies to it, and the
    // first use that fixes an integer type solves it — an expectation (an
    // argument, an annotated `let`, a return), an arithmetic operand, another
    // such variable. At the end of the function an unsolved one defaults to
    // i32 (i64 when its literal does not fit), a solved one's literal must fit
    // its type, and the solutions ride infer_substs to mono, which substitutes
    // every node. Rust: `let mut t = 0; t += f_i64();` makes t an i64.
    uint64_t lit_var_counter_ = 0;                          // program-wide
    std::unordered_map<std::string, TypeRef> lit_solved_;   // ?lK -> an integer type or another ?lJ (null: open)
    std::unordered_map<std::string, int64_t> lit_value_;    // ?lK -> the literal its let bound
    std::unordered_map<std::string, std::vector<int64_t>> lit_more_values_;   // literals later written into it
    std::vector<std::string> lit_fn_vars_;                  // this function's
    // A variable a unary `-` was applied to (a folded `-1` or `-a`), with the
    // line: solved to an unsigned type it is E0600, as rustc judges `-` on u64.
    std::unordered_map<std::string, uint32_t> lit_negated_;
    void lit_note_negated_(TypeRef var) {
        TypeRef r = lit_resolve_(var);
        // KEY-IDENTITY: an integer inference variable's name `?lK` (mint_lit_var_), unique per program
        if (is_lit_var_(r)) lit_negated_.emplace(std::string(TypeRef(r).type_var_name()), node_line_);
    }
    // C-INF: a trait bound on a type argument that is still an open integer
    // variable waits for the variable's solution or default (rustc defers
    // obligations on `{integer}` past the fallback); lit_close_fn_ re-checks.
    struct LitDeferredBound {
        std::string target; std::vector<TypeParam> tps; std::vector<TypeRef> args;
        std::string ctx, file; decltype(node_line_) line; int64_t span;
    };
    std::vector<LitDeferredBound> lit_deferred_bounds_;
    // The same, for bounds whose argument holds an open inference variable.
    std::vector<LitDeferredBound> infer_deferred_bounds_;
    // Phase 1 of collect meets a bound before the impl that meets it may be collected:
    // it is checked when phase 1 ends.
    bool type_sweep_defers_bounds_ = false;
    std::vector<LitDeferredBound> type_sweep_bounds_;
    struct ImplBeforeTrait {
        sema_detail::TinyMapView node; size_t ast; std::string file, unit_key; bool from_binary, from_lazy;
        std::string module_id, package; decltype(cur_imports_) imports; std::string doc;
    };
    std::vector<ImplBeforeTrait> impls_before_trait_;
    bool impl_precedes_its_trait_(sema_detail::TinyMapView node);
    // C-INF: inside generic-argument inference an unsuffixed literal fixes a
    // type parameter to a fresh integer variable instead of i32.
    bool unify_mint_lit_ = false;
    int fn_body_depth_ = 0;   // lower_fn nesting: a literal is a variable only inside one
    // An `{integer}` (IntLit) or a `{float}` (FloatLit) variable, both `?lK`.
    static bool is_lit_var_(TypeRef t) {
        return t && (TypeRef(t).kind() == LogosType::Kind::IntLit || TypeRef(t).kind() == LogosType::Kind::FloatLit) &&
               std::string_view(TypeRef(t).type_var_name()).starts_with("?l");
    }
    TypeRef mint_lit_var_(std::optional<int64_t> value, bool is_float = false);
    std::unordered_set<std::string> lit_float_vars_;   // the `{float}` ones (solved to f32 / f64, default f64)
    void lit_note_value_(TypeRef var, int64_t v);   // a literal written into variable `var` (must fit its solution)
    TypeRef lit_resolve_(TypeRef t);       // a solved variable's integer type, else its root variable
    TypeRef lit_zonk_(TypeRef t, int d = 0);  // every variable inside t resolved
    bool lit_solve_(TypeRef a, TypeRef b); // a variable on either side takes the other's integer type
    TypeRef lit_freshen_(TypeRef t, int d = 0);  // every `{integer}` inside t a fresh variable (C-INF)
    TypeRef lit_peek_default_(TypeRef t, int d = 0);  // t with every open variable read as i32, nothing solved
    TypeRef lit_default_(TypeRef t);       // `{integer}` that must be concrete NOW: i32 (a variable is solved so)
    bool has_float_lit_(TypeRef t, int d = 0) const {
        if (!t || d > 24) return false;
        TypeRef tr(t);
        if (tr.kind() == LogosType::Kind::FloatLit) return true;
        if (tr.pointee() && has_float_lit_(tr.pointee(), d + 1)) return true;
        if (tr.elem() && has_float_lit_(tr.elem(), d + 1)) return true;
        for (auto a : tr.type_args()) if (has_float_lit_(a, d + 1)) return true;
        for (auto e : tr.tuple_elems()) if (has_float_lit_(e, d + 1)) return true;
        return false;
    }
    bool has_lit_var_(TypeRef t, int d = 0) const {
        if (!t || d > 24) return false;
        if (is_lit_var_(t)) return true;
        TypeRef tr(t);
        if (tr.pointee() && has_lit_var_(tr.pointee(), d + 1)) return true;
        if (tr.elem() && has_lit_var_(tr.elem(), d + 1)) return true;
        for (auto a : tr.type_args()) if (has_lit_var_(a, d + 1)) return true;
        for (auto e : tr.tuple_elems()) if (has_lit_var_(e, d + 1)) return true;
        for (auto p : tr.closure_params()) if (has_lit_var_(p, d + 1)) return true;
        if (tr.closure_ret() && has_lit_var_(tr.closure_ret(), d + 1)) return true;
        return false;
    }
    bool lit_solve_struct_(TypeRef a, TypeRef b, int d = 0);   // lit_solve_ at every matching position
    void lit_refresh_scope_();
    void lit_close_fn_(const std::string& fn_name);
    // The EXPECTED type of the expression currently being lowered, when the
    // surrounding position knows it (an annotated `let`, a `return`). Branch
    // merges need it: `if`/`match` arms are unified against EACH OTHER, so
    // arms that are mutually incompatible but both coercible to the expected
    // type — `let x: &[T] = if c { &a3 } else { &a5 }` — had nothing to be
    // coerced TO and simply errored.
    // ADR 0030 C-EXP: `expected_` is the expectation of the expression being
    // lowered — set only for the node it was given to (lower_expr takes
    // `expect_next_` as its own and hands nothing on), forwarded explicitly by
    // the positions that pass a value through (a block's tail, an `if` branch,
    // a `match` arm), and absent in a statement.
    TypeRef expected_ = nullptr;
    TypeRef expect_next_ = nullptr;
    // The SHAPE of the expectation: the type the literal-shaped projections
    // read (a tuple literal's element types, an array literal's element, an
    // enum / struct literal's arguments, a closure literal's signature). It
    // may be what `expected_` may not — a formal still naming the callee's
    // type parameters (`(T, i64)`, `F: Fn(i64)`). Taken and handed on with
    // `expected_`.
    TypeRef shape_ = nullptr;
    TypeRef shape_next_ = nullptr;
    // The element type a `lo..hi` of unsuffixed literals takes when it is the
    // argument for a formal bounded `T: Iterator<Item = X>` (rustc infers the
    // `{integer}` from the obligation); consumed by the range lowering.
    TypeRef range_item_hint_ = nullptr;
    // >0 while the arguments of a generic type / turbofish resolve: a bare
    // const item there is a const-generic argument (`B<SIZE>`).
    int generic_arg_depth_ = 0;
    // A generic ARGUMENT slot's type (a turbofish item, `S::<..>`'s item):
    // resolve_type under generic_arg_depth_.
    TypeRef resolve_type_arg_(writ::TinyMapView n) {
        ++generic_arg_depth_;
        TypeRef t = resolve_type(n);
        --generic_arg_depth_;
        return t;
    }
    // The type a call's return is inferred against: the expectation, else its
    // shape (holes bind nothing: `let r: Result<i64, _> = s.parse()`).
    TypeRef ret_hint_() const { return expected_ ? expected_ : shape_; }
    // An expectation is a coercion target: an implicitly `Sized` parameter takes no unsized
    // type from it (`Box::new(30)` at `Box<dyn TD>` is `Box<{integer}>`, unsized after).
    // `keep_dyn`: an argument's EXPECTATION keeps a `dyn Fn(..)` (rustc's rvalue-like-unsized expectation, a
    // closure's signature: `Box::new(|x| x - 1)` at `Box<dyn Fn(i64) -> i64>`); a `[T]` one would retype an
    // array literal's written elements.
    template <class Map>
    static void drop_unsized_sized_binds_(const std::vector<TypeParam>& tps, Map& binds, bool keep_dyn = false) {
        for (auto& tp : tps)
            if (auto r = binds.find(tp.name); r != binds.end() && r->second && tp.implicit_sized &&
                ((!keep_dyn && TypeRef(r->second).kind() == LogosType::Kind::UnsizedDyn) ||
                 is_len_pointee(r->second)))
                binds.erase(r);
    }
    lir::LExprPtr lower_expr_expecting(writ::TinyMapView n, TypeRef t, TypeRef shape = nullptr) {
        expect_next_ = t;
        shape_next_ = shape ? shape : t;
        return lower_expr(n);
    }
    // `&e` / `&mut e`: the operand expects the pointee (a slice shape stays
    // the shape: its element is what an array literal operand reads).
    void expect_pointee_next_() {
        using K = LogosType::Kind;
        auto ref_like = [](TypeRef t) { return t && (t.kind() == K::Ref || t.kind() == K::MutRef || t.kind() == K::Ptr); };
        // `&dyn Tr`'s object is no operand's type: `&5` there is an unsizing, its literal selected by the impl.
        expect_next_ = ref_like(expected_) && !dyn_pointee_of(expected_) ? TypeRef(TypeRef(expected_).pointee())
                                                                         : TypeRef(nullptr);
        // `&dyn Fn(..)`: the operand of `&|a, x| ..` takes its signature from the object.
        shape_next_ = ref_like(shape_) ? TypeRef(TypeRef(shape_).pointee())
                    : (shape_ && TypeRef(shape_).handle_kind().borrowed() &&
                       TypeRef(shape_).handle_kind().fn != TypeRef::FnFamily::Unstated) ? shape_ : TypeRef(nullptr);
    }
    TypeRef struct_shape_() const {
        if (!shape_ || (TypeRef(shape_).kind() != LogosType::Kind::Struct &&
                        TypeRef(shape_).kind() != LogosType::Kind::ZonedStruct)) return nullptr;
        // A `_` argument fixes only itself (`F<_, Option<i32>>` still names X);
        // each reader skips the holes it meets.
        for (auto a : TypeRef(shape_).type_args())
            if (!a) return nullptr;
        return shape_;
    }
    bool struct_shape_has_hole_() const {
        TypeRef t = struct_shape_();
        if (!t) return false;
        for (auto a : TypeRef(t).type_args())
            if (TypeRef(a).kind() == LogosType::Kind::InferredType) return true;
        return false;
    }
    // The shape a struct literal takes its REGION arguments from: only one
    // with type arguments (as the struct hint was). A region-only struct's
    // regions stay fresh — taking `Trip<'a, 'b, 'c>` from a return type as
    // written would need the signature's implied bounds, which sema lacks.
    TypeRef struct_region_shape_() const {
        TypeRef t = struct_shape_();
        return t && !TypeRef(t).type_args().empty() ? t : TypeRef(nullptr);
    }
    // An array literal's element expectation: the shape's array / slice element.
    TypeRef arr_elem_shape_() const {
        return shape_ && (TypeRef(shape_).kind() == LogosType::Kind::Array ||
                          TypeRef(shape_).kind() == LogosType::Kind::UnsizedSlice) ? TypeRef(TypeRef(shape_).elem()) : TypeRef(nullptr);
    }
    // An enum literal's expectation: the shape's enum, unless one of its
    // arguments is a `_` hole (a hole fixes nothing; the arguments come from
    // the payload then).
    TypeRef enum_shape_() const {
        if (!shape_ || TypeRef(shape_).kind() != LogosType::Kind::Enum) return nullptr;
        for (auto a : TypeRef(shape_).type_args())
            if (!a || TypeRef(a).kind() == LogosType::Kind::InferredType) return nullptr;
        return shape_;
    }
    // A formal as an argument's SHAPE, in ONE substitution: the callee's
    // parameters `bound` fixes take their types, the rest become `_` holes
    // (the callee's inference variables). Substituting first and holing after
    // would hole a caller's `T` that shares a callee parameter's name.
    // An enum payload is a coercion site (a `&mut` reborrows there, as rustc does)
    // when its type is KNOWN before the payload is checked: declared so, or a
    // parameter the expected enum type pins. One that alone decides its `T`
    // moves: `let o = Some(q);` then `*q` is E0382, `let o: Option<&mut i64> =
    // Some(q);` is not, and inside a closure the reborrow is bounded by the call.
    bool payload_type_known_(TypeRef declared, const std::vector<TypeParam>& tps, std::string_view ename) {
        if (!declared || TypeRef(declared).kind() != LogosType::Kind::TypeVar) return true;
        const TypeRef sh = enum_shape_();
        if (!sh || TypeRef(sh).enum_name() != ename) return false;
        const auto ta = TypeRef(sh).type_args();
        for (size_t k = 0; k < tps.size() && k < ta.size(); ++k)
            if (tps[k].name == TypeRef(declared).type_var_name())
                return ta[k] && TypeRef(ta[k]).kind() != LogosType::Kind::Error;
        return false;
    }
    // A call argument is checked against its formal with the parameters fixed BEFORE
    // it (rustc check_argument_types): the written and the receiver's (`known`), the
    // expectation unified with the return type (expected_inputs_for_expected_output),
    // the earlier arguments'. A `&mut` place reborrows (or, under `&T`, is reborrowed
    // shared) where that formal is then a reference; at a bare parameter the argument
    // alone decides, it moves: `let r = id(q);` moves `q`, `let r: &mut i64 = id(q);`
    // and `same(p, q)` do not. Reborrows those arguments and returns the formals as
    // known, one per argument (`formal_off`: the receiver's slot) — a bare parameter
    // stays bare unless its argument was reborrowed; empty when no exclusive borrow
    // meets a bare parameter.
    std::vector<TypeRef> reborrow_at_known_formals_(const SemaFuncInfo& fi, SemaSubst known,
                                                    std::vector<lir::LExprPtr>& args, size_t formal_off) {
        auto bare = [&](size_t i) {
            const size_t f = i + formal_off;
            return f < fi.param_types.size() && fi.param_types[f] &&
                   TypeRef(fi.param_types[f]).kind() == LogosType::Kind::TypeVar;
        };
        bool any = false;
        for (size_t i = 0; i < args.size() && !any; ++i)
            any = bare(i) && args[i] && TypeRef(expr_type(args[i])).exclusive_borrow();
        if (!any) return {};
        if (ret_hint_() && fi.ret_type) unify_types(fi.ret_type, ret_hint_(), known);
        std::vector<TypeRef> out(args.size());
        for (size_t i = 0; i < args.size() && i + formal_off < fi.param_types.size(); ++i) {
            const TypeRef decl = fi.param_types[i + formal_off];
            out[i] = subst_type_sema(decl, known);
            // Reborrowed at its own type (a `&mut dyn Tr` formal unsizes it after), or
            // shared under a shared formal (`let r: &i64 = id(q)`); one already
            // borrowed — a method's, reborrowed before its finish_generic_call —
            // keeps the known formal: it is not moved either.
            const TypeRef at = args[i] ? TypeRef(expr_type(args[i])) : TypeRef{};
            const TypeRef k = out[i];
            const bool shared = k && !k.exclusive_borrow() &&
                                (k.kind() == LogosType::Kind::Ref || k.trait_object_copy() || k.fat_borrow());
            if (bare(i) && !(k != decl && at && at.exclusive_borrow() && (k.exclusive_borrow() || shared) &&
                             (try_implicit_reborrow_mut(args[i], shared ? k : at) ||
                              expr_ref_of(args[i]).kind() == lir_schema::expr::Code::AddrOfTemp)))
                out[i] = decl;
            if (args[i]) unify_types(decl, expr_type(args[i]), known);
        }
        return out;
    }
    TypeRef formal_shape_(TypeRef formal, const std::vector<TypeParam>& tps, const SemaSubst& bound) {
        if (!formal) return formal;
        SemaSubst m = bound;
        for (auto& tp : tps) if (!m.count(tp.name)) m[tp.name] = inferred_t();
        if (!m.count("Self")) m["Self"] = inferred_t();
        return subst_type_sema(formal, m);
    }
    // A const parameter's argument, as rustc types it (E0308): a const item
    // written there has its declared type, a const parameter its own, and must
    // have the parameter's; an untyped literal takes the parameter's type, but
    // one written negative is no unsigned value (E0600). The type is read off
    // `written`, the argument as written: an IntLit is a VALUE (interned by it
    // alone), so `L` and `9` are one TypeRef. Without the node, a ConstVar's
    // own type is all there is to check.
    void check_const_arg_(const TypeParam& tp, TypeRef a, writ::TinyMapView written = {}) {
        namespace la = sema_detail::la;
        using K = LogosType::Kind;
        if (!tp.is_const || !tp.const_type || !a) return;
        const TypeRef want = tp.const_type;
        TypeRef got = nullptr;
        if (TypeRef(a).kind() == K::ConstVar) got = TypeRef(a).pointee();
        else if (TypeRef(a).kind() == K::IntLit && !written.is_null() && code_of(written) == la::TYPE_REF &&
                 !written.has_key(la::TYPE_PARAMS))
            if (auto ck = resolve_const_key(str_of(written.get(la::NAME.code))); !ck.empty())
                if (auto mc = module_consts_.find(ck); mc != module_consts_.end()) got = mc->second;
        if (got) {
            for (TypeRef t : {want, got})
                if (TypeRef(t).kind() == K::Error || TypeRef(t).kind() == K::TypeVar) return;
            if (!types_equal(got, want))
                error(std::format("mismatched types: the const parameter `{}` expects `{}`, found `{}` (E0308)",
                                  tp.name, type_display(want), type_display(got)));
            return;
        }
        if (written.is_null() || code_of(written) != la::LIT_INT || !written.has_key(la::LO_NEG) ||
            !LogosType::is_unsigned_int_kind(TypeRef(want).kind()))
            return;
        if (writ::AnyVal av = written.get(la::LO_NEG.code); av.is_null() || !av.is_value() || av.as_value<uint8_t>() == 0)
            return;
        error(std::format("cannot apply unary operator `-` to type `{}` (E0600): the const parameter `{}`",
                          type_display(want), tp.name));
    }
    // A turbofish names a method's OWN parameters: those after its impl's, not
    // one the receiver already fixed in `ctx` (a default method cloned for a
    // generic type lists the type's first), and not an `impl Trait` argument's.
    // A `_` is a hole. Binds them into `ctx`; returns their names. Another count
    // than the method's own is E0107, reported for a non-empty `method`.
    std::vector<std::string> bind_method_turbofish_(const std::vector<TypeParam>& tps, size_t impl_count,
                                                    const std::vector<TypeRef>& targs, SemaSubst& ctx,
                                                    std::string_view method = {},
                                                    const std::vector<writ::TinyMapView>* nodes = nullptr) {
        std::vector<std::string> written;
        size_t own = 0, u = 0;
        bool pack = false;
        for (size_t i = impl_count; i < tps.size(); ++i) {
            const std::string& n = tps[i].name;
            if (ctx.count(n) || n.starts_with("__impl_")) continue;
            ++own, pack = pack || tps[i].is_variadic;
            if (u == targs.size()) continue;
            if (TypeRef a = targs[u++]; a && TypeRef(a).kind() != LogosType::Kind::InferredType)
                check_const_arg_(tps[i], a, nodes && u - 1 < nodes->size() ? (*nodes)[u - 1] : writ::TinyMapView{}),
                ctx[n] = a, written.push_back(n);
        }
        if (!method.empty() && !targs.empty() && !pack && targs.size() != own)
            error(std::format("method `{}` takes {} generic argument{} but {} {} supplied (E0107)", method, own,
                              own == 1 ? "" : "s", targs.size(), targs.size() == 1 ? "was" : "were"));
        return written;
    }
    // A closure literal's expectation: the shape when a callable peels out of
    // it (`fn(..)`, a closure type, `Box<dyn Fn>`, `&dyn Fn`, `impl Fn`).
    TypeRef closure_shape_() { return shape_ && peel_to_callable(shape_) ? shape_ : TypeRef(nullptr); }
    TypeRef shape_of_kind_(LogosType::Kind k) const {
        return shape_ && TypeRef(shape_).kind() == k ? shape_ : TypeRef(nullptr);
    }

    // T2-28: when a call is written with an explicit package qualifier
    // (`logos.lang.mem::replace(...)`), this holds the dotted package
    // ("logos.lang.mem") for the duration of that call's resolution. The
    // free-fn candidate lookups (find_func_candidates / find_generic_func*)
    // then accept ONLY functions whose `.package` matches exactly — this is
    // what disambiguates same-named free fns across packages (mem::replace
    // vs ptr::replace). Empty = unqualified call (normal import-based scope).
    std::string call_pkg_qualifier_;
    // When set, the qualifier constrains THIS name only (a macro expansion's
    // callee): the call's arguments are lowered while the qualifier stands, and
    // `buf.as_str()` inside `__fmt_println(…)` is not the callee's package's.
    std::string call_pkg_qualifier_name_;
    // Q1 row 4e: the package of the free function the HIR resolved a bare
    // value name to (RES `fn:pkg::name`), "" when it resolved to none or to
    // the root package.
    std::string res_fn_package_(writ::TinyMapView node) {
        if (!node.has_key(logos::compiler::ast::RES)) return {};
        std::string_view r = str_of(node.get(logos::compiler::ast::RES.code));
        if (r.starts_with("fns:")) r.remove_prefix(4);        // a set of packages, comma-separated
        else if (r.starts_with("fn:")) r.remove_prefix(3);
        else return {};
        const auto sep = r.rfind("::");
        return sep == std::string_view::npos ? std::string() : std::string(r.substr(0, sep));
    }
    // The function name of RES `fn:pkg::name` — not the spelling when a
    // `use p.f as g;` renamed it. "" for any other resolution.
    std::string res_fn_name_(writ::TinyMapView node) {
        if (!node.has_key(logos::compiler::ast::RES)) return {};
        std::string_view r = str_of(node.get(logos::compiler::ast::RES.code));
        if (!r.starts_with("fn:") && !r.starts_with("fns:")) return {};
        const auto sep = r.rfind("::");
        return sep == std::string_view::npos ? std::string() : std::string(r.substr(sep + 2));
    }
    // Q1 row 4: a static call `Type::m(..)` names the methods of the TYPE its
    // path resolves to — not of every homonym type whose methods share the
    // spelled key `Type__m` (two `Buffer`s in the stdlib).
    DefId       call_owner_def_;
    std::string call_owner_key_;
    bool call_owner_ok_(const SemaFuncInfo& fi, std::string_view name) const {
        return !call_owner_def_ || name != call_owner_key_ || !fi.is_method || !fi.owner_id.nominal ||
               fi.owner_id.nominal == call_owner_def_;
    }
    // The qualifier names one package, or (a name several imports supply
    // overloads of: RES `fns:a,b::name`) a comma-separated set of them.
    bool qualifier_admits_(std::string_view pkg) const {
        std::string_view q = call_pkg_qualifier_;
        if (q.find(',') == std::string_view::npos) return pkg == q;
        while (!q.empty()) {
            const auto c = q.find(',');
            if (q.substr(0, c) == pkg) return true;
            if (c == std::string_view::npos) break;
            q.remove_prefix(c + 1);
        }
        return false;
    }
    bool pkg_qualifier_ok(const SemaFuncInfo& fi, std::string_view name) const {
        if (!call_owner_ok_(fi, name)) return false;
        if (call_pkg_qualifier_.empty()) return true;
        if (!call_pkg_qualifier_name_.empty() && name != call_pkg_qualifier_name_) return true;
        return qualifier_admits_(fi.package);
    }
    // Reconstruct the dotted package from a qualified-call node's
    // RECEIVER (first segment) + PATH_PARTS (the rest). "" if not qualified.
    std::string extract_pkg_qualifier(writ::TinyMapView node);

    // ── Return reachability ───────────────────────────────────────

    bool stmt_always_returns(writ::TinyMapView stmt);
    bool block_always_returns(writ::TinyMapView block);
    // Like *_always_returns, but also treats `break`/`continue` as diverging.
    // Used where we need to know "does the tail expression run?" — e.g. match
    // arm body: `{ ...; break; }` never reaches a tail expression.
    bool stmt_always_diverts(writ::TinyMapView stmt);
    bool block_always_diverts(writ::TinyMapView block);
    // logos-core 1.1: callee-body always diverges (panic-tail / loop{}-tail).
    // STRICTER than *_returns — RETURN normal-paths return false. Used by
    // `infer_type_args` to fall back unbound type-params to `!`
    // (Rust-2024 `!`-fallback rule, narrowed to: var unbound AND callee
    // body always diverges).
    bool body_always_diverges_simple(writ::TinyMapView body_node);
    // "Does a `break` TARGET this loop?" — the single divergence question for
    // a LOOP / LABELED_LOOP node. Label- and nesting-aware, does not descend
    // into closures or nested fns. Every AST-phase divergence gate delegates
    // here; the lowering-phase answer is last_loop_diverged_ (lower_loop) and
    // the two must agree.
    bool loop_has_targeting_break(writ::TinyMapView loop_node);
    // "Is this node an infinite `loop { ... }`?" — the CODE test the three
    // divergence sites need. LOOP, or a LABELED_LOOP that wraps one. A
    // LABELED_LOOP over a `while`/`for` is NOT one: those exit on their own
    // condition, and loop_has_targeting_break answers targeting for them too
    // (it accepts WHILE/FOR/FOR_EACH as `owner`), so widening a divergence
    // site to the LABELED_LOOP CODE alone would read `'a: while c { }` as
    // diverging. Unknown BODY codes answer FALSE — a divergence gate must
    // default to the refusing side.
    bool is_infinite_loop_node(writ::TinyMapView n);

    // ── Lowering helpers ─────────────────────────────────────────

    static bool is_numeric(TypeRef t) noexcept {
        if (!t) return false;
        auto k = TypeRef(t).kind();
        return k == LogosType::Kind::F64 ||
               k == LogosType::Kind::F32 ||
               k == LogosType::Kind::FloatLit ||
               k == LogosType::Kind::TypeVar ||
               // Cfg-slot types are deferred until mono resolves them
               // through the bound WritStatic. Accept here on the trust
               // that mono will substitute a numeric primitive (or fail
               // there with a precise error). Mirrors TypeVar treatment.
               k == LogosType::Kind::CfgSlotType ||
               is_integer_kind(k);
    }
    static bool is_integer(TypeRef t) noexcept {
        return t && is_integer_kind(TypeRef(t).kind());
    }

    TypeRef field_type_of(std::string_view sname, std::string_view fname,
                                    std::string_view pkg_hint = {});
    TypeRef field_type_of_for_type(TypeRef struct_t, std::string_view fname);
    const SemaStructInfo* find_best_sema_struct_spec(std::string_view base_name,
                                                     const std::vector<TypeRef>& type_args);
    std::string canonical_func_type_name(TypeRef t) const;
    std::string function_signature_key(std::string_view base_name,
                                       const std::vector<TypeRef>& param_types,
                                       bool is_vararg) const;
    std::string function_symbol_name(std::string_view base_name,
                                     const SemaFuncInfo& info) const;
    const SemaFuncInfo* find_func_by_symbol(std::string_view symbol) const;
    const SemaFuncInfo* find_generic_func(std::string_view base_name) const;
    const SemaFuncInfo* find_generic_func(std::string_view base_name,
                                          size_t n_args) const;
    // Generic-overload selection by ARGUMENT SHAPE. find_generic_func picks
    // the first arity-matching overload — wrong as soon as one base name
    // carries several generic impls distinguished by their param types
    // (Pin<&T>::new vs Pin<&mut T>::new vs Pin<Box<T>>::new). Scores each
    // candidate by unifying its params against the actuals and checking the
    // SUBSTITUTED params: exact (+2/param) beats coercion-compatible (+1);
    // any incompatible param rejects. Returns nullptr when no candidate
    // matches (or <2 overloads exist) — callers keep their first-wins
    // fallback, so single-overload behavior is untouched. (sema_expr.cpp)
    const SemaFuncInfo* find_generic_func_for_args(
            std::string_view base_name,
            const std::vector<TypeRef>& arg_types,
            bool is_method_recv);
    // #[self_describing] thin-one-repr leniency: every reference form over
    // such a struct (raw ptr, &/&mut, DstRef-canonicalised) is a single thin
    // representation, so the forms interconvert when the struct matches —
    // EXCEPT that a mutable expected form still demands a mutable actual
    // (const→mut stays an error). The SHARED predicate for arg checks and
    // method-receiver matching; `a` = actual, `b` = expected.
    bool sd_thin_compatible(TypeRef a, TypeRef b) {
        // {struct name, is-mutable form}; empty name = not a thin ref form.
        auto dst_form = [&](TypeRef t) -> std::pair<std::string, bool> {
            if (!t) return {};
            TypeRef u = t;
            bool mut_form = false;
            auto k = u.kind();
            if ((k == LogosType::Kind::Ptr ||
                 k == LogosType::Kind::Ref ||
                 k == LogosType::Kind::MutRef) && u.pointee()) {
                mut_form = (k == LogosType::Kind::MutRef) ||
                           (k == LogosType::Kind::Ptr && u.mut_ptr());
                u = u.pointee();
            }
            auto uk = TypeRef(u).kind();
            if (uk == LogosType::Kind::Struct ||
                uk == LogosType::Kind::ZonedStruct)
                return {std::string(TypeRef(u).struct_name()), mut_form};
            return {};
        };
        auto [an, amut] = dst_form(a);
        auto [bn, bmut] = dst_form(b);
        if (an.empty() || an != bn) return false;
        if (bmut && !amut) return false;  // expected mutable, actual const
        auto [dp, dsi] = find_struct_by_name(an);
        (void)dp;
        return dsi && dsi->self_describing;
    }

    const SemaFuncInfo* find_func_by_base_and_signature(std::string_view base_name,
                                                        const std::vector<TypeRef>& param_types,
                                                        bool is_vararg = false) const;
    const SemaFuncInfo* find_method_by_signature_(TypeRef owner, std::string_view method,
                                                  const std::vector<TypeRef>& param_types, bool is_vararg);
    std::vector<const SemaFuncInfo*> filter_visible_(std::vector<const SemaFuncInfo*> all) const;
    static const SemaFuncInfo* pick_by_signature_(const std::vector<const SemaFuncInfo*>& cands,
                                                  const std::vector<TypeRef>& param_types, bool is_vararg);
    std::vector<const SemaFuncInfo*> find_func_candidates(std::string_view base_name) const;
    // The overload set of the lang fn `l` (`#[lang = "l"]`), in its own
    // package whatever the current scope imports — what a call the compiler
    // synthesizes names (Rust's lang items), never a spelling looked up here.
    std::vector<const SemaFuncInfo*> lang_fn_candidates_(std::string_view l) const {
        const LangItem* li = lang_item(l);
        if (!li || li->target != AttrTarget::Fn) return {};
        return pkg_fn_candidates_(li->package, li->name);
    }
    // The overload set `pkg::name` — a path, not a name looked up in scope.
    std::vector<const SemaFuncInfo*> pkg_fn_candidates_(std::string_view pkg, std::string_view name) const {
        std::vector<const SemaFuncInfo*> out;
        auto add = [&](const auto& overloads, const auto& table) {
            if (auto it = overloads.find(std::string(name)); it != overloads.end())
                for (const auto& sym : it->second)
                    if (auto fit = table.find(sym); fit != table.end() && fit->second.package == pkg)
                        out.push_back(&fit->second);
        };
        add(func_overloads_, funcs_);
        add(generic_overloads_, generic_funcs_);
        if (out.empty()) {
            for (const auto& [sym, fi] : funcs_.materialized())
                if (!fi.from_archive && fi.package == pkg && fi.base_name == name) out.push_back(&fi);
            for (auto& [g, key] : archive_index_('b', std::format("{}\x1f{}", pkg, name)))
                if (auto* fi = archive_fn_(g, key); fi && std::find(out.begin(), out.end(), fi) == out.end())
                    out.push_back(fi);
        }
        return out;
    }
    // The function collected for a declaration (SemaFuncInfo::decl_key); null when none.
    const SemaFuncInfo* func_by_decl_(const std::string& decl_key);
    // Every write to funcs_ / generic_funcs_ goes through these, so the index
    // above follows the registry: an insert extends it, an erase (a re-key
    // frees the node it points at) unlinks it, an overwrite drops it for a
    // rebuild. take_func_ erases the entry and returns its value.
    void put_func_(LazyFnMap<SemaFuncInfo>& tbl, const std::string& key, SemaFuncInfo&& info);
    SemaFuncInfo take_func_(LazyFnMap<SemaFuncInfo>& tbl, LazyFnMap<SemaFuncInfo>::iterator it);
    logos::compiler::StrMap<std::pair<const SemaFuncInfo*, std::string>> func_by_decl_index_;   // decl -> (fn, registry key)
    size_t func_by_decl_size_ = SIZE_MAX;
    // The `<Type>__<op>_assign(&mut Self, Rhs)` impl for a compound assignment:
    // by the RHS's type, then Self; an unsuffixed literal RHS takes the width of
    // the one impl whose Rhs is a matching primitive (`m += 3` over AddAssign<i64>).
    const SemaFuncInfo* find_op_assign_impl(std::string_view method, TypeRef ref_t,
                                            TypeRef self_t, lir::LExprPtr& rhs);

    // ── A BUILTIN NAME IS NOT AN IDENTITY ────────────────────────────────
    // The intrinsic intercepts in `lower_call`'s early builtin section and in
    // `lower_type_intrinsic` are a SCAN KEYED BY THE BARE CALLEE SPELLING:
    // `callee == "popcount_u64"` answers for whoever writes that name, so a
    // user package declaring `fn popcount_u64` never reaches
    // resolve_function_call — its body is emitted, never called, and the call
    // site silently gets llvm.ctpop (measured: the user's `return 12345` lost,
    // no diagnostic, rc 0). The intrinsics that DO have a stdlib declaration
    // (`str_from_raw` in logos.lang.str, whose body is dead by design) own the
    // bare slot legitimately; the ones that have no declaration anywhere
    // (`popcount_u64`, `pdep_u64`, the reflection family) own it by default.
    // Either way the owner is the stdlib, and a declaration from a NON-stdlib
    // package is a DIFFERENT identity that must win.
    //
    // ⚠ An `extern fn` does NOT shadow. `extern fn logos_atomic_fetch_add64`
    // (bench/mpsc_stress.logos, and the same spelling inside
    // stdlib/lang/atomic) DECLARES the very runtime symbol the intrinsic
    // lowers — it names the same entity, it does not introduce a second one.
    // Only a definition with a body is a rival identity.
    //
    // All 192 stdlib packages are `logos.*` (checked by listing
    // `^package` over stdlib/, 2026-08-21) and no non-stdlib .logos in the
    // tree declares one, so the prefix test IS the ownership test.
    bool builtin_name_shadowed(std::string_view callee) const {
        for (const SemaFuncInfo* fi : find_func_candidates(callee)) {
            if (!fi) continue;
            if (fi->is_extern) continue;
            const std::string& p = fi->package;
            if (p.empty()) continue;
            if (p == "logos" || p.starts_with("logos.")) continue;
            return true;
        }
        return false;
    }

    // Direct call / macro-call to a `-> !` (Never-returning) function — used
    // to decide whether a syntactic position diverges. Generalises the
    // historical hand-coded `callee == "panic"` carve-outs once the Never
    // type became real (logos-core 1.1). `panic`/`abort`/`exit`/user
    // `fn foo() -> !` all qualify.
    bool is_divergent_call_node(writ::TinyMapView node);
    const SemaFuncInfo* resolve_function_call(std::string_view base_name,
                                              const std::vector<lir::LExprPtr>& arg_exprs,
                                              bool allow_generic = true,
                                              bool exact_only = false) const;

    // ── lower_expr ───────────────────────────────────────────────

    lir::LExprPtr lower_expr(writ::TinyMapView expr);
    lir::LExprPtr lower_expr_inner(writ::TinyMapView expr);
    lir::LExprPtr lower_offset_of(writ::TinyMapView node);  // offset_of!(Type, field)
    lir::LExprPtr lower_binop(writ::TinyMapView node);
    lir::LExprPtr lower_unary(writ::TinyMapView node);
    std::string place_base_region(lir_view::ExprRef e);
    lir::LExprPtr lower_deref(writ::TinyMapView node);
    // A value that flows OUT of its position (a match arm's value, a block's tail), in its own temporary scope.
    lir::LExprPtr lower_tail_operand_(writ::TinyMapView n, TypeRef expect, TypeRef shape) {
        expect_next_ = expect;
        shape_next_ = shape ? shape : expect;
        return lower_expr_temp_scoped(n);
    }
    lir::LExprPtr lower_call(writ::TinyMapView node);
    // `asm!`'s expansion (the inline_asm lang item): E0133, operand types, the call codegen replaces.
    lir::LExprPtr lower_inline_asm_(writ::TinyMapView node);
    // lower_expr literal/cast sub-handlers, factored out of its switch so every
    // case delegates uniformly. Each lowers one expr kind from `expr` + members.
    lir::LExprPtr lower_int_lit(writ::TinyMapView expr);
    lir::LExprPtr lit_int_from_text(std::string_view sv, bool negate);
    lir::LExprPtr lower_char_lit(writ::TinyMapView expr);
    lir::LExprPtr lower_bytes_lit(writ::TinyMapView expr);
    lir::LExprPtr static_byte_array_(const std::vector<uint8_t>& bytes);
    lir::LExprPtr lower_cstr_lit(std::string_view sv);
    // A string literal whose VALUE is known bytes (a file's, an env var's, a
    // path, `stringify!` text), not source spelling: a LIT_STR carries the
    // spelling and codegen decodes its escapes, so the bytes go in as a raw
    // string `r#"…"#` with more hashes than any `"#…` run in them.
    lir::LExprPtr lit_str_bytes_(std::string bytes, TypeRef t) {
        size_t hashes = 1;
        for (size_t i = 0; i < bytes.size(); ++i)
            if (bytes[i] == '"') {
                size_t n = 0;
                while (i + 1 + n < bytes.size() && bytes[i + 1 + n] == '#') ++n;
                hashes = std::max(hashes, n + 1);
            }
        const std::string h(hashes, '#');
        return builder().lit_str("r" + h + "\"" + bytes + "\"" + h, t);
    }
    lir::LExprPtr lower_var_ref(writ::TinyMapView expr);
    lir::LExprPtr lower_cast(writ::TinyMapView expr);
    // resolve_type sub-handlers, factored out of the resolve_type tc-dispatch.
    // Each lowers one type-syntax kind (keyed by node's CODE) to a TypeRef and
    // depends only on `node` + members (no state shared across branches).
    // `name`: the head when the node does not spell it (`pkg::Type<..>`, whose ITEMS node is nameless).
    TypeRef resolve_type_generic_inst(writ::TinyMapView node, std::string_view name = {});
    TypeRef resolve_type_assoc_ref(writ::TinyMapView node);
    TypeRef resolve_type_cfg_slot(writ::TinyMapView node);
    void unify_arg_(TypeRef formal, TypeRef actual, StrMap<TypeRef>& bindings);
    // The first argument a candidate refuses (its 1-based index, formal, actual).
    struct ArgMismatch { size_t index = 0; TypeRef pt; TypeRef at; };
    bool generic_method_args_fit_(const SemaFuncInfo& c, TypeRef recv_t, const std::vector<lir::LExprPtr>& args,
                                  const SemaSubst& recv_struct_subst, bool coerce, ArgMismatch* why = nullptr);  // C-INF: argument -> formal
    void unify_types(TypeRef formal, TypeRef actual,
                     logos::compiler::StrMap<TypeRef>& bindings);
    bool infer_type_args(const SemaFuncInfo& fi,
                         const std::vector<lir::LExprPtr>& arg_exprs,
                         std::vector<TypeRef>& out_type_args,
                         const SemaSubst& context = {},
                         size_t param_offset = 0,
                         bool partial = false);   // partial: an unbound parameter is a null slot
    // ADR 0030 S8 row 6: the trait item a `T::m(..)` names — the trait by its
    // qualified identity (`trait` is a scoped spelling), Self, the trait's args.
    // The intrinsic `str_from_raw` is named by its stdlib DECLARATION's symbol
    // (`logos.lang.str.str_from_raw__f__…`), which the borrow checker reads its
    // signature off and mlir recognises the intrinsic by; the bare name only
    // when no declaration is in scope.
    std::string str_from_raw_symbol_() {
        for (auto* c : lang_fn_candidates_("str_from_raw"))
            if (c && c->param_types.size() == 2 && !c->symbol_name.empty())
                return c->symbol_name;
        return "str_from_raw";
    }
    bool spec_shared_head_(const SemaFuncInfo& fi);
    bool tag_default_trait_item_(lir::EMethodCall& mc, const SemaFuncInfo& fi, const SemaSubst& subst);
    lir::TraitItemRef trait_item_ref_(const std::string& trait, const std::string& method, TypeRef self,
                                      std::vector<TypeRef> trait_args = {}) {
        // A caller that holds the qualified identity (`pkg::Trait`) passes it as is.
        std::string id = trait.find("::") != std::string::npos ? trait
                                                               : impl_key_trait(canonical_trait_name(trait));
        return lir::TraitItemRef{std::move(id), method, self, std::move(trait_args)};
    }
    lir::LExprPtr finish_generic_call(std::string_view callee_sv,
                                      const SemaFuncInfo& fi,
                                      std::vector<TypeRef> type_args,
                                      std::vector<lir::LExprPtr> arg_exprs,
                                      const lir::TraitItemRef* trait_item = nullptr);
    lir::LExprPtr lower_generic_call(writ::TinyMapView node);
    lir::LExprPtr lower_qself_call_(writ::TinyMapView node);   // `<(A, B)>::m(..)`, `<[T] as Tr>::m(..)`
    lir::LExprPtr lower_typaram_fn_value_(writ::TinyMapView node, const std::string& cname, const std::string& mname);   // `T::m` as a value
    // The leading magic-builtin / type-trait intrinsic dispatch of
    // lower_generic_call (is_same, type_of, has_trait, typelist_*, tuple_*, …).
    // Returns the lowered call when `callee` is such an intrinsic; nullopt to
    // fall through to lower_generic_call's general generic-resolution path.
    lir::LExprPtr lower_slice_from_raw_(std::vector<TypeRef> ts, std::vector<lir::LExprPtr> args, bool raw_mut);
    std::optional<lir::LExprPtr> lower_type_intrinsic(
        writ::TinyMapView node, std::string_view callee);
    // Helpers shared by the type-intrinsic handlers (promoted from lambdas).
    std::vector<TypeRef> collect_type_args(writ::TinyMapView node);
    // A lifetime written among an expression path's generic arguments (`W::<'a, i64>::new()`, `W::<'a, i64> {..}`,
    // `E::<'a, i64>::A(x)`, `f::<'a, T>(x)`, `f::<'a, T>`): the path is lowered without them, then each written
    // region constrains what it binds, as a `let` annotation does — a literal IS of the written type, an argument
    // whose declared type names the bound region is annotated with it, a fn value is the pointer that names it.
    std::vector<std::string> written_lifetime_args_(writ::TinyMapView node, bool of_trait = false);
    bool written_trait_receiver_(writ::TinyMapView node);
    // A generic-argument list's TYPE (and const) arguments, positionally: its lifetime arguments are read apart.
    std::vector<writ::TinyMapView> type_arg_items_(writ::TinyMapView tplist);
    lir::LExprPtr lower_with_written_regions_(writ::TinyMapView node, const std::vector<std::string>& lts);
    TypeRef relabel_regions_(TypeRef decl, TypeRef act, const SemaLifetimeSubst& sig, bool& hit);
    lir::LExprPtr ascribe_regions_(lir::LExprPtr e, TypeRef t);
    // A struct literal / enum variant whose path writes its regions (`W::<'static, i64> { .. }`): the value is
    // of the written type (arity and declared outlives are judged where the literal is lowered).
    lir::LExprPtr ascribe_written_literal_(writ::TinyMapView node, lir::LExprPtr e);
    lir::LExprPtr bool_lit(bool v);
    // Individual large intrinsic handlers split out of lower_type_intrinsic's
    // flat callee-dispatch (each terminal; uses node + members only).
    lir::LExprPtr lower_intrinsic_tuple_all_eq(writ::TinyMapView node);
    lir::LExprPtr lower_intrinsic_type_code_of(writ::TinyMapView node);
    lir::LExprPtr lower_intrinsic_generic_of(writ::TinyMapView node);
    lir::LExprPtr lower_intrinsic_template_of(writ::TinyMapView node);
    lir::LExprPtr lower_intrinsic_has_trait_of(writ::TinyMapView node);
    lir::LExprPtr lower_intrinsic_dst_from_raw_parts(writ::TinyMapView node, std::string_view callee);
    lir::LExprPtr lower_intrinsic_zone_mut_ref(writ::TinyMapView node);
    lir::LExprPtr lower_intrinsic_reflect(writ::TinyMapView node);
    lir::LExprPtr lower_intrinsic_get_annotation(writ::TinyMapView node);
    lir::LExprPtr lower_generic_ref(writ::TinyMapView node);
    lir::LExprPtr lower_method_call(writ::TinyMapView node);
    // Per-receiver-shape method-dispatch handlers, factored out of the
    // lower_method_call cascade. Each checks its own receiver-type guard and
    // returns nullopt to fall through to the next shape; `recv` is threaded by
    // reference so a handler's coercions persist across fall-through exactly as
    // in the original inline code.
    std::optional<lir::LExprPtr> try_method_on_array(
        writ::TinyMapView node, lir::LExprPtr& recv, std::string_view method_name);
    std::optional<lir::LExprPtr> try_method_on_slice(
        writ::TinyMapView node, lir::LExprPtr& recv, std::string_view method_name);
    std::optional<lir::LExprPtr> try_method_on_dyn(
        writ::TinyMapView node, lir::LExprPtr& recv, std::string_view method_name);
    std::optional<lir::LExprPtr> try_method_on_raw_ptr(
        writ::TinyMapView node, lir::LExprPtr& recv, std::string_view method_name);
    std::optional<lir::LExprPtr> try_method_on_tagged(
        writ::TinyMapView node, lir::LExprPtr& recv, std::string_view method_name);
    // Move-tracking shared by the method-dispatch handlers: mark by-value
    // move-type args / receiver as moved so scope-end auto-Drop doesn't fire
    // on ownership the call has transferred. (Promoted from local lambdas.)
    // `formals` / `formal_off` let this see the PARAMETER a by-value `&mut`
    // argument is bound to; without them a move and a reborrow are the same
    // expression (see the body).
    void track_args_moved(const std::vector<lir::LExprPtr>& args,
                          const std::vector<TypeRef>* formals = nullptr,
                          size_t formal_off = 0, const SemaSubst* recv_subst = nullptr);
    void track_recv_moved(const lir::LExprPtr& recv, TypeRef self_formal);
    // Blanket-impl method dispatch: `impl<T: Bound> Trait for T { fn m … }`.
    // Tries every registered blanket against receiver type `type_name`;
    // on a unique match dispatches via finish_generic_call (moving recv +
    // arg_exprs) and returns the call expr. Returns nullptr when no blanket
    // applies (recv/arg_exprs left intact for the caller to continue). On
    // ambiguous overlap (≥2 viable blankets) emits an error and returns
    // nullptr. Shared by the struct- and primitive-receiver paths so a
    // value blanket (`impl<T> Trait for T`) reaches primitives too.
    lir::LExprPtr try_blanket_method_dispatch(
        lir::LExprPtr& recv,
        std::vector<lir::LExprPtr>& arg_exprs,
        std::string_view method_name,
        const std::string& type_name);
    // The static form: `Type::f(args)` reached only through a blanket impl.
    lir::LExprPtr try_blanket_static_dispatch(
        std::vector<lir::LExprPtr>& arg_exprs,
        std::string_view method_name,
        const std::string& type_name,
        TypeRef self_t);
    // Blanket impls providing `method_name` that C-OBL selects for `self` (two
    // overlapping ones are refused at their definitions, E0119).
    std::vector<size_t> viable_blanket_impls(std::string_view method_name, TypeRef self, bool peel = true);
    bool by_value_blanket_at_(TypeRef self, std::string_view method_name);
    lir::LExprPtr lower_invoke_expr(writ::TinyMapView node);
    lir::LExprPtr lower_invoke_on(lir::LExprPtr recv, std::vector<lir::LExprPtr> arg_exprs);
    SemaLifetimeSubst fnptr_binder_subst_(TypeRef fp, const std::vector<lir::LExprPtr>& args);
    SemaLifetimeSubst fn_bound_binder_subst_(TypeRef sig, const std::vector<std::string>& binders,
                                             const std::vector<lir::LExprPtr>& args);
    // A synthesized default's `where Self::Item: B` with the item an impl parameter:
    // push_type_params adds B to that parameter (sema env only, not the LIR).
    std::map<std::string, std::vector<TraitBound>> assumed_param_bounds_;
    // closure_hint_from_fn_bound: a hint whose bound parameter region is the caller's
    // (a type parameter / projection substituted to a reference, or a named outer region).
    std::unordered_map<std::string, bool> closure_hint_early_bound_;
    std::unordered_map<std::string, bool> closure_hint_once_;   // …and whether it is `FnOnce`
    bool bounds_of_type_ = false;   // check_type_bounds called for a type's own arguments (resolve_type)
    bool finish_call_targs_written_ = false;   // lower_generic_call → finish_generic_call
    lir::LExprPtr lower_field_read(writ::TinyMapView node);
    // ADR 0011 — read field `key` of a schema view's TOM `m_ref` (`&'w WMap`) as
    // the field's declared type: `<F as WritField<'w>>::from_slot(m.slot(key))`
    // (ADR 0065 W1: a borrowed F holds the document's region).
    // ADR 0065 W2: a schema field default, a CTFE const kept as text (persisted
    // with the schema): `<tag>:<payload>`, tag i/u (integer), f (f64 bits), b, s.
    std::string encode_schema_default(const ctfe::CtfeValue& v, TypeRef ftype);
    lir::LExprPtr schema_default_lit(const std::string& enc, TypeRef ftype);
    // A field is REQUIRED (view_checked refuses a document without it) unless it
    // is an `Option`, has a default, or is a dynamic `WAny` (null is its absence).
    static bool schema_field_required(TypeRef ftype, const std::string& dflt);
    // ADR 0065 W6: field i of a schema is `#[retired]`.
    static bool schema_retired_(const SemaStructInfo& si, size_t i) {
        return i < si.schema_retired.size() && si.schema_retired[i] != 0;
    }
    void schema_retired_error_(std::string_view sname, std::string_view field, uint8_t key) {
        error(std::format("schema '{}' field '{}' is #[retired]: its code {} stays taken, and the field "
                          "is never read or written (ADR 0065 W6)", sname, field, static_cast<int>(key)));
    }
    // ADR 0065 W5: a field typed by a type parameter or a projection (`T`, `C::Key`)
    // converts through `<F as WritField>`; that bound must hold where the field is
    // read or written (a struct's bounds are not implied at a use: rustc E0277).
    bool schema_field_bound_holds_(TypeRef ftype, std::string_view sname, std::string_view field);
    lir::LExprPtr schema_field_to_typed(lir::LExprPtr m_ref, uint8_t key, TypeRef ftype,
                                        std::string_view sname, std::string_view field,
                                        const std::string& dflt = {}, lir::LExprPtr z = {});
    // ADR 0065 W3: a field whose value is itself a view into the document (a
    // nested schema, a `WSeq`/`WDict`, or a generic field that may be one) is
    // read with the view's allocator, so it can be written through.
    bool schema_field_takes_zone(TypeRef ftype);
    // ADR 0011 — the stdlib type-name a field type uses in its `WritField` impl
    // (`bool`/`i64`/`str`/…), for resolving `<name>__from_slot`/`__to_wany`. Empty
    // if the type isn't a scalar/str WritField (pointers/WAny handled separately).
    std::string writfield_type_name(TypeRef t);
    // ADR 0011 — the schema_type_code for a (possibly generic) instantiation.
    // For a generic instance (`Wrap<i64>`) it folds the concrete type-args into the
    // variant bits → DISTINCT per-instantiation codes; for a non-generic schema it
    // returns base_code unchanged. SHARED by make/view_checked AND schema-enum match
    // so all three sites compute the SAME code (must not drift).
    uint64_t schema_instance_code(TypeRef inst_type, uint64_t base_code,
                                  std::string_view pkg);
    // ADR 0011 — `wr.make::<S>()` (construct), `x.view::<S>()` / `x.child::<S>()`
    // (trusted bind). Returns nullopt unless method+type-arg name a schema.
    std::optional<lir::LExprPtr>
    try_schema_method(lir::LExprPtr& recv, std::string_view method_name,
                      const std::vector<TypeRef>& type_args, sema_detail::TinyMapView recv_node = {});
    lir::LExprPtr lower_struct_lit(writ::TinyMapView node);
    // ADR 0065 W4: `@S{ f: e }`. `schema_lit_expect_` / `schema_lit_parent_w_` are
    // set by a field write for the literal that is its DIRECT value (its schema,
    // the parent's `&Writ` local) and consumed on entry; `schema_lit_cur_w_` is the
    // document of the literal whose fields are being written.
    lir::LExprPtr lower_schema_lit(writ::TinyMapView node);
    TypeRef schema_lit_expect_ = nullptr;
    std::string schema_lit_parent_w_;
    std::string schema_lit_cur_w_;
    lir::LExprPtr lower_index_read(writ::TinyMapView node);
    // `&f[i]` / `&mut f[i]` over a user Index/IndexMut struct: dispatch to
    // index()/index_mut() and return the resulting place reference DIRECTLY
    // (no deref, no temp). Returns nullptr if `node` is not an INDEX_READ
    // over a user-Index type, so the caller falls through to its generic
    // address-of path. is_mut selects index_mut (requires IndexMut).
    lir::LExprPtr lower_index_place(writ::TinyMapView node, bool is_mut, bool ext = false);
    // A Copy VALUE base an extending borrow's place chain owns (`&mk()[1..]`, `[i64; 3]`): not a
    // reference or fat handle, whose rvalue is the place it points at (`&mut p.t[0]`, a DST tail).
    static bool ext_value_base_(TypeRef t) noexcept {
        using K = LogosType::Kind;
        if (!t) return false;
        switch (TypeRef(t).kind()) {
        case K::Array: case K::Tuple: case K::Struct: case K::ZonedStruct: case K::Enum: return true;
        default: return false;
        }
    }
    // lower_index_place's receiver, keyed by its AST node, when it was no Index struct.
    std::pair<const void*, lir::LExprPtr> index_recv_stash_;
    lir::LExprPtr lower_arr_lit(writ::TinyMapView node);
    lir::LExprPtr lower_arr_fill_lit(writ::TinyMapView node);
    lir::LExprPtr coerce_to_writ_anyval(lir::LExprPtr val,
                                          const std::string& ctr_var,
                                          TypeRef ctr_t,
                                          std::string_view context);
    lir::LExprPtr lower_writ_lit(writ::TinyMapView node);
    lir::LExprPtr lower_writ_blob(writ::TinyMapView node);
    lir::LExprPtr lower_quote_item(writ::TinyMapView node);
    lir::LExprPtr lower_quote_expr(writ::TinyMapView node);
    lir::LExprPtr lower_quote_ty(writ::TinyMapView node);

    // Capture context: non-null while lowering a writ literal that has $-captures.
    // lower_writ_val populates it as it encounters WRIT_CAP_IDENT/EXPR nodes.
    struct WritCapCtx {
        std::vector<lir::LExprPtr>               exprs;       // unique capture expressions
        std::vector<TypeRef>             types;       // corresponding types
        uint32_t                                  next_slot = 0; // next param_index
        // dedup: symbol binding name → value_index (for pure EIdent captures)
        logos::compiler::StrMap<uint32_t> ident_dedup;
    };
    WritCapCtx* writ_cap_ctx_ = nullptr;

    lir::WritValPtr lower_writ_val(writ::TinyMapView node);
    lir::LExprPtr lower_enum_lit(writ::TinyMapView node);
    lir::LExprPtr lower_pkg_value_(const std::string& pkg,
                                   const std::string& name, bool is_static);
    lir::LExprPtr lower_enum_lit_data(writ::TinyMapView node);
    // g9/B121: `T::CONST` where T is an abstract type-param whose bound trait
    // declares `const CONST`. Returns a zero-arg accessor call
    // `T__kassoc_CONST()` (mono rewrites `T__` → concrete; lower_impl_block
    // emits the per-impl accessor) or nullptr if cname isn't such a projection.
    lir::LExprPtr try_lower_generic_assoc_const(const std::string& cname,
                                                const std::string& mname);
    // G167-1/-2: synthesize a Closure type from an Fn-family bound on a
    // TypeVar so an untyped closure literal (`|x|`) appearing where that
    // Fn-bounded type-param is expected (a method `F: FnMut(..)` formal, a
    // generic struct field `f: F`) infers its parameter types from the
    // bound's signature. `tv` is the declared (TypeVar) type; `tparams`
    // carry the bound; `subst` is applied to the bound's param/ret types.
    // Returns a Closure type, or null if `tv` isn't an Fn-bounded TypeVar.
    TypeRef closure_hint_from_fn_bound(TypeRef tv,
                                       const std::vector<TypeParam>& tparams,
                                       const SemaSubst& subst);
    // G167-3: peel Ref/MutRef/Ptr and single-type-arg generic wrappers
    // (`Box<dyn Fn(..)>`) to expose an inner Closure/FnPtr signature, so a
    // closure literal in a wrapped expected-type context (e.g. returned via
    // `box_new(|x| ..)` where the fn returns `Box<dyn Fn(..)>`) can infer its
    // parameter types. Returns the inner callable type, or null.
    TypeRef peel_to_callable(TypeRef t);
    lir::LExprPtr lower_enum_lit_data_from_static(
            writ::TinyMapView node, std::string_view ename, std::string_view vname);
    lir::LExprPtr lower_static_call(writ::TinyMapView node);
    // Trait-static method dispatch through a bound type-param: `Z::m(args)` /
    // `Z::m::<T..>(args)` where Z: SomeTrait declares static `m`. Substitutes
    // Self→Z and the method's OWN type-params (explicit turbofish, else inferred
    // from arg types) into the return type + passes them as call type-args (so
    // mono instantiates `<Concrete>__m::<..>`). nullptr if Z isn't such a param.
    lir::LExprPtr lower_typaram_static_method(
        const std::string& cname, const std::string& mname,
        std::vector<TypeRef> explicit_targs,
        std::vector<lir::LExprPtr> arg_exprs,
        const std::string& via_trait = {});   // the trait an impl over the parameter provides (not a bound)
    // `implicit`: not a `metacall` node — the initializer `node` of that const runs code
    // and is evaluated at compile time as if written `metacall (node)` (A2).
    lir::LExprPtr lower_metacall   (writ::TinyMapView node, std::string_view implicit = {}, TypeRef expect = nullptr);
    // Function-style macro `name!(args)` / `name![args]` (slice 1 of
    // fn-macros). Resolves CALLEE against #[fn_macro] fns; ARGs are
    // captured as ExprBlobs and passed through the metacall JIT thunk.
    lir::LExprPtr lower_fn_macro_call(writ::TinyMapView node);
    // The leading compiler-built-in macro dispatch of lower_fn_macro_call
    // (cfg!, line!, column!, file!, include!, include_str!/_bytes!, env!,
    // concat!, concat_bytes!, stringify!, compile_error!). Returns the lowered
    // result when `callee_name` is a built-in; nullopt to fall through to the
    // user-defined #[fn_macro] resolution path.
    std::optional<lir::LExprPtr> lower_builtin_macro(
        writ::TinyMapView node, const std::string& callee_name);
    // Large individual built-in macro handlers split out of lower_builtin_macro.
    lir::LExprPtr lower_macro_include(writ::TinyMapView node);
    // Parse `wrap_body` as the tail expression of a synthetic
    // `fn __f() -> i32 { <wrap_body> }`, then lower that expression in the
    // current context (holder swapped to the freshly-parsed doc). Used by
    // the `vec!` builtin to re-parse + lower a synthesized `vec_from_arr([…])`
    // call. Returns error_expr() (after a diagnostic) on parse failure.
    // ADR 0030 R0: a function-style macro's arguments, parsed WHERE THEY STAND.
    // The grammar keeps the argument text as RAW_TEXT and the line of its
    // opening delimiter as RAW_LINE; this parses RAW_TEXT with the
    // `macro_args` (or `matches_args`) entry starting at that line, so every
    // argument node carries its real SRC_LINE — no synthetic `fn __f()`
    // wrapper, no reparse of rendered text. The parsed documents live as long
    // as the checker (`macro_arg_docs_`), so the returned views stay valid.
    struct MacroArgs {
        bool ok = false;
        writ::MemHolder* holder = nullptr;
        writ::TinyMapView root;               // the entry's result map
        std::vector<writ::AnyVal> items;      // macro_args: ITEMS
    };
    enum class MacroArgsEntry { Args, VecRepeat };
    MacroArgs parse_macro_args_(writ::TinyMapView call, MacroArgsEntry entry);
    const SemaFuncInfo* macro_in_scope_(const std::string& callee_name);
    std::deque<writ::Writ> macro_arg_docs_;
    std::deque<std::shared_ptr<std::string>> macro_arg_texts_;
    lir::LExprPtr lower_macro_concat(writ::TinyMapView node);
    lir::LExprPtr lower_macro_concat_bytes(writ::TinyMapView node);
    // Bare `{ stmts; tail_expr }` as expression — lowers a BLOCK AST node
    // as an expr whose value is the tail expression (or void if absent).
    static bool is_stmt_only_code(int32_t c);
    lir::LExprPtr lower_block_expr(writ::TinyMapView node);
    // Item-position metacall (MC1.1). Synthesises a void thunk that wraps
    // the inner callee — `let __b = call(); logos_emit_item_blob_subst(&__b);`
    // — and registers a MetacallSite with ret_tag = ItemBlob. Caller
    // (sema.cpp item dispatch) supplies the AST offset of the METACALL_ITEM
    // node so the driver can mark it consumed (CODE → METACALL_ITEM_DONE).
    void          lower_metacall_item(writ::TinyMapView node, lir::LProgram& prog);
    // Slice 6 of fn-macros — `name!{...}` at module item position.
    // Mirrors lower_metacall_item but resolves callee against
    // #[fn_macro] markers and routes args through the per-site
    // arg-blob shim (slice 3 raw-capture path).
    void          lower_fn_macro_call_item(writ::TinyMapView node,
                                           lir::LProgram& prog);
    // ADR 0016 (M2b-2): `mapping` ITEM lowering — validates the parsed item
    // (rel signatures, contextual `rel` keyword, column types), reconstructs
    // canonical (name, params, body) text from the CHECKED nodes, and routes
    // it through emit_token_macro_item_site to the `__mapping_item` handler
    // (logos.std.wql.mapping_item).
    void          lower_mapping_def(writ::TinyMapView node,
                                    lir::LProgram& prog);
    // Which exported wql.peg entry the compiler parses `raw_text` with before
    // handing the handler a pointer into its own arena. `None` = the legacy
    // all-strings ABI (the handler parses the text itself).
    //   Program — `[rel …]* from … select …`, a deem! body
    //   RelList — `rel …+` with no entry query, a mapping body; carries one
    //             extra string blob (the per-rel `pub` mask), since visibility
    //             is an ITEM-layer concept the query grammar knows nothing of.
    enum class IrEntry { None, Program, RelList };

    // The checked pieces of one `mapping M(params) { rel … }` item,
    // reconstructed from the AST by reconstruct_mapping_def. `err` non-empty
    // means the item is invalid and says why.
    struct MappingParts {
        std::string name;
        std::string params_text;           // canonical "g: &Writ, floor: i64"
        std::string body_text;             // canonical `rel …+` list, '\n'-joined
        std::string pub_mask;              // one '0'/'1' per rel, decl order
        std::vector<std::string> rel_names;
        std::string first_param_name;      // the source param (first)
        std::string first_param_type;      // its syntactic type, e.g. "&Writ"
        std::vector<std::pair<std::string, std::string>> params;  // (name, type)
        size_t      nparams = 0;
        // Generic form `mapping M<S: Bound>(g: &S)` (§6 T3): a pure rule
        // module — no standalone fns; consumed via `deem!(w: M<Concrete>)`.
        std::string type_param;           // "S", empty = concrete mapping
        std::string bound;                // the source-trait bound
        Visibility  vis;
        std::string err;
    };
    bool          reconstruct_mapping_def(writ::TinyMapView node,
                                          MappingParts& out);

    // Module-level `mapping` registry (ADR 0016 M2b-2). Filled by a pre-scan in
    // lower_module_items so declaration order never matters, and again by
    // lower_mapping_def (idempotent overwrite) so macro-generated mappings in
    // later metacall rounds register too. Consumed by lower_fn_macro_call_item:
    // a deem! param typed by a mapping name splices that mapping's rules into
    // the consumer's program (fusion, not materialization).
    struct MappingInfo {
        std::string src_param_name;        // the mapping's own source param name
        std::string src_param_type;        // its syntactic type, e.g. "&Writ"
        std::string body_text;             // canonical rel list
        size_t      nrels = 0;
        std::string pub_mask;              // per rel, declaration order: '1' = `pub rel` (#352)
        bool        enrichable = false;    // source-first param shape holds
        std::string type_param;            // "S" for `mapping M<S: Bound>`
        std::string bound;                 // the bound source trait
        Visibility  vis;                   // ADR 0054 D2
        std::string package;               // defining package
        std::string module_id;             // defining module (mangle key)
        // Scalar params after the source (`floor: i64`, …). Bound at the
        // consumption site by NAME IDENTITY: the consumer must declare a
        // param with the same name and type — the spliced rule bodies then
        // resolve the scalar exactly as the mapping wrote it, no EL rename.
        std::vector<std::pair<std::string, std::string>> scalars;
    };
    std::unordered_map<std::string, MappingInfo> mappings_;

    // ADR 0020 wave-0: module-level `container` registry. Filled by the same
    // lower_module_items pre-scan as mappings_ (declaration order never
    // matters; CONTAINER_DEF_DONE nodes from a BINARY module's AST re-register
    // here for cross-module Canon reasoning) and again by lower_container_def
    // (idempotent overwrite) for macro-generated containers in later metacall
    // rounds.
    struct ContainerCol     { std::string name, ty; bool is_param = false;      // ty syntactic; is_param: ty ∈ container generics
                              writ::TinyMapView tnode; TypeRef rty = nullptr; };  // the TYPE node; its type, resolved at the declaration (ADR 0059 R3)
    struct ContainerMeasure { std::string mfn, arg; };                          // ("count",""), ("max","key")
    // BTFL 8b: one `ops { … }` entry — verb + optional arg head + optional
    // inner ident: ("insert","",""), ("select","count",""), ("scan","val",""),
    // ("seek","max","key"). The verb VOCABULARY is Canon's to judge, not sema's.
    struct ContainerOp      { std::string verb, arg_head, arg_inner; };
    // BTFL 8b: one `stream N { entry {…} measure m; ops {…} }` block.
    struct ContainerStream  {
        std::string name;
        std::vector<ContainerCol>     entry;
        std::vector<ContainerMeasure> measures;
        std::vector<ContainerOp>      ops;
    };
    struct ContainerInfo {
        std::string name;  std::string package;  // package-qualified identity
        bool is_pub = false;   // the emitted items' marker
        Visibility vis;        // the declaration's (ADR 0054 D3)
        // True while the declaration node is an UNCONSUMED CONTAINER_DEF in
        // the LATEST pre-scan (the driver flips it to _DONE after its handler
        // ran and emitted). Deem sites over this container's backing type
        // defer while it holds (see enrich_deem_params) — refreshed every
        // pre-scan, so it releases the iteration after the emission lands
        // regardless of whether the checker persists across iterations.
        bool pending = false;
        std::string generics_src;                 // "<T>" / "<K, V>" verbatim (bounds included)
        std::vector<std::string> generic_names;   // ["T"] / ["K","V"]
        std::string backing_src;                  // "VecCtr<T>" — SYNTACTIC render (mapping precedent; resolved only on the emission path)
        std::string backing_pkg;                  // defining package of the backing base type if resolvable, else ""
        std::string kind;                         // the `kind` word; Canon judges it
        std::vector<ContainerCol>     entry;      // top-level (BTSS sugar ≡ one anonymous stream)
        std::vector<ContainerMeasure> measures;   // top-level (BTSS sugar)
        std::vector<ContainerOp>      ops;        // top-level `ops {…}` (BTSS sugar; optional)
        std::vector<ContainerStream>  streams;    // BTFL 8b `stream N {…}` blocks (empty = BTSS sugar)
        std::string value_bound;                  // `value unbounded;` (ADR 0027 S5) → "unbounded"; "" = absent
        std::string codec;                        // `codec NAME;` (ADR 0027 S5(e2d)) → "NAME"; "" = absent
        std::string alphabet;                     // `alphabet N;` (ADR 0048 R6) → "N"; "" = absent
        std::vector<std::string> statistics;      // `statistics (c1, …);` (ADR 0048 R11.2); empty = absent
        std::vector<std::pair<std::string, std::string>> parts;   // `part <role> <Name>;` (ADR 0020 §5 C2): (role, name)
        TypeRef codec_ty = nullptr;               // `codec`'s type, resolved at the declaration (ADR 0059 R3)
        writ::TinyMapView def_node;               // the declaration (an archive's for an imported one), ADR 0060 Q4
    };
    std::unordered_map<std::string, ContainerInfo> containers_;
    // A container named at a site (`typeof(C)`, a deem class source): the one
    // this package or an import declares, checked (ADR 0054 D3); else any of
    // the name (a generated chunk's re-registration lives in its own package).
    const ContainerInfo* container_named_(std::string_view base) {
        auto at = [&](const std::string& pkg) -> const ContainerInfo* {
            auto it = containers_.find((pkg.empty() ? "" : pkg + ".") + std::string(base));
            return it == containers_.end() ? nullptr : &it->second;
        };
        const ContainerInfo* c = at(cur_package_);
        for (auto& pkg : effective_import_pkgs()) if (!c) c = at(pkg);
        if (c) check_pub_access(c->vis, c->package, c->name);
        for (const auto& [ck, ci] : containers_) if (!c && ci.name == base) c = &ci;
        return c;
    }
    // Reconstructs + validates one CONTAINER_DEF(_DONE) node. Validation here
    // is SHAPE only (clause leads, one kind word, one non-empty entry) —
    // the kind and measure vocabularies and COMPLETENESS (ordered_map requires
    // measure(max(first key col))) is Canon's verdict, never sema's
    // (judge-not-doer, ADR 0020 §5).
    // The one-line `k=v` serialization of a container DECLARATION, shared by
    // the item's lowering and by a deem plan's record.
    // ADR 0059 R3: the entry types and the codec, resolved in the declaration's
    // scope as written code naming them is; false when one did not resolve.
    bool          resolve_container_types_(writ::TinyMapView node, ContainerInfo& info);
    // The record a metaprogram reads (stdlib metaprog container_decl) of a checked declaration.
    ContainerDeclRec container_decl_rec_(const ContainerInfo& info) const;
    // Set while a container column's top-level tuple resolves: a row layout, whose
    // components may be unsized (Canon's `(str, i64)` key); nested tuples stay values.
    bool          column_row_tuple_ = false;
    // A container column's type (ADR 0059 R3a Class A): its own top-level tuple is a row, whose
    // elements skip only the sizedness rule.
    TypeRef resolve_column_type_(writ::TinyMapView n) {
        column_row_tuple_ = code_of(n) == ast::TUPLE_TYPE;
        TypeRef t = resolve_type(n);
        column_row_tuple_ = false;
        return t;
    }
    bool          reconstruct_container_def(writ::TinyMapView node,
                                            ContainerInfo& out,
                                            std::string& err);
    // BTFL 8b: parses ONE clause array — the container body or a `stream`
    // block's nested body (`strm` != null). Fills kind/entry/measures/ops
    // (+ streams at top level). Shape validation only (Canon judges the ops
    // vocabulary + references at decl time).
    bool          reconstruct_container_clauses(writ::ArrayView carr,
                                                const std::string& cname,
                                                ContainerInfo& out,
                                                ContainerStream* strm,
                                                std::string& err);
    // ADR 0020 wave-0: `container` ITEM lowering — registers the declaration,
    // serializes it to the one-line spec string, and routes (name, spec)
    // through emit_token_macro_item_site to the `__container_item` handler
    // (logos.std.canon.container_item), which mirrors it to the FACT doc.
    void          lower_container_def(writ::TinyMapView node,
                                      lir::LProgram& prog);

    // ── Generic containers (ADR 0020 wave-0, S2) ──────────────────────────
    // A `container Map<K,V>` used with CONCRETE args auto-generates a concrete
    // family per (K,V). The generic decl itself emits nothing (the template);
    // the resolver, on meeting `Map<u64,str>`, emits a concrete container DECL
    // SOURCE (this builder) whose NAME is the `$`-mangled instance name, drains
    // it through the normal container path (main.cpp driver), and returns the
    // struct type for the mangled family — deferring the fn body until it lands.

    // build_concrete_container_src — RETIRED (ADR 0021 Phase 4b, harvest gone).
    // True if `base` names a registered GENERIC container (non-empty generics).
    bool          is_generic_container_base(std::string_view base) const;
    // True if `sname` names a not-yet-generated instance of a registered
    // generic container (its family emission is still pending in the fixpoint).
    bool          is_pending_container_type(std::string_view sname);

    // ADR 0016 §6 — sources as relational interfaces. A trait's `rel` members
    // declare a relational vocabulary; an impl binds each rel to its native
    // materializer (`rel edge = writ_graph_edges;`). A deem!/mapping param
    // typed by an implementing type carries the trait's relations, described
    // to the stdlib walker by a SPEC beside the rule IR — the walker's
    // hardcoded Writ/IncrRec dispatch dies. The Writ/IncrRec built-ins are
    // seeded here as the FIRST registrations of the open mechanism; they move
    // to stdlib declarations when cross-module decl-export lands.
    // `node`: the column's TYPE node, resolved by the type resolver
    // (a generic instance `Option<i64>` has no single name to look up).
    struct TraitRelCol { std::string name, ty; writ::TinyMapView node{}; };
    // `file`/`line` are the trait DECLARATION's place, carried because the
    // column check is deferred to the final pass: by then the walk is over and
    // the ambient diagnostic context belongs to whatever item happened to be
    // last, which would attribute a rel error to an unrelated impl.
    struct TraitRelSig { std::string rel; std::vector<TraitRelCol> cols;
                         std::string file; uint32_t line = 0; };
    // #438: keyed by the declaring trait's identity — the passes that read it
    // (rel-column checking, mapping bound checks) run with no scope of their own.
    std::map<DefId, std::vector<TraitRelSig>> trait_rels_;

    // ── rel COLUMN TYPES (ADR 0024 S1/S2) ────────────────────────────────
    // A rel's rows are a SET (deduplicated) and its columns are join keys, so
    // a column type must be hashable — that, and not membership of a fixed
    // three-name list, is the actual requirement. `Hash` is the checkable form
    // of it: the stdlib impls it for i8/i32/i64/u8/u32/u64/usize/bool/str and
    // deliberately NOT for floats (NaN != NaN breaks both the hash key and the
    // total order), which is exactly the admissible set. A user type joins by
    // deriving it.
    //
    // Checked in the FINAL pass, never at collect time: `trait S { rel r(c: T) }`
    // and `impl Hash for T` may appear in any order, and an order-dependent
    // diagnostic is worse than none.
    // `ty` is resolved where it was written: the declaring trait's package
    // (empty = the current one).
    bool rel_col_type_hashable(const std::string& ty, const std::string& pkg = {},
                               writ::TinyMapView node = {}) {
        const std::string saved_pkg = cur_package_;
        if (!pkg.empty()) cur_package_ = pkg;
        TypeRef t = !node.is_null() ? resolve_type(node) : lookup_type_by_name(ty);
        if (t && TypeRef(t).kind() == LogosType::Kind::Error) t = nullptr;
        if (!t) {
            if (auto [dp, di] = find_datatype_by_name(ty); di) t = make_datatype_type(ty, dp);
            else if (auto [sp, si] = find_struct_by_name(ty); si) t = make_struct_type(ty, sp);
            else if (auto [ep, ei] = find_enum_by_name(ty); ei) t = make_enum_type(ty, ep);
        }
        cur_package_ = saved_pkg;
        return t && implements_("Hash", t);
    }
    void check_rel_column_types();
    // ADR 0024 S6 — ONE declared access operation of a source.
    //
    // A planner used to know a family's operations by NAME CONVENTION
    // (`__ctr_at_` / `__ctr_from_` / `__ctr_upto_`) and their applicability by
    // a hardcoded rule, so a source offering a fourth shape had no way to say
    // so and one offering two could not say that either. This is the source
    // SAYING it: which column, which comparison it answers, what implements
    // it, and whether the rows it returns are exactly the matches.
    struct SourceRelOp {
        std::string col;      // the column the operation keys on; a pair op's is `c1+c2`
        std::string cmp;      // the comparison class: eq / ge / le / gt / lt
        std::string fn;       // the implementing materializer
        bool        exact = false;   // false = a SUPERSET; the query keeps its filter
    };

    struct SourceRelBind {
        std::string trait_name;           // which trait declared the rel
        // Its identity (`pkg::Trait`), resolved where the IMPL is collected: a
        // use site need not import the trait's package to query the source.
        std::string trait_key;
        std::string rel;                  // trait rel name
        std::string mat_fn;               // materializer: fn(&T) -> Vec<RowTuple>
        std::string mat_module;           // its package (empty = resolve at use)
        std::vector<SourceRelOp> ops;     // declared access operations (ADR 0024 S6)
        // ADR 0024 S4 — the SIZE operation: `size <rel> = <fn>;`, a fn of the
        // source alone reporting how many rows the relation holds. DECLARED for
        // the same reason every other capability on this plane is: a Memoria
        // container publishes `measure count`, a `mem` collection has `len`, and
        // a hand-written source may have neither — so a size cannot be derived
        // from a source's shape without excluding the third. Empty = the source
        // does not report one, and the plan says so rather than assuming.
        std::string size_fn;
        // ADR 0025 S3 — the ORDER declaration: `order <rel> = <col>;`, naming
        // the column the relation's rows already arrive sorted by. DECLARED and
        // not derived, and the pairing is the point: the TYPE is the authority
        // on WHETHER the producer is ordered (its return type implements
        // `OrderedBy<K>` or it does not, and `mp_source_rels_` refuses the
        // declaration when it does not), while the DECLARATION is the only
        // place that can say WHICH of the relation's columns that order is over
        // — a `(key, val)` row has two and `OrderedBy<u64>` names neither.
        // Empty = the source declares no order, and an `order by` over it keeps
        // its Sort node.
        std::string ord_col;
        // #322 (ADR 0026 F8) — `unique <rel> = <col>;`: a column whose value is
        // a key of the relation (at most one row per value), as the source
        // states it. One column per line, several lines allowed; de-duplicated
        // (collect runs in several phases).
        std::vector<std::string> uniq_cols;
        // #726 — `distinct <rel>.<col> = <fn>;`: the number of distinct values
        // of a column, reported by a fn of the source (`fn(&Self) -> u64`), for
        // the join cost model's selectivity. (column, fn) pairs.
        std::vector<std::pair<std::string, std::string>> ndv;
        // ADR 0048 R9.3 — `agg <rel>.<col> count = <fn> [exact];`: a fn of the
        // source counting the rows with `col == k` whose ORDER column lies in
        // [lo, hi]. (column, fn) pairs; `exact` is accepted and carries nothing.
        std::vector<std::pair<std::string, std::string>> aggs;
        // ADR 0048 R11.3 — `estimate <rel>(c1, …, cD) = <fn>;`: a fn of the
        // source, `fn(&Self, lo1, hi1, …, loD, hiD) -> (u64, u64, u64)`, giving
        // (lo, point, hi) for the rows in an inclusive box. At most one per rel.
        std::vector<std::string> est_cols;
        std::string est_fn;
        std::vector<TraitRelCol> cols;
    };
    std::unordered_map<std::string, std::vector<SourceRelBind>> source_impls_;
    // Structs under #[derive_rel_source] (module pre-scan): their source impls
    // are emitted a metaprog round after the deem sites over them are first
    // seen, so such a site waits (note_pending_) instead of failing.
    std::unordered_set<std::string> derive_rel_structs_;
    bool          builtin_sources_seeded_ = false;
    void          seed_builtin_source_impls();
    // Does this source type TEXT (reference dropped) carry a source impl? A generic impl answers for
    // its instantiations. The facts themselves are the source_rels records (mp_source_rels_).
    bool          has_source_impl_(const std::string& ptype_stripped) const;
    // ADR 0024 S4 — does this producer STREAM? True when its return type
    // implements `Iterator<Item>`, false when it hands back a container.
    //
    // The source is not asked. Making streaming a KEYWORD on the declaration
    // would let it drift — a source could say `stream` and return a `Vec`, and
    // the plan would be built on a claim nothing checks. The return type cannot
    // lie: it is the declaration, and the type system already enforces it. So
    // a source joins the streaming plane by returning an iterator, and that is
    // the whole of the opt-in.
    //
    // ⚠ Membership only: the ITEM type is not matched against the relation's
    // row type. A source returning `Iterator<WrongThing>` is diagnosed by the
    // host compiler on generated code, which is exactly the diagnostic this ADR
    // is trying to abolish — recorded as debt, not overlooked.
    bool          producer_streams_(const std::string& fn_name);
    // ADR 0025 §1 — the BATCH half of the same question, and the exact twin of
    // `producer_streams_`: does the producer's return type implement
    // `BatchStream`? The two are not exclusive as far as this channel is
    // concerned — a batch producer is still "consumable in place" (the `i`
    // flag, ADR 0024 S4), and `b` says only that THE PULL UNIT IS A BATCH, so
    // the consumer pulls with `next_batch()` and runs §1's inner index loop
    // instead of one `next()` per row. Membership only, with the same recorded
    // debt as above: the BATCH type is not matched against the row type here.
    bool          producer_batches_(const std::string& fn_name);
    // The shared half of the two above: does the producer's RETURN TYPE carry
    // an impl of `trait_name`? Written once so the two flags cannot come to
    // disagree about which type they asked about.
    bool          producer_impls_trait_(const std::string& fn_name,
                                        const std::string& trait_name);
    // The producer's declaration: a plain fn, or a generic one's template.
    const SemaFuncInfo* producer_info_(const std::string& fn_name);
    // Does this parameter-type TEXT name something the deem pipeline can bind
    // a source from — a registered mapping, or a type (or type family, by
    // base name) carrying a source impl? The pipeline matches by text, so a
    // `false` here is the signal that the written spelling has to be replaced
    // by the resolved one (see lower_deem_def).
    bool          source_named_by_text_(std::string_view ptype) const;
    bool          type_needs_path_(const std::string& pkg, const std::string& id) const;
    // Is `name` a `deem` PLAN recorded this round whose bindings have not been
    // generated yet? A plan over a container class compiles where that class
    // meets its type arguments — at a factory drain, a round or more after the
    // call to it was first seen. Calls to it are therefore not-yet-resolved,
    // not undefined; the driver reports a plan that never got instantiated.
    bool          pending_deem_plan_(std::string_view name) const;
    // Record that THIS pass could not finish something because its producer
    // runs later in the same fixpoint. `what` is the thing awaited, `who` the
    // producer that owes it; the site comes from the current context. An
    // unsatisfied record is reported by the driver when the fixpoint stops
    // moving — a deferral that cannot name what it waits for can only be a
    // silence followed by a cascade.
    void          note_pending_(std::string kind, std::string what,
                                std::string who);
    size_t        pending_notes_ = 0;   // note_pending_ calls, deduped or not: "did this resolution wait?"
    // Record that plan `callee` was called with an argument of this type —
    // the family the plan must be instantiated against.
    bool          note_deem_plan_inst_(std::string_view callee, TypeRef arg);
    // Shared by the deem! macro path and the `deem` ITEM (ADR 0016): mapping
    // fusion + the native sources' uids over a deem parameter list. Mutates
    // params_text (mapping-type substitution) and raw_text (rule-list
    // prepend); fills enrich. False = error already reported.
    bool          enrich_deem_params(const std::string& callee_label,
                                     std::string& params_text,
                                     std::string& raw_text,
                                     std::string& enrich);
    void          lower_deem_def(writ::TinyMapView node, lir::LProgram& prog, std::string_view name_override = {});
    lir_view::StmtRef lower_nested_deem(writ::TinyMapView node);
    // Block-local deems (collect_nested_fns_): lowered as items of their
    // module by lower_module_items, since a metaprog round stubs the bodies
    // that hold them.
    struct LocalDeem { size_t ast_idx; writ::TinyMapView node; std::string sym; };
    std::vector<LocalDeem> local_deems_;
    // A `deem` item in a block (DEEM_DEF, or the DONE marker the driver
    // leaves on it once its handler ran).
    static bool is_local_deem_(writ::TinyMapView n) {
        namespace la = logos::compiler::ast;
        if (n.is_null()) return false;
        auto cav = n.get(la::CODE.code);
        if (cav.is_null() || !cav.is_value()) return false;
        const int32_t c = cav.as_value<int32_t>();
        if (c != la::DEEM_DEF.code && c != la::FN_MACRO_CALL_ITEM_DONE.code) return false;
        auto kw = n.get(la::REL_KW.code);
        return !kw.is_null() && n.has_key(la::NAME);
    }
    // `#[deem_source(<param> = "<materializer>")]` on a deem item: bind that
    // parameter's rel to the NAMED materializer instead of the one its source
    // impl carries. The seam a capability-directed plan needs — a specialized
    // scan is still the same relation, so everything downstream is unchanged;
    // only which function produces the rows differs. Empty = no override.
    logos::compiler::StrMap<std::string> deem_source_override_;
    // ADR 0059 R5: the hook's last two args, per post-fusion param in order: the param type's uid with its
    // reference dropped (type_doc_uid, fed to g_type_slot_sink, so cfg_slot_type answers it; 0 = did not
    // resolve), and its #[deem_source] fn as `pkg::name` ("" = none). Built per param, emitted and
    // cleared by emit_token_macro_item_site.
    std::string deem_param_uids_, deem_param_srcs_;
    size_t deem_param_n_ = 0;
    // A deem item's param type nodes by name (lower_deem_def), so note_deem_param_ resolves the written type where
    // it stands (an alias over `typeof(C)` reads its own file); a fused param is erased (its type is rewritten).
    std::unordered_map<std::string, writ::TinyMapView> deem_param_nodes_;
    // `t` with every projection over a CONCRETE self reduced by the impl that answers it (C-OBL), deep:
    // `ClusteredTable<i64, <CtrClass<@hs..> as CtrFamily>::Handle>` -> the handle nominal. One type, one uid.
    TypeRef normalize_concrete_projections_(TypeRef t, int d = 0);
    // The first projection over a concrete self left in `t` (no impl answers it yet), or null.
    static TypeRef first_concrete_projection_(TypeRef t);
    void reset_deem_params_() { deem_param_uids_.clear(); deem_param_srcs_.clear(); deem_param_n_ = 0; }
    void note_deem_param_(const std::string& pname, std::string_view ptype);

    // FUSION PROVENANCE (ADR 0024 S0). `enrich_deem_params` splices every bound
    // mapping's rule bodies AHEAD of the query the user wrote, so an offset in
    // the text handed to the parser does not mean what it appears to mean. Each
    // entry is one prepended segment: its EXCLUSIVE end in the fused text and
    // the mapping it came from. Recorded at the splice, stamped onto the parsed
    // root, cleared per item. Empty = nothing spliced, offsets are the user's.
    std::vector<std::pair<size_t, std::string>> deem_fusion_segs_;

    // Shared tail of the #[token_macro] ITEM path (pack arg blobs, synth the
    // JIT thunk, register the MetacallSiteStage); factored from
    // lower_fn_macro_call_item so lower_mapping_def rides the same seam.
    // nargs selects the 1/2/3-str handler ABI when ir_entry == None.
    void          emit_token_macro_item_site(writ::TinyMapView node,
                                             lir::LProgram& prog,
                                             const SemaFuncInfo* macro_info,
                                             bool rt_is_il, int nargs,
                                             const std::string& resource_name,
                                             const std::string& params_text,
                                             const std::string& raw_text,
                                             IrEntry ir_entry = IrEntry::None,
                                             const std::string& pub_mask = {},
                                             const std::string& rules_text = {});

public:
    // ── AST → Logos source pretty-printer (sema_render.cpp) ──────────
    // Used by `metacall (<expr>)` and `metacall { ... }` to splice arbitrary
    // expressions/blocks into the synthesised JIT thunk source. Stage 2
    // (item-position) is also reused by `--dump-metaprog` to emit
    // metafn-generated AST documents as readable Logos source. Pure walks;
    // do not modify sema state. Public so dump-driver code outside the
    // class can render arbitrary sub-trees.
    std::string render_expr_src(writ::TinyMapView node);
    std::string shared_ref_write_msg(writ::TinyMapView place);
    // The marker an expression form render_expr_src cannot spell renders as. A
    // caller that RE-PARSES what it renders must refuse on it: the comment
    // reparses as nothing, and `(<nothing>).fmt(…)` prints nothing.
    static constexpr const char* kRenderUnsupported = "/* render_expr: unsupported AST code ";
    std::string render_stmt_src(writ::TinyMapView node);
    std::string render_block_src(writ::TinyMapView node);
    std::string render_type_src(writ::TinyMapView node);
    std::string render_pat_src(writ::TinyMapView node);
    std::string render_pat_field_list(writ::TinyMapView node);
    std::string render_item_src(writ::TinyMapView node);
    // BTFL 8b: one container clause line (kind/entry/measure/ops/stream) at
    // `depth` indent levels — recursion handles nested stream blocks.
    std::string render_container_clause_src_(writ::TinyMapView cl, int depth);
    std::string render_col_list_(writ::TinyMapView node);
    std::string rel_col_text_(writ::TinyMapView col, bool field = false);
    std::string rel_col_bad_(const std::vector<TraitRelCol>& cols, const std::string& trait_name,
                             const std::string& rn, const std::string& col);
    std::string render_module_src(writ::TinyMapView node);

    // For the --dump-metaprog driver: temporarily point this checker at a
    // foreign Writ doc so render_*_src can walk it without running full
    // sema. Caller is responsible for keeping the holder alive across
    // render calls. When `dump_syntactic_types_` is set, render_type_src
    // bypasses resolve_type and walks TYPE_REF / GENERIC_INST / PTR_TYPE /
    // etc. structurally — necessary for fresh checkers that have empty
    // type pools (no user struct/alias is registered).
    void set_holder_for_render(writ::MemHolder* h) { holder_ = h; }
    void set_render_syntactic(bool on) { dump_syntactic_types_ = on; }
private:
    // Item-rendering sub-helpers (sema_render.cpp Stage 2).
    std::string render_path_parts_(writ::TinyMapView node);
    std::string render_trait_slot_(writ::TinyMapView node);   // NAME + `.Seg`… (TRAIT_QUAL_SEG)
    std::string render_type_param_src_(writ::TinyMapView node);
    // One element of a `<…>` list at USE position (a type ARGUMENT, not a
    // declared parameter) — the impl-header form `impl Trait<Args> for T`,
    // where the grammar stores `type_arg_list` in the TYPE_PARAMS slot.
    // Handles the non-type shapes `type_or_lt_arg` admits (lifetime,
    // const-arg, quote pack/repeat) and hands real types to render_type_src.
    std::string render_type_arg_src_(writ::TinyMapView node);
    // Syntactic render of one TRAIT_BOUND node (`Copy`, `?Sized`,
    // `Iterator<Item = T>`, `Fn(A) -> R`). A bound is NOT a type —
    // resolve_type rejects the node — so the bounds loop of
    // render_type_param_src_ must never route it through render_type_src.
    std::string render_trait_bound_src_(writ::TinyMapView node);
    std::string render_type_param_list_(writ::TinyMapView node);
    std::string render_param_src_(writ::TinyMapView node);
    std::string render_param_list_(writ::TinyMapView node);
    std::string render_field_def_src_(writ::TinyMapView node);
    std::string render_variant_def_src_(writ::TinyMapView node);
    // `pub ` / `pub(module) ` / "" — §4 visibility prefix of an item decl.
    std::string render_vis_prefix_(writ::TinyMapView node);
    // Syntactic type walk used when dump_syntactic_types_ is on (fresh
    // checker with empty type pool — resolve_type would fail).
    std::string render_type_src_syntactic_(writ::TinyMapView node);
    // Inner Writ literal renderer — used recursively from
    // render_expr_src for WRIT_MAP entries / WRIT_ARRAY elements.
    // Omits the `@` prefix on scalars (grammar's writ_val production
    // doesn't accept `@4` / `@"x"` at this position; outer writ_lit
    // does).
    std::string render_writ_val_inner_(writ::TinyMapView node);
    bool dump_syntactic_types_ = false;

    // Render a CTFE-evaluated value as a Logos source literal. Used by both
    // expression-position and item-position metacall arg-splicing to embed
    // CTFE results into the synthesised JIT thunk source.
    static std::string render_ctfe_lit(const logos::compiler::ctfe::CtfeValue& v);

    // Build a typed pass-through LExpr for a `metacall { … }` site.
    //
    // The block's tail-expr type drives sema, but its lowered LIR cannot be
    // returned as the metacall's pass-through — that LIR references LET/FOR
    // bindings introduced *inside* the block, which are out of scope in the
    // surrounding fn. The metacall splice driver replaces the AST node with
    // a real literal (post-JIT) before final mlir-gen, so this expression is
    // throwaway. We still need it to be syntactically valid because the
    // meta-JIT's own mlir-gen pass runs over the user fn (which is then
    // internalised and DCE'd, but mlir-gen happens first) and would choke on
    // dangling var refs.
    //
    // Concretely: a typed-zero literal of the block's type. If a future
    // Phase-2 transform needs a more semantically precise marker, this is
    // the call site to upgrade to a dedicated LIR opcode (one helper, one
    // mlir-gen case).
    lir::LExprPtr make_metacall_placeholder_expr(TypeRef ty);
    lir::LExprPtr lower_if_expr(writ::TinyMapView node);
    // §6.4: let-chain desugar. Recursively builds nested `if let`/
    // `if` LIR over the seg list, with the ELSE branch duplicated at
    // each fall-through site (matches Rust's classic desugar; user-
    // visible side effects in ELSE are dup'd, which is an accepted
    // limitation of the simple expansion).
    lir::LExprPtr lower_if_let_chain(writ::TinyMapView node);
    lir::LExprPtr lower_closure_expr(writ::TinyMapView node);

    // ── lower_stmt and friends ───────────────────────────────────

    lir_view::StmtRef lower_stmt(writ::TinyMapView stmt);
    lir_view::StmtRef lower_stmt_inner(writ::TinyMapView stmt);
    lir_view::BlockRef lower_block(writ::TinyMapView block);
    lir_view::StmtRef lower_let_pat(writ::TinyMapView node);
    lir_view::StmtRef lower_let_pat_rhs(writ::TinyMapView pat_node, lir::LExprPtr rhs, TypeRef rhs_type);
    bool ast_pattern_has_ref_binder(writ::TinyMapView n);
    std::set<std::string> reported_dup_bindings_;   // E0416 dedup: "line:name"
    // Rust: an identifier binder whose name resolves to a const or a static is
    // a path, not a new variable. A plain one naming a const is a constant
    // pattern, refutable where a binding is required (E0005 at `site`; null
    // where a constant pattern is fine); `mut`/`ref`/`@`, or a static, is
    // E0530. Reported once per line and name.
    const char* const_pat_site_ = nullptr;   // set inside a desugared `for`'s `Some(p)`
    void refuse_const_shadow_(std::string_view name, const char* site, bool plain) {
        const std::string k = name.empty() ? std::string{} : resolve_const_key(name);
        if (k.empty()) return;
        const bool is_static = module_statics_.count(k) != 0;
        if (plain && !is_static && !site) return;
        if (!reported_dup_bindings_.insert(std::format("shadow:{}:{}", node_line_, name)).second) return;
        if (plain && !is_static)
            error(std::format("refutable pattern in {} (E0005): `{}` is interpreted as a constant "
                              "pattern, not a new variable", site, name));
        else
            error(std::format("bindings cannot shadow {} (E0530): `{}`",
                              is_static ? "statics" : "constants", name));
    }
    TypeRef place_deref_scrut_type_;   // the match scrutinee is written `*e`: its type names a slice PLACE, not a reference
    bool unsized_place_scrut_ = false;   // …and `*e` is an unsized place: the value IS its reference
    lir_view::StmtRef refuse_refutable_let(lir::Pattern& probe, lir::LExprPtr rhs, TypeRef rhs_type);
    const char* let_pat_site_ = nullptr;   // E0005 wording: null = `let`; else "`for` loop binding", "function argument", …
    // The body of lower_let_pat once the source EXPRESSION is already lowered:
    // the `let n @ SUB = e` delegation re-enters it with the sub-pattern and a
    // reference to the name it just bound.
    lir_view::StmtRef lower_let_pat_bound(writ::TinyMapView pat_node,
                                          lir::LExprPtr rhs, TypeRef rhs_type);
    lir_view::StmtRef lower_let(writ::TinyMapView node);
    lir_view::StmtRef lower_let_else(writ::TinyMapView node);
    lir_view::StmtRef lower_nested_fn(writ::TinyMapView node);
    lir_view::StmtRef lower_compound_assign(writ::TinyMapView node);
    // The operand judgment of `place op= rhs` at a primitive place `pt` (sema_stmt.cpp).
    void compound_operand_(std::string_view what, std::string_view op, TypeRef pt, lir::LExprPtr& rhs);
    lir_view::StmtRef lower_place_compound_assign(writ::TinyMapView node,
                                           writ::TinyMapView place_node,
                                           const std::string& base_op);
    std::string render_place_node(writ::TinyMapView n);
    lir_view::StmtRef lower_assign(writ::TinyMapView node);
    lir_view::StmtRef lower_let_else_core(lir::LExprPtr scrut, writ::TinyMapView pat_node,
                                          writ::TinyMapView else_node);
    bool pattern_irrefutable(lir_view::PatRef p, TypeRef ty);
    // `name = <node's VALUE>`: lower_assign with the target NAMED by the caller
    // (a parenthesized `(x) = e` arrives as a one-place destructuring assign).
    lir_view::StmtRef lower_assign_to(std::string_view name, writ::TinyMapView node);
    lir_view::StmtRef lower_return(writ::TinyMapView node);
    // ADR 0030 S2: the one return judgment, shared by `return e;` and tails.
    lir::LExprPtr lower_return_operand_(writ::TinyMapView vnode);
    // `bind_temps`: pre-bind the value past the statement's temporaries
    // (pending_ret_bind_) — only where the return IS a statement that
    // lower_stmt wraps; a tail-match arm's return is not.
    lir_view::StmtRef finish_return_(lir::LExprPtr val, writ::TinyMapView vnode,
                                     bool bind_temps = true);
    lir::Pattern build_pattern(writ::TinyMapView pnode, TypeRef scrut_type);
    // Internal: build_pattern's body without eager mirror emit. Recurses via
    // build_pattern (so sub-patterns get their own eager emit).
    lir::Pattern build_pattern_impl(writ::TinyMapView pnode, TypeRef scrut_type);
    // RFC 2005 default binding modes: THE ONE PREDICATE FOR "what does a
    // non-reference pattern door see". Collapses the scrutinee's whole
    // &/&mut chain to a SINGLE layer (shared unless every layer is `&mut`).
    // See src/compiler/PROBES.md, round 2026-09-05b.
    TypeRef pat_scrut_one_layer(TypeRef scrut_type);
    TypeRef pat_scrut_scalar_core(TypeRef scrut_type);
    // build_pattern_impl sub-handlers, factored out of its pc-keyed dispatch.
    // Each lowers one pattern kind; depends only on pnode/scrut_type/members
    // (recurses via build_pattern), no state shared across branches.
    void resolve_self_enum_in_pattern(std::string& pename, const std::string& pvname);
    lir::Pattern build_pattern_variant(writ::TinyMapView pnode, TypeRef scrut_type);
    TypeRef check_struct_pat_scrut_(TypeRef scrut_type, const std::string& sname, const SemaStructInfo* sinfo);
    lir::Pattern build_pattern_variant_data(writ::TinyMapView pnode, TypeRef scrut_type);
    lir::Pattern build_pattern_bytes(writ::TinyMapView pnode, TypeRef scrut_type);
    lir::Pattern build_pattern_or(writ::TinyMapView pnode, TypeRef scrut_type);
    // Helper for inline PatWild construction with eager mirror emit.
    lir::Pattern make_pat_wild(std::string_view name, bool is_mut = false);
    bool let_annot_names_lifetime_ = false;   // lower_let: the written annotation names a lifetime
    // ADR 0053 R8b (N12), read by a closure's capture scan: a `let` value that a written
    // reference type reborrows (`*r`), and the operands a comparison operator autorefs.
    std::unordered_set<const uint8_t*> reborrow_let_values_, autoref_operands_;
    // If pnode is a Writ scalar pattern (PAT_WRIT_NULL/BOOL/INT), returns a
    // bool-typed guard call that evaluates the pattern against `scrut_var`
    // (which must be an AnyVal).  Returns nullptr otherwise.
    struct WritPatBinding {
        std::string name;        // user-visible binding name in arm body
        std::string av_var;      // AnyVal local holding the value
    };
    lir::LExprPtr build_writ_pat_guard(writ::TinyMapView pnode,
                                         const std::string& scrut_var,
                                         TypeRef scrut_type,
                                         const std::string& base_var,
                                         std::vector<lir_view::StmtRef>& out_stmts,
                                         std::vector<WritPatBinding>& out_bindings);
    // Returns the "inner" (ref-stripped) view type if `t` is Writ,
    // WritView<'_>, or WritStatic (possibly behind &/&mut). nullptr otherwise.
    TypeRef writ_view_inner(TypeRef t) const {
        TypeRef tr(t);
        if (!tr) return nullptr;
        TypeRef inner = tr;
        if (tr.kind() == LogosType::Kind::Ref ||
            tr.kind() == LogosType::Kind::MutRef)
            inner = tr.pointee();
        if (!inner) return nullptr;
        if ((inner.kind() == LogosType::Kind::Struct ||
             inner.kind() == LogosType::Kind::ZonedStruct) &&
            (inner.struct_name() == "Writ" ||
             inner.struct_name() == "WritView" ||
             inner.struct_name() == "WritStatic" ||
             type_is_lang_item(inner, "rc")))   // writ runtime container Rc<Writ>
            return inner;
        return nullptr;
    }
    // True while lowering match arms where Writ scalar patterns are
    // explicitly handled by the caller (desugared to guard). Outside this
    // context, PAT_WRIT_* in build_pattern is a diagnostic.
    bool in_match_writ_ctx_ = false;
    // The default binding mode of the scrutinee a PAT_VARIANT_DATA door is built
    // for (build_pattern_impl peels one layer before handing it the type, so the
    // door cannot see it): the tuple-struct door `TS(a, b)` under `match &t`
    // binds `&T` like every other container door.
    struct DbmCtx { bool ref = false; bool mut_ = false; };
    DbmCtx variant_data_dbm_;
    // K4: recursive AST-level exhaustiveness for nested enum-payload patterns.
    // The LIR-level check skips guarded arms, so a desugared nested match
    // (`Some(Some(v))` / `Some(None)` / `None`) looks non-exhaustive. This
    // verifies coverage on the original AST patterns, descending into each
    // variant's single payload. `pats` are the unguarded arm LHS nodes.
    // `decided` (optional) is set when a `false` is a PROOF of a missing case
    // (every column enumerable), not merely "not proven".
    bool ast_patterns_exhaustive(std::vector<writ::TinyMapView> pats, TypeRef ty,
                                 bool* decided = nullptr,
                                 std::vector<std::string>* top_missing = nullptr);
    // E0004 for a tuple / struct scrutinee the pattern matrix proves uncovered.
    bool check_exhaustive_(std::vector<writ::TinyMapView> pats, TypeRef scrut_type, bool& decided);
    bool let_pattern_irrefutable_(writ::TinyMapView pat, lir_view::PatRef probe, TypeRef ty);
    // P4-pm-12: names from `mut x` patterns (`match scrut { mut z =>
    // … }`). PatWild's LIR mirror doesn't carry the mut flag, so
    // build_pattern_impl appends to this side-channel and
    // bind_pattern_ref re-defines the binding as mutable.
    logos::compiler::StrSet* current_pat_mut_names_ = nullptr;
    bool pat_mut_name(std::string_view n) const {  // written `mut n` (by value) in the current pattern
        return current_pat_mut_names_ && current_pat_mut_names_->count(std::string(n)) != 0;
    }
    // P4-pm-01 (refutable inner): synthesized `binding == value`
    // predicates collected from refutable sub-patterns inside variant
    // payloads (`E::Foo { f: 1 }`, `Option::Some(2)`). Each entry is a
    // ready-to-AND-combine boolean expression that uses the synth
    // binding name `build_pattern` chose for that payload slot. Match
    // arm builder consumes the list, AND-combines into the arm's guard.

    // Temporary-scope drop (Rust temporary scope = end of statement). When a
    // DROPPABLE rvalue is auto-ref'd as a `&self`/`&mut self` method receiver
    // (`W::mk(…).get()`), the materialized temporary must live to the end of the
    // enclosing statement and then drop. lower_stmt installs this collector; the
    // auto-ref site hoists such a temp into it (name, type, value); lower_stmt
    // then wraps the statement in an SBlock with those hoisted `let`s prepended,
    // so the block's scope-exit drop runs the destructors (no explicit drop
    // emission — reuses the normal scope-drop machinery). nullptr ⇒ not in a
    // statement context (or nested expr already inside one). Save/restore across
    // lower_stmt recursion.
    // (name, type, value, is_mut) — is_mut=true when the hoisted receiver temp
    // is auto-ref'd `&mut self` (so the emitted `let` must be `let mut`, else a
    // `&mut self` method call on a temporary — `iter_copied(..).find(..)` —
    // fails borrow-check: "cannot borrow '__rtmp' as mutable").
    std::vector<std::tuple<std::string, TypeRef, lir::LExprPtr, bool>>* cur_stmt_temp_hoist_ = nullptr;
    // The scope_ frame index the active temp collector belongs to. Every hoisted
    // temp is ALSO define()'d into this frame (a real scope-tracked local), so an
    // early exit inside the same statement/expression (`if b && make().m() {
    // return; }`, `b && return x`) drops it via collect_all_drops /
    // collect_drops_to_loop — the wrap's fall-through drops are unreachable past
    // a terminator. SIZE_MAX ⇒ no collector installed.
    size_t cur_stmt_temp_hoist_frame_ = SIZE_MAX;
    // The innermost STATEMENT's collector and frame — not a lazily evaluated
    // sub-scope's (lower_expr_temp_scoped). An extended temporary made inside
    // such a sub-scope (the arm of `let k = if c { &T {..}.f } else { .. };`)
    // is declared here, uninitialised, and assigned where it is built: the arm
    // runs conditionally, the declaration's runtime drop flag decides the drop.
    std::vector<std::tuple<std::string, TypeRef, lir::LExprPtr, bool>>* stmt_ext_hoist_ = nullptr;
    size_t stmt_ext_hoist_frame_ = SIZE_MAX;
    // Declare an extended temporary `nm` in the statement's collector when the
    // current collector is a sub-scope's; false when it is the statement's own.
    bool route_ext_temp_(const std::string& nm, TypeRef rt) {
        if (!stmt_ext_hoist_ || stmt_ext_hoist_ == cur_stmt_temp_hoist_) return false;
        stmt_ext_hoist_->push_back({nm, rt, nullptr, true});
        if (stmt_ext_hoist_frame_ < scope_.size()) {
            auto& fr = scope_[stmt_ext_hoist_frame_];
            if (!fr.vars.count(nm)) fr.var_order.push_back(nm);
            fr.vars[nm] = {rt, true, next_slot_++};
        }
        decl_uninit_vars_.insert(nm);
        // Assigned only on the arm that builds it: a drop flag, clear until then.
        (void)cond_move_flag_for(nm, /*initially_live=*/false);
        return true;
    }
    // `flag = true` after a routed extended temporary's assignment.
    void arm_ext_temp_flag_(const std::string& nm, std::vector<lir_view::StmtRef>& out) {
        for (size_t fi = scope_.size(); fi-- > 0; ) {
            if (auto it = scope_[fi].cond_move_flags.find(nm); it != scope_[fi].cond_move_flags.end()) {
                lir::SAssign fa; fa.name = it->second;
                fa.value = builder().lit_bool(true, prim(LogosType::Kind::Bool));
                out.push_back(make_stmt_emit(node_line_, std::move(fa)));
                return;
            }
            if (scope_[fi].vars.count(nm)) return;
        }
    }
    // Hoist a fresh droppable rvalue into the active statement/expression
    // temp-scope: appends (name,type,value,is_mut) to the collector, defines the
    // synth local in the collector's frame, and returns a VarRef to it. The
    // caller substitutes the VarRef for the rvalue; the installer emits the
    // `let`s and the scope drops.
    lir::LExprPtr hoist_stmt_temp(lir::LExprPtr v, bool is_mut);
    void spill_before_hoist(lir::LExprPtr& e, size_t mark);
    lir::LExprPtr lower_field_read_impl(writ::TinyMapView node);
    lir_view::StmtRef pending_field_base_init_;   // lower_field_read: `__rtmp = base` for an in-place Copy-field temporary
    // hoist_block_temp, routed (route_ext_temp_): the extended temporary's
    // assignment, emitted by the extending borrow around the finished borrow —
    // `{ __lit_temp = W {..}; &__lit_temp.y }` keeps the operand a PLACE.
    std::vector<lir_view::StmtRef> pending_ext_init_;
    // lower_deref returned its operand as the UNSIZED place (`*r`, r: &dyn /
    // Box<dyn> / &[T]); read and cleared by the enclosing deref (E0614).
    bool deref_yielded_unsized_ = false;
    // lower_field_read_impl projected a custom DST's `dyn` tail: the value is
    // already the `&dyn` of the place, so the enclosing `&` takes it as is.
    bool dyn_tail_projected_ = false;
    std::string unsized_place_name_(TypeRef t) {
        std::string s = type_str(t);
        return s.starts_with("&") ? s.substr(1) : s;
    }
    lir::LExprPtr wrap_ext_init_(std::vector<lir_view::StmtRef> init, lir::LExprPtr r) {
        if (init.empty() || !r) return r;
        TypeRef t = expr_type(r);
        return builder().block_expr(lir_mirror_block(*cur_prog_, init), std::move(r), t);
    }
    // Implicit auto-ref of an operand: a fresh droppable rvalue is owned by the
    // temp scope and initialised where it is evaluated (see PROBES.md 2026-09-14o).
    lir::LExprPtr autoref_operand(lir::LExprPtr v, bool is_mut, TypeRef ref_type,
                                  lir_schema::expr::BorrowOrigin origin);
    void register_stmt_temp(const std::string& nm, TypeRef rt, lir::LExprPtr v, bool is_mut);
    // Rust temporary LIFETIME EXTENSION (destructors.md,
    // r[destructors.scope.lifetime-extension.exprs]). Borrow nodes that sit in
    // an extending position of a `let` initializer — operand of a borrow, of a
    // cast / array / braced-struct / tuple, an enum-variant ctor argument, a
    // block or branch tail — bind temporaries that must outlive the STATEMENT,
    // so they keep the plain addr_of_temp frame slot instead of taking the
    // statement-scope hoist. Keyed by AST node pointer, which is stable and
    // position-determined; the set only ever grows. `CALL` arguments are
    // deliberately NOT extending (Rust excludes them) — that is the leak the
    // hoist exists to fix.
    std::unordered_set<const void*> extending_borrow_nodes_;
    void mark_extending_borrows(writ::TinyMapView e, bool place = false);
    bool ctor_call_node_(writ::TinyMapView call);
    // A fresh move-type rvalue in a PLACE-BASE position (index / tuple-index / field
    // receiver, the `[T; N].len()` receiver) owns its temporary for the statement; when
    // that place chain is the operand of an EXTENDING borrow the owner is the enclosing
    // BLOCK instead (Rust r[destructors.scope.lifetime-extension.exprs]).
    bool ext_borrow_place_ctx_ = false;   // an extending borrow's PLACE operand chain is being lowered
    lir::LExprPtr hoist_block_temp(lir::LExprPtr v, bool is_mut);
    lir::LExprPtr autoref_block_temp(lir::LExprPtr v, bool is_mut, TypeRef ref_type,
                                     lir_schema::expr::BorrowOrigin origin);
    // Lower a LAZILY- or REPEATEDLY-evaluated subexpression (a `&&`/`||` RHS, a
    // while-loop condition, a while-let scrutinee, an if-expression branch, an
    // expression-bodied closure) in its OWN temporary scope: droppable rvalue
    // receivers materialized inside it are bound + dropped WITHIN the resulting
    // expression (a block-expr), not hoisted to the enclosing statement — the
    // statement-level hoist would evaluate them EAGERLY (and, for a loop
    // condition, exactly ONCE — an infinite-loop miscompile). Returns the plain
    // lowered expression when no temps were materialized.
    lir::LExprPtr lower_expr_temp_scoped(writ::TinyMapView node);
    // Emit `return <val>` with the FULL scope unwind, mirroring lower_block's
    // Return-statement handling (bind the value FIRST — it may read/move locals
    // the drops release — then collect_all_drops, then the terminator). For use
    // by desugars that synthesize early returns in EXPRESSION position (`?`),
    // which lower_block's statement-level drop insertion never sees.
    std::vector<lir_view::StmtRef> make_return_with_drops(lir::LExprPtr val);
    // #122 — APPEND A LOWERED STATEMENT WITH THE SCOPE UNWIND ITS TERMINATOR
    // NEEDS. `lower_block` did this inline, so it was the ONLY block builder
    // that unwound: every block lowered in EXPRESSION position (an if-expr /
    // if-let-expr branch, a match-expr block arm, a bare block-expr, an
    // `unsafe {}` at expression position) appended `lower_stmt(s)` raw, and a
    // `return` / `break` / `continue` reached through one of them ran ZERO
    // destructors — a leak of every live local, measured at
    // `let k = if c { 10 } else { return -1; };` with two untouched droppable
    // locals (2 created, 0 dropped). Every such site now routes here.
    // Return  ⇒ bind the value FIRST (it may read locals the drops release),
    //           then collect_all_drops (innermost frame outward, stopping at a
    //           closure boundary), then the terminator.
    // Break/  ⇒ collect_drops_to_loop: every frame down to AND INCLUDING the
    // Continue   loop body, since the loop edge bypasses the body's end drops.
    // Anything else is appended unchanged, so a block with no terminator is
    // byte-identical to the pre-#122 shape.
    void push_stmt_with_unwind(std::vector<lir_view::StmtRef>& out,
                               lir_view::StmtRef lowered);
    // #122 — HOW a lowered EXPRESSION arm diverges, mirroring the statement
    // form's `branch_div_kind` in lower_if: 0 = reaches the merge, 1 = leaves
    // the function by `return`, 2 = leaves by the LOOP EDGE (`break` /
    // `continue`). The distinction is the whole point: a `return` arm's moves
    // are settled at its own unwind and it never reaches the enclosing frame's
    // scope-exit drops, but a `break`/`continue` arm DOES reach them — via the
    // loop edge — so it is a reaching path for drop-flag elaboration.
    // lower_if_expr / lower_match_expr classified BOTH as "diverging" (both
    // type as Never) and dropped them from `reaching`; with one arm left,
    // `elaborate_cond_moves` bailed at `reaching.size() < 2` and the union
    // merge's static suppression LEAKED the value on the break path
    // (`loop { let k = if c { x } else { break; }; … }`, 1 created 0 dropped).
    int expr_arm_div_kind(const lir::LExprPtr& v) const;
    // Set by lower_return when its value lowering hoisted statement-temporaries:
    // the value must be pre-bound to this local so lower_stmt can emit
    // `let __t…; let __rv = <value>; drop __t…; return __rv;` — the temp drops
    // must run BEFORE the `return` terminator, else they are dead code past it
    // and the temporaries leak. {name, type, value-expr}. Reset each lower_stmt.
    std::optional<std::tuple<std::string, TypeRef, lir::LExprPtr>> pending_ret_bind_;
    bool is_hoistable_temp_rvalue(lir_view::ExprRef e);
    // Auto-ref a method receiver to `&self`/`&mut self`. When `recv` is a fresh
    // DROPPABLE rvalue and a statement temp-scope is active, hoist it to a named
    // local (so its scope-exit drop runs at end of statement — Rust temporary
    // scope) and borrow that; otherwise spill via addr_of_temp as before.
    lir::LExprPtr materialize_recv_ref(lir::LExprPtr recv, bool is_mut, TypeRef ref_type,
                                       lir_schema::expr::BorrowOrigin origin);

    // Phase 2b: emit a generic-aware `recv.deref()` (or deref_mut) step. If
    // recv's type implements Deref/DerefMut — INCLUDING a generic impl like
    // Box/Rc/Arc whose `deref` is not a concrete symbol at sema time (so
    // find_func_by_base_and_signature can't see it) — emit the deref method
    // call via method_call_v (mono monomorphizes it, exactly like an explicit
    // `x.deref()`), and return the dereferenced Target place. nullopt when the
    // receiver type implements no Deref. The concrete Target is computed by
    // substituting the Deref impl's target pattern against recv's type.
    // `degraded` (optional): set TRUE when a `want_mut` step found only a
    // `Deref` impl and took the SHARED step — the caller in a mutable-use
    // position refuses (E0594/E0596); every other caller may ignore it.
    TypeRef builtin_deref(TypeRef t, bool explicit_ = false) const;
    lir::LExprPtr box_place_(lir::LExprPtr b, bool mut);
    lir::LExprPtr box_reborrow_(lir::LExprPtr b, bool mut);
    TypeRef place_ref_(TypeRef t, bool mut);
    std::optional<lir::LExprPtr> emit_generic_deref_step(lir::LExprPtr recv, bool want_mut,
                                                         bool* degraded = nullptr);
    std::optional<lir::LExprPtr> emit_generic_deref_call(lir::LExprPtr recv, bool want_mut,
                                                         bool* degraded = nullptr);
    TypeRef impl_deref_target_(const SemaImplInfo& impl, TypeRef rt);
    TypeRef deref_target_of_(TypeRef t);
    TypeRef fat_ref_pointee_(TypeRef t);
    TypeRef fat_pointee_any_(TypeRef t);
    std::optional<lir::LExprPtr> bound_deref_call_(lir::LExprPtr recv, TypeRef rt, bool want_mut, bool* degraded);
    std::optional<lir::LExprPtr> deref_step_call_(lir::LExprPtr recv, TypeRef rt, TypeRef target, bool want_mut,
                                                  const char* tr);
    // A mutable-use position refusing a `Deref`-only step (rustc E0594/E0596).
    void refuse_deref_only(TypeRef t);
    void raw_deref_needs_unsafe_(TypeRef t, bool mut_use);
    // The place-projection nodes that carry a mutable-use position down to
    // their base (parens unwrapped): DEREF / FIELD_READ / INDEX_READ / TUPLE_INDEX.
    bool is_place_node(writ::TinyMapView n) noexcept;
    // Lower `n` as a PLACE in a mutable-use position: arms `mut_place_ctx_`
    // for a place node, lowers, and leaves the context cleared.
    lir::LExprPtr lower_mut_place(writ::TinyMapView n);
    lir::LExprPtr lower_shared_place(writ::TinyMapView n);
    lir::LExprPtr dst_prefix_field_(lir::LExprPtr r, TypeRef rt, std::string_view f,
                                    const SemaStructInfo* ssi = nullptr, SemaSubst subst = {});
    // A place chain (`a.b[i].c`, `*p`) that goes through an INDEX anywhere.
    bool place_chain_has_index_(writ::TinyMapView n);
    bool place_chain_over_var_(writ::TinyMapView n);
    bool place_chain_over_call_(writ::TinyMapView n);
    void index_operand_(lir::LExprPtr& idx, TypeRef want);
    void raw_len_arg_(lir::LExprPtr& len, std::string_view fn);
    TypeRef lit_select_by_trait_(const std::string& trait, TypeRef shape = nullptr, bool* generic = nullptr);
    TypeRef lit_obligation_pick_(const std::string& trait_id, TypeRef self, std::vector<TypeRef> args, size_t k);
    bool lit_each_assignment_(TypeRef self, const std::vector<TypeRef>& args,
                              const std::function<bool(TypeRef, const std::vector<TypeRef>&)>& fn);
    bool lit_joint_pick_(const std::string& trait_id, TypeRef self, std::vector<TypeRef> args);
    TraitBound lit_bound_of_(const SemaTraitInfo& ti, std::vector<TypeRef> args = {});
    TypeRef lit_operand_select_(const SemaTraitInfo& ti, TypeRef self, lir::LExprPtr& e, bool* open = nullptr);
    lir::LExprPtr lit_operator_deferred_(const SemaTraitInfo& ti, std::string_view method, TypeRef self,
                                         lir::LExprPtr& rhs, const std::function<lir::LExprPtr()>& recv);
    // A deferred operator `self: trait<rhs>`, judged once rhs (and an open Self) is solved; `var` (`?iN`) its
    // result, the selected impl's `Output`.
    struct LitOpProjection {
        std::string var, trait, method, trait_name, ctx, file; TypeRef self, rhs;
        decltype(node_line_) line; int64_t span;
        std::string op;    // an operator over an open `Output` (lit_operator_open_self_): `+`, `==`, `+=`
        size_t arity = 1;  // the trait's parameters (PartialOrd takes none)
    };
    std::vector<LitOpProjection> lit_op_projs_;
    bool lit_projecting_ = false;
    void lit_project_ops_();
    bool lit_open_output_(TypeRef t);
    lir::LExprPtr lit_operator_open_self_(std::string_view op, lir::LExprPtr& lhs, lir::LExprPtr& rhs,
                                          lir::LExprPtr recv = nullptr);
    bool lit_judge_open_self_(const LitOpProjection& p, TypeRef self, TypeRef r, TypeRef& out);
    lir::LExprPtr lit_trait_item_call_(const SemaTraitInfo& ti, const SemaTraitMethodInfo& tm, TypeRef self,
                                       std::vector<lir::LExprPtr>& args, const std::string& sym,
                                       std::vector<TypeRef>* targs_out = nullptr,
                                       const std::function<lir::LExprPtr()>* recv = nullptr);
    lir::LExprPtr lit_method_select_(const std::vector<const SemaFuncInfo*>& tied, std::vector<lir::LExprPtr>& args,
                                     const std::function<lir::LExprPtr()>& adjust);
    bool lit_fits_(TypeRef s, TypeRef a, int d = 0);
    TypeRef lit_float_default_(TypeRef t, int d = 0);
    void lit_take_float_(lir::LExprPtr& e, TypeRef to);
    void lit_select_for_dyn_(lir::LExprPtr& e, TypeRef expected);
    bool lit_select_for_method_(lir::LExprPtr& recv, std::string_view name);
    // Set by lit_select_for_method_: the trait whose method a numeric VARIABLE receiver takes
    // while several types of its class answer (`let x = 63; x.t()`); the choice waits for the variable.
    const SemaTraitInfo* lit_method_trait_ = nullptr;
    TypeRef deref_target_type_(TypeRef t);
    // ADR 0030 S8 row 4 — THE method probe (rustc's): receiver steps by
    // value, `&`, `&mut`, then one deref (reference, Box / user Deref, array
    // unsize); at a step inherent before trait. A step's candidates are the
    // methods declared on its type (methods_of_, ADR 0030 S9b row 2).
    // `autoref`: 0 by value, 1 `&`, 2 `&mut` — never a raw pointer. `tied`: every candidate of the best
    // rank — overloads by argument type are select_overload's, not the probe's.
    // `via_arm`: no impl candidate — step `derefs` is answered by another arm:
    // a trait object's own method (a vtable slot, try_method_on_dyn; `dyn_mut`
    // its self is `&mut`), or a type parameter / projection (its bounds).
    struct ProbePick { const SemaFuncInfo* fi = nullptr; int derefs = 0; int autoref = 0; std::string key;
                       std::vector<const SemaFuncInfo*> tied; bool via_arm = false; bool dyn_mut = false;
                       TypeRef bound_self; };   // ADR 0057 D4: a bound's method at its declared receiver type: the parameter
    ProbePick probe_method_(TypeRef recv_t, std::string_view name);
    static bool probe_reborrows_(int derefs, int autoref, LogosType::Kind rk) noexcept;
    bool type_param_bounds_viable_(const SemaFuncInfo& fi, const SemaSubst& binds, int* bound_count);
    const SemaFuncInfo* resolve_trait_item_(std::string_view trait, TypeRef self, std::string_view name,
                                            std::string* key_out = nullptr,
                                            const std::vector<TypeRef>& trait_args = {});
    // An operator over a non-primitive operand as its lang trait's method
    // (sema_expr.cpp); null when no impl answers. `rhs` null for a unary one.
    lir::LExprPtr lower_op_by_trait_(const logos::compiler::OpLangItem& oi, lir::LExprPtr& lhs, lir::LExprPtr* rhs);
    void reborrow_fat_place_(lir::LExprPtr& recv, bool m);
    lir::LExprPtr method_call_resolved_(lir::EMethodCall mc, TypeRef ret);
    lir::LExprPtr method_call_named_(lir::LExprPtr recv, std::string method,
                                     std::vector<lir::LExprPtr> args, int vtable_index, TypeRef ret);
    std::string last_call_sym_;   // the symbol the builder emitted last (probe census)
    // Symbols of the methods whose self is a raw pointer (autoref never reaches one).
    bool raw_self_symbol_(std::string_view sym);
    std::unordered_set<std::string> raw_self_index_;
    size_t raw_self_index_n_ = SIZE_MAX;
    // The fn or method whose LINK symbol is `sym` (a method's registry key is neither its symbol nor
    // its link symbol, so find_func_by_symbol misses it); an archive's not yet read is not indexed.
    const SemaFuncInfo* own_fn_by_symbol_(std::string_view sym);
    lir::LExprPtr frozen_closure_literal_(std::string_view sym, TypeRef t);
    std::unordered_map<std::string, std::pair<bool, std::string>> own_symbol_index_;   // (generic, key)
    size_t own_symbol_index_n_ = SIZE_MAX;

    void bind_pattern(const lir::Pattern& pat,
                      TypeRef scrut_type = nullptr);
    void bind_pattern_ref(lir_view::PatRef pr, TypeRef scrut_type);
    lir_view::StmtRef lower_if(writ::TinyMapView node);
    lir_view::StmtRef lower_loop(writ::TinyMapView node);
    lir_view::StmtRef lower_place_assign(writ::TinyMapView node);
    lir_view::StmtRef lower_place_assign_(writ::TinyMapView node, writ::TinyMapView place_node,
                                          writ::TinyMapView val_node, bool box_content);
    lir_view::StmtRef lower_deref_write_(writ::TinyMapView ptr_node, writ::TinyMapView val_node);
    std::optional<bool> old_value_live_through_indirection_(lir_view::ExprRef place);
    std::optional<lir_view::StmtRef> lower_ptr_write_intrinsic_(lir_view::ExprRef e);
    bool place_write_supported(writ::TinyMapView place);
    bool check_place_writable(writ::TinyMapView place);
    TypeRef resolve_place_type(writ::TinyMapView place);
    std::optional<lir_view::StmtRef> try_index_mut_assign(
        const std::string& arr_name, TypeRef arr_type,
        writ::TinyMapView idx_node, writ::TinyMapView val_node);
    // ADR 0011 — schema field WRITE: `p.field = v` ⇒ `(&mut* p.m).set(KEY, WAny::from(v))`.
    std::optional<lir_view::StmtRef> try_schema_field_write(
        const std::string& recv_name, const std::string& field_name,
        writ::TinyMapView val_node);
    bool place_recv_is_simple(writ::TinyMapView recv);
    bool place_field_base_ok(writ::TinyMapView recv);
    writ::TinyMapView unwrap_paren_node(writ::TinyMapView n);
    void modifier_under_ref_scrutinee(std::string_view name, TypeRef scrut_type, bool known_ref = false);  // Rust 2024 sentence
    // ADR 0030 S3.4b: THE match lowering (see sema_stmt.cpp). `form` is where
    // the match stands; lower_match / lower_match_expr are its two carriers.
    enum class MatchForm : uint8_t { Stmt, Tail, Value };
    struct MatchCoreArm {
        lir::Pattern                   pat;
        std::optional<lir::LExprPtr>   guard;
        lir::LExprPtr                  value = {};
        uint32_t                       line = 0;   // the arm's source line
    };
    struct MatchCore {
        lir::LExprPtr                  scrut = {};
        std::vector<MatchCoreArm>      arms;
        TypeRef                        result_type = nullptr;
        std::vector<lir_view::StmtRef> hoists;         // the Writ view / root / base lets
        bool                           temp_scrut_hoisted = false;  // the carrier `let` below
        bool                           temp_scope_open = false;     // scope left open for the carrier / scrutinee temps
        std::string                    temp_scrut_var;
        lir_view::StmtRef              temp_scrut_let;
        std::vector<lir_view::StmtRef> scrut_temp_lets;  // an if-let's scrutinee temporaries
        lir_view::StmtRef              schema_stmt;    // ADR 0011 desugar took the match
        bool                           refused = false;
    };
    MatchCore lower_match_core(writ::TinyMapView node, MatchForm form);
    // Rust 2024: an `if let` / let chain's scrutinee temporaries and bindings
    // drop BEFORE its else block, and live through the then block. Each such
    // match records the frame that holds its scrutinee temporaries, keyed by
    // the ELSE subtree its fall-through sites share (a let chain lowers ELSE at
    // every site). let_else_drops_ leaves every frame from the innermost down
    // to the chain's outermost one: their drops, and the locals marked moved
    // on this path.
    struct LetElseScope { const void* else_node; size_t frame; };
    std::vector<LetElseScope> let_else_scopes_;
    std::vector<lir_view::StmtRef> let_else_drops_(const void* else_node);
    lir_view::StmtRef lower_match(writ::TinyMapView node);
    // ADR 0011 — desugar a `match` over a `schema enum` into an if-chain on the
    // pointee's schema_type_code. Assumes scrut_type is a schema-enum view.
    lir_view::StmtRef lower_schema_enum_match(writ::TinyMapView node,
                                              lir::LExprPtr scrut, TypeRef scrut_type);
    lir::LExprPtr lower_match_expr(writ::TinyMapView node);
    lir::LExprPtr match_expr_of_(MatchCore& mc);
    // G156-2: mark a by-value move-type match scrutinee (var or place) moved
    // when THIS arm's pattern binds+moves out of it (whole-binding / struct /
    // tuple / variant payload). Called PER ARM, inside the arm's own move
    // state, by the statement and expression match paths (so an arm that binds
    // nothing leaves the scrutinee a flagged drop — the `_ => {}` arm over an
    // unmatched payload used to leak it) and once by let-else for its pattern.
    // `variant_exact`: this arm is the ONLY way the scrutinee's tag can be the
    // pattern's variant (no guard, no earlier arm that could match it), so a
    // payload field moved here is moved exactly when the tag says so: marked as
    // the path `<scrut>.#<disc>.<i>` and appended to `exact_variant_moves_`,
    // which the caller makes STATIC over every arm (the enum's drop glue skips
    // that field only under that tag; under any other tag the skip is vacuous).
    void mark_match_scrutinee_moved(const lir::LExprPtr& scrut, TypeRef scrut_type,
                                    lir_view::PatRef pat, bool variant_exact = false);
    std::vector<std::string> exact_variant_moves_;
    // Could an arm with pattern `p` match the variant `disc`? (conservative: any
    // pattern that is not a variant pattern of ANOTHER variant may.)
    static bool arm_may_match_variant(lir_view::PatRef p, int64_t disc);
    // Does `pat`, matched against a value of type `ty`, bind a MOVE-TYPE part
    // of it BY VALUE (mode 0, a real name)? Read off the LIR pattern — the one
    // place the binding modes live — never re-derived from the AST: the AST
    // re-derivation this replaces missed the shorthand `ref` field, the nested
    // variant under a tuple, and the nested variant payload itself.
    bool pattern_moves_out(lir_view::PatRef pat, TypeRef ty);
    // G156-1: mangle an impl's concrete trait type-args into a `$G<n>$<a1>$…`
    // suffix appended to a trait name in a qualified method base
    // (`X__Trait$G1$u64__m`). Uses the `$G` generic-marker scheme so
    // bare_fn_name preserves it (a plain `$` is stripped as a pkg separator).
    // Empty for no args. Must be byte-identical across collect/lower/dispatch.
    std::string trait_targ_suffix(const std::vector<TypeRef>& args) const;
    TypeRef param_assoc_eq_(TypeRef base, std::string_view trait, std::string_view name,
                            const std::vector<TypeRef>& targs = {});
    bool ufcs_self_by_value_ = false;   // see lower_static_call's UfcsSelfReset
    // The `?` desugaring's match: its expected type, read by the
    // `Try::branch(operand)` call so the operand sees the fn's carrier
    // around it (`Ok(s.parse()?)` infers `parse::<F>` through `?`).
    TypeRef try_match_shape_ = nullptr;
    // The return types of the closure body being lowered without a declared
    // return type (lower_closure_expr); null outside one.
    struct ClosureReturn { TypeRef type; bool from_try; uint32_t line; };
    std::vector<ClosureReturn>* closure_returns_ = nullptr;
    struct BoundNamesScope {
        SemaChecker& sc;
        std::vector<std::pair<std::string, std::optional<std::vector<TraitBound>>>> saved;
        explicit BoundNamesScope(SemaChecker& c) : sc(c) {}
        void add(const std::string& name, std::vector<TraitBound> names);
        void add(const std::string& name, sema_detail::TinyMapView bounded);
        ~BoundNamesScope();
    };
    // G156-1: strip a `$G<n>$...` trait-type-arg suffix baked into an
    // AssocType's trait_name, recovering the bare trait name. No-op when absent.
    static std::string strip_trait_targ_suffix(std::string_view s) {
        auto d = s.find('$');
        return std::string(d == std::string_view::npos ? s : s.substr(0, d));
    }
    // Exhaustiveness analysis for a lowered match (enum / bool scrutinee):
    // emits a diagnostic if a non-guarded wildcard is absent and some
    // variant / bool value is uncovered. Over the unguarded arms' patterns.
    void check_match_exhaustiveness(const std::vector<lir_view::PatRef>& unguarded,
                                    TypeRef scrut_type, bool ast_proven_exhaustive = false);

    // ── lower_fn and declaration lowering ───────────────────────

    // Direct-build the Func decl mirror STRAIGHT into the program WritCtr and
    // return the open DeclBuilder (caller stores .view<FunctionView>() /
    // .self.addr()). No heap accumulator. When `out_type_params` is non-null,
    // lower_fn does NOT emit TYPE_PARAMS / IMPL_TYPE_PARAMS / IMPL_TARGET_PATTERN
    // / IS_PUB / WHERE_TYPE_BOUNDS into the builder — those are deferred to the
    // impl-method callers (which filter type_params, set impl-level params, the
    // target pattern, trait-method visibility, and per-method where-bounds AFTER
    // lowering) — and instead writes the computed sema-side type_params into
    // `*out_type_params`. When null (free fns / collected struct methods), the
    // builder is complete on return.
    DeclBuilder lower_fn(writ::TinyMapView node, std::string_view struct_ctx = {},
                         std::vector<TypeParam>* out_type_params = nullptr,
                         std::string_view name_override = {});
    // A parameter's destructuring pattern as a `let` pattern node; bound as
    // `let PAT = synth;` (bind_param_pattern).
    writ::TinyMapView param_pattern_node(writ::TinyMapView pnode);
    lir_view::StmtRef bind_param_pattern(writ::TinyMapView pat, const std::string& synth, TypeRef ty,
                                         const char* site);
    // Derive `lifetime_outlives` from the fn's params/return implied bounds
    // plus its where-clause (and merge where-clause type-param lifetime
    // bounds). Reads `node` + the fn's signature locals; appends to
    // `lifetime_outlives` and mutates `type_params[].lifetime_outlives`.
    // Factored out of lower_fn (Stage E: takes locals, not a Draft).
    void compute_fn_lifetime_outlives(
        writ::TinyMapView node,
        std::string_view fn_name,
        const std::vector<std::string>& lifetime_params,
        const std::vector<lir::LParam>& params,
        TypeRef ret_type,
        std::vector<TypeParam>& type_params,
        std::vector<std::pair<std::string, std::string>>& lifetime_outlives);
    DeclBuilder lower_struct_def(writ::TinyMapView node);
    // Stage E direct-build: builds the whole enum mirror (NAME/PKG/DOC/flags/
    // backing/variants/type_params) STRAIGHT into the program WritCtr via
    // DeclBuilder (no Draft) and returns an EnumView. DOC is consumed here via
    // take_pending_doc(); the caller just pushes the View.
    lir_view::EnumView lower_enum_def(writ::TinyMapView node);
    // Stage E direct-build: builds NAME+TYPE_REF into a Const DeclBuilder (in
    // the program WritCtr, no Draft) and returns it + the value ExprRef. The
    // caller adds VALUE/DOC/IS_STATIC/etc. (the static path overrides VALUE for
    // externals) and pushes a ConstView.
    std::pair<DeclBuilder, lir_view::ExprRef> lower_const_def(writ::TinyMapView node);
    // B-ca-03's refusal of a const / static initializer, one sentence for both checks.
    static std::string const_init_refusal_(bool is_static, std::string_view name);
    bool interior_mutable_(TypeRef t, int depth = 0);
    bool frozen_layout_ok_(TypeRef t, int depth = 0);
    // A word of a frozen value that points: a raw pointer (judged by its value), or one the host
    // relocates — a shared reference (`t`: the pointee), a `&[T]` / `&str` (`t`: the element), a fn
    // pointer (`t`: its type).
    struct FrozenWord { enum Kind : uint8_t { Raw, Ref, Slice, Fn, Dyn } kind; uint64_t off; TypeRef t; };
    bool frozen_ptr_words_(TypeRef t, uint64_t base, std::vector<FrozenWord>& out, int depth = 0,
                           std::string_view bytes = {}, std::string* plan = nullptr);
    // The types the open `r` / `s` blocks of the admission's walk walk (the pointee, the element),
    // outermost first: a reference or slice to one of them is a back-reference (`R` / `S`), so a
    // recursive type has a finite plan.
    std::vector<TypeRef> frozen_walk_units_;
    lir::LExprPtr frozen_image_(std::string_view all, uint64_t off, uint64_t n, const std::vector<FrozenWord>& ws,
                                TypeRef& ty, int depth = 0);
    static constexpr uint64_t kFrozenPtrCeiling = 65536;   // no allocation lies below (vm.mmap_min_addr)
    std::unordered_set<const char*> frozen_ptr_checked_;   // frozen values whose pointer words were judged
    std::unordered_set<const char*> frozen_reloc_bad_;     // relocated frozen values whose image failed (reported)
    bool metacall_scalar_ret_(TypeRef t);
    // A raw pointer to an unsized slice (`*const [T]`, `*mut str`) is the raw fat slice pointer: the one
    // representation resolve_type and subst_type_sema give it. Null for any other pointee.
    TypeRef raw_slice_ptr_(TypeRef inner, bool mut) {
        if (!is_len_pointee(inner)) return nullptr;
        return make_ptr(mut, inner);   // R5b: D1, `Ptr([T])` / `Ptr(str)`
    }
    // A2: the value of type `t` read from the bytes a metacall froze (the node's FROZEN).
    lir::LExprPtr frozen_value_(std::string_view bytes, TypeRef t);
    uint64_t metacalls_lowered_ = 0;   // lower_metacall's count: a const whose initializer had one
    std::pair<std::string, TypeRef> lower_type_alias_def(writ::TinyMapView node);
    DeclBuilder lower_trait_def(writ::TinyMapView node);
    void lower_impl_block(writ::TinyMapView node, lir::LProgram& prog);
    void lower_program(const std::vector<writ::Writ>& asts, lir::LProgram& prog);
    void lower_module_items(writ::TinyMapView mod, lir::LProgram& prog);
    void lower_module_prescan_(writ::TinyMapView mod);
    lir::LAnnotationValue parse_annot_literal(writ::TinyMapView v);
    std::optional<lir::LAnnotationInstance>
        build_annotation_instance(writ::TinyMapView ann,
                                  std::string_view ann_name,
                                  std::string_view ann_pkg,
                                  const SemaStructInfo& ann_info);

    // ── Member overloads of LExpr*-taking helpers (B.5 sites 1-3) ───────
    // These wrap the free ExprRef-based helpers so the variant peek lives
    // here (via expr_ref_of), letting B.6 drop the LExpr-variant payload
    // without touching ~100 call sites in sema_stmt/sema_expr.
    std::optional<int64_t> get_intlit_value(lir_view::ExprRef e) const noexcept {
        return logos::compiler::get_intlit_value(e);
    }
    // A tuple / array LITERAL of untyped scalar literals takes the expected
    // aggregate's widths when every leaf fits: `([4, 5], 6)` against
    // `([i64; 2], i64)` is BUILT as that type. Left as `([i32; 2], i32)` it
    // was stored into the i64 slots — garbage on every read, at a struct
    // field, an assignment, a variant payload, a return. `apply` false only
    // asks whether every leaf adopts.
    bool adopt_literal_widths_(lir_view::ExprRef x, TypeRef target, bool apply) {
        using K = LogosType::Kind;
        using C = lir_schema::expr::Code;
        if (!x || !target) return false;
        TypeRef xt = x.type(cur_prog_->type_pool.impl());
        if (!xt) return false;
        if (types_equal(xt, target)) return true;
        const K tk = TypeRef(target).kind();
        if (xt.kind() == K::IntLit && is_integer_kind(tk) && tk != K::IntLit && tk != K::Enum) {
            auto v = get_intlit_value(x);
            if (!v || !intlit_fits(*v, tk)) return false;
            if (apply) builder().retype_expr(x, target);
            return true;
        }
        if (xt.kind() == K::FloatLit && (tk == K::F32 || tk == K::F64)) {
            if (apply) builder().retype_expr(x, target);
            return true;
        }
        if (x.kind() == C::ArrLit && tk == K::Array && TypeRef(target).elem() &&
            xt.kind() == K::Array && xt.arr_size() == TypeRef(target).arr_size()) {
            lir_view::EArrLitView av{x};
            bool ok = true;
            av.each_elem([&](lir_view::ExprRef y) {
                if (ok) ok = adopt_literal_widths_(y, TypeRef(target).elem(), apply);
            });
            if (ok && apply) builder().retype_expr(x, target);
            return ok;
        }
        if (x.kind() == C::TupleLit && tk == K::Tuple && xt.kind() == K::Tuple &&
            xt.tuple_elems().size() == TypeRef(target).tuple_elems().size()) {
            lir_view::ETupleLitView tv{x};
            auto tes = TypeRef(target).tuple_elems();
            bool ok = true;
            size_t i = 0;
            tv.each_elem([&](lir_view::ExprRef y) {
                if (ok) ok = i < tes.size() && adopt_literal_widths_(y, tes[i], apply);
                ++i;
            });
            if (ok && apply) builder().retype_expr(x, target);
            return ok;
        }
        return false;
    }
    // An aggregate literal that types_compatible accepts but whose leaves are
    // still untyped literals of another width than the slot's: expect_type
    // must be entered for widen_int_expr to build it at the slot's widths.
    bool literal_widths_pending_(const lir::LExprPtr& e, TypeRef target) {
        if (!e || !target || !expr_type(e) || types_equal(expr_type(e), target)) return false;
        auto k = expr_ref_of(e).kind();
        return (k == lir_schema::expr::Code::TupleLit || k == lir_schema::expr::Code::ArrLit) &&
               adopt_literal_widths_(expr_ref_of(e), target, /*apply=*/false);
    }
    void widen_int_expr(lir::LExprPtr& e, TypeRef target, LirBuilder b) {
        if (!e || !target || !expr_type(e)) return;
        auto ek = TypeRef(expr_type(e)).kind();
        auto tk = TypeRef(target).kind();
        if ((ek == LogosType::Kind::Tuple || ek == LogosType::Kind::Array) && ek == tk) {
            auto er = expr_ref_of(e);
            if ((er.kind() == lir_schema::expr::Code::TupleLit ||
                 er.kind() == lir_schema::expr::Code::ArrLit) &&
                adopt_literal_widths_(er, target, /*apply=*/false))
                adopt_literal_widths_(er, target, /*apply=*/true);
            return;
        }
        // G149-2 (silent miscompile): `&<int-literal>` passed where `&T` is
        // expected. The arg lowers to an AddrOfTemp whose inner literal stays
        // its default width (IntLit→i32), so codegen allocates an i32 temp and
        // stores i32 — but the callee loads `T` (e.g. i64) through the pointer,
        // reading adjacent stack garbage. Recurse into the temp's inner literal
        // and widen it to the pointee so the temp's slot is sized to T.
        if ((ek == LogosType::Kind::Ref || ek == LogosType::Kind::MutRef) &&
            (tk == LogosType::Kind::Ref || tk == LogosType::Kind::MutRef) &&
            TypeRef(expr_type(e)).pointee() && TypeRef(target).pointee()) {
            auto er = expr_ref_of(e);
            if (er.kind() == lir_schema::expr::Code::AddrOfTemp) {
                lir_view::EAddrOfTempView av{er};
                TypeRef ipt = TypeRef(target).pointee();
                if (auto inner = av.inner()) {
                    TypeRef inner_ty = inner.type(cur_prog_->type_pool.impl());
                    auto ik = inner_ty ? inner_ty.kind()
                                       : LogosType::Kind::Error;
                    bool widenable = is_integer_kind(ik) &&
                                     is_integer_kind(TypeRef(ipt).kind()) &&
                                     ik != TypeRef(ipt).kind() &&
                                     (can_widen_int(ik, TypeRef(ipt).kind()) ||
                                      (get_intlit_value(inner) &&
                                       intlit_fits(*get_intlit_value(inner),
                                                   TypeRef(ipt).kind())));
                    if (widenable) {
                        lir::LExprPtr casted = b.cast(inner, ipt);
                        e = b.addr_of_temp(casted, av.is_mut(), target, av.origin());
                    }
                }
            }
            return;
        }
        if (ek == tk) return;
        bool ok = can_widen_int(ek, tk);
        // A literal may adopt a NARROWER concrete integer it fits — but never
        // an Enum: `coerce.enum.to-integer-discriminant` allows enum→int, and
        // FORBIDS int→enum (it would reinterpret the value as the enum's
        // storage). is_integer_kind includes Enum for other purposes, so the
        // exclusion must be explicit here, exactly as it already is in
        // arg_compatible_for_dispatch ("pt is guarded too"). This is how the
        // refusal pinned by coerce_diag_1__enum-to-integer-discriminant
        // vanished: the old let path never ran this adoption; the expect_type
        // pipeline does. Only an UNSUFFIXED literal adopts: `9u64` is `u64`
        // (Rust), the same gate arg_compatible_for_dispatch applies — the
        // selector and this judgment must agree on what a literal may become.
        if (!ok && ek == LogosType::Kind::IntLit &&
            TypeRef(target).kind() != LogosType::Kind::Enum &&
            is_integer_kind(TypeRef(target).kind())) {
            if (auto v = get_intlit_value(e))
                if (intlit_fits(*v, TypeRef(target).kind()))
                    ok = true;
        }
        if (!ok) return;
        e = b.cast(std::move(e), target);
    }
    bool arg_compatible_for_dispatch(lir_view::ExprRef arg,
                                     TypeRef at,
                                     TypeRef pt,
                                     bool allow_deref = false) {
        if (types_equal(at, pt)) return true;
        // An unsuffixed literal against an integer slot is decided by its VALUE
        // (below), before types_compatible, which admits IntLit at every
        // integer width: `put(u8)`/`put(i64)` called with `300` must reach the
        // i64 overload, not pick u8 and then report that 300 does not fit.
        bool lit_at_int = arg && at && pt &&
            TypeRef(at).kind() == LogosType::Kind::IntLit &&
            is_integer_kind(TypeRef(pt).kind()) &&
            TypeRef(pt).kind() != LogosType::Kind::Enum && get_intlit_value(arg);
        if (!lit_at_int && types_compatible(at, pt)) return true;
        // A `&[E; N]` argument dispatches against a `&[E]` slice param: the
        // call site will decay it (CFLAG_ARRAY_TO_SLICE). The selector must
        // accept what the coercion pipeline can produce, or the candidate is
        // rejected before the coercion ever runs and the call reports
        // "no method" instead of coercing.
        if (TypeRef psp = pt && TypeRef(pt).kind() != LogosType::Kind::Ptr ? slice_pointee_of(pt) : TypeRef{};
            psp && at &&
            (TypeRef(at).kind() == LogosType::Kind::Ref ||
             TypeRef(at).kind() == LogosType::Kind::MutRef) &&
            TypeRef(at).pointee() &&
            TypeRef(TypeRef(at).pointee()).kind() == LogosType::Kind::Array &&
            (TypeRef(pt).kind() != LogosType::Kind::MutRef ||
             TypeRef(at).kind() == LogosType::Kind::MutRef) &&
            (types_equal(TypeRef(TypeRef(at).pointee()).elem(), psp.elem()) ||
             // C-LIT: an unsolved integer variable element can become the
             // slice's integer element (try_coerce_array_ref_to_slice solves it).
             (is_lit_var_(lit_resolve_(TypeRef(TypeRef(at).pointee()).elem())) &&
              psp.elem() && is_integer_kind(TypeRef(psp.elem()).kind()) &&
              TypeRef(psp.elem()).kind() != LogosType::Kind::Enum)))
            return true;
        // An UNSUFFIXED int LITERAL that fits a narrower integer param dispatches
        // (e.g. `push(u8)` with `7`). Gated on `at == IntLit`: a SUFFIXED literal
        // (`9u64`, `5i32`) has a CONCRETE type and must match by type, not flex by
        // value — else `push(9u64)` spuriously also matches `push(i64)` (the value
        // fits i64) and the first-declared overload wins, picking the wrong width.
        // (Rust parity: `9u64` is `u64`, period.) NOTE: `IntLit` excludes `Enum`,
        // so a data/niche-enum param can't be hit by an integer (would reinterpret
        // the int as the enum's by-pointer storage → UB); `pt` is guarded too.
        if (arg && at && pt &&
            TypeRef(at).kind() == LogosType::Kind::IntLit &&
            is_integer_kind(TypeRef(pt).kind()) &&
            TypeRef(pt).kind() != LogosType::Kind::Enum)
            if (auto v = get_intlit_value(arg))
                if (intlit_fits(*v, TypeRef(pt).kind()))
                    return true;
        // The SECOND clause of the rule stated above, and the THIRD: the
        // pipeline's CFLAG_CLOSURE_TO_FNPTR (try_coerce_closure_to_fnptr) and
        // its single-field wrapper unsize (try_struct_unsize_coerce) can both
        // produce `pt` from `at`, so the selector must admit them or the call
        // reports "has no method" on a legal program.
        if (arg && at && pt &&
            TypeRef(pt).kind() == LogosType::Kind::FnPtr &&
            TypeRef(at).kind() == LogosType::Kind::Closure &&
            arg.kind() == lir_schema::expr::Code::ClosureBox &&
            lir_view::EClosureBoxView{arg}.capture_count() == 0 &&
            TypeRef(at).closure_params().size() ==
                TypeRef(pt).closure_params().size()) {
            bool all = true;
            for (size_t i = 0; i < TypeRef(at).closure_params().size(); ++i)
                if (!types_compatible(TypeRef(at).closure_params()[i],
                                      TypeRef(pt).closure_params()[i]))
                    all = false;
            if (all) return true;
        }
        if (coerce_unsized_(at, pt)) return true;
        // Deref coercion (`&&str` / `&String` / `&Box<T>` at `&str` / `&T`), the
        // pipeline's CFLAG_DEREF_COERCE — asked by the caller's second pass, so
        // an exact overload still wins.
        if (allow_deref && arg && at && pt &&
            (TypeRef(at).kind() == LogosType::Kind::Ref || TypeRef(at).kind() == LogosType::Kind::MutRef)) {
            lir::LExprPtr probe = arg;
            if (try_deref_coerce(probe, pt)) return true;
        }
        return false;
    }
};

// ── File-scope helpers used across sema_*.cpp TUs ─────────────────────────
// These are declared/defined inline so each TU gets a copy without ODR
// violations.  They were previously file-static in the anonymous namespace.

inline bool is_integer_kind(LogosType::Kind k) noexcept {
    return k == LogosType::Kind::I32   || k == LogosType::Kind::I64 ||
           k == LogosType::Kind::U8    || k == LogosType::Kind::I8  ||
           k == LogosType::Kind::I16   || k == LogosType::Kind::U16 ||
           k == LogosType::Kind::U32   || k == LogosType::Kind::U64 ||
           k == LogosType::Kind::I24   || k == LogosType::Kind::U24 ||
           k == LogosType::Kind::I56   || k == LogosType::Kind::U56 ||
           k == LogosType::Kind::I128  || k == LogosType::Kind::U128 ||
           k == LogosType::Kind::Usize || k == LogosType::Kind::Isize ||
           k == LogosType::Kind::IntLit || k == LogosType::Kind::Enum;
}

// Bit-width and signedness of a concrete integer kind.  Returns {0,false}
// for non-concrete-integer kinds (IntLit, Enum, non-integers).
inline std::pair<unsigned, bool> int_rank(LogosType::Kind k) noexcept {
    using K = LogosType::Kind;
    // WIDTH is this table's business; SIGNEDNESS is not — it is read from
    // LogosType::is_signed_int_kind so a kind can never be wide here and
    // signed-vs-unsigned somewhere else.
    unsigned w = 0;
    switch (k) {
    case K::Usize: case K::Isize: w = static_cast<unsigned>(g_target_pointer_bits); break;
    case K::I8:   case K::U8:   w = 8;   break;
    case K::I16:  case K::U16:  w = 16;  break;
    case K::I24:  case K::U24:  w = 24;  break;
    case K::I32:  case K::U32:  w = 32;  break;
    case K::I56:  case K::U56:  w = 56;  break;
    case K::I64:  case K::U64:  w = 64;  break;
    case K::I128: case K::U128: w = 128; break;
    default:      return {0, false};
    }
    return {w, LogosType::is_signed_int_kind(k)};
}

// True iff every value of `from` is representable in `to` — i.e. a safe
// implicit widening:
//   signed   → signed   : to_width ≥ from_width
//   unsigned → unsigned : to_width ≥ from_width
//   unsigned → signed   : to_width > from_width (need one extra bit)
//   signed   → unsigned : never (loses negative values)
inline bool can_widen_int(LogosType::Kind from, LogosType::Kind to) noexcept {
    // Usize/Isize are distinct types — no implicit conversion to/from
    // fixed-width integers (matches Rust). User must `as` explicitly.
    using K = LogosType::Kind;
    bool from_psize = (from == K::Usize || from == K::Isize);
    bool to_psize   = (to   == K::Usize || to   == K::Isize);
    if (from_psize != to_psize) return false;
    auto [fw, fs] = int_rank(from);
    auto [tw, ts] = int_rank(to);
    if (fw == 0 || tw == 0) return false;
    if (fs == ts) return tw >= fw;
    if (!fs && ts) return tw > fw;
    return false;
}

// Two CONCRETE integer types of different kinds that only implicit widening
// relates (literals and enums are not this): outside DIVERGENCES A18's sites
// (argument, annotated `let`, assignment, compound-assign rhs) Rust refuses them.
inline bool widening_only_relates(TypeRef a, TypeRef b) noexcept {
    if (!a || !b) return false;
    auto ak = TypeRef(a).kind(), bk = TypeRef(b).kind();
    if (ak == bk || ak == LogosType::Kind::IntLit || bk == LogosType::Kind::IntLit ||
        ak == LogosType::Kind::Enum || bk == LogosType::Kind::Enum)
        return false;
    return can_widen_int(ak, bk) || can_widen_int(bk, ak);
}

// The ABI strings Logos lowers (x86-64 SysV: one calling convention for all
// of them). One list for an extern block, a fn-pointer type and a defined
// `extern "ABI" fn`.
inline bool known_abi_(std::string_view s) noexcept {
    return s == "C" || s == "C-unwind" || s == "system" || s == "system-unwind" || s == "Rust";
}
// The ABIs a C-variadic signature may name (rustc: "C-variadic function must
// have a compatible calling convention").
inline bool c_variadic_abi_(std::string_view s) noexcept {
    return s == "C" || s == "C-unwind";
}

inline TypeRef unify_int(TypeRef a, TypeRef b) noexcept {
    if (TypeRef(a).kind() == LogosType::Kind::IntLit) return b;
    if (TypeRef(b).kind() == LogosType::Kind::IntLit) return a;
    // Widen narrower to wider when safe: caller has already verified compat.
    auto ak = TypeRef(a).kind();
    auto bk = TypeRef(b).kind();
    if (can_widen_int(ak, bk)) return b;
    if (can_widen_int(bk, ak)) return a;
    return a;
}

// widen_int_expr / arg_compatible_for_dispatch are members of SemaChecker
// (see class body above) — they need expr_ref_of to migrate the
// get_intlit_value(LExpr*) variant peek.

// Like unify_int but also promotes FloatLit to a concrete float type (F32/F64).
// Use in contexts where both integers and floats need unification.
inline TypeRef unify_numeric(TypeRef a, TypeRef b) noexcept {
    if (TypeRef(a).kind() == LogosType::Kind::IntLit || TypeRef(a).kind() == LogosType::Kind::FloatLit) return b;
    return a;
}

// ExprRef overload — view-based traversal for callers that already hold
// an ExprRef (e.g. element iteration via EArrLitView/ETupleLitView). Walks
// the same shape (BlockExpr.result → Unary/-/LitInt) but reads from the
// Writ mirror so it composes with view-migrated read sites without an
// LExpr*/ExprRef impedance mismatch.
inline std::optional<int64_t> get_intlit_value(lir_view::ExprRef e) noexcept {
    if (!e) return std::nullopt;
    using C = lir_schema::expr::Code;
    if (e.kind() == C::BlockExpr) {
        auto inner = lir_view::EBlockExprView{e}.result();
        return get_intlit_value(inner);
    }
    if (e.kind() == C::Unary) {
        auto u = lir_view::EUnaryView{e};
        if (u.op() == "-") {
            auto inner = get_intlit_value(u.operand());
            if (inner) return -(*inner);
        }
        return std::nullopt;
    }
    if (e.kind() == C::LitInt)
        return lir_view::ELitIntView{e}.value();
    return std::nullopt;
}

inline bool intlit_fits(int64_t v, LogosType::Kind k) noexcept {
    switch (k) {
    case LogosType::Kind::I8:  return v >= -128 && v <= 127;
    case LogosType::Kind::U8:  return v >= 0 && v <= 255;
    case LogosType::Kind::I16:  return v >= -32768 && v <= 32767;
    case LogosType::Kind::U16:  return v >= 0 && v <= 65535;
    case LogosType::Kind::I32:  return v >= (int64_t)INT32_MIN && v <= (int64_t)INT32_MAX;
    case LogosType::Kind::U32:  return v >= 0 && (uint64_t)v <= (uint64_t)UINT32_MAX;
    case LogosType::Kind::I24:  return v >= -(INT64_C(1) << 23) && v <= ((INT64_C(1) << 23) - 1);
    case LogosType::Kind::I56:  return v >= -(INT64_C(1) << 55) && v <= ((INT64_C(1) << 55) - 1);
    case LogosType::Kind::U24:  return v >= 0 && (uint64_t)v <= ((UINT64_C(1) << 24) - 1);
    case LogosType::Kind::U56:  return v >= 0 && (uint64_t)v <= ((UINT64_C(1) << 56) - 1);
    case LogosType::Kind::I128: return true; // all int64_t values fit in i128
    case LogosType::Kind::U128: return v >= 0; // non-negative int64_t values fit
    case LogosType::Kind::Usize:
        // 64-bit: as u64 — a literal past i64::MAX (`18446744073709551615`) is held
        // as its two's complement, and a NEGATED one is E0600 (lit_negated_), not this.
        return g_target_pointer_bits == 64
            ? true
            : (v >= 0 && (uint64_t)v <= (uint64_t)UINT32_MAX);
    case LogosType::Kind::Isize:
        return g_target_pointer_bits == 64
            ? true
            : (v >= (int64_t)INT32_MIN && v <= (int64_t)INT32_MAX);
    default: return true; // i64, u64: all int64_t values fit
    }
}

// True if the literal's magnitude exceeds the representable range for i64
// (or u64 in the unsigned case). Used by LIT_INT lowering to reject
// silently-truncating literals (closes B-ex-07, B-he-04, B-lx-04).
//
// Strategy: accumulate via __builtin_*_overflow.  If a literal carries an
// explicit type-suffix (`123u8`), the per-type bound check is layered on
// top of this raw overflow check at the call site.
inline bool parse_int_literal_overflows(std::string_view sv) noexcept {
    bool negative = !sv.empty() && sv[0] == '-';
    if (negative) sv = sv.substr(1);
    int base = 10;
    if (sv.size() >= 2 && sv[0] == '0') {
        if (sv[1] == 'x' || sv[1] == 'X') { base = 16; sv = sv.substr(2); }
        else if (sv[1] == 'b' || sv[1] == 'B') { base = 2;  sv = sv.substr(2); }
        else if (sv[1] == 'o' || sv[1] == 'O') { base = 8;  sv = sv.substr(2); }
    }
    uint64_t result = 0;
    for (char c : sv) {
        if (c == '_') continue;
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d < 0 || d >= base) break;  // suffix start (e.g. 'u', 'i', 'f')
        if (__builtin_mul_overflow(result, (uint64_t)base, &result)) return true;
        if (__builtin_add_overflow(result, (uint64_t)d, &result)) return true;
    }
    if (negative) {
        // -(2^63) = INT64_MIN is representable; anything past that overflows i64.
        if (result > (uint64_t)INT64_MAX + 1) return true;
    }
    return false;
}

inline int64_t parse_int_literal(std::string_view sv) noexcept {
    bool negative = !sv.empty() && sv[0] == '-';
    if (negative) sv = sv.substr(1);
    // NG3: use uint64_t to avoid signed overflow during accumulation.
    // Parsing "9223372036854775808" (INT64_MAX+1) into int64_t would be UB.
    uint64_t result = 0;
    if (sv.size() >= 2 && sv[0] == '0') {
        if (sv[1] == 'x' || sv[1] == 'X') {
            for (char c : sv.substr(2)) {
                if (c == '_') continue;
                if (c >= '0' && c <= '9')      result = result * 16 + (uint64_t)(c - '0');
                else if (c >= 'a' && c <= 'f') result = result * 16 + (uint64_t)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') result = result * 16 + (uint64_t)(c - 'A' + 10);
                else break;
            }
        } else if (sv[1] == 'b' || sv[1] == 'B') {
            for (char c : sv.substr(2)) {
                if (c == '_') continue;
                if (c == '0' || c == '1') result = result * 2 + (uint64_t)(c - '0');
                else break;
            }
        } else if (sv[1] == 'o' || sv[1] == 'O') {
            for (char ch : sv.substr(2)) {
                if (ch == '_') continue;
                if (ch >= '0' && ch <= '7') result = result * 8 + (uint64_t)(ch - '0');
                else break;
            }
        } else {
            for (char c : sv) {
                if (c == '_') continue;
                if (c >= '0' && c <= '9') result = result * 10 + (uint64_t)(c - '0');
                else break;
            }
        }
    } else {
        for (char c : sv) {
            if (c == '_') continue;
            if (c >= '0' && c <= '9') result = result * 10 + (uint64_t)(c - '0');
            else break;
        }
    }
    if (negative) {
        // Special case: -(2^63) = INT64_MIN, which overflows if cast to int64 first.
        if (result == (uint64_t)INT64_MAX + 1) return INT64_MIN;
        if (result > (uint64_t)INT64_MAX)      return INT64_MIN;  // saturate
        return -(int64_t)result;
    }
    // Raw bit-cast: preserve full 64-bit pattern for u64 literals whose value
    // exceeds INT64_MAX (e.g. FNV offset basis 0xcbf29ce484222325).
    return (int64_t)result;
}

// The value of a FLOAT literal, with the suffix and the `_` separators already
// stripped by the caller. `noexcept` and total: every input yields a double.
//
// This exists because `std::stod` THROWS, and the compiler called it at four
// sites without a handler. libstdc++ raises `std::out_of_range` whenever
// `strtod` sets ERANGE — and strtod sets ERANGE for an UNDERFLOW as well as an
// overflow, so every SUBNORMAL literal killed the compiler:
// `let s: f64 = 5.0e-324f64;` terminated with
// `terminate called after throwing an instance of 'std::out_of_range'` and no
// source location, no diagnostic, nothing a caller could act on.
//
// The correct answer is what `strtod` already computed: on underflow it returns
// the correctly-rounded subnormal (or ±0.0), on overflow ±HUGE_VAL = ±inf.
// Both are the values the literal denotes. ERANGE is not an error here.
inline double parse_float_literal(std::string_view sv) noexcept {
    std::string s(sv);
    errno = 0;
    const char* b = s.c_str();
    char* end = nullptr;
    double v = std::strtod(b, &end);
    if (end == b) return 0.0;  // no conversion — the caller's format check ran first
    return v;
}

// A Writ scalar's VALUE token read as the value it denotes: what lower_writ_val stores.
// resolve_wstatic_value hashes the writ_*_spelling of that value (ADR 0059 R2 (A)):
// value-equal tokens are one family, and a canonical token keeps the hash its text had.
inline int64_t writ_int_value(bool neg, std::string_view sv) noexcept {
    uint64_t v = (uint64_t)parse_int_literal(sv);
    return (int64_t)(neg ? 0 - v : v);
}
inline double writ_float_value(std::string_view sv) {
    std::string s(sv);
    std::erase(s, '_');
    if (s.ends_with("f32") || s.ends_with("f64")) s.resize(s.size() - 3);
    return parse_float_literal(s);
}
inline std::string writ_str_value(std::string_view s) {
    if (s.size() >= 3 && s.starts_with("r\"") && s.back() == '"') return std::string(s.substr(2, s.size() - 3));
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) { out += s[i]; continue; }
        switch (s[++i]) {
        case 'n':  out += '\n'; break;
        case 't':  out += '\t'; break;
        case 'r':  out += '\r'; break;
        case '\\': out += '\\'; break;
        case '"':  out += '"';  break;
        case '0':  out += '\0'; break;
        default:   out += '\\'; out += s[i]; break;
        }
    }
    return out;
}
inline std::string writ_int_spelling(int64_t v, bool& neg) {
    neg = v < 0;
    return std::to_string(neg ? 0 - (uint64_t)v : (uint64_t)v);
}
inline std::string writ_float_spelling(double d) {   // shortest round-trip; -0.0 != 0.0; NaN by its bits
    if (std::isnan(d)) return std::format("nan:{:016x}", std::bit_cast<uint64_t>(d));
    char b[40];
    std::string s(b, std::to_chars(b, b + sizeof b, d).ptr);
    if (s.find_first_of(".ein") == std::string::npos) s += ".0";
    return s;
}
inline std::string writ_str_spelling(std::string_view v) {
    std::string out = "\"";
    for (char c : v) {
        switch (c) {
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\r': out += "\\r"; break;
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\0': out += "\\0"; break;
        default:   out += c; break;
        }
    }
    return out + "\"";
}

// 128-bit magnitude parse (sign ignored — caller negates). Mirrors
// parse_int_literal but accumulates into unsigned __int128, so `u128`/`i128`
// literals whose value exceeds 64 bits round-trip intact. Stops at the suffix.
inline unsigned __int128 parse_int_literal_u128(std::string_view sv) noexcept {
    if (!sv.empty() && sv[0] == '-') sv = sv.substr(1);
    int base = 10;
    if (sv.size() >= 2 && sv[0] == '0') {
        if (sv[1] == 'x' || sv[1] == 'X') { base = 16; sv = sv.substr(2); }
        else if (sv[1] == 'b' || sv[1] == 'B') { base = 2;  sv = sv.substr(2); }
        else if (sv[1] == 'o' || sv[1] == 'O') { base = 8;  sv = sv.substr(2); }
    }
    unsigned __int128 result = 0;
    for (char c : sv) {
        if (c == '_') continue;
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d < 0 || d >= base) break;  // suffix start
        result = result * (unsigned __int128)base + (unsigned __int128)d;
    }
    return result;
}

// Does the literal's magnitude exceed 128 bits? (the wide analogue of
// parse_int_literal_overflows, used for `u128`/`i128` suffixed literals).
inline bool parse_int_literal_overflows_128(std::string_view sv) noexcept {
    if (!sv.empty() && sv[0] == '-') sv = sv.substr(1);
    int base = 10;
    if (sv.size() >= 2 && sv[0] == '0') {
        if (sv[1] == 'x' || sv[1] == 'X') { base = 16; sv = sv.substr(2); }
        else if (sv[1] == 'b' || sv[1] == 'B') { base = 2;  sv = sv.substr(2); }
        else if (sv[1] == 'o' || sv[1] == 'O') { base = 8;  sv = sv.substr(2); }
    }
    unsigned __int128 result = 0;
    for (char c : sv) {
        if (c == '_') continue;
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d < 0 || d >= base) break;
        unsigned __int128 prev = result;
        result = result * (unsigned __int128)base + (unsigned __int128)d;
        if (result / (unsigned __int128)base != prev) return true;  // overflowed 128 bits
    }
    return false;
}

// A run of digits with `_` separators, as Rust (FLS): `_` may repeat and may
// end the run (`1___2`, `0b1_u8`, `8.4_e-12`); at least one digit. A decimal
// run starts with a digit (`lead_digit`); after a radix prefix or in an
// exponent a `_` may come first (`0x_ff`, `1e_5`).
template <class Pred>
inline bool valid_digit_groups(std::string_view sv, Pred pred, bool lead_digit = true) noexcept {
    if (sv.empty()) return false;
    if (lead_digit && sv[0] == '_') return false;
    bool any_digit = false;
    for (char c : sv) {
        if (c == '_') continue;
        if (!pred(c)) return false;
        any_digit = true;
    }
    return any_digit;
}

inline bool valid_int_literal_format(std::string_view sv) noexcept {
    if (sv.empty()) return false;
    size_t start = (sv.front() == '-') ? 1 : 0;
    if (start >= sv.size()) return false;

    static constexpr std::string_view suffixes[] = {
        "usize", "isize",
        "i128", "i64", "i56", "i32", "i24", "i16", "i8",
        "u128", "u64", "u56", "u32", "u24", "u16", "u8"
    };
    size_t suffix_len = 0;
    for (auto sfx : suffixes) {
        if (sv.size() >= start + sfx.size() && sv.substr(sv.size() - sfx.size()) == sfx) {
            suffix_len = sfx.size();
            break;
        }
    }

    size_t body_end = sv.size() - suffix_len;
    size_t body_start = start;
    auto is_dec = [](char c) { return c >= '0' && c <= '9'; };
    auto is_hex = [](char c) {
        return (c >= '0' && c <= '9') ||
               (c >= 'a' && c <= 'f') ||
               (c >= 'A' && c <= 'F');
    };
    auto is_bin = [](char c) { return c == '0' || c == '1'; };
    auto is_oct = [](char c) { return c >= '0' && c <= '7'; };

    if (body_end >= body_start + 2 && sv[body_start] == '0') {
        char p = sv[body_start + 1];
        if (p == 'x' || p == 'X') {
            body_start += 2;
            return valid_digit_groups(sv.substr(body_start, body_end - body_start), is_hex, false);
        }
        if (p == 'b' || p == 'B') {
            body_start += 2;
            return valid_digit_groups(sv.substr(body_start, body_end - body_start), is_bin, false);
        }
        if (p == 'o' || p == 'O') {
            body_start += 2;
            return valid_digit_groups(sv.substr(body_start, body_end - body_start), is_oct, false);
        }
    }
    return valid_digit_groups(sv.substr(body_start, body_end - body_start), is_dec);
}

inline bool valid_float_literal_format(std::string_view sv) noexcept {
    if (sv.empty()) return false;
    size_t start = (sv.front() == '-') ? 1 : 0;
    if (start >= sv.size()) return false;

    size_t suffix_len = 0;
    if (sv.size() >= start + 3 &&
        (sv.substr(sv.size() - 3) == "f32" || sv.substr(sv.size() - 3) == "f64"))
        suffix_len = 3;

    std::string_view main = sv.substr(start, sv.size() - start - suffix_len);
    auto is_dec = [](char c) { return c >= '0' && c <= '9'; };
    size_t dot = main.find('.');
    if (dot == std::string_view::npos) {
        // Bare-mantissa exponent (`5e9`, `5e-11`): no decimal point, so an
        // exponent is REQUIRED (a plain integer is not a float literal).
        size_t exp0 = main.find_first_of("eE");
        // …or a suffix: `2f32` is a float (Rust); a bare `2` is not.
        if (exp0 == std::string_view::npos) return suffix_len && valid_digit_groups(main, is_dec);
        if (!valid_digit_groups(main.substr(0, exp0), is_dec)) return false;
        size_t es = exp0 + 1;
        if (es < main.size() && (main[es] == '+' || main[es] == '-')) ++es;
        return valid_digit_groups(main.substr(es), is_dec, false);
    }

    if (!valid_digit_groups(main.substr(0, dot), is_dec)) return false;
    if (dot + 1 == main.size() && !suffix_len) return true;   // `3.` (rustc's lexer)

    size_t exp = main.find_first_of("eE", dot + 1);
    std::string_view frac = (exp == std::string_view::npos)
        ? main.substr(dot + 1)
        : main.substr(dot + 1, exp - dot - 1);
    if (!valid_digit_groups(frac, is_dec)) return false;

    if (exp != std::string_view::npos) {
        size_t exp_start = exp + 1;
        if (exp_start < main.size() && (main[exp_start] == '+' || main[exp_start] == '-'))
            ++exp_start;
        if (!valid_digit_groups(main.substr(exp_start), is_dec, false)) return false;
    }
    return true;
}

// Returns the LogosType::Kind for a numeric suffix like "i32", "u64", "f32".
// Returns Kind::Error if sv has no recognised suffix.
inline LogosType::Kind int_suffix_kind(std::string_view sv) noexcept {
    // Strip leading sign and numeric digits / underscores to find the suffix.
    size_t i = 0;
    if (i < sv.size() && sv[i] == '-') ++i;
    // Skip hex/bin/oct prefix
    if (i + 1 < sv.size() && sv[i] == '0' &&
        (sv[i+1] == 'x' || sv[i+1] == 'X' ||
         sv[i+1] == 'b' || sv[i+1] == 'B' ||
         sv[i+1] == 'o' || sv[i+1] == 'O')) i += 2;
    // Skip digit body
    while (i < sv.size() && (std::isxdigit((unsigned char)sv[i]) || sv[i] == '_')) ++i;
    auto suf = sv.substr(i);
    if (suf == "i8")    return LogosType::Kind::I8;
    if (suf == "i16")   return LogosType::Kind::I16;
    if (suf == "i32")   return LogosType::Kind::I32;
    if (suf == "i24")   return LogosType::Kind::I24;
    if (suf == "i56")   return LogosType::Kind::I56;
    if (suf == "i64")   return LogosType::Kind::I64;
    if (suf == "i128")  return LogosType::Kind::I128;
    if (suf == "u8")    return LogosType::Kind::U8;
    if (suf == "u16")   return LogosType::Kind::U16;
    if (suf == "u32")   return LogosType::Kind::U32;
    if (suf == "u24")   return LogosType::Kind::U24;
    if (suf == "u56")   return LogosType::Kind::U56;
    if (suf == "u64")   return LogosType::Kind::U64;
    if (suf == "u128")  return LogosType::Kind::U128;
    if (suf == "usize") return LogosType::Kind::Usize;
    if (suf == "isize") return LogosType::Kind::Isize;
    return LogosType::Kind::Error;
}

inline LogosType::Kind float_suffix_kind(std::string_view sv) noexcept {
    if (sv.size() >= 3 && sv.substr(sv.size() - 3) == "f32") return LogosType::Kind::F32;
    if (sv.size() >= 3 && sv.substr(sv.size() - 3) == "f64") return LogosType::Kind::F64;
    return LogosType::Kind::Error;
}

// M5 step 3b: opaque snapshot of every collect()-mutated symbol table.
// Defined after SemaChecker so the field types (SemaStructInfo etc.) are
// in scope. SemaChecker is friended so we can spell them; the names
// themselves remain private to outside callers.
class SemaCheckerSnapshot {
public:
    // Symbol tables — direct move targets of SemaChecker members.
    std::map<DefId, SemaChecker::SemaStructInfo>   structs;
    std::map<DefId, SemaChecker::SemaStructInfo>   datatypes;
    StrMap<SemaChecker::SemaStructInfo>   struct_specs_sema;
    StrMap<uint64_t>                       explicit_type_codes;
    std::map<DefId, SemaChecker::SemaEnumInfo>     enums;
    LazyFnMap<SemaChecker::SemaFuncInfo>  funcs;
    StrMap<std::vector<std::string>>       func_overloads;
    LazyFnMap<SemaChecker::SemaFuncInfo>  generic_funcs;
    StrMap<std::vector<std::string>>       generic_overloads;
    LazyKeyMap<std::string>                decl_symbols;   // ADR 0030 S9 row 1
    StrMap<TypeRef>                        impl_self_by_node;   // ADR 0030 S9 row 3
    StrMap<SemaChecker::ImplItems>         impl_items_by_node;  // ADR 0030 S9 row 5
    StrSet                                 impl_unsized_self;
    StrMap<SemaChecker::TypeAliasEntry>   type_aliases;
    StrMap<TypeRef>                        module_consts;
    StrMap<writ::TinyMapView>            module_const_values;
    StrMap<SemaChecker::GenericConstEntry> generic_consts;
    std::map<DefId, SemaChecker::SemaTraitInfo> traits;
    DefTable                               defs;
    SemaChecker::ImplMap<SemaChecker::SemaImplInfo>     impls;
    SemaChecker::ImplMap<std::deque<SemaChecker::SemaImplInfo>> impls_all;
    SemaChecker::AssocMap<SemaChecker::AssocConstEntry>  assoc_const_impls;
    std::deque<SemaChecker::AssocConstEntry>             impl_assoc_consts;
    std::vector<SemaChecker::BlanketImpl>  blanket_impls;
    std::vector<MetaprogHandlerStage> metaprog_handlers;
    std::vector<MetaprogTargetStage>  metaprog_targets;
    std::set<DefId>                         copy_types;
    std::map<DefId, std::vector<size_t>>    conditional_copy;
    StrMap<std::vector<Reexport>>          pkg_reexports;
    StrMap<StrMap<std::string>>            pub_variant_aliases;
    StrMap<StrMap<Reexport>>               pub_item_aliases;
    // ADR 0016 registries: cross-round persistence — the round-2 sema skips
    // re-collecting cached (stdlib) holders, so anything collect-derived that
    // is not snapshotted would silently VANISH between metaprog rounds (the
    // emitted `impl GraphSource for T` then failed with "trait declares no
    // rel 'edge'" — the trait was collected one round earlier).
    std::map<DefId, std::vector<SemaChecker::TraitRelSig>>   trait_rels;
    StrMap<SemaChecker::OpaqueDef>         opaque_defs;   // an archive fn's opaque result types
    StrMap<std::pair<std::vector<std::string>, TypeRef>> opaque_hidden;   // and their hidden types (LProgram's)
    std::unordered_map<std::string, std::vector<SemaChecker::SourceRelBind>> source_impls;
    std::unordered_map<std::string, SemaChecker::MappingInfo>                mappings;
    bool builtin_sources_seeded = false;
    // ADR 0045 R4c: collect's records a consumer that installs needs to lower.
    StrMap<writ::TinyMapView>              first_struct_decl;
    StrMap<std::string>                    module_statics;
    std::unordered_set<std::string>        module_static_muts;
    std::set<std::string>                  module_extern_statics;
    // Holders whose collect_module() contribution is already in these
    // tables. SemaChecker's per-AST loops skip walks for holders in
    // this set — re-walking would be deduped but the walk itself is
    // the cost we want to skip.
    std::unordered_set<const writ::MemHolder*> collected_holders;

    // Cached WStaticLit registry contributions. Populated by sema when
    // LIT_WSTATIC nodes are encountered at type-arg position; held on
    // LProgram::wstatic_registry_ which is per-call. Cached here so
    // subsequent sema_lower calls can pre-seed the fresh prog's
    // registry instead of re-walking binary ASTs to rediscover them.
    std::unordered_map<uint64_t, lir::LExprPtr> wstatic_registry;
    // ... and the CFG documents keyed by the same hash (ADR 0021 §3): the
    // factory drain of a later call reads them for a family an imported
    // module named, which that call's collect never re-walks.
    std::unordered_map<uint64_t, std::string> wstatic_cfgs;

    // M5 step 5: synth tuple-struct field-name intern pool. Owns the
    // std::string objects whose string_views are stored on
    // SemaFieldInfo::name. Must outlive the cached SemaStructInfo
    // entries or those views dangle and trip "duplicate field" errors
    // on the next call.
    std::vector<std::unique_ptr<std::string>> synth_field_name_pool;
};

} // namespace logos::compiler
