// Logos project — https://github.com/victor-smirnov/logos

#include "logos/writ/schema_codes.hpp"
#include "logos/compiler/version.hpp"
#include "module_loader.hpp"
#include "sema_persist.hpp"
#include <logos/compiler/sha256.hpp>
#include <logos/compiler/source_map.hpp>
#include "logos_parser.hpp"
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <span>
#include <cstdlib>

#include <logos/compiler/ast.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <functional>
#include <queue>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <format>
#include <unordered_set>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>

namespace logos::compiler {

namespace la = logos::compiler::ast;
namespace fs = std::filesystem;

using writ::TinyMapView;
using writ::ArrayView;
using writ::StringView;
using writ::AnyVal;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Rust's source prelude: a leading UTF-8 BOM is dropped, and a first line that
// starts `#!` (but not `#![`, an inner attribute) is a shebang, ignored. The
// shebang line is blanked rather than removed so line numbers stay true.
static void strip_bom_and_shebang(std::string& src) {
    if (src.size() >= 3 && uint8_t(src[0]) == 0xEF && uint8_t(src[1]) == 0xBB && uint8_t(src[2]) == 0xBF)
        src.erase(0, 3);
    if (src.size() >= 2 && src[0] == '#' && src[1] == '!') {
        size_t k = 2;
        while (k < src.size() && (src[k] == ' ' || src[k] == '\t')) ++k;
        if (k < src.size() && src[k] == '[') return;
        size_t eol = src.find('\n');
        src.erase(0, eol == std::string::npos ? src.size() : eol);
    }
}

static std::optional<std::string> read_file(const std::string& path) {
    std::ifstream f(path);
    if (!f) return std::nullopt;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string src = ss.str();
    strip_bom_and_shebang(src);
    return src;
}

// Extract use declarations from a parsed module AST.
// Returns dotted package paths (e.g. "std.io").
// Three-layer split Phase 3.4: scan a parsed AST for the file-level inner
// attribute `#![no_implicit_prelude]`. Returns true if present. Walks
// root.ITEMS for any INNER_ANNOTATION node with NAME="no_implicit_prelude".
static bool file_has_inner_attr(const writ::WritView& ast, std::string_view want) {
    auto holder = ast.holder();
    auto root = ast.root_object().as_tiny_map();
    if (!root.has_key(la::ITEMS)) return false;
    AnyVal items_av = root.get(la::ITEMS);
    if (items_av.is_null() || !items_av.is_pointer()) return false;
    auto items = ArrayView(items_av, holder);
    for (uint64_t i = 0; i < items.size(); ++i) {
        AnyVal it = items.get(i);
        if (it.is_null() || !it.is_pointer()) continue;
        auto node = TinyMapView(it, holder);
        if (!node.has_key(la::CODE) || !node.has_key(la::NAME)) continue;
        AnyVal cav = node.get(la::CODE);
        if (cav.is_null() || cav.is_pointer() || cav.as_value<int32_t>() != la::INNER_ANNOTATION.code) continue;
        AnyVal nav = node.get(la::NAME);
        if (nav.is_null() || !nav.is_pointer()) continue;
        if (StringView(nav, holder).view() == want) return true;
    }
    return false;
}

static bool file_opts_out_of_implicit_prelude(const writ::WritView& ast) {
    auto holder = ast.holder();
    auto root = ast.root_object().as_tiny_map();
    if (!root.has_key(la::ITEMS)) return false;
    AnyVal items_av = root.get(la::ITEMS);
    if (items_av.is_null() || !items_av.is_pointer()) return false;
    auto items = ArrayView(items_av, holder);
    for (uint64_t i = 0; i < items.size(); ++i) {
        AnyVal it = items.get(i);
        if (it.is_null() || !it.is_pointer()) continue;
        auto node = TinyMapView(it, holder);
        if (!node.has_key(la::CODE)) continue;
        AnyVal cav = node.get(la::CODE);
        if (cav.is_null() || cav.is_pointer()) continue;
        if (cav.as_value<int32_t>() != la::INNER_ANNOTATION.code) continue;
        if (!node.has_key(la::NAME)) continue;
        AnyVal nav = node.get(la::NAME);
        if (nav.is_null() || !nav.is_pointer()) continue;
        auto name = StringView(nav, holder).view();
        if (name == "no_implicit_prelude") return true;
    }
    return false;
}

// The expanded texts outlive their parse (a parsed document may view its source).
static std::vector<std::string>& schema_expanded_texts() { static std::vector<std::string> v; return v; }

// ADR 0065 W3: every schema view is a `SchemaView<'w>` — the marker through which
// stdlib makes it a `WritField` (a nested schema field, a sequence element, a
// generic schema's argument). The impl is written as source right after the
// schema's own text, on its line, so it lives in the schema's scope and the
// file's line numbers are unchanged (as the `#[global_allocator]` shims are).
// The trait is named by its path (an impl header's qualified trait is the
// dotted `pkg.Trait`), so a schema file need not import its module.
// Returns the expanded text, or empty when the file declares no schema.
static std::string schema_view_impls(const writ::WritView& ast, const std::string& src) {
    auto holder = ast.holder();
    auto str = [&](TinyMapView n, auto key) {
        return n.has_key(key) && n.get(key).is_pointer() ? StringView(n.get(key), holder).view() : std::string_view();
    };
    struct Site { size_t at; std::string text; };
    std::vector<Site> sites;
    std::function<void(AnyVal, int)> walk = [&](AnyVal v, int depth) {
        if (depth > 256 || v.is_null() || !v.is_pointer()) return;
        const auto tc = writ::TypeTag::read_before(v.resolve()).type_code();
        if (tc == writ::type_hash::Array) {
            auto a = ArrayView(v, holder);
            for (uint64_t i = 0; i < a.size(); ++i) walk(a.get(i), depth + 1);
            return;
        }
        if (tc != writ::type_hash::TinyObjectMap) return;
        auto n = TinyMapView(v, holder);
        const int32_t c = n.has_key(la::CODE) ? n.get(la::CODE).as_value<int32_t>() : -1;
        if (c == la::QUOTE_ITEM.code || c == la::QUOTE_EXPR.code || c == la::QUOTE_TY.code || c == la::REPEAT_GROUP.code)
            return;
        if ((c == la::SCHEMA_DEF.code || c == la::SCHEMA_ENUM_DEF.code) && n.has_key(la::SRC_SPAN)) {
            const uint64_t sp = n.get(la::SRC_SPAN).as_i56();
            const size_t end = std::min<size_t>((sp >> 23) + (sp & ((1u << 23) - 1)), src.size());
            std::string name(str(n, la::NAME));
            std::string params, args;
            if (n.has_key(la::TYPE_PARAMS) && n.get(la::TYPE_PARAMS).is_pointer()) {
                AnyVal tpv = n.get(la::TYPE_PARAMS);
                if (writ::TypeTag::read_before(tpv.resolve()).type_code() == writ::type_hash::TinyObjectMap) {
                    auto tm = TinyMapView(tpv, holder);
                    tpv = tm.has_key(la::ITEMS) ? tm.get(la::ITEMS) : AnyVal{};
                }
                if (!tpv.is_null() && tpv.is_pointer()) {
                    auto tps = ArrayView(tpv, holder);
                    for (uint64_t i = 0; i < tps.size(); ++i) {
                        if (!tps.get(i).is_pointer()) continue;
                        auto tp = TinyMapView(tps.get(i), holder);
                        if (!tp.has_key(la::CODE) || tp.get(la::CODE).as_value<int32_t>() != la::TYPE_PARAM.code) continue;
                        std::string pn(str(tp, la::NAME));
                        if (pn.empty()) continue;
                        params += ", " + pn;
                        args += ", " + pn;
                    }
                }
            }
            if (!name.empty())
                sites.push_back({end, std::format(" impl<'w{}> logos.lang.writ.wmap.SchemaView<'w> for {}<'w{}> {{}}",
                                                  params, name, args)});
            return;
        }
        for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
            if ((n.bitmap() & (1ull << k)) && k != la::CODE.code) walk(n.get(k), depth + 1);
    };
    auto root = ast.root_object().as_tiny_map();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if ((root.bitmap() & (1ull << k)) && k != la::CODE.code) walk(root.get(k), 1);
    if (sites.empty()) return {};
    std::sort(sites.begin(), sites.end(), [](const Site& a, const Site& b) { return a.at > b.at; });
    std::string text = src;
    for (auto& st : sites) text.insert(st.at, st.text);
    return text;
}

// ADR 0064 I2: the command schema of each method of an `#[interface]` trait
// that names none. `fn find(&self, k: i64, name: &str) -> ..` in `trait Store`
// gets `schema Store__find : code(C) { k: i64 = 0, name: &str = 1 }` after the
// trait (on its closing line, so the file's lines are unchanged), and the method
// gets `#[command(Store__find)]`, so sema judges the derived schema as a written
// one: its fields are the parameters, the call's channels aside (a parameter
// whose type is spelled `In<..>` / `Out<..>` here; sema refuses the binding if
// the spelling named something else). The schema takes the trait's and the
// method's type parameters and the trait's `where`. C is the command category
// over the FNV-1a of `package::Trait::method`; a generic interface's instances
// get their own codes from their names, as every generic schema's do.
static std::string interface_command_schemas(const writ::WritView& ast, const std::string& src) {
    auto holder = ast.holder();
    auto str = [&](TinyMapView n, auto key) {
        return n.has_key(key) && n.get(key).is_pointer() ? StringView(n.get(key), holder).view() : std::string_view();
    };
    auto span_of = [&](AnyVal v) -> std::pair<size_t, size_t> {
        if (v.is_null() || !v.is_pointer() || !TinyMapView(v, holder).has_key(la::SRC_SPAN)) return {std::string::npos, 0};
        const uint64_t sp = TinyMapView(v, holder).get(la::SRC_SPAN).as_i56();
        return {std::min<size_t>(sp >> 23, src.size()), sp & ((1u << 23) - 1)};
    };
    auto text = [&](AnyVal v) {
        auto [at, n] = span_of(v);
        return at == std::string::npos ? std::string() : src.substr(at, n);
    };
    // The text of a type-parameter list's items (`C: CtrSpec`), comma-joined.
    auto params_of = [&](TinyMapView n) {
        std::vector<std::string> out;
        if (!n.has_key(la::TYPE_PARAMS) || !n.get(la::TYPE_PARAMS).is_pointer()) return out;
        AnyVal tpv = n.get(la::TYPE_PARAMS);
        if (writ::TypeTag::read_before(tpv.resolve()).type_code() == writ::type_hash::TinyObjectMap) {
            auto tm = TinyMapView(tpv, holder);
            tpv = tm.has_key(la::ITEMS) ? tm.get(la::ITEMS) : AnyVal{};
        }
        if (tpv.is_null() || !tpv.is_pointer()) return out;
        auto tps = ArrayView(tpv, holder);
        for (uint64_t i = 0; i < tps.size(); ++i)
            if (auto t = text(tps.get(i)); !t.empty()) out.push_back(t);
        return out;
    };
    std::string pkg;
    if (auto at = src.find("package "); at != std::string::npos) {
        auto end = src.find(';', at);
        if (end != std::string::npos) pkg = src.substr(at + 8, end - at - 8);
        while (!pkg.empty() && std::isspace(static_cast<unsigned char>(pkg.back()))) pkg.pop_back();
    }
    auto fnv = [](std::string_view s) {
        uint64_t h = 0xcbf29ce484222325ull;
        for (unsigned char c : s) { h ^= c; h *= 0x100000001b3ull; }
        return h;
    };
    struct Site { size_t at; std::string text; };
    std::vector<Site> sites;
    auto root = ast.root_object().as_tiny_map();
    if (!root.has_key(la::ITEMS)) return {};
    auto items = ArrayView(root.get(la::ITEMS), holder);
    // A parameter's name in its text (`C: CtrSpec` -> C, `const N: usize` -> N).
    auto param_name = [](std::string t) {
        if (t.starts_with("const ")) t = t.substr(6);
        size_t e = 0;
        while (e < t.size() && (std::isalnum(static_cast<unsigned char>(t[e])) || t[e] == '_' || t[e] == '\'')) ++e;
        return t.substr(0, e);
    };
    // The identifiers a type's text spells.
    auto idents = [](std::string_view t) {
        std::vector<std::string> out;
        for (size_t i = 0; i < t.size();) {
            if (std::isalpha(static_cast<unsigned char>(t[i])) || t[i] == '_') {
                size_t e = i;
                while (e < t.size() && (std::isalnum(static_cast<unsigned char>(t[e])) || t[e] == '_')) ++e;
                out.emplace_back(t.substr(i, e - i)); i = e;
            } else ++i;
        }
        return out;
    };
    // The file's schemas' type-parameter names: a written `#[command(S)]`
    // names its schema at the interface's arguments by name (as sema does, I3).
    std::unordered_map<std::string, std::vector<std::string>> schema_params;
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto it = TinyMapView(items.get(i), holder);
        if (!it.has_key(la::CODE) || it.get(la::CODE).as_value<int32_t>() != la::SCHEMA_DEF.code) continue;
        auto& v = schema_params[std::string(str(it, la::NAME))];
        for (auto& t : params_of(it)) v.push_back(param_name(t));
    }
    bool is_iface = false;
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto it = TinyMapView(items.get(i), holder);
        const int32_t c = it.has_key(la::CODE) ? it.get(la::CODE).as_value<int32_t>() : -1;
        if (c == la::ANNOTATION.code) { if (str(it, la::NAME) == "interface") is_iface = true; continue; }
        if (c == la::DOC_LINE_LIT.code || c == la::DOC_BLOCK_LIT.code) continue;
        const bool iface = std::exchange(is_iface, false);
        if (c != la::TRAIT_DEF.code || !iface) continue;
        const std::string tname(str(it, la::NAME));
        const bool is_pub = it.has_key(la::IS_PUB);
        const auto tparams = params_of(it);
        const std::string where = it.has_key(la::WHERE) ? text(it.get(la::WHERE)) : std::string();
        std::string decls;
        if (!it.has_key(la::ITEMS)) continue;
        auto ms = ArrayView(it.get(la::ITEMS), holder);
        std::vector<std::string> tnames;
        for (auto& t : tparams) tnames.push_back(param_name(t));
        auto mentions_param = [&](std::string_view ty) {
            for (auto& id : idents(ty))
                for (auto& n : tnames) if (id == n) return true;
            return false;
        };
        // ADR 0064 I4: the trait's dispatcher, `Trait__dispatch(obj, cmd, h)`:
        // the method whose command `cmd` is (its schema's code and required
        // fields, `view_checked`) called on `obj` with the command's fields and
        // its channels by number, the result written into `h` as the value it
        // crosses as (`reply`); None for a document that is no command of the
        // trait. A method generic over its own parameter has no command to
        // dispatch to (I3 refuses it at an export) and is left out. The bounds
        // a generic interface needs are the WritField of each type that names
        // a parameter (serde derive's per-parameter bounds).
        std::string arms, bounds;
        // The atoms a type's text names a parameter by (`T`, `C::Key`), outside
        // a `Ref<..>` (any reference crosses as its id, whatever it names):
        // each must be WritField, and the composite then is by its impl
        // (`Option<C::Value>` by Option's). A composite subject
        // (`where Option<T>: Tr`) the grammar does not take yet.
        auto bound = [&](const std::string& ty) {
            if (!mentions_param(ty)) return;
            int in_ref = 0, depth = 0;
            std::vector<int> ref_depths;
            for (size_t i = 0; i < ty.size();) {
                const char ch = ty[i];
                if (ch == '<') { ++depth; ++i; continue; }
                if (ch == '>') { if (!ref_depths.empty() && ref_depths.back() == depth) { ref_depths.pop_back(); --in_ref; } --depth; ++i; continue; }
                if (!(std::isalpha(static_cast<unsigned char>(ch)) || ch == '_')) { ++i; continue; }
                size_t e = i;
                while (e < ty.size() && (std::isalnum(static_cast<unsigned char>(ty[e])) || ty[e] == '_')) ++e;
                const std::string id = ty.substr(i, e - i);
                const bool prev_path = i >= 2 && ty[i - 1] == ':' && ty[i - 2] == ':';
                if (id == "Ref" && e < ty.size() && ty[e] == '<') { ref_depths.push_back(depth + 1); ++in_ref; i = e; continue; }
                if (in_ref || prev_path || std::find(tnames.begin(), tnames.end(), id) == tnames.end()) { i = e; continue; }
                while (e + 2 < ty.size() && ty[e] == ':' && ty[e + 1] == ':' &&
                       (std::isalpha(static_cast<unsigned char>(ty[e + 2])) || ty[e + 2] == '_')) {
                    e += 2;
                    while (e < ty.size() && (std::isalnum(static_cast<unsigned char>(ty[e])) || ty[e] == '_')) ++e;
                }
                const std::string b = ty.substr(i, e - i) + ": logos.lang.writ.wmap.WritField";
                if ((", " + bounds + ",").find(", " + b + ",") == std::string::npos) bounds += (bounds.empty() ? "" : ", ") + b;
                i = e;
            }
        };
        std::string named_cmd;
        for (uint64_t j = 0; j < ms.size(); ++j) {
            auto m = TinyMapView(ms.get(j), holder);
            const int32_t mc = m.has_key(la::CODE) ? m.get(la::CODE).as_value<int32_t>() : -1;
            if (mc == la::ANNOTATION.code) {
                if (str(m, la::NAME) == "command") {
                    const std::string at = text(ms.get(j));
                    const size_t lp = at.find('('), rp = at.find(')', lp == std::string::npos ? 0 : lp);
                    named_cmd = lp == std::string::npos || rp == std::string::npos ? std::string("?")
                                                                                     : at.substr(lp + 1, rp - lp - 1);
                    while (!named_cmd.empty() && std::isspace(static_cast<unsigned char>(named_cmd.back()))) named_cmd.pop_back();
                    while (!named_cmd.empty() && std::isspace(static_cast<unsigned char>(named_cmd.front()))) named_cmd.erase(0, 1);
                }
                continue;
            }
            if (mc != la::FN.code) continue;
            const std::string written = std::exchange(named_cmd, std::string());
            const std::string mname(str(m, la::NAME));
            const std::string sname = tname + "__" + mname;
            const auto mparams = params_of(m);
            std::vector<std::string> tps = tparams;
            for (auto& t : mparams) tps.push_back(t);
            std::string fields, args;
            int key = 0;   // "codes in order" (ADR 0064 D2)
            int n_in = 0, n_out = 0;
            if (m.has_key(la::PARAMS) && m.get(la::PARAMS).is_pointer()) {
                auto pl = TinyMapView(m.get(la::PARAMS), holder);
                if (pl.has_key(la::ITEMS)) {
                    auto ps = ArrayView(pl.get(la::ITEMS), holder);
                    for (uint64_t k = 0; k < ps.size(); ++k) {
                        auto p = TinyMapView(ps.get(k), holder);
                        if (!p.has_key(la::TYPE) || str(p, la::NAME).empty() || str(p, la::NAME) == "self")
                            continue;   // the receiver; a pattern parameter is refused by sema (E0642)
                        std::string ty = text(p.get(la::TYPE));
                        auto lead = ty.substr(0, ty.find('<'));
                        while (!lead.empty() && std::isspace(static_cast<unsigned char>(lead.back()))) lead.pop_back();
                        args += args.empty() ? "" : ", ";
                        if (lead == "In" || lead == "Out") {                                  // a channel
                            args += std::format("{}::at({}u32)", ty.substr(0, lead.size()) + "::" + ty.substr(lead.size()),
                                                lead == "In" ? n_in++ : n_out++);
                            continue;
                        }
                        fields += std::format("{}{}: {} = {}", fields.empty() ? "" : ", ", str(p, la::NAME), ty, key++);
                        args += std::format("__c.{}", str(p, la::NAME));
                        if (mparams.empty()) bound(ty);
                    }
                }
            }
            if (mparams.empty()) {
                std::string cmd = sname;
                if (!written.empty()) {
                    cmd = written;
                    if (auto sp = schema_params.find(written); sp != schema_params.end() && !sp->second.empty()) {
                        std::string a;
                        for (auto& n : sp->second) a += (a.empty() ? "<" : ", ") + n;
                        cmd += a + ">";
                    }
                } else if (!tnames.empty()) {
                    std::string a;
                    for (auto& n : tnames) a += (a.empty() ? "<" : ", ") + n;
                    cmd += a + ">";
                }
                const std::string call = std::format("obj.{}({})", mname, args);
                std::string reply;
                if (m.has_key(la::RET_TYPE)) {
                    bound(text(m.get(la::RET_TYPE)));
                    reply = std::format("return Option::Some(logos.lang.idl::reply({}, h));", call);
                } else {
                    reply = std::format("{}; return Option::Some(logos.lang.idl::no_reply());", call);
                }
                arms += std::format(" match cmd.view_checked::<{}>() {{ Option::Some(__c) => {{ {} }}, Option::None => {{ }} }}",
                                    cmd, reply);
            }
            if (!written.empty()) continue;
            std::string tp;
            for (auto& t : tps) tp += (tp.empty() ? "<" : ", ") + t;
            if (!tp.empty()) tp += ">";
            // Variants 0..15 are logos.mem.idl's runtime commands (Release,
            // Pipeline, Step; I6, I7): a derived variant there (FNV, 2^-44)
            // takes 16 more.
            uint64_t variant = fnv(pkg + "::" + tname + "::" + mname) & logos::writ::schema::VARIANT_MASK;
            if (variant < 16) variant += 16;
            const uint64_t code = logos::writ::schema::CAT_COMMAND | variant;
            decls += std::format(" {}schema {}{} : code({:#x}){} {{ {} }}", is_pub ? "pub " : "", sname, tp, code,
                                 where.empty() ? "" : " " + where, fields);
            auto [at, n] = span_of(ms.get(j));
            if (at != std::string::npos) sites.push_back({at, std::format("#[command({})] ", sname)});
        }
        {
            std::string tp, ta;
            for (auto& t : tparams) tp += t + ", ";
            for (auto& n : tnames) ta += (ta.empty() ? "<" : ", ") + n;
            if (!ta.empty()) ta += ">";
            std::string wh = where;
            if (!bounds.empty()) wh = wh.empty() ? "where " + bounds : wh + ", " + bounds;
            decls += std::format(" {}fn {}__dispatch<{}__O: {}{}>(obj: &__O, cmd: logos.lang.writ.anyval.WAny, "
                                 "h: &logos.lang.writ.container.Writ) -> Option<logos.lang.writ.anyval.WAny>{} {{{} return Option::None; }}",
                                 is_pub ? "pub " : "", tname, tp, tname, ta, wh.empty() ? "" : " " + wh, arms);
            // ADR 0064 I6: the dispatcher an export table keeps per object
            // (logos.mem.idl `Serve`): the object as `&dyn Any`, downcast to
            // the type it was exported at.
            std::string targs = ta.empty() ? "<__O>" : ta.substr(0, ta.size() - 1) + ", __O>";
            decls += std::format(" {}fn {}__serve<{}__O: {}{}>(obj: &dyn logos.lang.any.Any, cmd: logos.lang.writ.anyval.WAny, "
                                 "h: &logos.lang.writ.container.Writ) -> Option<logos.lang.writ.anyval.WAny>{} {{"
                                 " match obj.downcast_ref::<__O>() {{"
                                 " Option::Some(o) => {{ return {}__dispatch::{}(o, cmd, h); }}"
                                 " Option::None => {{ return Option::None; }} }} }}",
                                 is_pub ? "pub " : "", tname, tp, tname, ta, wh.empty() ? "" : " " + wh, tname, targs);
        }
        auto [tat, tn] = span_of(items.get(i));
        if (tat != std::string::npos && !decls.empty()) sites.push_back({tat + tn, decls});
    }
    if (sites.empty()) return {};
    std::sort(sites.begin(), sites.end(), [](const Site& a, const Site& b) { return a.at > b.at; });
    std::string out = src;
    for (auto& st : sites) out.insert(st.at, st.text);
    return out;
}

// `#[global_allocator]` (ADR 0056 D3), rustc's builtin macro, expanded as rustc expands it: the
// module defining `#[global_allocator] static G: T` gets strong definitions of the four `__logos_*`
// shims, each calling logos.lang.alloc's `__rg_*` on `&G` (sema checks the static, its type and
// the count). The text goes past the file's last line, so the file's own spans are unchanged.
// A block-local static's shims go into its block after its `;`, on its line (as rustc's, in scope of
// the static); a module item's go past the last line (`at` npos). The static's `#[cfg(p)]` and the
// `#[cfg_attr(p, global_allocator)]` that names it guard the shims (`all(p, ..)`), as sema decides it.
struct GlobalAllocSite { std::string name, cfg; size_t at = std::string::npos; uint32_t line = 0; };
static std::vector<GlobalAllocSite> global_allocator_statics(const writ::WritView& ast, const std::string& src) {
    auto holder = ast.holder();
    auto str = [&](TinyMapView n, auto key) {
        return n.has_key(key) && n.get(key).is_pointer() ? StringView(n.get(key), holder).view() : std::string_view();
    };
    auto text = [&](AnyVal v) {   // a node's source text (SRC_SPAN: offset << 23 | length)
        if (v.is_null() || !v.is_pointer() || !TinyMapView(v, holder).has_key(la::SRC_SPAN)) return std::string();
        const uint64_t sp = TinyMapView(v, holder).get(la::SRC_SPAN).as_i56();
        return src.substr(std::min<size_t>(sp >> 23, src.size()), sp & ((1u << 23) - 1));
    };
    std::vector<GlobalAllocSite> found;   // every one: their cfgs decide which is live (sema counts them)
    std::function<void(AnyVal, int)> walk = [&](AnyVal v, int depth) {
        if ( depth > 256 || v.is_null() || !v.is_pointer()) return;
        const auto tc = writ::TypeTag::read_before(v.resolve()).type_code();
        if (tc == writ::type_hash::TinyObjectMap) {
            auto n = TinyMapView(v, holder);
            const int32_t c = n.has_key(la::CODE) ? n.get(la::CODE).as_value<int32_t>() : -1;
            if (c == la::QUOTE_ITEM.code || c == la::QUOTE_EXPR.code || c == la::QUOTE_TY.code || c == la::REPEAT_GROUP.code)
                return;   // a template: its items are an expansion's (refused by sema)
            const uint64_t bits = n.bitmap();
            for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
                if ((bits & (1ull << k)) && k != la::CODE.code) walk(n.get(k), depth + 1);
            return;
        }
        if (tc != writ::type_hash::Array) return;
        auto items = ArrayView(v, holder);
        bool pending = false;
        std::string cfg;
        for (uint64_t i = 0; i < items.size(); ++i) {
            if (items.get(i).is_null() || !items.get(i).is_pointer()) continue;
            auto node = TinyMapView(items.get(i), holder);
            const int32_t c = node.has_key(la::CODE) ? node.get(la::CODE).as_value<int32_t>() : -1;
            if (c == la::ANNOTATION.code) {
                const auto an = str(node, la::NAME);
                pending |= an == "global_allocator";
                if ((an == "cfg" || an == "cfg_attr") && node.has_key(la::ARGS) && node.get(la::ARGS).is_pointer()) {
                    auto args = TinyMapView(node.get(la::ARGS), holder);
                    if (!args.has_key(la::ITEMS) || !args.get(la::ITEMS).is_pointer()) continue;
                    auto av = ArrayView(args.get(la::ITEMS), holder);
                    bool names = an == "cfg";
                    for (uint64_t k = 1; k < av.size(); ++k)
                        names |= av.get(k).is_pointer() && str(TinyMapView(av.get(k), holder), la::NAME) == "global_allocator";
                    if (names && av.size() > 0) { pending |= an == "cfg_attr"; cfg += (cfg.empty() ? "" : ", ") + text(av.get(0)); }
                }
                continue;
            }
            if (c == la::DOC_LINE_LIT.code || c == la::DOC_BLOCK_LIT.code) continue;
            if (pending && c == la::STATIC_DEF.code) {
                size_t at = std::string::npos;
                if (depth > 1 && node.has_key(la::SRC_SPAN) && !node.get(la::SRC_SPAN).is_null()) {
                    const uint64_t sp = node.get(la::SRC_SPAN).as_i56();
                    at = std::min<size_t>((sp >> 23) + (sp & ((1u << 23) - 1)), src.size());
                    while (at < src.size() && (at == 0 || src[at - 1] != ';')) ++at;
                }
                const uint32_t ln = node.has_key(la::SRC_LINE) ? node.get(la::SRC_LINE).as_value<uint32_t>() : 0;
                found.push_back({std::string(str(node, la::NAME)), cfg, at, ln});
            }
            pending = false;
            cfg.clear();
            walk(items.get(i), depth + 1);
        }
    };
    auto root = ast.root_object().as_tiny_map();
    if (root.has_key(la::ITEMS)) walk(root.get(la::ITEMS), 1);
    return found;
}
static std::string global_allocator_shims(const std::string& g, bool local, const std::string& cfg) {
    const std::string a = "logos.lang.alloc::__rg_", r = "(&" + g;
    std::string t = "#[no_mangle]\nunsafe fn __logos_alloc(size: usize, align: usize) -> *mut u8 { unsafe { return " +
           a + "alloc" + r + ", size, align); } }\n"
           "#[no_mangle]\nunsafe fn __logos_dealloc(ptr: *mut u8, size: usize, align: usize) { unsafe { " +
           a + "dealloc" + r + ", ptr, size, align); } }\n"
           "#[no_mangle]\nunsafe fn __logos_alloc_zeroed(size: usize, align: usize) -> *mut u8 { unsafe { return " +
           a + "alloc_zeroed" + r + ", size, align); } }\n"
           "#[no_mangle]\nunsafe fn __logos_realloc(ptr: *mut u8, size: usize, align: usize, new_size: usize) -> *mut u8 "
           "{ unsafe { return " + a + "realloc" + r + ", ptr, size, align, new_size); } }\n";
    for (size_t at = 0; !cfg.empty() && (at = t.find("#[no_mangle]", at)) != std::string::npos; at += 26 + cfg.size())
        t.insert(at, "#[cfg(all(" + cfg + "))] ");
    if (!local) return t;
    for (size_t at; (at = t.find("unsafe fn")) != std::string::npos;) t.erase(at, 7);   // no block-local `unsafe fn` yet
    std::replace(t.begin(), t.end(), '\n', ' ');
    return " " + t;
}
static bool& parsed_global_allocator_flag() {
    static bool b = false;
    return b;
}
bool parsed_global_allocator() { return parsed_global_allocator_flag(); }
static std::set<std::string>& expanded_global_allocators() {
    static std::set<std::string> s;
    return s;
}
bool global_allocator_expanded(std::string_view name, uint32_t line) {
    return expanded_global_allocators().count(std::format("{}@{}", name, line)) != 0;
}
// A set of shims with no guard exists (a source static's, or an earlier expansion's): another
// live `#[global_allocator]` is a second allocator, which sema refuses with rustc's text.
static bool& unguarded_shims_flag() {
    static bool b = false;
    return b;
}
std::optional<std::string> global_allocator_expansion_shims(std::string_view name, uint32_t line) {
    // Only guarded shims so far: one of them may be dead, and this static must then get its own;
    // emitting a second set beside a live one collides. Neither is knowable here: stay refused.
    if (parsed_global_allocator_flag() && !unguarded_shims_flag()) return std::nullopt;
    expanded_global_allocators().insert(std::format("{}@{}", name, line));
    if (std::exchange(unguarded_shims_flag(), true)) return std::string();   // sema counts the two
    parsed_global_allocator_flag() = true;
    return global_allocator_shims(std::string(name), false, "");
}

// Three-layer split Phase 3.4: extract `use` deps from an AST, optionally
// appending an implicit prelude package (if `implicit_prelude` is non-empty
// AND the file does not carry `#![no_implicit_prelude]`).
// §B-coex: each entry is (package, from_module). `from_module` is the module
// named by `use pkg from <module>;` (empty = no `from` → default resolution).
using UseRef = std::pair<std::string, std::string>;
// The `from` slot of a dep a package-qualified path names (`pkg.path::f()`,
// `pkg.path.Type`) rather than a `use`: as in Rust, an absolute path reaches a
// dependency's package without an import. The dotted path is a package or an
// item of one, which only the indexes tell; one that names neither is dropped,
// and sema reports the path.
static constexpr std::string_view kQualPathDep = "\x02";
static std::vector<UseRef> extract_uses(const writ::WritView& ast,
                                        std::string_view implicit_prelude = {},
                                        bool scan_bodies = true) {
    std::vector<UseRef> result;
    auto holder = ast.holder();
    auto root = ast.root_object().as_tiny_map();

    // Helper: implicit-prelude tail used by every exit path. Idempotent
    // (deduped against already-collected explicit uses).
    auto finalize = [&]() -> std::vector<UseRef> {
        if (!implicit_prelude.empty() && !file_opts_out_of_implicit_prelude(ast)) {
            // `#![no_std]` (Rust): the core prelude, logos.lang's.
            const std::string pre = file_has_inner_attr(ast, "no_std") ? std::string("logos.lang.prelude")
                                                                      : std::string(implicit_prelude);
            if (std::find_if(result.begin(), result.end(),
                    [&](const UseRef& u){ return u.first == pre; })
                == result.end())
                result.emplace_back(pre, std::string{});
        }
        return std::move(result);
    };

    std::vector<AnyVal> use_avs;
    if (AnyVal uses_av = root.has_key(la::USES) ? root.get(la::USES) : AnyVal{};
        !uses_av.is_null() && uses_av.is_pointer()) {
        auto uses = ArrayView(uses_av, holder);
        for (uint64_t i = 0; i < uses.size(); ++i) use_avs.push_back(uses.get(i));
    }
    // A `use` in a fn body (a block-local import) loads its package too; a
    // quote body's imports are its emitted items'.
    std::function<void(AnyVal, int)> body_uses = [&](AnyVal v, int depth) {
        if (depth > 256 || v.is_null() || !v.is_pointer()) return;
        const auto tc = writ::TypeTag::read_before(v.resolve()).type_code();
        if (tc == writ::type_hash::Array) {
            auto a = ArrayView(v, holder);
            for (uint64_t i = 0; i < a.size(); ++i) body_uses(a.get(i), depth + 1);
            return;
        }
        if (tc != writ::type_hash::TinyObjectMap) return;
        auto n = TinyMapView(v, holder);
        int32_t c = -1;
        if (AnyVal cv = n.has_key(la::CODE) ? n.get(la::CODE) : AnyVal{}; !cv.is_null() && !cv.is_pointer())
            c = cv.as_value<int32_t>();
        if (c == la::QUOTE_ITEM.code || c == la::QUOTE_EXPR.code || c == la::QUOTE_TY.code ||
            c == la::REPEAT_GROUP.code)
            return;
        if (c == la::USE.code || c == la::USE_VARIANTS.code) { use_avs.push_back(v); return; }
        if (n.has_key(la::QUAL_PARTS)) {   // RECEIVER (a call) or NAME: the first segment
            AnyVal hv = n.has_key(la::RECEIVER) ? n.get(la::RECEIVER) : n.has_key(la::NAME) ? n.get(la::NAME) : AnyVal{};
            AnyVal pv = n.get(la::QUAL_PARTS);
            if (!hv.is_null() && hv.is_pointer() && !pv.is_null() && pv.is_pointer() &&
                writ::TypeTag::read_before(hv.resolve()).type_code() == writ::type_hash::WritString &&
                writ::TypeTag::read_before(pv.resolve()).type_code() == writ::type_hash::Array) {
                std::string dotted(StringView(hv, holder).view());
                auto parts = ArrayView(pv, holder);
                for (uint64_t i = 0; i < parts.size(); ++i) {
                    AnyVal part = parts.get(i);
                    if (part.is_null() || !part.is_pointer()) continue;
                    auto pm = TinyMapView(part, holder);
                    AnyVal nv = pm.has_key(la::NAME) ? pm.get(la::NAME) : AnyVal{};
                    if (nv.is_null() || !nv.is_pointer()) continue;
                    dotted += '.';
                    dotted += StringView(nv, holder).view();
                }
                result.emplace_back(std::move(dotted), std::string(kQualPathDep));
            }
        }
        const uint64_t bits = n.bitmap();
        for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
            if ((bits & (1ull << k)) && k != la::CODE.code) body_uses(n.get(k), depth + 1);
    };
    if (scan_bodies && root.has_key(la::ITEMS)) body_uses(root.get(la::ITEMS), 0);
    if (use_avs.empty()) return finalize();

    for (AnyVal use_av : use_avs) {
        if (use_av.is_null() || !use_av.is_pointer()) continue;
        auto use_node = TinyMapView(use_av, holder);

        // §B-coex: `use pkg from <module>;` — the module name disambiguates which
        // archive provides pkg (two modules can share a package name). Bare IDENT
        // or quoted string (strip quotes); empty = no `from`.
        std::string from_module;
        if (use_node.has_key(la::mod::FROM_MODULE)) {
            AnyVal fmav = use_node.get(la::mod::FROM_MODULE);
            if (!fmav.is_null() && fmav.is_pointer()) {
                auto fm = TinyMapView(fmav, holder);
                if (fm.has_key(la::NAME)) {
                    AnyVal nv = fm.get(la::NAME);
                    if (!nv.is_null() && nv.is_pointer()) {
                        from_module = std::string(StringView(nv, holder).view());
                        if (from_module.size() >= 2 && from_module.front() == '"' &&
                            from_module.back() == '"')
                            from_module = from_module.substr(1, from_module.size() - 2);
                    }
                }
            }
        }

        // Reconstruct dotted path from NAME + PATH_PARTS.
        // `use a.b.c;` → NAME="a", PATH_PARTS=[{NAME:"b"},{NAME:"c"}] → "a.b.c".
        std::string dotted;
        if (use_node.has_key(la::NAME)) {
            AnyVal name_av = use_node.get(la::NAME);
            if (!name_av.is_null() && name_av.is_pointer())
                dotted = std::string(StringView(name_av, holder).view());
        }
        if (use_node.has_key(la::mod::PATH_PARTS)) {
            AnyVal parts_av = use_node.get(la::mod::PATH_PARTS);
            if (!parts_av.is_null() && parts_av.is_pointer()) {
                auto parts = ArrayView(parts_av, holder);
                for (uint64_t pi = 0; pi < parts.size(); ++pi) {
                    AnyVal part_av = parts.get(pi);
                    if (part_av.is_null() || !part_av.is_pointer()) continue;
                    auto part = TinyMapView(part_av, holder);
                    if (!part.has_key(la::NAME)) continue;
                    AnyVal pn = part.get(la::NAME);
                    if (pn.is_null() || !pn.is_pointer()) continue;
                    if (!dotted.empty()) dotted += '.';
                    dotted += std::string(StringView(pn, holder).view());
                }
            }
        }
        // GR-gp-02: USE_GROUP carries a VARIANTS list — each entry becomes
        // a separate `<dotted>.<name>` package to load.
        int32_t use_code = la::USE.code;
        if (use_node.has_key(la::CODE)) {
            AnyVal cav = use_node.get(la::CODE);
            if (!cav.is_null() && !cav.is_pointer())
                use_code = cav.as_value<int32_t>();
        }
        // GR-gp-02: `use pkg.{a, b};` — USE_VARIANTS with lowercase
        // TYPE_NAME desugars to N separate `use pkg.<TYPE_NAME>.<item>;`
        // imports. Distinguishes from real variants (uppercase-start
        // Type names) by first-character case — Rust naming convention
        // forces enums to be Capitalized.
        if (use_code == la::USE_VARIANTS.code && use_node.has_key(la::TYPE_NAME)) {
            AnyVal tn_av = use_node.get(la::TYPE_NAME);
            if (!tn_av.is_null() && tn_av.is_pointer()) {
                std::string tn(StringView(tn_av, holder).view());
                if (!tn.empty() && tn[0] >= 'a' && tn[0] <= 'z') {
                    // Lowercase: grouped sub-package import.
                    std::string prefix = dotted.empty()
                        ? tn : (dotted + "." + tn);
                    if (use_node.has_key(la::VARIANTS)) {
                        AnyVal vlist_av = use_node.get(la::VARIANTS);
                        if (!vlist_av.is_null() && vlist_av.is_pointer())
                            vlist_av = TinyMapView(vlist_av, holder).get(la::ITEMS);
                        if (!vlist_av.is_null() && vlist_av.is_pointer()) {
                            auto vlist = ArrayView(vlist_av, holder);
                            for (uint64_t vi = 0; vi < vlist.size(); ++vi) {
                                AnyVal vav = vlist.get(vi);
                                if (vav.is_null() || !vav.is_pointer()) continue;
                                auto v = TinyMapView(vav, holder);
                                if (!v.has_key(la::NAME)) continue;
                                AnyVal nv = v.get(la::NAME);
                                if (nv.is_null() || !nv.is_pointer()) continue;
                                std::string bare(StringView(nv, holder).view());
                                std::string full = prefix + "." + bare;
                                result.push_back({std::move(full), std::string{}});
                            }
                        }
                    }
                    continue;
                }
                // Uppercase: real enum-variant import. dotted is the
                // enum's pkg; load it as a wildcard so the type itself
                // is in scope.
                if (!dotted.empty()) result.push_back({dotted, std::string{}});
                continue;
            }
        }
        // `use pkg.path.Item as Alias;` loads the package before the item.
        if (use_node.has_key(la::mod::ALIAS)) {
            auto dot = dotted.rfind('.');
            dotted = dot == std::string::npos ? std::string{} : dotted.substr(0, dot);
        }
        if (!dotted.empty())
            result.push_back({dotted, from_module});
    }

    return finalize();
}

// Topologically sort modules by package-level `use` deps.
//
// Rationale (post-mortem of bug (D)): the loader's DFS produces dep-first
// order for the text-only path, but binary-archive loading bypasses that
// invariant — packages from a .a may end up in `modules` at indices that
// don't reflect actual dependency order (e.g. text `logos.lang.writ.check`
// before binary `std.writ.map` even though check has `use logos.lang.writ.map;`).
// Lower-pass lookups that walk `prog.struct_specializations` etc. break
// when a dependent module is processed before its dep has populated those
// data structures.
//
// This sort makes the dep-order invariant explicit. It runs on the final
// `modules` vector after load and is independent of how each module got
// loaded (text vs binary).
//
// Cycles are legitimate in Logos at the package level (e.g. option ↔ result:
// Option methods return Result and vice versa). We handle them via
// Tarjan SCC + condensation: each SCC collapses to a single node, and
// the resulting (provably acyclic) condensation graph is topo-sorted.
// Within an SCC, packages keep original (first-seen) load order; this is
// safe because by construction nothing outside the SCC orders them.
//
// Stable: when no dep edge forces a reorder, original (load-order) position
// is preserved.
//
// Sort granularity is package-level: all files of a package move together.
// Within a package, original (load-order) order is preserved.
//
// `implicit_prelude`: when non-empty, adds an edge from every text module
// (those not from a binary archive AND not opted out via
// `#![no_implicit_prelude]`) to the prelude package. Binary modules already
// baked in their producer's prelude at original-build time.
static std::vector<ParsedModule>
topo_sort_modules(std::vector<ParsedModule> in,
                  std::string_view implicit_prelude)
{
    const size_t N_in = in.size();
    // Group modules by package, capturing first-seen order.
    std::unordered_map<std::string, std::vector<size_t>> pkg_to_indices;
    std::vector<std::string> pkg_order;  // stable, first-seen
    std::unordered_map<std::string, size_t> rank;
    for (size_t i = 0; i < in.size(); ++i) {
        const auto& pkg = in[i].package;
        if (!pkg_to_indices.count(pkg)) {
            rank[pkg] = pkg_order.size();
            pkg_order.push_back(pkg);
        }
        pkg_to_indices[pkg].push_back(i);
    }

    const size_t N = pkg_order.size();
    // adj[u] = list of package ids that u depends on (i.e. u → dep edge).
    std::vector<std::vector<size_t>> adj(N);
    {
        std::unordered_set<size_t> seen_edges;  // (u<<32)|v dedup
        for (size_t i = 0; i < in.size(); ++i) {
            const auto& pkg = in[i].package;
            std::string_view ip = in[i].from_binary_module
                ? std::string_view{} : implicit_prelude;
            // A precompiled module's packages are ordered by their item-level
            // uses; walking every stdlib body here cost ~13% of a small compile.
            auto uses = extract_uses(in[i].ast, ip, !in[i].from_binary_module);
            size_t u = rank[pkg];
            for (auto& used_ref : uses) {
                const std::string& used = used_ref.first;  // §B-coex: (pkg, from)
                if (used == pkg) continue;
                auto it = rank.find(used);
                if (it == rank.end()) continue;
                size_t v = it->second;
                size_t key = (u << 32) | v;
                if (!seen_edges.insert(key).second) continue;
                adj[u].push_back(v);
            }
        }
    }

    // Tarjan's SCC algorithm. Iterative to avoid stack blow-up on large
    // dep graphs. Each SCC gets an id in scc_id[v]; SCCs are output in
    // reverse topological order of the condensation (which is exactly the
    // order Tarjan produces them — deepest SCCs first).
    std::vector<int> index_of(N, -1);
    std::vector<int> lowlink(N, 0);
    std::vector<char> on_stack(N, 0);
    std::vector<size_t> stack;
    std::vector<int> scc_id(N, -1);
    int next_index = 0;
    int next_scc = 0;
    // Reverse-topo-order list of SCC ids as Tarjan emits them.
    std::vector<int> scc_rev_topo;

    // Iterative DFS state.
    struct Frame { size_t v; size_t next_child; };
    std::vector<Frame> dfs;

    for (size_t s = 0; s < N; ++s) {
        if (index_of[s] != -1) continue;
        dfs.push_back({s, 0});
        index_of[s] = next_index;
        lowlink[s] = next_index;
        ++next_index;
        stack.push_back(s);
        on_stack[s] = 1;

        while (!dfs.empty()) {
            auto& fr = dfs.back();
            size_t v = fr.v;
            if (fr.next_child < adj[v].size()) {
                size_t w = adj[v][fr.next_child++];
                if (index_of[w] == -1) {
                    index_of[w] = next_index;
                    lowlink[w] = next_index;
                    ++next_index;
                    stack.push_back(w);
                    on_stack[w] = 1;
                    dfs.push_back({w, 0});
                } else if (on_stack[w]) {
                    if (index_of[w] < lowlink[v]) lowlink[v] = index_of[w];
                }
            } else {
                // Done with v. If root of an SCC, pop it.
                if (lowlink[v] == index_of[v]) {
                    int id = next_scc++;
                    while (true) {
                        size_t w = stack.back();
                        stack.pop_back();
                        on_stack[w] = 0;
                        scc_id[w] = id;
                        if (w == v) break;
                    }
                    scc_rev_topo.push_back(id);
                }
                dfs.pop_back();
                if (!dfs.empty()) {
                    size_t parent = dfs.back().v;
                    if (lowlink[v] < lowlink[parent]) lowlink[parent] = lowlink[v];
                }
            }
        }
    }

    // Group packages by SCC, preserving each SCC's internal first-seen order.
    std::vector<std::vector<size_t>> scc_members(next_scc);
    for (size_t v = 0; v < N; ++v) {
        scc_members[scc_id[v]].push_back(v);
    }
    // scc_members[i] is already in first-seen order of vertices (we
    // iterated v from 0 to N-1 above, where v is the rank/first-seen id).

    // Diagnostic: report any non-trivial SCC (cycle of ≥2 packages).
    if (std::getenv("LOGOS_TRACE_PHASES") != nullptr) {
        for (int id = 0; id < next_scc; ++id) {
            if (scc_members[id].size() <= 1) continue;
            std::fprintf(stderr, "module_loader: package SCC (%zu members):\n",
                         scc_members[id].size());
            for (size_t v : scc_members[id]) {
                std::fprintf(stderr, "  - %s\n",
                             pkg_order[v].empty() ? "<root>" : pkg_order[v].c_str());
            }
        }
    }

    // Tarjan emits SCCs in "reverse topological order of the condensation"
    // where edges u→v mean "u before v". Our edges are inverse — u→v means
    // "u depends on v", so v must be processed first. Tarjan emits deepest-
    // first, which in our semantics is dependencies-first. No reversal.
    std::vector<int>& scc_topo = scc_rev_topo;

    // Re-emit modules: walk SCCs in topo order; within an SCC, walk member
    // packages in first-seen order; within a package, preserve module order.
    std::vector<ParsedModule> out;
    out.reserve(in.size());
    for (int id : scc_topo) {
        for (size_t v : scc_members[id]) {
            for (size_t idx : pkg_to_indices[pkg_order[v]]) {
                out.push_back(std::move(in[idx]));
            }
        }
    }
    // Output must be a permutation of input — the algorithm partitions
    // vertices across SCCs (each in exactly one SCC) and walks every SCC
    // member's indices exactly once. A count mismatch indicates an
    // implementation bug.
    if (out.size() != N_in) {
        std::fprintf(stderr,
            "module_loader: topo_sort_modules INVARIANT VIOLATED — "
            "in=%zu out=%zu (returning input unchanged)\n",
            N_in, out.size());
        return in;  // refuse to corrupt the build; fall back to original
    }
    return out;
}

// Cheap text-level scan for a file's `package` declaration.
// Scans the first few non-comment, non-blank lines for `package <dotted>;`.
// Returns empty string if not found. Matches the grammar loosely — no
// attempt to validate, only to extract the name.
//
// THE BUDGET COUNTS SIGNIFICANT LINES, NOT RAW ONES, and that distinction is
// load-bearing. `package` must be the first significant item in a file, so the
// loop below decides on the FIRST such line it reaches — one significant line
// is all the scan ever needs. Charging comment and blank lines against the
// budget therefore bounds nothing useful and imposes a limit that is invisible
// where it bites: a well-documented module whose header comment runs past the
// cap falls out of the package index entirely, and every consumer then fails
// with "cannot find package" against a build that compiled it happily.
//
// That is not hypothetical. It cost a session: stdlib/mem/bt/pkd/pdtbuf.logos
// grew a header of ~200 comment lines, three more lines pushed `package` past
// the old raw cap, and the module vanished from liblogos-mem.a — which was
// then mis-diagnosed as an archive SIZE threshold, and "the documentation does
// not fit" was recorded as a property of the build system. There is no size
// limit; there was a comment-line limit that pretended to be one. The raw
// guard is kept, generously, purely so a pathological non-Logos file cannot
// make this scan read gigabytes.
static std::string scan_package_decl(const std::string& path) {
    std::ifstream f(path);
    if (!f) return {};
    std::string line;
    int significant_seen = 0;
    int raw_seen = 0;
    bool in_block_comment = false;
    while (std::getline(f, line) && significant_seen < 8 && raw_seen < 100000) {
        ++raw_seen;
        if (raw_seen == 1) strip_bom_and_shebang(line);
        // Strip leading whitespace.
        size_t i = 0;
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        // Handle block comments crudely.
        if (in_block_comment) {
            auto end = line.find("*/", i);
            if (end == std::string::npos) continue;
            i = end + 2;
            in_block_comment = false;
            while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        }
        if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '*') {
            in_block_comment = true;
            continue;
        }
        if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '/') continue;
        if (i >= line.size()) continue;
        // Three-layer split Phase 3.4: skip inner attribute lines
        // (`#![...]`) that may legitimately precede `package`. Coarse
        // single-line skip — true multi-line attrs not supported by
        // this scanner (none currently exist in practice).
        if (i + 1 < line.size() && line[i] == '#' && line[i + 1] == '!') continue;
        // Everything above this point was skipped as insignificant; only a
        // line that reaches here spends budget, and the loop resolves on it.
        ++significant_seen;
        // Look for "package".
        const std::string_view kw = "package";
        if (line.compare(i, kw.size(), kw) != 0) return {};
        i += kw.size();
        if (i >= line.size() || !std::isspace(static_cast<unsigned char>(line[i]))) return {};
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        // Consume dotted identifier.
        std::string name;
        while (i < line.size()) {
            char c = line[i];
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.') {
                name += c;
                ++i;
            } else break;
        }
        return name;
    }
    return {};
}

// ---------------------------------------------------------------------------
// Binary module loader (M5)
// ---------------------------------------------------------------------------
//
// AR format: "!<arch>\n" + 60-byte member headers + data.
// .writ0 format: see write_writ0 (emit_module.cpp); read by writ0_layout.
// ---------------------------------------------------------------------------

static uint32_t read_le_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

static uint64_t read_le_u64(const uint8_t* p) {
    uint64_t lo = read_le_u32(p);
    uint64_t hi = read_le_u32(p + 4);
    return lo | (hi << 32);
}

// If `data` is an ELF64 relocatable object containing a section named
// `section_name`, return that section's bytes; otherwise return `data`
// unchanged (backwards-compat with legacy raw-in-archive members + a
// pass-through path when callers receive non-ELF input). Tolerates
// corrupt/truncated ELF by falling through to the raw path — the caller
// validates the payload (.writ0 magic / .pkgi line shape / etc.).
static std::span<const uint8_t>
unwrap_elf_section(std::span<const uint8_t> data, const char* section_name) {
    constexpr uint8_t kElfMagic[4] = {0x7f, 'E', 'L', 'F'};
    auto whole = [&] { return data; };
    if (data.size() < 64 || std::memcmp(data.data(), kElfMagic, 4) != 0)
        return whole();
    if (data[4] != 2 /*ELFCLASS64*/) return whole();
    auto rd64 = [&](size_t off) -> uint64_t {
        uint64_t v; std::memcpy(&v, data.data() + off, 8); return v;
    };
    auto rd16 = [&](size_t off) -> uint16_t {
        uint16_t v; std::memcpy(&v, data.data() + off, 2); return v;
    };
    uint64_t e_shoff     = rd64(0x28);
    uint16_t e_shentsize = rd16(0x3a);
    uint16_t e_shnum     = rd16(0x3c);
    uint16_t e_shstrndx  = rd16(0x3e);
    if (e_shentsize != 64 || e_shnum == 0) return whole();
    if (e_shoff + uint64_t(e_shnum) * e_shentsize > data.size()) return whole();
    if (e_shstrndx >= e_shnum) return whole();
    // Section header layout (Elf64_Shdr): name(0,4) type(4,4) flags(8,8)
    // addr(0x10,8) offset(0x18,8) size(0x20,8) ...
    auto sh = [&](uint16_t i) -> const uint8_t* {
        return data.data() + e_shoff + uint64_t(i) * e_shentsize;
    };
    auto sh_name   = [&](uint16_t i) { uint32_t v; std::memcpy(&v, sh(i), 4); return v; };
    auto sh_offset = [&](uint16_t i) { uint64_t v; std::memcpy(&v, sh(i) + 0x18, 8); return v; };
    auto sh_size   = [&](uint16_t i) { uint64_t v; std::memcpy(&v, sh(i) + 0x20, 8); return v; };
    uint64_t shstr_off = sh_offset(e_shstrndx);
    uint64_t shstr_sz  = sh_size(e_shstrndx);
    if (shstr_off + shstr_sz > data.size()) return whole();
    const char* shstr = reinterpret_cast<const char*>(data.data() + shstr_off);
    for (uint16_t i = 1; i < e_shnum; ++i) {
        uint32_t name_off = sh_name(i);
        if (name_off >= shstr_sz) continue;
        const char* nm = shstr + name_off;
        size_t nm_max = shstr_sz - name_off;
        if (strnlen(nm, nm_max) >= nm_max) continue;
        if (std::strcmp(nm, section_name) != 0) continue;
        uint64_t off = sh_offset(i);
        uint64_t sz  = sh_size(i);
        if (off + sz > data.size()) return whole();
        return data.subspan(off, sz);
    }
    return whole();
}

// An archive's bytes for the whole compile: mapped read-only (a stray write
// faults), or read into the heap under LOGOS_ARCHIVE_MMAP=0. One per path; the
// documents built over it hold `keep`.
struct ArchiveImage {
    std::shared_ptr<const void> keep;
    std::span<const uint8_t> bytes;
};
static bool archive_mmap_on() {
    static const bool on = [] { const char* e = std::getenv("LOGOS_ARCHIVE_MMAP"); return !(e && e[0] == '0'); }();
    return on;
}
// ADR 0046 R0c. A corrupt archive is the environment's fault: a user error, as Rust's E0786.
[[noreturn]] static void invalid_metadata(const std::string& path, const std::string& what) {
    std::fprintf(stderr, "error: found invalid metadata files: %s: %s; rebuild %s\n", path.c_str(), what.c_str(),
                 path.c_str());
    std::exit(1);
}
// Every member header framed and every member inside the file (a truncated archive is not).
static bool ar_framed(std::span<const uint8_t> a) {
    if (a.size() < 8 || std::memcmp(a.data(), "!<arch>\n", 8) != 0) return true;
    size_t pos = 8;
    while (pos < a.size()) {
        const uint8_t* h = a.data() + pos;
        char sz[11] = {}, *e = nullptr;
        if (a.size() - pos < 60 || h[58] != '`' || h[59] != '\n') return false;
        std::memcpy(sz, h + 48, 10);
        const unsigned long long n = std::strtoull(sz, &e, 10);
        if (e == sz || n > a.size() - pos - 60) return false;
        pos += 60 + n + (n & 1);
    }
    return pos <= a.size() + 1;
}
// R0c: the checked members of an archive and their `.dig` record, keyed by the image's address.
constexpr const char* kCheckedKinds[] = {".wr0", ".pkgi", ".imp", ".symx", ".abi-layout", ".abi-closure", ".abi-pub"};
struct CheckedMember { uint8_t kind; std::span<const uint8_t> body; const uint8_t* sums; std::vector<bool> ok; };
struct ArchiveCheck {
    std::string path;
    size_t size = 0;
    bool loaded = false;
    std::string digest;   // hex
    std::string stale;    // no record of this format: refused when the archive is used, as a version stamp
    std::vector<CheckedMember> members;
};
static std::map<const uint8_t*, ArchiveCheck>& archive_checks() {
    static std::map<const uint8_t*, ArchiveCheck> m;
    return m;
}
static const ArchiveImage& archive_image(const std::string& path) {
    static std::map<std::string, ArchiveImage> cache;
    auto [it, fresh] = cache.try_emplace(path);
    if (!fresh) return it->second;
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return it->second;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_size <= 0) { ::close(fd); return it->second; }
    const size_t n = size_t(st.st_size);
    if (archive_mmap_on()) {
        void* m = ::mmap(nullptr, n, PROT_READ, MAP_PRIVATE, fd, 0);
        if (m != MAP_FAILED)
            it->second = {std::shared_ptr<const void>(m, [n](const void* q) { ::munmap(const_cast<void*>(q), n); }),
                          {static_cast<const uint8_t*>(m), n}};
    } else {
        std::shared_ptr<uint8_t[]> b(new uint8_t[n]);
        size_t got = 0;
        while (got < n) {
            ssize_t r = ::read(fd, b.get() + got, n - got);
            if (r <= 0) break;
            got += size_t(r);
        }
        if (got == n) it->second = {b, {b.get(), n}};
    }
    ::close(fd);
    if (!it->second.bytes.empty()) {
        if (!ar_framed(it->second.bytes)) invalid_metadata(path, "the archive is truncated or its member headers are malformed");
        { auto& c = archive_checks()[it->second.bytes.data()]; c.path = path; c.size = n; }
    }
    return it->second;
}

// The members of an archive whose name ends with `member_suffix`, each the
// payload of its ELF wrapper section (`.lwrit`, `.lpkgindex`, ...) or the raw
// member, as views into the archive image.
static std::vector<std::span<const uint8_t>>
ar_walk_raw(std::span<const uint8_t> a, const std::string& member_suffix, const char* section) {
    std::vector<std::span<const uint8_t>> result;
    if (a.size() < 8 || std::memcmp(a.data(), "!<arch>\n", 8) != 0) return result;
    // GNU ar long-name table: member "//", names "/<offset>" into it.
    std::span<const uint8_t> longnames;
    size_t pos = 8;
    while (pos + 60 <= a.size()) {
        const uint8_t* hdr = a.data() + pos;
        std::string raw_name(reinterpret_cast<const char*>(hdr), 16);
        while (!raw_name.empty() && raw_name.back() == ' ') raw_name.pop_back();
        char size_str[11] = {};
        std::memcpy(size_str, hdr + 48, 10);
        long long member_size = std::atoll(size_str);
        if (member_size < 0 || hdr[58] != '`' || hdr[59] != '\n') break;
        const size_t data_at = pos + 60;
        if (data_at + size_t(member_size) > a.size()) break;
        std::span<const uint8_t> body = a.subspan(data_at, size_t(member_size));
        std::string name;
        if (raw_name == "//") {
            longnames = body;
        } else if (raw_name.size() > 1 && raw_name[0] == '/' && std::isdigit((unsigned char)raw_name[1])) {
            size_t off = (size_t)std::atoll(raw_name.c_str() + 1);
            size_t q = off;
            while (q < longnames.size() && longnames[q] != '/') ++q;
            if (off < longnames.size()) name.assign(reinterpret_cast<const char*>(longnames.data() + off), q - off);
        } else {
            name = raw_name;
            if (!name.empty() && name.back() == '/') name.pop_back();
        }
        if (name.size() >= member_suffix.size() &&
            name.compare(name.size() - member_suffix.size(), member_suffix.size(), member_suffix) == 0 &&
            !name.empty())
            result.push_back(section ? unwrap_elf_section(body, section) : body);
        pos = data_at + size_t(member_size) + (size_t(member_size) & 1);
    }
    return result;
}

// R0c: a checksum per kDigChunk bytes: per 64-bit lane j of each 32-byte step, A_j += w and
// B_j += A_j (a Fletcher sum mod 2^64; a changed word always changes A), then mixed.
constexpr uint64_t kDigMagic = 0x334749444cull;   // "LDIG3"
constexpr size_t kDigChunk = 4096;
[[gnu::target_clones("avx2", "default")]] static uint64_t chunk_sum(std::span<const uint8_t> s) {
    typedef uint64_t v4 __attribute__((vector_size(32), aligned(1)));
    v4 a = {}, b = {};
    size_t i = 0;
    for (; i + 128 <= s.size(); i += 128)
        for (int k = 0; k < 4; ++k) a += *reinterpret_cast<const v4*>(s.data() + i + 32 * k), b += a;
    for (; i + 32 <= s.size(); i += 32) a += *reinterpret_cast<const v4*>(s.data() + i), b += a;
    uint64_t t[4] = {}, h = s.size() - i;
    std::memcpy(t, s.data() + i, s.size() - i);
    auto mix = [&](uint64_t x) { h ^= x; h ^= h >> 32; h *= 0x9e3779b97f4a7c15ull; h ^= h >> 29; };
    for (int j = 0; j < 4; ++j) mix(a[j] + t[j]), mix(b[j] + a[j] + t[j]);
    return h;
}

static void load_record(ArchiveCheck& c, const uint8_t* base) {
    c.loaded = true;
    const std::span<const uint8_t> a(base, c.size);
    std::vector<std::pair<uint8_t, std::span<const uint8_t>>> have;
    for (uint8_t k = 0; k < std::size(kCheckedKinds); ++k)
        for (auto b : ar_walk_raw(a, kCheckedKinds[k], nullptr)) have.push_back({k, b});
    if (have.empty()) return;   // not a Logos archive
    const auto dig = ar_walk_raw(a, ".dig", ".ldigest");
    // An archive another tool assembled (lforge's `ar` over `--only-file` outputs) has no record;
    // one `--emit-module` wrote has a `.symx` (ADR 0046 R2), and lost its `.dig`.
    if (dig.size() != 1) {
        if (!ar_walk_raw(a, ".symx", nullptr).empty()) c.stale = "it has no `.dig` member";
        return;
    }
    const auto r = dig[0];
    auto rd = [&](size_t at, auto v) { std::memcpy(&v, r.data() + at, sizeof v); return v; };
    if (r.size() < 52 || rd(0, uint64_t()) != kDigMagic) { c.stale = "its `.dig` member is not a digest record of this format"; return; }
    if (rd(r.size() - 8, uint64_t()) != chunk_sum(r.first(r.size() - 8)))
        invalid_metadata(c.path, "its `.dig` record does not match its checksum");
    for (size_t i = 8; i < 40; ++i) c.digest += std::format("{:02x}", r[i]);
    size_t p = 44;
    if (rd(40, uint32_t()) != have.size()) invalid_metadata(c.path, "a member is missing from it or not in its `.dig` record");
    for (auto& [k, b] : have) {
        const uint64_t n = p + 9 <= r.size() - 8 ? rd(p + 1, uint64_t()) : ~0ull, chunks = (n + kDigChunk - 1) / kDigChunk;
        if (n != b.size() || r[p] != k || chunks > (r.size() - 8 - p - 9) / 8)
            invalid_metadata(c.path, std::format("its `{}` member is not the one its `.dig` record describes", kCheckedKinds[k]));
        c.members.push_back({k, b, r.data() + p + 9, std::vector<bool>(chunks)});
        p += 9 + 8 * chunks;
    }
    if (p != r.size() - 8) invalid_metadata(c.path, "its `.dig` record is malformed");
}
static ArchiveCheck* check_of(const uint8_t* p) {
    auto& m = archive_checks();
    auto it = m.upper_bound(p);
    if (it == m.begin() || p >= std::prev(it)->first + std::prev(it)->second.size) return nullptr;
    --it;
    if (!it->second.loaded) load_record(it->second, it->first);
    return &it->second;
}
// The compile uses the archive at `path`: a stale one is refused now.
static void arm_archive(const std::string& path) {
    const ArchiveCheck* c = check_of(archive_image(path).bytes.data());
    if (c && !c->stale.empty()) invalid_metadata(path, c->stale);
}
// Checks the chunks of a mapped archive that `v` covers; false when `v` is in no archive image.
static bool check_view(std::span<const uint8_t> v) {
    ArchiveCheck* c = v.empty() ? nullptr : check_of(v.data());
    if (!c) return false;
    if (c->members.empty()) return true;
    for (auto& m : c->members) {
        if (v.data() < m.body.data() || v.data() + v.size() > m.body.data() + m.body.size()) continue;
        const size_t lo = size_t(v.data() - m.body.data()) / kDigChunk;
        const size_t hi = size_t(v.data() + v.size() - 1 - m.body.data()) / kDigChunk;
        for (size_t i = lo; i <= hi; ++i) {
            if (m.ok[i]) continue;
            uint64_t want;
            std::memcpy(&want, m.sums + 8 * i, 8);
            if (chunk_sum(m.body.subspan(i * kDigChunk, std::min(kDigChunk, m.body.size() - i * kDigChunk))) != want)
                invalid_metadata(c->path, std::format("its `{}` member does not match its `.dig` record", kCheckedKinds[m.kind]));
            m.ok[i] = true;
        }
        return true;
    }
    std::fprintf(stderr, "logosc: internal compiler error: a metadata view of %s is in none of its checked members\n",
                 c->path.c_str());
    std::abort();
}
// The members whose name ends with `member_suffix`, checked: a `.wr0` payload is checked
// where it is handed out (writ0_layout, archive_doc), every other member whole.
static std::vector<std::span<const uint8_t>>
ar_walk(std::span<const uint8_t> a, const std::string& member_suffix, const char* section) {
    auto r = ar_walk_raw(a, member_suffix, section);
    if (std::ranges::find(kCheckedKinds, member_suffix) == std::end(kCheckedKinds)) return r;
    const auto bodies = section ? ar_walk_raw(a, member_suffix, nullptr) : r;
    for (size_t i = 0; i < r.size(); ++i) {
        if (member_suffix != ".wr0") { check_view(bodies[i]); continue; }
        check_view({bodies[i].data(), r[i].data()});
        check_view({r[i].data() + r[i].size(), bodies[i].data() + bodies[i].size()});
    }
    return r;
}

// ADR 0046 D4 as amended by ADR 0049 R3 (P2): the metadata a dependent compiles
// against, as rustc's SVH. Each `.wr0` without its placement pads (they move with
// the member's offset in the file), then `.pkgi`, `.imp` and `.symx` (the exported
// symbols). Not the objects: a dependent reads none of their bytes.
struct MetadataMember { const char* suffix; const char* section; };
constexpr MetadataMember kMetadataMembers[] = {
    {".wr0", ".lwrit"}, {".pkgi", ".lpkgindex"}, {".imp", ".limports"}, {".symx", ".lsymx"}};

std::string archive_digest_record(std::span<const uint8_t> a) {
    const std::string d = archive_metadata_digest(a);
    if (d.size() != 32) return {};
    std::string r;
    auto put = [&](auto v) { r.append(reinterpret_cast<const char*>(&v), sizeof v); };
    put(kDigMagic);
    r += d;
    std::vector<std::pair<uint8_t, std::span<const uint8_t>>> ms;
    for (uint8_t k = 0; k < std::size(kCheckedKinds); ++k)
        for (auto b : ar_walk_raw(a, kCheckedKinds[k], nullptr)) ms.push_back({k, b});
    put(uint32_t(ms.size()));
    for (auto& [k, b] : ms) {
        put(k);
        put(uint64_t(b.size()));
        for (size_t o = 0; o < b.size(); o += kDigChunk) put(chunk_sum(b.subspan(o, std::min(kDigChunk, b.size() - o))));
    }
    put(chunk_sum({reinterpret_cast<const uint8_t*>(r.data()), r.size()}));
    return r;
}

bool same_checked_members(std::span<const uint8_t> a, std::span<const uint8_t> b) {
    for (const char* k : kCheckedKinds)
        if (!std::ranges::equal(ar_walk_raw(a, k, nullptr), ar_walk_raw(b, k, nullptr), std::ranges::equal)) return false;
    return true;
}

// ADR 0046 D4: a module name binds to the archive this compile loaded and its digest;
// a dependent's recorded digest is checked against it, as Rust's SVH (E0460).
namespace {
struct DepExpect { std::string dependent, dep, digest; };
std::unordered_map<std::string, std::pair<std::string, std::string>> g_dep_bound;   // module -> path, digest
std::vector<DepExpect> g_dep_pending;
void dep_check(const DepExpect& e, const std::pair<std::string, std::string>& b) {
    if (e.digest == b.second) return;
    auto d = g_dep_bound.find(e.dependent);
    const std::string who = d == g_dep_bound.end() ? "`" + e.dependent + "`" : d->second.first;
    std::fprintf(stderr, "error: %s was built against another version of `%s` than %s, the archive this compile "
                 "loaded (their digests differ); rebuild %s\n", who.c_str(), e.dep.c_str(), b.first.c_str(), who.c_str());
    std::exit(1);
}
}  // namespace
static std::set<std::string>& loaded_archives() {
    static std::set<std::string> s;
    return s;
}
static std::string canonical_path(const std::string& p) {
    std::error_code ec;
    auto c = std::filesystem::canonical(p, ec);
    return ec ? p : c.string();
}
void bind_archive_digest(const std::string& module, const std::string& path) {
    loaded_archives().insert(canonical_path(path));
    if (module.empty() || g_dep_bound.count(module)) return;
    arm_archive(path);
    const ArchiveCheck* c = check_of(archive_image(path).bytes.data());
    const auto& b = g_dep_bound[module] = {path, c ? c->digest : std::string()};
    for (auto& x : g_dep_pending) if (x.dep == module) dep_check(x, b);
    std::erase_if(g_dep_pending, [&](const DepExpect& x) { return x.dep == module; });
}
std::string bound_archive_digest(const std::string& module) {
    auto it = g_dep_bound.find(module);
    return it == g_dep_bound.end() ? std::string() : it->second.second;
}
void expect_archive_digest(const std::string& dependent, const std::string& dep, std::string_view digest) {
    DepExpect e{dependent, dep, std::string(digest)};
    if (auto it = g_dep_bound.find(dep); it != g_dep_bound.end()) dep_check(e, it->second);
    else g_dep_pending.push_back(std::move(e));
}

// The symbol index (`/` or `/SYM64/`, from `ar s`): the global and weak names
// the archive defines for the linker. `n` = 0 without an index.
namespace {
struct Armap {
    uint64_t n = 0, size = 0;
    std::string_view strs;   // n NUL-terminated names
};
Armap armap_of(std::span<const uint8_t> a, const std::string& path) {
    if (a.size() < 68 || std::memcmp(a.data(), "!<arch>\n", 8) != 0) return {};
    const char* h = reinterpret_cast<const char*>(a.data() + 8);
    const std::string_view name(h, 16);
    const size_t w = name.starts_with("/SYM64/") ? 8 : name.starts_with("/ ") ? 4 : 0;
    if (!w) return {};
    const size_t size = std::strtoull(std::string(h + 48, 10).c_str(), nullptr, 10);
    const uint8_t* p = a.data() + 68;
    const bool framed = h[58] == '`' && h[59] == '\n' && size <= a.size() - 68 && size >= w;
    uint64_t n = 0;
    for (size_t i = 0; framed && i < w; ++i) n = n << 8 | p[i];
    if (!framed || n > size / w - 1) {
        std::fprintf(stderr, "logosc: internal compiler error: the symbol index of %s is malformed\n", path.c_str());
        std::abort();
    }
    return {n, size, {reinterpret_cast<const char*>(p) + w * (n + 1), size - w * (n + 1)}};
}
template <class F> void each_armap_name(const Armap& m, F&& f) {
    std::string_view t = m.strs;
    for (uint64_t i = 0; i < m.n && !t.empty(); ++i) {
        const size_t z = std::min(t.find('\0'), t.size());
        f(t.substr(0, z), size_t(t.data() - m.strs.data()));
        t.remove_prefix(std::min(z + 1, t.size()));
    }
}

// ADR 0046 R2, ADR 0049 R3 (P1). The `.symx` member (section `.lsymx`): u64 magic,
// nslots (a power of two), n and the size of the names; then nslots slots {u32 hash
// high half, u32 name offset, ~0 = empty}, probed linearly; then the n names, sorted,
// each NUL-terminated. The names are the module's exported symbols, fixed before
// codegen, so a dependent needs no object or armap of this archive.
constexpr uint64_t kSymxMagic = 0x32584d59534cull;   // "LSYMX2"
constexpr uint32_t kSymxEmpty = ~0u;
struct InPlaceSymbols final : SymbolIndex {
    const uint8_t* slots = nullptr;
    uint64_t mask = 0, n = 0;
    std::string_view strs;
    bool has(std::string_view k, uint64_t h) const override {
        for (uint64_t i = h & mask;; i = (i + 1) & mask) {
            uint32_t tag, off;
            std::memcpy(&tag, slots + 8 * i, 4);
            std::memcpy(&off, slots + 8 * i + 4, 4);
            if (off == kSymxEmpty) return false;
            if (tag == uint32_t(h >> 32) && off + k.size() < strs.size() &&
                strs.compare(off, k.size(), k) == 0 && strs[off + k.size()] == '\0')
                return true;
        }
    }
    size_t size() const override { return n; }
};
// An archive `--emit-module` did not write (C runtime, foreign `ar`): its index hashed once.
struct HeapSymbols final : SymbolIndex {
    std::unordered_set<std::string_view> keys;
    bool has(std::string_view k, uint64_t) const override { return keys.count(k); }
    size_t size() const override { return keys.size(); }
};
// nullptr when `a` has no `.symx`; ICE when it is malformed.
std::unique_ptr<InPlaceSymbols> symx_of(std::span<const uint8_t> a, const std::string& path) {
    auto m = ar_walk(a, ".symx", ".lsymx");
    if (m.empty()) return nullptr;
    uint64_t hd[4] = {};
    if (m.size() == 1 && m[0].size() >= sizeof hd) std::memcpy(hd, m[0].data(), sizeof hd);
    const bool ok = m.size() == 1 && hd[0] == kSymxMagic && hd[1] && !(hd[1] & (hd[1] - 1)) && hd[1] > hd[2] &&
                    hd[1] < (uint64_t(1) << 40) && hd[3] < (uint64_t(1) << 40) &&
                    m[0].size() == sizeof hd + 8 * hd[1] + hd[3] && (hd[3] == 0 || m[0][m[0].size() - 1] == 0);
    if (!ok) {
        std::fprintf(stderr, "logosc: internal compiler error: the .symx member of %s is malformed; "
                     "rebuild the archive\n", path.c_str());
        std::abort();
    }
    auto x = std::make_unique<InPlaceSymbols>();
    x->slots = m[0].data() + sizeof hd;
    x->mask = hd[1] - 1;
    x->n = hd[2];
    x->strs = {reinterpret_cast<const char*>(x->slots + 8 * hd[1]), size_t(hd[3])};
    return x;
}
}  // namespace

const SymbolIndex* archive_symbol_index(const std::string& archive_path) {
    static std::map<std::string, std::unique_ptr<SymbolIndex>> cache;
    auto [it, fresh] = cache.try_emplace(archive_path);
    if (!fresh) return it->second.get();
    arm_archive(archive_path);
    const auto a = archive_image(archive_path).bytes;
    if (auto x = symx_of(a, archive_path)) return (it->second = std::move(x)).get();
    auto heap = std::make_unique<HeapSymbols>();
    each_armap_name(armap_of(a, archive_path), [&](std::string_view k, size_t) { heap->keys.insert(k); });
    return (it->second = std::move(heap)).get();
}

std::string build_symbol_index(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    uint64_t nslots = 1;
    while (nslots < 2 * names.size() + 1) nslots <<= 1;
    std::string strs;
    for (const auto& k : names) (strs += k) += '\0';
    std::string out(32 + 8 * nslots, '\0');
    const uint64_t hd[4] = {kSymxMagic, nslots, names.size(), strs.size()};
    std::memcpy(out.data(), hd, sizeof hd);
    char* slots = out.data() + 32;
    for (uint64_t i = 0; i < nslots; ++i) std::memcpy(slots + 8 * i + 4, &kSymxEmpty, 4);
    size_t off = 0;
    for (const auto& k : names) {
        const uint64_t h = symbol_hash(k);
        uint64_t i = h & (nslots - 1);
        for (uint32_t o; std::memcpy(&o, slots + 8 * i + 4, 4), o != kSymxEmpty;) i = (i + 1) & (nslots - 1);
        const uint32_t tag = uint32_t(h >> 32), o = uint32_t(off);
        std::memcpy(slots + 8 * i, &tag, 4);
        std::memcpy(slots + 8 * i + 4, &o, 4);
        off += k.size() + 1;
    }
    return out + strs;
}

std::vector<std::string> armap_names(std::span<const uint8_t> archive, const std::string& path) {
    std::vector<std::string> out;
    each_armap_name(armap_of(archive, path), [&](std::string_view k, size_t) { out.emplace_back(k); });
    return out;
}

bool symbol_index_answers(std::span<const uint8_t> archive, const std::string& path,
                          const std::vector<std::string>& names) {
    auto x = symx_of(archive, path);
    if (!x) return false;
    std::set<std::string_view> want(names.begin(), names.end());
    if (x->n != want.size()) return false;
    for (auto k : want) if (!x->has(k, symbol_hash(k))) return false;
    return true;
}

bool archive_in_dependency_graph(const std::string& archive_path, const std::string& stdlib_dir) {
    const std::string c = canonical_path(archive_path);
    if (loaded_archives().count(c)) return true;
    if (!stdlib_dir.empty() && std::filesystem::path(c).parent_path() == std::filesystem::path(canonical_path(stdlib_dir))) return true;
    return ar_walk(archive_image(archive_path).bytes, ".pkgi", nullptr).empty();   // a native archive
}

std::vector<std::string_view> archive_abi_members(const std::string& archive_path, const std::string& suffix) {
    std::vector<std::string_view> out;
    arm_archive(archive_path);
    for (auto m : ar_walk(archive_image(archive_path).bytes, suffix, ".labi"))
        out.emplace_back(reinterpret_cast<const char*>(m.data()), m.size());
    return out;
}

static std::vector<std::span<const uint8_t>>
ar_members(const std::string& archive_path, const std::string& member_suffix, const char* section) {
    return ar_walk(archive_image(archive_path).bytes, member_suffix, section);
}

int64_t archive_member_payload_offset(const std::string& archive_path, const std::string& member_suffix,
                                      const char* section) {
    std::error_code ec;
    std::vector<uint8_t> a(std::filesystem::file_size(archive_path, ec));
    if (ec || !std::ifstream(archive_path, std::ios::binary).read(reinterpret_cast<char*>(a.data()), std::streamsize(a.size())))
        return -1;
    auto m = ar_walk(a, member_suffix, section);
    return m.size() == 1 ? int64_t(m[0].data() - a.data()) : -1;
}

static const std::vector<std::span<const uint8_t>>&
ar_read_members(const std::string& archive_path, const std::string& member_suffix) {
    static std::map<std::pair<std::string, std::string>, std::vector<std::span<const uint8_t>>> cache;
    auto [it, fresh] = cache.try_emplace({archive_path, member_suffix});
    if (fresh) it->second = ar_members(archive_path, member_suffix, ".lwrit");
    return it->second;
}

// A Writ image of an archive member as a document: in place over the mapping
// (no copy; growth appends chunks), or a copy under LOGOS_ARCHIVE_MMAP=0 or
// when the producer did not place it (a member another tool archived).
// R0c: a Writ image handed out of an archive, checked, and 16-byte aligned when used in place.
static std::span<const uint8_t> writ_view(std::span<const uint8_t> img, const std::string& archive, bool placed) {
    check_view(img);
    if (archive_mmap_on() && placed && reinterpret_cast<uintptr_t>(img.data()) % 16 != 0)
        invalid_metadata(archive, "a Writ image in it is not 16-byte aligned in the file");
    return img;
}
static logos::expected<writ::WritCtr> archive_doc(std::span<const uint8_t> img, const std::string& archive,
                                                  writ::ArenaMode mode, bool placed) {
    writ_view(img, archive, placed);
    if (!archive_mmap_on() || !placed) return writ::WritCtr::from_bytes(img.data(), img.size(), mode);
    return writ::WritCtr::over_bytes(img.data(), img.size(), archive_image(archive).keep, mode);
}

constexpr uint64_t kWrit0Placed = 1ULL << 1;   // emit_module's module_flag::PLACED

// A `.writ0` member's layout, versions 2 to 5: views into the member. v5 pads
// each AST image and the LIR blob (u32 count, zero bytes) to 16 bytes of the
// archive file, so a mapped image is used in place.
struct Writ0Layout {
    struct File { std::string_view path, pkg; std::span<const uint8_t> ast; };
    uint32_t version = 0;
    std::vector<File> files;
    std::span<const uint8_t> exports, lir, sema, sema_lir;
    std::vector<std::span<const uint8_t>> pads;   // each placement pad: its u32 count and zero bytes
    bool has_exports = false, has_lir = false, has_flags = false;
    uint64_t flags = 0;
    const char* error = nullptr;   // malformed (null with version 0: not a .writ0)
};
static Writ0Layout writ0_layout_raw(std::span<const uint8_t> data) {
    Writ0Layout l;
    const uint8_t* p = data.data();
    const uint8_t* end = p + data.size();
    if (data.size() < 16 || std::memcmp(p, "WRITAST0", 8) != 0) { l.error = "bad .writ0 magic"; return l; }
    l.version = read_le_u32(p + 8);
    const uint32_t n = read_le_u32(p + 12);
    if (l.version < 2 || l.version > 5) { l.error = "unsupported .writ0 version (want 2 to 5)"; return l; }
    p += 16;
    auto u32 = [&](uint32_t& v) { if (end - p < 4) return false; v = read_le_u32(p); p += 4; return true; };
    auto u64 = [&](uint64_t& v) { if (end - p < 8) return false; v = read_le_u64(p); p += 8; return true; };
    auto bytes = [&](uint64_t len, std::span<const uint8_t>& out) {
        if (len > uint64_t(end - p)) return false;
        out = {p, size_t(len)};
        p += len;
        return true;
    };
    auto pad = [&] {
        uint32_t k = 0;
        if (l.version < 5) return true;
        const uint8_t* at = p;
        if (!u32(k) || k > uint32_t(end - p)) return false;
        p += k;
        l.pads.push_back({at, size_t(p - at)});
        return true;
    };
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t len = 0;
        uint64_t alen = 0;
        std::span<const uint8_t> path, pkg, ast;
        if (!u32(len) || !bytes(len, path) || !u32(len) || !bytes(len, pkg) || !u64(alen) || !pad() ||
            !bytes(alen, ast)) {
            l.error = ".writ0 file table truncated";
            return l;
        }
        l.files.push_back({{reinterpret_cast<const char*>(path.data()), path.size()},
                           {reinterpret_cast<const char*>(pkg.data()), pkg.size()}, ast});
    }
    uint64_t len = 0;
    if (l.version < 3 || p == end) return l;
    if (!u64(len) || !bytes(len, l.exports)) { l.error = ".writ0 truncated exports"; return l; }
    l.has_exports = len != 0;
    if (p == end) return l;
    if (!u64(len) || !pad() || !bytes(len, l.lir)) { l.error = ".writ0 truncated lir_blob"; return l; }
    l.has_lir = len != 0;
    if (p == end) return l;
    if (!u64(l.flags)) { l.error = ".writ0 truncated module flags"; return l; }
    l.has_flags = true;
    if (p == end) return l;
    if (!u64(len) || !bytes(len, l.sema)) { l.error = ".writ0 truncated sema section"; return l; }
    if (l.version >= 5 && (!u64(len) || !pad() || !bytes(len, l.sema_lir))) l.error = ".writ0 truncated sema LIR";
    return l;
}

std::string archive_metadata_digest(std::span<const uint8_t> a) {
    std::string cat;
    auto add = [&](std::string_view m) {
        auto h = sha256(m);
        cat.append(reinterpret_cast<const char*>(h.data()), h.size());
    };
    auto view = [](std::span<const uint8_t> m) { return std::string_view(reinterpret_cast<const char*>(m.data()), m.size()); };
    size_t wr0 = 0;
    for (auto& em : kMetadataMembers) {
        auto ms = ar_walk_raw(a, em.suffix, em.section);
        if (&em == kMetadataMembers) wr0 = ms.size();
        else if (ms.size() > 1) return {};
        for (auto m : ms) {
            if (&em != kMetadataMembers) { add(view(m)); continue; }
            const Writ0Layout l = writ0_layout_raw(m);
            if (l.error) return {};
            std::string unpadded;
            const uint8_t* at = m.data();
            for (auto pad : l.pads) unpadded.append(reinterpret_cast<const char*>(at), size_t(pad.data() - at)), at = pad.data() + pad.size();
            unpadded.append(reinterpret_cast<const char*>(at), size_t(m.data() + m.size() - at));
            add(unpadded);
        }
    }
    if (!wr0) return {};
    auto d = sha256(cat);
    return {reinterpret_cast<const char*>(d.data()), d.size()};
}
// R0c: the bytes the layout parses (all but the images it slices), checked once per image.
static Writ0Layout writ0_layout(std::span<const uint8_t> data) {
    static std::set<const uint8_t*> checked;
    Writ0Layout l = writ0_layout_raw(data);
    if (data.empty() || !check_of(data.data()) || !checked.insert(data.data()).second) return l;
    std::vector<std::span<const uint8_t>> cut{l.exports, l.lir, l.sema, l.sema_lir};
    for (auto& f : l.files) cut.push_back(f.ast);
    std::ranges::sort(cut, {}, [](auto s) { return s.data(); });
    const uint8_t* at = data.data();
    for (auto s : l.error ? std::vector<std::span<const uint8_t>>{} : cut)
        if (!s.empty()) check_view({at, s.data()}), at = s.data() + s.size();
    check_view({at, data.data() + data.size()});
    return l;
}

// ADR 0045 R4c: the sema section after the module flags; empty when absent.
static std::string_view writ0_sema_section(std::span<const uint8_t> data) {
    Writ0Layout l = writ0_layout(data);
    if (l.error || l.version < 4) return {};
    check_view(l.sema);
    return {reinterpret_cast<const char*>(l.sema.data()), l.sema.size()};
}

// Parse a .writ0 blob and return decoded ParsedModules.
// `lazy` (v4 only): a file's AST is left null and its image recorded there,
// decoded when the file is selected.
static std::vector<ParsedModule> parse_writ0(std::span<const uint8_t> data,
                                                const std::string& archive_path,
                                                std::vector<std::span<const uint8_t>>* lazy = nullptr) {
    Writ0Layout l = writ0_layout(data);
    if (l.error) {
        std::fprintf(stderr, "module_loader: %s: %s\n", archive_path.c_str(), l.error);
        return {};
    }
    std::vector<ParsedModule> result;
    for (auto& f : l.files) {
        if (lazy && l.version >= 4) {
            lazy->push_back(f.ast);
            result.push_back({std::string(f.path), std::string(f.pkg), writ::Writ{}, false, {}, {}});
            continue;
        }
        // v4: an arena image, copied into a never-move arena (HIR stamps grow it).
        check_view(f.ast);
        auto decoded = l.version >= 4
            ? writ::WritCtr::from_bytes(f.ast.data(), f.ast.size(), writ::ArenaMode::MultiChunk)
            : writ::binary_decode(f.ast.data(), f.ast.size());
        if (!decoded) {
            std::fprintf(stderr, "module_loader: binary_decode failed for %s in %s\n",
                         std::string(f.path).c_str(), archive_path.c_str());
            return {};
        }
        result.push_back({std::string(f.path), std::string(f.pkg), std::move(*decoded), false, {}, {}});
    }
    constexpr uint64_t LAZY_BIT = 1ULL << 0;
    if (l.has_flags && (l.flags & LAZY_BIT))
        for (auto& m : result) m.is_lazy = true;
    return result;
}

// M3 step 2 reader: decode the v3 exports trailer into a StdlibExports value.
// Returns `{present=false}` for v2 archives or when the trailer is zero-
// length. Returns `{present=true, value=…}` on success. Returns nullopt on
// a malformed trailer; the caller should treat that as fatal. Reads the
// outer file table just to advance past it — no AST decode needed.
StdlibExportsOpt extract_writ0_exports(std::span<const uint8_t> data,
                                         const std::string& archive_path) {
    StdlibExportsOpt r;
    Writ0Layout l = writ0_layout(data);
    if (l.error || !l.has_exports) {
        if (l.error && l.version)
            std::fprintf(stderr, "module_loader: %s: %s\n", archive_path.c_str(), l.error);
        return r;
    }
    check_view(l.exports);
    const uint8_t* p = l.exports.data();
    const uint64_t exports_len = l.exports.size();
    const uint8_t* tp = p;
    const uint8_t* tend = p + exports_len;
    auto need = [&](size_t n) { return tp + n <= tend; };
    auto rd_u16 = [&]() -> uint16_t {
        uint16_t v = static_cast<uint16_t>(tp[0]) | (static_cast<uint16_t>(tp[1]) << 8);
        tp += 2;
        return v;
    };
    auto rd_u32 = [&]() -> uint32_t { uint32_t v = read_le_u32(tp); tp += 4; return v; };
    auto rd_str = [&](std::string& out) -> bool {
        if (!need(4)) return false;
        uint32_t n = rd_u32();
        if (!need(n)) return false;
        out.assign(reinterpret_cast<const char*>(tp), n);
        tp += n;
        return true;
    };
    if (!need(4)) {
        std::fprintf(stderr, "module_loader: %s: exports trailer header truncated\n",
                     archive_path.c_str());
        return r;
    }
    uint16_t trailer_version = rd_u16();
    (void) rd_u16();  // reserved
    if (trailer_version < 1) {
        // Unknown / pre-v1 — treat as absent.
        return r;
    }
    auto rd_vec_pp = [&](std::vector<std::pair<std::string, std::string>>& v) -> bool {
        if (!need(4)) return false;
        uint32_t n = rd_u32();
        v.reserve(n);
        for (uint32_t i = 0; i < n; ++i) {
            std::string pkg, name;
            if (!rd_str(pkg)) return false;
            if (!rd_str(name)) return false;
            v.emplace_back(std::move(pkg), std::move(name));
        }
        return true;
    };
    auto rd_vec_s = [&](std::vector<std::string>& v) -> bool {
        if (!need(4)) return false;
        uint32_t n = rd_u32();
        v.reserve(n);
        for (uint32_t i = 0; i < n; ++i) {
            std::string s;
            if (!rd_str(s)) return false;
            v.push_back(std::move(s));
        }
        return true;
    };
    // v1 fields (always present from trailer_version >= 1)
    if (!rd_vec_pp(r.value.struct_templates) ||
        !rd_vec_pp(r.value.enum_templates)   ||
        !rd_vec_s(r.value.fn_templates))
    {
        std::fprintf(stderr, "module_loader: %s: exports trailer v1 payload malformed\n",
                     archive_path.c_str());
        r.value = {};
        return r;
    }
    // v2 additions: blanket + concrete impl catalog
    if (trailer_version >= 2) {
        if (!need(4)) {
            std::fprintf(stderr, "module_loader: %s: exports trailer v2 truncated at blanket_impls\n",
                         archive_path.c_str());
            r.value = {};
            return r;
        }
        uint32_t nb = rd_u32();
        r.value.blanket_impls.reserve(nb);
        for (uint32_t i = 0; i < nb; ++i) {
            StdlibExports::BlanketImpl bi;
            if (!rd_str(bi.trait_name) || !rd_str(bi.bound_trait) || !need(4)) {
                std::fprintf(stderr, "module_loader: %s: blanket_impls[%u] truncated\n",
                             archive_path.c_str(), i);
                r.value = {};
                return r;
            }
            uint32_t ne = rd_u32();
            bi.extra_bounds.reserve(ne);
            for (uint32_t j = 0; j < ne; ++j) {
                std::string b;
                if (!rd_str(b)) {
                    std::fprintf(stderr, "module_loader: %s: blanket_impls[%u].extra[%u] truncated\n",
                                 archive_path.c_str(), i, j);
                    r.value = {};
                    return r;
                }
                bi.extra_bounds.push_back(std::move(b));
            }
            r.value.blanket_impls.push_back(std::move(bi));
        }
        if (!need(4)) {
            std::fprintf(stderr, "module_loader: %s: exports trailer v2 truncated at concrete_impls\n",
                         archive_path.c_str());
            r.value = {};
            return r;
        }
        uint32_t nc = rd_u32();
        r.value.concrete_impls.reserve(nc);
        for (uint32_t i = 0; i < nc; ++i) {
            StdlibExports::ConcreteImpl ci;
            if (!rd_str(ci.trait_name) || !rd_str(ci.target_type)) {
                std::fprintf(stderr, "module_loader: %s: concrete_impls[%u] truncated\n",
                             archive_path.c_str(), i);
                r.value = {};
                return r;
            }
            r.value.concrete_impls.push_back(std::move(ci));
        }
    }
    // v3 additions (G156-1): all-nominal-decls for the ambiguity universe.
    if (trailer_version >= 3) {
        if (!rd_vec_pp(r.value.all_struct_decls) ||
            !rd_vec_pp(r.value.all_enum_decls))
        {
            std::fprintf(stderr, "module_loader: %s: exports trailer v3 all-decls malformed\n",
                         archive_path.c_str());
            r.value = {};
            return r;
        }
    }
    // trailer_version > 3: future fields ignored (outer length prefix bounds
    // the scan, so unknown bytes after our last-known field are harmless).
    r.present = true;
    return r;
}

// M4 step 1 reader: decode the optional LIR blob section that follows the
// exports trailer in a .writ0 v3 archive. Walks the file table + exports
// trailer just to advance past them — no AST decode needed.
LirBlobOpt extract_writ0_lir_blob(std::span<const uint8_t> data,
                                     const std::string& archive_path) {
    LirBlobOpt r;
    Writ0Layout l = writ0_layout(data);
    if (l.error && l.version)
        std::fprintf(stderr, "module_loader: %s: %s\n", archive_path.c_str(), l.error);
    if (l.error || !l.has_lir) return r;
    r.bytes = l.lir;
    r.present = true;
    return r;
}

// M3 step 3: union exports trailers from a set of archives. Same archive
// scan path as load_modules uses (ar_read_members), but
// only the trailer is decoded — no AST work.
StdlibExports load_archive_exports(const std::vector<std::string>& archive_paths) {
    StdlibExports merged;
    for (const auto& archive_path : archive_paths) {
        arm_archive(archive_path);
        const auto& members = ar_read_members(archive_path, ".wr0");
        for (auto& m : members) {
            auto opt = extract_writ0_exports(m, archive_path);
            if (!opt.present) continue;
            // Append; dedup is deferred — mono can build a set if needed.
            // Duplicates are rare in practice (a name in two archives
            // would already be a multiply-defined linker symbol).
            merged.struct_templates.insert(merged.struct_templates.end(),
                std::make_move_iterator(opt.value.struct_templates.begin()),
                std::make_move_iterator(opt.value.struct_templates.end()));
            merged.enum_templates.insert(merged.enum_templates.end(),
                std::make_move_iterator(opt.value.enum_templates.begin()),
                std::make_move_iterator(opt.value.enum_templates.end()));
            merged.fn_templates.insert(merged.fn_templates.end(),
                std::make_move_iterator(opt.value.fn_templates.begin()),
                std::make_move_iterator(opt.value.fn_templates.end()));
            merged.blanket_impls.insert(merged.blanket_impls.end(),
                std::make_move_iterator(opt.value.blanket_impls.begin()),
                std::make_move_iterator(opt.value.blanket_impls.end()));
            merged.concrete_impls.insert(merged.concrete_impls.end(),
                std::make_move_iterator(opt.value.concrete_impls.begin()),
                std::make_move_iterator(opt.value.concrete_impls.end()));
            // G156-1 (v3): all-nominal-decls for the ambiguity universe.
            merged.all_struct_decls.insert(merged.all_struct_decls.end(),
                std::make_move_iterator(opt.value.all_struct_decls.begin()),
                std::make_move_iterator(opt.value.all_struct_decls.end()));
            merged.all_enum_decls.insert(merged.all_enum_decls.end(),
                std::make_move_iterator(opt.value.all_enum_decls.begin()),
                std::make_move_iterator(opt.value.all_enum_decls.end()));
        }
    }
    return merged;
}

// ---------------------------------------------------------------------------
// Binary package index: package_name → archive_path
// ---------------------------------------------------------------------------
//
// We scan each lib*.a for a .writ0 member, peek at the stored file paths,
// extract their `package` declarations (via cheap text scan of the stored paths),
// and build a map from every package provided by the archive to its path.
//
// This is done once at startup; the cost is O(#archives × #files_per_archive).
// For a typical stdlib with 50 files it's negligible.
// ---------------------------------------------------------------------------

// Scan a v2 or v3 .writ0 blob to extract the list of package names it
// contains. Both versions store pkg_len+pkg explicitly — no AST decode
// needed. The file table has the same layout in both; v3 only adds a
// trailing exports section that this scan ignores.
static std::vector<std::string>
writ0_packages(std::span<const uint8_t> data) {
    std::vector<std::string> pkgs;
    std::unordered_set<std::string> seen;
    for (auto& f : writ0_layout(data).files)
        if (!f.pkg.empty() && seen.insert(std::string(f.pkg)).second) pkgs.emplace_back(f.pkg);
    return pkgs;
}

// Parse a `.pkgi` text member: one package per line, comments (# …) skipped.
// A leading `@module <name> <id>` header line (emit_module, one module per
// archive) is parsed into out_module_name/out_module_id and kept OUT of the
// package list. Any other `@`-line is an unknown directive, skipped for
// forward-compat.
static std::vector<std::string>
parse_pkgi_member(std::span<const uint8_t> data,
                  std::string* out_module_name = nullptr,
                  std::string* out_module_id   = nullptr,
                  std::string* out_abi_version = nullptr,
                  std::string* out_prelude     = nullptr,
                  std::string* out_group       = nullptr,
                  bool*        out_global_alloc = nullptr) {
    std::vector<std::string> out;
    std::string line;
    auto handle = [&](std::string& ln) {
        if (ln.empty() || ln[0] == '#') return;
        if (ln.rfind("@module ", 0) == 0) {
            std::istringstream iss(ln.substr(8));
            std::string nm, id;
            iss >> nm >> id;
            if (out_module_name) *out_module_name = nm;
            if (out_module_id)   *out_module_id   = id;
            return;
        }
        if (ln.rfind("@prelude ", 0) == 0) {   // the prelude its files were resolved in
            if (out_prelude) *out_prelude = ln.substr(9);
            return;
        }
        if (ln.rfind("@group ", 0) == 0) {   // ADR 0050 D4
            if (out_group) *out_group = ln.substr(7);
            return;
        }
        if (ln == "@global_allocator") {   // ADR 0056 D3: the archive defines one
            if (out_global_alloc) *out_global_alloc = true;
            return;
        }
        if (ln.rfind("@abi ", 0) == 0) {   // builder's version stamp
            if (out_abi_version) *out_abi_version = ln.substr(5);
            return;
        }
        if (ln[0] == '@') return;   // unknown directive — forward-compat skip
        out.push_back(std::move(ln));
    };
    for (uint8_t b : data) {
        if (b == '\n') { handle(line); line.clear(); }
        else line += (char)b;
    }
    handle(line);
    return out;
}

// Runtime ABI reuse check: may THIS compiler use a binary library built by
// `lib_ver`? One-directional compat — a newer minor reads libraries built by
// older minors of the SAME major (a major bump is a new language). Pre-release
// (`-pre`) / snapshot (`+meta`) builds carry NO ABI guarantee → require an EXACT
// version match, else just warn. Returns 0 OK / 1 warned / 2 incompatible
// (caller should not use the archive). Disable with LOGOS_NO_ABI_CHECK=1.
static std::unordered_map<std::string, std::string>& stale_archives() {
    static std::unordered_map<std::string, std::string> m;
    return m;
}
static int check_abi_reuse(std::string_view lib_ver, const std::string& archive) {
    if (std::getenv("LOGOS_NO_ABI_CHECK")) return 0;
    if (lib_ver.empty()) return 0;              // legacy archive (no stamp) — don't enforce
    const std::string self = logos::compiler::logos_version_full();
    if (lib_ver == self) return 0;              // identical build — always fine
    auto parse = [](std::string_view v, int& maj, int& min, bool& stable) {
        stable = v.find('-') == std::string_view::npos && v.find('+') == std::string_view::npos;
        size_t i = 0;
        auto num = [&](int& o){ o = 0; while (i < v.size() && v[i] >= '0' && v[i] <= '9') o = o*10 + (v[i++]-'0'); };
        num(maj); min = 0; if (i < v.size() && v[i] == '.') { ++i; num(min); }
    };
    int lmaj, lmin, cmaj, cmin; bool lstable, cstable;
    parse(lib_ver, lmaj, lmin, lstable);
    parse(self, cmaj, cmin, cstable);
    const std::string lv(lib_ver);
    if (lmaj != cmaj) {
        std::fprintf(stderr, "logosc: error: %s was built with logos %s — incompatible "
            "language major (this compiler is %s); they cannot be mixed\n",
            archive.c_str(), lv.c_str(), self.c_str());
        return 2;
    }
    if (lstable && cstable) {
        if (lmin > cmin) {
            std::fprintf(stderr, "logosc: error: %s was built with logos %s (newer ABI); "
                "this compiler is %s — upgrade the compiler or rebuild the library\n",
                archive.c_str(), lv.c_str(), self.c_str());
            return 2;
        }
        return 0;                                // older-or-equal minor → readable
    }
    // Warned when the archive is read, not when the search path is indexed.
    stale_archives()[archive] = std::format("logosc: warning: {} was built with logos {} but this compiler is "
        "{} — pre-release/snapshot builds offer no ABI guarantee; result may be unstable\n",
        archive, lv, self);
    return 1;
}
static void archive_read(const std::string& archive) {
    arm_archive(archive);
    auto it = stale_archives().find(archive);
    if (it == stale_archives().end() || it->second.empty()) return;
    std::fputs(it->second.c_str(), stderr);
    it->second.clear();
}

std::string find_library_file(const std::string& file_name, const std::vector<std::string>& dirs) {
    for (const auto& dir : dirs) {
        std::error_code ec;
        const auto p = fs::path(dir) / file_name;
        if (fs::is_regular_file(p, ec)) return fs::weakly_canonical(p, ec).string();
    }
    return {};
}

std::vector<std::string> tier_libraries(const std::string& tier) {
    std::vector<std::string> out{"logos-lang"};
    if (tier != "lang") out.push_back("logos-mem");
    if (tier != "lang" && tier != "mem") out.push_back("logos-lcm");
    if (tier.empty() || tier == "std") out.push_back("logos-std");
    return out;
}

static std::vector<std::pair<std::string, std::string>>& extern_libraries() {
    static std::vector<std::pair<std::string, std::string>> v;
    return v;
}
void set_extern_libraries(std::vector<std::pair<std::string, std::string>> externs) {
    extern_libraries() = std::move(externs);
}
std::string find_library(const std::string& name, const std::vector<std::string>& dirs) {
    for (const auto& [n, path] : extern_libraries()) {
        std::error_code ec;
        if (n == name && !path.ends_with(".group")) return fs::weakly_canonical(path, ec).string();
    }
    return find_library_file("lib" + name + ".a", dirs);
}

// ADR 0050 D3: a group file (`--extern NAME=<f>.group`, else `<dirs>/NAME.group`)
// enumerates its members; each is found as a module, else in the group file's dir.
std::vector<std::pair<std::string, std::string>>
resolve_library(const std::string& name, const std::vector<std::string>& dirs) {
    std::string gf;
    for (const auto& [n, path] : extern_libraries())
        if (n == name && path.ends_with(".group")) gf = path;
    if (gf.empty()) gf = find_library_file(name + ".group", dirs);
    if (gf.empty()) return {{name, find_library(name, dirs)}};
    std::vector<std::string> in = dirs;
    in.push_back(fs::path(gf).parent_path().string());
    std::vector<std::pair<std::string, std::string>> out;
    std::ifstream f(gf);
    for (std::string ln; std::getline(f, ln);)
        if (ln.starts_with("member ")) {
            std::string m = ln.substr(7);
            while (!m.empty() && std::isspace(static_cast<unsigned char>(m.back()))) m.pop_back();
            out.emplace_back(m, find_library(m, in));
        }
    return out;
}

std::string archive_group(const std::string& archive_path) {
    std::string group;
    for (auto& m : ar_members(archive_path, ".pkgi", ".lpkgindex"))
        parse_pkgi_member(unwrap_elf_section(m, ".lpkgindex"), nullptr, nullptr, nullptr, nullptr, &group);
    return group;
}

static std::vector<std::string>& archive_population();
// ADR 0056 D3: one `#[global_allocator]` in the archives this compile loaded and its own sources;
// rustc's text for a second, "" if there is none.
std::string global_allocator_conflict() {
    std::vector<std::string> owners;
    for (const auto& a : archive_population()) {
        bool g = false;
        for (auto& m : ar_members(a, ".pkgi", ".lpkgindex"))
            parse_pkgi_member(unwrap_elf_section(m, ".lpkgindex"), nullptr, nullptr, nullptr, nullptr, nullptr, &g);
        if (g) owners.push_back(archive_module_name(a));
    }
    if (parsed_global_allocator() && !owners.empty())
        return "the `#[global_allocator]` in this crate conflicts with global allocator in: " + owners[0];
    if (owners.size() > 1)
        return "the `#[global_allocator]` in " + owners[0] + " conflicts with global allocator in: " + owners[1];
    return {};
}

// An import table names an archive by its file name: an --extern path of that
// name, else lib<X>.a found as module X, else the file name in the dirs.
static std::string find_imported_library(const std::string& f, const std::vector<std::string>& dirs) {
    for (const auto& [n, path] : extern_libraries()) {
        std::error_code ec;
        if (fs::path(path).filename() == f) return fs::weakly_canonical(path, ec).string();
    }
    if (f.size() > 5 && f.starts_with("lib") && f.ends_with(".a")) return find_library(f.substr(3, f.size() - 5), dirs);
    return find_library_file(f, dirs);
}

static std::vector<std::string>& archive_population() {
    static std::vector<std::string> v;
    return v;
}
const std::vector<std::string>& loaded_archive_population() { return archive_population(); }

// ADR 0046 R4: `seeds` and, transitively, each archive named by an import table
// (`.imp`) of one already in, found by its file name in `lib_dirs`. Nothing else
// in a -L directory is opened, so an unrelated or half-written archive there is
// never read. An import found nowhere is left to the use that needs it.
static std::vector<std::string> archive_closure(const std::vector<std::string>& seeds,
                                                const std::vector<std::string>& lib_dirs) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    auto add = [&](const std::string& a) { if (!a.empty() && seen.insert(a).second) out.push_back(a); };
    for (const auto& f : seeds) {
        std::error_code ec;
        if (fs::is_regular_file(f, ec)) add(fs::weakly_canonical(f, ec).string());
    }
    for (size_t i = 0; i < out.size(); ++i)
        for (auto& im : ar_read_members(out[i], ".imp")) {
            auto blob = unwrap_elf_section(im, ".limports");
            if (auto entries = writ::read_import_table_blob(blob.data(), blob.size()))
                for (const auto& e : *entries) add(find_imported_library(e.file_name, lib_dirs));
        }
    return out;
}

// Index the given archives. Returns map: package_name → archive_path.
// Each archive may provide multiple packages (e.g. libstdlib.a provides std.*, writ.*, etc.)
//
// Fast path: each emit_module-built archive embeds a `.pkgi` member with
// the package list as ASCII text. ar_members pulls it out
// with only a header walk + small member read — no 30MB memcpy of the
// .wr0 blob. Legacy archives without `.pkgi` fall through to scanning
// the .wr0 directly (slow but correct).
static std::unordered_map<std::string, std::string>
build_binary_index(const std::vector<std::string>& archives,
                   std::unordered_map<std::string, std::string>* module_archives = nullptr) {
    auto t0 = std::chrono::steady_clock::now();
    std::unordered_map<std::string, std::string> idx;
    size_t bytes_read = 0;
    size_t archives_seen = 0;
    size_t pkgi_hits = 0;
    for (const auto& archive : archives) {
        ++archives_seen;
        // Fast path: streaming-read .pkgi members from the archive.
        auto pkgi_members = ar_members(archive, ".pkgi", ".lpkgindex");
        if (!pkgi_members.empty()) {
            ++pkgi_hits;
            for (auto& m : pkgi_members) {
                bytes_read += m.size();
                auto unwrapped = unwrap_elf_section(m, ".lpkgindex");
                std::string mod_name, abi_ver;  // §B-coex name + ABI stamp
                auto pkgs = parse_pkgi_member(unwrapped, &mod_name, nullptr, &abi_ver);
                // Runtime reuse check: skip indexing an ABI-incompatible
                // archive so its packages aren't used (error already printed).
                if (check_abi_reuse(abi_ver, archive) == 2) continue;
                for (auto& pkg : pkgs)
                    if (!idx.count(pkg)) idx[pkg] = archive;
                if (module_archives && !mod_name.empty())
                    module_archives->emplace(mod_name, archive);
            }
            continue;
        }
        // Fallback: legacy archive without .pkgi — scan .wr0 the slow way.
        const auto& members = ar_read_members(archive, ".wr0");
        for (auto& member : members) {
            bytes_read += member.size();
            for (auto& pkg : writ0_packages(member))
                if (!idx.count(pkg)) idx[pkg] = archive;
        }
    }
    if (std::getenv("LOGOS_TIME_INDEX") != nullptr) {
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr,
            "build_binary_index: %zu archives (%zu pkgi-hits), %zu pkgs, %zu bytes, %lldus\n",
            archives_seen, pkgi_hits, idx.size(), bytes_read, (long long)us);
    }
    return idx;
}

std::string archive_module_name(const std::string& archive_path) {
    for (auto& m : ar_members(archive_path, ".pkgi", ".lpkgindex")) {
        std::string name;
        parse_pkgi_member(unwrap_elf_section(m, ".lpkgindex"), &name);
        if (!name.empty()) return name;
    }
    return {};
}

// Writer-side read-back (declared in module_loader.hpp). Deliberately routed
// through the same ar_members + unwrap_elf_section +
// parse_pkgi_member chain that build_binary_index above uses, so what the
// writer verifies is literally what a consumer will later see.
std::vector<std::vector<std::string>>
archive_advertised_packages(const std::string& archive_path) {
    std::vector<std::vector<std::string>> out;
    for (auto& m : ar_members(archive_path, ".pkgi", ".lpkgindex")) {
        auto unwrapped = unwrap_elf_section(m, ".lpkgindex");
        out.push_back(parse_pkgi_member(unwrapped));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Package → list of .logos file paths (canonical).
// ---------------------------------------------------------------------------
using PackageIndex = std::unordered_map<std::string, std::vector<std::string>>;

// Walk all search paths recursively, collecting every .logos file and
// bucketing by its declared `package` name. Files without a package
// declaration are skipped (not reachable via `use`).
//
// abs_excludes: absolute path prefixes that filter the walk — any
// discovered file whose canonical path starts with one of these
// prefixes is dropped from the index, so a `use foo.bar;` resolving
// to such a file falls back to the binary index (and ultimately to
// the "package not found" diagnostic if nothing supplies it). This
// is the loader-side mirror of the manifest `exclude` directive
// (see emit_module.cpp): when the monolith excludes `lang/` etc.,
// dependants must satisfy those imports via binary archives, not
// by re-absorbing the excluded sub-tree.
static PackageIndex build_package_index(
    const std::vector<std::string>& search_paths,
    const std::vector<std::string>& abs_excludes = {})
{
    PackageIndex idx;
    std::unordered_set<std::string> seen;
    auto excluded = [&](const std::string& path) {
        for (auto& p : abs_excludes)
            if (path.compare(0, p.size(), p) == 0) return true;
        return false;
    };
    for (const auto& dir : search_paths) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(
                 dir, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator();
             it.increment(ec))
        {
            if (!it->is_regular_file(ec)) continue;
            if (it->path().extension() != ".logos") continue;
            auto canonical = fs::weakly_canonical(it->path(), ec).string();
            if (ec) continue;
            if (excluded(canonical)) continue;
            if (!seen.insert(canonical).second) continue;
            auto pkg = scan_package_decl(canonical);
            if (pkg.empty()) continue;
            idx[pkg].push_back(canonical);
        }
    }
    // Stable order for reproducible diagnostics and deterministic AST sequence.
    for (auto& [_, paths] : idx) std::sort(paths.begin(), paths.end());
    return idx;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

// Every parser run, and the distinct files they parsed.
static size_t g_parses = 0;
static std::unordered_set<std::string>& parsed_files() {
    static std::unordered_set<std::string> s;
    return s;
}
SourceParseCount source_parse_count() { return {parsed_files().size(), g_parses}; }

std::vector<ParsedModule> load_modules(
    const std::string& root_path,
    const std::vector<std::string>& source_dirs,
    const std::vector<std::string>& lib_dirs,
    bool* out_had_error,
    const std::vector<std::string>& archive_files,
    std::string_view implicit_prelude,
    const std::vector<std::string>& abs_excludes) noexcept
{
    return load_modules(std::vector<std::string>{root_path}, source_dirs, lib_dirs, out_had_error,
                        archive_files, implicit_prelude, abs_excludes);
}

std::vector<ParsedModule> load_modules(
    const std::vector<std::string>& roots,
    const std::vector<std::string>& source_dirs,
    const std::vector<std::string>& lib_dirs,
    bool* out_had_error,
    const std::vector<std::string>& archive_files,
    std::string_view implicit_prelude,
    const std::vector<std::string>& abs_excludes) noexcept
{
    const bool trace = std::getenv("LOGOS_TRACE_PHASES") != nullptr;
    bool had_error = false;

    PackageIndex index = build_package_index(source_dirs, abs_excludes);
    for (const auto& f : archive_files) {
        std::error_code ec;
        if (fs::is_regular_file(f, ec)) continue;
        std::fprintf(stderr, "module_loader: -l '%s' is not a file\n", f.c_str());
        had_error = true;
    }
    archive_population() = archive_closure(archive_files, lib_dirs);
    // §B-coex: module canonical-NAME → archive, for `use pkg from <module>;`.
    std::unordered_map<std::string, std::string> module_archives;
    auto binary_index  = build_binary_index(archive_population(), &module_archives);

    if (trace) {
        size_t total_files = 0;
        for (auto& [_, v] : index) total_files += v.size();
        std::fprintf(stderr, "module_loader: indexed %zu text pkg(s), %zu file(s); %zu binary module(s)\n",
                     index.size(), total_files, binary_index.size());
    }

    // Per root: the traversal's output and visited sets. Shared: the indexes,
    // the parsed files and the decoded archives.
    std::vector<ParsedModule> modules;
    std::unordered_set<std::string> visited_packages;
    std::unordered_set<std::string> visited_files;
    std::unordered_map<std::string, std::pair<writ::Writ, std::vector<UseRef>>> parsed;
    std::unordered_set<std::string> empty_units;   // files with no token: loaded, nothing to add

    // Cache: binary module name → decoded ParsedModules (loaded lazily once per archive).
    std::unordered_map<std::string, std::vector<ParsedModule>> binary_cache;
    std::unordered_map<std::string, std::vector<std::span<const uint8_t>>> binary_images;
    std::unordered_map<std::string, std::vector<bool>> binary_placed;   // per image: PLACED by its producer
    std::unordered_map<std::string, std::vector<std::shared_ptr<sema_persist::ArchiveSema>>> binary_sema;

    // Parse one .logos file. On success returns the AST and its use-list;
    // on failure logs to stderr and returns empty.
    auto parse_file = [&](const std::string& canonical)
        -> std::pair<writ::Writ, std::vector<UseRef>>
    {
        auto read = read_file(canonical);
        if (!read) {
            std::fprintf(stderr, "module_loader: cannot read '%s'\n", canonical.c_str());
            return {};
        }
        const std::string& source = *read;
        // ADR 0030 H0: the line table SRC_SPAN offsets are resolved against.
        SourceMap::global().add(canonical, source);
        LogosParser parser(source);
        if (parser.at_eof()) { empty_units.insert(canonical); return {}; }   // no token: an empty unit
        auto pt0 = std::chrono::steady_clock::now();
        auto ast = parser.parse_module();
        ++g_parses;
        parsed_files().insert(canonical);
        if (trace) {
            auto pt1 = std::chrono::steady_clock::now();
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(pt1 - pt0).count();
            std::fprintf(stderr, "  parse %8lldus (%zu bytes) %s\n",
                         (long long)us, source.size(), canonical.c_str());
        }
        if (ast.is_null()) {
            std::fprintf(stderr, "module_loader: parse failed for '%s'\n", canonical.c_str());
            return {};
        }
        if (!parser.at_eof()) {
            auto fur_line = parser.furthest_line();
            auto nxt_line = parser.next_line();
            std::string_view err_text;
            uint32_t         err_line;
            uint32_t         err_col;
            if (fur_line > nxt_line && !parser.furthest_text().empty()) {
                err_text = parser.furthest_text();
                err_line = fur_line;
                err_col  = parser.furthest_column();
            } else {
                err_text = parser.next_text();
                err_line = nxt_line;
                err_col  = parser.next_column();
            }
            // B-lx-03: identifiers are ASCII-only. If the failing line carries
            // a high-bit byte, the bare "syntax error near 'fn'" is misleading
            // (the lexer slurped 'привет' as bytes the parser then couldn't
            // classify). Surface that explicitly.
            const char* hint = "";
            uint32_t line_no = 1, line_start = 0;
            for (size_t i = 0; i < source.size(); ++i) {
                if (line_no == err_line) break;
                if (source[i] == '\n') { ++line_no; line_start = static_cast<uint32_t>(i + 1); }
            }
            for (size_t i = line_start; i < source.size() && source[i] != '\n'; ++i) {
                if (static_cast<unsigned char>(source[i]) >= 0x80) {
                    hint = " (note: identifiers must be ASCII; non-ASCII bytes "
                           "found on this line)";
                    break;
                }
            }
            if (std::getenv("LOGOS_PARSE_ONLY"))   // the census reads the furthest point reached
                std::fprintf(stderr, "furthest: line %u col %u '%.*s'\n", parser.furthest_line(),
                             parser.furthest_column(), static_cast<int>(parser.furthest_text().size()),
                             parser.furthest_text().data());
            std::fprintf(stderr,
                "error [%s]: syntax error near '%.*s' at line %u col %u%s\n",
                canonical.c_str(),
                static_cast<int>(err_text.size()), err_text.data(),
                err_line, err_col, hint);
            return {};
        }
        // LOGOS_PARSE_ONLY: the first file parsed is the input; stop there —
        // the Rust-superset grammar census asks only whether a SOURCE parses.
        if (std::getenv("LOGOS_PARSE_ONLY")) std::exit(0);
        // A `#( … )*` group outside a quote body: the group rules are global (a
        // quote's body IS ordinary syntax), so the parse accepts one anywhere and
        // nothing downstream lowers it; refuse it rather than drop it.
        if (source.find("#(") != std::string::npos) {
            uint32_t stray = 0;
            std::function<void(AnyVal, int)> walk = [&](AnyVal v, int depth) {
                if (stray || depth > 512 || v.is_null() || !v.is_pointer()) return;
                const auto tc = writ::TypeTag::read_before(v.resolve()).type_code();
                if (tc == writ::type_hash::Array) {
                    auto a = ArrayView(v, ast.holder());
                    for (uint64_t i = 0; i < a.size(); ++i) walk(a.get(i), depth + 1);
                    return;
                }
                if (tc != writ::type_hash::TinyObjectMap) return;
                auto n = TinyMapView(v, ast.holder());
                AnyVal cv = n.has_key(la::CODE) ? n.get(la::CODE) : AnyVal{};
                const int32_t c = !cv.is_null() && !cv.is_pointer() ? cv.as_value<int32_t>() : -1;
                if (c == la::QUOTE_ITEM.code || c == la::QUOTE_EXPR.code || c == la::QUOTE_TY.code) return;
                if (c == la::REPEAT_GROUP.code) {
                    stray = n.has_key(la::SRC_LINE) ? n.get(la::SRC_LINE).as_value<uint32_t>() : 1;
                    return;
                }
                for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
                    if ((n.bitmap() & (1ull << k)) && k != la::CODE.code) walk(n.get(k), depth + 1);
            };
            auto root = ast.root_object().as_tiny_map();
            for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
                if ((root.bitmap() & (1ull << k)) && k != la::CODE.code) walk(root.get(k), 1);
            if (stray) {
                std::fprintf(stderr, "error [%s]: `#( ... )` repetition outside a quote body at line %u\n",
                             canonical.c_str(), stray);
                return {};
            }
        }
        // ADR 0064 I2: an interface method's derived command schema (before the
        // schema pass, which then gives it its SchemaView impl like any schema).
        const std::string* src_now = &source;
        if (source.find("interface") != std::string::npos)
            if (std::string text = interface_command_schemas(ast, source); !text.empty()) {
                LogosParser expanded(text);
                auto east = expanded.parse_module();
                if (east.is_null() || !expanded.at_eof()) {
                    std::fprintf(stderr, "module_loader: interface command expansion failed for '%s' at line %u\n%s\n",
                                 canonical.c_str(), expanded.furthest_line(),
                                 std::getenv("LOGOS_SCHEMA_EXPAND_DUMP") ? text.c_str() : "");
                    return {};
                }
                ast = std::move(east);
                schema_expanded_texts().push_back(std::move(text));
                src_now = &schema_expanded_texts().back();
                SourceMap::global().add(canonical, *src_now);
            }
        // ADR 0065 W3: a schema's `SchemaView` impl (schema_view_impls). Only a
        // file that spells `schema` is walked.
        if (src_now->find("schema") != std::string::npos)
            if (std::string text = schema_view_impls(ast, *src_now); !text.empty()) {
                LogosParser expanded(text);
                auto east = expanded.parse_module();
                if (east.is_null() || !expanded.at_eof()) {
                    std::fprintf(stderr, "module_loader: schema view expansion failed for '%s' at line %u\n%s\n",
                                 canonical.c_str(), expanded.furthest_line(),
                                 std::getenv("LOGOS_SCHEMA_EXPAND_DUMP") ? text.c_str() : "");
                    return {};
                }
                ast = std::move(east);
                SourceMap::global().add(canonical, text);
                schema_expanded_texts().push_back(std::move(text));
            }
        // Only a file that spells the attribute is walked; one that does not and still yields one
        // (an expansion's) is refused by sema (global_allocator_expanded).
        if (auto gas = source.find("global_allocator") == std::string::npos ? std::vector<GlobalAllocSite>()
                                                                           : global_allocator_statics(ast, source);
            !gas.empty()) {
            std::string text = source + (source.ends_with('\n') ? "" : "\n");
            std::sort(gas.begin(), gas.end(), [](auto& x, auto& y) { return x.at > y.at; });   // npos (append) first
            std::set<std::string> cfgs;   // one set of shims per guard: two live ones are refused anyway
            for (auto& ga : gas) {
                expanded_global_allocators().insert(std::format("{}@{}", ga.name, ga.line));
                if (!cfgs.insert(ga.cfg).second) continue;
                if (ga.cfg.empty()) unguarded_shims_flag() = true;
                text = ga.at == std::string::npos ? text + global_allocator_shims(ga.name, false, ga.cfg)
                    : text.substr(0, ga.at) + global_allocator_shims(ga.name, true, ga.cfg) + text.substr(ga.at);
            }
            LogosParser expanded(text);
            ast = expanded.parse_module();
            if (ast.is_null() || !expanded.at_eof()) {
                std::fprintf(stderr, "module_loader: `#[global_allocator]` expansion failed for '%s'\n", canonical.c_str());
                return {};
            }
            SourceMap::global().add(canonical, text);
            parsed_global_allocator_flag() = true;
        }
        auto uses = extract_uses(ast, implicit_prelude);
        return {std::move(ast), std::move(uses)};
    };
    // A file's AST (a shared handle) and uses, parsed once for every root.
    auto parse_one = [&](const std::string& canonical) {
        auto it = parsed.find(canonical);
        if (it == parsed.end()) it = parsed.emplace(canonical, parse_file(canonical)).first;
        if (it->second.first.is_null() && !empty_units.count(canonical)) had_error = true;   // a file that does not load fails the load
        return it->second;
    };

    std::function<void(const std::string&, const std::string&)> visit_package;
    std::function<void(const std::string&, const std::string&)> visit_file;
    // The root file is the one source module of its traversal; a package's dotted name is its identity.
    std::string root_canonical, root_pkg;
    bool root_pkg_refused = false;

    // Load and emit files belonging to `requested_pkg` plus the implicit
    // prelude. The prelude covers stdlib packages that define cross-cutting
    // traits and genos types (Send, Default, Ord, Map<K,V>, AnyVal, ...)
    // referenced by other stdlib modules without explicit `use` statements.
    // Other packages in the same archive load only when visited.
    auto pkg_in_prelude = [](std::string_view pkg) {
        auto starts = [&](std::string_view p) {
            return pkg.size() >= p.size() &&
                   pkg.compare(0, p.size(), p) == 0;
        };
        // Three-layer split Phase 4 transition: also recognize the new
        // logos.lang.*/mem.*/writ.* prefixes as foundational packages
        // so stdlib-internal cross-cutting traits (Default, Ord, Send,
        // AnyVal, ...) keep auto-loading after their package moves.
        // Phase 7 cleanup replaces this prefix-based hack with the
        // manifest-driven tier system.
        // R1: the cross-cutting foundation lives entirely in `logos.lang.*`
        // (marker/clone/cmp/ops/convert/default/hash/iter/option/result traits
        // + the lang.writ genos substrate: AnyVal, Map, view, ...). The
        // `logos.mem.*` layer (collections, encoding, mem.writ builders/
        // parser/clone/stringify) is NOT cross-cutting — modules that need
        // those `use` them explicitly. Auto-dragging the whole mem layer on
        // every compile that touches Vec/String was a perf regression AND
        // force-lowered mem generic templates in the consumer (exposing the
        // ObjectMap::init / Array__equal force-lower artifacts). Drop it.
        //
        // R2 (implicit-prelude 2x regression, 2026-05-24): exclude the
        // `logos.lang.writ.*` genos read-substrate (anyval/view/string/
        // scalar/array/map/objectmap/typed_value/decimal/fabric — ~40 of the
        // ~57 lang modules). It is the HEAVY part of the lang tier, and unlike
        // the cross-cutting TRAIT packages (marker/ops/cmp/clone/... which
        // binary modules reference bare without a `use` edge) the substrate is
        // ALWAYS reached via explicit `use logos.lang.writ.*` edges (verified
        // across stdlib). So the eager sibling auto-load of the substrate was
        // pure waste on every compile — requesting any one lang trait dragged
        // in the entire substrate. Let explicit-`use` recursion pull exactly
        // the substrate modules a compile references.
        return (starts("std.lang") || starts("std.writ")
                || starts("logos.lang"))
            && !starts("logos.lang.writ");
    };
    // R5j: the archives a registered one's types refer to, whether or not
    // this compile uses their packages (their documents only).
    std::vector<std::shared_ptr<sema_persist::ArchiveSema>> dep_type_recs;
    std::function<void(const std::string&)> register_dep_types = [&](const std::string& module) {
        for (const std::string& dep : sema_persist::archive_type_deps(module)) {
            if (sema_persist::archive_types_registered(dep)) continue;
            auto mit = module_archives.find(dep);
            if (mit == module_archives.end()) {
                std::fprintf(stderr, "module_loader: `%s` refers to types of `%s`, whose archive is not on the search path\n",
                             module.c_str(), dep.c_str());
                std::abort();
            }
            archive_read(mit->second);
            for (auto& member : ar_read_members(mit->second, ".wr0")) {
                const Writ0Layout lay = writ0_layout(member);
                if (lay.sema_lir.empty()) continue;
                auto rec = std::make_shared<sema_persist::ArchiveSema>();
                rec->module = dep;
                rec->lir = writ_view(lay.sema_lir, mit->second, lay.has_flags && (lay.flags & kWrit0Placed));
                bind_archive_digest(dep, mit->second);
                if (archive_mmap_on() && lay.has_flags && (lay.flags & kWrit0Placed))
                    rec->keep = archive_image(mit->second).keep;
                dep_type_recs.push_back(rec);
                sema_persist::register_archive_types(*rec);
                register_dep_types(dep);
            }
        }
    };

    auto visit_binary_module = [&](const std::string& cache_key,
                                   const std::string& archive_path,
                                   const std::string& requested_pkg) {
        auto cit = binary_cache.find(cache_key);
        if (cit == binary_cache.end()) {
            if (trace)
                std::fprintf(stderr, "module_loader: loading binary module from %s\n",
                             archive_path.c_str());
            archive_read(archive_path);
            const auto& members = ar_read_members(archive_path, ".wr0");
            if (members.empty()) {
                std::fprintf(stderr, "module_loader: no .writ0 in %s\n", archive_path.c_str());
                binary_cache[cache_key].clear();
                return;
            }
            std::vector<ParsedModule> decoded;
            auto& images = binary_images[cache_key];
            for (auto& member : members) {
                std::vector<std::span<const uint8_t>> lazy;
                auto part = parse_writ0(member, archive_path, &lazy);
                if (!lazy.empty() && lazy.size() != part.size()) {
                    std::fprintf(stderr, "module_loader: %s: a .writ0 mixes lazy and decoded files\n",
                                 archive_path.c_str());
                    std::abort();
                }
                lazy.resize(part.size());
                images.insert(images.end(), lazy.begin(), lazy.end());
                const Writ0Layout lay = writ0_layout(member);
                const bool placed = lay.has_flags && (lay.flags & kWrit0Placed);
                binary_placed[cache_key].insert(binary_placed[cache_key].end(), lazy.size(), placed);
                auto rec = std::make_shared<sema_persist::ArchiveSema>();
                if (auto sec = writ0_sema_section(member); !sec.empty()) {
                    rec->bytes = sec;
                    rec->lir = writ_view(lay.sema_lir, archive_path, placed);
                    if (archive_mmap_on() && placed) rec->keep = archive_image(archive_path).keep;
                    rec->has_section = sema_persist::section_marker_ok(rec->bytes, archive_path);
                }
                for (auto& pm : part) {
                    decoded.push_back(std::move(pm));
                    binary_sema[cache_key].push_back(rec);
                }
                if (trace) {
                    auto eopt = extract_writ0_exports(member, archive_path);
                    if (eopt.present) {
                        std::fprintf(stderr,
                            "module_loader: %s — exports: %zu struct, %zu enum, %zu fn templates, %zu blanket, %zu concrete impls\n",
                            archive_path.c_str(),
                            eopt.value.struct_templates.size(),
                            eopt.value.enum_templates.size(),
                            eopt.value.fn_templates.size(),
                            eopt.value.blanket_impls.size(),
                            eopt.value.concrete_impls.size());
                    }
                    auto bopt = extract_writ0_lir_blob(member, archive_path);
                    if (bopt.present) {
                        std::fprintf(stderr,
                            "module_loader: %s — lir_blob: %zu bytes\n",
                            archive_path.c_str(), bopt.bytes.size());
                    }
                }
                // Multi-arena IR Phase 3: if the lir_blob carries a
                // LirArenaRoot (emitted by Phase 3+ emit_module), load it
                // into a Writ doc and register with the global ArenaPool.
                // The ArenaPool keeps the holder alive via its own ref; the
                // local Writ doc handle drops at end of scope but the
                // arena stays live until pool unregisters (process exit).
                //
                // Failure modes (legacy archives without LirArenaRoot,
                // unknown module names, malformed root) are non-fatal —
                // we log under trace and continue without registration.
                {
                    auto bopt = extract_writ0_lir_blob(member, archive_path);
                    if (bopt.present && !bopt.bytes.empty()) {
                        auto doc_exp = archive_doc(bopt.bytes, archive_path, writ::ArenaMode::GrowableSingleChunk, placed);
                        if (doc_exp) {
                            auto reg = writ::register_lir_arena(*doc_exp);
                            if (reg) {
                                if (trace) {
                                    std::fprintf(stderr,
                                        "module_loader: %s — registered LIR arena '%s' as arena_id=%u (%zu deps)\n",
                                        archive_path.c_str(),
                                        reg->name.c_str(),
                                        reg->arena_id.value,
                                        reg->depends_on.size());
                                }
                                // Loader-side import resolution: read this
                                // archive's `.imp` member (the module's import
                                // table) and attach it to the registered arena.
                                // A module-local arena_id in an ExternalRef then
                                // resolves via pool.resolve_local_arena_id ->
                                // (file_name, doc_name) -> the loaded document.
                                std::string base = archive_path;
                                if (auto s = base.find_last_of('/');
                                    s != std::string::npos)
                                    base = base.substr(s + 1);
                                for (auto& im : ar_read_members(archive_path, ".imp")) {
                                    auto blob = unwrap_elf_section(im, ".limports");
                                    auto entries = writ::read_import_table_blob(
                                        blob.data(), blob.size());
                                    if (entries) {
                                        size_t n = entries->size();
                                        writ::global_arena_pool().set_module_imports(
                                            reg->arena_id, base, std::move(*entries));
                                        if (trace) {
                                            std::fprintf(stderr,
                                                "module_loader: %s — import table: %zu slot(s)\n",
                                                archive_path.c_str(), n);
                                        }
                                        break;
                                    }
                                }
                            } else {
                                if (trace) {
                                    std::fprintf(stderr,
                                        "module_loader: %s — LIR blob present but register_lir_arena failed (legacy or no LirArenaRoot)\n",
                                        archive_path.c_str());
                                }
                            }
                        }
                    }
                }
            }
            // Stamp the owning module identity (canonical name + mangle id)
            // onto every file decoded from this archive, read from its single
            // `@module` .pkgi header. Downstream sema uses module_id to qualify
            // these items' symbols (one module per archive).
            {
                std::string mod_name, mod_id, prelude;
                for (auto& pm : ar_members(archive_path, ".pkgi", ".lpkgindex")) {
                    auto unwrapped = unwrap_elf_section(pm, ".lpkgindex");
                    parse_pkgi_member(unwrapped, &mod_name, &mod_id, nullptr, &prelude);
                    if (!mod_id.empty() || !mod_name.empty()) break;
                }
                for (auto& pm : decoded) {
                    pm.module_id   = mod_id;
                    pm.module_name = mod_name;
                    pm.prelude     = prelude;
                }
                // ADR 0045 R5j: its types are canonical from now on.
                bind_archive_digest(mod_name, archive_path);
                for (auto& r : binary_sema[cache_key])
                    if (r->module.empty() && !r->lir.empty()) {
                        r->module = mod_name;
                        sema_persist::register_archive_types(*r);
                        register_dep_types(mod_name);
                    }
            }
            if (trace)
                std::fprintf(stderr, "module_loader: decoded %zu file(s) from %zu .writ0 member(s) in %s\n",
                             decoded.size(), members.size(), archive_path.c_str());
            cit = binary_cache.emplace(cache_key, std::move(decoded)).first;
        }

        // wanted: load the requested package unconditionally. For prelude
        // siblings (cross-cutting traits / genos types), skip if the
        // consumer's TEXT walk already provides the package — otherwise
        // we'd load the same package from both sources, registering its
        // impls twice ("conflicting implementations of trait X for
        // type Y" / "duplicate datatype Z" at sema). The requested_pkg
        // never gets text-index'd at this point (visit_package's text-
        // first check would have caught it), so it doesn't need the
        // skip; conversely prelude siblings DO need it when monolith's
        // recursive root absorbs lang/mem sub-trees that layer archives
        // also text-walk independently.
        auto wanted = [&](const std::string& pkg) {
            if (pkg == requested_pkg) return true;
            if (!pkg_in_prelude(pkg)) return false;
            if (index.count(pkg)) return false;  // text-walk already has it
            return true;
        };

        // rustc E0519: the root's package loaded from an archive as well is two definitions of one
        // identity (the archive's other packages were compiled against the archive's copy).
        for (auto& pm : cit->second) {
            if (root_pkg.empty() || pm.package != root_pkg || !wanted(pm.package)) continue;
            if (!root_pkg_refused)
                std::fprintf(stderr, "%s: error: package `%s` of the root file is indistinguishable from package "
                             "`%s` of module `%s` (%s), a dependency of this compile: one package cannot have "
                             "two definitions (E0519)\n", root_canonical.c_str(), root_pkg.c_str(),
                             root_pkg.c_str(), pm.module_name.c_str(), archive_path.c_str());
            root_pkg_refused = had_error = true;
            return;
        }
        std::vector<UseRef> pkg_uses;
        auto& sema_recs = binary_sema[cache_key];
        // A file's AST is decoded when it is first selected (ar_read_members keeps the image).
        auto& images = binary_images[cache_key];
        for (size_t k = 0; k < cit->second.size(); ++k) {
            auto& pm = cit->second[k];
            if (!pm.ast.is_null() || !wanted(pm.package)) continue;
            auto d = archive_doc(images[k], archive_path, writ::ArenaMode::MultiChunk, binary_placed[cache_key][k]);
            if (!d) {
                std::fprintf(stderr, "module_loader: binary_decode failed for %s in %s\n", pm.path.c_str(),
                             archive_path.c_str());
                std::abort();
            }
            pm.ast = std::move(*d);
        }
        for (auto& pm : cit->second) {
            if (!wanted(pm.package)) continue;
            auto uses = extract_uses(pm.ast, {}, /*scan_bodies=*/false);   // see the in[] sort
            for (auto& u : uses) pkg_uses.push_back(std::move(u));
        }
        for (const auto& u : pkg_uses) visit_package(u.first, u.second);

        for (size_t k = 0; k < cit->second.size(); ++k) {
            auto& pm = cit->second[k];
            if (!wanted(pm.package)) continue;
            if (!visited_files.insert(pm.path).second) continue;
            if (k < sema_recs.size()) {
                sema_recs[k]->module = pm.module_name;
                sema_persist::register_binary_ast(pm.ast, {sema_recs[k], pm.package});
            }
            if (!pm.package.empty()) visited_packages.insert(pm.package);
            modules.push_back({pm.path, pm.package, pm.ast,
                               /*from_binary_module=*/true,
                               /*module_id=*/pm.module_id,
                               /*module_name=*/pm.module_name,
                               /*is_lazy=*/pm.is_lazy,
                               /*prelude=*/pm.prelude});
        }
    };

    // Visit every file belonging to a package, post-order on dependencies.
    visit_package = [&](const std::string& pkg, const std::string& from_module) {
        if (from_module == kQualPathDep) {   // a package, or an item of its owner package; else nothing
            if (index.count(pkg) || binary_index.count(pkg)) { visit_package(pkg, {}); return; }
            if (auto dot = pkg.rfind('.'); dot != std::string::npos) {
                const std::string owner = pkg.substr(0, dot);
                if (owner != root_pkg && (index.count(owner) || binary_index.count(owner))) visit_package(owner, {});
            }
            return;
        }
        // §B-coex: a no-`from` load keeps the bare pkg key (unchanged behavior); a
        // `from <M>` load keys by (M, pkg) so `use pkg from A;` and `from B;` BOTH
        // load (distinct modules sharing a package name).
        std::string vkey = from_module.empty() ? pkg : (from_module + "\x01" + pkg);
        if (!visited_packages.insert(vkey).second) return;

        // §B-coex: an explicit `from <module>` pins the source archive — load pkg
        // from THAT module (lets two modules' same-named package coexist).
        if (!from_module.empty()) {
            auto mit = module_archives.find(from_module);
            if (mit != module_archives.end()) {
                visit_binary_module(mit->second, mit->second, pkg);
                return;
            }
            // Unknown module name: fall through to default resolution; sema's
            // `use … from` check emits the precise "no loaded module" error.
        }

        // Check text index first (source build takes priority).
        auto it = index.find(pkg);
        if (it != index.end()) {
            struct Pending { std::string path; writ::Writ ast; };
            std::vector<Pending> pending;
            std::vector<UseRef> pkg_uses;
            for (const auto& file : it->second) {
                if (!visited_files.insert(file).second) continue;
                auto [ast, uses] = parse_one(file);
                if (ast.is_null()) continue;
                for (auto& u : uses) pkg_uses.push_back(std::move(u));
                pending.push_back({file, std::move(ast)});
            }
            for (const auto& u : pkg_uses) visit_package(u.first, u.second);
            for (auto& p : pending) modules.push_back({std::move(p.path), pkg, std::move(p.ast), false, {}, {}});
            return;
        }

        // Check binary index: does any archive provide this package?
        auto bit = binary_index.find(pkg);
        if (bit != binary_index.end()) {
            // Use the archive path as a stable key for the binary cache.
            visit_binary_module(bit->second, bit->second, pkg);
            return;
        }

        // `use pkg.path.Item;` names an item: load its package (sema binds
        // the item, and reports one its package lacks).
        if (auto dot = pkg.rfind('.'); dot != std::string::npos) {
            const std::string owner = pkg.substr(0, dot);
            if (!owner.empty() && owner == root_pkg) return;   // an item of the entry file's own package
            if (index.count(owner) || binary_index.count(owner)) {
                visit_package(owner, from_module);
                return;
            }
        }
        std::fprintf(stderr, "module_loader: cannot find package '%s'\n", pkg.c_str());
        had_error = true;
    };

    // Visit a single file (used for the root entry point, which is addressed
    // by path rather than by package name).
    visit_file = [&](const std::string& canonical, const std::string& declared_pkg) {
        if (!visited_files.insert(canonical).second) return;
        auto [ast, uses] = parse_one(canonical);
        if (ast.is_null()) return;
        // If the root file declares a package, load all of its sibling files
        // through the package mechanism before recursing into use-deps.
        if (!declared_pkg.empty() && index.count(declared_pkg)) {
            if (visited_packages.insert(declared_pkg).second) {
                for (const auto& sib : index.at(declared_pkg)) {
                    if (sib == canonical) continue;
                    if (!visited_files.insert(sib).second) continue;
                    auto [sast, suses] = parse_one(sib);
                    if (sast.is_null()) continue;
                    for (const auto& u : suses) visit_package(u.first, u.second);
                    modules.push_back({sib, declared_pkg, std::move(sast), false, {}, {}});
                }
            }
        }
        // Recurse into this file's own uses (post-order).
        for (const auto& u : uses) visit_package(u.first, u.second);
        modules.push_back({canonical, declared_pkg, std::move(ast), false, {}, {}});
    };

    std::vector<ParsedModule> out;
    std::unordered_set<std::string> seen;
    for (const auto& root_path : roots) {
        modules.clear();
        visited_packages.clear();
        visited_files.clear();
        root_canonical = fs::weakly_canonical(root_path).string();
        root_pkg = scan_package_decl(root_canonical);
        root_pkg_refused = false;
        visit_file(root_canonical, root_pkg);

        // Restore the dep-order invariant: text-only loads naturally produce
        // dep-first order via post-order DFS, but binary-archive loads bypass
        // that — packages from a .a land in `modules` at indices that don't
        // reflect actual deps. The topo-sort makes the invariant uniform
        // across both code paths. See topo_sort_modules() for the post-mortem
        // of bug (D) that motivated this.
        modules = topo_sort_modules(std::move(modules), implicit_prelude);
        for (auto& m : modules)
            if (seen.insert(m.path).second) out.push_back(std::move(m));
    }

    if (out_had_error) *out_had_error = had_error;
    return out;
}

} // namespace logos::compiler
