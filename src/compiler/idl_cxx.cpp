// ADR 0064 I4: the C++ backend of `logos-idl` (D6.2). Its only input is the
// description document (D6.1, idl_describe.cpp), read through its image as any
// backend reads it; it writes one header over include/logos/idl/runtime.hpp:
//
//   - a type a name only stands for (`UsersCfg`, an interface's argument) is a
//     tag struct; a generic one a variadic template;
//   - every schema (each command, every schema a field, result or channel names)
//     is a view class over a tiny map of its code: `make(doc)`, `view(object)`
//     (its code and required fields, ADR 0065 W2), a getter and a setter per
//     field (a retired one has neither);
//   - every interface is a client class: a method per command, which builds the
//     command document from its arguments and invokes it over a Channel; its
//     result is a Reply<R>, owning the reply document R reads.
//
// Template mapping (D6.2): a generic Logos type maps to a C++ template, an
// instance to the template at its mapped arguments: a generic schema or
// interface to a variadic primary and an explicit specialization per instance,
// the stdlib's wire generics by the table in `wire_type` (Option ->
// std::optional, Result -> std::expected, ...). A type the backend has no
// mapping for is an error naming it, never a guess.
#include "idl_cxx.hpp"

#include <logos/writ/document.hpp>
#include <logos/writ/view.hpp>

#include <cmath>
#include <cstdio>
#include <format>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace logos::compiler {

namespace {

using logos::writ::AnyVal;
using logos::writ::Object;
using logos::writ::TinyMapView;

// A type's display form (ADR 0060 key 2), parsed.
struct Ty {
    enum K { Prim, Path, Ref, Slice, Dyn, Unit, Other } k = Other;
    std::string name;          // Prim / Path / Dyn: the name; Other: the text
    std::vector<Ty> args;      // Path / Dyn: type arguments; Ref / Slice: the one pointee
};

const std::set<std::string>& prims() {
    static const std::set<std::string> s{"bool", "i8", "i16", "i24", "i32", "i56", "i64", "isize", "u8", "u16", "u24",
                                         "u32", "u56", "u64", "usize", "f32", "f64", "char"};
    return s;
}

struct Parser {
    std::string_view s;
    size_t i = 0;
    void ws() { while (i < s.size() && s[i] == ' ') ++i; }
    bool eat(std::string_view t) {
        ws();
        if (s.substr(i, t.size()) != t) return false;
        i += t.size();
        return true;
    }
    std::string ident() {
        ws();
        size_t b = i;
        while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_' || s[i] == '.')) ++i;
        return std::string(s.substr(b, i - b));
    }
    Ty type() {
        ws();
        const size_t start = i;
        Ty t;
        if (eat("()")) { t.k = Ty::Unit; return t; }
        if (eat("&")) {
            if (eat("'")) ident();                 // a lifetime: erased on the wire
            eat("mut ");
            ws();
            if (eat("[")) {
                Ty e = type();
                if (!eat("]")) return other(start);
                Ty sl; sl.k = Ty::Slice; sl.args.push_back(std::move(e));
                t.k = Ty::Ref; t.args.push_back(std::move(sl));
                return t;
            }
            t.k = Ty::Ref; t.args.push_back(type());
            return t;
        }
        if (eat("dyn ")) { t = path(); t.k = Ty::Dyn; return t; }
        if (i < s.size() && (std::isalpha(static_cast<unsigned char>(s[i])) || s[i] == '_')) {
            t = path();
            if (t.args.empty() && prims().count(t.name)) t.k = Ty::Prim;
            return t;
        }
        return other(start);
    }
    Ty path() {
        Ty t; t.k = Ty::Path; t.name = ident();
        if (eat("<")) {
            do {
                ws();
                if (i < s.size() && s[i] == '\'') { ++i; ident(); continue; }   // a lifetime argument
                t.args.push_back(type());
            } while (eat(","));
            if (!eat(">")) t.k = Ty::Other;
        }
        return t;
    }
    Ty other(size_t start) {
        // Skip to the end of this argument, keeping its text for the diagnostic.
        int depth = 0;
        while (i < s.size()) {
            const char c = s[i];
            if ((c == ',' || c == '>') && depth == 0) break;
            if (c == '<' || c == '(' || c == '[' || c == '{') ++depth;
            if (c == '>' || c == ')' || c == ']' || c == '}') --depth;
            ++i;
        }
        Ty t; t.k = Ty::Other; t.name = std::string(s.substr(start, i - start));
        return t;
    }
};

Ty parse_type(std::string_view s) {
    Parser p{s};
    Ty t = p.type();
    p.ws();
    if (p.i != s.size()) { Ty o; o.k = Ty::Other; o.name = std::string(s); return o; }
    return t;
}

const std::set<std::string>& cxx_keywords() {
    static const std::set<std::string> k{
        "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch",
        "char", "class", "compl", "concept", "const", "consteval", "constexpr", "constinit", "const_cast",
        "continue", "co_await", "co_return", "co_yield", "decltype", "default", "delete", "do", "double",
        "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto",
        "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr",
        "operator", "or", "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires",
        "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch",
        "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union",
        "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
        // the generated classes' own members
        "make", "view", "id", "idl_code", "idl_required", "idl_map_", "idl_ch_", "idl_id_"};
    return k;
}

// A Logos identifier as a C++ one: a keyword or a generated member's name gets `_`.
std::string cxx_ident(std::string_view n) {
    std::string s(n);
    return cxx_keywords().count(s) ? s + "_" : s;
}

std::string ns_of(std::string_view path) {     // `a.b.Name` -> `a::b`
    const size_t dot = path.rfind('.');
    if (dot == std::string_view::npos) return {};
    std::string out;
    for (char c : path.substr(0, dot)) { if (c == '.') out += "::"; else out += c; }
    return out;
}
std::string base_of(std::string_view path) {   // `a.b.Name` -> `Name`
    const size_t dot = path.rfind('.');
    return std::string(dot == std::string_view::npos ? path : path.substr(dot + 1));
}

struct Gen {
    // Every nominal the description defines (schemas, interfaces), by path:
    // whether some instance of it is generic.
    std::map<std::string, bool> schema_paths, iface_paths;
    std::map<std::string, bool> tag_paths;        // a nominal named only as an argument
    std::set<std::string> schema_names;           // display names of the schemas the header defines
    std::string error;

    void fail(std::string m) { if (error.empty()) error = std::move(m); }

    std::string qualified(const Ty& t, bool tag) {   // a nominal as C++: `::a::b::Name<args>`
        std::string ns = ns_of(t.name);
        if (ns.empty()) fail(std::format("`{}` names no package", t.name));
        std::string s = "::" + (ns.empty() ? "" : ns + "::") + cxx_ident(base_of(t.name));
        if (!t.args.empty()) {
            s += "<";
            for (size_t k = 0; k < t.args.size(); ++k) s += (k ? ", " : "") + arg_type(t.args[k]);
            s += ">";
        }
        (void)tag;
        return s;
    }

    std::string prim(const std::string& n) {
        static const std::map<std::string, std::string> m{
            {"bool", "bool"}, {"i8", "int8_t"}, {"i16", "int16_t"}, {"i32", "int32_t"}, {"i64", "int64_t"},
            {"isize", "int64_t"}, {"u8", "uint8_t"}, {"u16", "uint16_t"}, {"u32", "uint32_t"}, {"u64", "uint64_t"},
            {"usize", "uint64_t"}, {"f32", "float"}, {"f64", "double"}};
        auto it = m.find(n);
        if (it == m.end()) { fail(std::format("`{}` has no C++ mapping (D6.2)", n)); return "void"; }
        return it->second;
    }

    // A type argument of a name (`Container<UsersCfg>`): a nominal the
    // description does not define is a tag.
    std::string arg_type(const Ty& t) {
        if (t.k == Ty::Prim) return prim(t.name);
        if (t.k == Ty::Path) {
            if (!schema_paths.count(t.name) && !iface_paths.count(t.name)) {
                auto [it, fresh] = tag_paths.emplace(t.name, !t.args.empty());
                if (!fresh && it->second != !t.args.empty())
                    fail(std::format("`{}` is named both with and without arguments", t.name));
            }
            return qualified(t, true);
        }
        if (t.k == Ty::Dyn) return qualified(t, true);
        if (t.k == Ty::Ref || t.k == Ty::Unit) return wire_type(t);
        fail(std::format("`{}` as a type argument has no C++ mapping (D6.2)", t.name));
        return "void";
    }

    // A value's type (a field, a result, a channel element).
    std::string wire_type(const Ty& t) {
        switch (t.k) {
            case Ty::Prim: return prim(t.name);
            case Ty::Unit: return "void";
            case Ty::Ref: {
                const Ty& p = t.args[0];
                if (p.k == Ty::Path && p.name == "str") return "std::string_view";
                if (p.k == Ty::Slice && p.args[0].k == Ty::Prim && p.args[0].name == "u8") return "std::span<const uint8_t>";
                fail("a reference other than `&str` or `&[u8]` has no wire form");
                return "void";
            }
            case Ty::Path: {
                auto one = [&](std::string_view tmpl) {
                    if (t.args.size() != 1) { fail(std::format("`{}` takes one argument", t.name)); return std::string("void"); }
                    return std::format("{}<{}>", tmpl, wire_type(t.args[0]));
                };
                if (t.name == "logos.lang.option.Option") return one("std::optional");
                if (t.name == "logos.lang.writ.wmap.WSeq") return one("::logos::idl::Seq");
                if (t.name == "logos.lang.writ.wmap.WDict") return one("::logos::idl::Dict");
                if (t.name == "logos.lang.result.Result") {
                    if (t.args.size() != 2) { fail("`Result` takes two arguments"); return "void"; }
                    return std::format("std::expected<{}, {}>", wire_type(t.args[0]), wire_type(t.args[1]));
                }
                if (t.name == "logos.lang.idl.Ref") {
                    if (t.args.size() != 1 || t.args[0].k != Ty::Dyn) { fail("`Ref` takes `dyn I`"); return "void"; }
                    return std::format("::logos::idl::Ref<{}>", qualified(t.args[0], false));
                }
                if (t.name == "logos.lang.writ.anyval.WAny" && t.args.empty()) return "::logos::writ::Object";
                // The owned string (I5b) is a string on the wire, as `&str`.
                if (t.name == "logos.mem.string.String" && t.args.empty()) return "std::string_view";
                if (schema_paths.count(t.name)) return qualified(t, false);
                fail(std::format("`{}` has no C++ mapping: not a schema of this description nor a wire type "
                                 "the backend knows (D6.2)", t.name));
                return "void";
            }
            default:
                fail(std::format("`{}` has no C++ mapping (D6.2)", t.name));
                return "void";
        }
    }
};

std::string str_at(TinyMapView m, uint8_t k) { return std::string(logos::writ::as_string(m.get(k), m.holder()).view()); }
uint64_t u64_at(TinyMapView m, uint8_t k) { return Object(m.get(k), m.holder()).as_u64().value_or(0); }
logos::writ::ArrayView arr_at(TinyMapView m, uint8_t k) { return logos::writ::as_array(m.get(k), m.holder()); }
TinyMapView map_in(const logos::writ::ArrayView& a, uint64_t i) { return logos::writ::as_tinymap(a.get(i), a.holder()); }

// `doc`: the field's document in the description (key 6 holds a `#[default]`'s value).
struct Field { std::string name; uint64_t key = 0, presence = 0; std::string type; TinyMapView doc; };
struct Schema { std::string display; Ty ty; uint64_t code = 0; std::vector<Field> fields; };
struct Method { std::string name; Schema* cmd = nullptr; std::string ret; size_t n_in = 0, n_out = 0; };
struct Iface { std::string display; Ty ty; std::vector<Method> methods; };

// A field's `#[default]` value (its document's key 6: i64, f64, bool or a
// string) as a C++ expression of `ct`; empty when the field has none.
std::string default_expr(TinyMapView f, const std::string& ct) {
    if (!f.has_key(6)) return {};
    const Object v(f.get(6), f.holder());
    if (auto b = v.as_bool()) return *b ? "true" : "false";
    if (auto i = v.as_i64()) return std::format("{}(INT64_C({}))", ct, *i);
    if (auto d = v.as_f64()) {   // a hexadecimal literal: the exact bits
        if (std::isnan(*d)) return std::format("{}(std::numeric_limits<double>::quiet_NaN())", ct);
        if (std::isinf(*d)) return std::format("{}({}std::numeric_limits<double>::infinity())", ct, *d < 0 ? "-" : "");
        return std::format("{}({}0x{:a})", ct, std::signbit(*d) ? "-" : "", std::fabs(*d));
    }
    const auto s = logos::writ::as_string(f.get(6), f.holder()).view();
    std::string lit = "std::string_view(\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') lit += std::format("\\{}", char(c));
        else if (c >= 0x20 && c < 0x7f) lit += char(c);
        else lit += std::format("\\{:03o}", c);
    }
    return lit + std::format("\", {})", s.size());
}

Schema read_schema(std::string display, TinyMapView doc) {
    Schema s;
    s.display = std::move(display);
    s.ty = parse_type(s.display);
    s.code = u64_at(doc, 0);
    auto fs = arr_at(doc, 1);
    for (uint64_t i = 0; i < fs.size(); ++i) {
        auto f = map_in(fs, i);
        s.fields.push_back({str_at(f, 0), u64_at(f, 1), u64_at(f, 2), str_at(f, 3), f});
    }
    return s;
}

}  // namespace

int emit_idl_cxx(const logos::writ::WritCtr& desc, const std::string& source, const std::string& out_path) {
    auto root = desc.root_object().as_tiny_map();
    if (root.is_null() || u64_at(root, 0) != 1) {
        std::fprintf(stderr, "logos-idl: --cxx: not a version-1 description document\n");
        return 1;
    }
    std::vector<Schema> schemas;   // commands first, in description order, then the named schemas
    std::vector<Iface> ifaces;
    {
        auto is = arr_at(root, 1);
        for (uint64_t i = 0; i < is.size(); ++i) {
            auto im = map_in(is, i);
            Iface f; f.display = str_at(im, 0); f.ty = parse_type(f.display);
            auto ms = arr_at(im, 1);
            for (uint64_t j = 0; j < ms.size(); ++j) {
                auto mm = map_in(ms, j);
                Method m; m.name = str_at(mm, 0); m.ret = str_at(mm, 5);
                m.n_in = arr_at(mm, 3).size(); m.n_out = arr_at(mm, 4).size();
                schemas.push_back(read_schema(str_at(mm, 1), logos::writ::as_tinymap(mm.get(2), mm.holder())));
                f.methods.push_back(std::move(m));
            }
            ifaces.push_back(std::move(f));
        }
        auto ss = arr_at(root, 2);
        for (uint64_t i = 0; i < ss.size(); ++i) {
            auto sm = map_in(ss, i);
            schemas.push_back(read_schema(str_at(sm, 0), logos::writ::as_tinymap(sm.get(1), sm.holder())));
        }
        size_t c = 0;   // the commands' schemas, now that the vector no longer moves
        for (auto& f : ifaces) for (auto& m : f.methods) m.cmd = &schemas[c++];
    }
    Gen g;
    for (auto& s : schemas) {
        if (s.ty.k != Ty::Path) { g.fail(std::format("schema `{}`: not a nominal", s.display)); continue; }
        g.schema_paths[s.ty.name] |= !s.ty.args.empty();
        g.schema_names.insert(s.display);
    }
    for (auto& f : ifaces) {
        if (f.ty.k != Ty::Path) { g.fail(std::format("interface `{}`: not a nominal", f.display)); continue; }
        g.iface_paths[f.ty.name] |= !f.ty.args.empty();
    }
    for (auto& [p, gen] : g.schema_paths)
        if (g.iface_paths.count(p)) g.fail(std::format("`{}` is both a schema and an interface", p));

    // Each section's text, then the header in dependency order.
    std::string views, clients, defs;
    std::map<std::string, std::string> decls;   // namespace -> forward declarations
    auto declare = [&](const std::string& path, bool generic, const char* kw, const std::string& spec) {
        std::string& d = decls[ns_of(path)];
        const std::string primary = generic ? std::format("    template <typename...> {} {};\n", kw, cxx_ident(base_of(path)))
                                            : std::format("    {} {};\n", kw, cxx_ident(base_of(path)));
        if (d.find(primary) == std::string::npos) d += primary;
        if (!spec.empty() && d.find(spec) == std::string::npos) d += spec;
    };
    // A class head: the plain name, or the explicit specialization of the primary.
    auto head = [&](const Ty& t, const char* kw) {
        const std::string name = cxx_ident(base_of(t.name));
        if (t.args.empty()) return std::format("{} {}", kw, name);
        std::string a;
        for (size_t k = 0; k < t.args.size(); ++k) a += (k ? ", " : "") + g.arg_type(t.args[k]);
        return std::format("template <> {} {}<{}>", kw, name, a);
    };

    for (auto& s : schemas) {
        if (s.ty.k != Ty::Path) continue;
        const std::string q = g.qualified(s.ty, false);
        const bool generic = !s.ty.args.empty();
        declare(s.ty.name, g.schema_paths[s.ty.name], "struct", generic ? "    " + head(s.ty, "struct") + ";\n" : "");
        uint64_t required = 0, live = 0;
        std::string members, bodies;
        for (auto& f : s.fields) {
            if (f.presence == 4) continue;   // retired: its key stays taken, nothing reads or writes it
            ++live;
            if (f.presence == 0) required |= 1ull << f.key;
            const std::string ct = g.wire_type(parse_type(f.type));
            const std::string fn = cxx_ident(f.name);
            members += std::format("    /// `{}: {}` (key {}{}).\n    {} {}() const noexcept;\n"
                                   "    ::logos::expected<void> set_{}(const {}& v) noexcept;\n",
                                   f.name, f.type, f.key, f.presence == 0 ? ", required" : f.presence == 2 ? ", absent: its default" : "", ct, fn, f.name, ct);
            // ADR 0065: an absent field with a `#[default]` reads as its default.
            const std::string dflt = default_expr(f.doc, ct);
            const std::string absent = dflt.empty() ? std::string()
                : std::format("    if (!idl_map_.has_key({})) return {};\n", f.key, dflt);
            bodies += std::format("inline auto {}::{}() const noexcept -> {} {{\n{}"
                                  "    return ::logos::idl::Wire<{}>::read(idl_map_.get({}), idl_map_.holder());\n}}\n",
                                  q, fn, ct, absent, ct, f.key);
            bodies += std::format("inline auto {}::set_{}(const {}& v) noexcept -> ::logos::expected<void> {{\n"
                                  "    LOGOS_TRY(auto a, ::logos::idl::Wire<{}>::make(idl_map_.holder(), v));\n"
                                  "    if (a.is_null()) {{ idl_map_.remove({}); return {{}}; }}\n"
                                  "    return idl_map_.put({}, a);\n}}\n",
                                  q, f.name, ct, ct, f.key, f.key);
        }
        const std::string ns = ns_of(s.ty.name);
        views += std::format("namespace {} {{\n/// The schema `{}`.\n{} {{\n"
                             "    static constexpr uint64_t idl_code = {:#x}ull;\n"
                             "    static constexpr uint64_t idl_required = {:#x}ull;\n"
                             "    ::logos::writ::TinyMapView idl_map_;\n"
                             "    /// A fresh document of this schema in `doc`, every field absent.\n"
                             "    static ::logos::expected<{}> make(::logos::writ::WritCtr& doc) noexcept;\n"
                             "    /// `o` read as this schema: none unless a tiny map of its code holding every required field.\n"
                             "    static std::optional<{}> view(const ::logos::writ::Object& o) noexcept;\n"
                             "{}}};\n}}  // namespace {}\n\n",
                             ns, s.display, head(s.ty, "struct"), s.code, required, q, q, members, ns);
        defs += std::format("inline auto {}::make(::logos::writ::WritCtr& doc) noexcept -> ::logos::expected<{}> {{\n"
                            "    LOGOS_TRY(auto m, doc.make_tiny_map_view({}));\n"
                            "    m.set_schema_type_code(idl_code);\n"
                            "    return {}{{std::move(m)}};\n}}\n"
                            "inline auto {}::view(const ::logos::writ::Object& o) noexcept -> std::optional<{}> {{\n"
                            "    auto m = o.try_tiny_map();\n"
                            "    if (!m || m->schema_type_code() != idl_code || (m->bitmap() & idl_required) != idl_required) return std::nullopt;\n"
                            "    return {}{{*m}};\n}}\n{}",
                            q, q, live == 0 ? 1 : live, q, q, q, q, bodies);
    }

    for (auto& f : ifaces) {
        if (f.ty.k != Ty::Path) continue;
        const std::string q = g.qualified(f.ty, false);
        const bool generic = !f.ty.args.empty();
        declare(f.ty.name, g.iface_paths[f.ty.name], "class", generic ? "    " + head(f.ty, "class") + ";\n" : "");
        std::string members, pmembers;
        for (auto& m : f.methods) {
            const Schema& c = *m.cmd;
            const Ty rt = parse_type(m.ret);
            const std::string r = g.wire_type(rt);
            std::string params, sets, pparams, psets;
            for (auto& fl : c.fields) {
                if (fl.presence == 4) continue;
                const std::string ct = g.wire_type(parse_type(fl.type));
                params += std::format("{}const {}& {}", params.empty() ? "" : ", ", ct, cxx_ident(fl.name));
                sets += std::format("    LOGOS_TRY_VOID(idl_c.set_{}({}));\n", fl.name, cxx_ident(fl.name));
                // ADR 0064 I7: a pipelined argument is its value, or an earlier step's result.
                pparams += std::format("{}const ::logos::idl::Arg<{}>& {}", pparams.empty() ? "" : ", ", ct, cxx_ident(fl.name));
                psets += std::format("    if ({0}.step()) {{ idl_pr.emplace_back(uint8_t({1}), *{0}.step()); }}\n"
                                     "    else {{ LOGOS_TRY_VOID(idl_c.set_{2}(*{0}.value())); }}\n",
                                     cxx_ident(fl.name), fl.key, fl.name);
            }
            const std::string pret = std::format("::logos::expected<::logos::idl::Promise<{}>>", r);
            pmembers += std::format("        /// `{}` as a step of the pipeline.\n        {} {}({}) noexcept;\n",
                                    m.name, pret, cxx_ident(m.name), pparams);
            defs += std::format("inline auto {}::Pipe::{}({}) noexcept -> {} {{\n"
                                "    LOGOS_TRY(auto idl_c, {}::make(idl_p_->doc()));\n"
                                "    std::vector<std::pair<uint8_t, uint64_t>> idl_pr;\n{}"
                                "    LOGOS_TRY(auto idl_s, idl_p_->add(idl_t_, idl_c.idl_map_, idl_pr));\n"
                                "    return ::logos::idl::Promise<{}>{{idl_s}};\n}}\n",
                                q, cxx_ident(m.name), pparams, pret, g.qualified(c.ty, false), psets, r);
            const std::string ret = std::format("::logos::expected<::logos::idl::Reply<{}>>", r);
            members += std::format("    /// `{}`: the command `{}`{}.\n    {} {}({}) noexcept;\n", m.name, c.display,
                                   m.n_in + m.n_out ? std::format(" ({} input, {} output channel(s), carried by the "
                                                                  "session, not here)", m.n_in, m.n_out) : "",
                                   ret, cxx_ident(m.name), params);
            defs += std::format("inline auto {}::{}({}) noexcept -> {} {{\n"
                                "    LOGOS_TRY(auto idl_doc, ::logos::writ::WritCtr::make(1024));\n"
                                "    LOGOS_TRY(auto idl_c, {}::make(idl_doc));\n{}"
                                "    idl_doc.set_root(idl_c.idl_map_.to_anyval());\n"
                                "    return ::logos::idl::invoke<{}>(*idl_ch_, idl_id_, idl_doc);\n}}\n",
                                q, cxx_ident(m.name), params, ret, g.qualified(c.ty, false), sets, r);
        }
        const std::string ns = ns_of(f.ty.name);
        const std::string name = cxx_ident(base_of(f.ty.name));
        clients += std::format("namespace {} {{\n/// A client of an object implementing `{}`.\n{} {{\npublic:\n"
                               "    {}(::logos::idl::Channel& ch, const ::logos::idl::ObjectId& id) noexcept : idl_ch_(&ch), idl_id_(id) {{}}\n"
                               "    {}(::logos::idl::Channel& ch, const ::logos::idl::Ref<{}>& r) noexcept : idl_ch_(&ch), idl_id_(r.id) {{}}\n"
                               "    const ::logos::idl::ObjectId& id() const noexcept {{ return idl_id_; }}\n"
                               "{}"
                               "    /// The same methods as steps of a pipeline (ADR 0064 I7): each appends its\n"
                               "    /// command and answers the step's Promise.\n"
                               "    class Pipe {{\n    public:\n"
                               "        Pipe(::logos::idl::Pipeline& p, const ::logos::idl::ObjectId& id) noexcept : idl_p_(&p), idl_t_(id) {{}}\n"
                               "        Pipe(::logos::idl::Pipeline& p, ::logos::idl::Promise<::logos::idl::Ref<{}>> r) noexcept : idl_p_(&p), idl_t_(r.step) {{}}\n"
                               "{}    private:\n        ::logos::idl::Pipeline* idl_p_;\n        ::logos::idl::Target idl_t_;\n    }};\n"
                               "private:\n    ::logos::idl::Channel* idl_ch_;\n    ::logos::idl::ObjectId idl_id_;\n}};\n"
                               "}}  // namespace {}\n\n",
                               ns, f.display, head(f.ty, "class"), name, name, q, members, q, pmembers, ns);
    }
    // Tags last: every argument has been mapped (arg_type records them).
    for (auto& [p, generic] : g.tag_paths) {
        std::string& d = decls[ns_of(p)];
        d = (generic ? std::format("    template <typename...> struct {} {{}};\n", cxx_ident(base_of(p)))
                     : std::format("    struct {} {{}};\n", cxx_ident(base_of(p)))) + d;
    }
    if (!g.error.empty()) {
        std::fprintf(stderr, "logos-idl: --cxx: %s\n", g.error.c_str());
        return 1;
    }
    std::string out = std::format(
        "// Generated by logos-idl --cxx from {} (ADR 0064 I4). Do not edit.\n"
        "#pragma once\n#include <logos/idl/runtime.hpp>\n\n", source);
    for (auto& [ns, d] : decls) out += std::format("namespace {} {{\n{}}}  // namespace {}\n\n", ns, d, ns);
    out += views + clients + defs;
    if (out_path.empty()) { std::fputs(out.c_str(), stdout); return 0; }
    std::FILE* fp = std::fopen(out_path.c_str(), "wb");
    if (!fp) { std::fprintf(stderr, "logos-idl: --cxx: cannot write %s\n", out_path.c_str()); return 1; }
    const bool ok = std::fwrite(out.data(), 1, out.size(), fp) == out.size();
    return std::fclose(fp) == 0 && ok ? 0 : 1;
}

}  // namespace logos::compiler
