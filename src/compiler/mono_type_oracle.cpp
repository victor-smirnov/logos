// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0059 R1a: the metaprogram round's mono, kept as the host's type oracle.

#include "mono_impl.hpp"
#include "logos/compiler/sha256.hpp"

#include <utility>

namespace logos::compiler {

namespace {
// The round's program is lent to the oracle's mono for one call (its out_ is
// what every rule of the C-OBL env, the substitution and the layout engine reads).
struct Lend {
    lir::LProgram& a;
    lir::LProgram& b;
    Lend(lir::LProgram& x, lir::LProgram& y) : a(x), b(y) { std::swap(a, b); }
    ~Lend() { std::swap(a, b); }
};
}  // namespace

MonoTypeOracle::MonoTypeOracle(std::unique_ptr<Mono> m) : m_(std::move(m)) {}
MonoTypeOracle::~MonoTypeOracle() = default;

bool MonoTypeOracle::holds(lir::LProgram& prog, TypeRef self, std::string_view trait,
                           const std::map<std::string, std::vector<std::string>>& bounds) {
    Lend lend(m_->out_, prog);
    TypeModuleScope tms(&m_->out_.pkg_module_ids);
    LangItemsScope lis(&m_->out_.lang_items);
    obl::Env env = m_->obl_env_();
    env.param_holds = [&](TypeRef tv, std::string_view tr, const std::vector<TypeRef>&) {
        if (tv.kind() != LogosType::Kind::TypeVar) return false;
        if (tr == env.lang.sized) return true;
        auto it = bounds.find(std::string(tv.type_var_name()));
        return it != bounds.end() && obl::bounds_imply(env, it->second, tr);
    };
    // A type parameter here is a declaration's, with its bounds: not an open variable.
    env.is_open = [](TypeRef) { return false; };
    return obl::select(m_->obl_table_now_(), env, trait, self, {}).holds();
}

std::optional<std::pair<uint64_t, uint64_t>> MonoTypeOracle::layout(lir::LProgram& prog, TypeRef t) {
    Lend lend(m_->out_, prog);
    TypeModuleScope tms(&m_->out_.pkg_module_ids);
    LangItemsScope lis(&m_->out_.lang_items);
    // A nominal the template registry cannot resolve would be sized {8,8} (a
    // decline): refuse it here instead, anywhere in the type.
    std::function<bool(TypeRef)> sizable = [&](TypeRef x) {
        using K = LogosType::Kind;
        if (!x) return false;
        switch (x.kind()) {
        case K::Struct: case K::ZonedStruct: {
            SubstMap m;
            if (!m_->resolve_struct_layout(x, m).valid()) return false;
            break;
        }
        case K::Error: case K::InferredType: case K::AssocType: case K::CfgSlotType:
        case K::Generic: case K::ImplTrait: case K::TypeVar: case K::ConstVar:
            return false;
        default: break;
        }
        for (auto a : x.type_args()) if (!sizable(a)) return false;
        for (auto e : x.tuple_elems()) if (!sizable(e)) return false;
        if (x.kind() == K::Array && !sizable(x.elem())) return false;
        return true;
    };
    if (!sizable(t)) return std::nullopt;
    auto l = m_->mono_abi_layout(t);
    return std::pair<uint64_t, uint64_t>{l.size, l.align};
}

TypeRef MonoTypeOracle::subst(lir::LProgram& prog, TypeRef t,
                              const std::vector<std::pair<std::string, TypeRef>>& s) {
    Lend lend(m_->out_, prog);
    TypeModuleScope tms(&m_->out_.pkg_module_ids);
    LangItemsScope lis(&m_->out_.lang_items);
    SubstMap m;
    for (auto& [k, v] : s) m[k] = v;
    return m_->subst_type(t, m);
}

uint64_t MonoTypeOracle::stable_id(lir::LProgram& prog, TypeRef t) {
    Lend lend(m_->out_, prog);
    TypeModuleScope tms(&m_->out_.pkg_module_ids);
    LangItemsScope lis(&m_->out_.lang_items);
    return type_hash_64bit(type_hash_23(Mono::type_id_canon(t)));
}

bool MonoTypeOracle::is_unsized(lir::LProgram& prog, TypeRef t) {
    Lend lend(m_->out_, prog);
    TypeModuleScope tms(&m_->out_.pkg_module_ids);
    LangItemsScope lis(&m_->out_.lang_items);
    return m_->pointee_meta_(t) != layout::Meta::Thin;
}

TypeRef MonoTypeOracle::fat_pointee(lir::LProgram& prog, TypeRef ref) {
    Lend lend(m_->out_, prog);
    LangItemsScope lis(&m_->out_.lang_items);
    if (ref.elem()) return m_->obl_env_().unsized_of(ref);
    auto as = ref.type_args();
    return m_->build_generic_struct_typeref(std::string(ref.struct_name()), std::vector<TypeRef>(as.begin(), as.end()),
                                            std::string(ref.pkg_name()));
}

static std::string decl_key(std::string_view pkg, std::string_view name) {
    size_t cut = name.find_last_of(".:");
    if (cut != std::string_view::npos) name = name.substr(cut + 1);
    return std::string(pkg) + "::" + std::string(name);
}

lir_view::StructView MonoTypeOracle::struct_decl(std::string_view path) {
    for (auto& sd : m_->in_.structs)
        if (sd && sd.name().find('$') == std::string_view::npos && !sd.is_specialization() &&
            decl_key(sd.pkg(), sd.name()) == path)
            return sd;
    return {};
}

lir_view::EnumView MonoTypeOracle::enum_decl(std::string_view path) {
    for (auto& ed : m_->in_.enums)
        if (ed.self.addr() && ed.name().find('$') == std::string_view::npos && decl_key(ed.pkg(), ed.name()) == path)
            return ed;
    return {};
}

}  // namespace logos::compiler
