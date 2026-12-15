// ADR 0030 S9 (C-OBL) — see obligation.hpp.
#include "obligation.hpp"

#include <algorithm>
#include <unordered_set>

namespace logos::compiler::obl {

using K = LogosType::Kind;

LangIds LangIds::active() {
    auto id = [](std::string_view lang) { return std::string(lang_item_identity(lang)); };
    return {id("copy"), id("clone"), id("sized"), id("fn"), id("fn_mut"), id("fn_once"),
            id("eq"), id("partial_eq"), id("ord"), id("partial_ord")};
}

namespace {
std::string_view declared_name(std::string_view n);
}

// unify takes a pattern of another kind only when the pattern is a variable.
std::string ImplTable::head_key(TypeRef t) {
    if (!t || t.kind() == K::TypeVar || t.kind() == K::ConstVar) return {};
    std::string k(1, static_cast<char>(static_cast<int>(t.kind()) + 1));
    if (t.kind() == K::Struct || t.kind() == K::ZonedStruct) k += declared_name(t.struct_name());
    else if (t.kind() == K::Enum) k += declared_name(t.enum_name());
    return k;
}

void ImplTable::add(ImplFact f) {
    const uint32_t i = static_cast<uint32_t>(facts_.size());
    OfTrait& o = by_trait_[f.trait];
    o.all.push_back(i);
    std::string h = head_key(f.self);
    (h.empty() ? o.wild : o.by_head[std::move(h)]).push_back(i);
    facts_.push_back(std::move(f));
}

void ImplTable::truncate(size_t n) {
    while (facts_.size() > n) {
        OfTrait& o = by_trait_[facts_.back().trait];
        o.all.pop_back();
        std::string h = head_key(facts_.back().self);
        (h.empty() ? o.wild : o.by_head[h]).pop_back();
        facts_.pop_back();
    }
}

const std::vector<uint32_t>& ImplTable::of(std::string_view trait) const {
    static const std::vector<uint32_t> none;
    auto it = by_trait_.find(std::string(trait));
    return it == by_trait_.end() ? none : it->second.all;
}

void ImplTable::of_head(std::string_view trait, TypeRef self, std::vector<uint32_t>& out) const {
    out.clear();
    auto it = by_trait_.find(std::string(trait));
    if (it == by_trait_.end()) return;
    const OfTrait& o = it->second;
    auto add = [&](const std::string& h) {
        if (auto b = o.by_head.find(h); b != o.by_head.end()) out.insert(out.end(), b->second.begin(), b->second.end());
    };
    out.insert(out.end(), o.wild.begin(), o.wild.end());
    if (std::string h = head_key(self); !h.empty()) add(h);
    if (self && self.kind() == K::Slice)   // a `&[E]` meets the `&T` impls, a `&mut [E]` the `&mut T` ones
        add(std::string(1, static_cast<char>(static_cast<int>(self.mut_ptr() ? K::MutRef : K::Ref) + 1)));
    // ADR 0043 D1: a trait object meets the impls of its form (`Box<T>`, `&T`, `&mut T`).
    if (self && self.kind() == K::TraitObject && !self.raw_fat()) {
        if (self.handle_kind().owning_object()) add(std::string(1, static_cast<char>(static_cast<int>(K::Struct) + 1)) + "Box");
        else add(std::string(1, static_cast<char>(static_cast<int>(self.handle_kind().mut_object() ? K::MutRef : K::Ref) + 1)));
    }
    std::sort(out.begin(), out.end());
}

namespace {

bool is_generic(const std::vector<std::string>& g, std::string_view n) {
    return std::find(g.begin(), g.end(), n) != g.end();
}

// A nominal's declared name: mono's instances carry their instance spelling
// (`RangeOfIncl$G1$i64`, a `$M<hash>` package fingerprint) in the name.
std::string_view declared_name(std::string_view n) {
    if (auto p = n.find("$G"); p != std::string_view::npos) n = n.substr(0, p);
    if (auto p = n.find("$M"); p != std::string_view::npos) n = n.substr(0, p);
    return n;
}

bool same_nominal(std::string_view pa, std::string_view pb, std::string_view na, std::string_view nb) {
    return declared_name(na) == declared_name(nb) && (pa.empty() || pb.empty() || pa == pb);
}

}  // namespace

// The environment of the solver running on this thread: `unify` binds a const
// length through it.
static thread_local const Env* t_env = nullptr;
struct EnvScope {
    const Env* prev;
    explicit EnvScope(const Env& e) : prev(t_env) { t_env = &e; }
    ~EnvScope() { t_env = prev; }
};

// One type: a primitive scalar IS its kind, whichever pool (or none) carries it.
static bool same_type(TypeRef a, TypeRef b) {
    if (!a || !b) return !a && !b;
    if (is_kind_identity_leaf(a.kind()) || is_kind_identity_leaf(b.kind())) return a.kind() == b.kind();
    return types_equal(a, b);
}

TypeRef object_form_slot(TypeRef c, TypeRef p) {
    if (!c || !p || c.kind() != K::TraitObject || c.raw_fat()) return {};
    if (p.kind() == (c.handle_kind().mut_object() ? K::MutRef : K::Ref))
        return p.pointee();
    return {};
}

bool unify(TypeRef c, TypeRef p, const std::vector<std::string>& generics, Subst& s, std::string_view pack) {
    if (!c || !p) return false;
    // `(A...)`: the one-element tuple of the pack takes the whole tuple.
    if (!pack.empty() && p.kind() == K::Tuple && c.kind() == K::Tuple) {
        auto pe = p.tuple_elems();
        if (pe.size() == 1 && pe[0].kind() == K::TypeVar && pe[0].type_var_name() == pack) {
            s[std::string(pack)] = c;
            return true;
        }
    }
    if ((p.kind() == K::TypeVar || p.kind() == K::ConstVar) && is_generic(generics, p.type_var_name())) {
        if (c.kind() == K::Str) return false;   // `str` is not `[T]`: no T is its element
        std::string n(p.type_var_name());
        if (auto it = s.find(n); it != s.end()) return same_type(c, it->second) || unify(c, it->second, {}, s);
        s.emplace(std::move(n), c);
        return true;
    }
    // ADR 0047: `&dyn Tr` is `&T`, `&mut dyn Tr` `&mut T`.
    if (TypeRef inner = object_form_slot(c, p); inner && t_env && t_env->unsized_dyn_of)
        return unify(t_env->unsized_dyn_of(c), inner, generics, s, pack);
    if (p.kind() != c.kind()) return false;   // `[T]` and `&[T]` are two types, as in Rust
    switch (p.kind()) {
    case K::Ptr:
        return p.mut_ptr() == c.mut_ptr() && unify(c.pointee(), p.pointee(), generics, s, pack);
    case K::Ref:
    case K::MutRef:
        return unify(c.pointee(), p.pointee(), generics, s, pack);
    case K::Slice:   // `&[T]` and `&mut [T]` are two types
        return p.mut_ptr() == c.mut_ptr() && unify(c.elem(), p.elem(), generics, s, pack);
    case K::UnsizedSlice:
        return unify(c.elem(), p.elem(), generics, s, pack);
    case K::Array:
        // `[T; N]` with N a const generic: any length, and N is that length.
        if (!p.arr_size_var().empty()) {
            if (!unify(c.elem(), p.elem(), generics, s, pack)) return false;
            std::string n(p.arr_size_var());
            if (!is_generic(generics, n) || !c.arr_size_var().empty() || !t_env || !t_env->len_type) return true;
            if (auto it = s.find(n); it != s.end())
                return !it->second.const_val() || *it->second.const_val() == static_cast<int64_t>(c.arr_size());
            s.emplace(std::move(n), t_env->len_type(c.arr_size()));
            return true;
        }
        return p.arr_size() == c.arr_size() && unify(c.elem(), p.elem(), generics, s, pack);
    case K::Struct:
    case K::ZonedStruct:
    case K::Enum: {
        const bool st = p.kind() != K::Enum;
        if (!same_nominal(p.pkg_name(), c.pkg_name(), st ? p.struct_name() : p.enum_name(),
                          st ? c.struct_name() : c.enum_name()))
            return false;
        auto pa = p.type_args(), ca = c.type_args();
        if (pa.size() != ca.size()) return false;
        for (size_t i = 0; i < pa.size(); ++i)
            if (!unify(ca[i], pa[i], generics, s, pack)) return false;
        return true;
    }
    case K::Tuple: {
        auto pe = p.tuple_elems(), ce = c.tuple_elems();
        if (pe.size() != ce.size()) return false;
        for (size_t i = 0; i < pe.size(); ++i)
            if (!unify(ce[i], pe[i], generics, s, pack)) return false;
        return true;
    }
    case K::FnPtr: {
        auto pp = p.closure_params(), cp = c.closure_params();
        if (pp.size() != cp.size()) return false;
        for (size_t i = 0; i < pp.size(); ++i)
            if (!unify(cp[i], pp[i], generics, s, pack)) return false;
        if (!p.closure_ret() || !c.closure_ret()) return !p.closure_ret() && !c.closure_ret();
        return unify(c.closure_ret(), p.closure_ret(), generics, s, pack);
    }
    case K::IntLit:
        return p.const_val() && c.const_val() ? *p.const_val() == *c.const_val() : types_equal(c, p);
    case K::TraitObject: {
        // `Box<dyn Error + 'a>` is `Box<dyn Error>` to selection: the object's
        // trait, form (owning kind, auto bounds) and trait arguments decide;
        // its region does not (selection is region-erased, as in rustc).
        if (!same_nominal(p.pkg_name(), c.pkg_name(), p.trait_name(), c.trait_name()) ||
            p.const_val().value_or(0) != c.const_val().value_or(0))
            return false;
        auto pa = p.type_args(), ca = c.type_args();
        if (pa.size() != ca.size()) return false;
        for (size_t i = 0; i < pa.size(); ++i)
            if (!unify(ca[i], pa[i], generics, s, pack)) return false;
        return true;
    }
    default:
        if (is_kind_identity_leaf(p.kind())) return true;
        return types_equal(c, p);
    }
}

bool mentions_generic(TypeRef t, const std::vector<std::string>& g) {
    if (!t) return false;
    if ((t.kind() == K::TypeVar || t.kind() == K::ConstVar) && is_generic(g, t.type_var_name())) return true;
    if (t.kind() == K::Array && !t.arr_size_var().empty() && is_generic(g, t.arr_size_var())) return true;
    if (mentions_generic(t.pointee(), g) || mentions_generic(t.elem(), g)) return true;
    for (auto a : t.type_args()) if (mentions_generic(a, g)) return true;
    for (auto e : t.tuple_elems()) if (mentions_generic(e, g)) return true;
    for (auto p : t.closure_params()) if (mentions_generic(p, g)) return true;
    return mentions_generic(t.closure_ret(), g);
}

// `v` occurs in `t` under `s` (heads_unify's generics `vars`).
static bool occurs_(std::string_view v, TypeRef t, const std::vector<std::string>& vars, const Subst& s) {
    for (int n = 0; t && (t.kind() == K::TypeVar || t.kind() == K::ConstVar) && n < 64; ++n) {
        if (!is_generic(vars, t.type_var_name())) return false;
        if (t.type_var_name() == v) return true;
        auto it = s.find(std::string(t.type_var_name()));
        if (it == s.end()) return false;
        t = it->second;
    }
    if (!t) return false;
    if (occurs_(v, t.pointee(), vars, s) || occurs_(v, t.elem(), vars, s) || occurs_(v, t.closure_ret(), vars, s)) return true;
    for (auto x : t.type_args()) if (occurs_(v, x, vars, s)) return true;
    for (auto x : t.tuple_elems()) if (occurs_(v, x, vars, s)) return true;
    for (auto x : t.closure_params()) if (occurs_(v, x, vars, s)) return true;
    return false;
}

bool heads_unify(TypeRef a, TypeRef b, const std::vector<std::string>& vars, Subst& s) {
    auto var = [&](TypeRef t) {
        return t && (t.kind() == K::TypeVar || t.kind() == K::ConstVar) && is_generic(vars, t.type_var_name());
    };
    auto resolve = [&](TypeRef t) {
        for (int n = 0; var(t) && n < 64; ++n) {
            auto it = s.find(std::string(t.type_var_name()));
            if (it == s.end()) break;
            t = it->second;
        }
        return t;
    };
    a = resolve(a);
    b = resolve(b);
    if (!a || !b) return false;
    if (var(a) && var(b) && a.type_var_name() == b.type_var_name()) return true;
    // The occurs check: `T = &T` has no finite solution (`Borrow<T> for T` and `Borrow<T> for &T`
    // do not overlap).
    if (var(a)) { if (occurs_(a.type_var_name(), b, vars, s)) return false; s[std::string(a.type_var_name())] = b; return true; }
    if (var(b)) { if (occurs_(b.type_var_name(), a, vars, s)) return false; s[std::string(b.type_var_name())] = a; return true; }
    if (a.kind() != b.kind()) return false;
    auto str_elem = [](TypeRef t) { return t.elem() && TypeRef(t.elem()).kind() == K::Str; };
    auto all = [&](auto xs, auto ys) {
        if (xs.size() != ys.size()) return false;
        for (size_t i = 0; i < xs.size(); ++i)
            if (!heads_unify(xs[i], ys[i], vars, s)) return false;
        return true;
    };
    switch (a.kind()) {
    case K::Ptr:
        return a.mut_ptr() == b.mut_ptr() && heads_unify(a.pointee(), b.pointee(), vars, s);
    case K::Ref:
    case K::MutRef:
        return heads_unify(a.pointee(), b.pointee(), vars, s);
    // `str` is a slice whose element is the `Str` byte unit, which is no type:
    // `[E]` does not unify with `str` (rustc: `str` and `[u8]` are distinct).
    case K::Slice:
        return a.mut_ptr() == b.mut_ptr() && str_elem(a) == str_elem(b) &&
               heads_unify(a.elem(), b.elem(), vars, s);
    case K::UnsizedSlice:
        return str_elem(a) == str_elem(b) && heads_unify(a.elem(), b.elem(), vars, s);
    case K::Array:
        if (a.arr_size_var().empty() && b.arr_size_var().empty() && a.arr_size() != b.arr_size()) return false;
        return heads_unify(a.elem(), b.elem(), vars, s);
    case K::Struct:
    case K::ZonedStruct:
    case K::Enum: {
        const bool st = a.kind() != K::Enum;
        if (!same_nominal(a.pkg_name(), b.pkg_name(), st ? a.struct_name() : a.enum_name(),
                          st ? b.struct_name() : b.enum_name()))
            return false;
        return all(a.type_args(), b.type_args());
    }
    case K::Tuple:
        return all(a.tuple_elems(), b.tuple_elems());
    case K::FnPtr:
        if (!all(a.closure_params(), b.closure_params())) return false;
        if (!a.closure_ret() || !b.closure_ret()) return !a.closure_ret() && !b.closure_ret();
        return heads_unify(a.closure_ret(), b.closure_ret(), vars, s);
    default:
        if (is_kind_identity_leaf(a.kind())) return true;
        return types_equal(a, b);
    }
}

namespace {

struct Solver {
    const ImplTable& table;
    const Env& env;
    const FnSig* sig = nullptr;
    int depth = 0;

    // The callable's parameters and result against the bound's `Fn(A…) -> R`.
    bool sig_matches(TypeRef callable) const {
        return callable.kind() == K::Closure || callable.kind() == K::FnPtr || callable.kind() == K::FnItem
            ? sig_matches(callable.closure_params(), callable.closure_ret())
            : sig_matches(callable.type_args(), object_binding(callable, "Output"));
    }
    bool sig_matches(const std::vector<TypeRef>& got, TypeRef ret) const {
        if (!sig || !env.same_shape) return true;
        auto tv = [&](TypeRef t) { return !t || (env.mentions_tv && env.mentions_tv(t)); };
        for (auto w : sig->params) if (tv(w)) return true;
        if (sig->ret && tv(sig->ret)) return true;
        for (auto g : got) if (tv(g)) return true;
        if (ret && tv(ret)) return true;
        if (got.size() != sig->params.size()) return false;
        for (size_t i = 0; i < got.size(); ++i)
            if (!env.same_shape(got[i], sig->params[i])) return false;
        if (sig->ret && ret && !env.same_shape(ret, sig->ret)) return false;
        return true;
    }

    bool scalar(TypeRef t) const { return is_primitive_scalar_kind(t.kind()); }

    bool all_hold(std::string_view trait, const std::vector<TypeRef>& ts) {
        for (auto t : ts)
            if (!select(trait, t, {}).holds()) return false;
        return true;
    }

    // Compiler rules (Rust's builtin impls); nullopt = no rule for this pair.
    std::optional<bool> builtin(std::string_view trait, TypeRef self, const std::vector<TypeRef>& args) {
        const LangIds& l = env.lang;
        const K k = self.kind();
        if (!l.sized.empty() && trait == l.sized)
            return !(k == K::UnsizedSlice || k == K::UnsizedDyn);
        // Copy is a marker: a builtin rule needs no method. Clone carries `clone`,
        // so it holds only by an impl whose method can be called.
        const bool copy = !l.copy.empty() && trait == l.copy;
        if (copy) {
            if (self.exclusive_borrow()) return false;
            if (scalar(self) || k == K::Never || k == K::Ref || k == K::Ptr || k == K::FnPtr || k == K::FnItem)
                return true;
            if (k == K::Slice) return !self.owning_slice();
            if (k == K::TraitObject) return self.trait_object_copy();
            if (k == K::Tuple) return all_hold(trait, self.tuple_elems());
            if (k == K::Array) return all_hold(trait, {self.elem()});
            if (k == K::Closure && self.closure_literal_id()) return all_hold(trait, self.closure_captures());
            if ((k == K::Struct || k == K::ZonedStruct || k == K::Enum) && env.nominal_copy && env.nominal_copy(self))
                return true;
            return std::nullopt;
        }
        // ADR 0053 D6: a closure is Clone iff every capture field is (rustc's builtin
        // impl; mono builds the field-wise `clone`), a fn item or fn pointer always.
        // An erased closure form records no fields.
        if (!l.clone.empty() && trait == l.clone && (k == K::FnPtr || k == K::FnItem)) return true;
        if (k == K::Closure && self.closure_literal_id() && !l.clone.empty() && trait == l.clone)
            return all_hold(trait, self.closure_captures());
        const bool fn = !l.fn.empty() && trait == l.fn;
        const bool fn_mut = !l.fn_mut.empty() && trait == l.fn_mut;
        const bool fn_once = !l.fn_once.empty() && trait == l.fn_once;
        if (fn || fn_mut || fn_once) {
            if (k == K::FnPtr || k == K::FnItem) return sig_matches(self);
            const int need = fn ? 0 : fn_mut ? 1 : 2;
            // ADR 0052 D5: a `dyn Fn*` object. The pointee and an owning Box are the
            // object's family (`Box<F>: Fn*` as `F`); `&F` is `Fn*` when F is `Fn`,
            // `&mut F` is `FnMut` / `FnOnce` when F is `FnMut` (A06). A raw pointer is none.
            if (const HandleKind h = self.handle_kind(); h.fn != TypeRef::FnFamily::Unstated && !h.smart) {
                if (h.form == HandleKind::Form::Raw || !sig_matches(h.object)) return false;
                const int has = static_cast<int>(h.fn) - 1;
                if (h.form == HandleKind::Form::Ref) return has == 0;
                if (h.form == HandleKind::Form::RefMut) return has <= 1 && need >= 1;
                return has <= need;
            }
            if (k == K::Closure) {
                if (!sig_matches(self)) return false;
                // The family the closure's body admits: Fn ⊂ FnMut ⊂ FnOnce.
                using F = TypeRef::FnFamily;
                if (env.closure_level) return env.closure_level(self) <= need;
                const F fam = self.closure_fn_family();
                return fam == F::Unstated || static_cast<int>(fam) - 1 <= need;
            }
            // `&F: Fn*` when `F: Fn`; `&mut F: FnMut / FnOnce` when `F: FnMut`.
            if (k == K::Ref && self.pointee()) return select(l.fn, self.pointee(), args).holds();
            if (k == K::MutRef && self.pointee() && !fn)
                return select(l.fn_mut, self.pointee(), args).holds();
            // `Box<F>: Fn*` when `F: Fn*` (Rust's `impl<F: Fn + ?Sized> Fn for Box<F>`).
            if (is_box(self) && !self.type_args().empty() && self.type_args()[0])
                return select(trait, self.type_args()[0], args).holds();
            return std::nullopt;
        }
        if (env.auto_trait)
            if (auto a = env.auto_trait(self, trait)) return *a;
        return std::nullopt;
    }

    // Self against an impl's pattern; a `&[E]` against `&T` (`&mut [E]` against
    // `&mut T`) binds T = `[E]`.
    bool unify_self(TypeRef self, const ImplFact& f, Subst& s) const {
        if (unify(self, f.self, f.generics, s, f.pack)) return true;
        if (self.kind() == K::Slice && f.self.kind() == (self.mut_ptr() ? K::MutRef : K::Ref) && env.unsized_of) {
            s.clear();
            if (TypeRef us = env.unsized_of(self)) return unify(us, f.self.pointee(), f.generics, s, f.pack);
        }
        return false;
    }

    // `c` (open: it holds inference variables) could become an instance of
    // `p`: an open leaf takes anything, a generic of `p` anything; otherwise the
    // constructors agree all the way down.
    bool could_match_(TypeRef c, TypeRef p, const std::vector<std::string>& g) const {
        if (!c || !p) return true;
        if ((p.kind() == K::TypeVar || p.kind() == K::ConstVar) && is_generic(g, p.type_var_name())) return true;
        // A literal's variable becomes a number of its own family only.
        if (c.kind() == K::FloatLit) return p.kind() == K::F32 || p.kind() == K::F64 || p.kind() == K::FloatLit;
        if (c.kind() == K::IntLit && env.is_open(c))
            return p.kind() == K::IntLit || (is_primitive_scalar_kind(p.kind()) && p.kind() != K::F32 &&
                                             p.kind() != K::F64 && p.kind() != K::Bool && p.kind() != K::Char);
        if (env.is_open(c) && c.type_args().empty() && c.tuple_elems().empty() && !c.pointee() && !c.elem())
            return true;
        if (p.kind() != c.kind()) return false;
        switch (p.kind()) {
        case K::Ptr: case K::Ref: case K::MutRef:
            return could_match_(c.pointee(), p.pointee(), g);
        case K::Slice: case K::UnsizedSlice: case K::Array:
            return could_match_(c.elem(), p.elem(), g);
        case K::Struct: case K::ZonedStruct: case K::Enum: {
            const bool st = p.kind() != K::Enum;
            if (!same_nominal(p.pkg_name(), c.pkg_name(), st ? p.struct_name() : p.enum_name(),
                              st ? c.struct_name() : c.enum_name()))
                return false;
            auto pa = p.type_args(), ca = c.type_args();
            if (pa.size() != ca.size()) return false;
            for (size_t i = 0; i < pa.size(); ++i)
                if (!could_match_(ca[i], pa[i], g)) return false;
            return true;
        }
        case K::Tuple: {
            auto pe = p.tuple_elems(), ce = c.tuple_elems();
            if (pe.size() != ce.size()) return false;
            for (size_t i = 0; i < pe.size(); ++i)
                if (!could_match_(ce[i], pe[i], g)) return false;
            return true;
        }
        default:
            return true;   // a kind this walk does not take apart: no verdict, so no rejection
        }
    }
    bool any_impl_could_take_(std::string_view trait, TypeRef self) const {
        for (uint32_t i : table.of(trait)) {
            const ImplFact& f = table.at(i);
            if (!f.negative && could_match_(self, f.self, f.generics)) return true;
        }
        return false;
    }

    Selection by_impls(std::string_view trait, TypeRef self, const std::vector<TypeRef>& args,
                       std::vector<Selection>* all = nullptr) {
        Selection out;
        const ImplFact* neg = nullptr;
        std::vector<uint32_t> facts;
        table.of_head(trait, self, facts);
        for (uint32_t i : facts) {
            const ImplFact& f = table.at(i);
            Subst s;
            if (!unify_self(self, f, s)) continue;
            // An impl that writes no trait arguments takes the trait's defaults
            // (`impl AddAssign for u8` is `AddAssign<u8>`): any asked ones answer.
            bool ok = f.trait_args.size() == args.size() || args.empty() || f.trait_args.empty();
            // An argument that still mentions a type variable (a generic body's
            // `Item: IntoPair<A, B>` with the method's own A, B) is not decided
            // here: the instantiation fixes it.
            for (size_t a = 0; ok && a < args.size() && a < f.trait_args.size(); ++a)
                ok = !args[a] || (env.mentions_tv && env.mentions_tv(args[a])) ||
                     unify(args[a], f.trait_args[a], f.generics, s, f.pack);
            if (!ok) continue;
            // A generic carries an implicit `Sized` bound (Rust): `impl<T> Tr
            // for T` does not hold at `[u8]` or `dyn Tr` unless T is `?Sized`.
            bool sized_ok = true;
            if (f.sized_known)
            for (auto& [g, t] : s)
                if (t && (t.kind() == K::UnsizedSlice || t.kind() == K::UnsizedDyn) &&
                    std::find(f.unsized_ok.begin(), f.unsized_ok.end(), g) == f.unsized_ok.end())
                    sized_ok = false;
            if (!sized_ok) continue;
            if (f.negative) { neg = &f; continue; }
            bool nested = true;
            for (auto& b : f.bounds) {
                auto it = s.find(b.param);
                if (it == s.end()) continue;   // a generic Self does not fix: the call site does
                std::vector<TypeRef> bargs;
                for (auto a : b.args) bargs.push_back(env.subst ? env.subst(a, s) : a);
                if (b.param == f.pack && it->second.kind() == K::Tuple) {
                    for (auto e : it->second.tuple_elems())
                        if (!select(b.trait, e, bargs).holds()) { nested = false; break; }
                    if (!nested) break;
                    continue;
                }
                if (!select(b.trait, it->second, bargs).holds()) { nested = false; break; }
                // `T: Iterator<Item = u32>`: the projection of the selected impl.
                // A type variable's own projection is the call site's to decide.
                for (auto& [n, want] : b.assoc_eqs) {
                    if (!want || it->second.kind() == K::TypeVar) continue;
                    auto got = project(b.trait, it->second, bargs, n);
                    if (!got || !same_type(*got, env.subst ? env.subst(want, s) : want)) { nested = false; break; }
                }
                if (!nested) break;
            }
            if (!nested) continue;
            if (all) all->push_back({Kind::Impl, &f, s});
            if (out.kind == Kind::Impl) { out.kind = Kind::Ambiguous; continue; }
            if (out.kind == Kind::Ambiguous) continue;
            out.kind = Kind::Impl;
            out.impl = &f;
            out.subst = std::move(s);
        }
        if (neg) { if (all) all->clear(); return {}; }
        return out;
    }

    std::vector<Selection> candidates(std::string_view trait, TypeRef self, const std::vector<TypeRef>& args) {
        std::vector<Selection> all;
        if (!self) return all;
        (void)by_impls(trait, self, args, &all);
        bool primary = false;
        for (auto& c : all) primary = primary || !c.impl->fallback;
        if (primary)
            all.erase(std::remove_if(all.begin(), all.end(), [](const Selection& c) { return c.impl->fallback; }),
                      all.end());
        return all;
    }

    std::optional<TypeRef> project(std::string_view trait, TypeRef self, const std::vector<TypeRef>& args,
                                   std::string_view name, const std::vector<TypeRef>& item_args = {},
                                   const std::vector<std::string>& item_lts = {}) {
        // `<dyn Tr<Out = X> as Tr>::Out` is X: the object candidate, its own binding.
        if (self.kind() == K::UnsizedDyn && env.object_implements && env.object_implements(self, trait))
            if (TypeRef v = object_binding(self, name)) return v;
        // `<F as FnOnce<A>>::Output` of a closure, fn item or fn pointer: its result.
        const LangIds& l = env.lang;
        if (name == "Output" && (self.kind() == K::Closure || self.kind() == K::FnPtr || self.kind() == K::FnItem) &&
            ((!l.fn.empty() && trait == l.fn) || (!l.fn_mut.empty() && trait == l.fn_mut) ||
             (!l.fn_once.empty() && trait == l.fn_once)))
            return self.closure_ret();
        TypeRef best{};
        bool ambiguous = false;
        for (auto& c : candidates(trait, self, args))
            for (auto& item : c.impl->assoc_types) {
                if (item.name != name || !item.type || item.params.size() != item_args.size()) continue;
                Subst s = c.subst;
                for (size_t i = 0; i < item_args.size(); ++i) s[item.params[i]] = item_args[i];
                TypeRef r = env.subst ? env.subst(item.type, s) : item.type;
                if (!item.lt_params.empty() && item.lt_params.size() == item_lts.size() && env.rename_lts) {
                    std::vector<std::pair<std::string, std::string>> lts;
                    for (size_t i = 0; i < item_lts.size(); ++i) lts.emplace_back(item.lt_params[i], item_lts[i]);
                    r = env.rename_lts(r, lts);
                }
                if (!best) best = r;
                else if (!same_type(best, r)) ambiguous = true;
            }
        if (!best && !ambiguous && env.supertraits && depth < 48) {
            struct Depth { int& d; Depth(int& x) : d(x) { ++d; } ~Depth() { --d; } } guard{depth};
            for (auto& sup : env.supertraits(trait))
                if (auto r = project(sup, self, {}, name, item_args, item_lts)) {
                    if (!best) best = *r;
                    else if (!same_type(best, *r)) ambiguous = true;
                }
        }
        if (ambiguous || !best) return std::nullopt;
        return best;
    }

    Selection select(std::string_view trait, TypeRef self, const std::vector<TypeRef>& args) {
        if (!self) return {};
        if (depth > 48) return {};   // an obligation that does not terminate does not hold
        struct Depth { int& d; Depth(int& x) : d(x) { ++d; } ~Depth() { --d; } } guard{depth};
        if (env.is_open && env.is_open(self)) {
            // An open type whose HEAD no impl can take (`Option<{integer}>:
            // Iterator`) does not hold whatever the variable becomes — rustc
            // rejects it as no candidate. A builtin or auto trait still defers.
            // A projection has no head yet: it waits whatever its impl names.
            if (self.kind() != K::AssocType && !builtin(trait, self, args) && !any_impl_could_take_(trait, self))
                return {};
            return {Kind::Deferred, nullptr, {}};
        }
        if (self.kind() == K::TypeVar) {
            if (env.param_holds && env.param_holds(self, trait, args)) return {Kind::Param, nullptr, {}};
            if (auto b = builtin(trait, self, args); b && *b) return {Kind::Builtin, nullptr, {}};
            return by_impls(trait, self, args);   // a blanket impl over a bare parameter
        }
        if (self.kind() == K::AssocType && env.param_holds && env.param_holds(self, trait, args))
            return {Kind::Param, nullptr, {}};
        if (auto b = builtin(trait, self, args)) {
            if (*b) return {Kind::Builtin, nullptr, {}};
            // A builtin "no" still lets an explicit impl answer (`impl Copy for MyStruct`).
        }
        // `dyn Tr: Tr` is the pointee's fact; `&dyn Tr` meets Tr only through an impl for `&T`.
        if (self.kind() == K::UnsizedDyn && env.object_implements && env.object_implements(self, trait))
            return {Kind::Builtin, nullptr, {}};
        Selection s = by_impls(trait, self, args);
        if (s.holds()) return s;
        return s;
    }
};

}  // namespace

bool bounds_imply(const Env& env, const std::vector<std::string>& bounds, std::string_view trait) {
    std::vector<std::string> work(bounds.begin(), bounds.end());
    std::unordered_set<std::string> seen;
    while (!work.empty()) {
        std::string id = std::move(work.back());
        work.pop_back();
        if (!seen.insert(id).second) continue;
        if (id == trait || (id == env.lang.copy && trait == env.lang.clone)) return true;
        if (env.supertraits) for (auto& s : env.supertraits(id)) work.push_back(s);
    }
    return false;
}

Selection select(const ImplTable& table, const Env& env, std::string_view trait, TypeRef self,
                 const std::vector<TypeRef>& args, const FnSig* sig) {
    EnvScope env_scope{env};
    Solver s{table, env, sig};
    return s.select(trait, self, args);
}

std::vector<Selection> candidates(const ImplTable& table, const Env& env, std::string_view trait,
                                  TypeRef self, const std::vector<TypeRef>& args) {
    EnvScope env_scope{env};
    Solver s{table, env, nullptr};
    return s.candidates(trait, self, args);
}

std::optional<TypeRef> project(const ImplTable& table, const Env& env, std::string_view trait, TypeRef self,
                               const std::vector<TypeRef>& args, std::string_view name,
                               const std::vector<TypeRef>& item_args, const std::vector<std::string>& item_lts) {
    EnvScope env_scope{env};
    Solver s{table, env, nullptr};
    return s.project(trait, self, args, name, item_args, item_lts);
}

int pattern_specificity(TypeRef t) {
    if (!t || t.kind() == K::TypeVar) return 0;
    if (t.kind() == K::Ptr) return 1 + pattern_specificity(t.pointee());
    if (t.kind() == K::Array || t.kind() == K::Slice || t.kind() == K::UnsizedSlice)
        return 1 + pattern_specificity(t.elem());
    return 100;
}

// A specialization pattern against its argument: every type variable of the
// pattern binds (a spec's own parameters and the base's it keeps), the two slice
// spellings are one type, a datatype is its struct.
static bool spec_match(TypeRef c, TypeRef p, Subst& s) {
    if (!c || !p) return false;
    if (p.kind() == K::TypeVar || p.kind() == K::ConstVar) {
        if (c.kind() == K::Str) return false;   // `str` is not `[T]`
        std::string n(p.type_var_name());
        if (auto it = s.find(n); it != s.end()) return same_type(c, it->second);
        s.emplace(std::move(n), c);
        return true;
    }
    auto slice = [](TypeRef t) { return t.kind() == K::Slice || t.kind() == K::UnsizedSlice; };
    auto nominal = [](TypeRef t) { return t.kind() == K::Struct || t.kind() == K::ZonedStruct; };
    if (slice(p) && slice(c)) return spec_match(c.elem(), p.elem(), s);
    if (nominal(p) && nominal(c)) {
        if (!same_nominal(p.pkg_name(), c.pkg_name(), p.struct_name(), c.struct_name())) return false;
        auto pa = p.type_args(), ca = c.type_args();
        if (pa.size() != ca.size()) return pa.empty();   // a bare nominal pattern names the type
        for (size_t i = 0; i < pa.size(); ++i)
            if (!spec_match(ca[i], pa[i], s)) return false;
        return true;
    }
    if (p.kind() != c.kind()) return false;
    switch (p.kind()) {
    case K::Ptr:
        return p.mut_ptr() == c.mut_ptr() && spec_match(c.pointee(), p.pointee(), s);
    case K::Ref:
    case K::MutRef:
        return spec_match(c.pointee(), p.pointee(), s);
    case K::Array:
        if (!p.arr_size_var().empty()) return spec_match(c.elem(), p.elem(), s);
        return p.arr_size() == c.arr_size() && spec_match(c.elem(), p.elem(), s);
    case K::Enum: {
        if (!same_nominal(p.pkg_name(), c.pkg_name(), p.enum_name(), c.enum_name())) return false;
        auto pa = p.type_args(), ca = c.type_args();
        if (pa.size() != ca.size()) return pa.empty();
        for (size_t i = 0; i < pa.size(); ++i)
            if (!spec_match(ca[i], pa[i], s)) return false;
        return true;
    }
    case K::Tuple: {
        auto pe = p.tuple_elems(), ce = c.tuple_elems();
        if (pe.size() != ce.size()) return false;
        for (size_t i = 0; i < pe.size(); ++i)
            if (!spec_match(ce[i], pe[i], s)) return false;
        return true;
    }
    default:
        return same_type(c, p);
    }
}

SpecPick pick_specialization(const ImplTable& table, const Env& env, const std::vector<SpecCand>& cands,
                             const std::vector<TypeRef>& args, bool open_args_hold) {
    EnvScope env_scope{env};
    SpecPick out;
    std::vector<int> best;
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        const SpecCand& c = cands[ci];
        if (c.patterns.size() != args.size()) continue;
        Subst s;
        bool ok = true;
        for (size_t i = 0; ok && i < args.size(); ++i) ok = spec_match(args[i], c.patterns[i], s);
        if (!ok) continue;
        bool by_bounds = true;
        for (auto p : c.patterns) by_bounds = by_bounds && p && p.kind() == K::TypeVar;
        std::vector<int> score(args.size());
        for (size_t i = 0; i < args.size(); ++i) score[i] = pattern_specificity(c.patterns[i]);
        if (by_bounds)
            for (auto& b : c.bounds) {
                auto it = s.find(b.param);
                if (it == s.end() || !it->second) continue;
                TypeRef a = it->second;
                const bool open = env.mentions_tv && env.mentions_tv(a);
                if (open && a.kind() == K::TypeVar && !open_args_hold &&
                    !select(table, env, b.trait, a, b.args).holds()) { ok = false; break; }
                if (!open && !select(table, env, b.trait, a, b.args).holds()) { ok = false; break; }
                for (size_t i = 0; i < args.size(); ++i)
                    if (c.patterns[i].type_var_name() == b.param) ++score[i];
            }
        if (!ok) continue;
        if (out.index < 0 || score > best) { out.index = int(ci); best = std::move(score); out.ambiguous = false; }
        else if (score == best) out.ambiguous = true;
    }
    return out;
}

}  // namespace logos::compiler::obl
