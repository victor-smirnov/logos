// Logos project — https://github.com/victor-smirnov/logos

#include "module_resolver.hpp"
#include "grammar_parser.hpp"
#include "grammar_ast.hpp"

#include <filesystem>
#include <print>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace fs  = std::filesystem;
namespace ast = logos::peg_gen::ast;

using logos::writ::AnyVal;
using logos::writ::ArrayView;
using logos::writ::TinyMapView;
using logos::writ::StringView;
using logos::writ::MemHolder;

namespace logos::peg_gen {

// ── Grammar document navigation ───────────────────────────────────────────
//
// A parsed grammar document has this root structure (ObjectMap, string-keyed):
//   "imports" → Array of TinyObjectMap {CODE:IMPORT, PATH:str, ALIAS:str}
//
// We read it by navigating AnyVal offsets with the document's MemHolder.

struct ImportEntry {
    std::string path;
    std::string alias;
};

static std::string_view read_str(AnyVal val, MemHolder* h) {
    return StringView(val, h).view();
}

static std::vector<ImportEntry>
collect_imports(const logos::writ::WritView& grammar) {
    std::vector<ImportEntry> result;
    if (grammar.root().is_null()) return result;

    MemHolder* h = grammar.holder();

    // Root is an ObjectMap (set by PegParser::parse()).
    auto root_obj = grammar.root_object();
    if (root_obj.is_null()) return result;

    auto root_map = root_obj.as_map();
    AnyVal imports_val = root_map.get("imports");
    if (imports_val.is_null()) return result;

    ArrayView imports(imports_val, h);
    for (uint64_t i = 0; i < imports.size(); ++i) {
        AnyVal elem = imports.get(i);
        if (elem.is_null() || !elem.is_pointer()) continue;

        TinyMapView node(elem, h);

        // Use unchecked get(uint8_t) — avoid hard assert on possibly partial nodes.
        AnyVal path_val  = node.get(uint8_t(ast::PATH));
        AnyVal alias_val = node.get(uint8_t(ast::ALIAS));
        if (path_val.is_null() || alias_val.is_null()) continue;

        result.push_back({
            std::string(read_str(path_val,  h)),
            std::string(read_str(alias_val, h)),
        });
    }
    return result;
}

// The `%meta package:` of a grammar file, or "" if it declares none.
static std::string package_of(const fs::path& p) {
    auto g = parse_grammar(p.string());
    if (!g) return {};
    auto root = g->root_object();
    if (root.is_null()) return {};
    AnyVal meta = root.as_map().get("meta");
    if (meta.is_null() || !meta.is_pointer()) return {};
    TinyMapView m(meta, g->holder());
    AnyVal pkg = m.get(uint8_t(ast::PACKAGE));
    if (pkg.is_null()) return {};
    return std::string(read_str(pkg, g->holder()));
}

// `%import "<spec>"` names EITHER a sibling file OR — as wql.peg does with
// "logos.mem.writ.el_parser" — the `%meta package:` of a grammar beside it.
// peg_gen_logos never has to resolve this (it only re-emits the string as a
// qualified call target and lets logosc's module system find it), so the two
// generators had drifted: C++ joined the spec onto the directory verbatim and
// looked for a file literally named `logos.mem.writ.el_parser`.
static fs::path resolve_import_in(const fs::path& dir, const std::string& spec) {
    fs::path direct = dir / spec;
    if (fs::exists(direct)) return direct;
    if (fs::exists(direct.string() + ".peg")) return direct.string() + ".peg";

    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (ec || !e.is_regular_file() || e.path().extension() != ".peg") continue;
        if (package_of(e.path()) == spec) return e.path();
    }
    return {};
}

// ── DFS topological resolver ──────────────────────────────────────────────

static fs::path resolve_import(const fs::path& dir, const std::string& spec, const std::vector<fs::path>& extra) {
    if (fs::path p = resolve_import_in(dir, spec); !p.empty()) return p;
    for (const auto& d : extra)
        if (fs::path p = resolve_import_in(d, spec); !p.empty()) return p;
    return {};
}

class Resolver {
public:
    Resolver(std::vector<ResolvedModule>& out, const std::vector<fs::path>& import_dirs)
        : output_(out), import_dirs_(import_dirs) {}

    bool visit(const fs::path& path, const std::string& alias) {
        std::string canonical;
        try {
            canonical = fs::weakly_canonical(path).string();
        } catch (const fs::filesystem_error& e) {
            std::println(stderr, "peg_gen: cannot resolve path '{}': {}",
                path.string(), e.what());
            return false;
        }

        // Diamond: already fully processed — skip.
        if (processed_.count(canonical)) return true;

        // Cycle: currently on the DFS stack.
        if (in_progress_.count(canonical)) {
            std::println(stderr, "peg_gen: import cycle detected at '{}'", canonical);
            return false;
        }

        if (!fs::exists(path)) {
            std::println(stderr, "peg_gen: imported grammar not found: '{}'",
                path.string());
            return false;
        }

        auto grammar = parse_grammar(path.string());
        if (!grammar) return false;  // parse error already printed

        in_progress_.insert(canonical);

        // Recurse: process imports before this module (dependencies first).
        auto imports = collect_imports(*grammar);
        fs::path parent = path.parent_path();
        for (const auto& imp : imports) {
            fs::path imp_path = resolve_import(parent, imp.path, import_dirs_);
            if (imp_path.empty()) {
                std::println(stderr,
                    "peg_gen: cannot resolve %import \"{}\" from '{}': neither a "
                    "sibling file nor the `package:` of any .peg beside it or in an --import-dir",
                    imp.path, path.string());
                return false;
            }
            if (!visit(imp_path, imp.alias)) return false;
        }

        in_progress_.erase(canonical);
        processed_.insert(canonical);

        output_.push_back(ResolvedModule{
            .path    = canonical,
            .alias   = alias,
            .grammar = std::move(*grammar),
        });
        return true;
    }

private:
    std::vector<ResolvedModule>&  output_;
    const std::vector<fs::path>&  import_dirs_;
    std::unordered_set<std::string> in_progress_;
    std::unordered_set<std::string> processed_;
};

// ── Public API ────────────────────────────────────────────────────────────

std::optional<std::vector<ResolvedModule>>
resolve_modules(const std::string& root_path, const std::vector<fs::path>& import_dirs) {
    std::vector<ResolvedModule> result;
    Resolver resolver(result, import_dirs);

    if (!resolver.visit(fs::path(root_path), /*alias=*/""))
        return std::nullopt;

    std::println("peg_gen: resolved {} module(s) for '{}'",
        result.size(), root_path);
    for (const auto& m : result) {
        if (m.alias.empty())
            std::println("  [root]  {}", m.path);
        else
            std::println("  [{}]  {}", m.alias, m.path);
    }

    return result;
}

} // namespace logos::peg_gen
