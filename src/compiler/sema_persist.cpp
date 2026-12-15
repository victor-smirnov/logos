// ADR 0045 R4b: SemaCheckerSnapshot codec + round-trip oracle.
#include "sema_persist.hpp"
#include "module_loader.hpp"
#include "sema_impl.hpp"
#include <logos/writ/arena_pool.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/compat.hpp>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <type_traits>

namespace logos::compiler {

struct SemaPersistAccess {
    using SC = SemaChecker;
    using FieldInfo = SC::SemaFieldInfo;
    using StructInfo = SC::SemaStructInfo;
    using OwnerId = SC::OwnerId;
    using FuncInfo = SC::SemaFuncInfo;
    using VariantInfo = SC::SemaVariantInfo;
    using EnumInfo = SC::SemaEnumInfo;
    using TraitMethodInfo = SC::SemaTraitMethodInfo;
    using ParamBound = SC::SemaTraitMethodInfo::ParamBound;
    using AssocTypeInfo = SC::SemaAssocTypeInfo;
    using AssocConstInfo = SC::SemaAssocConstInfo;
    using TraitInfo = SC::SemaTraitInfo;
    using ImplInfo = SC::SemaImplInfo;
    using ImplItems = SC::ImplItems;
    using TypeAliasEntry = SC::TypeAliasEntry;
    using GenericConstEntry = SC::GenericConstEntry;
    using AssocConstEntry = SC::AssocConstEntry;
    using BlanketImpl = SC::BlanketImpl;
    using TraitRelCol = SC::TraitRelCol;
    using TraitRelSig = SC::TraitRelSig;
    using OpaqueDef = SC::OpaqueDef;
    using SourceRelOp = SC::SourceRelOp;
    using SourceRelBind = SC::SourceRelBind;
    using MappingInfo = SC::MappingInfo;
    using ImplKey = SC::ImplKey;
    using AssocKey = SC::AssocKey;
    static std::string method_index_name(const OwnerId& o, std::string_view m) { return SC::method_index_name_(o, m); }
    static bool unsafe_fn(const FuncInfo& fi) { return SC::unsafe_fn_(fi); }
    static bool raw_self_fn(const FuncInfo& fi) { return SC::raw_self_fn_(fi); }
};

namespace sema_persist {
namespace {

using A = SemaPersistAccess;
using writ::MemHolder;


// ── Member lists: one per struct, in declaration order ──────────────────

template <class T> struct Fields {};
// A node key: the string itself (NK_STR), a map's keys or a set's elements
// (NK_KEYS), a map's values (NK_VALS).
enum { NK_NONE, NK_STR, NK_KEYS, NK_VALS };
template <class T, class M> struct Fld { const char* name; M T::* ptr; int nk = NK_NONE; };
#define F(m) Fld<S, decltype(S::m)>{#m, &S::m}
#define FK(m, k) Fld<S, decltype(S::m)>{#m, &S::m, k}
#define FIELDS(T, ...) \
    template <> struct Fields<T> { using S = T; static inline const auto list = std::tuple{__VA_ARGS__}; }

FIELDS(LogosTypeBuilder, F(kind), F(mut_ptr), F(pointee), F(lifetime), F(elem), F(arr_size),
       F(arr_size_var), F(struct_name), F(enum_name), F(pkg_name), F(type_args), F(lifetime_args),
       F(tuple_elems), F(closure_params), F(closure_ret), F(closure_captures), F(trait_name),
       F(type_var_name), F(assoc_base), F(assoc_type_name), F(gat_args), F(const_val));
FIELDS(TraitBound, F(trait_name), F(canonical_trait), F(identity_trait), F(trait_def), F(type_args),
       F(lifetime_args), F(hrtb_binders), F(assoc_eqs), F(assoc_bounds), F(fn_params), F(fn_ret),
       F(is_fn_family), F(fn_level), F(is_relaxed), F(unresolved_in_scope), F(on_ref_subject), F(is_ref_mut));
FIELDS(TypeParam, F(name), F(bounds), F(is_variadic), F(is_const), F(const_type), F(default_type),
       F(lifetime_outlives), F(implicit_sized), F(spelling));
FIELDS(Visibility, F(is_public), F(scope));
FIELDS(DefEntry, F(kind), F(package), F(name), F(vis));
FIELDS(Reexport, F(pkg), F(item), F(vis));
FIELDS(obl::AssocItem, F(name), F(type), F(params), F(lt_params), F(is_default));
FIELDS(MetaprogHandlerStage, F(trigger), F(hook_fn), F(def_ast_idx), F(def_source_file), F(implements), F(helpers));
FIELDS(MetaprogTargetStage, F(ast_idx), F(item_offset), F(trigger), F(target_name), F(home));
FIELDS(A::FieldInfo, F(name), F(type), F(vis), F(is_variadic), F(doc));
FIELDS(A::StructInfo, F(fields), F(type_params), F(lifetime_params), F(lifetime_outlives), F(vis),
       F(source_file), F(package), F(module_id), F(non_exhaustive), F(is_data_plain),
       F(is_annotation_type), F(must_use), F(def), F(is_tuple_struct), F(no_auto_drop),
       F(self_describing), F(rel_ptr), F(pinned), F(zone_mut), F(zoned2), F(borrow_carrying),
       F(non_null), F(is_union), F(repr_transparent), F(base_name), F(spec_patterns), F(doc),
       F(is_schema), F(schema_type_code), F(schema_fields), F(schema_keys), F(schema_defaults), F(schema_retired), F(is_schema_enum),
       F(schema_variants));
FIELDS(A::OwnerId, F(nominal), F(ref), F(shape));
FIELDS(A::FuncInfo, F(param_types), F(ret_type), F(owner_id), F(def), F(method_name), F(reg_seq),
       F(owner_self), F(type_params), F(is_vararg), FK(decl_key, NK_STR), F(rpit_written),
       F(impl_target_pattern), F(written_ref_slice), F(impl_tparam_count), F(lifetime_params),
       F(lifetime_outlives), F(vis), F(is_unsafe), F(target_features), F(concrete_where),
       F(is_extern), F(abi), F(is_fn_macro), F(fn_hints), F(is_token_macro), F(base_name),
       F(owner_struct), F(is_method), F(signature_key), F(symbol_name), F(source_file), F(package),
       F(unit_key), F(module_id), F(doc), F(trait_name), F(trait_package), F(trait_type_args),
       F(trait_lifetime_args), F(body_always_diverges), F(spec_default));
FIELDS(A::VariantInfo, F(name), F(value), F(payload_types), F(payload_field_names), F(is_variadic),
       F(is_struct_shape), F(doc));
FIELDS(A::EnumInfo, F(variants), F(vis), F(package), F(def), F(module_id),
       F(type_params), F(lifetime_params), F(backing_type), F(explicit_disc), F(doc), F(zoned2),
       F(must_use), F(borrow_carrying), F(non_exhaustive));
FIELDS(A::ParamBound, F(param_name), F(trait_name), F(canonical_trait), F(identity_trait), F(trait_def));
FIELDS(A::TraitMethodInfo, F(name), F(type_params), F(param_types), F(ret_type), F(has_default),
       F(is_unsafe), F(lifetime_params), F(lifetime_outlives), F(has_self_receiver),
       F(requires_sized_self), F(where_param_bounds), F(self_proj_bounds), F(default_ast),
       F(default_holder), F(fn_hints), F(doc), F(tparam_outlives), F(idl_param_names), F(idl_command));
FIELDS(A::AssocTypeInfo, F(name), F(bounds), F(type_params), F(default_type), F(doc));
FIELDS(A::AssocConstInfo, F(name), F(type), F(has_default), F(default_value_ast), F(type_ast), F(doc));
FIELDS(A::TraitInfo, F(name), F(vis), F(package), F(type_params),
       F(lifetime_params), F(methods), F(assoc_types), F(assoc_consts), F(supertraits), F(is_unsafe),
       F(is_auto), F(must_use), F(is_writ), F(is_interface), F(doc), F(predeclared), F(def));
FIELDS(A::ImplInfo, F(trait_name), F(target_type), F(is_unsafe), F(is_negative), F(target_typeref),
       F(impl_type_params), F(trait_type_args), F(trait_lifetime_args), F(impl_lifetime_params),
       F(impl_lifetime_outlives), F(doc), F(canonical_trait), F(trait_def), F(target_pkg), F(self_type),
       F(written_ref_slice), F(assoc_types), F(proj_where), F(assoc_consts), F(own_items), FK(impl_node, NK_STR), F(file),
       F(line), F(from_binary), F(module_id));
FIELDS(A::ImplItems, F(types), F(consts), FK(methods, NK_VALS), F(trait_type_args), F(lifetime_params),
       F(lifetime_outlives));
FIELDS(A::TypeAliasEntry, F(type), F(type_params), F(lifetime_params), F(package), F(vis), F(def), F(rhs_node),
       F(holder));
FIELDS(A::GenericConstEntry, F(type_params), F(value_node), F(holder));
// cached_value: a lazily filled LIR cache, never persisted (decodes empty).
FIELDS(A::AssocConstEntry, F(type), F(value_ast), F(doc), F(vis), F(package));
FIELDS(A::BlanketImpl, F(trait_name), F(target_typevar), F(bound_trait), F(extra_bounds),
       F(canonical_trait), F(canonical_bound_trait), F(canonical_extra_bounds), F(method_name),
       F(mangled_name), FK(impl_node, NK_STR), F(primary_assoc_eqs), F(extra_assoc_eqs));
FIELDS(A::TraitRelCol, F(name), F(ty), F(node));
FIELDS(A::TraitRelSig, F(rel), F(cols), F(file), F(line));
FIELDS(A::OpaqueDef, F(params), F(bounds), F(shown), F(captures_regions));
FIELDS(A::SourceRelOp, F(col), F(cmp), F(fn), F(exact));
FIELDS(A::SourceRelBind, F(trait_name), F(trait_key), F(rel), F(mat_fn), F(mat_module), F(ops),
       F(size_fn), F(ord_col), F(uniq_cols), F(ndv), F(aggs), F(est_cols), F(est_fn), F(cols));
FIELDS(A::MappingInfo, F(src_param_name), F(src_param_type), F(body_text), F(nrels), F(pub_mask),
       F(enrichable), F(type_param), F(bound), F(vis), F(package), F(module_id),
       F(scalars));
FIELDS(A::ImplKey, F(trait_def), F(target));
FIELDS(A::AssocKey, F(trait_def), F(targs), F(target), F(name));
// wstatic_registry, wstatic_cfgs and synth_field_name_pool are handled outside the list.
FIELDS(SemaCheckerSnapshot, F(structs), F(datatypes), F(struct_specs_sema), F(explicit_type_codes),
       F(enums), F(funcs), F(func_overloads), F(generic_funcs), F(generic_overloads), FK(decl_symbols, NK_KEYS),
       FK(impl_self_by_node, NK_KEYS), FK(impl_items_by_node, NK_KEYS), FK(impl_unsized_self, NK_KEYS), F(type_aliases),
       F(module_consts), F(module_const_values), F(generic_consts), F(traits), F(defs), F(impls),
       F(impls_all), F(assoc_const_impls), F(impl_assoc_consts), F(blanket_impls), F(metaprog_handlers),
       F(metaprog_targets), F(copy_types), F(conditional_copy), F(pkg_reexports), F(pub_variant_aliases),
       F(pub_item_aliases), F(trait_rels), F(opaque_defs), F(opaque_hidden), F(source_impls), F(mappings), F(builtin_sources_seeded),
       F(first_struct_decl), F(module_statics), F(module_static_muts), F(module_extern_statics),
       F(collected_holders));
#undef FIELDS
#undef FK
#undef F

template <class T> concept Record = requires { Fields<T>::list; };

// A member added to a struct without its list fails here.
struct AnyInit { template <class T> operator T() const; };
template <class T, class... X> constexpr size_t field_count() {
    if constexpr (requires { T{X{}..., AnyInit{}}; }) return field_count<T, X..., AnyInit>();
    else return sizeof...(X);
}
template <class T> constexpr size_t listed() { return std::tuple_size_v<std::decay_t<decltype(Fields<T>::list)>>; }
#define CHECK_COUNT(T, extra) static_assert(field_count<T>() == listed<T>() + (extra), #T)
CHECK_COUNT(LogosTypeBuilder, 0); CHECK_COUNT(TraitBound, 0); CHECK_COUNT(TypeParam, 0);
CHECK_COUNT(Visibility, 0); CHECK_COUNT(Reexport, 0); CHECK_COUNT(DefEntry, 0); CHECK_COUNT(obl::AssocItem, 0); CHECK_COUNT(MetaprogHandlerStage, 0);
CHECK_COUNT(MetaprogTargetStage, 0); CHECK_COUNT(A::FieldInfo, 0); CHECK_COUNT(A::StructInfo, 0);
CHECK_COUNT(A::OwnerId, 0); CHECK_COUNT(A::FuncInfo, 1); CHECK_COUNT(A::VariantInfo, 0);
CHECK_COUNT(A::EnumInfo, 0); CHECK_COUNT(A::ParamBound, 0); CHECK_COUNT(A::TraitMethodInfo, 0);
CHECK_COUNT(A::AssocTypeInfo, 0); CHECK_COUNT(A::AssocConstInfo, 0); CHECK_COUNT(A::TraitInfo, 0);
CHECK_COUNT(A::ImplInfo, 0); CHECK_COUNT(A::ImplItems, 0); CHECK_COUNT(A::TypeAliasEntry, 0);
CHECK_COUNT(A::GenericConstEntry, 0); CHECK_COUNT(A::AssocConstEntry, 1); CHECK_COUNT(A::BlanketImpl, 0);
CHECK_COUNT(A::TraitRelCol, 0); CHECK_COUNT(A::TraitRelSig, 0); CHECK_COUNT(A::OpaqueDef, 0); CHECK_COUNT(A::SourceRelOp, 0);
CHECK_COUNT(A::SourceRelBind, 0); CHECK_COUNT(A::MappingInfo, 0); CHECK_COUNT(A::ImplKey, 0);
CHECK_COUNT(A::AssocKey, 0); CHECK_COUNT(SemaCheckerSnapshot, 3);
#undef CHECK_COUNT

// ── Shape traits ────────────────────────────────────────────────────────

template <class T> struct is_seq : std::false_type {};
template <class T> struct is_seq<std::vector<T>> : std::true_type {};
template <class T> struct is_seq<std::deque<T>> : std::true_type {};
template <class T> struct is_pair : std::false_type {};
template <class X, class Y> struct is_pair<std::pair<X, Y>> : std::true_type {};
template <class T> struct is_opt : std::false_type {};
template <class T> struct is_opt<std::optional<T>> : std::true_type {};
template <class T> struct is_lazy : std::false_type {};
template <class V> struct is_lazy<LazyFnMap<V>> : std::true_type {};
template <class V> struct is_lazy<LazyKeyMap<V>> : std::true_type {};
template <class T> concept MapLike = requires { typename T::key_type; typename T::mapped_type; };
template <class T> concept SetLike = requires { typename T::key_type; } && !MapLike<T>
                                     && !std::is_same_v<T, std::string>;
template <class T> concept HolderPtr = std::is_same_v<T, MemHolder*> || std::is_same_v<T, const MemHolder*>;
template <class> inline constexpr bool always_false = false;

// ── Writ form ───────────────────────────────────────────────────────────
// A record or a sequence is an ObjectArray (a record positional by its member
// list); a map [k, v, k, v, ...] and a set [k, ...], sorted by key; an empty
// string or sequence is null. An integer is a Pod (boxed past 56 bits), a
// string an ArenaString. An AST reference (ResourceID) and a type (table id)
// are packed ints `tag << 40 | id`; a node key is [id, suffix] (id alone
// without one); an AST value is a Pod as is, a node [id].

template <class K> std::string key_str(const K& k) {
    if constexpr (std::is_same_v<K, std::string>) return std::format("\"{}\"", k);
    else if constexpr (std::is_integral_v<K>) return std::to_string(k);
    else if constexpr (std::is_same_v<K, DefId>) return std::format("#{:x}", k.v);
    else if constexpr (HolderPtr<K>) return std::format("{}", static_cast<const void*>(k));
    else if constexpr (Record<K>) {
        std::string r = "{";
        std::apply([&](auto&... f) { ((r += (r.size() > 1 ? "," : "") + key_str(k.*(f.ptr))), ...); },
                   Fields<K>::list);
        return r + "}";
    } else static_assert(always_false<K>);
}

constexpr uint64_t kIdBits = 40;
uint64_t pack_id(uint64_t id, std::string& err) {
    const uint64_t tag = id >> 56, v = id & (kResourceIdLimit - 1);
    if ((v >> kIdBits) || tag >= (1u << 15)) {
        if (err.empty()) err = std::format("id {:#x} does not pack", id);
        return 0;
    }
    return tag << kIdBits | v;
}
uint64_t unpack_id(uint64_t p) { return (p >> kIdBits) << 56 | (p & ((1ull << kIdBits) - 1)); }
writ::AnyVal ref_to(const void* p) { writ::AnyVal v; v.set_ref(p); return v; }

struct Enc {
    writ::Writ& doc;
    const Codec& c;
    int nk = NK_NONE;
    bool split_fns = false;   // a section's fragment: its functions are in the archive's maps
    std::vector<const MemHolder*> holders;
    std::string err;
    std::unordered_set<const uint8_t*> types;
    std::unordered_map<std::string, const void*> strs;   // interned in the document
    Enc(writ::Writ& d, const Codec& cd) : doc(d), c(cd) {}

    writ::AnyVal num(int64_t v) {
        auto r = doc.make_int(v);
        if (!r) { if (err.empty()) err = "out of document memory"; return {}; }
        return *r;
    }
    writ::AnyVal str(std::string_view s) {
        if (s.empty()) return {};
        auto [it, fresh] = strs.try_emplace(std::string(s), nullptr);
        if (fresh) {
            auto p = writ::ArenaString::create(doc.holder()->arena(), s);
            if (!p) { if (err.empty()) err = "out of document memory"; return {}; }
            it->second = *p;
        }
        return ref_to(it->second);
    }
    writ::AnyVal arr(const std::vector<writ::AnyVal>& xs) {
        if (xs.empty()) return {};
        auto a = writ::ObjectArray::create(doc.holder()->arena(), xs.size());
        if (!a) { if (err.empty()) err = "out of document memory"; return {}; }
        for (auto& x : xs) (void)(*a)->push_back(x, doc.holder()->arena());
        return ref_to(*a);
    }
    writ::AnyVal id(uint64_t v) { return v ? num(int64_t(pack_id(v, err))) : writ::AnyVal{}; }
    writ::AnyVal ref(const MemHolder* h, const void* node) {
        if (!h) return {};
        const uint64_t i = c.id(h, node);
        if ((i & (kResourceIdLimit - 1)) == 0 && err.empty()) err = std::format("resource id {} out of range", i);
        return id(i);
    }
    const MemHolder* holder_of_addr(const uint8_t* p) const {
        for (auto* h : holders)
            if (h->arena().contains(p)) return h;
        return nullptr;
    }
    writ::AnyVal type(TypeRef t) {
        if (!t) return {};
        types.insert(t.addr());
        const uint64_t i = c.type_id(t);
        if (!i && err.empty()) err = std::format("type `{}` has no reference", type_str(t));
        return id(i);
    }
};

template <class T> writ::AnyVal enc(Enc& e, const T& v);

// "" -> null; otherwise [ResourceID, suffix], the id alone without a suffix.
writ::AnyVal enc_node_key(Enc& e, std::string_view s) {
    if (s.empty()) return {};
    const MemHolder* h = nullptr;
    const uint8_t* node = nullptr;
    std::string_view sfx;
    if (!e.c.parse(s, h, node, sfx) || !h || !node) {
        if (e.err.empty()) e.err = std::format("node key `{}` names no known node", s);
        return {};
    }
    writ::AnyVal r = e.ref(h, node);
    return sfx.empty() ? r : e.arr({r, e.str(sfx)});
}

template <class T> writ::AnyVal enc(Enc& e, const T& v) {
    if constexpr (std::is_same_v<T, bool> || std::is_enum_v<T> || std::is_integral_v<T>) return e.num(int64_t(v));
    else if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view>)
        return e.nk == NK_STR ? enc_node_key(e, v) : e.str(v);
    else if constexpr (std::is_same_v<T, DefId>) return e.num(int64_t(v.v));
    else if constexpr (std::is_same_v<T, TypeRef>) return e.type(v);
    else if constexpr (HolderPtr<T>) return e.ref(v, nullptr);
    else if constexpr (std::is_same_v<T, writ::TinyMapView>) return v.ptr() ? e.ref(v.holder(), v.ptr()) : writ::AnyVal{};
    else if constexpr (std::is_same_v<T, writ::AnyVal>) {
        if (v.is_null() || v.is_pod()) return v;
        const MemHolder* h = e.holder_of_addr(v.resolve());
        if (!h && e.err.empty()) e.err = "an AST pointer lies in no known holder";
        return e.arr({e.ref(h, v.resolve())});
    } else if constexpr (std::is_same_v<T, DefTable>) {
        std::vector<const std::pair<const uint64_t, DefEntry>*> es;
        for (auto& p : v.entries()) es.push_back(&p);
        std::sort(es.begin(), es.end(), [](auto* a, auto* b) { return a->first < b->first; });
        std::vector<writ::AnyVal> out;
        for (auto* p : es) { out.push_back(e.num(int64_t(p->first))); out.push_back(enc(e, p->second)); }
        return e.arr(out);
    } else if constexpr (is_pair<T>::value) return e.arr({enc(e, v.first), enc(e, v.second)});
    else if constexpr (is_opt<T>::value) return v ? e.arr({enc(e, *v)}) : writ::AnyVal{};
    else if constexpr (is_seq<T>::value) {
        std::vector<writ::AnyVal> out;
        out.reserve(v.size());
        for (auto& x : v) out.push_back(enc(e, x));
        return e.arr(out);
    } else if constexpr (is_lazy<T>::value) return enc(e, v.materialized());
    else if constexpr (MapLike<T> || SetLike<T>) {
        // Sorted by key: the document does not depend on hash order.
        const int k = std::exchange(e.nk, NK_NONE);
        std::vector<std::pair<std::string, const typename T::value_type*>> es;
        es.reserve(v.size());
        for (auto& x : v) {
            if constexpr (MapLike<T>) es.emplace_back(key_str(x.first), &x);
            else es.emplace_back(key_str(x), &x);
        }
        std::sort(es.begin(), es.end(), [](auto& a, auto& b) { return a.first < b.first; });
        std::vector<writ::AnyVal> out;
        out.reserve(es.size() * (MapLike<T> ? 2 : 1));
        for (auto& [_, x] : es) {
            e.nk = k == NK_KEYS ? NK_STR : NK_NONE;
            if constexpr (MapLike<T>) {
                out.push_back(enc(e, x->first));
                e.nk = k == NK_VALS ? NK_STR : NK_NONE;
                out.push_back(enc(e, x->second));
            } else out.push_back(enc(e, *x));
        }
        e.nk = NK_NONE;
        return e.arr(out);
    } else if constexpr (Record<T>) {
        std::vector<writ::AnyVal> out;
        std::apply([&](auto&... f) {
            ([&] {
                e.nk = f.nk;
                if constexpr (is_lazy<std::decay_t<decltype(v.*(f.ptr))>>::value)
                    out.push_back(e.split_fns ? writ::AnyVal{} : enc(e, v.*(f.ptr)));
                else out.push_back(enc(e, v.*(f.ptr)));
                e.nk = NK_NONE;
            }(), ...);
        }, Fields<T>::list);
        return e.arr(out);
    } else static_assert(always_false<T>, "no codec for this type");
}

// ── Reading in place ────────────────────────────────────────────────────

struct Dec {
    const Codec& c;
    int nk = NK_NONE;
    std::string err;
    explicit Dec(const Codec& cd) : c(cd) {}
    bool ok() const { return err.empty(); }
    void fail(std::string m) { if (err.empty()) err = std::move(m); }
    uint32_t tag(writ::AnyVal v) const { return writ::TypeTag::read_before(v.resolve()).type_code(); }
    int64_t num(writ::AnyVal v) {
        if (v.is_pod()) return v.as_i56();
        if (v.is_ref() && tag(v) == writ::tc::I64) {
            int64_t r;
            std::memcpy(&r, v.resolve(), sizeof r);
            return r;
        }
        fail("an integer expected");
        return 0;
    }
    std::string_view str(writ::AnyVal v) {
        if (v.is_null()) return {};
        if (v.is_ref() && tag(v) == writ::tc::STRING) return v.as_ptr<const writ::ArenaString>()->view();
        fail("a string expected");
        return {};
    }
    // null: an empty sequence.
    const writ::ObjectArray* arr(writ::AnyVal v) {
        if (v.is_null()) return nullptr;
        if (v.is_ref() && tag(v) == writ::tc::ARRAY) return reinterpret_cast<const writ::ObjectArray*>(v.resolve());
        fail("an array expected");
        return nullptr;
    }
    uint64_t id(writ::AnyVal v) { return v.is_null() ? 0 : unpack_id(uint64_t(num(v))); }
    std::pair<MemHolder*, const uint8_t*> ref(writ::AnyVal v) {
        const uint64_t i = id(v);
        if (i == 0) return {nullptr, nullptr};
        auto r = c.of(i);
        if (!r.first) fail(std::format("unresolved resource id {:#x}", i));
        return r;
    }
};

template <class T> void dec(Dec& d, writ::AnyVal in, T& v) {
    if constexpr (std::is_same_v<T, bool>) v = d.num(in) != 0;
    else if constexpr (std::is_enum_v<T> || std::is_integral_v<T>) v = T(d.num(in));
    else if constexpr (std::is_same_v<T, std::string>) {
        if (d.nk != NK_STR) { v = d.str(in); return; }
        writ::AnyVal r = in, sfx;
        if (in.is_ref() && d.tag(in) == writ::tc::ARRAY) {
            auto* a = d.arr(in);
            if (a->size() != 2) return d.fail("a node key expected");
            r = a->get(0);
            sfx = a->get(1);
        }
        auto [h, node] = d.ref(r);
        if (h) v = d.c.render(h, node).append(d.str(sfx));
        else v.clear();
    } else if constexpr (std::is_same_v<T, std::string_view>) v = d.str(in);   // the document lives for the process
    else if constexpr (std::is_same_v<T, DefId>) v.v = uint64_t(d.num(in));
    else if constexpr (std::is_same_v<T, TypeRef>) {
        const uint64_t i = d.id(in);
        v = i ? d.c.type_of(i) : TypeRef{};
        if (i && !v) d.fail(std::format("unresolved type reference {:#x}", i));
    } else if constexpr (HolderPtr<T>) v = d.ref(in).first;
    else if constexpr (std::is_same_v<T, writ::TinyMapView>) {
        auto [h, node] = d.ref(in);
        v = h ? writ::TinyMapView(reinterpret_cast<writ::TinyObjectMap*>(const_cast<uint8_t*>(node)), h)
              : writ::TinyMapView{};
    } else if constexpr (std::is_same_v<T, writ::AnyVal>) {
        if (in.is_null() || in.is_pod()) { v = in; return; }
        auto* a = d.arr(in);
        if (!a || a->size() != 1) return d.fail("an AST value expected");
        auto [h, node] = d.ref(a->get(0));
        if (h) v.set_ref(node);
        else v = writ::AnyVal{};
    } else if constexpr (std::is_same_v<T, DefTable>) {
        auto* a = d.arr(in);
        for (uint64_t i = 0; a && i + 1 < a->size() && d.ok(); i += 2) {
            DefEntry de;
            dec(d, a->get(i + 1), de);
            v.restore(uint64_t(d.num(a->get(i))), std::move(de));
        }
    } else if constexpr (is_pair<T>::value) {
        if constexpr (std::is_const_v<typename T::first_type>) static_assert(always_false<T>);
        auto* a = d.arr(in);
        if (!a || a->size() != 2) return d.fail("a pair expected");
        dec(d, a->get(0), v.first);
        dec(d, a->get(1), v.second);
    } else if constexpr (is_opt<T>::value) {
        if (in.is_null()) { v.reset(); return; }
        auto* a = d.arr(in);
        if (!a || a->size() != 1) return d.fail("an optional expected");
        v.emplace();
        dec(d, a->get(0), *v);
    } else if constexpr (is_seq<T>::value) {
        v.clear();
        auto* a = d.arr(in);
        const uint64_t n = a ? a->size() : 0;
        if constexpr (requires { v.reserve(n); }) v.reserve(n);
        for (uint64_t i = 0; i < n && d.ok(); ++i) { v.emplace_back(); dec(d, a->get(i), v.back()); }
    } else if constexpr (is_lazy<T>::value) {
        typename T::Map m;
        dec(d, in, m);
        v = std::move(m);
    } else if constexpr (MapLike<T>) {
        v.clear();
        const int nk = std::exchange(d.nk, NK_NONE);
        auto* a = d.arr(in);
        const uint64_t n = a ? a->size() : 0;
        if (n % 2) return d.fail("a map of odd length");
        if constexpr (requires { v.reserve(n); }) v.reserve(n / 2);
        for (uint64_t i = 0; i < n && d.ok(); i += 2) {
            typename T::key_type k{};
            typename T::mapped_type m{};
            d.nk = nk == NK_KEYS ? NK_STR : NK_NONE;
            dec(d, a->get(i), k);
            d.nk = nk == NK_VALS ? NK_STR : NK_NONE;
            dec(d, a->get(i + 1), m);
            d.nk = NK_NONE;
            if (auto [it, fresh] = v.try_emplace(std::move(k), std::move(m)); !fresh) {
                if constexpr (std::is_same_v<typename T::key_type, std::string>)
                    d.fail("duplicate map key `" + it->first + "`");
                else d.fail("duplicate map key");
            }
        }
    } else if constexpr (SetLike<T>) {
        v.clear();
        const int nk = std::exchange(d.nk, NK_NONE);
        auto* a = d.arr(in);
        for (uint64_t i = 0; a && i < a->size() && d.ok(); ++i) {
            typename T::key_type k{};
            d.nk = nk == NK_KEYS ? NK_STR : NK_NONE;
            dec(d, a->get(i), k);
            d.nk = NK_NONE;
            if (!v.insert(std::move(k)).second) d.fail("duplicate set element");
        }
    } else if constexpr (Record<T>) {
        auto* a = d.arr(in);
        constexpr size_t n = std::tuple_size_v<std::decay_t<decltype(Fields<T>::list)>>;
        if (!a || a->size() != n) return d.fail("a record of the wrong length");
        size_t i = 0;
        std::apply([&](auto&... f) {
            ((d.ok() && (d.nk = f.nk, dec(d, a->get(i++), v.*(f.ptr)), d.nk = NK_NONE,
                         d.ok() || (d.err += std::string(" < ") + f.name, false))),
             ...);
        }, Fields<T>::list);
    } else static_assert(always_false<T>, "no codec for this type");
}

// ── Structural equality ─────────────────────────────────────────────────

struct Eq {
    std::string path;
    std::string* diff;
    bool no(std::string_view what) {
        if (diff) *diff = path + (what.empty() ? "" : ": ") + std::string(what);
        return false;
    }
};

template <class T> bool eq(Eq& q, const T& a, const T& b) {
    if constexpr (std::is_same_v<T, TypeRef>) {
        if (a == b) return true;
        return q.no(std::format("type `{}` vs `{}`", a ? type_str(a) : "null", b ? type_str(b) : "null"));
    } else if constexpr (std::is_same_v<T, writ::TinyMapView>) {
        return (a.holder() == b.holder() && a.ptr() == b.ptr()) || q.no("AST node");
    } else if constexpr (std::is_same_v<T, writ::AnyVal>) {
        bool same = a.is_ref() ? (b.is_ref() && a.resolve() == b.resolve()) : a.raw() == b.raw();
        return same || q.no("AST value");
    } else if constexpr (std::is_same_v<T, DefTable>) {
        return eq(q, a.entries(), b.entries());
    } else if constexpr (std::is_same_v<T, DefId> || std::is_arithmetic_v<T> || std::is_enum_v<T> ||
                         std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view> ||
                         HolderPtr<T>) {
        if (a == b) return true;
        if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view>)
            return q.no(std::format("\"{}\" vs \"{}\"", a, b));
        else return q.no("value");
    } else if constexpr (is_pair<T>::value) {
        size_t n = q.path.size();
        q.path += ".first";
        if (!eq(q, a.first, b.first)) return false;
        q.path.resize(n);
        q.path += ".second";
        if (!eq(q, a.second, b.second)) return false;
        q.path.resize(n);
        return true;
    } else if constexpr (is_opt<T>::value) {
        if (a.has_value() != b.has_value()) return q.no("optional presence");
        return !a || eq(q, *a, *b);
    } else if constexpr (is_seq<T>::value) {
        if (a.size() != b.size()) return q.no(std::format("size {} vs {}", a.size(), b.size()));
        size_t n = q.path.size();
        for (size_t i = 0; i < a.size(); ++i) {
            q.path += std::format("[{}]", i);
            if (!eq(q, a[i], b[i])) return false;
            q.path.resize(n);
        }
        return true;
    } else if constexpr (is_lazy<T>::value) {
        return eq(q, a.materialized(), b.materialized());
    } else if constexpr (MapLike<T> || SetLike<T>) {
        size_t n = q.path.size();
        for (auto& x : a) {
            const auto& k = [&]() -> const auto& { if constexpr (MapLike<T>) return x.first; else return x; }();
            q.path += "[" + key_str(k) + "]";
            auto it = b.find(k);
            if (it == b.end()) return q.no("missing on the right");
            if constexpr (MapLike<T>) if (!eq(q, x.second, it->second)) return false;
            q.path.resize(n);
        }
        if (a.size() != b.size()) return q.no(std::format("size {} vs {}", a.size(), b.size()));
        return true;
    } else if constexpr (Record<T>) {
        size_t n = q.path.size();
        bool ok = true;
        std::apply([&](auto&... f) {
            ((ok = ok && [&] {
                q.path += std::string(".") + f.name;
                if (!eq(q, a.*(f.ptr), b.*(f.ptr))) return false;
                q.path.resize(n);
                return true;
            }()), ...);
        }, Fields<T>::list);
        return ok;
    } else static_assert(always_false<T>, "no equality for this type");
}

}  // namespace

std::unique_ptr<SemaCheckerSnapshot> decode_snapshot(writ::AnyVal frag, const Codec& c, std::string* err) {
    Dec d(c);
    auto s = std::make_unique<SemaCheckerSnapshot>();
    std::vector<uint64_t> wkeys;
    const writ::ObjectArray* a = d.arr(frag);
    if (!a || a->size() != 2) d.fail("not a sema snapshot");
    else {
        dec(d, a->get(0), *s);
        dec(d, a->get(1), wkeys);
    }
    if (!d.ok()) { if (err) *err = d.err; return nullptr; }
    return s;
}

bool snapshots_equal(const SemaCheckerSnapshot& a, const SemaCheckerSnapshot& b, std::string* first_diff) {
    Eq q{{}, first_diff};
    if (!eq(q, a, b)) return false;
    return true;
}

// ── Split by package ────────────────────────────────────────────────────

namespace {

using Snap = SemaCheckerSnapshot;
constexpr std::string_view kUnknown = "\x01?";

struct Splitter {
    const Snap& s;
    const Attribution& a;
    const std::function<bool(const std::string&)>& keep;
    std::unordered_map<std::string, std::unique_ptr<Snap>> out;
    std::unordered_map<Snap*, std::unordered_map<uint32_t, uint32_t>> assoc_ix;
    std::unordered_map<std::string, std::vector<std::string>> name_pkgs;   // a bare def's packages

    Snap* frag(const std::string& pkg) {
        if (!keep(pkg)) return nullptr;
        auto& p = out[pkg];
        if (!p) p = std::make_unique<Snap>();
        return p.get();
    }
    // "\x02name": a bare (package-less) def goes wherever a def of that name is.
    template <class Fn> void each(const std::string& pkg, Fn&& fn) {
        if (!pkg.starts_with('\x02')) { if (Snap* f = frag(pkg)) fn(f); return; }
        auto it = name_pkgs.find(pkg.substr(1));
        if (it == name_pkgs.end()) { if (Snap* f = frag(std::string())) fn(f); return; }
        for (auto& p : it->second) if (Snap* f = frag(p)) fn(f);
    }
    Snap* to(const std::string& pkg) { return frag(pkg); }
    std::string of_key(std::string_view k) const {
        auto* h = k.empty() ? nullptr : a.holder_of_key(k);
        return h ? a.pkg_of_holder(h) : std::string(kUnknown);
    }
    std::string of_def(DefId d) const {
        auto it = s.defs.entries().find(d.v);
        if (it == s.defs.entries().end()) return std::string(kUnknown);
        return it->second.package.empty() ? "\x02" + it->second.name : it->second.package;
    }
    // An impl without a node of its own (an alias entry, a reference spelling of
    // its target): the home of the same trait's impl whose target it spells.
    std::string of_impl(const A::ImplKey& k, const A::ImplInfo& v) const {
        if (!v.impl_node.empty()) return of_key(v.impl_node);
        for (auto& [ok, ov] : s.impls)
            if (ok.trait_def == k.trait_def && !ov.impl_node.empty() && ok.target.size() < k.target.size() &&
                k.target.ends_with(ok.target) && ov.trait_type_args == v.trait_type_args && ov.doc == v.doc)
                return of_key(ov.impl_node);
        return std::string(kUnknown);
    }
    static std::string prefix(std::string_view k) {
        auto p = k.rfind("::");
        return p == std::string_view::npos ? std::string() : std::string(k.substr(0, p));
    }
    // An impl's constants index impl_assoc_consts: copy the entries, rebase.
    void rebase(Snap* f, std::vector<std::pair<std::string, uint32_t>>& v) {
        auto& m = assoc_ix[f];
        for (auto& [_, ix] : v) {
            auto [it, fresh] = m.try_emplace(ix, uint32_t(f->impl_assoc_consts.size()));
            if (fresh) f->impl_assoc_consts.push_back(s.impl_assoc_consts.at(ix));
            ix = it->second;
        }
    }
    template <class M, class P> void by(const M& src, M Snap::* dst, P pkg) {
        for (auto& x : src) each(pkg(x), [&](Snap* f) { (f->*dst).insert(x); });
    }
    // A function declared in an AST the archive does not carry (a metaprog thunk) has no home.
    std::string fn_home(const A::FuncInfo& fi) const {
        return fi.decl_key.empty() || of_key(fi.decl_key) != kUnknown ? fi.package : std::string(kUnknown);
    }
    std::optional<std::string> fn_pkg(const std::string& sym) const {
        if (auto it = s.funcs.find(sym); it != s.funcs.end()) return fn_home(it->second);
        if (auto g = s.generic_funcs.find(sym); g != s.generic_funcs.end()) return fn_home(g->second);
        return std::nullopt;
    }
    template <class M> void overloads(const M& src, M Snap::* dst) {
        for (auto& [name, syms] : src)
            for (auto& sym : syms)
                if (Snap* f = to(fn_pkg(sym).value_or(std::string(kUnknown)))) (f->*dst)[name].push_back(sym);
    }

    void run() {
        for (auto& [_, e] : s.defs.entries())
            if (!e.package.empty()) {
                auto& v = name_pkgs[e.name];
                if (std::find(v.begin(), v.end(), e.package) == v.end()) v.push_back(e.package);
            }
        by(s.structs, &Snap::structs, [](auto& x) { return x.second.package; });
        by(s.datatypes, &Snap::datatypes, [](auto& x) { return x.second.package; });
        by(s.struct_specs_sema, &Snap::struct_specs_sema, [](auto& x) { return x.second.package; });
        by(s.explicit_type_codes, &Snap::explicit_type_codes, [](auto& x) { return prefix(x.first); });
        by(s.enums, &Snap::enums, [](auto& x) { return x.second.package; });
        for (auto m : {&Snap::funcs, &Snap::generic_funcs})
            for (auto& x : (s.*m).materialized())
                each(fn_home(x.second), [&](Snap* f) { (f->*m).materialized().insert(x); });
        overloads(s.func_overloads, &Snap::func_overloads);
        overloads(s.generic_overloads, &Snap::generic_overloads);
        // A trait's default method declared for an impl: its node is the trait's, its symbol the impl's.
        for (auto& x : s.decl_symbols.materialized())
            each(fn_pkg(x.second).value_or(of_key(x.first)), [&](Snap* f) { f->decl_symbols.materialized().insert(x); });
        by(s.impl_self_by_node, &Snap::impl_self_by_node, [&](auto& x) { return of_key(x.first); });
        by(s.impl_unsized_self, &Snap::impl_unsized_self, [&](auto& x) { return of_key(x); });
        for (auto& [k, v] : s.impl_items_by_node)
            if (Snap* f = to(of_key(k))) rebase(f, f->impl_items_by_node.emplace(k, v).first->second.consts);
        // An alias of no package and AST (a WritStatic const's binding): the package of its const.
        std::unordered_map<std::string, std::set<std::string>> const_pkgs;
        for (auto& [k, _] : s.module_consts)
            if (auto p = k.rfind("::"); p != std::string::npos) const_pkgs[k.substr(p + 2)].insert(k.substr(0, p));
        by(s.type_aliases, &Snap::type_aliases, [&](auto& x) {
            if (x.second.holder) return a.pkg_of_holder(x.second.holder);
            if (!x.second.package.empty()) return x.second.package;
            auto c = const_pkgs.find(x.first.substr(x.first.rfind(':') + 1));
            return c != const_pkgs.end() && c->second.size() == 1 ? *c->second.begin() : std::string();
        });
        by(s.module_consts, &Snap::module_consts, [](auto& x) { return prefix(x.first); });
        by(s.module_const_values, &Snap::module_const_values, [](auto& x) { return prefix(x.first); });
        by(s.generic_consts, &Snap::generic_consts, [&](auto& x) {
            return x.second.holder ? a.pkg_of_holder(x.second.holder) : prefix(x.first); });
        by(s.traits, &Snap::traits, [](auto& x) { return x.second.package; });
        for (auto& [id, e] : s.defs.entries())
            each(e.package.empty() ? "\x02" + e.name : e.package, [&](Snap* f) { f->defs.restore(id, e); });
        for (auto& [k, v] : s.impls)
            if (Snap* f = to(of_impl(k, v))) rebase(f, f->impls.emplace(k, v).first->second.assoc_consts);
        for (auto& [k, vs] : s.impls_all)
            for (auto& v : vs)
                if (Snap* f = to(of_impl(k, v))) {
                    f->impls_all[k].push_back(v);
                    rebase(f, f->impls_all[k].back().assoc_consts);
                }
        by(s.assoc_const_impls, &Snap::assoc_const_impls, [&](auto& x) {
            if (x.first.trait_def.v) {
                auto it = s.impls_all.find({x.first.trait_def, x.first.target});
                if (it != s.impls_all.end() && !it->second.empty()) return of_key(it->second.front().impl_node);
            }
            return x.second.value_ast.is_ref() ? a.pkg_of_addr(x.second.value_ast.resolve())
                                               : std::string(kUnknown);
        });
        for (auto& b : s.blanket_impls)
            if (Snap* f = to(of_key(b.impl_node))) f->blanket_impls.push_back(b);
        for (auto& m : s.metaprog_handlers)
            if (Snap* f = to(a.pkg_of_file(m.def_source_file))) f->metaprog_handlers.push_back(m);
        by(s.copy_types, &Snap::copy_types, [&](DefId d) { return of_def(d); });
        by(s.conditional_copy, &Snap::conditional_copy, [&](auto& x) { return of_def(x.first); });
        by(s.pkg_reexports, &Snap::pkg_reexports, [](auto& x) { return x.first; });
        by(s.pub_variant_aliases, &Snap::pub_variant_aliases, [](auto& x) { return x.first; });
        by(s.pub_item_aliases, &Snap::pub_item_aliases, [](auto& x) { return x.first; });
        by(s.trait_rels, &Snap::trait_rels, [&](auto& x) { return of_def(x.first); });
        auto opaque_pkg = [](auto& x) {   // `impl#<pkg>::<signature>#<n>`
            const auto p = x.first.find("::");
            return p == std::string::npos ? std::string() : x.first.substr(5, p - 5);
        };
        by(s.opaque_defs, &Snap::opaque_defs, opaque_pkg);
        by(s.opaque_hidden, &Snap::opaque_hidden, opaque_pkg);
        for (auto& [k, vs] : s.source_impls)
            for (auto& v : vs)
                if (Snap* f = to(!v.mat_module.empty() ? v.mat_module : prefix(k))) f->source_impls[k].push_back(v);
        by(s.mappings, &Snap::mappings, [](auto& x) { return x.second.package; });
        if (Snap* f = to(std::string())) f->builtin_sources_seeded = s.builtin_sources_seeded;
        by(s.first_struct_decl, &Snap::first_struct_decl, [&](auto& x) { return a.pkg_of_holder(x.second.holder()); });
        by(s.module_statics, &Snap::module_statics, [](auto& x) { return prefix(x.first); });
        by(s.module_static_muts, &Snap::module_static_muts, [](auto& x) { return prefix(x); });
        by(s.module_extern_statics, &Snap::module_extern_statics, [](auto& x) { return prefix(x); });
    }
};

// ── Merge ───────────────────────────────────────────────────────────────

template <class T> void merge(T& d, T&& s, bool acc = false) {
    if constexpr (std::is_same_v<T, DefTable>) {
        for (auto& [id, e] : s.entries()) d.restore(id, e);
    } else if constexpr (std::is_same_v<T, bool>) d = d || s;
    else if constexpr (is_seq<T>::value) {
        for (auto& x : s) d.push_back(std::move(x));
    } else if constexpr (is_lazy<T>::value) {
        merge(d.materialized(), std::move(s.materialized()), acc);
    } else if constexpr (MapLike<T>) {
        // Nodes move between the maps: no key or value is copied.
        while (!s.empty()) {
            auto r = d.insert(s.extract(s.begin()));
            if (r.inserted) continue;
            using V = typename T::mapped_type;
            auto& v = r.node.mapped();
            if constexpr (is_seq<V>::value) { if (acc) merge(r.position->second, std::move(v)); }
            else if constexpr (MapLike<V> || SetLike<V>) merge(r.position->second, std::move(v));
            else r.position->second = std::move(v);
        }
    } else if constexpr (SetLike<T>) {
        while (!s.empty()) d.insert(s.extract(s.begin()));
    } else static_assert(always_false<T>, "no merge for this type");
}

// ── Dump ────────────────────────────────────────────────────────────────

struct Dump {
    const std::function<std::string(const MemHolder*)>& name;
    const std::vector<const MemHolder*>& holders;
    std::string at(const uint8_t* p) const {
        for (auto* h : holders)
            if (h->arena().contains(p))
                return std::format("{}:{}", name(h), const_cast<MemHolder*>(h)->resource_ids().id_of(p));
        return "<addr?>";
    }
    template <class T> std::string txt(const T& v, int depth = 0) const {
        if constexpr (std::is_same_v<T, bool>) return v ? "T" : "F";
        else if constexpr (std::is_enum_v<T>) return std::to_string(int64_t(v));
        else if constexpr (std::is_arithmetic_v<T>) return std::to_string(v);
        else if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view>) {
            std::string r = "\"";
            for (char ch : v) r += ch == '\n' ? std::string("\\n") : std::string(1, ch);
            return r + "\"";
        } else if constexpr (std::is_same_v<T, DefId>) return std::format("#{:x}", v.v);
        else if constexpr (std::is_same_v<T, TypeRef>) {
            if (!v) return "null";
            if (depth > 12) return "<deep>";
            return "T" + txt(v.to_builder(), depth + 1);
        } else if constexpr (HolderPtr<T>) return v ? name(v) : "null";
        else if constexpr (std::is_same_v<T, writ::TinyMapView>)
            return v.ptr() ? std::format("{}:{}", name(v.holder()), v.holder()->resource_ids().id_of(v.ptr())) : "null";
        else if constexpr (std::is_same_v<T, writ::AnyVal>)
            return v.is_null() ? "null" : v.is_pod() ? std::to_string(v.raw()) : at(v.resolve());
        else if constexpr (std::is_same_v<T, DefTable>) return "<defs>";
        else if constexpr (is_pair<T>::value) return "(" + txt(v.first, depth) + "," + txt(v.second, depth) + ")";
        else if constexpr (is_opt<T>::value) return v ? txt(*v, depth) : "none";
        else if constexpr (is_seq<T>::value) {
            std::string r = "[";
            for (auto& x : v) r += txt(x, depth) + ",";
            return r + "]";
        } else if constexpr (MapLike<T> || SetLike<T>) {
            std::vector<std::string> es;
            for (auto& x : v) {
                if constexpr (MapLike<T>) es.push_back(txt(x.first, depth) + ":" + txt(x.second, depth));
                else es.push_back(txt(x, depth));
            }
            std::sort(es.begin(), es.end());
            std::string r = "{";
            for (auto& e : es) r += e + ",";
            return r + "}";
        } else if constexpr (Record<T>) {
            std::string r = "{";
            std::apply([&](auto&... f) { ((r += std::string(f.name) + "=" + txt(v.*(f.ptr), depth) + " "), ...); },
                       Fields<T>::list);
            return r + "}";
        } else static_assert(always_false<T>, "no dump for this type");
    }
};

}  // namespace

std::unordered_map<std::string, std::unique_ptr<SemaCheckerSnapshot>>
split_by_package(const SemaCheckerSnapshot& whole, const Attribution& a,
                 const std::function<bool(const std::string&)>& keep) {
    Splitter sp{whole, a, keep, {}, {}};
    sp.run();
    return std::move(sp.out);
}

void merge_into(SemaCheckerSnapshot& dst, SemaCheckerSnapshot&& src) {
    const uint32_t base = uint32_t(dst.impl_assoc_consts.size());
    auto shift = [&](std::vector<std::pair<std::string, uint32_t>>& v) { for (auto& [_, i] : v) i += base; };
    if (base) {
        for (auto& [_, v] : src.impls) shift(v.assoc_consts);
        for (auto& [_, vs] : src.impls_all) for (auto& v : vs) shift(v.assoc_consts);
        for (auto& [_, v] : src.impl_items_by_node) shift(v.consts);
    }
    std::apply([&](auto&... f) {
        ([&] {
            using M = std::decay_t<decltype(dst.*(f.ptr))>;
            if constexpr (std::is_same_v<M, std::vector<MetaprogTargetStage>> ||
                          std::is_same_v<M, std::unordered_set<const writ::MemHolder*>>) return;
            else {
                // Keys several packages add to: an overload set, a trait-target's impls.
                const std::string_view n = f.name;
                merge(dst.*(f.ptr), std::move(src.*(f.ptr)), n == "func_overloads" || n == "generic_overloads" ||
                                                                n == "impls_all" || n == "source_impls");
            }
        }(), ...);
    }, Fields<SemaCheckerSnapshot>::list);
    for (auto& p : src.synth_field_name_pool) dst.synth_field_name_pool.push_back(std::move(p));
}

std::string dump_snapshot(const SemaCheckerSnapshot& s,
                          const std::function<std::string(const writ::MemHolder*)>& name,
                          const std::vector<const writ::MemHolder*>& holders) {
    Dump d{name, holders};
    std::vector<std::string> lines;
    std::apply([&](auto&... f) {
        ([&] {
            const auto& m = s.*(f.ptr);
            using M = std::decay_t<decltype(m)>;
            if constexpr (std::is_same_v<M, DefTable>) {
                for (auto& [id, e] : m.entries()) lines.push_back(std::format("defs[#{:x}]={}", id, d.txt(e)));
            } else if constexpr (is_lazy<M>::value) {
                for (auto& [k, v] : m.materialized()) lines.push_back(std::string(f.name) + "[" + d.txt(k) + "]=" + d.txt(v));
            } else if constexpr (MapLike<M>) {
                for (auto& [k, v] : m) lines.push_back(std::string(f.name) + "[" + d.txt(k) + "]=" + d.txt(v));
            } else if constexpr (SetLike<M>) {
                for (auto& k : m) lines.push_back(std::string(f.name) + "{" + d.txt(k) + "}");
            } else lines.push_back(std::string(f.name) + "=" + d.txt(m));
        }(), ...);
    }, Fields<SemaCheckerSnapshot>::list);
    std::sort(lines.begin(), lines.end());
    std::string r;
    for (auto& l : lines) r += l + "\n";
    return r;
}

// ── Section, resource index, registry ───────────────────────────────────

namespace {
// The sema root: the dependency archives (ResourceID tags), the fragments by
// package, and (R5l) every function of every fragment in one map per registry,
// key -> [fragment index, record], with the indexes a consumer's sweeps would
// build: name -> [fragment index, generic, key]*.
enum SemaRootKey : uint8_t { SR_VERSION = 1, SR_DEPS, SR_FRAGS, SR_PKGS, SR_FUNCS, SR_GFUNCS, SR_INDEX, SR_DECLS };
constexpr int64_t kSemaVersion = 17;  // 17: the AST key NAME_VAR moves to slot 26 (was WHERE's 38); 16: an fn's ABI (FuncInfo abi; fn item -> fn pointer compares it); 15: an fn's opaque result types (ADR 0054 R5); 14: a re-export carries its visibility (ADR 0054 R4); 13: field, alias and inherent const visibility (ADR 0054 R2); 12: one Visibility value per item (ADR 0054 R1); 11: a source rel's estimate (ADR 0048 R11.3); 10: a source rel's aggs (ADR 0048 R9.3); 9: a trait's must_use; 8: deps carry digests (ADR 0046 D4); 7: decl_symbols in place (R5o); 6: archive-wide function maps and index (R5l-c); 5: a Writ tree; 4: LEB128
using FuncInfo = A::FuncInfo;

[[noreturn]] void fn_ice(const std::string& why) {
    std::fprintf(stderr, "internal: ADR 0045 R5l: %s\n", why.c_str());
    std::abort();
}
}  // namespace

std::string section_marker() { return std::string("LSEC") + char(kSemaVersion); }

bool section_marker_ok(std::string_view bytes, std::string_view archive) {
    if (bytes.empty()) return false;
    if (bytes.size() == 5 && bytes.starts_with("LSEC") && bytes[4] == char(kSemaVersion)) return true;
    std::fprintf(stderr, "internal: the sema section of %.*s is not LSEC version %d (an archive built before "
                 "ADR 0045 R5l?); rebuild it\n", int(archive.size()), archive.data(), int(kSemaVersion));
    std::abort();
}

writ::AnyVal encode_section(writ::Writ& doc, const std::vector<std::string>& deps,
                            const std::vector<std::pair<std::string, const SemaCheckerSnapshot*>>& frags,
                            const Codec& c, const std::vector<const writ::MemHolder*>& holders, std::string* err) {
    Enc e(doc, c);
    e.holders = holders;
    for (auto& [_, s] : frags) e.holders.insert(e.holders.end(), s->collected_holders.begin(), s->collected_holders.end());
    e.split_fns = true;
    auto root = *doc.make_tiny_map_view(9);
    auto fs = *doc.make_object_map(std::max<size_t>(8, 2 * frags.size()));
    std::vector<writ::AnyVal> pkgs;
    writ::MapView fns[2] = {*doc.make_object_map(1024), *doc.make_object_map(1024)};
    std::map<std::string, std::vector<writ::AnyVal>> index;
    auto decls = *doc.make_object_map(1024);   // R5o: a declaration's index name -> [fragment, symbol]
    for (size_t ix = 0; ix < frags.size() && e.err.empty(); ++ix) {
        const auto& [pkg, s] = frags[ix];
        for (bool g : {false, true}) {
            std::vector<const std::pair<const std::string, FuncInfo>*> es;
            for (auto& x : (g ? s->generic_funcs : s->funcs).materialized()) es.push_back(&x);
            std::sort(es.begin(), es.end(), [](auto* x, auto* y) { return x->first < y->first; });
            for (auto* x : es) {
                const auto& [key, fi] = *x;
                if (!fns[g].get(key).is_null()) e.err = std::format("function `{}` in two packages", key);
                // A producer that consumed archives numbers its own functions above their floor;
                // the record keeps the order within the program, a consumer adds its AST's place.
                FuncInfo rec = fi;
                rec.reg_seq &= 0xffffffffu;
                (void)fns[g].put(key, e.arr({e.num(int64_t(ix)), enc(e, rec)}));
                auto add = [&](char kind, std::string_view name) {
                    auto& v = index[kind + std::string(name)];
                    v.insert(v.end(), {e.num(int64_t(ix)), e.num(g), e.str(key)});
                };
                if (fi.owner_id && !fi.method_name.empty())
                    add('m', A::method_index_name(fi.owner_id, fi.method_name));
                const MemHolder* h = nullptr;
                const uint8_t* node = nullptr;
                std::string_view sfx;
                if (!fi.decl_key.empty() && c.parse(fi.decl_key, h, node, sfx) && h && node)
                    add('d', std::to_string(c.id(h, node)).append(sfx));
                for (char kind : {'u', 'r'}) {
                    if (!(kind == 'u' ? A::unsafe_fn(fi) : A::raw_self_fn(fi))) continue;
                    add(kind, key);
                    if (!fi.symbol_name.empty() && fi.symbol_name != key) add(kind, fi.symbol_name);
                }
                if (!g) add('b', std::format("{}\x1f{}", fi.package, fi.base_name));
            }
        }
        for (auto& [dk, sym] : s->decl_symbols.materialized()) {
            const MemHolder* h = nullptr;
            const uint8_t* node = nullptr;
            std::string_view sfx;
            if (!c.parse(dk, h, node, sfx) || !h || !node) {
                if (e.err.empty()) e.err = std::format("node key `{}` names no known node", dk);
                break;
            }
            const std::string n = std::to_string(c.id(h, node)).append(sfx);
            if (!decls.get(n).is_null()) e.err = std::format("declaration `{}` in two packages", dk);
            (void)decls.put(n, e.arr({e.num(int64_t(ix)), e.str(sym)}));
        }
        std::vector<uint64_t> wkeys;
        for (auto& [k, _] : s->wstatic_registry) wkeys.push_back(k);
        std::sort(wkeys.begin(), wkeys.end());
        const writ::AnyVal tables = enc(e, *s);
        (void)fs.put(pkg, e.arr({tables, enc(e, wkeys)}));
        pkgs.push_back(e.str(pkg));
    }
    auto ix = *doc.make_object_map(std::max<size_t>(8, 2 * index.size()));
    for (auto& [name, v] : index) (void)ix.put(name, e.arr(v));
    std::vector<writ::AnyVal> ds;
    for (auto& d : deps) ds.insert(ds.end(), {e.str(d), e.str(bound_archive_digest(d))});
    (void)root.put(SR_VERSION, writ::AnyVal::from_value<int64_t>(kSemaVersion));
    (void)root.put(SR_DEPS, e.arr(ds));
    (void)root.put(SR_FRAGS, ref_to(fs.ptr()));
    (void)root.put(SR_PKGS, e.arr(pkgs));
    (void)root.put(SR_FUNCS, ref_to(fns[0].ptr()));
    (void)root.put(SR_GFUNCS, ref_to(fns[1].ptr()));
    (void)root.put(SR_INDEX, ref_to(ix.ptr()));
    (void)root.put(SR_DECLS, ref_to(decls.ptr()));
    if (!e.err.empty()) { if (err) *err = e.err; return {}; }
    return ref_to(root.ptr());
}

// [name, digest]* (ADR 0046 D4): the names, each digest checked against the archive loaded for it.
static std::vector<std::string> read_deps(writ::AnyVal v, const std::string& dependent) {
    std::vector<std::string> r;
    auto sv = [](writ::AnyVal x) { return x.is_null() ? std::string_view{} : x.as_ptr<const writ::ArenaString>()->view(); };
    if (auto* ds = reinterpret_cast<const writ::ObjectArray*>(v.resolve()))
        for (uint64_t i = 0; i + 1 < ds->size(); i += 2) {
            r.emplace_back(sv(ds->get(i)));
            expect_archive_digest(dependent, r.back(), sv(ds->get(i + 1)));
        }
    return r;
}

namespace {
void read_section(const writ::TinyObjectMap* root, Section& s, const std::function<void(const char*)>& ice,
                  const std::string& module) {
    if (root->get(SR_VERSION).as_value<int64_t>() != kSemaVersion) ice("has another version");
    s.root = root;
    s.deps = read_deps(root->get(SR_DEPS), module);
    if (auto* ps = reinterpret_cast<const writ::ObjectArray*>(root->get(SR_PKGS).resolve()))
        for (uint64_t i = 0; i < ps->size(); ++i) {
            const writ::AnyVal p = ps->get(i);
            s.pkgs.emplace_back(p.is_null() ? std::string_view{} : p.as_ptr<const writ::ArenaString>()->view());
        }
    auto* fs = reinterpret_cast<const writ::ObjectMap*>(root->get(SR_FRAGS).resolve());
    if (!fs || !root->get(SR_FUNCS).is_ref() || !root->get(SR_GFUNCS).is_ref() || !root->get(SR_INDEX).is_ref() ||
        !root->get(SR_DECLS).is_ref())
        ice("is incomplete");
    fs->for_each([&](std::string_view pkg, writ::AnyVal f) { s.fragments.emplace(pkg, f.resolve()); });
}
}  // namespace

const Section& section_of(const ArchiveSema& a) {
    if (a.section_read) return a.section;
    a.section_read = true;
    auto ice = [&](const char* why) {
        std::fprintf(stderr, "internal: the sema section of `%s` %s; rebuild it\n", a.module.c_str(), why);
        std::abort();
    };
    const LirDoc& d = lir_doc(a);
    if (!d.holder) ice("has no LIR document");
    const writ::AnyVal rv = reinterpret_cast<const writ::TinyObjectMap*>(d.root)->get(LR_SEMA);
    if (!rv.is_ref()) ice("is not in its LIR document");
    read_section(reinterpret_cast<const writ::TinyObjectMap*>(rv.resolve()), a.section, ice, a.module);
    return a.section;
}

// ── R5l: the functions of the installed fragments, materialized on demand ──

struct FnArchives {
    struct Arch {
        const Section* sec = nullptr;
        const writ::ObjectMap* fns[2] = {};
        const writ::ObjectMap* index = nullptr;
        const writ::ObjectMap* decls = nullptr;
        std::vector<int> group;   // per fragment: its place in the install order; -1: not installed
    };
    std::vector<Arch> archs;
    std::function<const Codec&(size_t)> codec;   // bound to archive k
    std::function<void(A::FuncInfo&)> post;      // after an entry is read
    std::function<std::string(size_t, std::string_view)> decl_name;   // a declaration's index name in archive k
    mutable TypePool* pool = nullptr;
    uint64_t seq_floor = 0;
    std::shared_ptr<const void> keep;
    void add(const Section& sec, const std::vector<std::pair<std::string, int>>& installed);
};

void FnArchives::add(const Section& sec, const std::vector<std::pair<std::string, int>>& installed) {
    Arch a;
    a.sec = &sec;
    a.fns[0] = reinterpret_cast<const writ::ObjectMap*>(sec.root->get(SR_FUNCS).resolve());
    a.fns[1] = reinterpret_cast<const writ::ObjectMap*>(sec.root->get(SR_GFUNCS).resolve());
    a.index = reinterpret_cast<const writ::ObjectMap*>(sec.root->get(SR_INDEX).resolve());
    a.decls = reinterpret_cast<const writ::ObjectMap*>(sec.root->get(SR_DECLS).resolve());
    a.group.assign(sec.pkgs.size(), -1);
    for (auto& [pkg, g] : installed)
        for (size_t i = 0; i < sec.pkgs.size(); ++i)
            if (sec.pkgs[i] == pkg) a.group[i] = g;
    archs.push_back(std::move(a));
}

namespace {
// The install-order place of the fragment `ix` names in archive k; -1: not installed.
int fragment_group(const FnArchives& s, size_t k, writ::AnyVal ix) {
    const int64_t i = ix.as_i56();
    const auto& g = s.archs[k].group;
    if (i < 0 || uint64_t(i) >= g.size()) fn_ice("an entry names no fragment");
    return g[size_t(i)];
}

class DeclSource final : public LazyKeyMap<std::string>::Source {
public:
    explicit DeclSource(std::shared_ptr<FnArchives> s) : s_(std::move(s)) {}
    bool load(std::string_view key, std::string& out) const override {
        int best = -1;
        for (size_t k = 0; s_->decl_name && k < s_->archs.size(); ++k) {
            const std::string n = s_->decl_name(k, key);
            const writ::AnyVal v = n.empty() ? writ::AnyVal{} : s_->archs[k].decls->get(n);
            if (v.is_null()) continue;
            auto* a = reinterpret_cast<const writ::ObjectArray*>(v.resolve());
            if (const int g = fragment_group(*s_, k, a->get(0)); g > best) {
                best = g;
                out = a->get(1).as_ptr<const writ::ArenaString>()->view();
            }
        }
        return best >= 0;
    }
    // In install order of the fragments, so the later one wins as the merge did.
    void each(const std::function<void(std::string, std::string&&)>& f) const override {
        std::vector<std::tuple<int, std::string, std::string>> es;
        for (size_t k = 0; k < s_->archs.size(); ++k) {
            const Codec& c = s_->codec(k);
            s_->archs[k].decls->for_each([&](std::string_view n, writ::AnyVal v) {
                auto* a = reinterpret_cast<const writ::ObjectArray*>(v.resolve());
                const int g = fragment_group(*s_, k, a->get(0));
                if (g < 0) return;
                uint64_t id = 0;
                auto [p, ec] = std::from_chars(n.data(), n.data() + n.size(), id);
                auto [h, node] = ec == std::errc{} ? c.of(id) : std::pair<MemHolder*, const uint8_t*>{};
                if (!h) fn_ice(std::format("declaration `{}` does not resolve", n));
                es.emplace_back(g, c.render(h, node).append(p, n.data() + n.size()),
                                std::string(a->get(1).as_ptr<const writ::ArenaString>()->view()));
            });
        }
        std::stable_sort(es.begin(), es.end(), [](auto& x, auto& y) { return std::get<0>(x) < std::get<0>(y); });
        for (auto& [_, key, sym] : es) f(std::move(key), std::move(sym));
    }

private:
    std::shared_ptr<FnArchives> s_;
};

class FnSource final : public LazyFnMap<FuncInfo>::Source {
public:
    FnSource(std::shared_ptr<FnArchives> s, bool generic) : s_(std::move(s)), g_(generic) {}
    // The installed fragment's entry under `key` that a merge of the fragments in install order keeps.
    std::pair<size_t, const writ::ObjectArray*> hit(std::string_view key) const {
        int best = -1;
        std::pair<size_t, const writ::ObjectArray*> r{0, nullptr};
        for (size_t k = 0; k < s_->archs.size(); ++k) {
            const writ::AnyVal v = s_->archs[k].fns[g_]->get(key);
            if (v.is_null()) continue;
            auto* e = reinterpret_cast<const writ::ObjectArray*>(v.resolve());
            const int g = group(k, e->get(0));
            if (g > best) { best = g; r = {k, e}; }
        }
        return r;
    }
    bool has(std::string_view key) const override { return hit(key).second != nullptr; }
    bool load(std::string_view key, FuncInfo& out) const override {
        auto [k, e] = hit(key);
        if (!e) return false;
        Dec d(s_->codec(k));
        dec(d, e->get(1), out);
        if (!d.ok()) fn_ice(std::format("function `{}` does not read: {}", key, d.err));
        out.from_archive = true;
        if (s_->post) s_->post(out);
        return true;
    }
    void keys(const std::function<void(std::string_view)>& f) const override {
        for (size_t k = 0; k < s_->archs.size(); ++k)
            s_->archs[k].fns[g_]->for_each([&](std::string_view key, writ::AnyVal v) {
                if (group(k, reinterpret_cast<const writ::ObjectArray*>(v.resolve())->get(0)) >= 0) f(key);
            });
    }
    size_t count() const override {
        size_t n = 0;
        for (auto& a : s_->archs) n += a.fns[g_]->size();
        return n;
    }
    void index(char kind, std::string_view name, std::vector<std::pair<bool, std::string>>& out) const override {
        for (size_t k = 0; k < s_->archs.size(); ++k) {
            std::string n = kind + std::string(name);
            if (kind == 'd') {
                if (!s_->decl_name) continue;
                n = s_->decl_name(k, name);
                if (n.empty()) continue;
                n.insert(n.begin(), 'd');
            }
            const writ::AnyVal v = s_->archs[k].index->get(n);
            if (v.is_null()) continue;
            auto* a = reinterpret_cast<const writ::ObjectArray*>(v.resolve());
            for (uint64_t i = 0; i + 2 < a->size(); i += 3)
                if (group(k, a->get(i)) >= 0)
                    out.emplace_back(a->get(i + 1).as_i56() != 0, a->get(i + 2).as_ptr<const writ::ArenaString>()->view());
        }
    }
    void bind(TypePool* pool) const override { s_->pool = pool; }
    uint64_t seq_floor() const override { return s_->seq_floor; }

private:
    int group(size_t k, writ::AnyVal ix) const { return fragment_group(*s_, k, ix); }
    std::shared_ptr<FnArchives> s_;
    bool g_;
};
}  // namespace

void attach_fn_archives(std::shared_ptr<FnArchives> s, LazyFnMap<FuncInfo>& funcs, LazyFnMap<FuncInfo>& generic) {
    funcs.attach(std::make_shared<FnSource>(s, false));
    generic.attach(std::make_shared<FnSource>(s, true));
}

void attach_decl_archives(std::shared_ptr<FnArchives> s, LazyKeyMap<std::string>& decls) {
    decls.attach(std::make_shared<DeclSource>(std::move(s)));
}

// LOGOS_SEMA_PERSIST_CHECK: a section of the one fragment "", read back with every function materialized.
std::unique_ptr<SemaCheckerSnapshot> read_back(writ::AnyVal root, const Codec& c, std::string* err) {
    auto sec = std::make_shared<Section>();
    read_section(reinterpret_cast<const writ::TinyObjectMap*>(root.resolve()), *sec,
                 [](const char* why) { fn_ice(std::string("the round-trip section ") + why); }, "(round trip)");
    auto f = sec->fragments.find("");
    if (f == sec->fragments.end()) { if (err) *err = "no fragment"; return nullptr; }
    auto s = decode_snapshot(ref_to(f->second), c, err);
    if (!s) return nullptr;
    auto fa = std::make_shared<FnArchives>();
    fa->add(*sec, {{std::string(), 0}});
    fa->codec = [&c](size_t) -> const Codec& { return c; };
    fa->keep = sec;
    attach_fn_archives(fa, s->funcs, s->generic_funcs);
    attach_decl_archives(fa, s->decl_symbols);
    s->funcs.materialize_all();
    s->generic_funcs.materialize_all();
    s->decl_symbols.materialize_all();
    return s;
}

bool write_resource_index(writ::WritCtr& ast, const std::vector<std::pair<uint64_t, const void*>>& ids) {
    auto* h = ast.holder();
    auto root = ast.root_object().as_tiny_map();
    auto arr = writ::ObjectArray::create(h->arena(), 2 * ids.size() + 1);
    if (!arr) return false;
    for (auto& [id, node] : ids) {
        writ::AnyVal r;
        r.set_ref(node);
        if (!(*arr)->push_back(writ::AnyVal::from_value<int64_t>(int64_t(id)), h->arena()) ||
            !(*arr)->push_back(r, h->arena()))
            return false;
    }
    writ::AnyVal av;
    av.set_ref(*arr);
    return bool(root.put(kResourceIndexKey, av));
}

std::vector<std::pair<uint64_t, const uint8_t*>> read_resource_index(const writ::WritCtr& ast) {
    std::vector<std::pair<uint64_t, const uint8_t*>> r;
    auto* h = ast.holder();
    auto root = ast.root_object().as_tiny_map();
    if (!root.has_key(kResourceIndexKey)) return r;
    auto arr = writ::as_array(root.get(kResourceIndexKey), h);
    // [id, ref]*: an id is an int in [1, 2^56), a ref a node of this document.
    auto ice = [&](std::string_view why, uint64_t i) {
        std::fprintf(stderr, "internal: malformed resource index (%.*s at slot %lu of %lu)\n", int(why.size()),
                     why.data(), (unsigned long)i, (unsigned long)arr.size());
        std::abort();
    };
    if (arr.size() % 2) ice("odd length", arr.size());
    for (uint64_t i = 0; i < arr.size(); i += 2) {
        const writ::AnyVal id = arr.get(i), ref = arr.get(i + 1);
        if (!id.is_pod()) ice("an id that is not an int", i);
        const int64_t v = id.as_value<int64_t>();
        if (v < 1 || uint64_t(v) >= kResourceIdLimit) ice("an id out of range", i);
        if (!ref.is_ref() || !h->arena().contains(ref.resolve())) ice("a ref outside the document", i + 1);
        r.emplace_back(uint64_t(v), ref.resolve());
    }
    return r;
}

namespace {
std::unordered_map<const writ::MemHolder*, BinaryAst>& registry() {
    static std::unordered_map<const writ::MemHolder*, BinaryAst> r;
    return r;
}
bool g_armed = false;
}  // namespace

// The entry holds a reference: a freed holder's address must not name another AST.
void register_binary_ast(const writ::WritCtr& ast, BinaryAst info) {
    auto* h = ast.holder();
    auto [it, fresh] = registry().insert_or_assign(h, std::move(info));
    if (!fresh) return;
    h->ref();
    auto& ids = h->resource_ids();
    for (auto& [id, node] : read_resource_index(ast)) ids.seed(id, node);
}
const BinaryAst* binary_ast(const writ::MemHolder* h) {
    auto it = registry().find(h);
    return it == registry().end() ? nullptr : &it->second;
}
const LirDoc& lir_doc(const ArchiveSema& a) {
    static std::unordered_map<std::string, LirDoc> docs;   // one per module: an archive may load twice
    auto [it, fresh] = docs.try_emplace(a.module);
    if (!fresh || a.lir.empty()) return it->second;
    if (a.keep && reinterpret_cast<uintptr_t>(a.lir.data()) % 16 != 0) {
        std::fprintf(stderr, "internal: the LIR document of `%s` is not 16-byte aligned in its archive\n", a.module.c_str());
        std::abort();
    }
    auto d = a.keep ? writ::WritCtr::over_bytes(a.lir.data(), a.lir.size(), a.keep, writ::ArenaMode::GrowableSingleChunk)
                    : writ::from_bytes_copy(a.lir.data(), a.lir.size());
    if (!d) {
        std::fprintf(stderr, "internal: the LIR document of `%s` does not load\n", a.module.c_str());
        std::abort();
    }
    auto* h = d->holder();
    h->ref();
    LirDoc& r = it->second;
    r.holder = h;
    r.arena_id = writ::global_arena_pool().register_module(h, a.module + "#lir", {}).arena_id.value;
    r.root = writ::doc_header(h)->root.resolve();
    const writ::AnyVal ver = reinterpret_cast<const writ::TinyObjectMap*>(r.root)->get(LR_VERSION);
    if (!ver.is_pod() || ver.as_value<int64_t>() != kLirVersion) {
        std::fprintf(stderr, "internal: the LIR document of `%s` is not version %d; rebuild it\n", a.module.c_str(),
                     int(kLirVersion));
        std::abort();
    }
    return r;
}

void register_archive_types(const ArchiveSema& a) {
    if (a.lir.empty() || archive_types_find(a.module)) return;
    const LirDoc& d = lir_doc(a);
    auto* root = reinterpret_cast<const writ::TinyObjectMap*>(d.root);
    auto ref = [&](uint8_t k) -> const uint8_t* {
        const writ::AnyVal v = root->get(k);
        return v.is_ref() ? v.resolve() : nullptr;
    };
    ArchiveTypeDoc t;
    t.module = a.module;
    t.arena = &d.holder->arena();
    t.arena_id = writ::arena_id_t{d.arena_id};
    t.types = reinterpret_cast<const writ::ObjectArray*>(ref(LR_TYPES));
    t.index = reinterpret_cast<const writ::ObjectMap*>(ref(LR_INDEX));
    if (!t.types || !t.index) {
        std::fprintf(stderr, "internal: the LIR document of `%s` has no type table (rebuild it)\n", a.module.c_str());
        std::abort();
    }
    t.deps = read_deps(root->get(LR_DEPS), a.module);
    static const bool adopt = [] {
        const char* e = std::getenv("LOGOS_ARCHIVE_TYPES");
        return !(e && e[0] == '0');
    }();
    archive_types_register(std::move(t), adopt);
}

bool archive_types_registered(const std::string& module) { return archive_types_find(module) != nullptr; }
std::vector<std::string> archive_type_deps(const std::string& module) {
    const ArchiveTypeDoc* d = archive_types_find(module);
    return d ? d->deps : std::vector<std::string>{};
}

void arm_producer(bool on) { g_armed = on; }
bool producer_armed() { return g_armed; }
std::string& producer_section() { static std::string s; return s; }
std::string& producer_lir() { static std::string s; return s; }
std::string& producer_probe() { static std::string s; return s; }

}  // namespace sema_persist

bool SemaChecker::node_key_parse_(std::string_view k, const writ::MemHolder*& h, const uint8_t*& node,
                                  std::string_view& sfx) {
    const auto c1 = k.find(':');
    if (c1 == std::string_view::npos) return false;
    size_t c2 = c1 + 1;
    while (c2 < k.size() && std::isdigit(static_cast<unsigned char>(k[c2]))) ++c2;
    if (c2 == c1 + 1) return false;
    const std::string id(k.substr(0, c1));
    auto it = writ::ResourceIds::named().find(id);
    if (it == writ::ResourceIds::named().end()) return false;
    h = it->second->owner;
    const auto* ids = it->second;
    node = ids ? ids->node(std::strtoull(std::string(k.substr(c1 + 1, c2 - c1 - 1)).c_str(), nullptr, 10)) : nullptr;
    sfx = k.substr(c2);
    return node != nullptr;
}

namespace {
const uint8_t* root_of(const writ::Writ& a) {
    return reinterpret_cast<const uint8_t*>(a.root_object().as_tiny_map().ptr());
}
std::string render_key(const writ::MemHolder* h, const uint8_t* node, const std::string& hid) {
    std::string r;
    r.reserve(hid.size() + 21);
    r.append(hid).push_back(':');
    return r.append(std::to_string(const_cast<writ::MemHolder*>(h)->resource_ids().id_of(node)));
}
}  // namespace

// LOGOS_SEMA_PERSIST_CHECK=1: encode the snapshot just taken, decode it into
// the same pool, and require structural equality.
void SemaChecker::sema_persist_check_(const SemaCheckerSnapshot& snap, TypePool& pool,
                                      const std::vector<writ::Writ>& asts) {
    std::vector<const writ::MemHolder*> hs;
    for (auto& a : asts) hs.push_back(a.holder());
    // An in-memory stand-in for the archive's index map: ids by a counter from 1.
    std::unordered_map<const void*, uint64_t> ids;
    std::vector<std::pair<const writ::MemHolder*, const uint8_t*>> table{{nullptr, nullptr}};
    std::unordered_map<const writ::MemHolder*, const uint8_t*> roots;
    for (auto& a : asts) roots[a.holder()] = root_of(a);
    sema_persist::Codec c;
    c.id = [&](const writ::MemHolder* h, const void* node) -> uint64_t {
        if (!node) node = roots.count(h) ? roots[h] : nullptr;
        if (!node) return 0;
        auto [it, fresh] = ids.try_emplace(node, table.size());
        if (fresh) table.emplace_back(h, static_cast<const uint8_t*>(node));
        return it->second;
    };
    c.of = [&](uint64_t id) -> std::pair<writ::MemHolder*, const uint8_t*> {
        if (id >= table.size()) return {nullptr, nullptr};
        return {const_cast<writ::MemHolder*>(table[id].first), table[id].second};
    };
    c.parse = [&](std::string_view k, const writ::MemHolder*& h, const uint8_t*& node, std::string_view& sfx) {
        return node_key_parse_(k, h, node, sfx);
    };
    c.render = [&](const writ::MemHolder* h, const uint8_t* node) { return render_key(h, node, holder_id_(h)); };
    // An in-memory stand-in for the type table.
    std::vector<TypeRef> ttab;
    std::unordered_map<const uint8_t*, uint64_t> tix;
    c.type_id = [&](TypeRef t) -> uint64_t {
        auto [it, fresh] = tix.try_emplace(t.addr(), ttab.size() + 1);
        if (fresh) ttab.push_back(t);
        return it->second;
    };
    c.type_of = [&](uint64_t i) { return i <= ttab.size() ? ttab[i - 1] : TypeRef{}; };
    // R5l: every archive function as well; the round trip reads them on demand.
    snap.funcs.materialize_all();
    snap.generic_funcs.materialize_all();
    std::string err;
    auto doc = writ::make_doc(1u << 20);
    if (!doc) err = "cannot allocate a document";
    writ::AnyVal root;
    if (err.empty()) root = sema_persist::encode_section(*doc, {}, {{std::string(), &snap}}, c, hs, &err);
    std::unique_ptr<SemaCheckerSnapshot> back;
    if (err.empty()) back = sema_persist::read_back(root, c, &err);
    // The record carries the order within its program; the high half is the installer's.
    if (back)
        for (auto [src, dst] : {std::pair{&snap.funcs, &back->funcs}, std::pair{&snap.generic_funcs, &back->generic_funcs}})
            for (auto& [k, fi] : dst->materialized())
                if (auto o = src->materialized().find(k); o != src->materialized().end())
                    fi.reg_seq |= o->second.reg_seq & ~uint64_t(0xffffffffu);
    std::fprintf(stderr, "[sema-persist] functions=%zu resources=%zu\n",
                 snap.funcs.materialized().size() + snap.generic_funcs.materialized().size(), table.size() - 1);
    std::string diff;
    if (!back) diff = "codec: " + err;
    else if (sema_persist::snapshots_equal(snap, *back, &diff)) return;
    ctx_.clear();
    error("internal: sema snapshot round-trip differs at " + diff);
}

struct SemaChecker::LirOut {
    writ::Writ doc;
    std::shared_ptr<writ::DeepCopyState> ds;   // the pool -> doc
    writ::MapView asts;                        // file name -> fragment
    size_t begin[sema_persist::kLirVectors] = {};
    std::vector<std::pair<size_t, int64_t>> structs;   // the earlier structs' methods and type code
    std::vector<size_t> side;
    std::unordered_set<std::string> infer;   // infer_substs keys before the AST
    ArchiveTypeOut types;                    // the types this archive is the home of, by TYPE_RID
    writ::AnyVal sema;                       // R5l: the sema section's root
};

// The producer: after collect, split the tables by package, keep this
// module's own packages (and the common fragment ""), give every AST node
// they name a ResourceID, and write each own AST's index map into its root.
void SemaChecker::persist_produce_(const std::vector<writ::Writ>& asts, lir::LProgram& prog) {
    namespace sp = sema_persist;
    sp::arm_producer(false);
    auto s = take_snapshot(/*whole=*/true);
    s->metaprog_targets = metaprog_targets_;
    std::unordered_map<const writ::MemHolder*, size_t> ix;
    std::vector<std::string> pkg(asts.size());
    std::vector<const writ::MemHolder*> hs;
    std::unordered_set<std::string> own;
    std::unordered_map<std::string, std::string> file_pkg;
    for (size_t i = 0; i < asts.size(); ++i) {
        ix[asts[i].holder()] = i;
        hs.push_back(asts[i].holder());
        pkg[i] = read_package_name(asts[i].root_object().as_tiny_map());
        if (filenames_ && i < filenames_->size()) file_pkg[(*filenames_)[i]] = pkg[i];
        if (!sp::binary_ast(asts[i].holder())) own.insert(pkg[i]);
    }
    sp::Attribution at;
    at.pkg_of_holder = [&](const writ::MemHolder* h) {
        auto it = ix.find(h);
        const bool thunk = it != ix.end() && filenames_ && it->second < filenames_->size() &&
                           (*filenames_)[it->second] == "<metaprog-thunk>";
        return it == ix.end() || thunk ? std::string("\x01?") : pkg[it->second];
    };
    at.holder_of_key = [&](std::string_view k) -> const writ::MemHolder* {
        const writ::MemHolder* h = nullptr;
        const uint8_t* node = nullptr;
        std::string_view sfx;
        return node_key_parse_(k, h, node, sfx) ? h : nullptr;
    };
    at.pkg_of_file = [&](std::string_view f) {
        auto it = file_pkg.find(std::string(f));
        return it == file_pkg.end() ? std::string("\x01?") : it->second;
    };
    at.pkg_of_addr = [&](const uint8_t* p) {
        for (auto* h : hs)
            if (h->arena().contains(p)) return at.pkg_of_holder(h);
        return std::string("\x01?");
    };
    auto frags = sp::split_by_package(*s, at, [&](const std::string& p) { return p.empty() || own.count(p); });
    for (auto& p : own) frags.try_emplace(p, std::make_unique<SemaCheckerSnapshot>());
    frags.try_emplace(std::string(), std::make_unique<SemaCheckerSnapshot>());

    // ResourceIDs: an own node's is its writ::ResourceIds id; a dependency's,
    // the one its archive's index map gave it (seeded at load), tagged.
    // Own ids are archive-wide (one counter): a consumer's table per module is keyed by id alone.
    std::unordered_map<const writ::MemHolder*, std::vector<std::pair<uint64_t, const void*>>> own_ids;
    std::unordered_map<const void*, uint64_t> own_rid;
    uint64_t next = 0;
    std::vector<std::string> deps;
    std::string err, why;
    sp::Codec c;
    c.id = [&](const writ::MemHolder* h, const void* node) -> uint64_t {
        if (!ix.count(h)) { why = "an AST outside this compile"; return 0; }
        if (!node) node = root_of(asts[ix[h]]);
        if (!h->arena().contains(node)) { why = std::format("a node outside `{}`", holder_id_(h)); return 0; }
        const sp::BinaryAst* b = sp::binary_ast(h);
        if (!b) {
            if (at.pkg_of_holder(h) == "\x01?") { why = "a metaprog thunk, which the archive does not carry"; return 0; }
            auto [it, fresh] = own_rid.try_emplace(node, 0);
            if (fresh) {
                it->second = ++next;
                own_ids[h].emplace_back(next, node);
            }
            if (it->second >= sp::kResourceIdLimit) { why = "ResourceIDs exhausted"; return 0; }
            return it->second;
        }
        auto& rids = const_cast<writ::MemHolder*>(h)->resource_ids();
        if (!b->archive->has_section) { why = std::format("`{}` has no sema section", b->archive->module); return 0; }
        auto r = rids.of.find(node);
        if (r == rids.of.end() || r->second > rids.seeded) {
            writ::TinyMapView nd(reinterpret_cast<writ::TinyObjectMap*>(const_cast<void*>(node)),
                                 const_cast<writ::MemHolder*>(h));
            why = std::format("node (code {}, `{}`) of `{}` has no ResourceID there",
                              nd.get(ast::CODE.code).as_value<int32_t>(),
                              writ::as_string(nd.get(ast::NAME.code), const_cast<writ::MemHolder*>(h)).view(),
                              b->archive->module);
            return 0;
        }
        auto t = std::find(deps.begin(), deps.end(), b->archive->module);
        if (t == deps.end()) t = deps.insert(deps.end(), b->archive->module);
        return (uint64_t(t - deps.begin() + 1) << 56) | r->second;
    };
    c.parse = [&](std::string_view k, const writ::MemHolder*& h, const uint8_t*& node, std::string_view& sfx) {
        return node_key_parse_(k, h, node, sfx);
    };
    // R5j: a type is (tag, TYPE_RID + 1): tag 0 this archive's table (copied into it now), else a dependency's.
    c.type_id = [&](TypeRef t) -> uint64_t {
        if (const ArchiveTypeDoc* d = archive_types_of(t.addr())) {
            const writ::AnyVal rid = t.mirror()->get(sema_schema::TYPE_RID.code);
            if (!rid.is_pod()) { why = std::format("a type of `{}` without TYPE_RID", d->module); return 0; }
            auto tg = std::find(deps.begin(), deps.end(), d->module);
            if (tg == deps.end()) tg = deps.insert(deps.end(), d->module);
            return (uint64_t(tg - deps.begin() + 1) << 56) | uint64_t(rid.as_value<int64_t>() + 1);
        }
        const uint32_t rid = lir_type_rid_(prog, t);
        if (rid == UINT32_MAX) { why = std::format("type `{}` does not copy into the type table", type_str(t)); return 0; }
        return uint64_t(rid) + 1;
    };
    std::vector<std::pair<std::string, const SemaCheckerSnapshot*>> sorted;
    for (auto& [p, f] : frags) sorted.emplace_back(p, f.get());
    std::sort(sorted.begin(), sorted.end(), [](auto& x, auto& y) { return x.first < y.first; });
    LirOut& lo = lir_out_doc_(prog);
    const writ::AnyVal root = sp::encode_section(lo.doc, deps, sorted, c, hs, &err);
    if (!err.empty()) {
        ctx_.clear();
        error(std::format("internal: the sema snapshot cannot be persisted: {} ({})", err, why));
    }
    for (auto& [h, v] : own_ids) {
        writ::Writ w = asts[ix[h]];
        if (!sp::write_resource_index(w, v)) error("internal: cannot write an AST's resource index");
    }
    if (err.empty()) lo.sema = root;
    const std::string lir = err.empty() ? lir_finish_(prog) : std::string();
    const bool ok = err.empty() && result_.ok();
    sp::producer_section() = ok ? sp::section_marker() : std::string();
    sp::producer_lir() = ok ? lir : std::string();
    install_snapshot(std::move(s));
}

// The consumer: the binary ASTs whose archive carries a section are installed
// from it, one fragment per (archive, package), and collect skips them.
void SemaChecker::persist_install_(const std::vector<writ::Writ>& asts, lir::LProgram& prog) {
    namespace sp = sema_persist;
    using Arch = const sp::ArchiveSema*;
    std::vector<std::pair<Arch, std::string>> groups;
    std::set<std::pair<Arch, std::string>> seen;
    std::unordered_set<const writ::MemHolder*> covered;
    std::unordered_map<std::string, std::unordered_map<uint64_t, std::pair<const writ::MemHolder*, const uint8_t*>>> tables;
    std::unordered_map<const writ::MemHolder*, size_t> ix;
    for (size_t i = 0; i < asts.size(); ++i) {
        const auto* h = asts[i].holder();
        ix[h] = i;
        const sp::BinaryAst* b = sp::binary_ast(h);
        if (!b || !b->archive->has_section) continue;
        auto& t = tables[b->archive->module];
        if (const auto* ids = h->resource_ids_if())
            for (auto& [id, n] : ids->at)
                if (id <= ids->seeded) t[id] = {h, n};
        if (!(from_binary_ && i < from_binary_->size() && (*from_binary_)[i]) || collected_holders_.count(h)) continue;
        for (const std::string& p : {std::string(), b->package})
            if (seen.insert({b->archive.get(), p}).second) groups.emplace_back(b->archive.get(), p);
        covered.insert(h);
    }
    if (groups.empty()) return;
    index_holders_(asts);
    // R5l: the codec outlives the install: the registries read an archive's functions with it on demand.
    struct InCodec {
        std::unordered_map<std::string, std::unordered_map<uint64_t, std::pair<const writ::MemHolder*, const uint8_t*>>> tables;
        const sp::ArchiveSema* cur = nullptr;
        const sp::Section* sec = nullptr;
        writ::DeepCopyState types_in{nullptr};
        sp::Codec c;
    };
    auto ic = std::make_shared<InCodec>();
    auto fa = std::make_shared<sp::FnArchives>();
    InCodec* x = ic.get();
    const sp::FnArchives* fx = fa.get();
    x->tables = std::move(tables);
    x->c.of = [x](uint64_t id) -> std::pair<writ::MemHolder*, const uint8_t*> {
        const uint64_t tag = id >> 56;
        if (tag > x->sec->deps.size()) return {nullptr, nullptr};
        auto t = x->tables.find(tag ? x->sec->deps[tag - 1] : x->cur->module);
        if (t == x->tables.end()) return {nullptr, nullptr};
        auto r = t->second.find(id & (sp::kResourceIdLimit - 1));
        if (r == t->second.end()) return {nullptr, nullptr};
        return {const_cast<writ::MemHolder*>(r->second.first), r->second.second};
    };
    // An archive's AST: index_holders_ named it.
    x->c.render = [](const writ::MemHolder* h, const uint8_t* node) {
        return render_key(h, node, const_cast<writ::MemHolder*>(h)->resource_ids().unit);
    };
    pool_->ctr_or_init();   // archive types bind to it: nothing may have minted yet
    fa->pool = pool_;
    x->c.type_of = [x, fx](uint64_t id) -> TypeRef {
        const uint64_t tag = id >> 56, rid = (id & (sp::kResourceIdLimit - 1)) - 1;
        if (tag > x->sec->deps.size()) return {};
        const ArchiveTypeDoc* d = archive_types_find(tag ? x->sec->deps[tag - 1] : x->cur->module);
        if (!d || rid >= d->types->size()) return {};
        TypePool* pool = fx->pool;
        const uint8_t* t = static_cast<const uint8_t*>(archive_type_in_pre(pool, d->types->get(rid).resolve(), x->types_in));
        writ::AnyVal av; av.set_ref(t);
        return TypeRef(archive_types_adopting() ? d->arena : pool->arena(), av, pool->impl());
    };
    auto merged = std::make_unique<SemaCheckerSnapshot>();
    std::vector<Arch> order;
    std::map<Arch, std::vector<std::pair<std::string, int>>> installed;
    for (size_t g = 0; g < groups.size(); ++g) {
        auto& [a, p] = groups[g];
        x->cur = a;
        x->sec = &sp::section_of(*a);
        if (!installed.count(a)) order.push_back(a);
        installed[a].emplace_back(p, int(g));
        auto f = x->sec->fragments.find(p);
        std::string err = "no fragment";
        std::unique_ptr<SemaCheckerSnapshot> s;
        if (f != x->sec->fragments.end()) {
            writ::AnyVal fv;
            fv.set_ref(f->second);
            s = sp::decode_snapshot(fv, x->c, &err);
        }
        if (!s) {
            ctx_.clear();
            error(std::format("internal: the sema snapshot of package `{}` in `{}` does not install: {}", p,
                              a->module, err));
            return;
        }
        sp::merge_into(*merged, std::move(*s));
    }
    for (Arch a : order) fa->add(sp::section_of(*a), installed[a]);
    fa->codec = [ic, order](size_t k) -> const sp::Codec& {
        ic->cur = order[k];
        ic->sec = &sp::section_of(*order[k]);
        return ic->c;
    };
    // A declaration's index name in archive k: its ResourceID there, tagged, and the key's suffix.
    fa->decl_name = [order](size_t k, std::string_view decl_key) -> std::string {
        const writ::MemHolder* h = nullptr;
        const uint8_t* node = nullptr;
        std::string_view sfx;
        const sp::BinaryAst* b = node_key_parse_(decl_key, h, node, sfx) ? sp::binary_ast(h) : nullptr;
        if (!b) return {};
        auto& rids = const_cast<writ::MemHolder*>(h)->resource_ids();
        auto r = rids.of.find(node);
        if (r == rids.of.end() || r->second > rids.seeded) return {};
        uint64_t tag = 0;
        if (b->archive->module != order[k]->module) {
            auto& deps = sp::section_of(*order[k]).deps;
            auto t = std::find(deps.begin(), deps.end(), b->archive->module);
            if (t == deps.end()) return {};
            tag = uint64_t(t - deps.begin() + 1);
        }
        return std::to_string(tag << 56 | r->second).append(sfx);
    };
    // Registration order as collect would assign it: by AST, then as registered there.
    fa->post = [ix, n = asts.size()](SemaFuncInfo& fi) {
        const writ::MemHolder* h = nullptr;
        const uint8_t* node = nullptr;
        std::string_view sfx;
        auto it = node_key_parse_(fi.decl_key, h, node, sfx) ? ix.find(h) : ix.end();
        if (fi.reg_seq >> 32) {
            std::fprintf(stderr, "internal: ADR 0045 R5l: `%s` has registration #%llu\n", fi.symbol_name.c_str(),
                         (unsigned long long)fi.reg_seq);
            std::abort();
        }
        fi.reg_seq |= uint64_t((it == ix.end() ? n : it->second) + 1) << 32;
    };
    fa->seq_floor = uint64_t(asts.size() + 2) << 32;
    sp::attach_fn_archives(fa, merged->funcs, merged->generic_funcs);
    sp::attach_decl_archives(fa, merged->decl_symbols);
    auto off = [](const char* v) { const char* e = std::getenv(v); return e && e[0] == '0'; };
    static const bool lazy = !off("LOGOS_SEMA_LAZY"), lazy_decls = lazy && !off("LOGOS_DECL_LAZY");
    if (!lazy) {
        merged->funcs.materialize_all();
        merged->generic_funcs.materialize_all();
    }
    if (!lazy_decls) merged->decl_symbols.materialize_all();
    for (auto& mh : merged->metaprog_handlers)
        for (size_t i = 0; filenames_ && i < filenames_->size(); ++i)
            if ((*filenames_)[i] == mh.def_source_file) mh.def_ast_idx = int64_t(i);
    // What collect records of an archive's item: from_binary; no user-origin marker name.
    for (auto& [_, v] : merged->impls) v.from_binary = !v.impl_node.empty();
    for (auto& [_, vs] : merged->impls_all) for (auto& v : vs) v.from_binary = !v.impl_node.empty();
    for (auto& b : merged->blanket_impls)
        if (b.mangled_name.starts_with("$marker$")) b.mangled_name.clear();
    lir_covered_ = covered;
    merged->collected_holders = std::move(covered);
    prog.opaque_hidden.insert(merged->opaque_hidden.begin(), merged->opaque_hidden.end());
    install_snapshot(std::move(merged));
    // R4d: the WritStatic literals these packages registered (collect no longer sees them).
    std::set<Arch> archs;
    for (auto& [a, _] : groups) archs.insert(a);
    for (Arch a : archs) {
        const sp::LirDoc& d = sp::lir_doc(*a);
        if (!d.holder) continue;
        auto* root = reinterpret_cast<const writ::TinyObjectMap*>(d.root);
        auto pairs = [&](uint8_t key, auto&& f) {
            writ::AnyVal v = root->get(key);
            if (!v.is_ref()) return;
            auto* arr = reinterpret_cast<const writ::ObjectArray*>(v.resolve());
            for (uint64_t i = 0; i + 1 < arr->size(); i += 2)
                f(arr->get(i).template as_ptr<const writ::ArenaString>()->view(), arr->get(i + 1));
        };
        pairs(sp::LR_WREG, [&](std::string_view k, writ::AnyVal lit) {
            lir_installed_wkeys_.emplace(k);
            if (prog.wstatic_registry_.has(k)) return;
            auto* dst = writ::deep_copy_object(lit.resolve(), lir_in_for_(*a, prog));
            lir_mirror_map_put_ref(prog, prog.wstatic_registry_, std::string(k), static_cast<const uint8_t*>(dst));
        });
        pairs(sp::LR_WCFG, [&](std::string_view k, writ::AnyVal v) {
            prog.wstatic_cfgs.try_emplace(std::strtoull(std::string(k).c_str(), nullptr, 10),
                                          std::string(v.template as_ptr<const writ::ArenaString>()->view()));
        });
        // A CFG document's `<type:..>` slots: the factory asks for them by uid, and no collect walks them here.
        pairs(sp::LR_WSLOT, [&](std::string_view k, writ::AnyVal t) {
            const uint64_t uid = std::strtoull(std::string(k).c_str(), nullptr, 10);
            if (!lir_installed_slots_.insert(uid).second) return;
            auto* dst = writ::deep_copy_object(t.resolve(), lir_in_for_(*a, prog));
            if (!dst) sp::fn_ice("cannot copy a CFG slot type");
            writ::AnyVal r; r.set_ref(dst);
            cfg_slot_type_note(uid, TypeRef(prog.type_pool.arena(), r, prog.type_pool.impl()));
        });
        pairs(sp::LR_WPAR, [&](std::string_view k, writ::AnyVal v) {
            parametric_wstatic_.try_emplace(std::strtoull(std::string(k).c_str(), nullptr, 10),
                                            std::string(v.template as_ptr<const writ::ArenaString>()->view()));
        });
    }
}

// LOGOS_SEMA_PERSIST_DUMP=<path>: the tables after collect, one line per entry.
void SemaChecker::persist_dump_(const std::vector<writ::Writ>& asts) {
    static int n = 0;
    auto s = take_snapshot(/*whole=*/true);
    s->metaprog_targets = metaprog_targets_;
    std::vector<const writ::MemHolder*> hs;
    for (auto& a : asts) hs.push_back(a.holder());
    s->funcs.materialize_all();
    s->generic_funcs.materialize_all();
    const std::string text = sema_persist::dump_snapshot(
        *s, [&](const writ::MemHolder* h) { return holder_id_(h); }, hs);
    const std::string path = std::format("{}.{}", std::getenv("LOGOS_SEMA_PERSIST_DUMP"), n++);
    if (FILE* f = std::fopen(path.c_str(), "w")) {
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
    install_snapshot(std::move(s));
}

// ── ADR 0045 R4d: the LIR contribution of an archive's ASTs ────────────────
//
// The producer is a consumer-mode sema over the archive's own ASTs (as binary
// ones). Right after each own AST is lowered, what it appended to the
// LProgram's decl vectors is copied into one Writ document, and what it did
// to an earlier AST's struct (a method appended, a type code set) is recorded
// as an op. A consumer copies the fragment into its pool instead of lowering.

namespace {
namespace sp = sema_persist;
template <class F> void for_lir_vectors(lir::LProgram& p, F&& f) {
    f(0, p.structs); f(1, p.struct_specializations); f(2, p.enums); f(3, p.functions);
    f(4, p.specializations); f(5, p.consts); f(6, p.type_aliases); f(7, p.traits);
    f(8, p.impls); f(9, p.inst_annotations); f(10, p.dispatch_entries); f(11, p.module_inner_docs);
}
static_assert(sp::kLirVectors == 12);
// The rest of an LProgram: lowering an AST R4d persists must not touch it (opaque_hidden is
// the sema section's).
std::vector<size_t> lir_side_state(const lir::LProgram& p) {
    return {p.trait_decls.size(), p.method_templates.size(), p.closure_bodies.size(),
            p.metaprog_handlers.size(), p.metaprog_targets.size(),
            p.pending_trait_facts.size(), p.metacall_sites.size(), p.pending.size(), p.factory_demands.size(),
            p.deem_plans.size(), p.cfg_classes.size(), p.deem_plan_insts.size(), p.macro_arg_blobs.size(),
            p.opaque_impls.size(), p.vtables.size(),
            p.drop_symbols.size(), p.dst_len_symbols.size(), p.lang_items.size()};
}
const writ::TinyObjectMap* tmap(writ::AnyVal v) {
    return v.is_ref() ? reinterpret_cast<const writ::TinyObjectMap*>(v.resolve()) : nullptr;
}
const writ::ObjectArray* tarr(writ::AnyVal v) {
    return v.is_ref() ? reinterpret_cast<const writ::ObjectArray*>(v.resolve()) : nullptr;
}
std::string_view tstr(writ::AnyVal v) {
    return v.is_ref() ? v.as_ptr<const writ::ArenaString>()->view() : std::string_view{};
}
writ::AnyVal ref_av(const void* p) { writ::AnyVal v; v.set_ref(p); return v; }
size_t method_count(lir_view::StructView sv) {
    auto* a = tarr(sv.self.mirror()->get(lir_schema::struct_keys::METHODS.code));
    return a ? a->size() : 0;
}
[[noreturn]] void lir_ice(const std::string& why) {
    std::fprintf(stderr, "internal: ADR 0045 R4d: %s\n", why.c_str());
    std::abort();
}
// Every function mirror a fragment holds: its free functions and
// specializations, its structs' methods, and the methods its ops append.
template <class F> void for_frag_fns(const writ::TinyObjectMap* frag, F&& f) {
    auto each = [&](const writ::ObjectArray* a, auto&& g) {
        for (uint64_t i = 0; a && i < a->size(); ++i) g(a->get(i));
    };
    for (uint8_t k : {3, 4}) each(tarr(frag->get(k + 1)), [&](writ::AnyVal v) { f(tmap(v)); });
    for (uint8_t k : {0, 1})
        each(tarr(frag->get(k + 1)), [&](writ::AnyVal v) {
            each(tarr(tmap(v)->get(lir_schema::struct_keys::METHODS.code)), [&](writ::AnyVal m) { f(tmap(m)); });
        });
    auto* ops = tarr(frag->get(sp::LF_OPS));
    for (uint64_t i = 0; ops && i + 3 < ops->size(); i += 4)
        if (ops->get(i).as_value<int64_t>() == sp::OP_APPEND_METHOD) f(tmap(ops->get(i + 3)));
}
}  // namespace


SemaChecker::LirOut& SemaChecker::lir_out_doc_(lir::LProgram&) {
    if (!lir_out_) {
        auto d = writ::make_doc(1u << 20);
        if (!d) lir_ice("cannot allocate the LIR document");
        lir_out_ = std::make_shared<LirOut>();
        lir_out_->doc = std::move(*d);
        lir_out_->ds = std::make_shared<writ::DeepCopyState>(lir_out_->doc.holder());
        lir_out_->ds->pre = archive_type_out_pre;
        lir_out_->ds->pre_ctx = &lir_out_->types;
        lir_out_->asts = *lir_out_->doc.make_object_map(64);
    }
    return *lir_out_;
}

uint32_t SemaChecker::lir_type_rid_(lir::LProgram& prog, TypeRef t) {
    LirOut& o = lir_out_doc_(prog);
    if (!writ::deep_copy_object(t.addr(), *o.ds)) return UINT32_MAX;
    auto it = o.types.rid.find(t.addr());
    return it == o.types.rid.end() ? UINT32_MAX : it->second;
}

void SemaChecker::lir_capture_begin_(lir::LProgram& prog) {
    LirOut& o = lir_out_doc_(prog);
    for_lir_vectors(prog, [&](size_t k, auto& v) { o.begin[k] = v.size(); });
    o.structs.clear();
    for (auto& sv : prog.structs) o.structs.emplace_back(method_count(sv), int64_t(sv.type_code()));
    o.side = lir_side_state(prog);
    o.infer.clear();
    for (auto& [k, _] : prog.infer_substs) o.infer.insert(k);
}

void SemaChecker::lir_capture_end_(lir::LProgram& prog) {
    LirOut& o = *lir_out_;
    auto& doc = o.doc;
    auto copy = [&](const uint8_t* p) {
        void* d = writ::deep_copy_object(p, *o.ds);
        if (!d) lir_ice(std::format("cannot copy a mirror of `{}`", file_));
        return ref_av(d);
    };
    auto frag = *doc.make_tiny_map_view(sp::LF_INFER + 1);
    for_lir_vectors(prog, [&](size_t k, auto& v) {
        auto arr = *doc.make_array(std::max<size_t>(1, v.size() - o.begin[k]));
        for (size_t j = o.begin[k]; j < v.size(); ++j) (void)arr.push_back(copy(v[j].self.addr()));
        (void)frag.put(uint8_t(k + 1), ref_av(arr.ptr()));
    });
    auto ops = *doc.make_array(4);
    auto op = [&](int64_t kind, lir_view::StructView sv, writ::AnyVal payload) {
        size_t same = 0;
        for (auto& x : prog.structs) same += x.pkg() == sv.pkg() && x.name() == sv.name();
        if (same != 1) lir_ice(std::format("`{}` changes struct `{}::{}`, which names {} structs", file_, sv.pkg(), sv.name(), same));
        (void)ops.push_back(writ::AnyVal::from_value<int64_t>(kind));
        (void)ops.push_back(ref_av(doc.make_string(sv.pkg())->ptr()));
        (void)ops.push_back(ref_av(doc.make_string(sv.name())->ptr()));
        (void)ops.push_back(payload);
    };
    for (size_t j = 0; j < o.structs.size(); ++j) {
        lir_view::StructView sv = prog.structs[j];
        auto* ms = tarr(sv.self.mirror()->get(lir_schema::struct_keys::METHODS.code));
        for (size_t m = o.structs[j].first; ms && m < ms->size(); ++m) op(sp::OP_APPEND_METHOD, sv, copy(ms->get(m).resolve()));
        if (int64_t(sv.type_code()) != o.structs[j].second)
            op(sp::OP_SET_TYPE_CODE, sv, writ::AnyVal::from_value<int64_t>(int64_t(sv.type_code())));
    }
    (void)frag.put(sp::LF_OPS, ref_av(ops.ptr()));
    auto infer = *doc.make_array(2);
    for (auto& [fn, subs] : prog.infer_substs) {
        if (o.infer.count(fn)) continue;
        auto pairs = *doc.make_array(std::max<size_t>(1, 2 * subs.size()));
        for (auto& [n, t] : subs) {
            (void)pairs.push_back(ref_av(doc.make_string(n)->ptr()));
            (void)pairs.push_back(t ? copy(t.addr()) : writ::AnyVal{});
        }
        (void)infer.push_back(ref_av(doc.make_string(fn)->ptr()));
        (void)infer.push_back(ref_av(pairs.ptr()));
    }
    (void)frag.put(sp::LF_INFER, ref_av(infer.ptr()));
    // An AST with a metaprog handler is lowered by every consumer: the metaprogram needs its bodies.
    bool handler = false;
    for_frag_fns(frag.ptr(), [&](const writ::TinyObjectMap* fn) {
        handler = handler || fn_is_metaprog_handler(tstr(fn->get(lir_schema::decl_keys::NAME.code)));
    });
    if (handler) return;
    const auto side = lir_side_state(prog);
    for (size_t k = 0; k < side.size(); ++k)
        if (side[k] != o.side[k])
            lir_ice(std::format("lowering `{}` writes LProgram state #{} (lir_side_state) the LIR document does not carry", file_, k));
    (void)o.asts.put(file_, ref_av(frag.ptr()));
}

// The document's root: the fragments, the WritStatic literals this compile
// registered itself, and every type object a non-type object refers to (the
// consumer interns those before copying).
std::string SemaChecker::lir_finish_(lir::LProgram& prog) {
    if (!lir_out_) {
        lir_capture_begin_(prog);   // no own AST: an empty document
    }
    LirOut& o = *lir_out_;
    auto& doc = o.doc;
    auto root = *doc.make_tiny_map_view(11);
    (void)root.put(sp::LR_ASTS, ref_av(o.asts.ptr()));
    if (!o.sema.is_null()) (void)root.put(sp::LR_SEMA, o.sema);
    auto wreg = *doc.make_array(2), wcfg = *doc.make_array(2), wpar = *doc.make_array(2);
    auto str = [&](std::string_view v) { return ref_av(doc.make_string(v)->ptr()); };
    std::vector<std::pair<std::string, writ::AnyVal>> reg;
    prog.wstatic_registry_.for_each([&](std::string_view k, writ::AnyVal v) {
        if (!v.is_null() && !lir_installed_wkeys_.count(std::string(k))) reg.emplace_back(std::string(k), v);
    });
    std::sort(reg.begin(), reg.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& [k, v] : reg) {
        void* d = writ::deep_copy_object(v.resolve(), *o.ds);
        if (!d) lir_ice("cannot copy a WritStatic literal");
        (void)wreg.push_back(str(k));
        (void)wreg.push_back(ref_av(d));
        const uint64_t h = std::strtoull(k.c_str(), nullptr, 10);
        if (auto c = prog.wstatic_cfgs.find(h); c != prog.wstatic_cfgs.end()) {
            (void)wcfg.push_back(str(k));
            (void)wcfg.push_back(str(c->second));
        }
        if (auto c = parametric_wstatic_.find(h); c != parametric_wstatic_.end()) {
            (void)wpar.push_back(str(k));
            (void)wpar.push_back(str(c->second));
        }
    }
    (void)root.put(sp::LR_WREG, ref_av(wreg.ptr()));
    (void)root.put(sp::LR_WCFG, ref_av(wcfg.ptr()));
    (void)root.put(sp::LR_WPAR, ref_av(wpar.ptr()));
    auto wslot = *doc.make_array(2);
    std::vector<std::pair<uint64_t, TypeRef>> slots;
    for (auto& [uid, t] : cfg_slot_types())
        if (t && !lir_installed_slots_.count(uid)) slots.emplace_back(uid, t);
    std::sort(slots.begin(), slots.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& [uid, t] : slots) {
        void* d = writ::deep_copy_object(t.addr(), *o.ds);
        if (!d) lir_ice("cannot copy a CFG slot type");
        (void)wslot.push_back(str(std::to_string(uid)));
        (void)wslot.push_back(ref_av(d));
    }
    (void)root.put(sp::LR_WSLOT, ref_av(wslot.ptr()));
    (void)root.put(sp::LR_PROBE, str(sp::producer_probe()));
    // R5j: every type this archive is the home of, with its TYPE_RID and fingerprint, and the index.
    auto types = *doc.make_array(std::max<size_t>(1, o.types.own.size()));
    auto index = *doc.make_object_map(64);
    const TypePoolImpl* pi = prog.type_pool.impl();
    for (size_t rid = 0; rid < o.types.own.size(); ++rid) {
        const uint8_t* src = o.types.own[rid];
        auto* dst = static_cast<writ::TinyObjectMap*>(o.ds->resolve(src));
        writ::AnyVal sa; sa.set_ref(src);
        const TypeRef t(prog.type_pool.arena(), sa, pi);
        const LogosType::TypeUID uid = prog.type_pool.uid_of(t);
        if (!dst || uid == LogosType::TypeUID{}) lir_ice(std::format("type `{}` was not minted by this compile", type_str(t)));
        auto u = doc.make_string(std::string_view(reinterpret_cast<const char*>(uid.bytes), sizeof(uid.bytes)));
        writ::TinyMapView dv(dst, doc.holder());
        if (!u || !dv.put(sema_schema::TYPE_UID.code, ref_av(u->ptr())) ||
            !dv.put(sema_schema::TYPE_RID.code, writ::AnyVal::from_value<int64_t>(int64_t(rid))))
            lir_ice("cannot stamp a type");
        (void)types.push_back(ref_av(dst));
        const LogosType::TypeUID key = type_bucket_key(uid, t.to_builder());
        const std::string_view kv(reinterpret_cast<const char*>(key.bytes), sizeof(key.bytes));
        const writ::AnyVal prev = index.get(kv);
        if (prev.is_null()) {
            (void)index.put(kv, ref_av(dst));
        } else if (writ::TypeTag::read_before(prev.resolve()).type_code() == writ::tc::ARRAY) {
            (void)writ::ArrayView(prev.as_ptr<writ::ObjectArray>(), doc.holder()).push_back(ref_av(dst));
        } else {
            auto arr = *doc.make_array(2);
            (void)arr.push_back(prev);
            (void)arr.push_back(ref_av(dst));
            (void)index.put(kv, ref_av(arr.ptr()));
        }
    }
    (void)root.put(sp::LR_INDEX, ref_av(index.ptr()));
    auto deps = *doc.make_array(2);
    for (auto& m : archive_types_modules()) {
        (void)deps.push_back(str(m));
        (void)deps.push_back(str(bound_archive_digest(m)));
    }
    (void)root.put(sp::LR_VERSION, writ::AnyVal::from_value<int64_t>(sp::kLirVersion));
    (void)root.put(sp::LR_DEPS, ref_av(deps.ptr()));
    (void)root.put(sp::LR_TYPES, ref_av(types.ptr()));
    doc.set_root(ref_av(root.ptr()));
    auto c = writ::compactify(doc);
    if (!c) lir_ice("cannot compact the LIR document");
    const auto& ch = c->holder()->arena().head();
    std::string r(reinterpret_cast<const char*>(ch.data()), ch.used);
    lir_out_.reset();
    return r;
}

// R5j: an archive's types are not copied: they are canonical in place (archive_type_in_pre).
writ::DeepCopyState& SemaChecker::lir_in_for_(const sp::ArchiveSema& a, lir::LProgram& prog) {
    const sp::LirDoc& d = sp::lir_doc(a);
    auto& slot = lir_in_[d.holder];
    if (slot) return *slot;
    prog.type_pool.ctr_or_init();
    slot = std::make_shared<writ::DeepCopyState>(prog.type_pool.holder());
    slot->pre = archive_type_in_pre;
    slot->pre_ctx = pool_;
    return *slot;
}

bool SemaChecker::lir_install_(lir::LProgram& prog) {
    static const bool off = [] {
        const char* e = std::getenv("LOGOS_LIR_PERSIST");
        return e && e[0] == '0';
    }();
    if (off || !binary_symbols_ || !lir_covered_.count(holder_)) return false;
    const sp::BinaryAst* b = sp::binary_ast(holder_);
    if (!b || !b->archive->has_section) return false;
    const sp::LirDoc& d = sp::lir_doc(*b->archive);
    if (!d.holder) return false;
    auto* root = tmap(ref_av(d.root));
    // An archive this compile does not link: its bodies are not in binary_symbols, so lowering differs.
    if (!binary_symbols_->count(std::string(tstr(root->get(sp::LR_PROBE))))) return false;
    writ::AnyVal fv = reinterpret_cast<const writ::ObjectMap*>(root->get(sp::LR_ASTS).resolve())->get(file_);
    if (!fv.is_ref()) return false;   // the producer leaves it to be lowered (a metaprog handler's AST)
    auto* frag = tmap(fv);
    bool body = false;
    for_frag_fns(frag, [&](const writ::TinyObjectMap* fn) {
        auto n = tstr(fn->get(lir_schema::decl_keys::NAME.code));
        body = body || fn_is_metaprog_handler(n) || fn_is_metaprog_keep(n);
    });
    if (body) return false;
    // A method appended to a struct another file declares (`impl Box<str>` beside `Box`): when that
    // struct is not lowered yet in this compile, the file is lowered from its AST instead.
    if (auto* ops0 = tarr(frag->get(sp::LF_OPS)))
        for (uint64_t i = 0; i + 3 < ops0->size(); i += 4)
            if (std::none_of(prog.structs.begin(), prog.structs.end(), [&](auto& x) {
                    return x.pkg() == tstr(ops0->get(i + 1)) && x.name() == tstr(ops0->get(i + 2)); }))
                return false;
    writ::DeepCopyState& ds = lir_in_for_(*b->archive, prog);
    lower_module_prescan_(cur_root_);
    const writ::Arena* pa = prog.type_pool.arena();
    auto copy = [&](writ::AnyVal v) {
        void* p = writ::deep_copy_object(v.resolve(), ds);
        if (!p) lir_ice(std::format("cannot copy a mirror of `{}`", file_));
        return lir_view::DeclRef(pa, static_cast<const uint8_t*>(p));
    };
    // A template body by external ref: the export as this process registered it.
    auto ext = [&](lir_view::FunctionView fn) {
        if (!fn.body_external_ref().arena_id().is_valid()) return;
        auto look = writ::global_arena_pool().lookup_export(fn.name());
        if (!look.ok()) lir_ice(std::format("the template body of `{}` is not exported here", fn.name()));
        (void)writ::TinyMapView(reinterpret_cast<writ::TinyObjectMap*>(const_cast<uint8_t*>(fn.self.addr())),
                                prog.type_pool.holder())
            .put(lir_schema::decl_keys::BODY_EXTERNAL_REF.code, writ::external_ref_av(look.arena_id, look.obj_id));
    };
    // R5k: an item of an adopted archive is read where it lies (a change to a struct copies it first).
    static const bool inplace_off = [] {
        const char* e = std::getenv("LOGOS_LIR_INPLACE");
        return e && e[0] == '0';
    }();
    const ArchiveTypeDoc* home = archive_types_of(frag);
    const bool inplace = !inplace_off && home && archive_type_adopted(home);
    for_lir_vectors(prog, [&](size_t k, auto& v) {
        using V = typename std::decay_t<decltype(v)>::value_type;
        auto* arr = tarr(frag->get(uint8_t(k + 1)));
        for (uint64_t i = 0; arr && i < arr->size(); ++i) {
            if (inplace) {
                v.push_back(V{lir_view::DeclRef(home->arena, arr->get(i).resolve())});
                continue;
            }
            V x{copy(arr->get(i))};
            if constexpr (std::is_same_v<V, lir::LFunctionPtr>) ext(x);
            if constexpr (std::is_same_v<V, lir_view::StructView>)
                for (auto m : x.methods()) ext(m);
            v.push_back(x);
        }
    });
    auto* infer = tarr(frag->get(sp::LF_INFER));
    for (uint64_t i = 0; infer && i + 1 < infer->size(); i += 2) {
        auto& subs = prog.infer_substs[std::string(tstr(infer->get(i)))];
        auto* pairs = tarr(infer->get(i + 1));
        for (uint64_t j = 0; j + 1 < pairs->size(); j += 2) {
            writ::AnyVal t = pairs->get(j + 1);
            subs.emplace_back(std::string(tstr(pairs->get(j))),
                              t.is_ref() ? TypeRef(pa, ref_av(copy(t).addr()), prog.type_pool.impl()) : TypeRef{});
        }
    }
    auto* ops = tarr(frag->get(sp::LF_OPS));
    for (uint64_t i = 0; ops && i + 3 < ops->size(); i += 4) {
        const std::string_view pkg = tstr(ops->get(i + 1)), name = tstr(ops->get(i + 2));
        lir_view::StructView* host = nullptr;
        for (auto& x : prog.structs)
            if (x.pkg() == pkg && x.name() == name) {
                if (host) lir_ice(std::format("`{}` changes struct `{}::{}`, which names two structs", file_, pkg, name));
                host = &x;
            }
        if (!host) lir_ice(std::format("`{}` changes struct `{}::{}`, which is not lowered", file_, pkg, name));
        if (ops->get(i).as_value<int64_t>() == sp::OP_APPEND_METHOD) {
            lir::LFunctionPtr m{copy(ops->get(i + 3))};
            ext(m);
            lir_mirror_struct_append_method(prog, *host, m);
        } else {
            lir_mirror_struct_set_type_code(prog, *host, uint64_t(ops->get(i + 3).as_value<int64_t>()));
        }
    }
    return true;
}

}  // namespace logos::compiler
