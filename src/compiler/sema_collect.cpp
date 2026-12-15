// Logos project — https://github.com/victor-smirnov/logos

#include "sema_impl.hpp"
#include "ctfe.hpp"
#include "module_loader.hpp"
#include <logos/compiler/probe.hpp>

#include <cctype>
#include <cstdio>
#include <format>
#include <functional>

#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/compat.hpp>

namespace logos::compiler {

namespace la = ast;
using writ::TinyMapView;
using writ::ArrayView;
using writ::StringView;
using writ::AnyVal;
static bool av_is_array_(writ::AnyVal v) noexcept;
using writ::MemHolder;

// MC2.5: ODR-style structural equality between two AST sub-trees rooted at
// AnyVal pointers. Used to dedup item-level definitions emitted from multiple
// metacalls (e.g. two metafns each emitting `struct Synth { x: i32 }` should
// not collide). Walks TinyObjectMap by bitmap key, ObjectArray by index, and
// WritString by view; conservative on unknown Data-tag objects.
namespace {
bool ast_anyval_equal(AnyVal a, AnyVal b,
                      writ::MemHolder* ha, writ::MemHolder* hb);

bool ast_tom_equal(writ::TinyMapView a, writ::TinyMapView b,
                   writ::MemHolder* ha, writ::MemHolder* hb) {
    // Positions (SRC_LINE, SRC_SPAN) are diagnostic; ignore them in ODR
    // equality so items emitted from quote_item! at different sites dedup.
    constexpr uint64_t skip_mask = (1ULL << la::SRC_LINE.code) | (1ULL << la::SRC_SPAN.code);
    if ((a.bitmap() & ~skip_mask) != (b.bitmap() & ~skip_mask)) return false;
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k) {
        if (!a.has_key(k) || (skip_mask >> k) & 1) continue;
        if (!ast_anyval_equal(a.get(k), b.get(k), ha, hb))
            return false;
    }
    return true;
}

bool ast_array_equal(writ::ArrayView a, writ::ArrayView b,
                     writ::MemHolder* ha, writ::MemHolder* hb) {
    if (a.size() != b.size()) return false;
    for (uint64_t i = 0; i < a.size(); ++i) {
        if (!ast_anyval_equal(a.get(i), b.get(i), ha, hb))
            return false;
    }
    return true;
}

bool ast_anyval_equal(AnyVal a, AnyVal b,
                      writ::MemHolder* ha, writ::MemHolder* hb) {
    if (a.is_null() && b.is_null()) return true;
    if (a.is_null() || b.is_null()) return false;
    if (a.is_value() != b.is_value()) return false;
    if (a.is_value()) return a.raw() == b.raw();
    auto ta = writ::TypeTag::read_before(a.resolve());
    auto tb = writ::TypeTag::read_before(b.resolve());
    if (ta.type_code() != tb.type_code()) return false;
    if (ta.type_code() == writ::type_hash::TinyObjectMap)
        return ast_tom_equal(writ::as_tinymap(a, ha), writ::as_tinymap(b, hb), ha, hb);
    if (ta.type_code() == writ::type_hash::Array)
        return ast_array_equal(writ::as_array(a, ha), writ::as_array(b, hb), ha, hb);
    if (ta.type_code() == writ::type_hash::WritString)
        return writ::StringView(a, ha).view() == writ::StringView(b, hb).view();
    // Unknown data tag — be conservative and treat as not equal.
    return false;
}
} // namespace

// Symbol-collection phase: populate SemaChecker symbol tables.

// A module's import scope from its USES array — ONE builder for collect and
// lower (Q1 row 2). `diagnose`: collect reports the import's errors and
// warnings and records `pub use` re-exports once; lower rebuilds silently.
SemaChecker::ImportScope SemaChecker::build_import_scope_(TinyMapView root, bool diagnose) {
    ImportScope scope;
    if (!root.has_key(la::USES)) return scope;
    // `use pkg.path.Item;` (Rust's `use a::B;`): the item under its own name, as
    // `use pkg.path.Item as Item;` binds it. False: `full` names a package.
    // A re-export of any reach, `pub use` or `pub(crate|super|in ..) use`, with its visibility.
    auto reexports = [&](const Visibility& v) { return !cur_package_.empty() && (v.is_public || v.scope != cur_package_); };
    auto bind_item = [&](TinyMapView use_node, const std::string& full, const Visibility& vis) -> bool {
        auto ii = item_import_(full);
        if (!ii) return false;
        auto& [pkg, item] = *ii;
        scope.named.push_back({pkg, item, get_line(use_node), get_span(use_node), vis});
        if (diagnose) {
            node_line_ = get_line(use_node); node_span_ = get_span(use_node); ctx_.clear();
            if (scope.item_aliases.count(item) || scope.value_aliases.count(item))
                error(std::format("the name `{}` is defined multiple times (E0252)", item));
            else if (defs_.find(DefNs::Type, pkg, item) && defs_.find(DefNs::Type, cur_package_, item) &&
                     pkg != cur_package_)
                error(std::format("the name `{}` is defined multiple times: imported and declared "
                                  "in this package (E0255)", item));
        }
        // Types are interned before collect walks the modules, values while it
        // does: a name no type answers is a value import, checked later.
        if (defs_.find(DefNs::Type, pkg, item))
            scope.item_aliases[item] = {pkg, item};
        else
            scope.value_aliases[item] = {pkg, item, get_line(use_node), get_span(use_node)};
        if (reexports(vis)) {
            pub_item_aliases_[cur_package_][item] = {pkg, item, vis};
            ++reexports_gen_;
        }
        return true;
    };
    auto uses_av = root.get(la::USES.code);
    if (uses_av.is_null() || !uses_av.is_pointer()) return scope;
    auto uses = arr_of(uses_av);
    for (uint64_t i = 0; i < uses.size(); ++i) {
        auto use_node = map_of(uses.get(i));
        // CP-cm-02: `use pkg.Path.Type.{V1, V2, …};` — register each
        // listed variant under the bare-name alias map. The dotted-path
        // portion still becomes a wildcard import so the enum type
        // itself is in scope (call sites can use both `Type::V1` and
        // bare `V1`). TYPE_NAME is the last segment (the enum); the
        // pkg head + PATH_PARTS up to TYPE_NAME form the wildcard pkg.
        int32_t use_code = la::USE.code;
        if (use_node.has_key(la::CODE)) {
            auto cv = use_node.get(la::CODE.code);
            if (!cv.is_null() && !cv.is_pointer())
                use_code = cv.as_value<int32_t>();
        }
        std::string dotted;
        if (use_node.has_key(la::NAME)) {
            dotted = std::string(str_of(use_node.get(la::NAME.code)));
        }
        if (use_node.has_key(la::mod::PATH_PARTS)) {
            auto parts = arr_of(use_node.get(la::mod::PATH_PARTS.code));
            for (uint64_t pi = 0; pi < parts.size(); ++pi) {
                auto part = map_of(parts.get(pi));
                if (!part.has_key(la::NAME)) continue;
                if (!dotted.empty()) dotted += '.';
                dotted += std::string(str_of(part.get(la::NAME.code)));
            }
        }
        const Visibility vis = block_import_scope_ ? Visibility{false, cur_package_} : [&] {
            const auto saved = std::pair{node_line_, node_span_};
            node_line_ = get_line(use_node); node_span_ = get_span(use_node);
            Visibility v = read_vis(use_node);
            std::tie(node_line_, node_span_) = saved;
            return v;
        }();
        const bool is_pub = reexports(vis);
        auto reexport_pkg = [&](const std::string& p) {
            auto& vec = pkg_reexports_[cur_package_];
            if (std::find_if(vec.begin(), vec.end(), [&](const Reexport& r) { return r.pkg == p; }) == vec.end()) {
                vec.push_back({p, {}, vis});
                ++reexports_gen_;
            }
        };
        // GR-gp-02: `use pkg.{a, b, c};` parses as USE_VARIANTS with
        // a lowercase TYPE_NAME — desugar to wildcard imports
        // `<dotted>.<TYPE_NAME>.<item>`. Capitalised TYPE_NAME is the
        // enum-variant form handled below.
        if (use_code == la::USE_VARIANTS.code && use_node.has_key(la::TYPE_NAME)) {
            std::string tn(str_of(use_node.get(la::TYPE_NAME.code)));
            if (!tn.empty() && tn[0] >= 'a' && tn[0] <= 'z') {
                std::string prefix = dotted.empty()
                    ? tn : (dotted + "." + tn);
                if (use_node.has_key(la::VARIANTS)) {
                    auto vlist_av = use_node.get(la::VARIANTS.code);
                    if (!vlist_av.is_null() && vlist_av.is_pointer()) {
                        auto vlist = arr_of(map_of(vlist_av).get(la::ITEMS.code));
                        for (uint64_t vi = 0; vi < vlist.size(); ++vi) {
                            auto v = map_of(vlist.get(vi));
                            if (!v.has_key(la::NAME)) continue;
                            auto bare = std::string(str_of(v.get(la::NAME.code)));
                            std::string full = prefix + "." + bare;
                            if (bind_item(use_node, full, vis)) continue;
                            if (is_pub) reexport_pkg(full);
                            if (std::find(scope.wildcard_packages.begin(),
                                          scope.wildcard_packages.end(), full)
                                != scope.wildcard_packages.end())
                                continue;
                            scope.wildcard_packages.push_back(std::move(full));
                        }
                    }
                }
                continue;
            }
        }
        if (use_code == la::USE_VARIANTS.code) {
            if (use_node.has_key(la::VARIANTS)) {
                auto vlist_av = use_node.get(la::VARIANTS.code);
                if (!vlist_av.is_null() && vlist_av.is_pointer()) {
                    auto vlist = arr_of(map_of(vlist_av).get(la::ITEMS.code));
                    std::string type_q;  // pkg-qualifier captured but not
                    // emitted in the alias today (Logos resolves bare
                    // variant against any enum carrying that variant
                    // via find_enum_by_name during lower).
                    for (uint64_t vi = 0; vi < vlist.size(); ++vi) {
                        auto v = map_of(vlist.get(vi));
                        if (!v.has_key(la::NAME)) continue;
                        auto bare = std::string(str_of(v.get(la::NAME.code)));
                        // Resolve TYPE_NAME for the alias value; the
                        // dotted path captured above is the pkg part
                        // (e.g. "std.lang.ord"), TYPE_NAME is "Ordering".
                        std::string enum_qual;
                        if (use_node.has_key(la::TYPE_NAME)) {
                            enum_qual = std::string(
                                str_of(use_node.get(la::TYPE_NAME.code)));
                        }
                        scope.variant_aliases[bare] = enum_qual;
                        if (vis.is_public && !cur_package_.empty() && !enum_qual.empty())
                            pub_variant_aliases_[cur_package_][bare] = dotted + "::" + enum_qual;
                    }
                }
            }
            // Make the underlying pkg visible too (so `Type::V` still
            // resolves alongside bare `V`).
            if (!dotted.empty())
                scope.wildcard_packages.push_back(std::move(dotted));
            continue;
        }
        if (dotted.empty()) continue;
        // `use pkg.path.Item as Alias;` binds one item under a new name; the
        // package is not wildcard-imported (Rust: `use a::B as C;`).
        if (use_node.has_key(la::mod::ALIAS)) {
            std::string alias(str_of(use_node.get(la::mod::ALIAS.code)));
            if (diagnose) { node_line_ = get_line(use_node); node_span_ = get_span(use_node); ctx_.clear(); }
            auto dot = dotted.rfind('.');
            if (dot == std::string::npos) {
                if (diagnose)
                    error(std::format("`use {} as {};`: name an item of a package, `use pkg.Item as {};`",
                                      dotted, alias, alias));
                continue;
            }
            std::string pkg = dotted.substr(0, dot), item = dotted.substr(dot + 1);
            if (loaded_pkgs_.count(pkg)) scope.named.push_back({pkg, item, get_line(use_node), get_span(use_node), vis});
            if (diagnose && (scope.item_aliases.count(alias) || scope.value_aliases.count(alias)))
                error(std::format("the name `{}` is defined multiple times (E0252)", alias));
            // No type of that name: a value renamed (`use p.f as g;`), checked
            // once every value is interned (check_value_imports_).
            if (!defs_.find(DefNs::Type, pkg, item)) {
                if (is_pub) {
                    pub_item_aliases_[cur_package_][alias] = {pkg, item, vis};
                    ++reexports_gen_;
                }
                scope.value_aliases[alias] = {std::move(pkg), std::move(item), get_line(use_node), get_span(use_node)};
                continue;
            }
            if (is_pub) {
                pub_item_aliases_[cur_package_][alias] = {pkg, item, vis};
                ++reexports_gen_;
            }
            scope.item_aliases[alias] = {std::move(pkg), std::move(item)};
            continue;
        }
        if (bind_item(use_node, dotted, vis)) continue;
        // B-mv-10: warn on `use pkg;` repeated in the same module.
        // Functional behaviour is unchanged (effective_import_pkgs already
        // dedups), but copy-paste mistakes silently slipped through.
        // Said at the `use` (the scope is built once per collect phase: the
        // same file, line and text, printed once).
        node_line_ = get_line(use_node); node_span_ = get_span(use_node); ctx_.clear();
        if (std::find(scope.wildcard_packages.begin(),
                      scope.wildcard_packages.end(), dotted)
            != scope.wildcard_packages.end()) {
            warn(std::format("duplicate 'use {};' in module", dotted));
        }
        // B-mv-11: self-import — `use cur_package_;` is a no-op (own
        // package symbols already resolve first).  Warn so users notice
        // the redundancy.
        if (!cur_package_.empty() && dotted == cur_package_) {
            warn(std::format("'use {};': self-import has no effect "
                             "(own package is always in scope)", dotted));
        }
        scope.wildcard_packages.push_back(dotted);
        // §3: `use pkg from <module>;` — restrict this package's candidates
        // to the named module. The contextual `from` keyword is matched as a
        // bare IDENT in the grammar (so `From::from` stays valid), so validate
        // it here; resolve the module NAME (bare or quoted) to its mangle id.
        if (use_node.has_key(la::mod::FROM_MODULE)) {
            std::string kw;
            if (use_node.has_key(la::mod::FROM_KW))
                kw = std::string(str_of(use_node.get(la::mod::FROM_KW.code)));
            if (kw != "from") {
                error(std::format("expected 'from' before the module name in "
                                  "`use {} ...;`, found '{}'", dotted, kw));
            } else {
                std::string mname;
                auto fm = map_of(use_node.get(la::mod::FROM_MODULE.code));
                if (fm.has_key(la::NAME))
                    mname = std::string(str_of(fm.get(la::NAME.code)));
                // The STRING token keeps its surrounding quotes — strip them.
                if (mname.size() >= 2 && mname.front() == '"' && mname.back() == '"')
                    mname = mname.substr(1, mname.size() - 2);
                if (mname.empty()) {
                    error(std::format("`use {} from`: missing module name", dotted));
                } else if (!module_name_to_id_ || module_name_to_id_->empty()) {
                    // Map not primed (e.g. a metaprog discovery pass before the
                    // loaded-module set is threaded). Skip the restriction
                    // silently here; the final pass carries the real map.
                } else if (auto it = module_name_to_id_->find(mname);
                           it == module_name_to_id_->end()) {
                    error(std::format("`use {} from {}`: no loaded module is "
                                      "named '{}'", dotted, mname, mname));
                } else {
                    scope.pkg_from_module_id[dotted] = it->second;
                }
            }
        }
        // `pub use pkg;` — register as re-export from current package
        if (is_pub) reexport_pkg(dotted);
    }
    // The items the imported packages re-export (`pub use p.Item [as A];`,
    // transitively through `pub use pkg;`), under the names they export.
    {
        std::vector<std::string> pkgs;
        StrSet visited;
        for (auto& pkg : scope.wildcard_packages)
            if (visited.insert(pkg).second) { pkgs.push_back(pkg); collect_reexports(pkg, visited, pkgs); }
        for (auto& pkg : pkgs) {
            auto pit = pub_item_aliases_.find(pkg);
            if (pit == pub_item_aliases_.end()) continue;
            for (auto& [name, re] : pit->second) {
                if (scope.item_aliases.count(name) || scope.value_aliases.count(name) || !reexport_here_(pkg, re)) continue;
                if (defs_.find(DefNs::Type, re.pkg, re.item))
                    scope.item_aliases[name] = {re.pkg, re.item};
                else
                    scope.value_aliases[name] = {re.pkg, re.item, 0, 0, true};
            }
        }
    }
    return scope;
}

void SemaChecker::collect(const std::vector<writ::Writ>& asts) {
    index_holders_(asts);
    for (auto& a : asts) ast_roots_[a.holder()] = a.root_object().as_tiny_map();   // lint_level_'s search roots
    // Helper: build ImportScope (wildcard_packages) from a module's USES array.
    auto build_import_scope = [&](TinyMapView root) -> ImportScope { return build_import_scope_(root, true); };

    // Three-layer split Phase 3.4: append the manifest-declared implicit
    // prelude to the wildcard scope unless this file opts out via
    // `#![no_implicit_prelude]` or is loaded from a binary archive (its
    // producer already applied its own prelude when the archive was built).
    // Self-imports are skipped (own package symbols always resolve first).
    auto maybe_inject_implicit_prelude = [&](TinyMapView root, bool) {
        inject_implicit_prelude_(root);
    };
    // MC2.5: per-name first-seen item record for ODR dedup. On a name
    // collision we deep-compare the new item's AST sub-tree against the
    // first-seen one; equal → silently skip (dedup), differ → "duplicate".
    // The item itself, not its flat offset: an AST that outgrew its first chunk has
    // items with no offset (View::offset), and `base + offset` read another item.
    struct FirstSeen { TinyMapView item; };
    std::unordered_map<std::string, FirstSeen> first_struct;
    std::unordered_map<std::string, FirstSeen> first_datatype;
    std::unordered_map<std::string, FirstSeen> first_enum;
    auto items_equal = [](const FirstSeen& a, TinyMapView b) {
        return ast_tom_equal(a.item, b, a.item.holder(), b.holder());
    };

    // ADR 0030 L0: lang items first. Every later phase may ask for one, so the
    // table is complete before any module is collected (rustc collects lang
    // items in a pass of their own). Over EVERY ast — cached and delta-skipped
    // ones too: the table is rebuilt each call, not snapshotted.
    lang_items_.clear();
    for (size_t li = 0; li < asts.size(); ++li) {
        holder_ = asts[li].holder();
        file_ = (filenames_ && li < filenames_->size()) ? (*filenames_)[li] : std::string{};
        auto root = asts[li].root_object().as_tiny_map();
        holder_roots_[holder_] = root;
        if (!root.has_key(la::ITEMS)) continue;
        cur_package_ = read_package_name(root);
        std::vector<TinyMapView> anns;
        auto items = arr_of(root.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto item = map_of(items.get(i));
            const int32_t ic = code_of(item);
            if (ic == la::ANNOTATION) { anns.push_back(item); continue; }
            if (ic == la::DOC_LINE_LIT || ic == la::DOC_BLOCK_LIT) continue;
            if (item.has_key(la::NAME.code))
                for (auto& a : anns)
                    if (str_of(a.get(la::NAME.code)) == "lang")
                        register_lang_item_(a, ic == la::TRAIT_DEF ? AttrTarget::Trait
                                             : ic == la::ENUM      ? AttrTarget::Enum
                                             : ic == la::FN || ic == la::EXTERN_FN ? AttrTarget::Fn
                                                                   : AttrTarget::Struct,
                                            str_of(item.get(la::NAME.code)));
            anns.clear();
        }
    }
    cur_package_ = {};
    // The table every later phase reads (LProgram::lang_items; installed for
    // this phase by LangItemsScope in the caller).
    if (cur_prog_)
        for (auto& [lang, li] : lang_items_)
            lir_mirror_map_put_str(*cur_prog_, cur_prog_->lang_items, lang, li.package + "::" + li.name);

    // Pre-scan: collect every declared type name (struct/datatype/enum) across
    // ALL modules so is_specialization_fn can tell a concrete type-arg
    // (e.g. `Map<K, AnyVal>` → partial spec) from a fresh type-param
    // (`Map<K, V>` → generic base) without depending on whether the arg's
    // defining module was processed first. Order-independence: without this,
    // a partial spec whose concrete arg hasn't been registered yet is
    // mis-classified as a second base and trips a spurious "duplicate datatype".
    logos::compiler::StrSet pass0_decl_names;
    for (size_t pre_ai = 0; pre_ai < asts.size(); ++pre_ai) {
        if (pre_ai < delta_start_idx_) continue;       // already registered earlier
        if (!home_of_(pre_ai).empty()) continue;         // items of a block (collect_homed_items_)
        auto& ast = asts[pre_ai];
        bool is_bin = (from_binary_ && pre_ai < from_binary_->size())
                      ? (*from_binary_)[pre_ai] : false;
        if (is_bin && collected_holders_.count(ast.holder())) continue;
        holder_ = ast.holder();                          // tiny-map views resolve against holder_
        auto root = ast.root_object().as_tiny_map();
        if (!root.has_key(la::ITEMS)) continue;
        auto items = arr_of(root.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto item = map_of(items.get(i));
            int32_t ic = code_of(item);
            if ((ic == la::STRUCT || ic == la::DATATYPE || ic == la::ENUM ||
                 ic == la::UNION_DEF || ic == la::SCHEMA_DEF ||
                 ic == la::SCHEMA_ENUM_DEF)
                    && item.has_key(la::NAME.code))
                pass0_decl_names.insert(std::string(str_of(item.get(la::NAME.code))));
        }
    }
    pass0_decl_names_ = &pass0_decl_names;

    // A false `#[cfg(..)]` on a parameter, a tuple field or a struct
    // variant's field (their attributes ride as ATTRS, AST group `attr`)
    // drops it, as Rust's cfg-stripping does: the node leaves its array here,
    // before any reader, so no PARAMS/FIELDS reader judges cfg itself. A
    // quote's body is left alone (its item is judged where it is emitted).
    for (size_t ai = 0; ai < asts.size(); ++ai) {
        if (ai < delta_start_idx_) continue;
        if (from_binary_ && ai < from_binary_->size() && (*from_binary_)[ai]) continue;
        holder_ = asts[ai].holder();
        std::function<void(writ::AnyVal)> strip = [&](writ::AnyVal v) {
            if (av_is_array_(v)) {
                auto arr = arr_of(v);
                uint64_t keep = 0;
                for (uint64_t i = 0; i < arr.size(); ++i) {
                    auto e = arr.get(i);
                    TinyMapView m = map_of(e);
                    bool drop = false;
                    if (!m.is_null() && m.has_key(la::attr::ATTRS) && av_is_array_(m.get(la::attr::ATTRS.code))) {
                        auto as = arr_of(m.get(la::attr::ATTRS.code));
                        std::vector<TinyMapView> anns;
                        for (uint64_t k = 0; k < as.size(); ++k)
                            if (auto a = map_of(as.get(k)); !a.is_null() && code_of(a) == la::ANNOTATION) anns.push_back(a);
                        drop = anns.size() == as.size() && !anns.empty() && cfg_attrs_drop_item(anns);
                    }
                    if (drop) continue;
                    strip(e);
                    if (keep != i) arr.set(keep, e);
                    ++keep;
                }
                while (arr.size() > keep) arr.pop_back();
                return;
            }
            TinyMapView n = map_of(v);
            if (n.is_null()) return;
            const auto c = code_of(n);
            if (c == la::QUOTE_ITEM || c == la::QUOTE_EXPR || c == la::QUOTE_TY || c == la::REPEAT_GROUP) return;
            const uint64_t bits = n.bitmap();
            for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
                if ((bits & (1ull << k)) && k != la::CODE.code) strip(n.get(k));
        };
        auto root = asts[ai].root_object().as_tiny_map();
        const uint64_t rbits = root.bitmap();
        for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
            if ((rbits & (1ull << k)) && k != la::CODE.code) strip(root.get(k));
    }

    // First pass: register names (so forward references work).
    loaded_pkgs_.clear();
    for (auto& a : asts)
        if (auto pk = read_package_name(a.root_object().as_tiny_map()); !pk.empty())
            loaded_pkgs_.insert(std::move(pk));
    for (size_t pass0_ai = 0; pass0_ai < asts.size(); ++pass0_ai) {
        // Module system: record pkg→module for EVERY ast — including cached
        // binary + delta-skipped ones — so LProgram::pkg_module_ids is COMPLETE
        // downstream. Otherwise mlir-gen's link_name() can't recognise a binary
        // stdlib method's module → it isn't binary-skipped → every stdlib method
        // body is re-emitted in the consumer (O(n²) lookupSymbol blowup). Cheap
        // (one package-name read); done before the skips below.
        if (module_ids_ && pass0_ai < module_ids_->size() &&
            !(*module_ids_)[pass0_ai].empty()) {
            auto pk = read_package_name(asts[pass0_ai].root_object().as_tiny_map());
            if (!pk.empty()) pkg_module_ids_[pk] = (*module_ids_)[pass0_ai];
        }
        // M6.1: delta mode — skip asts already processed in a prior
        // sema_lower call within this same compile session.
        if (pass0_ai < delta_start_idx_) continue;
        if (!home_of_(pass0_ai).empty()) continue;       // items of a block (collect_homed_items_)
        auto& ast = asts[pass0_ai];
        // M5 step 3b+5: skip ONLY cached BINARY holders. User asts
        // re-walk so the strict-mode final sema still validates them
        // (e.g. catches "unknown type 'WritStatic'" when the user
        // file doesn't `use` it). Cached binary asts are safe to skip
        // because they're processed identically in every mode.
        bool is_bin = (from_binary_ && pass0_ai < from_binary_->size())
                      ? (*from_binary_)[pass0_ai] : false;
        if (is_bin &&
            collected_holders_.count(ast.holder())) continue;
        holder_ = ast.holder();
        auto root = ast.root_object().as_tiny_map();
        cur_package_ = read_package_name(root);
        file_ = (filenames_ && pass0_ai < filenames_->size()) ? (*filenames_)[pass0_ai] : std::string{};
        cur_module_id_ = (module_ids_ && pass0_ai < module_ids_->size())
                             ? (*module_ids_)[pass0_ai] : std::string{};
        cur_imports_ = build_import_scope(root);
        maybe_inject_implicit_prelude(root, is_bin);
        // M5 step 5c: record user-pkgs so take_snapshot can filter
        // their entries out before persisting.
        if (!is_bin && !cur_package_.empty())
            user_pkgs_.insert(cur_package_);
        if (!root.has_key(la::ITEMS)) continue;
        auto items = arr_of(root.get(la::ITEMS.code));
        std::vector<TinyMapView> pass0_pending;
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto item = map_of(items.get(i));
            int32_t ic = code_of(item);
            if (ic == la::ANNOTATION) {
                pass0_pending.push_back(item);
                continue;
            }
            // T0-6: cfg gate runs FIRST — a cfg-false item must not
            // pre-register its name (the cfg(unix)/cfg(windows) same-name
            // struct/enum/trait idiom otherwise died with "duplicate
            // struct" here before the gated collection pass ever ran).
            if (cfg_attrs_drop_item(pass0_pending)) {
                pass0_pending.clear();
                continue;
            }
            // `#[datatype]`/`#[annotation]` promote a STRUCT-syntax item into
            // the datatype pipeline; `#[zoned]` marks self-relative fields and
            // does NOT promote. (Single-point parser: parse_struct_attr_flags.)
            bool is_datatype_struct = false;
            if (ic == la::STRUCT)
                is_datatype_struct = parse_struct_attr_flags(pass0_pending).promotes_to_datatype();
            pass0_pending.clear();
            if (ic == la::STRUCT && !is_datatype_struct) {
                if (!item.has_key(la::NAME.code)) continue;  // struct_inst — skip name registration
                if (is_specialization_struct(item)) continue;  // specs registered later
                auto sname = std::string(str_of(item.get(la::NAME.code)));
                auto key = sema_key(cur_package_, sname);
                const DefId kid = intern_type(DefKind::Struct, cur_package_, sname);
                if (structs_.count(kid)) {
                    auto fit = first_struct.find(key);
                    if (fit != first_struct.end()
                            && items_equal(fit->second, item)) {
                        // ODR-equal duplicate emitted from another splice; ignore.
                    } else {
                        error(std::format("duplicate struct '{}'", sname));
                    }
                } else {
                    {   // #438: a placeholder carries its own package and id —
                        // the user-state reset filters by the record's package.
                        SemaStructInfo ph{};
                        ph.package = cur_package_;
                        ph.def     = kid;
                        // …and its visibility: a reference resolving BEFORE the
                        // defining pass replaces the placeholder must not read a
                        // default private visibility (spurious "private to package"),
                        // exactly as the trait placeholder carries it.
                        ph.vis = read_vis(item);
                        structs_[kid] = std::move(ph);
                    }
                    first_struct[key] = {item};
                    first_struct_decl_[key] = item;
                }
            } else if (ic == la::UNION_DEF) {
                // §6.1 (Rust `items.union.namespace`): unions share the
                // struct/enum type namespace. Pre-register the name in
                // structs_ (with a placeholder, mirroring STRUCT) so
                // phase-2 `type Alias = U;` resolves U through
                // find_struct_by_name before the union body is collected
                // in phase 1. Without this, `type UA = U;` errored
                // "unknown type 'U'" because pass-0 only walked STRUCT/
                // DATATYPE/ENUM (the asymmetry that surfaced as P31).
                if (!item.has_key(la::NAME.code)) continue;
                auto uname = std::string(str_of(item.get(la::NAME.code)));
                auto key = sema_key(cur_package_, uname);
                const DefId kid = intern_type(DefKind::Struct, cur_package_, uname);
                if (structs_.count(kid)) {
                    auto fit = first_struct.find(key);
                    if (fit != first_struct.end()
                            && items_equal(fit->second, item)) {
                        // ODR-equal duplicate.
                    } else {
                        error(std::format("duplicate struct/union '{}'", uname));
                    }
                } else {
                    {   // #438: a placeholder carries its own package and id —
                        // the user-state reset filters by the record's package.
                        SemaStructInfo ph{};
                        ph.package = cur_package_;
                        ph.def     = kid;
                        // …and its visibility: a reference resolving BEFORE the
                        // defining pass replaces the placeholder must not read a
                        // default private visibility (spurious "private to package"),
                        // exactly as the trait placeholder carries it.
                        ph.vis = read_vis(item);
                        structs_[kid] = std::move(ph);
                    }
                    first_struct[key] = {item};
                }
            } else if (ic == la::SCHEMA_DEF || ic == la::SCHEMA_ENUM_DEF) {
                // ADR 0011: a `schema S {…}` / `schema enum E {…}` registers in the
                // struct namespace (both are Struct-shaped views), mirroring
                // STRUCT/UNION_DEF pre-registration so forward refs resolve before
                // the body is collected in phase 1.
                if (!item.has_key(la::NAME.code)) continue;
                auto sname = std::string(str_of(item.get(la::NAME.code)));
                auto key = sema_key(cur_package_, sname);
                const DefId kid = intern_type(DefKind::Struct, cur_package_, sname);
                if (structs_.count(kid)) {
                    auto fit = first_struct.find(key);
                    if (fit != first_struct.end()
                            && items_equal(fit->second, item)) {
                        // ODR-equal duplicate from another splice; ignore.
                    } else {
                        error(std::format("duplicate schema/struct '{}'", sname));
                    }
                } else {
                    {   // #438: a placeholder carries its own package and id —
                        // the user-state reset filters by the record's package.
                        SemaStructInfo ph{};
                        ph.package = cur_package_;
                        ph.def     = kid;
                        // …and its visibility: a reference resolving BEFORE the
                        // defining pass replaces the placeholder must not read a
                        // default private visibility (spurious "private to package"),
                        // exactly as the trait placeholder carries it.
                        ph.vis = read_vis(item);
                        structs_[kid] = std::move(ph);
                    }
                    first_struct[key] = {item};
                }
            } else if ((ic == la::STRUCT && is_datatype_struct) || ic == la::DATATYPE) {
                // Explicit instantiation declarations have no NAME key — skip name registration.
                if (!item.has_key(la::NAME.code)) continue;
                if (is_specialization_struct(item)) continue;  // partial/full specs registered later
                auto dname = std::string(str_of(item.get(la::NAME.code)));
                auto key = sema_key(cur_package_, dname);
                const DefId kid = intern_type(DefKind::Datatype, cur_package_, dname);
                if (datatypes_.count(kid)) {
                    auto fit = first_datatype.find(key);
                    if (fit != first_datatype.end()
                            && items_equal(fit->second, item)) {
                        // ODR-equal duplicate.
                    } else {
                        error(std::format("duplicate datatype '{}'", dname));
                    }
                } else {
                    {   // #438: a placeholder carries its own package and id —
                        // the user-state reset filters by the record's package.
                        SemaStructInfo ph{};
                        ph.package = cur_package_;
                        ph.def     = kid;
                        // …and its visibility: a reference resolving BEFORE the
                        // defining pass replaces the placeholder must not read a
                        // default private visibility (spurious "private to package"),
                        // exactly as the trait placeholder carries it.
                        ph.vis = read_vis(item);
                        datatypes_[kid] = std::move(ph);
                    }
                    first_datatype[key] = {item};
                }
            } else if (ic == la::ENUM) {
                auto ename = std::string(str_of(item.get(la::NAME.code)));
                auto key = sema_key(cur_package_, ename);
                const DefId kid = intern_type(DefKind::Enum, cur_package_, ename);
                if (enums_.count(kid)) {
                    auto fit = first_enum.find(key);
                    if (fit != first_enum.end()
                            && items_equal(fit->second, item)) {
                        // ODR-equal duplicate.
                    } else {
                        error(std::format("duplicate enum '{}'", ename));
                    }
                } else {
                    {   // #438: a placeholder carries its own package and id —
                        // the user-state reset filters by the record's package.
                        SemaEnumInfo ph{};
                        ph.package = cur_package_;
                        ph.def     = kid;
                        // …and its visibility: a reference resolving BEFORE the
                        // defining pass replaces the placeholder must not read a
                        // default private visibility (spurious "private to package"),
                        // exactly as the trait placeholder carries it.
                        ph.vis = read_vis(item);
                        enums_[kid] = std::move(ph);
                    }
                    first_enum[key] = {item};
                }
            } else if (ic == la::TRAIT_DEF) {
                // Pre-register trait names so collect_impl in pass2 can
                // resolve `impl Trait for X` regardless of the iteration
                // order between the impl's file and the trait's defining
                // file. Without this, cross-file impl-of-trait fails when
                // the trait's file is iterated AFTER the impl's file —
                // critical for cross-archive cases where binary-loaded
                // trait packages arrive later in `asts`. collect_trait
                // (pass2) populates the body and treats this pre-existing
                // empty entry as a no-op (see traits_.count(tname) guard).
                // B-mv-03 (declaration-order facet): the placeholder must go
                // under the key `collect_trait` will USE, not always the bare
                // one. A trait whose bare slot is already claimed by a
                // DIFFERENT package's trait will be registered by collect_trait
                // under `pkg::Name` (the B-mv-02 branch below at
                // "bare_taken_by_other"). If pass-0 merely skipped it — which
                // is what the `!traits_.count(tname)` guard alone did — then
                // between pass-0 and that trait's own collect_trait the trait
                // EXISTS UNDER NO KEY AT ALL, and every trait-name resolution
                // in that window silently answers with the OTHER homonym.
                // MEASURED, and this is not hypothetical: `fn f<T: Hash>(…)`
                // written ABOVE `pub trait Hash` in the same package captured
                // `canonical_trait = "Hash"` (the stdlib's) via
                // read_trait_bound_args → canonical_trait_name's
                // not-yet-collected fallback, admitted `i64` into the bound,
                // and died in the MLIR verifier with
                //   'func.call' op 'i64__tag' does not reference a valid function
                // — the exact pre-B-mv-03 defect, reappearing purely because
                // of item order. The failure direction is always PERMISSIVE
                // (a bound admits too much, never too little), so no green
                // corpus could see it: it has to be closed here, at the
                // registration, not sensed downstream.
                // The two passes agree on WHO owns the bare slot because both
                // walk `asts` in the same order and both give it to the
                // incumbent — so a placeholder written qualified here is read
                // back as `predeclared` by collect_trait's duplicate check and
                // is a no-op there, exactly like a bare one.
                if (item.has_key(la::NAME.code)) {
                    auto tname = std::string(str_of(item.get(la::NAME.code)));
                    // #438: a trait is registered under its own identity
                    // (package, name); two packages' same-named traits are two
                    // entries, and no one owns a bare slot.
                    DefId pid = tname.empty() ? DefId{}
                              : defs_.intern(DefKind::Trait, cur_package_, tname);
                    if (pid && !traits_.count(pid)) {
                        SemaTraitInfo placeholder{};
                        // `name` is carried on the placeholder so `impl_key_trait`
                        // can compose the package-qualified IDENTITY from any
                        // registry key structurally — package + name — instead of
                        // guessing at a `::` substring. A placeholder that reached
                        // an identity composition with an empty name would fall
                        // back to the raw key and silently re-open the collision.
                        placeholder.name = tname;
                        placeholder.package = cur_package_;
                        placeholder.predeclared = true;
                        // T1-9: carry IS_PUB on the placeholder too — a
                        // cross-package reference resolving BEFORE the
                        // defining file's collect_trait must not read a
                        // default private visibility (spurious "private to
                        // package" on pub stdlib traits).
                        placeholder.vis = read_vis(item);
                        stamp_trait_def_(placeholder);
                        traits_[pid] = std::move(placeholder);
                    }
                }
            }
        }
    }
    pass0_decl_names_ = nullptr;  // pre-scan set is pass-0 scoped; goes out of scope below

    // Intermediate pass: type aliases and consts (Phase 2). Wait, we execute this FIRST so aliases are known for fn signatures.
    // M5 step 3b: skip ASTs whose collect contributions are already in
    // the symbol tables (installed via SemaCheckerSnapshot at run-time).
    // The snapshot was taken at the end of a previous sema_lower call;
    // those holders are still pinned in `asts` (caller preserves the
    // vector across invocations).
    for (size_t ai = 0; ai < asts.size(); ++ai) {
        // M6.1: delta mode — already processed in a prior call.
        if (ai < delta_start_idx_) continue;
        // M5 step 3b+5: skip ONLY cached binary holders. User asts must
        // re-walk because (a) they may be processed under different
        // SemaOptions (metaprog_mode vs strict) and (b) skipping the
        // final strict pass loses validation errors that should fire.
        {
            bool is_bin = (from_binary_ && ai < from_binary_->size())
                          ? (*from_binary_)[ai] : false;
            if (is_bin &&
                collected_holders_.count(asts[ai].holder())) {
                // containers_ is per-SemaChecker state the cache does NOT
                // carry — a cache-skipped binary module must still register
                // its container declarations (typeof over a library-declared
                // container resolves through containers_ at entry-body time).
                register_container_decls(asts[ai].root_object().as_tiny_map());
                continue;
            }
        }
        cur_ast_idx_ = ai;
        holder_ = asts[ai].holder();
        file_ = (filenames_ && ai < filenames_->size()) ? (*filenames_)[ai] : std::string{};
        cur_unit_key_ = unit_key_for_ast(ai);   // UnitGraph §1.2 — moves WITH file_
        cur_from_binary_ = (from_binary_ && ai < from_binary_->size()) ? (*from_binary_)[ai] : false;
        cur_from_lazy_   = (is_lazy_     && ai < is_lazy_->size())     ? (*is_lazy_)[ai]     : false;
        cur_module_id_   = (module_ids_  && ai < module_ids_->size())  ? (*module_ids_)[ai] : std::string{};
        auto root = asts[ai].root_object().as_tiny_map();
        cur_package_ = read_package_name(root);
        if (!cur_package_.empty() && !cur_module_id_.empty())
            pkg_module_ids_[cur_package_] = cur_module_id_;
        cur_imports_ = build_import_scope(root);
        maybe_inject_implicit_prelude(root, cur_from_binary_);
        index_impl_writes_(root);
        collect_module(root, 2);
    }
    // Second pass: fill in fields, variants, function signatures (Phase 1).
    type_sweep_defers_bounds_ = true;
    defer_omitted_items_ = true;
    for (size_t ai = 0; ai < asts.size(); ++ai) {
        // M6.1: delta mode — already processed in a prior call.
        if (ai < delta_start_idx_) continue;
        // M5 step 3b+5: skip ONLY cached binary holders. User asts must
        // re-walk because (a) they may be processed under different
        // SemaOptions (metaprog_mode vs strict) and (b) skipping the
        // final strict pass loses validation errors that should fire.
        {
            bool is_bin = (from_binary_ && ai < from_binary_->size())
                          ? (*from_binary_)[ai] : false;
            if (is_bin &&
                collected_holders_.count(asts[ai].holder())) continue;
        }
        cur_ast_idx_ = ai;
        holder_ = asts[ai].holder();
        file_ = (filenames_ && ai < filenames_->size()) ? (*filenames_)[ai] : std::string{};
        cur_unit_key_ = unit_key_for_ast(ai);   // UnitGraph §1.2 — moves WITH file_
        cur_from_binary_ = (from_binary_ && ai < from_binary_->size()) ? (*from_binary_)[ai] : false;
        cur_from_lazy_   = (is_lazy_     && ai < is_lazy_->size())     ? (*is_lazy_)[ai]     : false;
        cur_module_id_   = (module_ids_  && ai < module_ids_->size())  ? (*module_ids_)[ai] : std::string{};
        auto root = asts[ai].root_object().as_tiny_map();
        cur_package_ = read_package_name(root);
        if (!cur_package_.empty() && !cur_module_id_.empty())
            pkg_module_ids_[cur_package_] = cur_module_id_;
        cur_imports_ = build_import_scope(root);
        maybe_inject_implicit_prelude(root, cur_from_binary_);
        collect_module(root, 1);
    }
    // An impl that precedes its trait's declaration, collected once every trait is.
    const size_t s_ast = cur_ast_idx_; auto* const s_holder = holder_; const std::string s_file = file_, s_unit = cur_unit_key_;
    const bool s_bin = cur_from_binary_, s_lazy = cur_from_lazy_; const std::string s_mod = cur_module_id_;
    const auto s_imports = cur_imports_; const auto s_line = node_line_; const auto s_span = node_span_;
    const std::string s_ctx = ctx_;
    for (auto& d : std::exchange(impls_before_trait_, {})) {
        cur_ast_idx_ = d.ast; holder_ = asts[d.ast].holder(); file_ = d.file; cur_unit_key_ = d.unit_key;
        cur_from_binary_ = d.from_binary; cur_from_lazy_ = d.from_lazy; cur_module_id_ = d.module_id;
        cur_package_ = d.package; cur_imports_ = d.imports; pending_doc_ = d.doc;
        collect_impl(d.node);
    }
    cur_ast_idx_ = s_ast; holder_ = s_holder; file_ = s_file; cur_unit_key_ = s_unit;
    cur_from_binary_ = s_bin; cur_from_lazy_ = s_lazy; cur_module_id_ = s_mod; cur_imports_ = s_imports;
    node_line_ = s_line; node_span_ = s_span; ctx_ = s_ctx;
    // The bounds phase 1 met, checked once every impl is collected.
    type_sweep_defers_bounds_ = false;
    {
        const auto sctx = ctx_; const auto sfile = file_; const auto sline = node_line_; const auto sspan = node_span_;
        for (auto& d : std::exchange(type_sweep_bounds_, {})) {
            ctx_ = d.ctx; file_ = d.file; node_line_ = d.line; node_span_ = d.span;
            check_type_bounds(d.target, d.tps, d.args);
        }
        ctx_ = sctx; file_ = sfile; node_line_ = sline; node_span_ = sspan;
    }
    cur_package_ = {};

    // Sprint 1.2: detect recursive by-value cycles in struct/enum graph
    // (closes B-it-01 P0 SEGFAULT in mlir_gen register_struct, B-it-02 latent).
    check_recursive_value_types();
    check_copy_impls_();

    // Catalog-sweep: validate trait bounds at definition site (closes
    // B-gn-03 unknown trait, B-gn-04 bound arity).
    check_trait_bounds_well_formed();

    // Catalog-sweep: warn on unused type-params in fn signatures
    // (closes B-gn-07).
    check_unused_generics_in_funcs();

    // Phase 7 slice 12: scan top-level items in user (non-binary) asts
    // for annotations whose name matches a registered metaprog handler
    // trigger; record (ast_idx, offset, trigger) targets for the driver.
    // Done after phase 1 so the handler registry is complete.
    if (!metaprog_handlers_.empty()) {
        std::set<std::string> trigger_names;
        for (const auto& mh : metaprog_handlers_)
            if (mh.trigger != "<missing>") trigger_names.insert(mh.trigger);
        for (size_t ai = 0; ai < asts.size(); ++ai) {
            // M6.1: delta mode — already processed in a prior call.
            if (ai < delta_start_idx_) continue;
            bool is_bin = (from_binary_ && ai < from_binary_->size()) ? (*from_binary_)[ai] : false;
            if (is_bin) continue;
            // M5 step 3b: skip user ASTs already collected in a prior
            // sema_lower call — their metaprog_targets contributions are
            // already in the snapshot we installed at run() top.
            // M5 step 3b+5: skip ONLY cached binary holders. User asts must
        // re-walk because (a) they may be processed under different
        // SemaOptions (metaprog_mode vs strict) and (b) skipping the
        // final strict pass loses validation errors that should fire.
        {
            bool is_bin = (from_binary_ && ai < from_binary_->size())
                          ? (*from_binary_)[ai] : false;
            if (is_bin &&
                collected_holders_.count(asts[ai].holder())) continue;
        }
            // Bind helpers (arr_of/map_of/code_of/str_of) to this ast's holder.
            holder_ = asts[ai].holder();
            auto root = asts[ai].root_object().as_tiny_map();
            if (!root.has_key(la::ITEMS)) continue;
            auto items = arr_of(root.get(la::ITEMS.code));
            std::vector<std::string> pending;
            for (uint64_t i = 0; i < items.size(); ++i) {
                auto item = map_of(items.get(i));
                int32_t ic = code_of(item);
                if (ic == la::ANNOTATION) {
                    auto aname = std::string(str_of(item.get(la::NAME.code)));
                    if (trigger_names.count(aname)) pending.push_back(std::move(aname));
                    continue;
                }
                for (auto& trig : pending) {
                    metaprog_targets_.push_back({
                        ai,
                        static_cast<uint32_t>(item.offset().value()),
                        trig,
                        item.has_key(la::NAME) ? std::string(str_of(item.get(la::NAME.code))) : std::string()
                    });
                    // The item's NAME as well: a deferred check that judges a
                    // TYPE needs to know the type is still waiting for a
                    // handler to run. See check_rel_column_types.
                    if (item.has_key(la::NAME))
                        metaprog_annotated_types_.insert(
                            std::string(str_of(item.get(la::NAME.code))));
                }
                pending.clear();
            }
        }
        // A trigger on a block-local type: the handler reads the item where it
        // stands; what it emits is collected in the item's block (ast_home).
        std::set<std::tuple<size_t, uint32_t, std::string>> seen_local;
        for (const auto& lt : local_annotated_) {
            if (lt.ast_idx >= asts.size() || lt.ast_idx < delta_start_idx_ || lt.sym.empty()) continue;
            holder_ = asts[lt.ast_idx].holder();
            const auto off = static_cast<uint32_t>(lt.item.offset().value());
            for (const auto& ann : lt.annots) {
                std::string aname(str_of(ann.get(la::NAME.code)));
                if (!trigger_names.count(aname) || !seen_local.insert({lt.ast_idx, off, aname}).second) continue;
                metaprog_targets_.push_back({lt.ast_idx, off, aname, lt.sym, lt.home});
                metaprog_annotated_types_.insert(lt.sym);
            }
        }
    }

    // B-at-01: cross-module unknown-annotation warning. Now that the full
    // trigger registry AND all annotation-type datatypes are known, walk
    // every top-level user-AST `#[name]` and warn if `name` is neither a
    // builtin attribute, a registered metaprog-handler trigger, nor an
    // `#[annotation]` datatype.
    {
        using namespace sema_detail;
        std::set<std::string> trigger_names;
        for (const auto& mh : metaprog_handlers_)
            if (mh.trigger != "<missing>") trigger_names.insert(mh.trigger);
        std::set<std::string> annotation_type_names;
        for (auto& [d, dt] : datatypes_)
            if (dt.is_annotation_type)
                annotation_type_names.insert(defs_[d].name);   // #438: the name is a field
        for (size_t ai = 0; ai < asts.size(); ++ai) {
            // M6.1: delta mode — already processed in a prior call.
            if (ai < delta_start_idx_) continue;
            bool is_bin = (from_binary_ && ai < from_binary_->size())
                          ? (*from_binary_)[ai] : false;
            if (is_bin) continue;
            // M5 step 3b: skip cached user ASTs (their unknown-attr diags
            // were emitted by the original sema_lower call).
            // M5 step 3b+5: skip ONLY cached binary holders. User asts must
        // re-walk because (a) they may be processed under different
        // SemaOptions (metaprog_mode vs strict) and (b) skipping the
        // final strict pass loses validation errors that should fire.
        {
            bool is_bin = (from_binary_ && ai < from_binary_->size())
                          ? (*from_binary_)[ai] : false;
            if (is_bin &&
                collected_holders_.count(asts[ai].holder())) continue;
        }
            holder_ = asts[ai].holder();
            auto root = asts[ai].root_object().as_tiny_map();
            if (!root.has_key(la::ITEMS)) continue;
            auto items = arr_of(root.get(la::ITEMS.code));
            for (uint64_t i = 0; i < items.size(); ++i) {
                auto item = map_of(items.get(i));
                if (code_of(item) != la::ANNOTATION) continue;
                auto aname = std::string(str_of(item.get(la::NAME.code)));
                if (aname.empty() || tool_attr_(item)) continue;
                if (attr_builtin_targets(aname) != 0) continue;
                if (trigger_names.count(aname))         continue;
                if (annotation_type_names.count(aname)) continue;
                node_line_ = get_line(item);
                node_span_ = get_span(item);
                ctx_.clear();
                unknown_attribute_(aname);
            }
        }
        // The same over a body's statement items. A handler trigger there is
        // refused unless it stands on a block-local type (local_annotated_).
        std::set<uint64_t> on_local_type;
        for (const auto& lt : local_annotated_)
            for (const auto& ann : lt.annots) on_local_type.insert(ann.offset().value());
        for (auto& [ai, ann] : local_annots_) {
            if (ai >= asts.size()) continue;
            holder_ = asts[ai].holder();
            auto aname = std::string(str_of(ann.get(la::NAME.code)));
            node_line_ = get_line(ann);
            node_span_ = get_span(ann);
            if (aname.empty() || tool_attr_(ann) || attr_builtin_targets(aname) != 0 || annotation_type_names.count(aname)) continue;
            ctx_.clear();
            if (trigger_names.count(aname)) {
                if (!on_local_type.count(ann.offset().value()))
                    error(std::format("the attribute `#[{}]` on a block-local item other than a type is not "
                                      "supported yet", aname));
            }
            else
                unknown_attribute_(aname);
        }
        // Every other position: a field, a variant, a parameter, a match arm, a
        // statement of a body with no block-local item. rustc refuses an unknown
        // attribute wherever it stands; a handler trigger runs on an item only.
        // The item lists judged above or by their own pass (module, impl,
        // trait, extern block, a schema's fields) and quote templates are not judged.
        // A handler's helper attribute (`attributes(rel)`) is known inside the
        // item that handler's trigger stands on, as a Rust derive's helper.
        std::set<std::pair<size_t, uint64_t>> judged;
        for (auto& [ai, ann] : local_annots_) judged.insert({ai, ann.offset().value()});
        std::map<std::string, std::vector<std::string>> helpers_of;
        for (const auto& mh : metaprog_handlers_)
            for (const auto& h : mh.helpers) helpers_of[mh.trigger].push_back(h);
        for (size_t ai = delta_start_idx_; ai < asts.size(); ++ai) {
            if (from_binary_ && ai < from_binary_->size() && (*from_binary_)[ai]) continue;
            holder_ = asts[ai].holder();
            std::function<void(writ::AnyVal, bool, int, const std::set<std::string>&)> walk =
                [&](writ::AnyVal v, bool items_judged, int depth, const std::set<std::string>& hs) {
                if (depth > 512 || v.is_null() || !v.is_pointer()) return;
                if (av_is_array_(v)) {
                    writ::ArrayView a(v, nullptr);
                    std::set<std::string> next = hs;   // + the helpers of the triggers before an element
                    for (uint64_t i = 0; i < a.size(); ++i) {
                        TinyMapView e = map_of(a.get(i));
                        if (e.is_null() || code_of(e) != la::ANNOTATION) {
                            walk(a.get(i), false, depth + 1, next);
                            if (e.is_null() || (code_of(e) != la::DOC_LINE_LIT && code_of(e) != la::DOC_BLOCK_LIT)) next = hs;
                            continue;
                        }
                        auto aname = std::string(str_of(e.get(la::NAME.code)));
                        if (auto h = helpers_of.find(aname); h != helpers_of.end()) next.insert(h->second.begin(), h->second.end());
                        if (items_judged || judged.count({ai, e.offset().value()})) continue;
                        if (aname.empty() || hs.count(aname) || tool_attr_(e) || attr_builtin_targets(aname) != 0 ||
                            annotation_type_names.count(aname)) continue;
                        node_line_ = get_line(e);
                        node_span_ = get_span(e);
                        ctx_.clear();
                        if (trigger_names.count(aname))
                            error(std::format("`#[{}]` runs on an item: on a field, a variant, a parameter, an arm or "
                                              "a statement it would do nothing", aname));
                        else
                            unknown_attribute_(aname);
                    }
                    return;
                }
                TinyMapView n = map_of(v);
                if (n.is_null()) return;
                const auto c = code_of(n);
                if (c == la::QUOTE_ITEM || c == la::QUOTE_EXPR || c == la::QUOTE_TY || c == la::REPEAT_GROUP) return;
                const bool own_pass = c == la::IMPL_BLOCK || c == la::TRAIT_DEF || c == la::EXTERN_BLOCK;
                const bool schema = c == la::SCHEMA_DEF || c == la::SCHEMA_ENUM_DEF;   // its fields' own vocabulary
                const uint64_t bits = n.bitmap();
                for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
                    if ((bits & (1ull << k)) && k != la::CODE.code)
                        walk(n.get(k), schema || (own_pass && k == la::ITEMS.code), depth + 1, hs);
            };
            auto root = asts[ai].root_object().as_tiny_map();
            const uint64_t rbits = root.bitmap();
            const std::set<std::string> none;
            for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
                if ((rbits & (1ull << k)) && k != la::CODE.code) walk(root.get(k), k == la::ITEMS.code, 1, none);
        }
    }

    // Final pass: simplify all collected types (resolve concrete associated types).
    simplify_all_types();

    // Deferred check: verify supertrait impls are satisfied for all trait impls.
    // Deferred because impl Foo for T and impl Super for T may appear in any order.
    check_supertrait_impls();

    // Same reason: a rel column's type must be hashable, and `impl Hash for T`
    // may follow the trait that names T as a column (ADR 0024 S1/S2).
    check_rel_column_types();

    // G3-tg-03: structural auto-Copy. After manual `impl Copy` entries are
    // collected, walk structs_ once more and promote any non-Drop struct
    // whose every field is itself Copy. Closes the most surprising Logos-
    // vs-Rust divergence for porting scalar-only structs.
    compute_auto_copy_types();

    // `where <concrete type>: Trait` must hold (E0277); Copy is decided above.
    check_concrete_where_();
    // ... and no two impls of one trait may apply to one type (E0119).
    check_impl_overlap_();
    check_orphan_rule_();
    check_receivers_();

    // M5 step 3b+5: record only BINARY holders. User holders intentionally
    // skipped — user ASTs must re-walk every call so strict-mode validation
    // fires for them (e.g. fail-tests expecting "unknown type" diags) and
    // mutation-prone tables like module_consts_/funcs_ don't grow stale
    // user entries that would conflict on re-add.
    for (size_t ai = 0; ai < asts.size(); ++ai) {
        // M6.1: don't reset delta_start tracking for already-processed
        // asts (their holders are already in collected_holders_).
        if (ai < delta_start_idx_) continue;
        bool is_bin = (from_binary_ && ai < from_binary_->size())
                      ? (*from_binary_)[ai] : false;
        if (is_bin) {
            collected_holders_.insert(asts[ai].holder());
        } else if (cache_ && cache_->keep_user_state()) {
            // M6.1: in delta mode, also pin user holders so subsequent
            // sema_lower calls skip them in collect (same as binary).
            // user_holders_ marks them as user-origin for reset_user_state.
            collected_holders_.insert(asts[ai].holder());
            user_holders_.insert(asts[ai].holder());
        }
    }
}

void SemaChecker::simplify_all_types() {
    for (auto& [name, info] : structs_) {
        for (auto& f : info.fields) f.type = subst_type_sema(f.type, {});
    }
    for (auto& [name, info] : enums_) {
        for (auto& v : info.variants) {
            for (auto& pt : v.payload_types) pt = subst_type_sema(pt, {});
        }
    }
    auto simplify_fn = [&](SemaFuncInfo& fi) {
        if (fi.from_archive) return;
        for (auto& pt : fi.param_types) pt = subst_type_sema(pt, {});
        fi.ret_type = subst_type_sema(fi.ret_type, {});
    };
    for (auto& [name, info] : funcs_.materialized()) simplify_fn(info);
    for (auto& [name, info] : generic_funcs_.materialized()) simplify_fn(info);
    for (auto& [name, entry] : type_aliases_)
        entry.type = subst_type_sema(entry.type, {});
    for (auto& [name, t] : module_consts_)
        t = subst_type_sema(t, {});
    for (auto& [key, entry] : assoc_const_impls_)
        if (entry.type) entry.type = subst_type_sema(entry.type, {});
    // Bug 1 fix: simplify each impl's associated types as well (projections in
    // them normalize now that every impl is collected).
    for (auto& [node, items] : impl_items_by_node_)
        for (auto& item : items.types)
            if (item.type) item.type = subst_type_sema(item.type, {});
}

std::string SemaChecker::read_package_name(TinyMapView mod) { return module_package_name(mod, holder_); }
std::string module_package_name(TinyMapView mod, writ::MemHolder* h) {
    auto str = [&](writ::AnyVal av) { return av.is_null() ? std::string() : std::string(sema_detail::StringView(av, h).view()); };
    if (!mod.has_key(la::NAME)) return {};
    std::string name = str(mod.get(la::NAME.code));
    if (mod.has_key(la::mod::PATH_PARTS)) {
        auto parts = sema_detail::ArrayView(mod.get(la::mod::PATH_PARTS.code), h);
        for (uint64_t i = 0; i < parts.size(); ++i) {
            auto part = logos::writ::as_tinymap(parts.get(i), h);
            if (!part.has_key(la::NAME)) continue;
            name += ".";
            name += str(part.get(la::NAME.code));
        }
    }
    return name;
}

void SemaChecker::check_pub_access(const Visibility& vis, const std::string& def_package,
                                   std::string_view item_name, const std::string& def_module_id) {
    if (def_package.empty() || cur_package_.empty()) return;  // no scope context
    if (def_package == cur_package_) return;                  // own package: always OK
    if (!is_accessible_from(vis, def_module_id, cur_package_, cur_module_id_))
        error(vis_denial_(vis, item_name, def_package));
}

// rustc E0603's "is private", naming the scope that admits the item.
std::string SemaChecker::vis_denial_(const Visibility& vis, std::string_view item_name,
                                     const std::string& def_package) const {
    if (vis.scope == def_package) return std::format("'{}' is private to package '{}'", item_name, def_package);
    if (vis.scope.empty())
        return std::format("'{}' is private to its module (declared in package '{}')", item_name, def_package);
    return std::format("'{}' is private to package '{}' (declared in package '{}')", item_name, vis.scope,
                       def_package);
}

// A struct with a private field is built only inside its package — by a
// literal `S { .. }` or a tuple constructor `S(..)` (Rust E0451 / E0423).
void SemaChecker::check_ctor_fields_pub_(const SemaStructInfo& si, std::string_view sname) {
    if (si.package.empty() || cur_package_.empty() || si.package == cur_package_) return;
    for (auto& f : si.fields) {
        if (!is_accessible_from(f.vis, si.module_id, cur_package_, cur_module_id_)) {
            error(std::format("cannot construct '{}' from package '{}': field '{}' is private",
                              sname, cur_package_, f.name));
            return;
        }
    }
}

// RPIT-BOUND (2026-09-12b). Prose in PROBES.md, "RPIT bound".
void SemaChecker::check_impl_trait_ret_bound(writ::TinyMapView ret_node,
                                             TypeRef hidden,
                                             std::string_view fn_name) {
    if (!hidden) return;
    auto hk = TypeRef(hidden).kind();
    if (hk == LogosType::Kind::Error || hk == LogosType::Kind::Never) return;
    // Unsubstituted hidden type ⇒ the CALLER's obligation (`mentions_tv`).
    std::function<bool(TypeRef)> unresolved = [&](TypeRef t) -> bool {
        if (!t) return false;
        auto k = TypeRef(t).kind();
        if (k == LogosType::Kind::TypeVar || k == LogosType::Kind::AssocType ||
            k == LogosType::Kind::InferredType || k == LogosType::Kind::ConstVar ||
            k == LogosType::Kind::CfgSlotType || k == LogosType::Kind::ImplTrait)
            return true;
        if (TypeRef(t).pointee() && unresolved(TypeRef(t).pointee())) return true;
        if (TypeRef(t).elem()    && unresolved(TypeRef(t).elem()))    return true;
        for (auto a : TypeRef(t).type_args())      if (unresolved(a)) return true;
        for (auto e : TypeRef(t).tuple_elems())    if (unresolved(e)) return true;
        for (auto c : TypeRef(t).closure_params()) if (unresolved(c)) return true;
        if (TypeRef(t).closure_ret() && unresolved(TypeRef(t).closure_ret())) return true;
        return false;
    };
    if (unresolved(hidden)) return;
    // Identity/is_fn_family/signature come from read_trait_bound_args, never
    // re-derived here (key_identity_lint).
    TraitBound tb;
    tb.trait_name = trait_slot_name_(ret_node);
    if (tb.trait_name.empty()) return;
    read_trait_bound_args(ret_node, tb);
    logos::probe::census("rpitbound.checked");
    TypeParam tp;
    tp.name = "impl " + tb.trait_name;
    tp.bounds.push_back(std::move(tb));
    read_impl_more_bounds_(ret_node, tp);
    check_type_bounds(std::string(fn_name), {tp}, {hidden});
}

// `impl A + B + 'a`: the bounds after the first (SUPERS) — each trait bound
// joins `tp.bounds`, each lifetime `tp.lifetime_outlives`, as for `T: A + B + 'a`.
void SemaChecker::read_impl_more_bounds_(writ::TinyMapView impl_node, TypeParam& tp) {
    if (!impl_node.has_key(la::SUPERS)) return;
    auto sup = map_of(impl_node.get(la::SUPERS.code));
    if (!sup.has_key(la::ITEMS)) return;
    auto items = arr_of(sup.get(la::ITEMS.code));
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto it = map_of(items.get(i));
        if (code_of(it) == la::LIFETIME_PARAM) {
            tp.lifetime_outlives.emplace_back(str_of(it.get(la::NAME.code)));
            continue;
        }
        TraitBound tb;
        tb.trait_name = std::string(str_of(it.get(la::NAME.code)));
        if (tb.trait_name.empty()) continue;
        read_trait_bound_args(it, tb);
        tp.bounds.push_back(std::move(tb));
    }
}

void SemaChecker::check_type_bounds(const std::string& target_name,
                           const std::vector<TypeParam>& type_params,
                           const std::vector<TypeRef>& args) {
    if (type_params.empty()) return;
    if (type_sweep_defers_bounds_ && !bounds_probe_) {
        bounds_probe_ = true; bounds_probe_ok_ = true;
        check_type_bounds(target_name, type_params, args);
        bounds_probe_ = false;
        if (!bounds_probe_ok_)
            type_sweep_bounds_.push_back({target_name, type_params, args, ctx_, file_, node_line_, node_span_});
        return;
    }
    // C-INF: an open integer variable in an argument defers the whole check to
    // its solution (lit_close_fn_); a quiet probe judges the default, i32.
    for (auto a : args) {
        if (!has_lit_var_(a)) continue;
        std::vector<TypeRef> z;
        bool open = false;
        for (auto b : args) {
            b = lit_zonk_(b);
            open = open || has_lit_var_(b);
            z.push_back(b);
        }
        if (!open) return check_type_bounds(target_name, type_params, z);
        if (!bounds_probe_) {
            lit_deferred_bounds_.push_back({target_name, type_params, std::move(z), ctx_, file_, node_line_, node_span_});
            return;
        }
        for (auto& b : z) b = lit_peek_default_(b);
        return check_type_bounds(target_name, type_params, z);
    }
    // An open callable — a generic fn item used as a value, `f` = `f::<?i>` —
    // meeting `F: Fn(A…) -> R` has its signature unified with the bound's: that
    // is how its own type arguments are solved (rustc deduces them from the
    // obligation). The bound itself is then checked below, on the solution.
    {
        SemaSubst cs;
        for (size_t j = 0; j < type_params.size() && j < args.size(); ++j)
            if (args[j]) cs[type_params[j].name] = args[j];
        for (size_t i = 0; i < args.size() && i < type_params.size(); ++i) {
            TypeRef a = zonk_(args[i]);
            if (!a || !has_infer_var_(a) || !LogosType::is_fn_value_kind(TypeRef(a).kind())) continue;
            const auto ps = TypeRef(a).closure_params();
            for (auto& b : type_params[i].bounds) {
                if (!b.is_fn_family || b.fn_params.size() != ps.size()) continue;
                for (size_t q = 0; q < ps.size(); ++q)
                    if (b.fn_params[q]) infer_unify_(ps[q], subst_type_sema(b.fn_params[q], cs));
                if (b.fn_ret && TypeRef(a).closure_ret())
                    infer_unify_(TypeRef(a).closure_ret(), subst_type_sema(b.fn_ret, cs));
            }
        }
    }
    // ADR 0030 S8 row 6: an open INFERENCE variable (`?iN`, a method generic a
    // later use fixes — `"42".parse().unwrap()` under `let v: Vec<i32>`) defers
    // the check to its solution, at the function's close (infer_close_fn_):
    // the solved type must meet the bound there, or rustc's E0277 — never a
    // deferral to mono, which has no way to refuse it.
    for (auto a : args) {
        if (!has_infer_var_(a)) continue;
        std::vector<TypeRef> z;
        bool open = false;
        for (auto b : args) {
            b = zonk_(b);
            open = open || has_infer_var_(b);
            z.push_back(b);
        }
        if (!open) return check_type_bounds(target_name, type_params, z);
        if (!bounds_probe_)
            infer_deferred_bounds_.push_back({target_name, type_params, std::move(z), ctx_, file_, node_line_, node_span_});
        return;
    }
    bool has_variadic = type_params.back().is_variadic;
    size_t non_variadic_count = type_params.size() - (has_variadic ? 1 : 0);

    // Map THIS call's type-params to their concrete args. A parametrized bound
    // `I: Iterator<T>` whose type-arg is ANOTHER of the fn's type-params (`T`)
    // must be checked against T's actual value (e.g. turbofish `T=i32`), not
    // the bare TypeVar — else it defers to mono where a layout mismatch
    // silently miscompiles (`iter_take::<SliceIter<i32>, i32>`: SliceIter impls
    // Iterator<&i32>, body wants Iterator<i32> → niche/tagged Option mismatch →
    // runtime infinite loop). Substituting closes the deferral so the mismatch
    // is a compile error here.
    SemaSubst call_subst;
    for (size_t j = 0; j < type_params.size() && j < args.size(); ++j)
        if (args[j]) call_subst[type_params[j].name] = args[j];

    for (size_t i = 0; i < args.size(); ++i) {
        if (i >= type_params.size() && !has_variadic) break;

        const auto& tp = (has_variadic && i >= non_variadic_count)
                         ? type_params.back()
                         : type_params[i];

        auto concrete = args[i];
        if (!concrete) continue;
        TypeRef cv{concrete};
        if (cv.kind() == LogosType::Kind::Error) continue;
        // ADR 0053 W6: an `impl Tr` argument in a signature's return type (`-> H<impl Tr>`) is not an
        // opaque type yet; its written bounds, the sink's entry for its position, answer the bound.
        if (cv.kind() == LogosType::Kind::ImplTrait && rpit_bounds_sink_) {
            size_t after = 0;
            for (size_t j = i; j < args.size(); ++j) after += count_impl_positions_(args[j]);
            if (after > rpit_bounds_sink_->size()) continue;
            const auto& own = (*rpit_bounds_sink_)[rpit_bounds_sink_->size() - after].bounds;
            auto same_sig = [&](const TraitBound& b) {
                for (auto& o : own)
                    if (o.is_fn_family && o.fn_params.size() == b.fn_params.size() &&
                        (!o.fn_ret == !b.fn_ret) && (!o.fn_ret || types_equal(o.fn_ret, subst_type_sema(b.fn_ret, call_subst))) &&
                        std::equal(o.fn_params.begin(), o.fn_params.end(), b.fn_params.begin(),
                                   [&](TypeRef x, TypeRef y) { return types_equal(x, subst_type_sema(y, call_subst)); }))
                        return true;
                return false;
            };
            for (auto& bound : tp.bounds) {
                if (bound.trait_name == "Sized") continue;
                if (!assumed_bound_implies_(own, bound_identity_(bound)))
                    error(std::format("'{}': type '{}' does not implement trait '{}' required by parameter '{}' (E0277)",
                                      target_name, type_display(concrete), bound.trait_name, tp.name));
                else if (bound.is_fn_family && !same_sig(bound))
                    error(std::format("'{}': the signature of '{}' does not match the `{}` bound of parameter '{}' (E0271)",
                                      target_name, type_display(concrete), bound.trait_name, tp.name));
            }
            continue;
        }
        // ── THE LIFETIME HALF OF A TYPE-PARAMETER BOUND (upstream E0310) ──
        // `T: 'static` instantiated with a type that carries a NAMED
        // non-'static lifetime anywhere inside it is refused, at every one of
        // this arm's instantiation sites (generic call, method call, struct
        // and enum literal, struct/enum type instantiation).
        //
        // ⚠ SOUNDNESS CAVEAT — this arm is INCOMPLETE, never over-strict. An
        // ELIDED lifetime is NOT a violation: `&ZERO` for a `static ZERO` is
        // `'static` and its spelling carries no name. Refusing the elided case
        // refuses that legal program; accepting it misses an illegal one whose
        // reference is to a local. Separating the two needs the region the
        // elision RESOLVES TO, which no predicate at this site has.
        // A type argument that still mentions a TypeVar is left alone as well:
        // the obligation is then the CALLER's, and the caller's own
        // `lifetime_outlives` is not in scope here.
        if (!tp.lifetime_outlives.empty()) {
            // ── THE CALLER-ENV HALF (upstream E0310/E0311) ──────────────
            // The type argument is a BARE TypeVar: the callee's `T: 'x` is
            // not this function's obligation, it is the CALLER's, and until
            // `current_type_lt_outlives_` existed the caller's own env was in
            // scope nowhere, so the bound was checked by nobody.
            //
            // AT A CALL the borrow checker decides (type_test_call_): it has the
            // region the call binds and the caller's region graph. For a TYPE's
            // well-formedness the test stays "the caller declares some
            // type-outlives bound" — incomplete, never over-strict.
            if (cv.kind() == LogosType::Kind::TypeVar) {
                std::string tvn(cv.type_var_name());
                auto eit = current_type_lt_outlives_.find(tvn);
                bool declared = eit != current_type_lt_outlives_.end() &&
                                !eit->second.empty();
                // `Self` inside a trait's DEFAULT body outlives the trait's own
                // lifetime parameters (rustc accepts `check_bound::<'a, Self>`
                // in `trait T<'a>` — regions-infer-bound-from-trait-self).
                if (!declared && tvn == "Self" && !current_impl_lifetime_params_.empty()) {
                    const auto& need = tp.lifetime_outlives;
                    declared = std::all_of(need.begin(), need.end(), [&](const std::string& l) {
                        return std::find(current_impl_lifetime_params_.begin(),
                                         current_impl_lifetime_params_.end(), l) !=
                               current_impl_lifetime_params_.end();
                    });
                }
                // At a call the bound is the borrow checker's type test (type_test_call_), which
                // knows the region the call binds; this rule stays for a type's well-formedness.
                if (tp_outlives_at_call_) declared = true;
                if (!declared) {
                    if (bounds_probe_) bounds_probe_ok_ = false;
                    else error(std::format(
                        "call to '{}': the parameter type '{}' may not live "
                        "long enough — '{}' requires `{}: {}` and the caller "
                        "does not declare it",
                        target_name, tvn, tp.name, tp.name,
                        tp.lifetime_outlives.front()));
                    continue;
                }
            }
            auto lt_norm = [](std::string_view s) {
                std::string r{s};
                if (!r.empty() && r[0] == '\'') r.erase(0, 1);
                return r;
            };
            std::function<bool(TypeRef)> mentions_tv_lt = [&](TypeRef t) -> bool {
                if (!t) return false;
                if (t.kind() == LogosType::Kind::TypeVar) return true;
                if (t.pointee() && mentions_tv_lt(t.pointee())) return true;
                if (t.elem()    && mentions_tv_lt(t.elem()))    return true;
                for (auto a : t.type_args())      if (mentions_tv_lt(a)) return true;
                for (auto e : t.tuple_elems())    if (mentions_tv_lt(e)) return true;
                for (auto c : t.closure_params()) if (mentions_tv_lt(c)) return true;
                if (t.closure_ret() && mentions_tv_lt(t.closure_ret())) return true;
                return false;
            };
            std::vector<std::string> named_lts;
            std::function<void(TypeRef)> collect_lts = [&](TypeRef t) {
                if (!t) return;
                auto k = t.kind();
                if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef)
                    named_lts.push_back(lt_norm(t.lifetime()));
                for (auto& la : t.lifetime_args()) named_lts.push_back(lt_norm(la));
                if (t.pointee()) collect_lts(t.pointee());
                if (t.elem())    collect_lts(t.elem());
                for (auto a : t.type_args())      collect_lts(a);
                for (auto e : t.tuple_elems())    collect_lts(e);
                for (auto c : t.closure_params()) collect_lts(c);
                if (t.closure_ret()) collect_lts(t.closure_ret());
            };
            if (!mentions_tv_lt(cv)) {
                collect_lts(cv);
                for (auto& lb : tp.lifetime_outlives) {
                    if (lt_norm(lb) != "static") continue;
                    for (auto& got : named_lts) {
                        if (got.empty()) logos::probe::census("st.tpbound.empty");
                        // PROBE st* (2026-09-01p): an EMPTY region is a body borrow, not 'static.
                        if (got.empty() && !logos::probe::on("sttpempty")) continue;
                        // An inference region (a `let` annotation's elided slot) is the borrow checker's too.
                        if (lt_is_call_inst("'" + got)) continue;
                        if (got == "static") continue;
                        if (bounds_probe_) { bounds_probe_ok_ = false; break; }
                        error(std::format("call to '{}': type argument '{}' has "
                              "lifetime '{}' but the type parameter '{}' requires "
                              "`{}: 'static`",
                              target_name, type_display(concrete), got,
                              tp.name, tp.name));
                        break;
                    }
                }
            }
        }
        // A type-expression that still MENTIONS a TypeVar anywhere (`&T`,
        // `[T;0]`, `&[T]`, `EnumPair<T>`, `(T,U)`, …) is not decidable here:
        // its trait-satisfaction depends on what the TypeVar becomes after
        // monomorphisation. Defer to mono — where the per-method
        // `where_type_bounds` gate (and impl-type-param bounds) re-check the
        // SUBSTITUTED form. The old test only deferred a *bare* top-level
        // TypeVar, so a default-method body like `fn max() where Item: Ord`
        // synthesised for `impl<T> Iterator<&T> for VecIter<T>` couldn't
        // assume `&T: Ord` and wrongly errored at the `iter_max::<_,&T>`
        // call. Generalises the assume-the-where-clause mechanism from bare
        // `T` to any TypeVar-bearing subject. (Struct/enum kinds also fell
        // through to error when the generic itself had no impl, e.g.
        // `EnumPair<T>: Ord` — same class, same cure.)
        // NOT GENERAL ENOUGH — decided before the TypeVar deferral below: it
        // does not depend on what the type variables become.
        // (A CLOSURE returning its parameter is the BIR's "lifetime may not live
        // long enough", which is rustc's wording for a closure; this sentence
        // is rustc's for a fn item / fn pointer.)
        if (LogosType::is_fn_value_kind(cv.kind())) {
          const std::string concrete_str = type_str(cv);
          for (auto& bound : tp.bounds) {
            if (!bound.is_fn_family) continue;
            if (bound.fn_ret && TypeRef(bound.fn_ret).kind() == LogosType::Kind::TypeVar) {
                auto got = cv.closure_params();
                TypeRef gr = cv.closure_ret();
                for (size_t q = 0; q < bound.fn_params.size() && q < got.size(); ++q) {
                    TypeRef bp = bound.fn_params[q];
                    if (!bp || (bp.kind() != LogosType::Kind::Ref && bp.kind() != LogosType::Kind::MutRef) ||
                        !(bp.lifetime().empty() || bp.lifetime() == "'_" || lt_is_minted(bp.lifetime())))
                        continue;
                    TypeRef gp = got[q];
                    if (!gp || !gr) continue;
                    const bool same_tv = gr.kind() == LogosType::Kind::TypeVar &&
                                         gp.kind() == LogosType::Kind::TypeVar &&
                                         std::string_view(gr.type_var_name()) == std::string_view(gp.type_var_name());
                    const bool ret_ref_from_arg =
                        (gr.kind() == LogosType::Kind::Ref || gr.kind() == LogosType::Kind::MutRef) &&
                        (gp.kind() == LogosType::Kind::Ref || gp.kind() == LogosType::Kind::MutRef) &&
                        got.size() == 1 && gr.lifetime() == gp.lifetime();
                    if (same_tv || ret_ref_from_arg) {
                        if (bounds_probe_) { bounds_probe_ok_ = false; break; }
                        error(std::format("'{}': implementation of `FnOnce` is not general enough — `{}` "
                                          "returns (a borrow from) its argument, and `{}` cannot name the "
                                          "higher-ranked region of `{}`",
                                          target_name, concrete_str, type_display(bound.fn_ret), type_display(bp)));
                        break;
                    }
                }
            }
          }
        }
        {
            std::function<bool(TypeRef)> mentions_tv = [&](TypeRef t) -> bool {
                if (!t) return false;
                if (t.kind() == LogosType::Kind::TypeVar && !is_opaque_(t)) return true;   // an opaque type is rigid
                // A projection of a variable (`O::Item`) is as open as the variable.
                if (t.kind() == LogosType::Kind::AssocType && mentions_tv(t.assoc_base())) return true;
                if (t.pointee() && mentions_tv(t.pointee())) return true;
                if (t.elem()    && mentions_tv(t.elem()))    return true;
                for (auto a : t.type_args())     if (mentions_tv(a)) return true;
                for (auto e : t.tuple_elems())   if (mentions_tv(e)) return true;
                for (auto p : t.closure_params())if (mentions_tv(p)) return true;
                if (t.closure_ret() && mentions_tv(t.closure_ret())) return true;
                return false;
            };
            // A BARE type parameter of the scope being checked is decided HERE,
            // against that scope's bounds (rustc checks a generic body once, under
            // its declared env): `Vec<T>::clone()` with an unbounded `T` is E0599
            // even when every instantiation has `T: Clone`. Anything else that
            // mentions a type variable still waits for mono.
            // A TYPE's arguments (`Flatten<Self, T>` in a signature) still wait:
            // a signature is resolved at collect, before its where-clause env.
            // KEY-IDENTITY: a type parameter's name in the scope being checked — not an entity name.
            const bool scope_param = (!bounds_of_type_ && cv.kind() == LogosType::Kind::TypeVar &&
                                      current_type_params_.count(std::string(cv.type_var_name())) &&
                                      !current_variadic_tps_.count(std::string(cv.type_var_name()))) ||
                                     is_opaque_(cv);
            if (mentions_tv(cv) && !scope_param) continue;   // defer until mono
        }
        if (cv.kind() == LogosType::Kind::AssocType) continue; // deferred (bounds checked via trait decl)
        if (cv.kind() == LogosType::Kind::CfgSlotType) continue; // deferred — concrete type known after CFG substitution

        std::string concrete_str = type_str_regions_erased(concrete);   // impl keys carry no regions
        // The key spells the unit type `void`; a diagnostic names it as Rust does.
        const std::string concrete_diag = [&] { TypeStrRegionsErased e; return type_display(concrete); }();
        std::string unwrapped_name;
        if ((cv.kind() == LogosType::Kind::Ptr || cv.kind() == LogosType::Kind::Ref || cv.kind() == LogosType::Kind::MutRef) && cv.pointee()) {
            TypeRef iv = cv.pointee();
            // Every REFERENCE layer (`&&D` at `T: Eq` is Rust's
            // `impl PartialEq<&B> for &A` applied twice); a raw pointer stays one.
            while (cv.kind() != LogosType::Kind::Ptr && iv &&
                   (iv.kind() == LogosType::Kind::Ref || iv.kind() == LogosType::Kind::MutRef) &&
                   iv.pointee())
                iv = iv.pointee();
            if (iv.kind() == LogosType::Kind::Struct)
                unwrapped_name = concrete_struct_name(iv);
        } else if (cv.kind() == LogosType::Kind::Struct) {
            unwrapped_name = concrete_struct_name(concrete);
        }

        // Bounds on the bound's associated types (`T: Tr<A: B>`, `where T::A: B`):
        // the projection the argument's impl names must meet them (rustc E0277).
        // One the impl does not name yet (a generic argument) is not decided here.
        for (auto& bound : tp.bounds) {
            if (bound.assoc_bounds.empty()) continue;
            const SemaTraitInfo* bti = bound.trait_def ? trait_info(bound.trait_def) : resolve_trait(bound.trait_name);
            if (!bti) continue;
            std::vector<TypeRef> bargs;
            for (auto& ta : bound.type_args)
                bargs.push_back(ta ? subst_type_sema(TypeRef(ta), call_subst) : TypeRef(ta));
            for (auto& [an, inner] : bound.assoc_bounds) {
                TypeRef proj = project_assoc_(defs_.path(bti->def), concrete, bargs, an);
                // A parameter of the calling scope: its own bounds answer
                // (`U: Tr<A = X>` names the type; `U: Tr<A: B>` or a folded
                // `where U::A: B` states the bound).
                const std::vector<TraitBound>* caller_assoc = nullptr;
                if (!proj && TypeRef(concrete).kind() == LogosType::Kind::TypeVar) {
                    // KEY-IDENTITY: a type parameter's name in the scope being checked — not an entity name.
                    auto cit = current_type_bounds_.find(std::string(TypeRef(concrete).type_var_name()));
                    if (cit != current_type_bounds_.end())
                        for (auto& cb : cit->second) {
                            if (bound_identity_(cb) != bound_identity_(bound)) continue;
                            for (auto& [en, et] : cb.assoc_eqs) if (en == an && et) proj = et;
                            for (auto& [cn, cv] : cb.assoc_bounds) if (cn == an) caller_assoc = &cv;
                        }
                    if (!proj && !caller_assoc) caller_assoc = &no_bounds_;
                }
                if (caller_assoc) {
                    for (auto& ib : inner) {
                        if (assumed_bound_implies_(*caller_assoc, bound_identity_(ib))) continue;
                        if (bounds_probe_) { bounds_probe_ok_ = false; continue; }
                        error(std::format("'{}': the trait bound `{}::{}: {}` is not satisfied, required by the bound `{}::{}: {}` (E0277)",
                                          target_name, type_display(concrete), an, ib.trait_name, tp.name, an, ib.trait_name));
                    }
                    continue;
                }
                if (!proj || TypeRef(proj).kind() == LogosType::Kind::AssocType || obl::mentions_generic(proj, {}))
                    continue;
                for (auto& ib : inner) {
                    std::vector<TypeRef> iargs;
                    for (auto& ta : ib.type_args)
                        iargs.push_back(ta ? subst_type_sema(TypeRef(ta), call_subst) : TypeRef(ta));
                    if (obl::select(obl_table_now_(), obl_env_(), bound_identity_(ib), proj, iargs).holds())
                        continue;
                    if (bounds_probe_) { bounds_probe_ok_ = false; continue; }
                    error(std::format("'{}': the trait bound `{}: {}` is not satisfied, required by the bound `{}::{}: {}` (E0277)",
                                      target_name, type_display(proj), ib.trait_name, tp.name, an, ib.trait_name));
                }
            }
        }
        for (auto& bound : tp.bounds) {
            // ADR 0030 S9 row 4: C-OBL decides whether the bound holds and by
            // which impl (obligation.hpp); this loop states the diagnostics.
            if (bound.trait_name == "Sized") continue;
            std::vector<TypeRef> bound_targs;
            bound_targs.reserve(bound.type_args.size());
            for (auto& ta : bound.type_args)
                bound_targs.push_back(ta ? subst_type_sema(TypeRef(ta), call_subst) : TypeRef(ta));
            obl::FnSig sig;
            for (auto p : bound.fn_params) sig.params.push_back(p ? subst_type_sema(p, call_subst) : p);
            sig.ret = bound.fn_ret ? subst_type_sema(bound.fn_ret, call_subst) : TypeRef{};
            const bool has_sig = bound.is_fn_family && (!bound.fn_params.empty() || bound.fn_ret);
            // `where &T: Tr`: the subject is the reference.
            const TypeRef subject = bound.on_ref_subject ? make_ref(bound.is_ref_mut, concrete) : concrete;
            const obl::Selection sel = obl::select(obl_table_now_(), obl_env_(), bound_identity_(bound), subject,
                                                   bound_targs, has_sig ? &sig : nullptr);
            // B62/B63: region check — bound's universally-quantified lifetimes
            // must satisfy two properties when matched against an impl's
            // trait-arg lifetimes:
            //   (a) Universal-position: each bound lifetime (non-empty, non-
            //       'static) must align with an impl lifetime that is a free
            //       impl-level param, not a concrete region pinned at the impl.
            //   (b) Impl-tie injectivity: if the impl uses the same lifetime
            //       in two trait-arg positions, the bound must use the same
            //       binder in those positions. (Forward direction is allowed
            //       to be non-injective: bound binders may collapse to the
            //       same impl lifetime — impl is strictly more general than
            //       bound. Reverse direction is enforced: impl-tied slots
            //       can't be satisfied by independent bound binders.)
            // Walks Ref/MutRef pointee + Struct/Enum type_args recursively.
            auto region_ok = [&](const SemaImplInfo& info) {
                const bool lt_args = !bound.hrtb_binders.empty() && !bound.lifetime_args.empty() &&
                                     !info.trait_lifetime_args.empty();
                if (!lt_args && (bound.type_args.empty() || info.trait_type_args.empty()))
                    return true;
                std::unordered_map<std::string, std::string> impl_to_skolem;
                auto univ_at_impl = [&](const std::string& lt) {
                    for (auto& nm : info.impl_lifetime_params)
                        if (nm == lt) return true;
                    return false;
                };
                auto unify = [&](const std::string& blt, const std::string& ilt) -> bool {
                    // A region ELIDED in the impl header (`impl Sum<&i32> for
                    // i32`) is a fresh impl-level parameter of its own (Rust
                    // elision in impl headers), so it takes any bound region and
                    // ties to no other slot.
                    if (ilt.empty() || lt_is_minted(ilt)) return true;
                    // LIFETIME terminal includes the leading apostrophe; check
                    // both forms defensively.
                    if (blt.empty() || blt == "static" || blt == "'static") {
                        // Bound concrete; impl must match exactly OR be a free
                        // impl-level param (which is more general than static).
                        if (ilt == blt) return true;
                        if (univ_at_impl(ilt)) return true;
                        // 'static at bound, impl is anything else concrete: reject.
                        return false;
                    }
                    if (!univ_at_impl(ilt)) return false;
                    auto br2 = impl_to_skolem.emplace(ilt, blt);
                    if (!br2.second && br2.first->second != blt) return false;
                    return true;
                };
                std::function<bool(TypeRef, TypeRef)> walk =
                    [&](TypeRef bt, TypeRef it) -> bool {
                    if (!bt || !it) return true;
                    bool br = bt.kind() == LogosType::Kind::Ref ||
                              bt.kind() == LogosType::Kind::MutRef;
                    bool ir = it.kind() == LogosType::Kind::Ref ||
                              it.kind() == LogosType::Kind::MutRef;
                    if (br && ir) {
                        if (!unify(std::string(bt.lifetime()),
                                   std::string(it.lifetime()))) return false;
                        return walk(bt.pointee(), it.pointee());
                    }
                    if (bt.kind() != it.kind()) return true;
                    if (bt.kind() == LogosType::Kind::Struct ||
                        bt.kind() == LogosType::Kind::ZonedStruct ||
                        bt.kind() == LogosType::Kind::Enum) {
                        auto blts = bt.lifetime_args();
                        auto ilts = it.lifetime_args();
                        size_t nl = std::min(blts.size(), ilts.size());
                        for (size_t i = 0; i < nl; ++i)
                            if (!unify(blts[i], ilts[i])) return false;
                        auto bts = bt.type_args();
                        auto its = it.type_args();
                        size_t nt = std::min(bts.size(), its.size());
                        for (size_t i = 0; i < nt; ++i)
                            if (!walk(bts[i], its[i])) return false;
                    }
                    return true;
                };
                // The trait's own lifetime arguments (`for<'a> Keep<'a>`), a binder's
                // position against the impl's (`impl Keep<'static> for S` holds for one
                // instantiation, rustc's "implementation is not general enough"). Only a
                // binder is universal; a named outer region is the caller's to choose.
                auto quoted = [](std::string l) { return !l.empty() && l[0] != '\'' ? "'" + l : l; };
                auto binder = [&](const std::string& l) {
                    for (auto& b : bound.hrtb_binders) if (quoted(b) == quoted(l)) return true;
                    return false;
                };
                if (lt_args)
                    for (size_t i = 0; i < std::min(bound.lifetime_args.size(), info.trait_lifetime_args.size()); ++i)
                        if (binder(bound.lifetime_args[i]) &&
                            !unify(quoted(bound.lifetime_args[i]), quoted(info.trait_lifetime_args[i])))
                            return false;
                size_t n = std::min(bound.type_args.size(),
                                    info.trait_type_args.size());
                for (size_t i = 0; i < n; ++i) {
                    if (!walk(TypeRef(bound.type_args[i]),
                              TypeRef(info.trait_type_args[i])))
                        return false;
                }
                // B85: HRTB skolemization — if the impl declares a where-clause
                // outlives `'a: 'b` between two impl-side lifetime params that
                // BOTH map to bound binders (skolems), the constraint is
                // unsatisfiable under universal quantification. Reject.
                auto is_binder_lt = [&](const std::string& lt) -> bool {
                    for (auto& b : bound.hrtb_binders)
                        if (b == lt) return true;
                    return false;
                };
                for (auto& [longi, shorti] : info.impl_lifetime_outlives) {
                    auto lit = impl_to_skolem.find(longi);
                    auto sit = impl_to_skolem.find(shorti);
                    if (lit == impl_to_skolem.end() || sit == impl_to_skolem.end()) continue;
                    if (lit->second == sit->second) continue;  // reflexive
                    if (is_binder_lt(lit->second) && is_binder_lt(sit->second))
                        return false;
                }
                return true;
            };
            if (sel.holds()) {
                // `T: Tr<Item = X>`: the selected impl's `Item` must BE X
                // (rustc E0271); the projection was never compared, so a
                // `bool` item ran as an `i64`.
                bool assoc_bad = false;
                for (auto& [an, aty] : bound.assoc_eqs) {
                    if (!aty) continue;
                    TypeRef want = subst_type_sema(aty, call_subst);
                    if (!want || !type_is_concrete(want)) continue;
                    TypeRef got = project_assoc_(bound_identity_(bound), subject, bound_targs, an);
                    if (!got || !type_is_concrete(got) || types_equal(got, want)) continue;
                    assoc_bad = true;
                    if (bounds_probe_) { bounds_probe_ok_ = false; break; }
                    error(std::format("type mismatch resolving `<{} as {}>::{} == {}`: it is `{}` (E0271)",
                                      type_display(concrete), bound.trait_name, an,
                                      type_display(want), type_display(got)));
                    break;
                }
                if (assoc_bad) continue;
                // The lifetime half of an impl's selection (B62/B63/B85): the
                // bound's quantified regions against the impl's trait arguments.
                const SemaImplInfo* found = sel.kind == obl::Kind::Impl && sel.impl
                                                ? obl_infos_[sel.impl->source] : nullptr;
                if (found && !region_ok(*found)) {
                    std::string binders_str;
                    if (!bound.hrtb_binders.empty()) {
                        binders_str = " for<";
                        for (size_t k = 0; k < bound.hrtb_binders.size(); ++k) {
                            if (k) binders_str += ", ";
                            // LIFETIME terminal already includes the apostrophe.
                            binders_str += bound.hrtb_binders[k];
                        }
                        binders_str += ">";
                    }
                    if (bounds_probe_) { bounds_probe_ok_ = false; continue; }
                    error(std::format(
                        "'{}': type '{}' does not satisfy `{}{}` bound: "
                        "impl's trait-arg lifetimes are incompatible with "
                        "the bound's quantification (either impl pins to a "
                        "concrete region, or independent binders collapse to "
                        "a single impl param)",
                        target_name, concrete_str, bound.trait_name,
                        binders_str));
                    continue;
                }
                continue;
            }
            // ADR 0021 Phase 4a: a factory-backed metaclass marker's trait
            // impl is GENERATED by the mono→factory drain, which runs after
            // this sema round. Treat the bound as satisfiable-later: record a
            // REQUIRED factory demand (non-probe mode) and defer — the post-
            // drain re-sema re-checks strictly (the impl exists by then; a
            // still-deferring program is escalated by the driver).
            if (factory_backed_marker_hash(concrete)) {
                if (!bounds_probe_) defer_factory_backed(concrete);
                continue;
            }
            // The same for a type CONTAINING such a marker (`QueueClass<CtrClass<CFG>, T>`):
            // the impl it needs may hold only through the marker's owed `impl CtrFamily`.
            if (pending_factory_marker_in_(concrete)) {
                if (!bounds_probe_) defer_factory_pending(concrete);
                continue;
            }
            if (bounds_probe_) { bounds_probe_ok_ = false; continue; }
            // Why not, in the bound's own words.
            if (bound.on_ref_subject) {
                error(std::format("'{}': type '{}{}' does not implement trait '{}' "
                                  "required by parameter '&{}'{}",
                      target_name, bound.is_ref_mut ? "&mut " : "&", concrete_diag,
                      bound.trait_name, tp.name, bound_lookup_ground(bound)));
                continue;
            }
            if (auto* trit = trait_info(bound.trait_def); trit && trit->is_auto) {
                StrSet visited;
                last_offender_ = {};
                (void)is_auto_trait_satisfied(concrete, trit->name, visited);
                if (!last_offender_.field_name.empty())
                    error(std::format("'{}': type '{}' does not satisfy auto trait '{}' "
                                      "(field '{}' of type '{}' is not {})",
                          target_name, concrete_diag, bound.trait_name,
                          last_offender_.field_name,
                          last_offender_.field_ty ? type_display(last_offender_.field_ty) : "?",
                          bound.trait_name));
                else
                    error(std::format("'{}': type '{}' does not satisfy auto trait '{}' "
                                      "(type is not inherently {})",
                          target_name, concrete_diag, bound.trait_name, bound.trait_name));
                continue;
            }
            if (bound.is_fn_family && (cv.kind() == LogosType::Kind::Closure ||
                                       LogosType::is_fn_value_kind(cv.kind()))) {
                const int req = bound.fn_level;
                if (cv.kind() == LogosType::Kind::Closure) {
                    const int ck = obl_env_().closure_level(cv);
                    if (ck > req) {
                        error(std::format(
                            "closure does not implement `{}`: its body {} a "
                            "captured variable, so it is `{}`",
                            bound.trait_name,
                            ck == 2 ? "moves out (consumes)" : "mutates",
                            ck == 2 ? "FnOnce" : "FnMut"));
                        continue;
                    }
                }
                // The signature (#115): the first difference, as the old arm said it.
                const auto& env = obl_env_();
                auto got = cv.closure_params();
                std::string why;
                if (got.size() != sig.params.size())
                    why = std::format("takes {} parameter(s), the bound declares {}", got.size(),
                                      sig.params.size());
                for (size_t q = 0; why.empty() && q < sig.params.size(); ++q)
                    if (!env.same_shape(got[q], sig.params[q]))
                        why = std::format("parameter {} is '{}', the bound declares '{}'", q + 1,
                                          type_display(got[q]), type_display(sig.params[q]));
                if (why.empty() && sig.ret) {
                    TypeRef gr = TypeRef(cv.closure_ret());
                    std::string gs = gr ? type_display(gr) : std::string("()");
                    if (!gr || !env.same_shape(gr, sig.ret))
                        why = std::format("returns '{}', the bound declares '{}'", gs, type_display(sig.ret));
                }
                if (!why.empty()) {
                    std::string sigs;
                    for (size_t q = 0; q < sig.params.size(); ++q) {
                        if (q) sigs += ", ";
                        sigs += type_str(sig.params[q]);
                    }
                    error(std::format(
                        "'{}': callable '{}' does not match the "
                        "signature of `{}({}){}` required by "
                        "parameter '{}': it {}",
                        target_name, concrete_str, bound.trait_name, sigs,
                        sig.ret ? " -> " + type_display(sig.ret) : std::string(), tp.name, why));
                    continue;
                }
            }
            // A `{}` / `{:?}` argument: rustc's E0277 wording for the format traits.
            if (target_name == "fmt_display") {
                error(std::format("`{}` doesn't implement `std::fmt::Display` — in format strings you may "
                                  "be able to use `{{:?}}` (or {{:#?}} for pretty-print) instead", concrete_diag));
                continue;
            }
            if (target_name == "fmt_debug") {
                error(std::format("`{}` doesn't implement `Debug`", concrete_diag));
                continue;
            }
            // An operator trait (`T: Shl<f32>` at i64): rustc's on_unimplemented sentence for the operator.
            if (bound.identity_trait.starts_with("logos.lang.ops::") && bound.type_args.size() <= 1) {
                const OpLangItem* op_item = nullptr;
                for (std::string_view o : {"+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>"})
                    if (auto* oi = binary_op_item(o); oi && (bound.trait_name == oi->trait || bound.trait_name == oi->assign_trait))
                        op_item = oi;
                if (op_item) {
                    TypeRef rhs = bound.type_args.empty() ? concrete : subst_type_sema(bound.type_args[0], call_subst);
                    error(std::format("'{}': {} (E0277)", target_name,
                                      op_trait_unimpl(op_item->op, concrete, rhs, bound.trait_name == op_item->assign_trait)));
                    continue;
                }
            }
            error(std::format("'{}': type '{}' does not implement trait '{}' required by parameter '{}'{}",
                  target_name, concrete_diag, bound.trait_name, tp.name,
                  bound_lookup_ground(bound)));
        }
    }
}

// ADR 0030 S9 rows 3-4 (SHADOW) — the C-OBL table and environment for sema.
void SemaChecker::obl_add_fact_(const SemaImplInfo& info, DefId trait_def, OblPendingMark* mark) {
    obl::ImplFact f;
    f.trait = trait_def ? defs_.path(trait_def) : info.canonical_trait;
    f.self = info.written_ref_slice ? info.written_ref_slice
           : info.self_type ? info.self_type : info.target_typeref;
    f.source = static_cast<uint32_t>(obl_infos_.size());
    obl_infos_.push_back(&info);
    if (!info.impl_node.empty() && obl_trait_of_node_.try_emplace(info.impl_node, f.trait).second && mark)
        mark->node = info.impl_node;
    if (info.target_type == "&str") return;   // the `str` alias: the `str` entry's facts cover it
    if (!f.self) { ++obl_no_self_; return; }
    f.trait_args = info.trait_type_args;
    // An omitted trait parameter is its default with Self the impl's type
    // (`impl PartialEq for V` is the fact `V: PartialEq<V>`, as Rust reads it).
    if (const SemaTraitInfo* ti = info.trait_def ? resolve_trait(defs_.path(info.trait_def)) : find_trait_iter_scoped(info.trait_name);
        ti && f.trait_args.size() < ti->type_params.size()) {
        SemaSubst ss;
        ss["Self"] = f.self;
        subst_trait_param_defaults_(ti->type_params, f.trait_args.size(), ss);
        for (size_t i = f.trait_args.size(); i < ti->type_params.size(); ++i) {
            auto it = ss.find(ti->type_params[i].name);
            if (it == ss.end()) break;
            f.trait_args.push_back(it->second);
        }
    }
    f.sized_known = true;
    for (auto& tp : info.impl_type_params) {
        f.generics.push_back(tp.name);
        if (!tp.implicit_sized) f.unsized_ok.push_back(tp.name);
        if (tp.is_variadic) f.pack = tp.name;
        for (auto& b : tp.bounds) {
            if (b.is_relaxed) continue;
            f.bounds.push_back({tp.name, bound_identity_(b), b.is_fn_family && b.type_args.empty() ? b.fn_params : b.type_args, b.assoc_eqs, {}});   // `F: FnMut(char)`: its arguments (mono_impl.hpp obl_bound_args)
            for (auto& [an, inner] : b.assoc_bounds)
                for (auto& ib : inner)
                    if (!ib.is_relaxed && !ib.is_fn_family)
                        f.bounds.back().assoc_bounds.push_back({an, bound_identity_(ib), ib.type_args});
        }
    }
    f.negative = info.is_negative;
    f.assoc_types = info.assoc_types;
    // One fact per impl (impls_all_ holds an impl once per collect pass): two
    // impls written alike are two facts, and coherence refuses them (E0119).
    std::string key = info.impl_node;
    if (key.empty()) {   // an impl recorded without its node: by content
        key = f.trait + "|" + type_str(f.self) + (f.negative ? "|!" : "|");
        for (auto a : f.trait_args) key += type_str(a) + ",";
        for (auto& b : f.bounds) key += "|" + b.param + ":" + b.trait;
    }
    if (!obl_seen_.insert(key).second) return;
    if (mark) mark->seen = key;
    if (info.target_type == "str") obl_str_facts_(f);
    else obl_table_.add(std::move(f));
}

// ADR 0030 S9 rows 3-4 (SHADOW) — the C-OBL table and environment for sema.
const obl::ImplTable& SemaChecker::obl_table_now_() {
    if (impls_gen_ == obl_table_gen_) return obl_table_;
    obl_table_gen_ = impls_gen_;
    if (obl_full_gen_ != impls_full_gen_) {
        obl_table_ = {};
        obl_infos_.clear();
        obl_trait_of_node_.clear();
        obl_seen_.clear();
        obl_no_self_ = 0;
        obl_pending_mark_.reset();
        obl_full_gen_ = impls_full_gen_;
        for (auto& [k, v] : impls_all_)
            for (auto& info : v) obl_add_fact_(info, k.trait_def, nullptr);
        obl_log_n_ = impls_log_.size();
    } else {
        if (auto& m = obl_pending_mark_) {   // the previous pending impl's facts
            obl_table_.truncate(m->facts);
            obl_infos_.resize(m->infos);
            obl_no_self_ = m->no_self;
            if (!m->seen.empty()) obl_seen_.erase(m->seen);
            if (!m->node.empty()) obl_trait_of_node_.erase(m->node);
            obl_pending_mark_.reset();
        }
        for (; obl_log_n_ < impls_log_.size(); ++obl_log_n_)
            obl_add_fact_(*impls_log_[obl_log_n_].second, impls_log_[obl_log_n_].first, nullptr);
    }
    // The impl under collection answers for itself while its items are checked
    // (Rust: `<DT as Container>::Store` in a blanket impl's own signatures).
    if (obl_pending_impl_) {
        obl_pending_mark_ = OblPendingMark{obl_table_.size(), obl_infos_.size(), obl_no_self_, {}, {}};
        obl_add_fact_(*obl_pending_impl_, obl_pending_impl_->trait_def, &*obl_pending_mark_);
    }
    return obl_table_;
}

SemaChecker::AssocConstEntry* SemaChecker::trait_assoc_const_(TypeRef self, const std::string& name,
                                                              std::string* generic_trait) {
    if (!self) return nullptr;
    // A generic nominal named bare (`Foo::C`): its arguments are left to infer.
    if (TypeRef(self).kind() == LogosType::Kind::Struct && TypeRef(self).type_args().empty())
        if (auto* si = get_struct_si(self); si && !si->type_params.empty()) {
            std::vector<TypeRef> open;
            for (size_t i = 0; i < si->type_params.size(); ++i) open.push_back(make_typevar("?iq" + std::to_string(i)));
            self = make_generic_struct(std::string(TypeRef(self).struct_name()), std::move(open), {},
                                       std::string(TypeRef(self).pkg_name()));
        }
    AssocConstEntry* found = nullptr;
    std::string found_trait;
    for (auto& [tdef, tinfo] : traits_) {
        bool declares = false;
        for (auto& ac : tinfo.assoc_consts) declares = declares || ac.name == name;
        if (!declares) continue;
        for (auto& c : obl::candidates(obl_table_now_(), obl_env_(), defs_.path(tdef), self, {}))
            for (auto& [n, idx] : obl_infos_[c.impl->source]->assoc_consts) {
                if (n != name || idx >= impl_assoc_consts_.size()) continue;
                AssocConstEntry* e = &impl_assoc_consts_[idx];
                if (found && found != e) {
                    error(std::format("multiple applicable items in scope: '{}' is an associated constant of "
                                      "both '{}' and '{}' for '{}' (E0034)",
                                      name, found_trait, tinfo.name, type_display(self)));
                    return found;
                }
                found = e;
                found_trait = tinfo.name;
                if (generic_trait) *generic_trait = c.impl->generics.empty() ? std::string() : tinfo.name;
            }
    }
    return found;
}

lir::LExprPtr SemaChecker::assoc_const_value_(const AssocConstEntry& e) {
    if (!e.cached_value) {
        auto scope = default_body_scope_(holder_of_ast_(e.value_ast));
        auto val = lower_typed_const_(map_of(e.value_ast), e.type);
        if (e.type) builder().retype_expr(val, e.type);
        e.cached_value = val;
    }
    return e.cached_value;
}

bool SemaChecker::implements_(std::string_view trait, TypeRef self, const std::vector<TypeRef>& args) {
    if (!self || trait.empty()) return false;
    return obl::select(obl_table_now_(), obl_env_(), defs_.path(impl_trait_id(trait)), self, args).holds();
}

// Logos's `impl Tr for str` is two facts. Rust's: about the unsized `str`, so
// `impl<T: Tr + ?Sized> Tr for &T` reaches `&str` through it. Logos's own:
// about the `&str` value (Logos's bare `str` names it: `impl Copy for str`,
// `impl Pattern for str`), which answers only when no other impl does (the
// trait-item resolvers' rule). Copy / Clone need `Sized` in Rust: only the
// `&str` fact.
void SemaChecker::obl_str_facts_(obl::ImplFact f) {
    const auto& env = obl_env_();
    const bool sized_only = f.trait == env.lang.copy || f.trait == env.lang.clone;
    obl::ImplFact by_ref = f;
    by_ref.fallback = true;
    by_ref.self = make_str_type();
    // A trait argument that IS the impl's Self (`impl PartialEq for str`, `Rhs = Self`)
    // is the `&str` value too.
    for (auto& a : by_ref.trait_args) if (a && f.self && types_equal(a, f.self)) a = by_ref.self;
    obl_table_.add(std::move(by_ref));
    if (sized_only) return;
    f.self = str_t();
    obl_table_.add(std::move(f));
}

const obl::Env& SemaChecker::obl_env_() {
    // Built once; the lang identities follow the lang-item table as collection fills it.
    if (obl_env_cache_ && obl_env_langs_ == lang_items_.size()) return *obl_env_cache_;
    auto lid = [&](std::string_view lang) {
        const LangItem* li = lang_item(lang);
        return li ? (li->package.empty() ? li->name : li->package + "::" + li->name) : std::string();
    };
    obl_env_langs_ = lang_items_.size();
    obl::LangIds ids{lid("copy"), lid("clone"), lid("sized"), lid("fn"), lid("fn_mut"), lid("fn_once"),
                     lid("eq"), lid("partial_eq"), lid("ord"), lid("partial_ord")};
    if (obl_env_cache_) { obl_env_cache_->lang = std::move(ids); return *obl_env_cache_; }
    obl_env_cache_.emplace();
    obl::Env& e = *obl_env_cache_;
    e.lang = std::move(ids);
    // A projection (`G::X`) answers from its declared bounds (`type X: A`) and the scope's
    // where-clauses on it, as a type parameter from its own.
    e.param_holds = [this](TypeRef tv, std::string_view trait, const std::vector<TypeRef>&) {
        const bool proj = tv.kind() == LogosType::Kind::AssocType;
        std::string n = proj ? type_str(tv) : std::string(tv.type_var_name());
        if (trait == obl_env_cache_->lang.sized) return proj || !current_type_relaxed_sized_.count(n);
        std::vector<const TraitBound*> work;
        if (auto it = current_type_bounds_.find(n); it != current_type_bounds_.end())
            for (auto& b : it->second) work.push_back(&b);
        if (const SemaTraitInfo* td = proj ? find_trait_iter_scoped(strip_trait_targ_suffix(tv.trait_name())) : nullptr)
            for (auto& at : td->assoc_types)
                if (at.name == tv.assoc_type_name()) for (auto& b : at.bounds) work.push_back(&b);
        std::unordered_set<std::string> seen;
        while (!work.empty()) {
            const TraitBound* b = work.back();
            work.pop_back();
            std::string id = bound_identity_(*b);
            if (!seen.insert(id).second) continue;
            if (id == trait) return true;
            // Rust's `trait Copy: Clone` (stdlib's declaration names no supertrait).
            const auto& L = obl_env_cache_->lang;
            if (id == L.copy && trait == L.clone) return true;
            if (const SemaTraitInfo* ti = b->trait_def ? trait_info(b->trait_def) : nullptr)
                for (auto& s : ti->supertraits) work.push_back(&s);
        }
        return false;
    };
    // A nominal type's Copy verdict as a MOVE gets it (DIVERGENCES A16; is_move_type,
    // which judges a generic instance by its fields at the arguments, as the borrow
    // checker does). An open instance is the impl table's.
    e.nominal_copy = [this](TypeRef self) { return type_is_concrete(self) && !is_move_type(self); };
    e.auto_trait = [this](TypeRef self, std::string_view trait) -> std::optional<bool> {
        const SemaTraitInfo* ti = trait_info(impl_trait_id(trait));
        if (!ti || !ti->is_auto) return std::nullopt;
        StrSet v;
        return is_auto_trait_satisfied(self, ti->name, v);
    };
    e.subst = [this](TypeRef t, const obl::Subst& s) {
        SemaSubst ss;
        for (auto& [k, v] : s) ss[k] = v;
        return subst_type_sema(t, ss);
    };
    e.rename_lts = [this](TypeRef t, const std::vector<std::pair<std::string, std::string>>& lts) {
        SemaLifetimeSubst ls;
        for (auto& [from, to] : lts) ls[from] = to;
        return subst_type_sema(t, {}, ls);
    };
    // A `{float}` is open too: it becomes f32 or f64 by a later use or the default.
    // So is a projection over a FACTORY-BACKED marker (`<CtrClass<CFG> as
    // CtrFamily>::Handle`) that no impl answers yet: the metaclass drain emits
    // the impl after this round (defer_factory_backed records the demand as
    // required, and the use is re-checked post-drain).
    e.is_open = [this](TypeRef t) {
        if (t && TypeRef(t).kind() == LogosType::Kind::AssocType &&
            TypeRef(subst_type_sema(t, {})).kind() == LogosType::Kind::AssocType &&
            defer_factory_backed(TypeRef(t).assoc_base()))
            return true;
        return has_infer_var_(t) || has_lit_var_(t) || has_float_lit_(t);
    };
    e.len_type = [this](uint64_t len) {
        LogosTypeBuilder lt; lt.kind = LogosType::Kind::IntLit; lt.const_val = static_cast<int64_t>(len);
        return pool_->alloc(std::move(lt));
    };
    e.supertraits = [this](std::string_view trait) {
        std::vector<std::string> out;
        if (const SemaTraitInfo* ti = trait_by_key(trait))
            for (auto& sp : ti->supertraits) out.push_back(bound_identity_(sp));
        return out;
    };
    // A closure literal's type states its family. A written bare `|T| -> R`
    // states none (ADR 0029 D5): where it is a type argument bound to a closure
    // value, the value's type replaced it (finish_generic_call, User
    //); what remains is an ERASED slot (D2), which takes a literal
    // of any family, so it meets any Fn-family bound. No family is borrowed
    // from other literals of the same signature (#90, the map that did is gone).
    e.closure_level = [](TypeRef c) {
        if (c.closure_fn_family() != TypeRef::FnFamily::Unstated) return int(c.closure_fn_family()) - 1;
        return 0;
    };
    e.object_implements = [this](TypeRef obj, std::string_view trait) {
        if (TypeRef(obj).trait_name().empty()) return false;
        // `dyn Tr: Tr` is built in; `Box<dyn Tr>` implements nothing by being one
        // (Rust: `Box<dyn Error>` is not `Error`).
        if (TypeRef(obj).kind() != LogosType::Kind::UnsizedDyn) return false;
        const SemaTraitInfo* dyn_ti = trait_of_object_(obj);
        if (!dyn_ti) return false;
        std::set<DefId> seen;
        std::function<bool(DefId)> reaches = [&](DefId d) -> bool {
            if (!d || !seen.insert(d).second) return false;
            if (defs_.path(d) == trait) return true;
            auto* it = trait_info(d);
            if (!it) return false;
            for (auto& s : it->supertraits)
                if (reaches(s.trait_def)) return true;
            return false;
        };
        return reaches(dyn_ti->def);
    };
    // Call shapes without regions (`Fn(&'a i32)` is `fn(&i32)`'s shape).
    e.same_shape = [](TypeRef a, TypeRef b) {
        auto shape = [](const std::string& s) {
            std::string o;
            for (size_t q = 0; q < s.size();) {
                if (s[q] == '\'') {
                    ++q;
                    while (q < s.size() && (std::isalnum((unsigned char)s[q]) || s[q] == '_')) ++q;
                    while (q < s.size() && s[q] == ' ') ++q;
                    continue;
                }
                o += s[q++];
            }
            return o;
        };
        return shape(type_str_regions_erased(a)) == shape(type_str_regions_erased(b));   // `B<'a>` is `B`'s shape
    };
    e.mentions_tv = [](TypeRef t) {
        struct W {
            static bool tv(TypeRef t) {
                if (!t) return false;
                if (t.kind() == LogosType::Kind::TypeVar && !is_opaque_(t)) return true;   // an opaque type is rigid
                if (t.kind() == LogosType::Kind::AssocType && tv(t.assoc_base())) return true;   // `O::Item`
                if (t.pointee() && tv(t.pointee())) return true;
                if (t.elem() && tv(t.elem())) return true;
                for (auto a : t.type_args()) if (tv(a)) return true;
                for (auto x : t.tuple_elems()) if (tv(x)) return true;
                for (auto q : t.closure_params()) if (tv(q)) return true;
                return t.closure_ret() && tv(t.closure_ret());
            }
        };
        return W::tv(t);
    };
    return e;
}

// ADR 0020/0021: register `container` declarations (DEF and DONE) into
// containers_ from one module root. Split out of collect_module phase 2 so
// CACHE-SKIPPED binary holders still register: containers_ is per-SemaChecker
// state NOT carried by the sema cache, and `typeof(Map::<...>)` (the ADR 0021
// declaration→type bridge) resolves through this registry at entry-body
// lowering — before the lower_module_items pre-scan reaches the binary module.
void SemaChecker::register_container_decls(TinyMapView mod) {
    if (!mod.has_key(la::ITEMS)) return;
    auto items = arr_of(mod.get(la::ITEMS.code));
    // The declaring package: a cache-skipped binary module is reached with the
    // previous root's still current.
    struct PkgScope {
        std::string& cur; std::string saved;
        ~PkgScope() { cur = std::move(saved); }
    } pkg_scope{cur_package_, std::exchange(cur_package_, read_package_name(mod))};
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto it = map_of(items.get(i));
        int32_t mc = code_of(it);
        if (mc != la::CONTAINER_DEF && mc != la::CONTAINER_DEF_DONE) continue;
        ContainerInfo ci; std::string cerr;
        if (reconstruct_container_def(it, ci, cerr)) {
            ci.pending = (mc == la::CONTAINER_DEF);
            ci.def_node = it;
            std::string ckey =
                (ci.package.empty() ? "" : ci.package + ".") + ci.name;
            containers_[ckey] = std::move(ci);
        }
    }
}

// A doc a metaprog handler emitted for a block-local type (SemaOptions::
// ast_home): its impls are items of that block, collected as the body's own
// block-local impls are, with the block's local types in scope and the doc's
// own imports. Anything else such a handler emits is refused, not dropped.
void SemaChecker::collect_homed_items_(TinyMapView mod) {
    auto hit = local_homes_.find(std::string(home_of_(cur_ast_idx_)));
    if (hit == local_homes_.end()) {
        // A delta round that did not re-walk the body; the full pass does.
        if (!metaprog_mode_)
            error(std::format("internal: a doc emitted for the block-local item `{}` has no recorded block (ICE)",
                              home_of_(cur_ast_idx_)));
        return;
    }
    auto items = arr_of(mod.get(la::ITEMS.code));
    for (uint64_t i = 0; i < items.size(); ++i) {
        TinyMapView it = map_of(items.get(i));
        const int32_t c = code_of(it);
        if (c == la::IMPL_BLOCK || c == la::ANNOTATION || c == la::DOC_LINE_LIT || c == la::USE) continue;
        node_line_ = get_line(it);
        node_span_ = get_span(it);
        error("a metaprog handler emitted a non-impl item for a block-local type; only impls are supported");
        return;
    }
    auto saved_types = std::move(local_type_scopes_);
    local_type_scopes_ = hit->second.types;
    const std::string saved_ctx = ctx_;
    {
        LocalTypeScope lts(*this);
        collect_nested_fns_(mod.get(la::ITEMS.code), hit->second.outer, 1);
    }
    ctx_ = saved_ctx;
    local_type_scopes_ = std::move(saved_types);
}

// A type item with the attributes written before it: the module walk and a
// body's block-local items (their copy under `<outer>$Name`) share this.
void SemaChecker::collect_annotated_type_item_(TinyMapView item, const std::vector<TinyMapView>& pending_annots) {
    using namespace sema_detail;
    const int32_t c = code_of(item);
    ctx_.clear();
    node_line_ = get_line(item);   // an attribute diagnostic names the item's line
    node_span_ = get_span(item);
    if      (c == la::STRUCT) {
        bool is_zoned = false;
        for (auto& ann : pending_annots)
            if (str_of(ann.get(la::NAME.code)) == "zoned") { is_zoned = true; break; }
        if (!item.has_key(la::NAME.code)) { /* struct_inst — skip collect */ }
        else {
            auto sname = std::string(str_of(item.get(la::NAME.code)));
            bool htp = item_has_type_params(item);
            // Single-point attribute parse (see parse_struct_attr_flags):
            // promotion (#[datatype]/#[annotation]) vs structural flags.
            check_annotations(AttrTarget::Struct, sname, htp, pending_annots);
            auto aflags = parse_struct_attr_flags(pending_annots);
            if (is_specialization_struct(item)) collect_struct_spec(item, &aflags);
            else if (aflags.promotes_to_datatype()) {
                collect_datatype(item, aflags.annotation);
            } else {
                (void)is_zoned;
                collect_struct(item);
                // Structural flag attributes — applied through the
                // single-point parser (see parse_struct_attr_flags for
                // the per-flag docs).
                {
                    auto f = parse_struct_attr_flags(pending_annots);
                    const DefId skey = type_id(cur_package_, sname);
                    auto sit = structs_.find(skey);
                    if (sit == structs_.end()) sit = structs_.find(type_id({}, sname));   // the root's
                    if (sit != structs_.end()) {
                        auto& si = sit->second;
                        si.no_auto_drop    |= f.no_auto_drop;
                        si.self_describing |= f.self_describing;
                        si.rel_ptr         |= f.rel_ptr;
                        si.pinned          |= f.pinned;
                        si.zone_mut        |= f.zone_mut;
                        si.zoned2          |= f.zoned;
                        si.borrow_carrying |= f.borrow_carrying;
                        si.non_null        |= f.non_null;
                        si.non_exhaustive  |= f.non_exhaustive;
                    }
                }
                // `#[repr(...)]` minimal (logos-core 1.5). For struct
                // items only `transparent` is recognised so far — sets
                // the struct's `repr_transparent` flag (single-field
                // wrapper inherits its field's layout exactly). Other
                // modes (`C` / `packed` / `align(...)`) are parse-then-
                // reject — no silent acceptance, no quiet drift if a
                // ported test expects them to do something.
                for (auto& ann : pending_annots) {
                    if (str_of(ann.get(la::NAME.code)) != "repr") continue;
                    if (!ann.has_key(la::ARGS.code)) {
                        error(std::format("#[repr] on '{}' requires an argument", sname));
                        continue;
                    }
                    auto args_map = map_of(ann.get(la::ARGS.code));
                    if (!args_map.has_key(la::ITEMS.code)) continue;
                    auto args_items = arr_of(args_map.get(la::ITEMS.code));
                    for (uint64_t kk = 0; kk < args_items.size(); ++kk) {
                        auto a = map_of(args_items.get(kk));
                        if (!a.has_key(la::NAME.code)) continue;
                        std::string mode(str_of(a.get(la::NAME.code)));
                        if (mode == "transparent") {
                            const DefId skey = type_id(cur_package_, sname);
                            auto sit = structs_.find(skey);
                            if (sit == structs_.end()) sit = structs_.find(type_id({}, sname));   // the root's
                            if (sit != structs_.end()) {
                                // Beside the one field, rustc admits fields of size 0 and alignment 1 (`PhantomData`,
                                // `()`, a field-less struct); the layout law lays those out as the product it is.
                                const auto one_zst = [&](TypeRef t) {
                                    if (!t) return false;
                                    if (t.kind() == LogosType::Kind::Void || (t.kind() == LogosType::Kind::Tuple && t.tuple_elems().empty())) return true;
                                    if (t.kind() != LogosType::Kind::Struct) return false;
                                    if (type_is_lang_item_exact(t, "phantom_data")) return true;
                                    auto [fp, fi] = find_struct_by_name(std::string(t.struct_name()));
                                    return fi && fi->fields.empty() && !fi->is_union;
                                };
                                const size_t wide = std::count_if(sit->second.fields.begin(), sit->second.fields.end(),
                                    [&](const auto& f) { return !one_zst(TypeRef(f.type)); });
                                if (wide > 1)
                                    error(std::format(
                                        "#[repr(transparent)] on '{}' requires at most one non-zero-sized field, found {}",
                                        sname, wide));
                                else sit->second.repr_transparent = true;
                            }
                        } else {
                            error(std::format(
                                "#[repr({})] on struct '{}' is not yet supported "
                                "(only `transparent` is recognised in the core layout pass)",
                                mode, sname));
                        }
                    }
                }
            }
            if (auto mu = must_use_attr_(pending_annots))
                if (auto it = structs_.find(type_id(cur_package_, sname)); it != structs_.end())
                    it->second.must_use = mu;
        }
    } else if (c == la::DATATYPE) {
        // Skip explicit instantiation declarations (no FIELDS key, no NAME key).
        // These only bind annotations to existing generic instantiations.
        if (item.has_key(la::NAME.code)) {
            bool is_spec = is_specialization_struct(item);
            if (is_spec) {
                auto aflags2 = parse_struct_attr_flags(pending_annots);
                collect_struct_spec(item, &aflags2);
                return;
            }
            // Pre-scan pending annotations to pass the #[annotation] flag
            // into collect_datatype before field-type validation runs.
            bool pending_is_annot_type = false;
            for (auto& ann : pending_annots) {
                auto aname = str_of(ann.get(la::NAME.code));
                if (aname == "annotation") { pending_is_annot_type = true; break; }
            }
            collect_datatype(item, pending_is_annot_type);
            // Apply any pending #[type_code=N] to explicit_type_codes_
            // so collect_impl (same pass) can find it.  Also flag
            // #[annotation] on the SemaStructInfo so downstream passes
            // can recognise user-annotation types.
            auto dname = std::string(str_of(item.get(la::NAME.code)));
            check_annotations(AttrTarget::Datatype, dname,
                              item_has_type_params(item), pending_annots);
            // Annotation-name uniqueness for "exclusive" attributes
            // (closes B-at-03 — multiple #[type_code] silent before).
            {
                logos::compiler::StrSet exclusive_seen;
                for (auto& ann : pending_annots) {
                    std::string aname(str_of(ann.get(la::NAME.code)));
                    // Add other exclusive attrs here as the registry grows.
                    static const StrSet kExclusive = {"type_code", "annotation"};
                    if (kExclusive.count(aname) &&
                        !exclusive_seen.insert(aname).second) {
                        error(std::format("duplicate #[{}] annotation on '{}'",
                                          aname, dname));
                    }
                }
            }
            for (auto& ann : pending_annots) {
                auto aname = std::string(str_of(ann.get(la::NAME.code)));
                if (aname == "type_code" && ann.has_key(la::VALUE)) {
                    uint64_t tc = read_annotation_u64(ann);
                    auto fqn = cur_package_.empty()
                               ? dname : cur_package_ + "::" + dname;
                    explicit_type_codes_[fqn] = tc;
                } else if (aname == "annotation") {
                    auto it = datatypes_.find(type_id(cur_package_, dname));
                    if (it != datatypes_.end())
                        it->second.is_annotation_type = true;
                }
            }
        }
    }
    else if (c == la::ENUM) {
        if (item.has_key(la::NAME.code)) {
            check_annotations(AttrTarget::Enum,
                              str_of(item.get(la::NAME.code)),
                              item_has_type_params(item), pending_annots);
        }
        collect_enum(item);
        if (item.has_key(la::NAME.code))
            if (auto mu = must_use_attr_(pending_annots))
                if (auto it = enums_.find(type_id(cur_package_, std::string(str_of(item.get(la::NAME.code)))));
                    it != enums_.end()) it->second.must_use = mu;
        // `#[zoned]` on an enum — the niche enum's Ref arm stores
        // SELF-RELATIVE at-rest (RelOffset) and absolute as a value (the
        // storage/compute split; F3, ref-repr-design §8). Mirrors the
        // struct `#[zoned]` at the field-collection path above.
        if (item.has_key(la::NAME.code)) {
            std::string ename(str_of(item.get(la::NAME.code)));
            auto f = parse_struct_attr_flags(pending_annots);
            if (f.zoned || f.borrow_carrying || f.non_exhaustive) {
                auto eit = enums_.find(type_id(cur_package_, ename));
                if (eit == enums_.end()) eit = enums_.find(type_id({}, ename));   // the root's
                if (eit != enums_.end()) {
                    eit->second.zoned2          |= f.zoned;
                    eit->second.borrow_carrying |= f.borrow_carrying;
                    eit->second.non_exhaustive  |= f.non_exhaustive;
                }
            }
        }
        // `#[repr(uN)]` on an enum — set discriminant width if the
        // enum didn't already declare one via the Logos-native
        // `enum Foo : u32 { ... }` ascription. Maps directly to
        // `SemaEnumInfo::backing_type`. `#[repr(C)]` and other modes
        // parse-then-reject (no silent acceptance — logos-core 1.5).
        if (item.has_key(la::NAME.code)) {
            std::string ename(str_of(item.get(la::NAME.code)));
            bool repr_backing = false;
            for (auto& ann : pending_annots) {
                if (str_of(ann.get(la::NAME.code)) != "repr") continue;
                if (!ann.has_key(la::ARGS.code)) {
                    error(std::format("#[repr] on enum '{}' requires an argument", ename));
                    continue;
                }
                auto args_map = map_of(ann.get(la::ARGS.code));
                if (!args_map.has_key(la::ITEMS.code)) continue;
                auto args_items = arr_of(args_map.get(la::ITEMS.code));
                for (uint64_t kk = 0; kk < args_items.size(); ++kk) {
                    auto a = map_of(args_items.get(kk));
                    if (!a.has_key(la::NAME.code)) continue;
                    std::string mode(str_of(a.get(la::NAME.code)));
                    // Recognise integer-type names; map to backing_type.
                    LogosType::Kind disc_kind = LogosType::Kind::Error;
                    if      (mode == "u8")    disc_kind = LogosType::Kind::U8;
                    else if (mode == "u16")   disc_kind = LogosType::Kind::U16;
                    else if (mode == "u32")   disc_kind = LogosType::Kind::U32;
                    else if (mode == "u64")   disc_kind = LogosType::Kind::U64;
                    else if (mode == "i8")    disc_kind = LogosType::Kind::I8;
                    else if (mode == "i16")   disc_kind = LogosType::Kind::I16;
                    else if (mode == "i32")   disc_kind = LogosType::Kind::I32;
                    else if (mode == "i64")   disc_kind = LogosType::Kind::I64;
                    else if (mode == "usize") disc_kind = LogosType::Kind::Usize;
                    else if (mode == "isize") disc_kind = LogosType::Kind::Isize;
                    if (disc_kind != LogosType::Kind::Error) {
                        // The enum's own identity first (its package), the root's
                        // after — as every other attribute here looks it up. Only
                        // the root's was asked, so `#[repr(u8)]` on an enum of any
                        // named package was dropped silently: 4-byte discriminant.
                        auto eit = enums_.find(type_id(cur_package_, ename));
                        if (eit == enums_.end()) eit = enums_.find(type_id({}, ename));   // the root's
                        if (eit != enums_.end()) {
                            if (eit->second.backing_type &&
                                TypeRef(eit->second.backing_type).kind() != disc_kind) {
                                error(std::format(
                                    "#[repr({})] on enum '{}' conflicts with declared backing type '{}'",
                                    mode, ename, type_display(eit->second.backing_type)));
                            } else {
                                eit->second.backing_type = prim(disc_kind);
                                repr_backing = true;
                            }
                        }
                    } else {
                        error(std::format(
                            "#[repr({})] on enum '{}' is not yet supported "
                            "(integer discriminant widths uN/iN/usize/isize only in core)",
                            mode, ename));
                    }
                }
            }
            auto eit = enums_.find(type_id(cur_package_, ename));
            if (eit == enums_.end()) eit = enums_.find(type_id({}, ename));   // the root's
            if (eit != enums_.end()) {
                auto& ei = eit->second;
                bool data = false;
                std::unordered_set<int64_t> seen_disc;
                for (auto& v : ei.variants) {
                    if (!seen_disc.insert(v.value).second)
                        error(std::format(
                            "enum '{}': discriminant value `{}` assigned more than once (E0081)",
                            ename, v.value));
                    if (!v.payload_types.empty()) data = true;
                    // `enum E : u8` checked its values where it collected
                    // them; a `#[repr(u8)]` arrives only here.
                    if (repr_backing && !intlit_fits(v.value, TypeRef(ei.backing_type).kind()))
                        error(std::format(
                            "variant '{}::{}' = {} does not fit in backing type '{}'",
                            ename, v.name, v.value, type_display(ei.backing_type)));
                }
                if (data && ei.explicit_disc && !ei.backing_type)
                    error(std::format(
                        "enum '{}' has explicit discriminants and variants with fields: "
                        "it needs `#[repr(inttype)]` (E0732)", ename));
            }
        }
    }
    else if (c == la::TRAIT_DEF) {
        if (item.has_key(la::NAME.code)) {
            check_annotations(AttrTarget::Trait,
                              str_of(item.get(la::NAME.code)),
                              item_has_type_params(item), pending_annots);
        }
        // Peek `#[type_code]` annotation so collect_trait can flag
        // is_writ for the Writ-datatype-family identification
        // that reflect::<T>() and reflection emission consult.
        pending_trait_is_writ_ = false;
        pending_trait_must_use_ = must_use_attr_(pending_annots);
        pending_trait_is_interface_ = false;
        for (auto& ann : pending_annots) {
            const auto an = str_of(ann.get(la::NAME.code));
            if (an == "type_code") pending_trait_is_writ_ = true;
            if (an == "interface") pending_trait_is_interface_ = true;
        }
        collect_trait(item);
    }
}

void SemaChecker::collect_module(TinyMapView mod, int phase) {
    if (!mod.has_key(la::ITEMS)) return;
    // A doc a handler emitted for a block-local type: items of that block.
    if (!home_of_(cur_ast_idx_).empty()) {
        if (phase == 1) collect_homed_items_(mod);
        return;
    }
    auto items = arr_of(mod.get(la::ITEMS.code));

    // ADR 0020 wave-0 (S2): register `container` declarations into containers_
    // in the EARLIEST collect phase, so a generic container used in a fn
    // SIGNATURE (`fn f(m: &mut Map<u64,str>)`, resolved during phase-1 signature
    // collection below) is recognised by the type resolver's generic-container
    // hook. Idempotent with the lower_module_items pre-scan; reconstruct returns
    // an err string WITHOUT emitting, so a malformed decl is diagnosed there,
    // not double-reported here.
    if (phase == 2) register_container_decls(mod);

    // §6.7: flatten `extern "ABI" { extern_fn_def* }` blocks into a
    // linear worklist. Each block's child EXTERN_FN entries inherit
    // the block's ABI string when they don't carry their own. This
    // lets the rest of item collection treat extern fns identically
    // whether they came in flat or grouped.
    std::vector<TinyMapView> flat_items;
    std::vector<std::string_view> flat_block_abi;   // an extern block child's block ABI
    flat_items.reserve(items.size());
    auto validate_abi = [&](std::string_view raw, writ::TinyMapView at_node) {
        // Strip optional enclosing quotes.
        std::string_view s = raw;
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
            s = s.substr(1, s.size() - 2);
        if (!known_abi_(s)) {
            node_line_ = get_line(at_node);
            node_span_ = get_span(at_node);
            error(std::format(
                "unsupported ABI string \"{}\" — expected one of "
                "\"C\", \"C-unwind\", \"system\", \"system-unwind\", \"Rust\"", s));
        }
    };
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto it = map_of(items.get(i));
        if (code_of(it) == la::EXTERN_BLOCK) {
            std::string_view block_abi;
            if (it.has_key(la::VALUE)) {
                block_abi = str_of(it.get(la::VALUE.code));
                validate_abi(block_abi, it);
            }
            if (it.has_key(la::ITEMS)) {
                auto block_items = arr_of(it.get(la::ITEMS.code));
                for (uint64_t j = 0; j < block_items.size(); ++j) {
                    auto child = map_of(block_items.get(j));
                    // Per-fn ABI override (parsed onto child.VALUE)
                    // takes precedence over the block's; otherwise
                    // the child inherits via the block's VALUE. Both
                    // forms parse onto the same VALUE slot — child
                    // has its own value if present.
                    if (!child.has_key(la::VALUE) && !block_abi.empty()) {
                        // No mutation needed; we just track the inherited
                        // ABI here for diagnostics. With the value-repr
                        // staying as a verbatim string, sema's later passes
                        // can re-read child.VALUE — and if absent fall
                        // back to the block ABI by looking at the parent
                        // structure (not currently consulted; default
                        // calling convention is fine for slice 1).
                    }
                    flat_items.push_back(child);
                    flat_block_abi.resize(flat_items.size());
                    flat_block_abi.back() = block_abi;
                }
            }
            continue;
        }
        // Per-fn `extern "ABI" fn …;` outside a block: validate the ABI
        // string. Same set as the block form.
        if (code_of(it) == la::EXTERN_FN && it.has_key(la::VALUE)) {
            validate_abi(str_of(it.get(la::VALUE.code)), it);
        }
        flat_items.push_back(it);
        flat_block_abi.resize(flat_items.size());
    }

    // Track pending #[...] annotations so the collect phase can populate
    // explicit_type_codes_ early (before lower_module). Without this, an
    // `impl Trait for Foo` in one package couldn't resolve Foo's type_code
    // when Foo is declared in another package with #[type_code=N] — leading
    // to a hash-fallback dispatch slot that never matches the runtime tag.
    std::vector<TinyMapView> pending_annots;

    for (uint64_t i = 0; i < flat_items.size(); ++i) {
        auto item = flat_items[i];
        int32_t c = code_of(item);
        pending_extern_block_abi_ = std::string(flat_block_abi[i]);
        if (c == la::ANNOTATION) {
            // T0-6: accumulate in BOTH phases — phase 2 collects consts/
            // statics/type-aliases, and the cfg gate below must see their
            // `#[cfg(...)]` attrs (pre-fix the phase-1-only accumulation
            // left phase-2 items ungated → "duplicate const" on the
            // cfg(unix)/cfg(windows) idiom).
            pending_annots.push_back(item);
            continue;
        }
        if (c == la::DOC_LINE_LIT) {
            // Strip `/// ` (or `///`) prefix; one optional space.
            // Both phases accumulate so the buffer is consistent when the
            // next non-doc item arrives in either pass.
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
            // Phase A.3: `//!` lines accumulate into per-module inner-doc
            // buffer (separate from pending_doc_; never attaches to any
            // specific item). Joined in lower_module_items.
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
        // §6.8 / T0-6: cfg_attr activation + cfg evaluation — the shared
        // gate (cfg_attrs_drop_item, also called by the lowering walk).
        // `#[cfg_attr(unix, cfg(windows))]` activation runs FIRST so the
        // wrapped `cfg(...)` joins the drop list this iteration; if any
        // cfg predicate is false the item is dropped entirely (don't
        // collect, don't lower) with its pending annotations.
        if (cfg_attrs_drop_item(pending_annots)) {
            pending_annots.clear();
            continue;
        }
        if (phase == 1 && is_local_deem_(item)) note_deem_attrs_(item, pending_annots, str_of(item.get(la::NAME.code)));
        if (phase == 1) {
            // §6.1: `union NAME { … }` shares STRUCT's collection
            // shape (named fields, optional type-params). Slice 1
            // routes the union through `collect_struct` so the rest
            // of sema sees it as a known type; layout falls back to
            // struct sum-of-fields (TODO for max-of-fields slice
            // when the SemaStructInfo grows an `is_union` flag) and
            // field-access doesn't yet require `unsafe`. The parse
            // surface is what unblocks ports today; the soundness
            // pieces follow in a dedicated slice.
            if (c == la::UNION_DEF) {
                if (item.has_key(la::NAME.code)) {
                    auto uname = std::string(str_of(item.get(la::NAME.code)));
                    bool htp = item_has_type_params(item);
                    check_annotations(AttrTarget::Struct, uname, htp, pending_annots);
                    // Note: a `struct X { ... }` + `union X { ... }` collision
                    // is caught at pass-0 (UNION_DEF name pre-registration)
                    // with "duplicate struct/union '{}'" — Rust
                    // `items.union.namespace`. No additional check needed here.
                    collect_struct(item);
                    auto [upkg, usi] = find_struct_by_name(uname);
                    if (usi) {
                        usi->is_union = true;
                        // §6.1 (Rust spec `items.union.fieldless`):
                        // zero-field union is rejected by the
                        // compiler. Macros can produce them but the
                        // item-collection stage errors.
                        if (usi->fields.empty()) {
                            node_line_ = get_line(item);
                            node_span_ = get_span(item);
                            error(std::format(
                                "union `{}` has no fields — Rust requires "
                                "at least one (use a zero-sized struct if "
                                "you need an empty type)", uname));
                        }
                        // §6.1 (Rust spec `items.union.field-restrictions`):
                        // union field types are restricted to Copy
                        // types, references (`&T`/`&mut T`),
                        // ManuallyDrop<T>, or aggregates of these.
                        // Slice-1 uses `is_move_type` as the
                        // rejection oracle — anything classed
                        // move-type (Vec / Box / String / owning
                        // trait object) rejects. Refinement to the
                        // full spec set (ManuallyDrop recognition,
                        // tuple/array recursion) is a Wave 9
                        // follow-up.
                        //
                        // Generic-union exception: a bare TypeParam
                        // field can't be classed here — the concrete
                        // type is only known at instantiation. Defer
                        // the move-type check to monomorphization
                        // (the spec gets the check). Rust accepts a
                        // generic union and requires `T: Copy` at
                        // the use site; ours is functionally
                        // equivalent for now (post-mono Copy-check
                        // is a separate slice).
                        for (auto& f : usi->fields) {
                            if (!f.type) continue;
                            if (TypeRef(f.type).kind() ==
                                LogosType::Kind::TypeVar) continue;
                            // Allow another union as a union field — Rust
                            // accepts an inner union if it's Copy (and
                            // bare unions are not auto-Copy in Rust, but
                            // recursive-union nesting is a common C-FFI
                            // pattern and our `is_move_type` over-rejects
                            // any Struct-kind type here).
                            if (TypeRef(f.type).kind() ==
                                LogosType::Kind::Struct) {
                                auto [fpkg, fsi] = struct_of(TypeRef(f.type));
                                (void)fpkg;
                                if (fsi && fsi->is_union) continue;
                            }
                            if (is_move_type(f.type)) {
                                node_line_ = get_line(item);
                                node_span_ = get_span(item);
                                error(std::format(
                                    "union `{}`: field `{}` has type "
                                    "`{}` which is not allowed in a "
                                    "union (union fields must be "
                                    "`Copy` types, references, "
                                    "`ManuallyDrop<T>`, or aggregates "
                                    "thereof)",
                                    uname, f.name, type_display(f.type)));
                            }
                        }
                    }
                }
                pending_annots.clear();
                continue;
            }
            if (c == la::STRUCT || c == la::DATATYPE || c == la::ENUM || c == la::TRAIT_DEF)
                collect_annotated_type_item_(item, pending_annots);
            else if (c == la::SCHEMA_DEF) {
                // ADR 0011: collect a `schema S {…}` as a Struct-shaped view.
                if (item.has_key(la::NAME.code)) {
                    check_annotations(AttrTarget::Struct,
                                      str_of(item.get(la::NAME.code)),
                                      false, pending_annots);
                }
                collect_schema(item);
            }
            else if (c == la::SCHEMA_ENUM_DEF) {
                // ADR 0011: collect a `schema enum E {…}` as a Struct-shaped union view.
                if (item.has_key(la::NAME.code)) {
                    check_annotations(AttrTarget::Struct,
                                      str_of(item.get(la::NAME.code)),
                                      false, pending_annots);
                }
                collect_schema_enum(item);
            }
            else if (c == la::FN || c == la::EXTERN_FN)   {
                if (item.has_key(la::NAME.code)) {
                    check_annotations(AttrTarget::Fn,
                                      str_of(item.get(la::NAME.code)),
                                      item_has_type_params(item), pending_annots);
                }
                // Detect `#[no_mangle]` so collect_fn keeps the bare base
                // name in symbol_name (program entry / inline-asm callees).
                pending_no_mangle_ = false;
                pending_target_features_.clear();
                pending_link_name_.clear();
                pending_fn_macro_ = false;
                pending_token_macro_ = false;
                pending_fn_hints_ = 0;
                pending_define_opaque_.clear();
                pending_is_test_      = false;
                pending_should_panic_ = false;
                pending_ignore_       = false;
                pending_should_panic_expected_.clear();
                for (auto& ann : pending_annots) {
                    auto nm = str_of(ann.get(la::NAME.code));
                    if (nm == "no_mangle")    pending_no_mangle_ = true;
                    // `#[target_feature(enable = "a,b")]`.
                    if (nm == "target_feature" && ann.has_key(la::ARGS.code)) {
                        auto am = map_of(ann.get(la::ARGS.code));
                        if (am.has_key(la::ITEMS.code)) {
                            auto its = arr_of(am.get(la::ITEMS.code));
                            for (uint64_t kk = 0; kk < its.size(); ++kk) {
                                auto a = map_of(its.get(kk));
                                if (code_of(a) != la::ANNOT_KV || !a.has_key(la::NAME.code) ||
                                    !a.has_key(la::VALUE.code) || str_of(a.get(la::NAME.code)) != "enable") continue;
                                auto v = map_of(a.get(la::VALUE.code));
                                if (code_of(v) != la::LIT_STR) continue;
                                std::string raw(str_of(v.get(la::VALUE.code)));
                                if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') raw = raw.substr(1, raw.size() - 2);
                                size_t b = 0;
                                while (b <= raw.size()) {
                                    size_t e = raw.find(',', b);
                                    if (e == std::string::npos) e = raw.size();
                                    std::string f = raw.substr(b, e - b);
                                    while (!f.empty() && f.front() == ' ') f.erase(0, 1);
                                    while (!f.empty() && f.back() == ' ') f.pop_back();
                                    if (!f.empty()) pending_target_features_.push_back(f);
                                    b = e + 1;
                                }
                            }
                        }
                    }
                    if ((nm == "link_name" || nm == "export_name") && ann.has_key(la::VALUE.code)) {
                        auto lv = map_of(ann.get(la::VALUE.code));
                        if (code_of(lv) == la::LIT_STR) {
                            auto raw = str_of(lv.get(la::VALUE.code));
                            if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
                                pending_link_name_.assign(raw.substr(1, raw.size() - 2));
                        }
                    }
                    if (nm == "fn_macro")     pending_fn_macro_  = true;
                    pending_fn_hints_ |= fn_hint_of_(ann);
                    read_define_opaque_(ann);
                    if (nm == "token_macro")  pending_token_macro_ = true;
                    if (nm == "test")         pending_is_test_      = true;
                    if (nm == "ignore")       pending_ignore_       = true;
                    if (nm == "should_panic") {
                        pending_should_panic_ = true;
                        // TH-th-02: extract `expected = "..."` from ARGS.
                        // ANNOT_KV with NAME="expected", VALUE=LIT_STR.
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
                // Phase 7 slice 12: record `#[metaprog_handler("trigger")]`
                // hooks. The annotation's first positional arg is the
                // user-facing trigger name; the host driver scans user
                // items for matching `#[trigger]` annotations and
                // invokes the registered hook on each.
                for (auto& ann : pending_annots) {
                    if (str_of(ann.get(la::NAME.code)) != "metaprog_handler")
                        continue;
                    std::string trigger, implements;
                    std::vector<std::string> helpers;
                    if (ann.has_key(la::ARGS.code)) {
                        auto args_map = map_of(ann.get(la::ARGS.code));
                        if (args_map.has_key(la::ITEMS.code)) {
                            auto args_items = arr_of(args_map.get(la::ITEMS.code));
                            for (uint64_t k = 0; k < args_items.size(); ++k)   // `attributes(a, b)`
                                if (auto a = map_of(args_items.get(k)); code_of(a) == la::ANNOT_CALL &&
                                    str_of(a.get(la::NAME.code)) == "attributes" && a.has_key(la::ARGS.code)) {
                                    auto hs = arr_of(map_of(a.get(la::ARGS.code)).get(la::ITEMS.code));
                                    for (uint64_t h = 0; h < hs.size(); ++h)
                                        if (auto hn = map_of(hs.get(h)); hn.has_key(la::NAME))
                                            helpers.emplace_back(str_of(hn.get(la::NAME.code)));
                                }
                            // Positional string args: [0] the trigger, [1] the trait
                            // the handler implements for its target (optional).
                            auto pos_str = [&](uint64_t k) -> std::string {
                                if (args_items.size() <= k) return {};
                                auto a = map_of(args_items.get(k));
                                if (code_of(a) != la::ANNOT_POS || !a.has_key(la::VALUE.code)) return {};
                                auto vmap = map_of(a.get(la::VALUE.code));
                                if (code_of(vmap) != la::LIT_STR) return {};
                                auto raw = str_of(vmap.get(la::VALUE.code));
                                if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
                                    return std::string(raw.substr(1, raw.size() - 2));
                                return {};
                            };
                            trigger = pos_str(0);
                            implements = pos_str(1);
                        }
                    }
                    if (trigger.empty()) {
                        // Surface as a sema diagnostic later via a degenerate
                        // entry — still record so validation can complain.
                        trigger = "<missing>";
                    }
                    metaprog_handlers_.push_back({
                        std::move(trigger),
                        std::string(str_of(item.get(la::NAME.code))),
                        // UnitGraph §1.4: the definition site, carried instead
                        // of discarded. cur_ast_idx_/file_ are already set for
                        // the ast being collected.
                        (int64_t)cur_ast_idx_,
                        file_,
                        std::move(implements),
                        std::move(helpers)
                    });
                    break;
                }
                // A `#[test]` fn is called by the harness with no arguments and
                // no unsafe context (rustc's two refusals).
                // Only a harness build checks them, as rustc (without `--test` the
                // `#[test]` items are not part of the program).
                if (pending_is_test_ && test_harness_) {
                    node_line_ = get_line(item);
                    if (item.has_key(la::IS_UNSAFE) && !item.get(la::IS_UNSAFE.code).is_null() &&
                        item.get(la::IS_UNSAFE.code).as_value<uint8_t>() != 0)
                        error("unsafe functions cannot be used for tests");
                    if (item.has_key(la::TYPE_PARAMS) && !item.get(la::TYPE_PARAMS.code).is_null()) {
                        auto tl = map_of(item.get(la::TYPE_PARAMS.code));
                        if (tl.has_key(la::ITEMS)) {
                            auto ti = arr_of(tl.get(la::ITEMS.code));
                            for (uint64_t k = 0; k < ti.size(); ++k)
                                if (code_of(map_of(ti.get(k))) != la::LIFETIME_PARAM) {
                                    error("functions used as tests can not have any non-lifetime generic parameters");
                                    break;
                                }
                        }
                    }
                }
                collect_fn(item);
                // Only lower_fn reads the test flags, and the lowering pass
                // sets them again per fn item: left set, the last `#[test]`
                // of a file tagged whatever fn was lowered next (an impl's
                // method) and the runner called it.
                pending_is_test_      = false;
                pending_should_panic_ = false;
                pending_ignore_       = false;
                pending_should_panic_expected_.clear();
            }
            else if (c == la::IMPL_BLOCK) {
                if (impl_precedes_its_trait_(item) || impl_awaits_spec_parent_(item))
                    impls_before_trait_.push_back({item, cur_ast_idx_, file_, cur_unit_key_, cur_from_binary_,
                                                   cur_from_lazy_, cur_module_id_, cur_package_, cur_imports_,
                                                   take_pending_doc()});
                else collect_impl(item);
            }
        } else {
            if      (c == la::TYPE_ALIAS)                 collect_type_alias(item);
            else if (c == la::CONST_DEF || c == la::STATIC_DEF) {
                check_global_allocator_(item, pending_annots);
                if (c == la::CONST_DEF) collect_const(item); else collect_static_(item);
            }
        }
        pending_annots.clear();
        // Defensive: items that didn't consume the doc buffer shouldn't
        // leak it into the next item.
        pending_doc_.clear();
    }
}

void SemaChecker::collect_enum(TinyMapView node) {
    auto ename = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("enum {}", ename);
    // B-it-06 — empty enum bodies are intentionally legal as uninhabited /
    // marker types (used by stdlib meta_variant_intrinsics, generic-anchor
    // patterns, etc.). No diagnostic.
    SemaEnumInfo info;
    // T1-9: cross-package visibility (lookup_qualified_<true> checks it).
    info.package = cur_package_;
    info.module_id = cur_module_id_;
    info.vis = read_vis(node);
    info.doc = take_pending_doc();
    info.type_params = read_type_params(node);
    info.lifetime_params = read_lifetime_params(node);  // B65
    push_type_params(info.type_params);
    // Optional backing type: `enum Foo : u64 { ... }`.  Must be an integer kind.
    if (node.has_key(la::TYPE)) {
        TypeRef bt = resolve_type(map_of(node.get(la::TYPE.code)));
        if (bt && TypeRef(bt).kind() != LogosType::Kind::Error) {
            if (!is_integer_kind(TypeRef(bt).kind()))
                error(std::format("enum backing type must be an integer, got '{}'", type_display(bt)));
            else
                info.backing_type = bt;
        }
    }
    int64_t next_val = 0;
    if (node.has_key(la::ITEMS)) {
        auto av = node.get(la::ITEMS.code);
        if (av.is_pointer()) {
            auto list = map_of(av);
            if (list.has_key(la::ITEMS)) {
                auto variants = cfg_live_entries_(arr_of(list.get(la::ITEMS.code)));
                std::string variant_sweep_doc;
                for (uint64_t i = 0; i < variants.size(); ++i) {
                    auto v = variants[i];
                    if (try_append_doc(variant_sweep_doc, v)) continue;
                    auto vname = str_of(v.get(la::NAME.code));
                    int64_t vval = next_val;
                    if (v.has_key(la::VALUE)) {
                        auto sv = str_of(v.get(la::VALUE.code));
                        vval = parse_int_literal(sv);
                        if (v.has_key(la::LO_NEG)) vval = -vval;
                    } else if (v.has_key(la::BODY)) {
                        auto blk = map_of(v.get(la::BODY.code));
                        // S8-en-02: `Variant = OtherEnum::OtherVariant (as T)?`.
                        // The grammar emits a CODE-less sub-map with NAME and
                        // FIELD slots — distinguishable from a metacall BLOCK
                        // (which carries CODE=BLOCK). Resolve the referent in
                        // already-collected enums and use its discriminant
                        // value verbatim. Optional `as T` cast is dropped —
                        // width is governed by the enclosing enum's
                        // backing_type / repr.
                        if (code_of(blk) != la::BLOCK &&
                            blk.has_key(la::NAME) && blk.has_key(la::FIELD)) {
                            auto ref_enum    = std::string(str_of(blk.get(la::NAME.code)));
                            auto ref_variant = std::string(str_of(blk.get(la::FIELD.code)));
                            auto [rpkg, rinfo] = find_enum_by_name(ref_enum);
                            if (!rinfo) {
                                auto rit = enums_.find(type_id({}, ref_enum));
                                if (rit != enums_.end()) rinfo = &rit->second;
                            }
                            if (!rinfo) {
                                error(std::format("enum disc: unknown enum '{}'", ref_enum));
                            } else {
                                bool got = false;
                                for (auto& rv : rinfo->variants) {
                                    if (rv.name == ref_variant) {
                                        vval = (int64_t)rv.value;
                                        got = true;
                                        break;
                                    }
                                }
                                if (!got)
                                    error(std::format(
                                        "enum disc: variant '{}::{}' not found",
                                        ref_enum, ref_variant));
                            }
                            // payload check skipped — xref node has no payload list
                            info.variants.push_back({vname, vval, {}, {}, false, false,
                                                     std::move(variant_sweep_doc)});
                            variant_sweep_doc.clear();
                            next_val = vval + 1;
                            continue;
                        }
                        // G159-3: a general const-expression discriminant
                        // (`Purple = 1 << 1`) — BODY is a bare expr node, NOT a
                        // metacall BLOCK. Evaluate it directly via the same CTFE
                        // channel metacall discriminants use.
                        // A data variant's (`A(u8) = 3`) falls through to
                        // its payload, as does every one to the fit check.
                        if (code_of(blk) != la::BLOCK) {
                            auto r = ctfe_eval_const(blk, holder_);
                            if (!r)
                                error(std::format("enum discriminant expression: {}", r.error().msg));
                            else
                                vval = r.value().i;
                        } else {
                        // MP-mc-01: `Variant = metacall { <expr> }`. Block
                        // tail expression evaluated via ctfe; integer
                        // result becomes the discriminant.
                        writ::TinyMapView tail{};
                        bool have_tail = false;
                        if (blk.has_key(la::ITEMS)) {
                            auto sitems = arr_of(blk.get(la::ITEMS.code));
                            for (uint64_t k = sitems.size(); k-- > 0; ) {
                                auto s = map_of(sitems.get(k));
                                int32_t sc = code_of(s);
                                if ((sc == la::TAIL_EXPR || sc == la::EXPR_STMT) &&
                                    s.has_key(la::VALUE)) {
                                    tail = map_of(s.get(la::VALUE.code));
                                    have_tail = true; break;
                                }
                            }
                        }
                        if (!have_tail) {
                            error("metacall in enum discriminant must contain a single integer expression");
                        } else {
                            auto r = ctfe_eval_const(tail, holder_);
                            if (!r)
                                error(std::format("metacall in enum discriminant: {}", r.error().msg));
                            else
                                vval = r.value().i;
                        }
                        }
                    }
                    if (v.has_key(la::VALUE) || v.has_key(la::BODY)) info.explicit_disc = true;
                    if (info.backing_type &&
                        !intlit_fits(vval, TypeRef(info.backing_type).kind()))
                        error(std::format(
                            "variant '{}::{}' = {} does not fit in backing type '{}'",
                            ename, std::string(vname), vval, type_display(info.backing_type)));
                    // Read payload types for tagged union variants
                    std::vector<TypeRef> payload;
                    std::vector<std::string> payload_names;
                    bool is_var = false;
                    bool is_struct_shape = false;
                    if (v.has_key(la::IS_VARIADIC)) is_var = v.get(la::IS_VARIADIC.code).as_value<int32_t>() != 0;
                    if (v.has_key(la::variant::IS_STRUCT_SHAPE))
                        is_struct_shape = v.get(la::variant::IS_STRUCT_SHAPE.code).as_value<int32_t>() != 0;

                    // E0106: a payload has no signature to borrow a lifetime
                    // from, exactly as a struct field (#465).
                    auto e0106_ = [&](TinyMapView tn) {
                        if (ast_elided_ref_(tn))
                            error(std::format("enum '{}': missing lifetime specifier (E0106) in variant '{}' — "
                                              "declare a lifetime on the enum and name it, e.g. `enum {}<'a> {{ .. &'a .. }}`",
                                              ename, std::string(vname), ename));
                    };
                    if (v.has_key(la::ITEMS)) {
                        // E0121: enum-variant payload types are item
                        // signatures — `_` rejected (covers tuple,
                        // struct-shape and variadic payload forms below).
                        ItemSignatureGuard sig_guard(in_item_signature_);
                        auto av = v.get(la::ITEMS.code);
                        if (is_var) {
                            // Single type_ref map (variadic variant: ITEMS: $4)
                            e0106_(map_of(av));
                            payload.push_back(resolve_type(map_of(av)));
                        } else if (is_struct_shape) {
                            // P4-pm-01: struct-shape variant — ITEMS is a
                            // sub-record { ITEMS: [FIELD_DEF*] }, each
                            // carrying NAME + TYPE. Walk in declaration
                            // order; that order becomes the canonical
                            // positional layout downstream.
                            TinyMapView tm(av, holder_);
                            ArrayView fitems;
                            if (tm.has_key(la::ITEMS)) {
                                fitems = arr_of(tm.get(la::ITEMS.code));
                            } else {
                                fitems = arr_of(av);
                            }
                            for (uint64_t j = 0; j < fitems.size(); ++j) {
                                auto fnode = map_of(fitems.get(j));
                                std::string fname = std::string(str_of(fnode.get(la::NAME.code)));
                                if (fnode.has_key(la::IS_PUB) && !fnode.get(la::IS_PUB.code).is_null())
                                    error(std::format("enum '{}': visibility qualifiers are not permitted on the field '{}' of "
                                                      "variant '{}' — enum variants and their fields share the enum's "
                                                      "visibility (E0449)", ename, fname, std::string(vname)));
                                if (fnode.has_key(la::TYPE)) e0106_(map_of(fnode.get(la::TYPE.code)));
                                TypeRef ftype = fnode.has_key(la::TYPE)
                                    ? resolve_type(map_of(fnode.get(la::TYPE.code)))
                                    : nullptr;
                                payload.push_back(ftype);
                                payload_names.push_back(std::move(fname));
                            }
                            check_unique_names(payload_names,
                                               [](auto& n) -> std::string_view { return n; },
                                               "field",
                                               std::format("variant {}::{}", ename,
                                                           std::string(vname)));
                        } else {
                            // Nested record { ITEMS: [...] } (normal variant: ITEMS: $3)
                            // or raw array (old grammar/other paths)
                            TinyMapView tm(av, holder_);
                            ArrayView pitems;
                            if (tm.has_key(la::ITEMS)) {
                                pitems = arr_of(tm.get(la::ITEMS.code));
                            } else {
                                pitems = arr_of(av);
                            }
                            for (uint64_t j = 0; j < pitems.size(); ++j) {
                                e0106_(map_of(pitems.get(j)));
                                payload.push_back(resolve_type(map_of(pitems.get(j))));
                            }
                        }
                    }
                    info.variants.push_back({vname, vval, std::move(payload),
                                             std::move(payload_names),
                                             is_var, is_struct_shape,
                                             std::move(variant_sweep_doc)});
                    variant_sweep_doc.clear();
                    next_val = vval + 1;
                }
            }
        }
    }
    {
        auto enum_outlives = read_lifetime_outlives(node);
        for (auto& p : read_lifetime_outlives_from(node, la::WHERE.code)) enum_outlives.push_back(p);
        for (auto& v : info.variants)
            for (auto pt : v.payload_types)
                check_written_type_wf(pt, std::format("payload of variant '{}' of enum {}", v.name, ename),
                                      enum_outlives, /*decl_site=*/true);
    }
    pop_type_params(info.type_params);
    {   // #438: the record carries the identity it is filed under.
        const DefId eid = intern_type(DefKind::Enum, cur_package_, ename);
        info.def = eid;
        if (!cur_from_binary_) decl_pos_[eid] = {file_, get_line(node)};
        enums_[eid] = std::move(info);
    }
}

void SemaChecker::collect_type_alias(TinyMapView node) {
    auto name = std::string(str_of(node.get(la::NAME.code)));
    if (!node.has_key(la::TYPE)) return;
    TypeAliasEntry entry;
    entry.package = cur_package_;
    entry.vis = read_vis(node);
    entry.lifetime_params = read_lifetime_params(node);
    entry.type_params = read_type_params(node);
    push_type_params(entry.type_params);
    {
        // E0121: `type T = _;` rejected — pre-fix the InferredType alias
        // poisoned downstream resolution with misleading stdlib errors.
        ItemSignatureGuard sig_guard(in_item_signature_);
        const bool saved_adr = alias_decl_resolve_;
        alias_decl_resolve_ = true;
        // `type B = [T];` names the unsized slice (rustc admits it); a by-value
        // use of `B` is refused where it is written (bare_unsized_slice_value).
        const bool saved_ok = unsized_ok_;
        unsized_ok_ = code_of(map_of(node.get(la::TYPE.code))) == la::UNSIZED_SLICE_TYPE;
        std::vector<TypeParam> impl_bounds;
        auto saved_sink = std::exchange(rpit_bounds_sink_, &impl_bounds);
        entry.type = resolve_type(map_of(node.get(la::TYPE.code)));
        rpit_bounds_sink_ = saved_sink;
        unsized_ok_ = saved_ok;
        alias_decl_resolve_ = saved_adr;
        // ADR 0058 D1: each `impl` of the right-hand side is one opaque type of the alias, never expanded.
        if (!impl_bounds.empty() && count_impl_positions_(entry.type) == impl_bounds.size()) {
            std::vector<std::string> params;
            std::vector<TypeRef> args;
            for (auto& tp : entry.type_params) { params.push_back(tp.name); args.push_back(make_typevar(tp.name)); }
            std::vector<TypeRef> ops, written;
            collect_impl_positions_(entry.type, written);
            for (size_t i = 0; i < impl_bounds.size(); ++i) {
                const std::string key = "impl#" + sema_key(cur_package_, name) + "#" + std::to_string(i);
                std::string shown;
                for (auto& b : impl_bounds[i].bounds) shown += (shown.empty() ? "" : " + ") + b.trait_name;
                opaque_defs_[key] = OpaqueDef{params, impl_bounds[i].bounds, shown, !entry.lifetime_params.empty()};
                tait_defs_[key] = TaitDef{name, written[i], file_, get_line(node), !cur_from_binary_};
                ops.push_back(make_opaque_(key, args));
            }
            size_t at = 0;
            entry.type = opaque_positions_(entry.type, ops, at);
        }
    }
    pop_type_params(entry.type_params);
    // ADR 0021 Phase 4a: retain a GENERIC alias's RHS AST so use sites can
    // re-resolve it under concrete bindings when it instantiates a generic
    // const (see TypeAliasEntry.rhs_node). Cheap: a view + holder pointer.
    //
    // LAZY ALIASES, same mechanism: an alias whose RHS did not resolve HERE
    // keeps its AST too, and its use sites re-resolve it. A `type L =
    // typeof(Ledger)` names a container whose config const a LATER metaprog
    // round emits, so decl-time resolution cannot succeed — while the very
    // same `typeof` inside a fn body resolves fine, because bodies are lowered
    // after that round. Without this, a factory-generated container has no
    // writable NAME in any position where a type must be spelled (parameter,
    // field, return, type argument), which is what blocked writing a query
    // against one. Diagnostics are not lost, they MOVE to the use site: an RHS
    // that never resolves errors there, where the name is actually wanted.
    if (!entry.type_params.empty() || !entry.type || type_contains_error(entry.type)) {   // nested too: `<error>::Handle`
        entry.rhs_node = map_of(node.get(la::TYPE.code));
        entry.holder   = holder_;
    }
    // B-mv-02 (type-alias facet, mirrors collect_trait): a user `type
    // MemDestroyer = ...` coexists with a same-name stdlib alias pulled in via
    // the prelude. Incumbent (first / different package) keeps the bare slot;
    // a same-name alias from another package registers under `pkg::Name` only.
    // lookup_type_by_name probes `cur_package_::name` first, so user code
    // resolves to its own alias. Real duplicate = same package + same name.
    entry.def = intern_item_(DefKind::Alias, name, get_line(node));   // Q1 row 1
    auto bit = type_aliases_.find(name);
    const bool bare_taken_by_other =
        bit != type_aliases_.end() && !bit->second.package.empty() &&
        bit->second.package != cur_package_;
    if (bare_taken_by_other) {
        const std::string qkey = sema_key(cur_package_, name);
        if (type_aliases_.count(qkey))
            error(std::format("duplicate type alias '{}'", name));
        type_aliases_[qkey] = std::move(entry);
        if (!cur_from_binary_) user_type_alias_keys_.insert(qkey);
    } else {
        if (bit != type_aliases_.end())
            error(std::format("duplicate type alias '{}'", name));
        type_aliases_[name] = std::move(entry);
        if (!cur_from_binary_) user_type_alias_keys_.insert(name);
    }
}

// §6.2: `static [mut]` — collected like a const for type lookup, plus
// registered in module_statics_ (name → link symbol) so reads/writes lower
// through the global's address instead of const-inline. The `mut` form
// additionally goes into module_static_muts_ (reads/writes require `unsafe`).
// No VALUE ⇒ extern-block decl: links against the BARE name.
void SemaChecker::collect_static_(TinyMapView item) {
    collect_const(item);
    auto sm_name = std::string(str_of(item.get(la::NAME.code)));
    // Coexistence: module-qualify the static's link symbol
    // (`<module_id>..<pkg>$<name>`, ADR 0044 D6) like functions so two modules that
    // each declare `pkg::NAME` don't collide at link. cur_module_id_
    // is the symbol's OWNING module (own source or the binary AST it
    // came from), so imported statics resolve to their definer's sym.
    // extern statics (no VALUE) link against the BARE name — never qualify.
    const std::string sk = sema_key(cur_package_, sm_name);
    if (item.has_key(la::VALUE)) {
        std::string base = std::string(cur_package_) + "$" + sm_name;
        module_statics_[sk] = cur_module_id_.empty()
            ? base : cur_module_id_ + ".." + base;
    } else {
        module_statics_[sk] = sm_name;
    }
    // T1-13: extern statics (no VALUE) — every ACCESS requires
    // `unsafe` (Rust items.extern.static), tracked separately
    // from `static mut`.
    if (!item.has_key(la::VALUE))
        module_extern_statics_.insert(sk);
    if (item.has_key(la::IS_MUT))
        module_static_muts_.insert(sk);
}

// rustc's checks and texts; module_loader expanded the shims the static's methods back.
void SemaChecker::check_global_allocator_(TinyMapView item, const std::vector<TinyMapView>& annots) {
    for (auto& ann : annots) {
        if (str_of(ann.get(la::NAME.code)) != "global_allocator") continue;
        node_line_ = get_line(item);
        node_span_ = get_span(item);
        auto has = [&](auto key) { return ann.has_key(key) && !ann.get(key.code).is_null(); };
        if (has(la::ARGS) || has(la::VALUE)) error("malformed `global_allocator` attribute input");
        else if (code_of(item) != la::STATIC_DEF || !item.has_key(la::VALUE)) error("allocators must be statics");
        else if (cur_from_binary_) continue;
        else if (!global_allocator_expanded(str_of(item.get(la::NAME.code)), node_line_))   // a macro's, say
            error("`#[global_allocator]` on a static produced by an expansion is not supported yet: write it on a static in the source");
        else if (std::exchange(global_allocator_seen_, true)) error("cannot define multiple global allocators");
        else if (item.has_key(la::TYPE)) {
            TraitBound tb;
            tb.trait_name = "GlobalAlloc";
            tb.identity_trait = "logos.lang.alloc::GlobalAlloc";
            tb.trait_def = trait_def_of_key(tb.identity_trait);
            concrete_where_.push_back({resolve_type(map_of(item.get(la::TYPE.code))), std::move(tb), ctx_, file_, node_line_});
        }
    }
}

void SemaChecker::collect_const(TinyMapView node) {
    auto name = std::string(str_of(node.get(la::NAME.code)));
    TypeRef t = nullptr;
    if (node.has_key(la::TYPE)) {
        // E0121: `const C: _ = …` rejected — const items are item
        // signatures, no inference context.
        ItemSignatureGuard sig_guard(in_item_signature_);
        // An elided region of a const / static item's type is 'static (rustc):
        // `static G: &str` reads as `&'static str`.
        t = static_item_regions_(resolve_type(map_of(node.get(la::TYPE.code))));
    } else if (node.has_key(la::VALUE)) {
        // Evaluate type of the value expression lazily.
        // We just store an i32 as placeholder for now.
        t = i32_t();
    }
    if (t) {
        // G156-1: package-scoped consts. Key by sema_key(pkg, name); a same-name
        // const in a DIFFERENT package no longer collides — the duplicate error
        // fires only on a genuine same-(pkg,name) redefinition (closes B-ca-04).
        std::string qk = sema_key(cur_package_, name);
        if (module_consts_.count(qk) || generic_consts_.count(name)) {
            error(std::format("duplicate const '{}'", name));
        }
        module_consts_[qk] = t;
        {
            // Q1 row 1 (a static: its own kind). A static's extern-block form
            // carries `pub` as VIS, the item forms as IS_PUB.
            DefId d = intern_item_(code_of(node) == la::STATIC_DEF ? DefKind::Static : DefKind::Const,
                                   name, get_line(node));
            defs_.set_vis(d, read_vis(node));
        }
        const_index_add(cur_package_, name);   // bare-name uniqueness index
        // M5 step 5c: track user-origin keys for snapshot filtering.
        if (!cur_from_binary_) user_module_const_keys_.insert(qk);
        if (node.has_key(la::VALUE)) {
            auto val_av = node.get(la::VALUE.code);
            if (val_av.is_pointer())
                module_const_values_[qk] = map_of(val_av);
        }
    }

    // Sprint 1.2: detect self-referential const initializer (closes
    // B-ca-01 P0 SEGFAULT — sema would substitute X for X recursively).
    // Conservative shallow check: catches the direct cycle `const X = X`
    // and the common arithmetic shape `const X = X + N`.  Deeper structural
    // walks (through writ literals, blocks, calls) require a robust
    // AST-walker that respects schema; deferred to Phase 5 fact-base.
    if (node.has_key(la::VALUE)) {
        auto val_av = node.get(la::VALUE.code);
        if (val_av.is_pointer()) {
            auto refs_self_shallow = [&](TinyMapView v) -> bool {
                int32_t vc = code_of(v);
                if (vc == la::VAR_REF) {
                    return str_of(v.get(la::NAME.code)) == name;
                }
                if (vc == la::BINOP || vc == la::UNARY) {
                    if (v.has_key(la::LHS)) {
                        auto la_av = v.get(la::LHS.code);
                        if (la_av.is_pointer() &&
                            code_of(map_of(la_av)) == la::VAR_REF &&
                            str_of(map_of(la_av).get(la::NAME.code)) == name)
                            return true;
                    }
                    if (v.has_key(la::RHS)) {
                        auto ra_av = v.get(la::RHS.code);
                        if (ra_av.is_pointer() &&
                            code_of(map_of(ra_av)) == la::VAR_REF &&
                            str_of(map_of(ra_av).get(la::NAME.code)) == name)
                            return true;
                    }
                }
                return false;
            };
            if (refs_self_shallow(map_of(val_av))) {
                error(std::format("const '{}' references itself in initializer",
                                  name));
            }
            // B-ca-03: const initializer must be a literal expression, simple
            // arithmetic over literals, OR an explicit `metacall <fn>()` —
            // otherwise the bare fn-call is silently inlined at every use
            // site (effectively making `pub const X = compute()` a fn alias,
            // not a constant). Reject anything else with a specific message.
            //
            // Allowed shapes: LIT_*, METACALL, BINOP/UNARY/PAREN_EXPR with
            // const-evaluable children, CAST of const-evaluable, writ-lit
            // (already handled below as WritStatic).
            std::function<bool(TinyMapView)> is_const_evaluable;
            is_const_evaluable = [&](TinyMapView v) -> bool {
                int32_t vc = code_of(v);
                if (vc == la::LIT_INT  || vc == la::LIT_BOOL ||
                    vc == la::LIT_STR  || vc == la::LIT_FLOAT ||
                    vc == la::LIT_CHAR || vc == la::LIT_WSTATIC ||
                    vc == la::LIT_BYTES)
                    return true;
                if (vc == la::WRIT_MAP.code  || vc == la::WRIT_ARRAY.code ||
                    vc == la::WRIT_STR.code  || vc == la::WRIT_INT.code  ||
                    vc == la::WRIT_NEG_INT.code || vc == la::WRIT_FLOAT.code ||
                    vc == la::WRIT_BOOL.code || vc == la::WRIT_NULL.code)
                    return true;  // WritStatic literal — handled separately
                if (vc == la::METACALL) return true;
                // offset_of!(Type, field) lowers to a compile-time i64 const
                // (the field's byte offset — no fn call is inlined), so it is
                // a constant just like a LIT_INT.
                if (vc == la::OFFSET_OF) return true;
                if (vc == la::CAST) {
                    if (!v.has_key(la::VALUE)) return false;
                    return is_const_evaluable(map_of(v.get(la::VALUE.code)));
                }
                if (vc == la::PAREN_EXPR) {
                    if (!v.has_key(la::VALUE)) return false;
                    return is_const_evaluable(map_of(v.get(la::VALUE.code)));
                }
                if (vc == la::UNARY || vc == la::DEREF) {   // `*b"xy"`: a deref of a constant
                    if (!v.has_key(la::VALUE)) return false;
                    return is_const_evaluable(map_of(v.get(la::VALUE.code)));
                }
                if (vc == la::BINOP) {
                    bool lhs_ok = v.has_key(la::LHS) &&
                        is_const_evaluable(map_of(v.get(la::LHS.code)));
                    bool rhs_ok = v.has_key(la::RHS) &&
                        is_const_evaluable(map_of(v.get(la::RHS.code)));
                    return lhs_ok && rhs_ok;
                }
                // Array / tuple literals: defer to lower_const_def's B-ca-05
                // check, which produces a specific "const arrays/tuples not
                // yet supported" diagnostic. Returning true here doesn't
                // accept them — it just lets the more-specific message win.
                if (vc == la::ARR_LIT || vc == la::TUPLE_LIT) return true;
                // `Type::X` with no call parens — a unit enum variant or an
                // associated const: a VALUE, never a call, so nothing inlines
                // at the read site (`const D: Level = Level::Mid;`,
                // `const M: i32 = Cfg::N * 2;`). `Type::f(..)` stays refused:
                // its shape is a static call until the variant is known.
                if (vc == la::ENUM_LIT) return true;
                // Struct / union literal: accept if every field-init's value
                // is itself const-evaluable. §6.1 lets `const X: U = U { a: 1 };`
                // and `static S: U = U { a: 1 };` round-trip through the
                // normal struct-lit shape (Rust accepts these — see
                // `items.union.init.intro` and `items.static`).
                if (vc == la::STRUCT_LIT) {
                    if (!v.has_key(la::ITEMS)) return true;
                    auto inits = arr_of(v.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < inits.size(); ++i) {
                        auto fi = map_of(inits.get(i));
                        int32_t fic = code_of(fi);
                        if (fic == la::FIELD_INIT && fi.has_key(la::VALUE)) {
                            if (!is_const_evaluable(map_of(fi.get(la::VALUE.code))))
                                return false;
                        }
                        // FIELD_SHORTHAND would expand to a VAR_REF — not
                        // const-evaluable on its own. Don't accept it here.
                        else if (fic == la::FIELD_SHORTHAND) return false;
                    }
                    return true;
                }
                // A NAME is a value: a const, a static, a fn item (`idf::<i64>`
                // too, mono instantiates it), a unit struct or variant (lowering
                // resolves it and reports one that names nothing; module scope
                // has no locals). So is a closure
                // literal: at module scope it has nothing to capture. `&X` is
                // the UNARY arm above.
                if (vc == la::VAR_REF || vc == la::GENERIC_REF || vc == la::CLOSURE_EXPR) return true;
                // A place read off a value: `C.f`, `C.0` read; `C[i]` may panic, so a const's runs at
                // compile time (lower_const_def), a static's would at startup — refused there (Rust:
                // a bounds failure is an error of the static's evaluation, at compile time).
                if (vc == la::FIELD_READ || vc == la::TUPLE_INDEX)
                    return v.has_key(la::RECEIVER) && is_const_evaluable(map_of(v.get(la::RECEIVER.code)));
                if (vc == la::INDEX_READ)
                    return code_of(node) != la::STATIC_DEF && v.has_key(la::RECEIVER) && v.has_key(la::VALUE) &&
                           is_const_evaluable(map_of(v.get(la::RECEIVER.code))) &&
                           is_const_evaluable(map_of(v.get(la::VALUE.code)));
                // A call — a tuple-struct or variant constructor, a fn, a method
                // — when its operands are. Whether it RUNS code is a question of
                // the lowered callee (lower_const_def): a const's initializer is
                // evaluated again at every read (B-ca-03), a static's once.
                if (vc == la::CALL || vc == la::STATIC_CALL || vc == la::GENERIC_CALL || vc == la::ENUM_LIT_DATA ||
                    vc == la::METHOD_CALL) {
                    auto operands_ok = [&](const ast::Key& k) {
                        if (!v.has_key(k)) return true;
                        AnyVal av = v.get(k.code);
                        if (av.is_null() || !av.is_pointer()) return true;
                        if (writ::TypeTag::read_before(av.resolve()).type_code() != writ::type_hash::Array) {
                            auto m = map_of(av);   // a `call_arg_list` node, or one operand
                            if (!m.has_key(la::ITEMS)) return is_const_evaluable(m);
                            av = m.get(la::ITEMS.code);
                        }
                        auto items = arr_of(av);
                        for (uint64_t i = 0; i < items.size(); ++i) {
                            auto it = map_of(items.get(i));   // a struct-shaped variant's FIELD_INIT
                            if (!is_const_evaluable(code_of(it) == la::FIELD_INIT && it.has_key(la::VALUE)
                                                    ? map_of(it.get(la::VALUE.code)) : it))
                                return false;
                        }
                        return true;
                    };
                    // A method call's RECEIVER is an operand, a path call's the type it names.
                    return (vc != la::METHOD_CALL || operands_ok(la::RECEIVER)) && operands_ok(la::ARGS) &&
                           operands_ok(la::ITEMS);
                }
                return false;
            };
            if (!is_const_evaluable(map_of(val_av))) {
                const auto saved_line = node_line_;
                node_line_ = get_line(node);   // the item's line, not the last node's
                error(const_init_refusal_(code_of(node) == la::STATIC_DEF, name));
                node_line_ = saved_line;
            }
        }
    }

    // `pub const X: WritStatic = @{...};` semantically replaces the legacy
    // `pub type X = @{...};` form. The literal is a WritStatic value, not
    // a type — but at type-arg positions it functions as a const-generic
    // value with byte-hash identity. Register X as a type alias to that
    // WStaticLit so call-site lookups resolve uniformly with legacy aliases
    // until that path is fully migrated. Generic constants
    // (`pub const X<T1, T2>: WritStatic = @{… <type:T1> …}`) are recorded
    // separately in generic_consts_ and instantiated per use-site.
    if (node.has_key(la::VALUE) && t &&
        TypeRef(t).kind() == LogosType::Kind::Struct &&
        is_writ_static(t)) {
        auto val_av = node.get(la::VALUE.code);
        if (val_av.is_pointer()) {
            auto val_node = map_of(val_av);
            auto vc = code_of(val_node);
            // writ_lit produces LIT_WSTATIC at expression position when
            // the literal flows through a type-arg slot; here the value-AST
            // IS the writ literal (WRIT_MAP / WRIT_ARRAY / scalar).
            // resolve_type's wstatic-lit handling expects a LIT_WSTATIC
            // wrapper. The legacy path went through wstatic_lit_type which
            // emitted LIT_WSTATIC; const_def's value is the bare writ_lit
            // node, so we synthesise a LIT_WSTATIC view by resolving via
            // the LIT_WSTATIC/WRIT_* code path directly.
            //
            // Easiest: detect bare writ_lit AST codes and route them
            // through the existing LIT_WSTATIC handler in resolve_type by
            // synthesising the same shape.
            //
            // BTFL 8b: a quote-emitted const whose value came through
            // parse_wstatic (`= #(cfg)`) carries the LIT_WSTATIC WRAPPER at
            // the value slot (the wstatic_lit_type export's shape), where a
            // source-parsed const carries the bare writ_lit. Normalize by
            // unwrapping — downstream (resolve_wstatic_value, the generic
            // per-use instantiation, const lowering) all expect the bare
            // literal node.
            if (vc == la::LIT_WSTATIC && val_node.has_key(la::VALUE)) {
                val_node = map_of(val_node.get(la::VALUE.code));
                vc = code_of(val_node);
            }
            (void)vc;
            // Attempt resolve: if VALUE node has LIT_WSTATIC code already,
            // resolve_type accepts it. Otherwise, the value is a primary
            // writ_lit AST and we need to detect that here.
            //
            // Generic case: defer to per-use-site instantiation.
            bool has_type_params = false;
            if (node.has_key(la::TYPE_PARAMS)) {
                AnyVal tpav = node.get(la::TYPE_PARAMS.code);
                if (!tpav.is_null()) {
                    auto tplist = map_of(tpav);
                    if (tplist.has_key(la::ITEMS)) {
                        auto items = arr_of(tplist.get(la::ITEMS.code));
                        has_type_params = items.size() > 0;
                    }
                }
            }
            if (!has_type_params) {
                // Non-generic: bind X as a type alias to the resolved
                // WStaticLit. Wrap value in a LIT_WSTATIC-shaped node by
                // calling the existing resolver path.
                TypeRef hs = resolve_type(val_node);
                if (hs && TypeRef(hs).kind() == LogosType::Kind::WStaticLit) {
                    TypeAliasEntry ent{};
                    ent.type = hs;
                    type_aliases_[name] = std::move(ent);
                }
            } else {
                // Generic: parse type_params, save the val_node for per-use-
                // site instantiation. resolve_type's GENERIC_INST handler
                // looks up here.
                std::vector<TypeParam> tps;
                AnyVal tpav = node.get(la::TYPE_PARAMS.code);
                auto tplist = map_of(tpav);
                if (tplist.has_key(la::ITEMS)) {
                    auto items = arr_of(tplist.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < items.size(); ++i) {
                        auto tp_node = map_of(items.get(i));
                        TypeParam tp;
                        tp.name = std::string(str_of(tp_node.get(la::NAME.code)));
                        tps.push_back(std::move(tp));
                    }
                }
                GenericConstEntry ent;
                ent.type_params = std::move(tps);
                ent.value_node = val_node;
                ent.holder = holder_;
                generic_consts_[name] = std::move(ent);
                if (!cur_from_binary_) user_generic_const_keys_.insert(std::string(name));
            }
        }
    }
}

void SemaChecker::collect_trait(TinyMapView node) {
    auto tname = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("trait {}", tname);
    // Push "Self" as a type param so trait method signatures can reference it.
    current_type_params_["Self"] = make_typevar("Self");
    current_trait_name_ = tname;
    SemaTraitInfo info;
    info.name = tname;
    // #438: the identity first — the body's own registrations (rels) key on it.
    info.package = cur_package_;
    stamp_trait_def_(info);
    // T1-9: cross-package visibility (lookup_qualified_<true> checks it).
    info.vis = read_vis(node);
    info.doc = take_pending_doc();
    info.is_writ = pending_trait_is_writ_;
    pending_trait_is_writ_ = false;
    info.must_use = std::exchange(pending_trait_must_use_, std::nullopt);
    info.is_interface = std::exchange(pending_trait_is_interface_, false);
    // Read auto marker
    if (node.has_key(la::IS_AUTO)) {
        AnyVal av = node.get(la::IS_AUTO);
        info.is_auto = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
    }
    // Validate: auto traits must declare no members.
    //
    // ITEMS holds more than just body members: the grammar's `$...` collector
    // also slurps in non-member capture nodes from the rule's leading items —
    // the `pub_vis` visibility node (`pub` / `pub(module)`), and the
    // type-param / supertrait lists for `auto trait T<…>: … {}`. Those are not
    // body items, so a raw `size() > 0` check spuriously rejects every auto
    // trait that carries a visibility modifier, type params, or a supertrait
    // (e.g. `pub auto trait Send {}`). Count only genuine trait members — the
    // same FN / ASSOC_TYPE_DEF / ASSOC_CONST_DEF codes the member-collection
    // loop below recognises.
    if (info.is_auto && node.has_key(la::ITEMS)) {
        auto items = arr_of(node.get(la::ITEMS.code));
        bool has_member = false;
        for (uint64_t i = 0; i < items.size() && !has_member; ++i) {
            auto code = code_of(map_of(items.get(i)));
            has_member = (code == la::FN || code == la::ASSOC_TYPE_DEF
                          || code == la::ASSOC_CONST_DEF);
        }
        if (has_member) {
            error(std::format("auto trait '{}' must have an empty body", tname));
            // Bug 1 fix: clean up Self and trait name before early return to
            // avoid polluting scope for subsequent trait collections.
            current_type_params_.erase("Self");
            current_trait_name_.clear();
            current_trait_tparams_.clear();
            return;
        }
    }
    // Read unsafe marker
    if (node.has_key(la::IS_UNSAFE)) {
        AnyVal av = node.get(la::IS_UNSAFE);
        info.is_unsafe = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
    }
    // Read trait type params (e.g. trait Into<T>)
    info.type_params = read_type_params(node);
    current_trait_tparams_.clear();
    for (auto& tp : info.type_params) current_trait_tparams_.push_back(tp.name);
    info.lifetime_params = read_lifetime_params(node);  // E0262/E0263 live here too
    push_type_params(info.type_params);
    // Read supertraits: trait Foo: Bar + Baz<T> { ... } → SUPERS: { ITEMS: [TRAIT_BOUND(...), ...] }
    if (node.has_key(la::SUPERS)) {
        auto supers_node = map_of(node.get(la::SUPERS.code));
        if (supers_node.has_key(la::ITEMS)) {
            auto supers = arr_of(supers_node.get(la::ITEMS.code));
            for (uint64_t i = 0; i < supers.size(); ++i) {
                auto b = map_of(supers.get(i));
                if (code_of(b) != la::TRAIT_BOUND) continue;
                TraitBound tb;
                tb.trait_name = trait_slot_name_(b);
                read_trait_bound_args(b, tb);
                info.supertraits.push_back(std::move(tb));
            }
        }
    }
    if (node.has_key(la::ITEMS)) {
        auto items = arr_of(node.get(la::ITEMS.code));
        std::string trait_method_sweep_doc;
        int64_t trait_hints = 0;   // ADR 0044 D1: the hints before the next member
        std::string idl_command;   // ADR 0064 D3: `#[command(S)]` before the next method
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto m = map_of(items.get(i));
            if (try_append_doc(trait_method_sweep_doc, m)) continue;
            if (code_of(m) == la::ANNOTATION && str_of(m.get(la::NAME.code)) == "command") {
                node_line_ = get_line(m);
                // `#[command(Scan)]`: one bare name in the argument list.
                std::string named;
                if (m.has_key(la::ARGS) && m.get(la::ARGS.code).is_pointer()) {
                    auto al = map_of(m.get(la::ARGS.code));
                    auto its = al.has_key(la::ITEMS) ? arr_of(al.get(la::ITEMS.code)) : ArrayView{};
                    if (its.size() == 1) {
                        auto a = map_of(its.get(0));
                        if (!a.has_key(la::CODE) && a.has_key(la::NAME)) named = std::string(str_of(a.get(la::NAME.code)));
                    }
                }
                if (!info.is_interface)
                    error("`#[command(S)]` binds a command schema to a method of an `#[interface]` trait");
                else if (named.empty())
                    error("`#[command(S)]` names the command's schema: `#[command(Scan)]`");
                else
                    idl_command = std::move(named);
                continue;
            }
            if (code_of(m) == la::ANNOTATION) {
                check_member_attr_(m);
                trait_hints |= fn_hint_of_(m);
                continue;
            }
            const int64_t member_hints = std::exchange(trait_hints, 0);
            if ((member_hints & ~lir_schema::decl_keys::HintMustUse) && code_of(m) != la::FN && code_of(m) != la::STATIC_FN) {
                node_line_ = get_line(m);
                error("attribute should be applied to a function definition (E0518)");
            }
            if (code_of(m) == la::ASSOC_TYPE_DEF) {
                SemaAssocTypeInfo at;
                at.name = std::string(str_of(m.get(la::NAME.code)));
                at.doc = std::move(trait_method_sweep_doc);
                trait_method_sweep_doc.clear();
                // GAT: read the assoc type's own type params (e.g. type Item<T>)
                at.type_params = read_type_params(m);
                push_type_params(at.type_params);
                if (m.has_key(la::ITEMS)) {
                    auto bounds = arr_of(m.get(la::ITEMS.code));
                    for (uint64_t b = 0; b < bounds.size(); ++b) {
                        auto bnode = map_of(bounds.get(b));
                        if (code_of(bnode) == la::TRAIT_BOUND) {
                            TraitBound tb;
                            tb.trait_name = trait_slot_name_(bnode);
                            resolve_bound_trait_(tb);
                            // `AuthnBackend<User = Self>`: the bound's own
                            // arguments and associated-type equalities.
                            read_trait_bound_args(bnode, tb);
                            at.bounds.push_back(std::move(tb));
                        }
                    }
                }
                // §3 c13 Wave 9 — `type Item = i32;` default RHS. The
                // grammar emits a TYPE slot when the `= type_ref` form
                // matched. An impl that omits this assoc type then
                // falls back to the default (Rust behavior).
                if (m.has_key(la::TYPE)) {
                    // E0121: assoc-type default is an item signature.
                    ItemSignatureGuard sig_guard(in_item_signature_);
                    at.default_type = resolve_type(map_of(m.get(la::TYPE.code)));
                }
                pop_type_params(at.type_params);
                info.assoc_types.push_back(std::move(at));
                continue;
            }
            if (code_of(m) == la::ASSOC_CONST_DEF) {
                SemaAssocConstInfo ac;
                ac.name = std::string(str_of(m.get(la::NAME.code)));
                if (m.has_key(la::TYPE)) {
                    // E0121: assoc-const type is an item signature.
                    ItemSignatureGuard sig_guard(in_item_signature_);
                    ac.type = resolve_type(map_of(m.get(la::TYPE.code)));
                }
                // §6 f1 Wave 9 — `const X: i32 = 42;` default. When the
                // grammar matched the `= expr` form a VALUE slot is set;
                // record so impl that omits this const falls back to it.
                // T2-14: keep the default VALUE ast for projection.
                if (m.has_key(la::VALUE)) {
                    ac.has_default = true;
                    ac.default_value_ast = m.get(la::VALUE.code);
                }
                if (m.has_key(la::TYPE)) ac.type_ast = m.get(la::TYPE.code);
                ac.doc = std::move(trait_method_sweep_doc);
                trait_method_sweep_doc.clear();
                info.assoc_consts.push_back(std::move(ac));
                continue;
            }
            if (code_of(m) == la::REL_SIG) {
                // ADR 0016 §6: `rel edge(parent: i64, …);` — a source-trait
                // vocabulary member. Contextual keyword: the grammar accepts
                // any lead IDENT; only the literal `rel` is legal.
                std::string lead(str_of(m.get(la::REL_KW.code)));
                if (lead != "rel") {
                    error(std::format(
                        "trait '{}': unexpected member '{} {}' — trait bodies "
                        "contain fn / type / const / rel members",
                        tname, lead, std::string(str_of(m.get(la::NAME.code)))));
                    continue;
                }
                TraitRelSig sig;
                sig.rel = std::string(str_of(m.get(la::NAME.code)));
                sig.file = file_;
                sig.line = get_line(node);   // the trait's declaration
                if (m.has_key(la::PARAMS)) {
                    auto cl = map_of(m.get(la::PARAMS.code));
                    if (!cl.is_null() && cl.has_key(la::ITEMS.code)) {
                        auto carr = arr_of(cl.get(la::ITEMS.code));
                        for (uint64_t j = 0; j < carr.size(); ++j) {
                            auto cp = map_of(carr.get(j));
                            if (cp.is_null() || code_of(cp) != la::PARAM) continue;
                            std::string cn(str_of(cp.get(la::NAME.code)));
                            std::string ct = render_type_src_syntactic_(
                                map_of(cp.get(la::TYPE.code)));
                            // The type is RECORDED here and JUDGED in the final
                            // pass (check_rel_column_types): `impl Hash for T`
                            // may be collected after this trait, and a check
                            // that depends on declaration order is a diagnostic
                            // that fires or not by accident.
                            sig.cols.push_back({cn, ct, map_of(cp.get(la::TYPE.code))});
                        }
                    }
                }
                if (sig.cols.empty()) {
                    error(std::format(
                        "trait '{}': rel '{}' needs at least one typed column",
                        tname, sig.rel));
                    continue;
                }
                for (const auto& seen : trait_rels_[info.def]) {
                    if (seen.rel == sig.rel) {
                        // User ASTs re-collect every metaprog round while the
                        // registry persists across rounds (snapshot) — an
                        // IDENTICAL re-collection is confirmation. Divergence
                        // (changed columns) is the real duplicate.
                        bool same = seen.cols.size() == sig.cols.size();
                        if (same)
                            for (size_t ci = 0; ci < sig.cols.size(); ++ci)
                                if (seen.cols[ci].name != sig.cols[ci].name
                                    || seen.cols[ci].ty != sig.cols[ci].ty)
                                    { same = false; break; }
                        if (!same)
                            error(std::format("trait '{}': duplicate rel '{}'",
                                              tname, sig.rel));
                        sig.rel.clear();
                        break;
                    }
                }
                if (!sig.rel.empty()) trait_rels_[info.def].push_back(std::move(sig));
                trait_method_sweep_doc.clear();
                continue;
            }
            if (code_of(m) != la::FN) continue;
            SemaTraitMethodInfo mi;
            mi.name = std::string(str_of(m.get(la::NAME.code)));
            mi.doc = std::move(trait_method_sweep_doc);
            trait_method_sweep_doc.clear();
            // Method-level type params: `fn hash<H: Hasher>(...)`. Push them on the
            // scope stack so resolve_type() can see H inside param/ret types.
            if (m.has_key(la::TYPE_PARAMS)) {
                mi.type_params = read_type_params_from(m, la::TYPE_PARAMS.code);
                push_type_params(mi.type_params);
            }
            // A trait method DECLARATION's where subjects, read here whether or not an impl collects its body.
            // PROBES.md 2026-09-13f-declarrivalland.
            check_where_subjects_resolve_(m);
            if (m.has_key(la::PARAMS)) {
                auto pav = m.get(la::PARAMS.code);
                if (!pav.is_null() && pav.is_pointer()) {
                    auto plist = map_of(pav);
                    if (plist.has_key(la::ITEMS)) {
                        auto params = arr_of(plist.get(la::ITEMS.code));
                        // The trait's `Self`: a `&self` receiver's pointee and what a `self: R` must reach.
                        const TypeRef self_tv = make_typevar("Self");
                        for (uint64_t j = 0; j < params.size(); ++j) {
                            auto p = map_of(params.get(j));
                            refuse_misplaced_implied_self_(p, j);
                            // A declaration without a body binds no parameter: a name or `_` only (rustc).
                            // `&self` / `&mut self` carry no TYPE; `ref x: T` does.
                            if (!m.has_key(la::BODY)) {
                                auto flag = [&](auto key) {
                                    return p.has_key(key) && p.get(key.code).is_value() && p.get(key.code).template as_value<uint8_t>() != 0;
                                };
                                const bool is_ref = flag(la::IS_REF);
                                if ((p.has_key(la::PAT) && p.get(la::PAT.code).is_pointer()) ||
                                    (is_ref && p.has_key(la::TYPE)))
                                    error(std::format("trait '{}': fn '{}': patterns aren't allowed in functions "
                                                      "without bodies (E0642)", tname, mi.name));
                                else if (flag(la::IS_MUT) && !is_ref)
                                    error(std::format("trait '{}': fn '{}': patterns aren't allowed in functions "
                                                      "without bodies (`mut`)", tname, mi.name));
                            }
                            // P2-15: the first param is the `self` receiver if it
                            // lacks an explicit TYPE (`&self`/`&mut self`/`self`)
                            // or is named `self` (`self: &S` — concretely typed).
                            if (j == 0) {
                                bool no_type = !p.has_key(la::TYPE);
                                std::string pn = p.has_key(la::NAME)
                                    ? std::string(str_of(p.get(la::NAME.code))) : "";
                                mi.has_self_receiver = no_type || pn == "self";
                            }
                            if (p.has_key(la::TYPE)) {
                                // E0121: trait-method signatures reject `_`.
                                ItemSignatureGuard sig_guard(in_item_signature_);
                                mi.param_types.push_back(resolve_type(map_of(p.get(la::TYPE.code))));
                                if (j == 0 && mi.has_self_receiver)
                                    note_receiver_decl_(self_tv, mi.param_types.back(), mi.type_params);
                            } else {
                                // `&self` / `&mut self` — no TYPE token, but receiver is
                                // real; synthesize Self so param_types[0] = self for
                                // later arity checks (see sema_expr expected_explicit).
                                TypeRef ty = self_tv;
                                bool is_mut = false;
                                if (p.has_key(la::IS_MUT)) {
                                    AnyVal mv = p.get(la::IS_MUT);
                                    is_mut = !mv.is_null() && mv.is_value() && mv.as_value<uint8_t>() != 0;
                                }
                                ty = make_ref(is_mut, self_tv);
                                mi.param_types.push_back(ty);
                            }
                        }
                    }
                }
            }
            std::vector<TypeParam> rpit_bounds;
            {
                ItemSignatureGuard sig_guard(in_item_signature_);
                auto saved_sink = std::exchange(rpit_bounds_sink_, &rpit_bounds);
                mi.ret_type = m.has_key(la::RET_TYPE)
                    ? resolve_type(map_of(m.get(la::RET_TYPE.code))) : void_t();
                rpit_bounds_sink_ = saved_sink;
            }
            // ADR 0041 D6: `fn f(..) -> impl Tr` in a trait declares an opaque type of the
            // trait, over Self, the trait's and the method's parameters; each impl's method
            // supplies the hidden type (LProgram::opaque_impls). A default body keeps its own.
            if (!rpit_bounds.empty() && !m.has_key(la::BODY) &&
                count_impl_positions_(mi.ret_type) == rpit_bounds.size()) {
                std::vector<std::string> params{"Self"};
                for (auto& tp : info.type_params) params.push_back(tp.name);
                for (auto& tp : mi.type_params) params.push_back(tp.name);
                std::vector<TypeRef> args;
                for (auto& n : params) args.push_back(make_typevar(n));
                std::vector<TypeRef> ops;
                for (size_t k = 0; k < rpit_bounds.size(); ++k) {
                    const std::string key = trait_opaque_key_(cur_package_, tname, mi.name, k);
                    std::string shown;
                    for (auto& b : rpit_bounds[k].bounds) shown += (shown.empty() ? "" : " + ") + b.trait_name;
                    opaque_defs_[key] = OpaqueDef{params, rpit_bounds[k].bounds, shown};
                    ops.push_back(make_opaque_(key, args));
                }
                size_t at = 0;
                mi.ret_type = opaque_positions_(mi.ret_type, ops, at);
            }
            for (auto pt : mi.param_types)
                check_struct_bound_lifetimes_(pt, std::format("trait {}: method '{}'", tname, mi.name));
            check_struct_bound_lifetimes_(mi.ret_type, std::format("trait {}: method '{}'", tname, mi.name));
            {
            auto saved_line = node_line_; auto saved_span = node_span_; auto saved_ctx = ctx_;
            node_line_ = get_line(m); node_span_ = get_span(m);
            ctx_ = std::format("trait {}: method '{}'", tname, mi.name);
            check_output_elision_(mi.ret_type,
                                  m.has_key(la::RET_TYPE) ? map_of(m.get(la::RET_TYPE.code)) : TinyMapView{},
                                  mi.param_types,
                                  mi.has_self_receiver && !mi.param_types.empty() &&
                                      (TypeRef(mi.param_types[0]).kind() == LogosType::Kind::Ref ||
                                       TypeRef(mi.param_types[0]).kind() == LogosType::Kind::MutRef));
            node_line_ = saved_line; node_span_ = saved_span; ctx_ = saved_ctx;
            }
            // P2-15: a `where Self: Sized` method is excluded from the vtable, so
            // it never affects object-safety (the trait-method where-clause is now
            // captured under WHERE — grammar fix). Scan for a `Self: Sized` bound.
            if (m.has_key(la::WHERE)) {
                AnyVal wav = m.get(la::WHERE.code);
                if (!wav.is_null()) {
                    auto wmap = map_of(wav);
                    if (wmap.has_key(la::ITEMS)) {
                        auto witems = arr_of(wmap.get(la::ITEMS.code));
                        for (uint64_t wi = 0; wi < witems.size(); ++wi) {
                            auto witem = map_of(witems.get(wi));
                            if (code_of(witem) != la::TYPE_PARAM) continue;
                            if (!witem.has_key(la::NAME) && witem.has_key(la::TYPE) && witem.has_key(la::ITEMS)) {
                                // `where Self::Item: Ord`: a bound on an item of Self.
                                auto subj = map_of(witem.get(la::TYPE.code));
                                if (code_of(subj) != la::ASSOC_TYPE_REF || !subj.has_key(la::RECEIVER)) continue;
                                auto base = map_of(subj.get(la::RECEIVER.code));
                                if (!base.has_key(la::NAME) || str_of(base.get(la::NAME.code)) != "Self") continue;
                                std::string an(str_of(subj.get(la::FIELD.code)));
                                auto inner = arr_of(witem.get(la::ITEMS.code));
                                for (uint64_t bj = 0; bj < inner.size(); ++bj) {
                                    auto bnode = map_of(inner.get(bj));
                                    if (code_of(bnode) != la::TRAIT_BOUND) continue;
                                    TraitBound rb;
                                    rb.trait_name = trait_slot_name_(bnode);
                                    read_trait_bound_args(bnode, rb);
                                    resolve_bound_trait_(rb);
                                    mi.self_proj_bounds.emplace_back(an, std::move(rb));
                                }
                                continue;
                            }
                            std::string subject(str_of(witem.get(la::NAME.code)));
                            if (subject.empty() || !witem.has_key(la::ITEMS)) continue;
                            auto inner = arr_of(witem.get(la::ITEMS.code));
                            for (uint64_t bj = 0; bj < inner.size(); ++bj) {
                                auto bnode = map_of(inner.get(bj));
                                if (code_of(bnode) == la::LIFETIME_PARAM)
                                    mi.tparam_outlives.emplace_back(subject, trait_slot_name_(bnode));
                                if (code_of(bnode) != la::TRAIT_BOUND) continue;
                                std::string bound_trait = trait_slot_name_(bnode);
                                if (subject == "Self") {
                                    if (bound_trait == "Sized")
                                        mi.requires_sized_self = true;
                                    else {
                                        // `where Self: Clone` (Iterator::cycle): a bound on Self itself, gated
                                        // per impl as `where Self::Item: B` is (an empty item name).
                                        TraitBound rb;
                                        rb.trait_name = bound_trait;
                                        read_trait_bound_args(bnode, rb);
                                        resolve_bound_trait_(rb);
                                        mi.self_proj_bounds.emplace_back("", std::move(rb));
                                    }
                                } else {
                                    // §8.5: a where-bound whose subject is a
                                    // TRAIT type-param (Item, K, …) — captured
                                    // for per-impl default synthesis gating.
                                    TraitBound rb;
                                    rb.trait_name = bound_trait;
                                    resolve_bound_trait_(rb);
                                    mi.where_param_bounds.push_back({subject, bound_trait,
                                        rb.canonical_trait, rb.identity_trait, rb.trait_def});
                                }
                            }
                        }
                    }
                }
            }
            for (auto& tp : mi.type_params)
                for (auto& lt : tp.lifetime_outlives) mi.tparam_outlives.emplace_back(tp.name, lt);
            mi.has_default = m.has_key(la::BODY);
            if (mi.has_default) {
                mi.default_ast    = items.get(i);
                mi.default_holder = holder_;  // remember zone that owns the AST node
                mi.fn_hints       = member_hints;
            }
            mi.fn_hints |= member_hints & lir_schema::decl_keys::HintMustUse;
            if (m.has_key(la::IS_UNSAFE)) {
                AnyVal av = m.get(la::IS_UNSAFE);
                mi.is_unsafe = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
            }
            mi.lifetime_params = read_lifetime_params(m);
            for (auto& l : mi.lifetime_params)
                for (auto& t : info.lifetime_params)
                    if (l == t)
                        error(std::format("trait {}: method '{}': lifetime name '{}' shadows a lifetime name that is already in scope (E0496)", tname, mi.name, l));
            mi.lifetime_outlives = read_lifetime_outlives(m);
            {
                auto w_ = read_lifetime_outlives_from(m, la::WHERE.code);
                for (auto& p : w_) mi.lifetime_outlives.push_back(p);
            }
            if (info.is_interface) {
                IdlMethod im;
                im.trait = tname; im.method = mi.name; im.package = cur_package_;
                im.file = file_; im.ctx = std::format("trait {}: method '{}'", tname, mi.name);
                im.line = get_line(m); im.span = get_span(m);
                im.has_receiver = mi.has_self_receiver;
                im.has_default = mi.has_default;
                im.receiver = mi.has_self_receiver && !mi.param_types.empty() ? mi.param_types[0] : nullptr;
                if (m.has_key(la::PARAMS) && m.get(la::PARAMS.code).is_pointer()) {
                    auto pl = map_of(m.get(la::PARAMS.code));
                    if (pl.has_key(la::ITEMS)) {
                        auto ps = arr_of(pl.get(la::ITEMS.code));
                        for (uint64_t j = mi.has_self_receiver ? 1 : 0; j < ps.size(); ++j) {
                            auto p = map_of(ps.get(j));
                            im.param_names.push_back(p.has_key(la::NAME) ? std::string(str_of(p.get(la::NAME.code))) : "_");
                        }
                    }
                }
                for (size_t j = mi.has_self_receiver ? 1 : 0; j < mi.param_types.size(); ++j)
                    im.param_types.push_back(mi.param_types[j]);
                im.ret_type = mi.ret_type;
                im.lifetime_params = mi.lifetime_params;
                mi.idl_param_names = im.param_names;
                mi.idl_command = idl_command;
                im.command = std::move(idl_command);
                im.order = static_cast<uint32_t>(idl_methods_.size());
                im.type_params = mi.type_params;
                idl_methods_[cur_package_ + "::" + tname + "::" + mi.name] = std::move(im);
            }
            idl_command.clear();
            if (!mi.type_params.empty())
                pop_type_params(mi.type_params);
            info.methods.push_back(std::move(mi));
        }
    }
    // Door 1 of 2 — `lower_fn` bails for any fn collect never registered.
    // ⚠ probe::on arms ONE name per process, so this door answers for BOTH as a
    // disjunction. PROBES.md 2026-09-04d §2.
    {   // LANDED 2026-09-23 (was PROBE trdefchk/trdefnogen): see the template emit in sema.cpp.
        for (auto& m : info.methods) {
            if (!m.has_default) continue;
            auto* saved_holder = holder_;
            if (m.default_holder) holder_ = m.default_holder;
            pending_fn_hints_ = m.fn_hints;
            collect_fn(map_of(m.default_ast), "$traitdef$" + tname, tname);
            holder_ = saved_holder;
        }
    }
    pop_type_params(info.type_params);
    current_type_params_.erase("Self");
    current_trait_name_.clear();
    current_trait_tparams_.clear();

    // #438: the registry holds one entry per trait IDENTITY. Two packages'
    // same-named traits are two entries; a second declaration of the SAME
    // (package, name) is a duplicate, except over a pass-0 placeholder.
    if (info.def) {
        if (auto it = traits_.find(info.def);
            it != traits_.end() && !it->second.predeclared && !tname.empty())
            error(std::format("duplicate trait '{}'", tname));
        if (!cur_from_binary_) user_trait_defs_.insert(info.def);
        traits_[info.def] = std::move(info);
    }
}

const SemaChecker::ImportScope* SemaChecker::file_imports_(const writ::MemHolder* h) {
    auto rit = h ? holder_roots_.find(h) : holder_roots_.end();
    if (rit == holder_roots_.end()) return nullptr;
    auto it = holder_imports_.find(h);
    if (it == holder_imports_.end()) {
        auto* s_holder = holder_; const std::string s_pkg = cur_package_;
        auto s_imports = std::move(cur_imports_);
        holder_ = const_cast<writ::MemHolder*>(h);
        cur_package_ = read_package_name(rit->second);
        cur_imports_ = build_import_scope_(rit->second, /*diagnose=*/false);
        inject_implicit_prelude_(rit->second);
        // The trait's own package is in scope there, as the module's items are in rustc.
        if (!cur_package_.empty()) cur_imports_.wildcard_packages.push_back(cur_package_);
        it = holder_imports_.emplace(h, std::move(cur_imports_)).first;
        holder_ = s_holder; cur_package_ = s_pkg; cur_imports_ = std::move(s_imports);
    }
    return &it->second;
}

SemaChecker::DefaultBodyScope SemaChecker::default_body_scope_(const writ::MemHolder* h) {
    DefaultBodyScope g{this, std::nullopt};
    const ImportScope* imports = file_imports_(h);
    if (!imports) return g;
    g.saved = std::move(cur_imports_);
    g.saved_in_default = std::exchange(in_default_body_, true);
    cur_imports_ = *imports;
    g.saved_emit = emit_pkg_override_;
    g.saved_emit_mod = emit_mod_override_;
    if (emit_pkg_override_.empty()) emit_pkg_override_ = cur_package_, emit_mod_override_ = cur_module_id_;
    g.saved_pkg = std::exchange(cur_package_, read_package_name(holder_roots_.at(h)));
    g.saved_mod = std::exchange(cur_module_id_, pkg_module_(cur_package_));
    return g;
}

const writ::MemHolder* SemaChecker::holder_of_ast_(writ::AnyVal v) const {
    if (v.is_null()) return nullptr;
    const auto* p = reinterpret_cast<const uint8_t*>(v.resolve());
    for (auto& [h, _] : holder_roots_)
        if (h->arena().contains(p)) return h;
    return nullptr;
}

void SemaChecker::inject_implicit_prelude_(TinyMapView root) {
    // The file's `#![no_main]` (Rust): its `fn main` is an ordinary fn, not the entry point.
    file_no_main_ = false;
    if (root.has_key(la::ITEMS)) {
        auto items = arr_of(root.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i)
            if (auto it = map_of(items.get(i)); code_of(it) == la::INNER_ANNOTATION.code && it.has_key(la::NAME) &&
                                               str_of(it.get(la::NAME.code)) == "no_main")
                file_no_main_ = program_no_main_ = true;
    }
    std::string pre = current_prelude_();
    if (pre.empty() || cur_package_ == pre) return;
    if (root.has_key(la::ITEMS)) {
        auto items = arr_of(root.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto it = map_of(items.get(i));
            if (code_of(it) != la::INNER_ANNOTATION.code) continue;
            if (it.has_key(la::NAME) && str_of(it.get(la::NAME.code)) == "no_implicit_prelude")
                return;
            // `#![no_std]` (Rust): the core prelude — logos.lang's — not std's.
            if (it.has_key(la::NAME) && str_of(it.get(la::NAME.code)) == "no_std")
                pre = "logos.lang.prelude";
        }
    }
    if (cur_package_ == pre) return;
    auto& w = cur_imports_.wildcard_packages;
    if (std::find(w.begin(), w.end(), pre) != w.end()) return;
    // The prelude's item re-exports (`pub use p.{AsRef, From};`) name their items here, as the
    // explicit imports' do (build_import_scope_), below this package's items and every glob.
    std::vector<std::string> globs, chain{pre};
    StrSet seen;
    for (auto& p : w) if (seen.insert(p).second) { globs.push_back(p); collect_reexports(p, seen, globs); }
    StrSet cseen;
    cseen.insert(pre);
    collect_reexports(pre, cseen, chain);
    auto declared = [&](const std::string& n) {
        if (defs_.find(DefNs::Type, cur_package_, n) || defs_.find(DefNs::Value, cur_package_, n)) return true;
        for (auto& p : globs) if (defs_.find(DefNs::Type, p, n) || defs_.find(DefNs::Value, p, n)) return true;
        return false;
    };
    for (auto& p : chain)
        if (auto pit = pub_item_aliases_.find(p); pit != pub_item_aliases_.end())
            for (auto& [name, re] : pit->second) {
                if (cur_imports_.item_aliases.count(name) || cur_imports_.value_aliases.count(name) ||
                    !reexport_here_(p, re) || declared(name))
                    continue;
                if (defs_.find(DefNs::Type, re.pkg, re.item)) cur_imports_.item_aliases[name] = {re.pkg, re.item};
                else cur_imports_.value_aliases[name] = {re.pkg, re.item, 0, 0, true};
            }
    w.push_back(pre);
}

// E0407: an impl method its trait does not declare (`impl Eq for X { fn eq }`,
// `Eq` a marker over `PartialEq`) — a supertrait's method included, as in Rust.
// Accepted, it registered a second `eq` beside the PartialEq impl's.
void SemaChecker::check_impl_members_() {
    for (auto& pm : pending_impl_members_) {
        const SemaTraitInfo* ti = pm.trait ? trait_info(pm.trait) : nullptr;
        if (!ti) continue;
        for (auto& [mn, line] : pm.methods) {
            bool declared = false;
            for (auto& tm : ti->methods) if (tm.name == mn) { declared = true; break; }
            if (!declared)
                result_.diags.push_back({Diag::Level::Error, pm.ctx,
                    std::format("method `{}` is not a member of trait `{}` (E0407)", mn, pm.trait_name),
                    pm.file, line, 0});
        }
        // E0437: `type Output` in `impl Fn` (Output is FnOnce's) — the trait's own types only.
        for (auto& [tn, line] : pm.types) {
            bool declared = false;
            for (auto& ta : ti->assoc_types) if (ta.name == tn) { declared = true; break; }
            // `Deref<Target>` / `Index<Idx, Output>` model the associated type as a parameter.
            for (auto& tp : ti->type_params) if (tp.name == tn) { declared = true; break; }
            if (!declared)
                result_.diags.push_back({Diag::Level::Error, pm.ctx,
                    std::format("type `{}` is not a member of trait `{}` (E0437)", tn, pm.trait_name),
                    pm.file, line, 0});
        }
    }
    pending_impl_members_.clear();
}

void SemaChecker::check_value_def_identity() {
    for (auto* m : {&funcs_, &generic_funcs_})
        for (auto& [k, fi] : m->materialized()) {
            if (!fi.def) continue;
            const auto& e = defs_[fi.def];
            if (e.package != fi.package) {
                std::fprintf(stderr, "logosc INTERNAL: fn '%s' carries the id of '%s::%s'\n",
                             k.c_str(), e.package.c_str(), e.name.c_str());
                std::abort();
            }
        }
}

void SemaChecker::check_trait_def_identity() {
    auto fail = [](const std::string& what) {
        std::fprintf(stderr, "logosc INTERNAL: #438 DefTable/registry disagreement: %s\n",
                     what.c_str());
        std::abort();
    };
    for (auto& [id, ti] : traits_) {
        if (!ti.def || ti.def != id)
            fail(std::format("trait '{}::{}' is stored under another trait's id", ti.package, ti.name));
        const auto& e = defs_[id];
        if (e.kind != DefKind::Trait || e.package != ti.package || e.name != ti.name)
            fail(std::format("trait '{}::{}' carries the id of '{}'",
                             ti.package, ti.name, defs_.path(id)));
        if (trait_def_of_key(defs_.path(id)) != id)
            fail(std::format("the path of '{}' does not lead back to it", defs_.path(id)));
    }
    for (auto& [key, ii] : impls_) {
        // The key IS the identity: the trait it is filed under must be the one
        // the impl resolved to where it was written.
        if (ii.trait_def && key.trait_def != ii.trait_def)
            fail(std::format("impl of '{}' for '{}' is filed under '{}'",
                             ii.canonical_trait.empty() ? ii.trait_name : ii.canonical_trait,
                             key.target, defs_.path(key.trait_def)));
    }
}

// ADR 0030 Q1: THE impl-target switch. collect_impl and lower_impl_block key
// a target and bind its `Self` through this one function; `report` is set by
// collect_impl, which says each refusal once.
SemaChecker::ImplTarget SemaChecker::impl_target_(TinyMapView tnode, const std::vector<TypeParam>& impl_tps,
                                                  bool report) {
    ImplTarget r;
    std::string& target = r.key;
    TypeRef& target_resolved = r.self;
    TypeRef& impl_written_ref_slice = r.written_ref_slice;
    if (code_of(tnode) == la::PTR_TYPE) {
        // *const T or *mut T → resolve full type string
        auto resolved = resolve_type(tnode);
        target = type_str(resolved);
        // ⚠ AND CARRY IT. Every sibling branch below binds `target_resolved`;
        // this one resolved the type, spelled its NAME and dropped the type.
        // `Self` then fell through to `lookup_type_by_name("*const u8")`,
        // which has no entry, so `Self` was never bound and `&self` resolved
        // to `&<error>` — a Kind::Error inside a well-typed program's
        // signature. MEASURED: `impl Display for *const u8` in
        // logos.mem.fmt gave `logos.mem.fmt.*const u8__fmt__f__ref_<error>__
        // refmut_Formatter`, and mlir-gen then set that parameter's
        // `llvm.align`/`llvm.dereferenceable` from layout_of's DECLINE
        // default. 361 of the 1913 pass-corpus programs reached it.
        target_resolved = resolved;
    } else if (code_of(tnode) == la::UNSIZED_SLICE_TYPE) {
        // Phase 1B-10: `impl Trait for [T]` — bare unsized-slice
        // self-type. Resolve under `unsized_ok_=true` so the bare
        // `[T]` produces Kind::UnsizedSlice. Mangle:
        //   - `[T]` with TypeVar element → `$slice$T` (generic blanket).
        //   - `[u8]` with concrete element → `$slice$u8` (concrete).
        // Dispatch (sema_expr) matches by the receiver's `[elem]`.
        bool was_ok = unsized_ok_;
        unsized_ok_ = true;
        auto resolved = resolve_type(tnode);
        unsized_ok_ = was_ok;
        target_resolved = resolved;
        TypeRef elem = resolved ? TypeRef(resolved).elem() : TypeRef(nullptr);
        if (elem && TypeRef(elem).kind() == LogosType::Kind::TypeVar) {
            target = "$slice$T";
        } else {
            target = "$slice$" + (elem ? type_str(elem) : std::string("?"));
        }
    } else if (code_of(tnode) == la::DYN_TYPE) {
        // Phase 1B-10: `impl Trait for dyn Foo` — bare dyn-trait
        // self-type. Resolve under `unsized_ok_=true` so the bare
        // `dyn Foo` produces Kind::UnsizedDyn (Phase 1B-4). Mangle:
        //   - `$dyn$Foo` for concrete trait.
        bool was_ok = unsized_ok_;
        unsized_ok_ = true;
        auto resolved = resolve_type(tnode);
        unsized_ok_ = was_ok;
        target_resolved = resolved;
        target = "$dyn$" + (resolved ? std::string(TypeRef(resolved).trait_name())
                                     : std::string("?"));
    } else if (code_of(tnode) == la::REF_TYPE ||
               code_of(tnode) == la::MUT_REF_TYPE) {
        // &T or &mut T → "$ref_Foo" / "$mut_ref_Foo" (base) for generic
        // pointee, "$ref_Foo$G1$i32" for concrete. The "$ref_"/"$mut_ref_"
        // prefix is symbol-safe (no `&` in mangled names) and unambiguous
        // (regular structs can't start with "$"). Mirrors GENERIC_INST.
        auto resolved = resolve_type(tnode);
        target_resolved = resolved;
        std::string prefix = (code_of(tnode) == la::MUT_REF_TYPE) ? "$mut_ref_" : "$ref_";
        TypeRef pointee = resolved ? TypeRef(resolved).pointee() : TypeRef(nullptr);
        // `impl Trait for &[T]` / `&mut [T]`: registered under the SAME
        // `$slice$<elem>` / `$slice$T` key as a bare `impl Trait for [T]`, so
        // the slice-receiver dispatch (try_method_on_slice) finds it.
        if (TypeRef rsp = slice_ref_pointee_of(resolved)) {
            // `&mut [T]` is another type: its own key (`$mut_slice$…`).
            TypeRef selem = rsp.elem();
            const std::string sk = TypeRef(resolved).kind() == LogosType::Kind::MutRef ? "$mut_slice$" : "$slice$";
            target = is_str_type(rsp) ? sk + "str"
                     : (selem && TypeRef(selem).kind() == LogosType::Kind::TypeVar)
                     ? sk + "T"
                     : sk + (selem ? type_str_regions_erased(selem) : std::string("?"));
            // Treat `impl Trait for &[T]` exactly like `impl Trait for [T]`:
            // bind Self to `[T]` so the method body emits under the same
            // `$slice$` symbol the slice-receiver dispatch calls.
            target_resolved = rsp;
            impl_written_ref_slice = resolved;
        } else if (pointee && (TypeRef(pointee).kind() == LogosType::Kind::Struct ||
                        TypeRef(pointee).kind() == LogosType::Kind::ZonedStruct)) {
            target = ref_impl_target_(prefix, pointee);
        } else if (pointee && TypeRef(pointee).kind() == LogosType::Kind::TypeVar) {
            // Phase 1B-8: generic ref-blanket `impl<T> Trait for &T` /
            // `impl<T> Trait for &mut T`. Use a fixed sentinel name so
            // dispatch can find the impl by trait-receiver shape
            // regardless of the typevar's source name. Coherence rules
            // (one such impl per trait/ref-shape) keep this unambiguous.
            target = prefix + "$T";
        } else {
            // Impl keys ignore regions (Rust erases them before selection).
            target = prefix + type_str_regions_erased(resolved);
        }
    } else if (code_of(tnode) == la::GENERIC_INST || qual_generic_target_denoted_(tnode) ||
               qual_generic_target_shadowed_(tnode)) {
        // Concrete generic (e.g. Pair<i32>) → use mangled name; generic (Pair<T>) → base name.
        target = std::string(str_of((code_of(tnode) == la::QUAL_TYPE ? map_of(tnode.get(la::TYPE.code)) : tnode)
                                        .get(la::NAME.code)));
        // A qualified generic target whose name another type holds here: its
        // name folded with its package, as its type encodes it.
        if (qual_generic_target_shadowed_(tnode))
            target += type_module_suffix(target, std::string(str_of(tnode.get(la::NAME.code))) + qual_suffix_(tnode));
        if (impl_tps.empty()) {
            // No own type params — may be a concrete specialization like impl Pair<i32>.
            auto resolved = resolve_type(tnode);
            if (resolved && !TypeRef(resolved).type_args().empty()) {
                bool concrete = true;
                for (auto a : TypeRef(resolved).type_args())
                    if (a && TypeRef(a).kind() == LogosType::Kind::TypeVar) { concrete = false; break; }
                if (concrete) {
                    if (TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                        TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct)
                        target = concrete_struct_name(resolved);
                    target_resolved = resolved;
                }
            } else if (resolved && (TypeRef(resolved).kind() == LogosType::Kind::Struct ||
                                    TypeRef(resolved).kind() == LogosType::Kind::ZonedStruct) &&
                       TypeRef(resolved).struct_name() != target) {
                // `W<>` naming a type its written name does not spell (a
                // block-local `main$W`): keyed and bound as `W` written bare is.
                target = method_owner_base_(std::string(TypeRef(resolved).struct_name()),
                                            TypeRef(resolved).pkg_name());
                target_resolved = resolved;
            } else if (resolved && TypeRef(resolved).kind() == LogosType::Kind::Enum &&
                       TypeRef(resolved).enum_name() != target) {
                target = std::string(TypeRef(resolved).enum_name());
                target_resolved = resolved;
            }
        } else {
            // Generic-target impl like `impl<T: Send> Send for Mutex<T>` — capture
            // the full pattern (Mutex<T> with TypeVar T) for honest bound-check
            // at auto-trait satisfaction time. impl_tps already pushed into scope.
            target_resolved = resolve_type(tnode);
        }
    } else if (code_of(tnode) == la::TUPLE_TYPE) {
        // SL-sl-08: `impl Trait for (A, B, …)` — tuple as impl target.
        // Resolve to a Tuple TypeRef and mangle by arity (generic
        // impl with TypeVar elems → `$tuple$N`) or by element types
        // (concrete impl with monomorphic elems → `$tuple$N$<t1>$<t2>…`).
        // Variadic form `impl<A...> Trait for (A...)` → `$tuple$variadic`.
        auto resolved = resolve_type(tnode);
        target_resolved = resolved;
        if (resolved && TypeRef(resolved).kind() == LogosType::Kind::Void) {
            target = "void";
        } else {
            auto elems = TypeRef(resolved).tuple_elems();
            bool is_variadic_target = false;
            if (elems.size() == 1) {
                TypeRef e0(elems[0]);
                if (e0 && e0.kind() == LogosType::Kind::TypeVar) {
                    std::string tvn(e0.type_var_name());
                    for (auto& itp : impl_tps)
                        if (itp.name == tvn && itp.is_variadic) {
                            is_variadic_target = true;
                            break;
                        }
                }
            }
            if (is_variadic_target) {
                target = "$tuple$variadic";
            } else {
                size_t arity = elems.size();
                bool any_tvar = false;
                for (auto e : elems)
                    if (e && TypeRef(e).kind() == LogosType::Kind::TypeVar)
                        { any_tvar = true; break; }
                target = "$tuple$" + std::to_string(arity);
                if (!any_tvar) {
                    for (auto e : elems) {
                        target += "$";
                        target += (e ? type_str(e) : std::string("?"));
                    }
                }
            }
        }
    } else if (code_of(tnode) == la::ARR_TYPE) {
        // `impl … for [E; N]`: keyed `$array$<E>$<N>` (array_impl_target_key).
        auto resolved = resolve_type(tnode);
        target_resolved = resolved;
        target = array_impl_target_key(resolved);
        if (target.empty()) {
            if (report) error("impl over an array whose element cannot be keyed (a const parameter or an "
                  "associated-type projection inside the element type)");
            target = "$array$?";   // said once; the methods register under a dead key
        }
    } else if (code_of(tnode) == la::FN_PTR_TYPE) {
        // G149-6: `impl<A,B,C> Trait for fn(A,B)->C` — fn-pointer is
        // type-erased to a uniform pointer at the Logos ABI, so the impl
        // covers ALL fn-ptrs of a given arity. Key it by arity: `$fnptr$N`.
        auto resolved = resolve_type(tnode);
        target_resolved = resolved;
        target = "$fnptr$" + std::to_string(TypeRef(resolved).closure_params().size());
    } else {
        std::pair<std::string, std::string> denoted;
        target = impl_target_name_(tnode, true, denoted);
        const std::string written = target;
        // Unfold transparent type aliases so `impl Trait for Alias`
        // registers methods under the aliased type's concrete name.
        auto ait = alias_find(target);
        if (ait != type_aliases_.end() &&
            ait->second.type_params.empty() && ait->second.lifetime_params.empty()) {
            auto aliased = ait->second.type;
            if (aliased && (TypeRef(aliased).kind() == LogosType::Kind::Struct ||
                            TypeRef(aliased).kind() == LogosType::Kind::ZonedStruct)) {
                if (!TypeRef(aliased).type_args().empty()) {
                    target = concrete_struct_name(aliased);
                    target_resolved = aliased;
                } else {
                    target = std::string(TypeRef(aliased).struct_name());
                }
            } else if (TypeRef asp = is_len_pointee(aliased) ? TypeRef(aliased) : slice_ref_pointee_of(aliased)) {
                // As the `&[T]` / `[T]` arms key and bind it: the alias names the type.
                TypeRef selem = asp.elem();
                const bool mut_ref = TypeRef(aliased).kind() == LogosType::Kind::MutRef;
                target = (mut_ref ? "$mut_slice$" : "$slice$") +
                         (is_str_type(asp) ? std::string("str") : selem ? type_str_regions_erased(selem) : std::string("?"));
                target_resolved = asp;
                if (asp != TypeRef(aliased)) impl_written_ref_slice = aliased;
            }
        }
        // A struct or enum its bare name does not denote here (`impl Tr for
        // pkg.S` with `S` shadowed, `use pkg.S as T; impl Tr for T`): keyed by
        // the type's identity, as a receiver lookup composes it, and Self bound to it.
        const auto& [dpkg, dname] = denoted;
        const std::string path = dpkg + "::" + dname;
        const std::string bare = dpkg.empty() ? std::string() : resolve_type_path_(dname);
        if (!dpkg.empty() && (written != dname || bare != path)) {
            auto sit = structs_.find(type_id(dpkg, dname));
            const bool plain = sit != structs_.end() && sit->second.type_params.empty() &&
                               sit->second.lifetime_params.empty();
            std::string key = plain ? method_owner_base_(dname, dpkg) : std::string();
            // The key is the struct's alone: folded apart from its name, or a
            // name no other item holds here.
            // A plain enum: its name folded with its package, as its type encodes.
            auto eit = plain ? enums_.end() : enums_.find(type_id(dpkg, dname));
            const bool plain_enum = eit != enums_.end() && eit->second.type_params.empty() &&
                                    eit->second.lifetime_params.empty();
            if (plain_enum) key = dname + type_module_suffix(dname, dpkg);
            if (!key.empty() && (key != dname || bare.empty() || bare == path)) {
                target = std::move(key);
                target_resolved = plain_enum ? make_enum_type(dname, dpkg) : make_struct_type(dname, dpkg);
            } else if (!plain && dpkg == cur_package_ && bare == path) {
                // A type of this package its own name denotes here too (a
                // block-local `main$E` named `E`): keyed by that name, as
                // written so it would be.
                target = dname;
            } else if (report) {
                error(std::format("impl target `{}::{}`: the name `{}` denotes another type here and this "
                                  "target has no identity apart from it (a generic or lifetime-carrying type "
                                  "written without its arguments, or a homonym in one module); not supported yet",
                                  dpkg, dname, dname));
            }
        }
    }
    return r;
}

static std::string spec_trait_key_(std::string tn) {
    if (auto p = tn.rfind("::"); p != std::string::npos) tn = tn.substr(p + 2);
    if (auto p = tn.rfind('.'); p != std::string::npos) tn = tn.substr(p + 1);
    return tn;
}

void SemaChecker::index_impl_writes_(TinyMapView root) {
    if (!root.has_key(la::ITEMS)) return;
    auto items = arr_of(root.get(la::ITEMS.code));
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto it = map_of(items.get(i));
        if (it.is_null() || code_of(it) != la::IMPL_BLOCK || !it.has_key(la::NAME) || !it.has_key(la::ITEMS)) continue;
        const std::string tn = spec_trait_key_(trait_slot_name_(it));
        auto ms = arr_of(it.get(la::ITEMS.code));
        for (uint64_t k = 0; k < ms.size(); ++k) {
            auto m = map_of(ms.get(k));
            if (m.is_null() || !m.has_key(la::NAME)) continue;
            const int32_t c = code_of(m);
            if (c != la::FN && c != la::STATIC_FN && c != la::ASSOC_TYPE_IMPL && c != la::ASSOC_CONST_IMPL) continue;
            ++spec_impl_writes_[tn][std::string(str_of(m.get(la::NAME.code)))];
            if (m.has_key(la::spec::SPEC_DEFAULT)) spec_traits_.insert(tn);
        }
    }
}

bool SemaChecker::impl_awaits_spec_parent_(TinyMapView node) {
    if (!node.has_key(la::NAME) || spec_traits_.empty()) return false;
    const std::string tn = spec_trait_key_(trait_slot_name_(node));
    if (!spec_traits_.count(tn)) return false;
    const SemaTraitInfo* t = find_trait_iter_scoped(dealias_trait_name_(trait_slot_name_(node)));
    auto wit = spec_impl_writes_.find(tn);
    if (!t || wit == spec_impl_writes_.end()) return false;
    StrSet own;
    if (node.has_key(la::ITEMS)) {
        auto ms = arr_of(node.get(la::ITEMS.code));
        for (uint64_t k = 0; k < ms.size(); ++k)
            if (auto m = map_of(ms.get(k)); !m.is_null() && m.has_key(la::NAME))
                own.insert(std::string(str_of(m.get(la::NAME.code))));
    }
    for (auto& m : t->methods)
        if (!own.count(m.name))
            if (auto c = wit->second.find(m.name); c != wit->second.end() && c->second > 0) return true;
    return false;
}

bool SemaChecker::inherits_spec_item_(TinyMapView node, const std::string& item) {
    if (spec_traits_.empty() || !spec_traits_.count(spec_trait_key_(trait_slot_name_(node)))) return false;
    const obl::ImplTable& table = obl_table_now_();
    const obl::Env& env = obl_env_();
    const std::string key = node_key_(node);
    for (uint32_t i = 0; i < table.size(); ++i) {
        const obl::ImplFact& lo = table.at(i);
        if (lo.negative || obl_infos_[lo.source]->impl_node != key) continue;
        for (uint32_t k : table.of(lo.trait)) {
            const obl::ImplFact& up = table.at(k);
            if (k == i || up.negative) continue;
            const SemaImplInfo* iu = obl_infos_[up.source];
            if (iu->impl_node == key) continue;
            bool writes = false;
            for (auto& [n, _] : iu->own_items) writes = writes || n == item;
            if (writes && obl::specializes(table, env, lo, lo.trait_args, up, up.trait_args)) return true;
        }
    }
    return false;
}

bool SemaChecker::impl_precedes_its_trait_(TinyMapView node) {
    if (!node.has_key(la::NAME)) return false;
    const SemaTraitInfo* t = find_trait_iter_scoped(dealias_trait_name_(trait_slot_name_(node)));
    return t && t->predeclared;
}

// A source member's column `c`, or `c.N` (OQ46, R19): `c` is a column of rel `rn`, and for
// `c.N` its type is a tuple of more than N components. Empty when it holds, else the reason.
std::string SemaChecker::rel_col_bad_(const std::vector<TraitRelCol>& cols, const std::string& trait_name,
                                      const std::string& rn, const std::string& c) {
    const auto dot = c.find('.');
    const std::string base = c.substr(0, dot);
    auto col = std::ranges::find(cols, base, &TraitRelCol::name);
    if (col == cols.end()) return std::format("'{}' is not a column of rel '{}'", base, rn);
    if (dot == std::string::npos) return {};
    const std::string idx = c.substr(dot + 1);
    // `c cell` (ADR 0020 §10 step 5): a positional cell of the column, named at run time.
    if (idx == "cell") return {};
    size_t arity = 0, depth = 0;
    bool elem = false;
    // The column's type as THIS impl sees it: a trait parameter (`rel entry(key: K, …)`)
    // is the impl's trait argument for it, as mp_source_rels_ reads it; still a type
    // variable (`impl<K> Tr<K> for X`), the arity is not judgeable here.
    std::string col_ty = col->ty;
    bool open = false;
    if (auto* tq = find_trait_iter_scoped(trait_name);
        tq && std::ranges::find(tq->type_params, col_ty, &TypeParam::name) != tq->type_params.end())
        if (auto a = current_type_params_.find(col_ty); a != current_type_params_.end() && a->second) {
            open = TypeRef(a->second).kind() == LogosType::Kind::TypeVar;
            if (!open) col_ty = type_str(a->second);
        }
    std::string_view ty = col_ty;
    if (ty.size() > 2 && ty.front() == '(' && ty.back() == ')')
        for (size_t i = 1; i + 1 < ty.size(); ++i) {
            const char ch = ty[i];
            if (ch == '(' || ch == '[' || ch == '<') ++depth;
            else if (ch == ')' || ch == ']' || (ch == '>' && ty[i - 1] != '-')) --depth;
            else if (ch == ',' && depth == 0) { ++arity; elem = false; continue; }
            if (ch != ' ') elem = true;
        }
    arity += elem;
    if (idx.empty() || idx.size() > 9 || !std::ranges::all_of(idx, ::isdigit))
        return std::format("'{}': a tuple index is a decimal integer, and the only word is `cell`", c);
    if (!open && std::stoul(idx) >= arity)
        return std::format("'{}': column '{}' of rel '{}' is '{}', {}", c, base, rn, col_ty,
                           arity ? std::format("a tuple of {} components", arity) : std::string("not a tuple"));
    return {};
}

void SemaChecker::collect_impl(TinyMapView node) {
    // ADR 0061 D1: the block's own items by name, each with its `default` lead.
    auto impl_own_items_ = [&](TinyMapView blk) {
        std::vector<std::pair<std::string, bool>> out;
        if (!blk.has_key(la::ITEMS)) return out;
        auto items = arr_of(blk.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto m = map_of(items.get(i));
            if (m.is_null() || !m.has_key(la::NAME)) continue;
            const int32_t c = code_of(m);
            if (c != la::FN && c != la::STATIC_FN && c != la::ASSOC_TYPE_IMPL && c != la::ASSOC_CONST_IMPL) continue;
            out.emplace_back(std::string(str_of(m.get(la::NAME.code))), m.has_key(la::spec::SPEC_DEFAULT));
        }
        return out;
    };
    collecting_assoc_types_.clear();
    collecting_assoc_consts_.clear();
    collecting_method_keys_.clear();
    std::string impl_doc = take_pending_doc();
    std::string trait_name;
    if (node.has_key(la::NAME)) {
        refuse_ambiguous_trait_(trait_slot_name_(node));
        trait_name = dealias_trait_name_(trait_slot_name_(node));
    }
    bool impl_is_unsafe = false;
    if (node.has_key(la::IS_UNSAFE)) {
        AnyVal av = node.get(la::IS_UNSAFE);
        impl_is_unsafe = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
    }
    bool impl_is_negative = false;
    if (node.has_key(la::IS_NEGATIVE)) {
        AnyVal av = node.get(la::IS_NEGATIVE);
        impl_is_negative = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
    }
    // Push impl's own type params: either from IMPL_TYPE_PARAMS (new generic trait impl
    // form: impl<T> Trait for Struct<T>) or from TYPE_PARAMS (standalone: impl<T> Pair<T>).
    std::vector<TypeParam> impl_tps;
    // B62: impl-level lifetime params from `impl<'a, T>` — used to recognize
    // when a trait-arg lifetime is universally quantified at impl site.
    std::vector<std::string> impl_lt_params;
    // B65: outlives bounds from `impl<'a, 'b: 'a> ...`.
    std::vector<std::pair<std::string, std::string>> impl_lt_outlives;
    auto extract_impl_lt = [&](int32_t field_code) {
        if (!node.has_key(field_code)) return;
        AnyVal tpav = node.get(field_code);
        if (tpav.is_null()) return;
        auto tplist = map_of(tpav);
        if (!tplist.has_key(la::ITEMS)) return;
        auto items = arr_of(tplist.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto it = map_of(items.get(i));
            if (code_of(it) != la::LIFETIME_PARAM) continue;
            impl_lt_params.push_back(std::string(str_of(it.get(la::NAME.code))));
        }
    };
    std::vector<std::pair<TypeRef, TraitBound>> impl_proj_where;
    if (node.has_key(la::IMPL_TYPE_PARAMS)) {
        impl_tps = read_type_params_from(node, la::IMPL_TYPE_PARAMS.code);
        push_type_params(impl_tps);
        fold_impl_where_bounds_(node, impl_tps);
        impl_proj_where = read_proj_where_(node);
        impl_type_params_ = impl_tps;
        extract_impl_lt(la::IMPL_TYPE_PARAMS.code);
        impl_lt_outlives = read_lifetime_outlives_from(node, la::IMPL_TYPE_PARAMS.code);
    } else if (trait_name.empty() && node.has_key(la::TYPE_PARAMS)) {
        where_subject_check_deferred_ = true;   // asked below, once Self is bound
        impl_tps = read_type_params(node);
        where_subject_check_deferred_ = false;
        push_type_params(impl_tps);
        impl_type_params_ = impl_tps;  // so collect_fn includes them in fn.type_params
        extract_impl_lt(la::TYPE_PARAMS.code);
        impl_lt_outlives = read_lifetime_outlives(node);
    }
    // ── THE IMPL HEADER'S OWN BINDERS, NOT THE STRUCT'S SPELLING (2026-08-31n) ──
    // Restoring Self's lifetime args from `ssi->lifetime_params` uses the
    // STRUCT DECLARATION's binder names, which are the impl's names only by
    // COINCIDENCE OF SPELLING. Three legal shapes are refused when they differ,
    // each with "use of undeclared lifetime name" naming a binder the program
    // never wrote (measured, landed tree, one construct apart):
    //     impl<'x> Foo<'x>            → ''a'   (the struct's binder leaks in)
    //     impl Foo<'_>                → ''s'
    //     impl Trait for Foo<'_>      → ''a'
    // and `impl<'a> Foo<'a>` compiles only because the two spellings collide.
    // The impl's OWN binders are `impl_lt_params`, positionally; a slot the
    // impl did not declare (`'_`, or nothing) is an ELIDED one and gets the
    // empty name — which the mint fills with a fresh fn-scope region, exactly
    // as it does for every other elided slot.
    // ⚠ POSITIONAL, and that is a choice: `impl<'a,'b> Pair<'b,'a>` maps by
    // ORDER OF DECLARATION, not by where each name appears in the target. Not
    // worse than the spelling this replaces (which ignored the header
    // entirely), and named in PROBES.md rather than assumed harmless.
    auto self_lt_args_ = [&](const std::vector<std::string>& decl_lts) {
        std::vector<std::string> out(decl_lts.size());
        for (size_t i = 0; i < out.size(); ++i)
            out[i] = (i < impl_lt_params.size()) ? impl_lt_params[i] : std::string{};
        return out;
    };
    // CP-cm-16 follow-up: capture impl-target pattern (set later, after target_resolved
    // is computed). RAII-style restore handled by impl_type_params_.clear() at end of
    // collect_impl — we reset impl_target_typeref_ in the same teardown block.
    impl_target_typeref_ = nullptr;
    impl_written_ref_slice_ = nullptr;
    // B67: pick up the where-clause's outlives + type-outlives bounds too.
    {
        auto where_outlives = read_lifetime_outlives_from(node, la::WHERE.code);
        for (auto& p : where_outlives) impl_lt_outlives.push_back(std::move(p));
        if (node.has_key(la::WHERE)) {
            AnyVal wav = node.get(la::WHERE.code);
            if (!wav.is_null()) {
                auto wmap = map_of(wav);
                if (wmap.has_key(la::ITEMS)) {
                    auto witems = arr_of(wmap.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < witems.size(); ++i) {
                        auto witem = map_of(witems.get(i));
                        if (code_of(witem) != la::TYPE_PARAM) continue;
                        if (!witem.has_key(la::ITEMS)) continue;
                        std::string tname(str_of(witem.get(la::NAME.code)));
                        auto inner = arr_of(witem.get(la::ITEMS.code));
                        TypeParam* target = nullptr;
                        for (auto& tp : impl_tps)
                            if (tp.name == tname) { target = &tp; break; }
                        if (!target) continue;
                        for (uint64_t j = 0; j < inner.size(); ++j) {
                            auto inode = map_of(inner.get(j));
                            if (code_of(inode) != la::LIFETIME_PARAM) continue;
                            target->lifetime_outlives.push_back(
                                std::string(str_of(inode.get(la::NAME.code))));
                        }
                    }
                }
            }
        }
    }
    // TYPE is the target type (simple_type, ptr_type, or GENERIC_INST)
    std::string target;
    TypeRef target_resolved = nullptr;  // concrete resolved type (for Self)
    TypeRef impl_written_ref_slice = nullptr;  // `impl Tr for &[T]`: the reference (the C-OBL fact's Self)
    if (node.has_key(la::TYPE)) {
        auto it = impl_target_(map_of(node.get(la::TYPE.code)), impl_tps, true);
        target = std::move(it.key);
        target_resolved = it.self;
        impl_written_ref_slice = it.written_ref_slice;
    }
    // ADR 0030 S9b: the base a METHOD registers under. A plain nominal struct
    // target is spelled by the one encoder the lookups compose with
    // (concrete_struct_name): the bare written name matched it only while the
    // name was unambiguous (no `$M` fold), by luck.
    const std::string method_base = impl_method_base_(node.has_key(la::TYPE) ? map_of(node.get(la::TYPE.code)) : TinyMapView{}, target, target_resolved);
    // Note: impl_tps are left in current_type_params_ until after collect_fn calls below.
    // CP-cm-16 follow-up: publish impl-target pattern so collect_fn can plant
    // it onto each method's SemaFuncInfo. Carries the full pattern with
    // unsubstituted TypeVars (e.g. `Result<Vec<T>, E>`); finish_generic_call
    // unifies against the concrete receiver to recover impl-level bindings.
    impl_target_typeref_ = target_resolved;
    impl_written_ref_slice_ = impl_written_ref_slice;
    // G149-6: fn-ptr target is type-erased → its methods codegen identically for
    // all A,B,C; collect them NON-generic (don't prepend impl type-params, which
    // would make a never-instantiated template). A,B,C stay pushed for `&Self`.
    if (target.rfind("$fnptr$", 0) == 0)
        impl_type_params_.clear();
    if (trait_name.empty())
        ctx_ = std::format("{}impl {}", impl_is_unsafe ? "unsafe " : "", target);
    else
        ctx_ = std::format("{}impl {} for {}", impl_is_unsafe ? "unsafe " : "", trait_name, target);
    // Set Self → the concrete target type so method signatures resolve *const Self, etc.
    // For generic impl<T> Foo<T>: Self = Foo<T> (TypeVars); for impl Foo<i32>: Self = Foo<i32>.
    // ⚠ `target_resolved` IS NULL FOR A PLAIN NOMINAL TARGET — the last `else`
    // of the switch above spells the target's NAME and drops the type. `Self` is
    // recovered by the fallback chain below; carry it so the trait-conformance
    // check further down can substitute it. PROBES.md 2026-09-04y.
    TypeRef impl_self_ty = nullptr;
    {
        TypeRef& self_type = impl_self_ty;
        // The impl target AS WRITTEN, resolved once: the chain below rebuilds
        // Self from a struct's DECLARED lifetime params mapped POSITIONALLY onto
        // the impl header, and has no enum arm at all. PROBES.md 2026-09-04a.
        TypeRef self_written = nullptr;
        // E0726: an impl header names a lifetime-carrying type WITHOUT its
        // lifetime arguments (`impl S` for `struct S<'a>`). rustc: "implicit
        // elided lifetime not allowed here" — write `S<'_>` or `impl<'a>
        // S<'a>`. An impl header is not an elision scope (#465).
        if (node.has_key(la::TYPE)) {
            auto wnode = map_of(node.get(la::TYPE.code));
            const int32_t wc = code_of(wnode);
            if ((wc == la::GENERIC_INST || wc == la::TYPE_REF) && wnode.has_key(la::NAME)) {
                // By NAME, not by resolving: an impl target may not be a
                // resolvable type at collect time (a datatype implementor).
                std::string nm(str_of(wnode.get(la::NAME.code)));
                size_t arity = 0;
                if (auto [sp_, si_] = find_struct_by_name(nm); si_) arity = si_->lifetime_params.size();
                else if (auto [ep_, ei_] = find_enum_by_name(nm); ei_) arity = ei_->lifetime_params.size();
                size_t written = 0;
                if (wc == la::GENERIC_INST && wnode.has_key(la::ITEMS)) {
                    auto items = arr_of(wnode.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < items.size(); ++i)
                        if (code_of(map_of(items.get(i))) == la::LIFETIME_PARAM) ++written;
                }
                if (written < arity)
                    error(std::format("implicit elided lifetime not allowed here (E0726): '{}' takes {} "
                                      "lifetime argument(s) — name them in the impl header (`'_`, or "
                                      "`impl<'a> ...` with `'a`)", nm, arity));
            }
        }
        if (!target_resolved && node.has_key(la::TYPE)) {
            auto wnode = map_of(node.get(la::TYPE.code));
            if (code_of(wnode) == la::GENERIC_INST) {
                TypeRef wres = resolve_type(wnode);
                if (wres && !wres.lifetime_args().empty()) self_written = wres;
            }
        }
        if (self_written) {
            self_type = self_written;
        } else if (target_resolved) {
            // Concrete specialization: use the fully resolved type (preserves type_args).
            self_type = target_resolved;
        } else {
            std::string base_target = target;
            if (auto d = base_target.find('$'); d != std::string::npos)
                base_target = base_target.substr(0, d);
            // Try struct first (target, then base_target)
            auto [spkg_t, ssi_t] = find_struct_by_name(target);
            auto [spkg_b, ssi_b] = find_struct_by_name(base_target);
            SemaStructInfo* ssi_found = ssi_t ? ssi_t : ssi_b;
            std::string sname = ssi_t ? target : (ssi_b ? base_target : "");
            std::string spkg  = ssi_t ? spkg_t : spkg_b;
            if (ssi_found) {
                // PROBE ltmintinst — BUG 2'S REPAIR WAS GATED ON THE WRONG
                // QUESTION. "Include the struct's lifetime params so Self
                // carries lifetime_args" sits inside `!impl_tps.empty()`, which
                // asks whether the impl has TYPE parameters; whether Self needs
                // lifetime args is a property of the STRUCT. `impl<'a> Src<'a>
                // for H<'a>` has no type params, so Self was built as plain `H`
                // with the lifetime slot ABSENT — and rule 16 says an absent
                // fact and a recorded-empty one are different only at the
                // MINTING site: door 3 fills the absent slot with a FRESH
                // region, `self.raw()` reads `'a` off it, and
                // bc_ltscope_impl_legal_shapes is refused with "expected
                // &'a i32, got &i32". Measured on t1 (PROBES.md 2026-08-31j).
                std::vector<std::string> lt_args = self_lt_args_(ssi_found->lifetime_params);
                // The impl's parameters are the struct's arguments only when the
                // struct HAS type parameters: `impl<'a, T> FnLike<&'a T> for
                // Identity` is Self = `Identity`, not `Identity<T>` (ADR 0030 S9).
                if (!impl_tps.empty() && !ssi_found->type_params.empty()) {
                    std::vector<TypeRef> tv_args;
                    for (auto& tp : impl_tps)
                        tv_args.push_back(make_typevar(tp.name));
                    self_type = make_generic_struct(sname, std::move(tv_args), std::move(lt_args), spkg);
                } else if (!lt_args.empty() &&
                           (logos::probe::arm_inst() || logos::probe::arm_subst())) {
                    logos::probe::census("self.lts-restored.implheader");
                    self_type = make_generic_struct(sname, {}, std::move(lt_args), spkg);
                } else {
                    self_type = make_struct_type(sname, spkg);
                }
            } else {
                // Try datatype
                auto [dpkg_t, dsi_t] = find_datatype_by_name(target);
                auto [dpkg_b, dsi_b] = find_datatype_by_name(base_target);
                SemaStructInfo* dsi_found = dsi_t ? dsi_t : dsi_b;
                std::string dname = dsi_t ? target : (dsi_b ? base_target : "");
                std::string dpkg  = dsi_t ? dpkg_t : dpkg_b;
                if (dsi_found) {
                    // Bug 3: datatypes with lifetime params also need lifetime_args in Self.
                    if (!impl_tps.empty() && !dsi_found->type_params.empty()) {
                        std::vector<TypeRef> tv_args;
                        for (auto& tp : impl_tps)
                            tv_args.push_back(make_typevar(tp.name));
                        std::vector<std::string> lt_args = dsi_found->lifetime_params;
                        self_type = make_generic_datatype(dname, std::move(tv_args), std::move(lt_args), dpkg);
                    } else {
                        self_type = make_datatype_type(dname, dpkg);
                    }
                } else {
                    // Blanket impl (impl<T: Bound> Trait for T): target IS a type
                    // parameter in impl_tps.  Self resolves to that TypeVar so
                    // method signatures with `&self`/`*const Self` see it, and
                    // the bound's trait methods become callable on self.
                    for (auto& tp : impl_tps) {
                        if (tp.name == target) {
                            self_type = make_typevar(target);
                            break;
                        }
                    }
                    // Primitive target (e.g. impl Hash for i32): look up by name.
                    if (!self_type) {
                        if (auto prim_t = lookup_type_by_name(target))
                            self_type = prim_t;
                    }
                }
            }
        }
        // Phase 1B-11: when target_resolved is set to an unsized self-type
        // kind (UnsizedSlice / UnsizedDyn from the 1B-10 grammar paths),
        // prefer it over the name-based lookup so method signatures see
        // Self = UnsizedSlice<...> / UnsizedDyn<...>; `&Self` is then the
        // fat pointer (`&[T]`, or the TraitObject resolve_type folds `&dyn` to).
        if (target_resolved &&
            (is_len_pointee(target_resolved) ||
             TypeRef(target_resolved).kind() == LogosType::Kind::UnsizedDyn)) {
            self_type = target_resolved;
        }
        // `impl Trait for str`: Self = `str`, so `&Self` is `&str`.
        if (target == "str") self_type = str_t();
        // `impl Tr for &[T]` / `for &str`: the methods share the slice's `$slice$` symbols, but
        // `Self` is the written reference (Rust), so `self` by value is `&[T]` and `-> Self`
        // returns one.
        if (impl_written_ref_slice) self_type = impl_written_ref_slice;
        // G149-6: a fn-ptr target binds Self to the resolved FnPtr so `&Self`
        // resolves (codegens as a plain ptr).
        if (!self_type && target_resolved)
            self_type = target_resolved;
        if (self_type) {
            int impl_anon_n = 0;
            TypeRef named = name_impl_anon_lts_(self_type, impl_anon_n);
            if (named != self_type) { logos::probe::census("selfregion.collect.named"); self_type = named; }
        }
        if (self_type)
            current_type_params_["Self"] = self_type;
        // An inherent impl is its type's crate's (rustc E0116), and a primitive / reference / slice / tuple
        // has none outside the library that defines the language (E0390). The library writes them across
        // its packages, as core and alloc do under `rustc_allow_incoherent_impl`; an archive's impls were
        // checked where it was built.
        if (trait_name.empty() && self_type && !cur_from_binary_ && cur_package_ != "logos" &&
            !cur_package_.starts_with("logos.")) {
            const auto sk = TypeRef(self_type).kind();
            // A nominal type: one a package defines (a struct / enum, a trait's object, `Box<dyn Tr>` — a Box);
            // a primitive, reference, slice, tuple or raw pointer has none.
            const bool adt = sk == LogosType::Kind::Struct || sk == LogosType::Kind::ZonedStruct ||
                             sk == LogosType::Kind::Enum || type_local_to_module_(self_type, cur_module_id_) ||
                             !TypeRef(self_type).pkg_name().empty();
            if (sk == LogosType::Kind::TypeVar)
                error(std::format("no nominal type found for inherent implementation: `impl {}` (E0118); "
                                  "a type parameter has no inherent impls", type_display(self_type)));
            else if (!adt && sk != LogosType::Kind::Error)
                error(std::format("cannot define inherent `impl` for primitive types: `impl {}` (E0390); "
                                  "define and implement a trait instead", type_display(self_type)));
            else if (adt && !type_local_to_module_(self_type, cur_module_id_))
                error(std::format("cannot define inherent `impl` for a type outside of the crate where the type "
                                  "is defined: `impl {}` (E0116); define and implement a trait or new type instead",
                                  type_display(self_type)));
        }
    }
    // The header's where SUBJECTS, every impl form, once Self is bound. PROBES.md 2026-09-13f-declarrivalland.
    check_where_subjects_resolve_(node);
    // Verify trait exists (only for trait impls)
    // Copy and Drop are built-in marker traits — not always visible through
    // the dependency-graph (pub trait + use isn't enough when the target
    // type's own package re-imports a different non-pub Drop, e.g. std.string
    // and writ.zone both used to declare local `trait Drop`). Treating Drop
    // as a built-in matches Copy and lets the impl resolve via name alone.
    const bool builtin_marker_ = !trait_name.empty() &&
        !(trait_name != "Copy" && trait_name != "Drop");
    const bool trait_is_drop_ = builtin_marker_ && trait_name != "Copy";
    if (!trait_name.empty() && !builtin_marker_ && !resolve_trait(trait_name))
        error(std::format("impl: unknown trait '{}'", trait_name));
    // rustc check_drop_impl: E0120 / E0366 / E0367 at the declaration. PROBES.md 2026-09-02u.
    if (trait_is_drop_) check_drop_impl_wf(target, target_resolved, impl_tps, node);
    // Phase 6: scope the impl's trait name so `Self::Item<X>` inside
    // method bodies / signatures resolves before impls_ is populated.
    // Scoped to THIS impl: left set, the name and args leaked into every later
    // struct body and free fn the collector visited (ADR 0030 S9 row 1 keyed a
    // struct-body method by the previous impl's trait arguments).
    struct ImplTraitScope {
        std::string& name; std::vector<TypeRef>& args; std::vector<std::string>& lts; std::string saved_name;
        std::vector<TypeRef> saved_args; std::vector<std::string> saved_lts;
        ~ImplTraitScope() { name = std::move(saved_name); args = std::move(saved_args); lts = std::move(saved_lts); }
    } impl_trait_scope_{current_impl_trait_name_, current_impl_trait_args_, current_impl_trait_lts_,
                        current_impl_trait_name_, current_impl_trait_args_, current_impl_trait_lts_};
    current_impl_trait_name_ = trait_name;
    struct ImplNodeScope {
        std::string& slot; std::string saved;
        ~ImplNodeScope() { slot = std::move(saved); }
    } impl_node_scope_{current_impl_node_, std::exchange(current_impl_node_, node_key_(node))};
    // Resolve the trait's PACKAGE once, through the reader that already
    // implements Rust's shadowing order (cur_package_::Name first). A user
    // `trait Drop` in this package resolves to THIS package; the prelude's
    // resolves to logos.lang.drop. Empty when the name resolves to nothing
    // (builtin_marker_ lets `Drop`/`Copy` impls through with no declaration).
    current_impl_trait_package_.clear();
    if (!trait_name.empty()) {
        auto* tit_ = find_trait_iter_scoped(trait_name);
        if (tit_) current_impl_trait_package_ = tit_->package;
    }
    // Resolve trait type args (e.g. impl Into<i32> for Celsius → T=i32)
    // and push them into current_type_params_ so method sigs resolve correctly.
    std::vector<TypeRef> trait_type_args;
    // Trait parameters an impl generic of the same name shadows; bound for inherited defaults only.
    std::vector<std::pair<std::string, TypeRef>> trait_binds_shadowed;
    // B62: parallel collection of lifetime args at trait position
    // (`impl Trait<'a, T>` → ["a"]). Skipped from type_args resolution but
    // captured for HRTB satisfaction check at bound time.
    std::vector<std::string> trait_lt_args;
    if (!trait_name.empty() && node.has_key(la::TYPE_PARAMS)) {
        AnyVal tpav = node.get(la::TYPE_PARAMS.code);
        if (!tpav.is_null()) {
            auto tplist = map_of(tpav);
            if (tplist.has_key(la::ITEMS)) {
                auto items = arr_of(tplist.get(la::ITEMS.code));
                for (uint64_t i = 0; i < items.size(); ++i) {
                    auto item = map_of(items.get(i));
                    // L1: skip LIFETIME_PARAM entries — they're lifetime
                    // arg position in `impl Foo<'a> for ...`. Logos doesn't
                    // track regions structurally for trait dispatch, and
                    // resolve_type would error on code 131 (LIFETIME_PARAM).
                    if (code_of(item) == la::LIFETIME_PARAM) {
                        trait_lt_args.push_back(
                            std::string(str_of(item.get(la::NAME.code))));
                        continue;
                    }
                    // A bare `[T]` / `dyn Tr` trait argument (`impl Deref<[T]> for
                    // Vec<T>`) is a `?Sized` position, as in Rust.
                    // So is any argument of a `T: ?Sized` trait parameter, where
                    // `str` means the unsized `str` (`impl AsRef<str> for String`).
                    bool was_ok = unsized_ok_;
                    if (code_of(item) == la::UNSIZED_SLICE_TYPE || code_of(item) == la::DYN_TYPE)
                        unsized_ok_ = true;
                    if (auto* tq = find_trait_iter_scoped(trait_name);
                        tq && trait_type_args.size() < tq->type_params.size() &&
                        !tq->type_params[trait_type_args.size()].implicit_sized)
                        unsized_ok_ = true;
                    trait_type_args.push_back(resolve_type_arg_(item));   // a const item is a const argument
                    unsized_ok_ = was_ok;
                }
            }
        }
    }
    // Every trait parameter the header leaves out, whether or not it names any (`impl Deref for D<T>`).
    if (!trait_name.empty()) {
        auto* tit = find_trait_iter_scoped(trait_name);
        // Rust's spelling of a Logos trait parameter that Rust declares as an
        // associated type: `impl Index<i64> for S { type Output = i64; .. }` is
        // `impl Index<i64, i64>` (the bound side: read_trait_bound_args).
        if (tit && trait_type_args.size() < tit->type_params.size() && node.has_key(la::ITEMS)) {
            auto body = arr_of(node.get(la::ITEMS.code));
            while (trait_type_args.size() < tit->type_params.size()) {
                // A parameter with a default takes it when left out (`impl Add for P`).
                if (tit->type_params[trait_type_args.size()].default_type) break;
                const std::string& pn = tit->type_params[trait_type_args.size()].name;
                TypeRef bound_t = nullptr;
                for (uint64_t i = 0; i < body.size() && !bound_t; ++i) {
                    auto m = map_of(body.get(i));
                    if (code_of(m) == la::ASSOC_TYPE_IMPL && m.has_key(la::TYPE) &&
                        str_of(m.get(la::NAME.code)) == pn) {
                        bool was_ok = unsized_ok_;   // a `T: ?Sized` parameter, as in the header spelling
                        if (!tit->type_params[trait_type_args.size()].implicit_sized) unsized_ok_ = true;
                        bound_t = resolve_type(map_of(m.get(la::TYPE.code)));
                        unsized_ok_ = was_ok;
                    }
                }
                // Not bound in the body (Rust's `impl IndexMut<i64> for S` takes
                // Output from the Index impl): read it off a method the trait
                // declares with it — `fn index_mut(..) -> &mut Output` written
                // `-> &mut i64`.
                for (auto& tm : tit->methods) {
                    if (bound_t) break;
                    std::function<TypeRef(TypeRef, TypeRef)> pick = [&](TypeRef d, TypeRef a) -> TypeRef {
                        if (!d || !a) return nullptr;
                        if (TypeRef(d).kind() == LogosType::Kind::TypeVar)
                            return TypeRef(d).type_var_name() == pn ? a : TypeRef(nullptr);
                        if (TypeRef(d).kind() != TypeRef(a).kind()) return nullptr;
                        if (is_ref_like(TypeRef(d).kind()) || TypeRef(d).kind() == LogosType::Kind::Ptr)
                            return pick(TypeRef(d).pointee(), TypeRef(a).pointee());
                        return nullptr;
                    };
                    for (uint64_t i = 0; i < body.size() && !bound_t; ++i) {
                        auto m = map_of(body.get(i));
                        if (code_of(m) != la::FN || str_of(m.get(la::NAME.code)) != tm.name ||
                            !m.has_key(la::RET_TYPE))
                            continue;
                        bound_t = pick(tm.ret_type, resolve_type(map_of(m.get(la::RET_TYPE.code))));
                    }
                }
                if (!bound_t) break;
                trait_type_args.push_back(bound_t);
            }
        }
        if (tit) {
            // The impl's own generics are its scope (Rust): a trait parameter spelled like one
            // (`impl<T> From<&[T]> for Box<[T]>`) is not bound over it, or the impl's written
            // `&[T]` resolves `T` as `&[T]`. It binds only around an inherited default's
            // collection, which is written in the trait's terms.
            for (size_t i = 0; i < tit->type_params.size() &&
                                i < trait_type_args.size(); ++i) {
                const auto& tn = tit->type_params[i].name;
                if (std::any_of(impl_tps.begin(), impl_tps.end(),
                                [&](const TypeParam& tp) { return tp.name == tn; }))
                    trait_binds_shadowed.emplace_back(tn, trait_type_args[i]);
                else
                    current_type_params_[tn] = trait_type_args[i];
            }
            // An omitted parameter is its default, read with `Self` the impl's type
            // (`impl PartialEq for V` is `PartialEq<V>`): a default method's `&Rhs`
            // resolves under it.
            SemaSubst self_s;
            if (auto st = current_type_params_.find("Self"); st != current_type_params_.end() && st->second)
                self_s["Self"] = st->second;
            for (size_t i = trait_type_args.size(); i < tit->type_params.size(); ++i)
                if (tit->type_params[i].default_type)
                    current_type_params_[tit->type_params[i].name] =
                        subst_type_sema(tit->type_params[i].default_type, self_s);
        }
    }
    // G156-1: expose this impl's concrete trait type-args to collect_fn so the
    // method collision-detection can mangle by them (empty for inherent impls).
    current_impl_trait_args_ = trait_type_args;
    current_impl_trait_lts_ = trait_lt_args;
    // Detect blanket impl: `impl<T: Bound> Trait for T` — target IS one of
    // this impl's own type parameters.  Methods are collected as generic fns
    // (target becomes the TypeVar name, e.g. "T__method"); later, at call
    // sites on concrete types satisfying Bound, we instantiate the blanket.
    bool is_blanket = false;
    std::string blanket_bound_trait;
    std::vector<std::string> blanket_extra_bounds;
    // B-mv-03: identities parallel to the two above (see BlanketImpl).
    // `blanket_trait_canonical` is the identity of the trait BEING implemented;
    // resolved here rather than reusing `coh_trait` (computed at the bottom of
    // this function) only because the pushes below happen first. Same call, same
    // scope, so the two agree by construction — `check_impl_registry_key_identity`
    // is what makes "by construction" mechanical rather than asserted.
    std::string blanket_trait_canonical =
        trait_name.empty() ? std::string() : canonical_trait_name(trait_name);
    std::string blanket_bound_canonical;
    std::vector<std::string> blanket_extra_canonical;
    // ADR 0008: associated-type equality clauses parallel to the bound list.
    std::vector<std::pair<std::string, TypeRef>> blanket_primary_assoc_eqs;
    std::vector<std::pair<std::string,
        std::vector<std::pair<std::string, TypeRef>>>> blanket_extra_assoc_eqs;
    if (!trait_name.empty()) {
        for (auto& tp : impl_tps) {
            if (tp.name == target) {
                is_blanket = true;
                if (!tp.bounds.empty()) {
                    blanket_bound_trait = tp.bounds[0].trait_name;
                    // B-mv-03: the bound's IDENTITY, already captured on the
                    // TraitBound at read time (read_trait_bound_args) in THIS
                    // impl's declaring scope. THIS is the string the blanket
                    // walk asks the registry with — `impl<T: Hash> Marker for T`
                    // written next to a package-local `trait Hash` must admit
                    // that Hash's concretes and not the stdlib Hash's.
                    blanket_bound_canonical = tp.bounds[0].canonical_trait;
                    blanket_primary_assoc_eqs = tp.bounds[0].assoc_eqs;
                    for (size_t bi = 1; bi < tp.bounds.size(); ++bi) {
                        blanket_extra_bounds.push_back(tp.bounds[bi].trait_name);
                        blanket_extra_canonical.push_back(tp.bounds[bi].canonical_trait);
                        blanket_extra_assoc_eqs.emplace_back(
                            tp.bounds[bi].trait_name, tp.bounds[bi].assoc_eqs);
                    }
                }
                break;
            }
        }
    }

    // Snapshot blanket_impls_ size so we can detect after the items loop
    // whether *any* per-method blanket entry got pushed. Blankets that
    // declare only assoc-types (no fn methods) need a marker entry so
    // trait-satisfaction queries can find them — without it,
    // C-OBL would report the blanket trait as
    // unsatisfied for any concrete that depends on it.
    size_t blanket_size_before = blanket_impls_.size();

    // Register impl methods as free functions with mangled names: Target__method
    // Also collect associated type definitions.
    // ADR 0054 D3: a trait impl's items take the trait's visibility.
    const SemaTraitInfo* vis_trait = trait_name.empty() ? nullptr : find_trait_iter_scoped(trait_name);
    const Visibility trait_item_vis = vis_trait ? vis_trait->vis : Visibility{true, {}};
    // Skip if already registered (e.g. class methods defined inline).
    if (node.has_key(la::ITEMS)) {
        auto items = arr_of(node.get(la::ITEMS.code));
        // Phase A.2: sweep doc-lines into pending_doc_ so the next
        // collect_fn invocation picks them up via take_pending_doc().
        pending_doc_.clear();
        pending_fn_hints_ = 0;
        pending_define_opaque_.clear();
        for (uint64_t i = 0; i < items.size(); ++i) {
            auto m = map_of(items.get(i));
            if (try_append_doc(pending_doc_, m)) continue;
            // ADR 0061 D1: the contextual lead of an impl item. Its text is
            // `default` (any other bare word before `fn`/`type`/`const` is not
            // an item), and only a trait impl's item may be overridden.
            if (m.has_key(la::spec::SPEC_DEFAULT)) {
                node_line_ = get_line(m);
                const std::string_view lead = str_of(m.get(la::spec::SPEC_DEFAULT.code));
                if (lead != "default")
                    error(std::format("expected an impl item, found `{}` (only `default` may precede `fn`, `type` or `const`)", lead));
                else if (trait_name.empty())
                    error(std::format("`default` is only allowed on items of a trait impl: `impl {}` is inherent", target));
            }
            if (!trait_name.empty() && m.has_key(la::IS_PUB)) {
                node_line_ = get_line(m);
                error(std::format("visibility qualifiers are not permitted here (E0449): the items of `impl {} for {}` "
                                  "take the trait's visibility", trait_name, target));
            }
            if (code_of(m) == la::ANNOTATION) {
                check_member_attr_(m);
                pending_fn_hints_ |= fn_hint_of_(m);
                read_define_opaque_(m);
                continue;
            }
            if ((pending_fn_hints_ & ~lir_schema::decl_keys::HintMustUse) && code_of(m) != la::FN && code_of(m) != la::STATIC_FN) {
                node_line_ = get_line(m);
                error("attribute should be applied to a function definition (E0518)");
                pending_fn_hints_ = 0;
            }
            if (code_of(m) == la::REL_OP) {
                // ADR 0024 S6: `op entry.key eq = __ctr_at_Hs…  exact;` — ONE
                // access operation the source publishes. Collected onto the
                // rel binding it names, so a planner reads what the source
                // SAYS rather than guessing from a materializer's name.
                std::string lead(str_of(m.get(la::REL_KW.code)));
                if (lead == "estimate" || m.has_key(la::ARGS)) {
                    // ADR 0048 R11.3 — `estimate <rel>(c1, …, cD) = <fn>;`: its own
                    // member, never an agg, so a `count()` is never answered by it.
                    // The fn's shape is checked where the source_rels records are built.
                    std::string rn(str_of(m.get(la::TYPE_NAME.code)));
                    std::string fn(str_of(m.get(la::NAME.code)));
                    std::vector<std::string> cols;
                    auto carr = arr_of(map_of(m.get(la::ARGS.code)).get(la::ITEMS.code));
                    for (uint64_t k = 0; k < carr.size(); ++k)
                        cols.push_back(rel_col_text_(map_of(carr.get(k))));
                    std::string bad =
                        lead != "estimate" ? std::format("`{} {}(…)` — a column list follows only `estimate`", lead, rn)
                        : !m.has_key(la::ARGS) ? std::format("`estimate {}` — write `estimate {}(<c1>, …, <cD>) = <fn>;`", rn, rn)
                        : cols.empty() || cols.size() > 4 ? std::format("`estimate {}` takes 1 to 4 columns, got {}", rn, cols.size())
                        : std::string();
                    for (size_t k = 0; bad.empty() && k < cols.size(); ++k)
                        if (std::find(cols.begin(), cols.begin() + k, cols[k]) != cols.begin() + k)
                            bad = std::format("`estimate {}` names column '{}' twice", rn, cols[k]);
                    auto rel = std::ranges::find(source_impls_[target], rn, &SourceRelBind::rel);
                    if (bad.empty() && rel == source_impls_[target].end())
                        bad = std::format("`estimate {}` names no bound rel — declare "
                                          "`rel {} = <materializer>;` in this impl first", rn, rn);
                    for (size_t k = 0; bad.empty() && k < cols.size(); ++k)
                        if (std::string why = rel_col_bad_(rel->cols, trait_name, rn, cols[k]); !why.empty())
                            bad = std::format("`estimate {}` — {}", rn, why);
                    if (bad.empty() && !rel->est_fn.empty() && (rel->est_fn != fn || rel->est_cols != cols))
                        bad = std::format("`estimate {}` declared twice — a rel has at most one estimate", rn);
                    if (!bad.empty()) {
                        error(std::format("impl for '{}': {}", target, bad));
                        continue;
                    }
                    rel->est_fn = fn;
                    rel->est_cols = std::move(cols);
                    continue;
                }
                const bool agg = lead == "agg";
                if ((lead == "distinct" && !m.has_key(la::OP)) || agg) {
                    // #726 — `distinct <rel>.<col> = <fn>;`, and ADR 0048 R9.3
                    // `agg <rel>.<col> count = <fn> [exact];`: a (column, fn)
                    // fact of one rel. The fn's return type is checked where
                    // the source_rels records are built (mp_source_rels_).
                    std::string rn(str_of(m.get(la::TYPE_NAME.code)));
                    // A keyless agg (ADR 0048 R9.3b, `agg <rel> count = <fn>;`)
                    // counts every row: its column is `*`.
                    // A pair's FIELD is a `rel_col` node (R20); the pair is refused below.
                    std::string col(!m.has_key(la::FIELD) ? std::string("*")
                                    : m.has_key(la::VALUE) ? rel_col_text_(map_of(m.get(la::FIELD.code)))
                                    : std::string(str_of(m.get(la::FIELD.code))));
                    std::string fn(str_of(m.get(la::NAME.code)));
                    const std::string subj = col == "*" ? rn : rn + "." + col;
                    if (agg) {
                        std::string op(m.has_key(la::OP) ? str_of(m.get(la::OP.code)) : "");
                        std::string flag(m.has_key(la::RET_TYPE) ? str_of(m.get(la::RET_TYPE.code)) : "");
                        std::string bad =
                            m.has_key(la::VALUE) ? "an aggregate keys on ONE column"
                            : op != "count" ? std::format("unknown aggregate '{}' — the only one is `count`", op)
                            : !flag.empty() && flag != "exact" ? std::format("unknown flag '{}' — the only one is `exact`", flag)
                            : std::string();
                        if (!bad.empty()) {
                            error(std::format("impl for '{}': `agg {}` — {}", target, subj, bad));
                            continue;
                        }
                    }
                    bool rel_found = false;
                    for (auto& e : source_impls_[target])
                        if (e.rel == rn) {
                            rel_found = true;
                            if (agg && col != "*" && std::none_of(e.cols.begin(), e.cols.end(),
                                                    [&](const auto& c) { return c.name == col; })) {
                                error(std::format("impl for '{}': `agg {}.{}` — '{}' is not a "
                                                  "column of rel '{}'", target, rn, col, col, rn));
                                break;
                            }
                            auto& facts = agg ? e.aggs : e.ndv;
                            bool dup = false;
                            for (auto& [c, f] : facts)
                                if (c == col) {
                                    if (f != fn)
                                        error(std::format(
                                            "impl for '{}': `{} {}` declared twice "
                                            "with different reporters ('{}' vs '{}')",
                                            target, lead, subj, f, fn));
                                    dup = true;
                                }
                            if (!dup) facts.emplace_back(col, fn);
                            break;
                        }
                    if (!rel_found)
                        error(std::format(
                            "impl for '{}': `{} {}` names no bound rel — declare "
                            "`rel {} = <materializer>;` in this impl first",
                            target, lead, subj, rn));
                    continue;
                }
                if (lead != "op") {
                    error(std::format(
                        "impl for '{}': unexpected member '{} …' — an access "
                        "operation is written `op <rel>.<col> <cmp> = <fn> "
                        "[exact];`, an aggregate `agg <rel>.<col> count = <fn>;`",
                        target, lead));
                    continue;
                }
                SourceRelOp so;
                std::string rn(str_of(m.get(la::TYPE_NAME.code)));
                if (!m.has_key(la::FIELD)) {
                    error(std::format("impl for '{}': `op {}` — an access operation "
                                      "names a column: `op {}.<col> <cmp> = <fn>;`",
                                      target, rn, rn));
                    continue;
                }
                // `c`, or `c.N` (ADR 0048 R19); a pair's columns are `rel_col` nodes (R20).
                const bool pair = m.has_key(la::VALUE);
                so.col = pair ? rel_col_text_(map_of(m.get(la::FIELD.code))) : rel_col_text_(m, true);
                so.cmp = std::string(str_of(m.get(la::OP.code)));
                // NAME in both forms: a `#ident` antiquotation is resolved INTO
                // NAME before this ever collects.
                so.fn  = std::string(str_of(m.get(la::NAME.code)));
                std::string flag(m.has_key(la::RET_TYPE)
                                 ? std::string(str_of(m.get(la::RET_TYPE.code)))
                                 : std::string());
                if (!flag.empty() && flag != "exact") {
                    error(std::format(
                        "impl for '{}': `op {}.{}` — unknown flag '{}'; the only "
                        "one is `exact` (absent = the operation returns a "
                        "SUPERSET and the query keeps its filter)",
                        target, rn, so.col, flag));
                    continue;
                }
                so.exact = (flag == "exact");
                // ADR 0048 R9.3 — `op <rel>.(<c1>, <c2>) <cmp> = <fn>;`: the pair
                // travels as `c1+c2`. R20 (OQ58): `cmp` is c2's, c1 is always `==`;
                // a strict bound is not one key range, so a pair takes eq / ge / le / between.
                std::string col2(pair ? rel_col_text_(map_of(m.get(la::VALUE.code))) : "");
                if (pair && (so.cmp == "gt" || so.cmp == "lt")) {
                    error(std::format(
                        "impl for '{}': `op {}.({}, {})` answers comparison '{}' — "
                        "a column pair answers only `eq`, `ge`, `le` or `between`",
                        target, rn, so.col, col2, so.cmp));
                    continue;
                }
                if (so.cmp != "eq" && so.cmp != "ge" && so.cmp != "le"
                    && so.cmp != "gt" && so.cmp != "lt" && so.cmp != "between") {
                    error(std::format(
                        "impl for '{}': `op {}.{}` answers comparison '{}' — "
                        "expected one of eq / ge / le / gt / lt / between",
                        target, rn, so.col, so.cmp));
                    continue;
                }
                // ADR 0020 §10 step 5: `op <rel>.<c> cell eq = fn` answers `cell(x.c, N) == v`
                // as `fn(handle, N, v)`: one comparison, the column number an `i64`.
                if (so.col.ends_with(".cell")) {
                    std::string why;
                    if (pair) why = "a cell is one column's, never a pair's";
                    else if (so.cmp != "eq" && so.cmp != "ge" && so.cmp != "gt" && so.cmp != "le" && so.cmp != "lt")
                        why = std::format("answers comparison '{}' — a cell answers `eq`, `ge`, `gt`, `le` or `lt`", so.cmp);
                    else if (const SemaFuncInfo* fi = producer_info_(so.fn)) {
                        if (fi->param_types.size() != 3)
                            why = std::format("'{}' takes {} parameters, expected 3 (the handle, the column number, the value)",
                                              so.fn, fi->param_types.size());
                        else if (!fi->param_types[1] || fi->param_types[1].kind() != LogosType::Kind::I64)
                            why = std::format("'{}' takes the column number as '{}', expected 'i64'", so.fn,
                                              type_str(fi->param_types[1]));
                    }
                    if (!why.empty()) {
                        error(std::format("impl for '{}': `op {}.{} cell {}` — {}", target, rn,
                                          so.col.substr(0, so.col.size() - 5), so.cmp, why));
                        continue;
                    }
                }
                // ADR 0048 R21 (OQ59): `between` takes both ends after the handle,
                // `fn(c, lo, hi)`, on a pair `fn(c, a, b1, b2)`; the two ends share a type.
                if (so.cmp == "between")
                    if (const SemaFuncInfo* fi = producer_info_(so.fn)) {
                        const size_t want = pair ? 4 : 3, n = fi->param_types.size();
                        std::string why;
                        if (n != want)
                            why = std::format("takes {} parameters, expected {} (the handle, {}`lo`, `hi`)",
                                              n, want, pair ? "the first column's value, " : "");
                        else if (type_str(fi->param_types[n - 2]) != type_str(fi->param_types[n - 1]))
                            why = std::format("takes the ends as '{}' and '{}', expected one type",
                                              type_str(fi->param_types[n - 2]), type_str(fi->param_types[n - 1]));
                        if (!why.empty()) {
                            error(std::format("impl for '{}': `op {}.{} between = {}` — '{}' {}", target, rn,
                                              pair ? "(" + so.col + ", " + col2 + ")" : so.col, so.fn, so.fn, why));
                            continue;
                        }
                    }
                bool bound_found = false;
                for (auto& e : source_impls_[target])
                    if (e.rel == rn) {
                        bound_found = true;
                        if (pair) {
                            std::string why = rel_col_bad_(e.cols, trait_name, rn, so.col);
                            if (why.empty()) why = rel_col_bad_(e.cols, trait_name, rn, col2);
                            if (!why.empty()) {
                                error(std::format("impl for '{}': `op {}.({}, {})` — {}",
                                                  target, rn, so.col, col2, why));
                                break;
                            }
                            so.col += "+" + col2;
                        } else if (std::string why = rel_col_bad_(e.cols, trait_name, rn, so.col); !why.empty()) {
                            error(std::format("impl for '{}': `op {}.{}` — {}", target, rn, so.col, why));
                            break;
                        }
                        bool dup = false;
                        for (auto& prev : e.ops)
                            if (prev.col == so.col && prev.cmp == so.cmp) {
                                // Collect runs in several phases, so seeing the
                                // same operation again is CONFIRMATION — the
                                // same rule rel_bind already follows. Only a
                                // conflicting redeclaration is an error.
                                if (prev.fn != so.fn || prev.exact != so.exact)
                                    error(std::format(
                                        "impl for '{}': `op {}.{} {}` declared "
                                        "twice with different meanings ('{}'{} "
                                        "vs '{}'{}) — one operation per "
                                        "(column, comparison)",
                                        target, rn, so.col, so.cmp,
                                        prev.fn, prev.exact ? " exact" : "",
                                        so.fn, so.exact ? " exact" : ""));
                                dup = true;
                                break;
                            }
                        if (!dup) e.ops.push_back(std::move(so));
                        break;
                    }
                if (!bound_found)
                    error(std::format(
                        "impl for '{}': `op {}.{}` names no bound rel — declare "
                        "`rel {} = <materializer>;` in this impl first",
                        target, rn, so.col, rn));
                continue;
            }
            if (code_of(m) == la::REL_BIND) {
                // ADR 0016 §6: `rel edge = writ_graph_edges;` — bind one
                // trait rel to its native materializer for this type.
                std::string lead(str_of(m.get(la::REL_KW.code)));
                std::string rn(str_of(m.has_key(la::NAME) ? m.get(la::NAME.code)   // `rel #r = #fn;`: the name is a child
                                                          : map_of(m.get(la::TYPE_NAME.code)).get(la::NAME.code)));
                if (lead == "size") {
                    // ADR 0024 S4 — `size <rel> = <fn>;`. The source's row
                    // count, reported at RUN time by a fn of the source alone.
                    // Shares rel_bind's SHAPE (`<lead> <name> = <fn>;`), which
                    // is what REL_KW is for: the lead ident is data, and the
                    // member is told apart by reading it rather than by a rule
                    // of its own. ⚠ The AST→source renderer had "rel " baked in
                    // for this node and now prints REL_KW — under `-g` a dump is
                    // REPARSED, so a lead the renderer cannot say becomes a
                    // duplicate rel binding.
                    std::string szfn(str_of(m.get(la::VALUE.code)));
                    bool rel_found = false;
                    for (auto& e : source_impls_[target])
                        if (e.rel == rn) {
                            // Collect runs in several phases: the same
                            // declaration seen again is confirmation, and only a
                            // conflicting one is an error — the rule `op` and
                            // `rel` already follow.
                            if (e.size_fn.empty()) e.size_fn = szfn;
                            else if (e.size_fn != szfn)
                                error(std::format(
                                    "impl for '{}': `size {}` declared twice with "
                                    "different reporters ('{}' vs '{}') — a "
                                    "relation has one size",
                                    target, rn, e.size_fn, szfn));
                            rel_found = true;
                            break;
                        }
                    if (!rel_found)
                        error(std::format(
                            "impl for '{}': `size {}` names no bound rel — "
                            "declare `rel {} = <materializer>;` in this impl "
                            "first", target, rn, rn));
                    continue;
                }
                if (lead == "unique") {
                    // #322 (ADR 0026 F8) — `unique <rel> = <col>;`: the column
                    // is a key of the relation. A property the source STATES,
                    // so only the column name is checked (as `order`'s is).
                    std::string ucol(str_of(m.get(la::VALUE.code)));
                    bool rel_found = false;
                    for (auto& e : source_impls_[target])
                        if (e.rel == rn) {
                            rel_found = true;
                            bool known = false;
                            for (const auto& c : e.cols)
                                if (c.name == ucol) { known = true; break; }
                            if (!known) {
                                std::string have;
                                for (const auto& c : e.cols) {
                                    if (!have.empty()) have += ", ";
                                    have += c.name;
                                }
                                error(std::format(
                                    "impl for '{}': `unique {} = {}` names no "
                                    "column of rel '{}' — its columns are ({})",
                                    target, rn, ucol, rn, have));
                                break;
                            }
                            bool seen = false;
                            for (const auto& u : e.uniq_cols) seen = seen || u == ucol;
                            if (!seen) e.uniq_cols.push_back(ucol);
                            break;
                        }
                    if (!rel_found)
                        error(std::format(
                            "impl for '{}': `unique {}` names no bound rel — "
                            "declare `rel {} = <materializer>;` in this impl "
                            "first", target, rn, rn));
                    continue;
                }
                if (lead == "order") {
                    // ADR 0025 S3 — `order <rel> = <col>;`. WHICH column the
                    // relation's rows already arrive sorted by. Shares
                    // rel_bind's shape for the same reason `size` does: the
                    // lead ident is data, so a third member needs no grammar
                    // rule and gets none.
                    //
                    // ⚠ ONLY THE COLUMN NAME IS CHECKED HERE, and the other
                    // half of the pairing is checked at spec time on purpose.
                    // "Is this column one the relation declares?" is answerable
                    // from `sig->cols`, which this pass already holds. "Is the
                    // producer's return type actually `OrderedBy`?" is a
                    // question about a fn's return type and the impl graph, and
                    // collect runs in several phases over a partially populated
                    // one — asking it here would answer `false` for a working
                    // impl collected in a later phase, which is a REFUSAL that
                    // fires on correct code. `mp_source_rels_` asks it where
                    // the answer is stable.
                    std::string ocol(str_of(m.get(la::VALUE.code)));
                    bool rel_found = false;
                    for (auto& e : source_impls_[target])
                        if (e.rel == rn) {
                            bool known = false;
                            for (const auto& c : e.cols)
                                if (c.name == ocol) { known = true; break; }
                            if (!known) {
                                std::string have;
                                for (const auto& c : e.cols) {
                                    if (!have.empty()) have += ", ";
                                    have += c.name;
                                }
                                error(std::format(
                                    "impl for '{}': `order {} = {}` names no "
                                    "column of rel '{}' — its columns are ({}). "
                                    "The ordered column must be one the "
                                    "relation publishes, or no query could name "
                                    "it in an `order by`",
                                    target, rn, ocol, rn, have));
                                rel_found = true;
                                break;
                            }
                            // Collect runs in several phases: the same
                            // declaration seen again is confirmation, and only
                            // a conflicting one is an error — the rule `op`,
                            // `rel` and `size` already follow.
                            if (e.ord_col.empty()) e.ord_col = ocol;
                            else if (e.ord_col != ocol)
                                error(std::format(
                                    "impl for '{}': `order {}` declared twice "
                                    "over different columns ('{}' vs '{}') — a "
                                    "relation arrives in ONE order",
                                    target, rn, e.ord_col, ocol));
                            rel_found = true;
                            break;
                        }
                    if (!rel_found)
                        error(std::format(
                            "impl for '{}': `order {}` names no bound rel — "
                            "declare `rel {} = <materializer>;` in this impl "
                            "first", target, rn, rn));
                    continue;
                }
                if (lead != "rel") {
                    error(std::format(
                        "impl for '{}': unexpected member '{} {} = …' — the "
                        "leads of this shape are `rel <r> = <materializer>;`, "
                        "`size <r> = <reporter>;`, `order <r> = <col>;` and "
                        "`unique <r> = <col>;`",
                        target, lead, rn));
                    continue;
                }
                if (trait_name.empty()) {
                    error(std::format(
                        "impl for '{}': `rel {} = …` outside a trait impl — "
                        "rel bindings implement a source trait's vocabulary "
                        "(`impl GraphSource for {} {{ … }}`)",
                        target, rn, target));
                    continue;
                }
                auto* rti = resolve_trait(trait_name);
                auto trit = rti ? trait_rels_.find(rti->def) : trait_rels_.end();
                const TraitRelSig* sig = nullptr;
                if (trit != trait_rels_.end())
                    for (const auto& ts : trit->second)
                        if (ts.rel == rn) { sig = &ts; break; }
                if (!sig) {
                    error(std::format(
                        "impl {} for {}: trait '{}' declares no rel '{}'",
                        trait_name, target, trait_name, rn));
                    continue;
                }
                SourceRelBind b;
                b.trait_name = trait_name;
                if (rti) b.trait_key = defs_.path(rti->def);
                b.rel    = rn;
                b.mat_fn = std::string(str_of(m.get(la::VALUE.code)));
                b.mat_module = cur_package_;   // refined at spec time if needed
                b.cols   = sig->cols;
                bool dup = false, same = false;
                for (const auto& e : source_impls_[target])
                    if (e.rel == rn) {
                        dup = true;
                        // The convention pre-scan (#[derive_graph_source])
                        // seeds this exact binding a round before the derive's
                        // emitted impl collects — identical re-registration
                        // is confirmation, not conflict.
                        same = (e.trait_name == trait_name && e.mat_fn == b.mat_fn);
                        break;
                    }
                if (dup) {
                    if (!same)
                        error(std::format(
                            "impl {} for {}: duplicate rel binding '{}'",
                            trait_name, target, rn));
                    continue;
                }
                source_impls_[target].push_back(std::move(b));
                continue;
            }
            if (code_of(m) == la::FN || code_of(m) == la::STATIC_FN) {
                auto mname = std::string(str_of(m.get(la::NAME.code)));
                // Blanket impls use a synthetic target name so the method
                // doesn't collide with `T::method` lookups on other generic
                // `T: Trait` type parameters that share the same letter.
                // Blanket key includes the bound trait so distinct blankets
                // on the same trait (e.g. `impl<DT: Primitive> T for DT` and
                // `impl<DT: PodRef> T for DT`) register under separate keys.
                std::string reg_target = is_blanket
                    ? ("$blanket$" + trait_name + "$" + blanket_bound_trait + "$" + target)
                    : method_base;
                auto mangled = reg_target + "__" + mname;
                collect_fn(m, reg_target, trait_name);
                // The written `self:` type of an INHERENT impl method,
                // checked against the impl target for the first time here —
                // this is the only site that has both. (`lower_fn`'s `Self` is
                // a bare name with no arguments.) PROBES.md 2026-09-04a.
                if (trait_name.empty() && impl_self_ty && m.has_key(la::PARAMS)) {
                    auto pav = m.get(la::PARAMS.code);
                    if (pav.is_pointer()) {
                        auto pnode = map_of(pav);
                        if (pnode.has_key(la::ITEMS)) {
                            auto pitems = arr_of(pnode.get(la::ITEMS.code));
                            if (pitems.size() > 0) {
                                auto p0 = map_of(pitems.get(0));
                                if (code_of(p0) == la::PARAM && p0.has_key(la::NAME) &&
                                    str_of(p0.get(la::NAME.code)) == "self" &&
                                    p0.has_key(la::TYPE)) {
                                    TypeRef written = resolve_type(map_of(p0.get(la::TYPE.code)));
                                    if (written && (written.kind() == LogosType::Kind::Ref ||
                                               written.kind() == LogosType::Kind::MutRef))
                                        written = TypeRef(written.pointee());
                                    TypeRef self_ty{impl_self_ty};
                                    if (written) {
                                        bool eq = types_equal(written, self_ty);
                                        bool eq_lt = detail::types_equal_with_lifetimes(written, self_ty);
                                        auto adt_name = [](TypeRef t) {
                                            std::string s(t.struct_name());
                                            if (s.empty()) s = std::string(t.enum_name());
                                            return s;
                                        };
                                        std::string wname = adt_name(written), sname_ = adt_name(self_ty);
                                        bool same_adt = !wname.empty() && wname == sname_ &&
                                                        written.kind() == self_ty.kind();
                                        // Rust E0308 "mismatched `self`
                                        // parameter type". An ELIDED
                                        // lifetime-argument list asserts
                                        // nothing: `self: &C` inside
                                        // `impl<'a> C<'a>` is the elision, not
                                        // a second spelling — compare the
                                        // lifetime arguments only when some
                                        // were written. PROBES.md 2026-09-04a.
                                        // An ELIDED list is a fresh region, not Self's: rustc
                                        // refuses `self: &C` inside `impl<'a> C<'a>` (and inside
                                        // `impl C<'_>`) with E0308 too. The old "elision asserts
                                        // nothing" reading admitted a receiver whose region was
                                        // unrelated to Self's, and a push through it dangled.
                                        bool lt_checked = !written.lifetime_args().empty() ||
                                                          !self_ty.lifetime_args().empty();
                                        // types_equal_with_lifetimes reads an empty list as a
                                        // wildcard; here it is the fresh region, so say so.
                                        bool elided_vs_named = written.lifetime_args().empty() &&
                                                               !self_ty.lifetime_args().empty();
                                        // A different type (`self: &Pair<u8, i64>` in `impl Pair<i64, i64>`) is
                                        // E0307 (check_receivers_); this is the region half.
                                        if (same_adt && eq && ((!eq_lt && lt_checked) || elided_vs_named))
                                            error(std::format(
                                                "mismatched `self` parameter type: expected "
                                                "'{}', found '{}'",
                                                type_display(self_ty, true), type_display(written, true)));
                                    }
                                }
                            }
                        }
                    }
                }
                if (is_blanket) {
                    BlanketImpl bi_rec;
                    bi_rec.trait_name = trait_name;
                    bi_rec.target_typevar = target;
                    bi_rec.bound_trait = blanket_bound_trait;
                    bi_rec.extra_bounds = blanket_extra_bounds;
                    // B-mv-03: trait IDENTITIES alongside the raw spellings.
                    bi_rec.canonical_trait = blanket_trait_canonical;
                    bi_rec.canonical_bound_trait = blanket_bound_canonical;
                    bi_rec.canonical_extra_bounds = blanket_extra_canonical;
                    bi_rec.method_name = mname;
                    bi_rec.mangled_name = mangled;
                    bi_rec.primary_assoc_eqs = blanket_primary_assoc_eqs;
                    bi_rec.extra_assoc_eqs = blanket_extra_assoc_eqs;
                    if (!cur_from_binary_) user_blanket_mangled_.insert(bi_rec.mangled_name);
                    bi_rec.impl_node = node_key_(node);
                    blanket_impls_.push_back(std::move(bi_rec));
                }
            } else if (code_of(m) == la::ASSOC_TYPE_IMPL && !trait_name.empty()) {
                auto aname = std::string(str_of(m.get(la::NAME.code)));
                // E0201: an impl declares each associated type once.
                for (auto& item : collecting_assoc_types_)
                    if (item.name == aname)
                        error(std::format("impl {} for {}: duplicate associated type '{}'",
                                          trait_name, target, aname));
                // GAT: read assoc type's own params (e.g. type Item<T> = ...)
                std::vector<TypeParam> gat_tps = read_type_params(m);
                // Bug 2 fix: GAT param names must not shadow impl type param names.
                for (auto& gtp : gat_tps)
                    for (auto& itp : impl_tps)
                        if (gtp.name == itp.name)
                            error(std::format("impl {} for {}: GAT param '{}' shadows impl type param",
                                              trait_name, target, gtp.name));
                // Bug 4 fix: impl GAT arity must match the trait's declaration.
                auto* tit_gat = find_trait_iter_scoped(trait_name);
                if (tit_gat) {
                    for (auto& at_def : tit_gat->assoc_types) {
                        if (at_def.name == aname && at_def.type_params.size() != gat_tps.size()) {
                            error(std::format(
                                "impl {} for {}: associated type '{}' has {} GAT params but trait declares {}",
                                trait_name, target, aname,
                                gat_tps.size(), at_def.type_params.size()));
                            break;
                        }
                    }
                }
                push_type_params(gat_tps);
                // A `?Sized` position: a trait parameter declared `?Sized` (`Deref<Target: ?Sized>` spelled
                // `type Target = str;`), or an associated type, whose `Sized` bound is checked below.
                bool was_ok = unsized_ok_;
                if (tit_gat) {
                    for (auto& tp : tit_gat->type_params)
                        if (tp.name == aname && !tp.implicit_sized) unsized_ok_ = true;
                    for (auto& at_def : tit_gat->assoc_types)
                        if (at_def.name == aname) unsized_ok_ = true;
                }
                auto atype = resolve_type(map_of(m.get(la::TYPE.code)));
                unsized_ok_ = was_ok;
                pop_type_params(gat_tps);
                if (ast_elided_ref_(map_of(m.get(la::TYPE.code))))
                    error(std::format("impl {} for {}: associated type '{}' contains a borrowed value with an elided lifetime (E0106) — name it, e.g. `impl<'a> ... {{ type {} = &'a ... }}`",
                                      trait_name, target, aname, aname));
                // The trait's `type X;` carries an implicit `Sized` bound unless it
                // says `?Sized`: a bare `dyn Tr`, `[T]` or `str` does not meet it
                // (rustc E0277). Read off the AST: a bare `dyn` and `&dyn` resolve
                // to the same TraitObject outside an unsized position.
                if (tit_gat) {
                    auto tn = map_of(m.get(la::TYPE.code));
                    const int32_t tc = code_of(tn);
                    const bool bare_unsized = (tc == la::DYN_TYPE && !tn.has_key(la::IS_REF)) ||
                                              tc == la::UNSIZED_SLICE_TYPE ||
                                              is_len_pointee(atype);
                    if (bare_unsized)
                        for (auto& at_def : tit_gat->assoc_types) {
                            if (at_def.name != aname) continue;
                            bool relaxed = false;
                            for (auto& b : at_def.bounds) relaxed = relaxed || (b.is_relaxed && trait_key_is_lang_item(b.trait_name, "sized"));
                            if (!relaxed)
                                error(std::format("impl {} for {}: associated type '{}' is unsized, and `{}::{}` is `Sized` "
                                                  "(declare it `type {}: ?Sized;` in the trait) (E0277)",
                                                  trait_name, target, aname, trait_name, aname, aname));
                        }
                }
                {
                    obl::AssocItem item{aname, atype, {}, {}};
                    item.is_default = m.has_key(la::spec::SPEC_DEFAULT);
                    for (auto& g : gat_tps) item.params.push_back(g.name);
                    if (m.has_key(la::TYPE_PARAMS) && !m.get(la::TYPE_PARAMS.code).is_null())
                        if (auto gl = map_of(m.get(la::TYPE_PARAMS.code)); gl.has_key(la::ITEMS)) {
                            auto gi = arr_of(gl.get(la::ITEMS.code));
                            for (uint64_t i = 0; i < gi.size(); ++i)
                                if (auto g = map_of(gi.get(i)); code_of(g) == la::LIFETIME_PARAM)
                                    item.lt_params.push_back(std::string(str_of(g.get(la::NAME.code))));
                        }
                    collecting_assoc_types_.push_back(std::move(item));
                }
                pending_doc_.clear();
            } else if (code_of(m) == la::ASSOC_CONST_IMPL) {
                auto cname = std::string(str_of(m.get(la::NAME.code)));
                std::string assoc_doc = std::move(pending_doc_);
                pending_doc_.clear();
                // A generic impl's const (trait or inherent) may depend on the
                // impl's parameters: its accessor is a method of the impl, per Self.
                if (!impl_tps.empty() && !is_blanket &&
                    m.has_key(la::VALUE) && m.has_key(la::TYPE))
                    collect_fn(const_accessor_fn_(m.ptr(), cname, m.get(la::TYPE.code), m.get(la::VALUE.code),
                                                  get_line(m)),
                               method_base, trait_name);
                if (trait_name.empty()) {
                    // B97: inherent assoc-const on `impl S { const C: T = ...; }`
                    // is allowed; register it under "inherent::<target>::<name>".
                    TypeRef ctype = nullptr;
                    if (m.has_key(la::TYPE))
                        ctype = resolve_type(map_of(m.get(la::TYPE.code)));
                    const AssocKey key = inherent_key(target, cname);
                    assoc_const_impls_[key] = { ctype, m.get(la::VALUE), nullptr, std::move(assoc_doc), read_vis(m), cur_package_ };
                    if (!cur_from_binary_) user_assoc_const_impl_keys_.insert(key);
                } else {
                    TypeRef ctype = nullptr;
                    if (m.has_key(la::TYPE))
                        ctype = resolve_type(map_of(m.get(la::TYPE.code)));
                    // Type check: impl's type must match the trait's declared type.
                    auto* tit2 = find_trait_iter_scoped(trait_name);
                    if (tit2 && ctype) {
                        for (auto& ac_def : tit2->assoc_consts) {
                            if (ac_def.name == cname && ac_def.type) {
                                // The trait's type at THIS impl: `Self` is the impl's
                                // self type, `Self::Val` its own `type Val = ..`.
                                TypeRef want = ac_def.type;
                                if (impl_self_ty) {
                                    SemaSubst ss; ss["Self"] = impl_self_ty;
                                    want = subst_type_sema(want, ss);
                                    if (want && TypeRef(want).kind() == LogosType::Kind::AssocType &&
                                        TypeRef(want).assoc_base() &&
                                        types_equal(TypeRef(want).assoc_base(), impl_self_ty)) {
                                        const std::string an(TypeRef(want).assoc_type_name());
                                        for (auto& it : collecting_assoc_types_)
                                            if (it.name == an && it.type) { want = it.type; break; }
                                        if (TypeRef(want).kind() == LogosType::Kind::AssocType && node.has_key(la::ITEMS)) {
                                            auto mems = arr_of(node.get(la::ITEMS.code));
                                            for (uint64_t mi = 0; mi < mems.size(); ++mi) {
                                                auto mm = map_of(mems.get(mi));
                                                if (code_of(mm) == la::ASSOC_TYPE_IMPL && mm.has_key(la::TYPE) &&
                                                    str_of(mm.get(la::NAME.code)) == an) {
                                                    want = resolve_type(map_of(mm.get(la::TYPE.code)));
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                }
                                if (!types_equal(want, ctype))
                                    error(std::format(
                                        "impl {} for {}: associated constant '{}' declared as '{}' but trait requires '{}'",
                                        trait_name, target, cname,
                                        type_display(ctype), type_display(ac_def.type)));
                                // ... and by REGION. PROBES.md 2026-09-13f-declarrivalland.
                                else if (TypeRef want = static_item_regions_(rename_trait_regions_(
                                             ac_def.type, tit2->lifetime_params, trait_lt_args), true);
                                         want && !impl_regions_conform_(static_item_regions_(ctype, true), want, impl_lt_outlives))
                                    error(std::format(
                                        "impl {} for {}: associated constant '{}' has type '{}', which is not "
                                        "compatible with the trait's '{}' (lifetime mismatch)",
                                        trait_name, target, cname, type_display(static_item_regions_(ctype, true), true),
                                        type_display(want, true)));
                                break;
                            }
                        }
                    }
                    const AssocKey key = assoc_key(trait_name, target, cname);
                    assoc_const_impls_[key] = { ctype, m.get(la::VALUE), nullptr, assoc_doc };
                    impl_assoc_consts_.push_back({ctype, m.get(la::VALUE), nullptr, std::move(assoc_doc)});
                    collecting_assoc_consts_.emplace_back(cname, uint32_t(impl_assoc_consts_.size() - 1));
                    if (!cur_from_binary_) user_assoc_const_impl_keys_.insert(key);
                }
            }
        }
        // Defensive: clear pending_doc_ at end of impl-body iteration so
        // it doesn't leak into the surrounding collect_module loop.
        pending_doc_.clear();
    }
    // If this is a blanket impl with no fn methods (only assoc-types), the
    // items loop didn't push anything to blanket_impls_. Push a marker
    // entry now so the assoc-type resolver sees it. method_name stays empty.
    if (is_blanket && blanket_impls_.size() == blanket_size_before) {
        BlanketImpl bi_rec;
        bi_rec.trait_name = trait_name;
        bi_rec.target_typevar = target;
        bi_rec.bound_trait = blanket_bound_trait;
        bi_rec.extra_bounds = blanket_extra_bounds;
        // B-mv-03: trait IDENTITIES alongside the raw spellings.
        bi_rec.canonical_trait = blanket_trait_canonical;
        bi_rec.canonical_bound_trait = blanket_bound_canonical;
        bi_rec.canonical_extra_bounds = blanket_extra_canonical;
        // method_name / mangled_name intentionally empty — this is a
        // satisfaction-only marker, not a method-dispatch entry.
        bi_rec.primary_assoc_eqs = blanket_primary_assoc_eqs;
        bi_rec.extra_assoc_eqs = blanket_extra_assoc_eqs;
        // M5 step 5c: for satisfaction markers (empty mangled), tag with
        // a synthetic "$marker$<trait>$<bound>$<target>" so the snapshot
        // filter can drop user-origin entries by mangled-name.
        if (!cur_from_binary_) {
            std::string marker = "$marker$" + trait_name + "$" +
                                 blanket_bound_trait + "$" + target;
            user_blanket_mangled_.insert(marker);
            bi_rec.mangled_name = std::move(marker);
        }
        bi_rec.impl_node = node_key_(node);
        blanket_impls_.push_back(std::move(bi_rec));
    }

    // Check completeness: every required trait method must be in the impl.
    // Default methods are registered as Target__method if not overridden.
    // Blanket impls use a synthetic target in their registrations; apply the
    // same mapping here so the completeness check sees the real methods.
    std::string check_target = is_blanket
        ? ("$blanket$" + trait_name + "$" + blanket_bound_trait + "$" + target)
        : method_base;
    // C-OBL sees this impl while its methods are checked against the trait.
    struct PendingImpl {
        SemaChecker& s;
        ~PendingImpl() { if (s.obl_pending_impl_) { s.obl_pending_impl_.reset(); ++s.impls_gen_; } }
    } pending_impl{*this};
    if (!trait_name.empty() && !impl_is_negative) {
        SemaImplInfo pi{trait_name, target, impl_is_unsafe, impl_is_negative, target_resolved, impl_tps,
                        trait_type_args, trait_lt_args, impl_lt_params, impl_lt_outlives, {}, {}};
        pi.self_type = impl_self_ty;
        pi.written_ref_slice = impl_written_ref_slice;
        pi.assoc_types = collecting_assoc_types_;
        pi.assoc_consts = collecting_assoc_consts_;
        pi.trait_def = impl_trait_id(trait_name);
        pi.own_items = impl_own_items_(node);
        pi.impl_node = node_key_(node);
        obl_pending_impl_ = std::move(pi);
        ++impls_gen_;
    }
    if (!trait_name.empty()) {
        auto* tit = find_trait_iter_scoped(trait_name);
        // A trait const default a generic impl omits: its accessor, as a
        // written one's above.
        if (tit && !impl_tps.empty() && !is_blanket) {
            StrSet written;
            if (node.has_key(la::ITEMS)) {
                auto items = arr_of(node.get(la::ITEMS.code));
                for (uint64_t ii = 0; ii < items.size(); ++ii)
                    if (auto im = map_of(items.get(ii)); code_of(im) == la::ASSOC_CONST_IMPL && im.has_key(la::NAME))
                        written.insert(std::string(str_of(im.get(la::NAME.code))));
            }
            for (auto& ac : tit->assoc_consts)
                if (ac.has_default && !ac.type_ast.is_null() && !written.count(ac.name))
                    collect_fn(const_accessor_fn_(node.ptr(), ac.name, ac.type_ast, ac.default_value_ast,
                                                  get_line(node)),
                               method_base, trait_name);
        }
        // E0407 is checked once collection ends (check_impl_members_): an impl
        // may precede its trait's declaration, whose methods are not yet known.
        if (!cur_from_binary_ && node.has_key(la::ITEMS)) {
            PendingImplMembers pm{tit ? tit->def : DefId{}, trait_name, {}, {}, ctx_, file_};
            auto items = arr_of(node.get(la::ITEMS.code));
            for (uint64_t ii = 0; ii < items.size(); ++ii) {
                auto im = map_of(items.get(ii));
                if (code_of(im) == la::FN || code_of(im) == la::STATIC_FN)
                    pm.methods.emplace_back(std::string(str_of(im.get(la::NAME.code))), get_line(im));
                else if (code_of(im) == la::ASSOC_TYPE_IMPL && im.has_key(la::NAME))
                    pm.types.emplace_back(std::string(str_of(im.get(la::NAME.code))), get_line(im));
            }
            if (!pm.methods.empty() || !pm.types.empty()) pending_impl_members_.push_back(std::move(pm));
        }
        if (tit) {
            for (auto& m : tit->methods) {
                // The candidates are THIS impl's items of that name, by their
                // declarations (ADR 0030 S9b row 2): a name composed on the
                // target also answers an inherent method or another trait's.
                std::vector<const SemaFuncInfo*> cands;
                if (node.has_key(la::ITEMS)) {
                    auto items = arr_of(node.get(la::ITEMS.code));
                    for (uint64_t ii = 0; ii < items.size(); ++ii) {
                        auto im = map_of(items.get(ii));
                        if ((code_of(im) == la::FN || code_of(im) == la::STATIC_FN) &&
                            str_of(im.get(la::NAME.code)) == m.name)
                            if (auto* fi = func_by_decl_(decl_key_(im, check_target, trait_type_args)))
                                cands.push_back(fi);
                    }
                }
                // Find if THIS specific overload was explicitly provided.
                // Match by arity and non-receiver param types.
                // Receiver (param[0]) is &TypeVar(Self) in the trait vs
                // &ConcreteType in the impl — always skip it.
                // A TypeVar in the trait param (possibly inside Ref/Ptr) is a
                // generic param and matches any concrete impl type.
                auto is_generic_param = [](TypeRef t) -> bool {
                    while (t && (TypeRef(t).kind() == LogosType::Kind::Ref ||
                                 TypeRef(t).kind() == LogosType::Kind::MutRef ||
                                 TypeRef(t).kind() == LogosType::Kind::Ptr))
                        t = TypeRef(t).pointee();
                    if (!t) return false;
                    // TypeVar = generic type param (T); AssocType = T::Item
                    // Both are polymorphic from the trait's perspective and
                    // match any concrete type in the impl. A projection
                    // nested in the slot (`Option<Self::Item>` of a supertrait's
                    // item, not normalized while the impls are collected) too.
                    TypeRef tv{t};
                    if (tv.kind() == LogosType::Kind::TypeVar ||
                        tv.kind() == LogosType::Kind::AssocType) return true;
                    std::function<bool(TypeRef)> has_proj = [&](TypeRef x) -> bool {
                        if (!x) return false;
                        if (x.kind() == LogosType::Kind::AssocType) return true;
                        for (auto a : x.type_args()) if (has_proj(a)) return true;
                        if (x.pointee() && has_proj(x.pointee())) return true;
                        if (x.elem() && has_proj(x.elem())) return true;
                        for (auto e : x.tuple_elems()) if (has_proj(e)) return true;
                        return false;
                    };
                    return has_proj(tv);
                };
                // Fn-family epic step B: detect a variadic trait type
                // param (`pub trait Fn<A...> { fn call(&self, args: A...)
                // ... }`). If the trait method uses the pack TypeVar at
                // some position, the impl is allowed to expose any number
                // of concrete params from that position onward — pack
                // absorbs them.
                //
                // Step B.4 (Deferred-3): per-element type check past the
                // pack position. The impl block carries `trait_type_args`
                // (e.g. `impl Fn<i32, i32> for Foo` → [i32, i32]); we
                // unify each post-pack impl-method param against the
                // corresponding `trait_type_args` element so an impl that
                // exposes `fn call(&self, x: u8, y: bool)` against
                // `Fn<i32, i32>` gets rejected instead of silently bound.
                std::string variadic_tp_name;
                for (auto& tp : tit->type_params) {
                    if (tp.is_variadic) { variadic_tp_name = tp.name; break; }
                }
                // S2b: substitute the impl's CONCRETE trait args into the
                // declared method signature before comparing. `fn f(&self,
                // cnt: &[u64; N])` in `trait T<const N: u32>` must compare as
                // `&[u64; 1]` against an `impl T<K, 1>` method — without the
                // substitution a const-param-sized array in a trait method
                // makes every impl method "missing" (the conformance check is
                // one more site of the array-length disease). Bound TYPE
                // params substitute too — the leftover-generic skips below
                // still cover the unbound ones.
                SemaSubst trait_arg_subst;
                {
                    auto& tps = tit->type_params;
                    // The header's elided regions are the HEADER's (`impl Br<&X> for W<X>`
                    // has `impl<'h> Br<&'h X>`), not the method's: named, the trait's `-> K`
                    // is not read as the method's own elided output (tied to `&self`).
                    for (size_t ti = 0; ti < tps.size() && ti < trait_type_args.size(); ++ti) {
                        if (trait_type_args[ti])
                            trait_arg_subst[tps[ti].name] =
                                fill_elided_regions_(trait_type_args[ti], std::format("'__impl_elided{}", ti));
                    }
                }
                // `Self` too: without it every `&Self` parameter is skipped
                // WHOLE by is_generic_param below and the impl may declare any
                // type in that slot. PROBES.md 2026-09-04y.
                if (impl_self_ty) trait_arg_subst["Self"] = impl_self_ty;
                // An OMITTED trait argument is its default, read with `Self` the
                // impl's type: `impl Add for V` is `impl Add<V> for V`, so
                // `fn add(self, rhs: i64)` does not match it (Rust).
                {
                    auto& tps = tit->type_params;
                    for (size_t ti = trait_type_args.size(); ti < tps.size(); ++ti)
                        if (tps[ti].default_type && !trait_arg_subst.count(tps[ti].name))
                            trait_arg_subst[tps[ti].name] =
                                subst_type_sema(tps[ti].default_type, trait_arg_subst);
                }
                std::string self_mismatch_note;
                const SemaFuncInfo* matching = nullptr;
                // PROBES.md 2026-09-05z: a candidate reached the signature compare.
                bool _sigdef_arity_seen = false;
                // PROBES.md 2026-09-06a: the trait declares exactly one method
                // of this name, so no other declaration can be the impl's real
                // subject. Without it a legal same-name overload is refused.
                bool _sigdef_name_unique = true;
                {
                    int _nsame = 0;
                    for (auto& _mm : tit->methods)
                        if (_mm.name == m.name) ++_nsame;
                    _sigdef_name_unique = (_nsame == 1);
                }
                for (auto* c : cands) {
                    int variadic_pos = -1;
                    if (!variadic_tp_name.empty()) {
                        for (size_t k = 1; k < m.param_types.size(); ++k) {
                            auto tp = m.param_types[k];
                            if (tp &&
                                TypeRef(tp).kind() == LogosType::Kind::TypeVar &&
                                TypeRef(tp).type_var_name() == variadic_tp_name) {
                                variadic_pos = (int)k;
                                break;
                            }
                        }
                    }
                    bool has_pack = (variadic_pos >= 0);
                    if (has_pack) {
                        if (c->param_types.size() < (size_t)variadic_pos) continue;
                    } else {
                        if (c->param_types.size() != m.param_types.size()) continue;
                    }
                    _sigdef_arity_seen = true;
                    bool sig_match = true;
                    // PROBE sigalphaw/sigalphas/sigalphapar/sigalpharet — M-SIG step 2. PROBES.md.
                    std::vector<std::pair<std::string,std::string>> _amap;
                    // LANDED 2026-09-07b (was PROBE sigsubs): the trait's slot 0
                    // is SUBSTITUTED before the alpha compare, and elided pairs
                    // only with elided. Control revert = `git revert`. PROBES.md.
                    const bool _asub = true;
                    bool _astrict = logos::probe::on("sigalphas") || _asub;
                    bool _apar = logos::probe::on("sigalphaw") ||
                                 logos::probe::on("sigalphas") ||
                                 logos::probe::on("sigalphapar") || _asub;
                    bool _aret = logos::probe::on("sigalphaw") ||
                                 logos::probe::on("sigalphas") ||
                                 logos::probe::on("sigalpharet") || _asub;
                    auto _acollect = [this](TypeRef t, std::vector<std::string>& o,
                                        auto& self) -> void {
                        if (!t) return;
                        // `'_` is elision (Rust): collected as the elided "".
                        auto lt_of = [](TypeRef r) {
                            std::string l(std::string_view(r.lifetime()));
                            return l == "'_" || l == "_" ? std::string() : l;
                        };
                        using K2 = LogosType::Kind;
                        switch (TypeRef(t).kind()) {
                            case K2::Ref: case K2::MutRef:
                                o.push_back(lt_of(TypeRef(t)));
                                self(TypeRef(t).pointee(), o, self); break;
                            case K2::Ptr:
                                self(TypeRef(t).pointee(), o, self); break;
                            case K2::UnsizedSlice:   // `&[T]`'s region is its Ref's
                                self(TypeRef(t).elem(), o, self); break;
                            case K2::Array:
                                o.push_back(lt_of(TypeRef(t)));
                                self(TypeRef(t).elem(), o, self); break;
                            case K2::Tuple:
                                for (auto e : TypeRef(t).tuple_elems()) self(e, o, self);
                                break;
                            case K2::FnPtr: case K2::Closure:
                                for (auto p : TypeRef(t).closure_params()) self(p, o, self);
                                self(TypeRef(t).closure_ret(), o, self); break;
                            case K2::AssocType:
                                self(TypeRef(t).assoc_base(), o, self);
                                for (auto g : TypeRef(t).gat_args()) self(g, o, self);
                                for (auto& l : TypeRef(t).lifetime_args()) o.push_back(l);
                                break;
                            default: {
                                for (auto a : TypeRef(t).type_args()) self(a, o, self);
                                // A bare `S` for `S<'a>` and `S<'_>` are one elided
                                // spelling: every slot an elided region (#465).
                                size_t n_ = 0;
                                for (auto& l : TypeRef(t).lifetime_args()) {
                                    o.push_back(l == "'_" || l == "_" ? std::string() : l);
                                    ++n_;
                                }
                                using K2b = LogosType::Kind;
                                const auto k_ = TypeRef(t).kind();
                                if (k_ == K2b::Struct || k_ == K2b::ZonedStruct || k_ == K2b::Enum)
                                    for (size_t d_ = decl_lt_arity_(t); n_ < d_; ++n_) o.emplace_back();
                                break;
                            }
                        }
                    };
                    // Rust ELISION, expanded per signature before the alpha
                    // compare: fresh binder per elided input, an elided output
                    // takes the receiver's. LANDED 2026-09-09elide. PROBES.md.
                    auto _esyn = [](size_t slot, size_t idx) -> std::string {
                        return std::format("#e{}_{}", slot, idx);
                    };
                    // Filled once `check_end` is known; "" = not expandable.
                    std::string _eout_a, _eout_b;
                    auto _eout_of = [&](const std::vector<TypeRef>& ps,
                                        size_t upto) -> std::string {
                        using K5 = LogosType::Kind;
                        if (m.has_self_receiver && !ps.empty() && ps[0] &&
                            (TypeRef(ps[0]).kind() == K5::Ref ||
                             TypeRef(ps[0]).kind() == K5::MutRef)) {
                            std::vector<std::string> ls;
                            _acollect(ps[0], ls, _acollect);
                            if (!ls.empty())
                                return ls[0].empty() ? _esyn(0, 0) : ls[0];
                        }
                        std::string only; size_t n = 0;
                        for (size_t k = 0; k < upto && k < ps.size(); ++k) {
                            std::vector<std::string> ls;
                            _acollect(ps[k], ls, _acollect);
                            for (size_t i = 0; i < ls.size(); ++i) {
                                ++n;
                                only = ls[i].empty() ? _esyn(k, i) : ls[i];
                            }
                        }
                        return n == 1 ? only : std::string();
                    };
                    auto _alpha_ok = [&](TypeRef ta, TypeRef tb, size_t slot,
                                         bool is_ret) -> bool {
                        std::vector<std::string> la, lb;
                        _acollect(ta, la, _acollect);
                        _acollect(tb, lb, _acollect);
                        if (la.size() != lb.size()) return false;
                        for (size_t i = 0; i < la.size(); ++i) {
                            std::string x = la[i];
                            std::string y = lb[i];
                            // The trait slot carries the impl header's anonymous
                            // binder (`Self = &'__anon0 i32`) and the impl writes an
                            // elided, method-local region there (`other: &&i32`): the
                            // impl is MORE general in that slot, which Rust admits.
                            if (!is_ret && lt_is_impl_anon(x) && y.empty()) continue;
                            if (x.empty()) x = is_ret ? _eout_a : _esyn(slot, i);
                            if (y.empty()) y = is_ret ? _eout_b : _esyn(slot, i);
                            if (x.empty() || y.empty()) {
                                // Elision not expandable here — the old rule stands.
                                if (_astrict && !(x.empty() && y.empty())) return false;
                                continue;
                            }
                            // A return may be a SUBTYPE of the trait's (Rust's
                            // compare_impl_method): an impl's `'static` there satisfies any
                            // region the trait names — when the impl's return names no type
                            // parameter, so the `'static` adds no implied bound the trait's
                            // signature lacks (`Subject<'static, Keys<K, V>>` needs `K: 'static`,
                            // rustc's E0310, and keeps this refusal).
                            if (is_ret && (y == "static" || y == "'static") && type_is_concrete(tb)) continue;
                            if (x == "static" || y == "static") {
                                if (x != y) return false;
                                continue;
                            }
                            bool bound = false;
                            for (auto& pr : _amap) {
                                if (pr.first == x) { if (pr.second != y) return false; bound = true; }
                                else if (pr.second == y) { return false; }
                            }
                            if (!bound) _amap.emplace_back(x, y);
                        }
                        return true;
                    };
                    // A DST-alias `Self` (`str` resolves to `[u8]` here while the
                    // impl's WRITTEN `str` resolves to `&[u8]`) makes the two
                    // sides differ by a reference layer at WHATEVER slot it
                    // appears in — receiver, parameter or return. A
                    // representation difference, never a lifetime fact: the
                    // alpha check declines to speak. PROBES.md 2026-09-07b.
                    auto _self_shape_artefact = [&](TypeRef raw, TypeRef sub,
                                                    TypeRef impl_t) -> bool {
                        using K3 = LogosType::Kind;
                        if (!raw || !sub || !impl_t) return false;
                        TypeRef bare = raw;
                        while (bare && (TypeRef(bare).kind() == K3::Ref ||
                                        TypeRef(bare).kind() == K3::MutRef))
                            bare = TypeRef(bare).pointee();
                        if (!bare || TypeRef(bare).kind() != K3::TypeVar ||
                            std::string_view(TypeRef(bare).type_var_name()) != "Self")
                            return false;
                        // No `Self` to substitute (a non-nominal impl target the
                        // chain above cannot rebuild) — the trait slot is a
                        // TypeVar the impl slot can never equal, and a comparator
                        // that speaks here states a FALSEHOOD. It declines.
                        if (!impl_self_ty) return true;   // nothing to substitute
                        // The alpha comparator's subject is LIFETIMES. When the
                        // substituted `Self` and the impl's written slot are not
                        // even the same type modulo lifetimes, the substitution
                        // and the impl's spelling disagree about the SHAPE of
                        // Self (`str` -> `[u8]` vs the written `&str` -> `&[u8]`;
                        // `&mut Self` -> `&mut i64` vs the written `&mut &mut i64`)
                        // and every sentence this check could print is false. The
                        // type compare owns that verdict; this one declines.
                        // DOOR 1 of `trait.impl.method-receiver-conforms`: the
                        // hatch covers a SAME-PREFIX representation difference
                        // only. PROBES.md 2026-09-10a-selfrecvland.
                        {
                            auto _pfx = [](TypeRef t) {
                                std::string s;
                                // `&[T]` / `&str` is the slice value (an impl for `[T]` / `str` takes it).
                                while (t && (TypeRef(t).kind() == K3::Ref ||
                                             TypeRef(t).kind() == K3::MutRef) && !slice_pointee_of(t)) {
                                    s += (TypeRef(t).kind() == K3::MutRef) ? 'm' : 'r';
                                    t = TypeRef(t).pointee();
                                }
                                return s;
                            };
                            if (_pfx(sub) != _pfx(impl_t)) return false;
                        }
                        return !types_equal(sub, impl_t);
                    };
                    size_t check_end = has_pack
                        ? (size_t)variadic_pos
                        : m.param_types.size();
                    // The elided-output binder per side, over the compared
                    // INPUT slots, the trait's substituted first. PROBES.md.
                    {
                        std::vector<TypeRef> _etr(m.param_types);
                        if (!trait_arg_subst.empty())
                            for (auto& _t : _etr)
                                if (_t) _t = subst_type_sema(_t, trait_arg_subst);
                        _eout_a = _eout_of(_etr, check_end);
                        _eout_b = _eout_of(c->param_types, check_end);
                    }
                    // PROBE sigselflt — M-SIG(a), the k=0 slot the loop below
                    // skips. DECLINED 2026-09-02w: it refuses a legal
                    // ALPHA-RENAMING of a method binder. See PROBES.md.
                    if (logos::probe::on("sigselflt") && sig_match &&
                        !m.param_types.empty() && !c->param_types.empty() &&
                        m.param_types[0] && c->param_types[0]) {
                        TypeRef ts = m.param_types[0], cs = c->param_types[0];
                        using K = LogosType::Kind;
                        if ((TypeRef(ts).kind() == K::Ref ||
                             TypeRef(ts).kind() == K::MutRef) &&
                            TypeRef(cs).kind() == TypeRef(ts).kind() &&
                            std::string_view(TypeRef(ts).lifetime()) !=
                            std::string_view(TypeRef(cs).lifetime()) &&
                            !std::string_view(TypeRef(ts).lifetime()).empty())
                            sig_match = false;
                        if (sig_match &&
                            (TypeRef(ts).kind() == K::Ref ||
                             TypeRef(ts).kind() == K::MutRef) &&
                            TypeRef(cs).kind() == TypeRef(ts).kind() &&
                            std::string_view(TypeRef(ts).lifetime()).empty() &&
                            !std::string_view(TypeRef(cs).lifetime()).empty())
                            sig_match = false;
                    }
                    if (_apar && sig_match && !m.param_types.empty() &&
                        !c->param_types.empty() && m.param_types[0] &&
                        c->param_types[0]) {
                        TypeRef _t0 = m.param_types[0];
                        bool _t0_collapsed = false;
                        if (_asub && !trait_arg_subst.empty()) {
                            _t0 = subst_type_sema(m.param_types[0], trait_arg_subst);
                            _t0_collapsed = _self_shape_artefact(
                                m.param_types[0], _t0, c->param_types[0]);
                        }
                        // DOOR 2 of `trait.impl.method-receiver-conforms`, in
                        // SERIES with door 1. PROBES.md 2026-09-10a-selfrecvland.
                        // `impl<'s> Tr for &'s str`: Self is the written
                        // reference (Rust), so `self: &Self` is `&&'s str` —
                        // the spelling of the reference model, beside the
                        // collapsed `&str` this impl is registered under.
                        bool _t0_written = false;
                        TypeRef _t0w = nullptr;
                        if (_asub && impl_written_ref_slice && !trait_arg_subst.empty()) {
                            SemaSubst _ws = trait_arg_subst;
                            _ws["Self"] = impl_written_ref_slice;
                            _t0w = subst_type_sema(m.param_types[0], _ws);
                            _t0_written = _alpha_ok(_t0w, c->param_types[0], 0, false) &&
                                          types_equal(_t0w, c->param_types[0]);
                        }
                        if (!_t0_collapsed && !_t0_written &&
                            (!_alpha_ok(_t0, c->param_types[0], 0, false) ||
                             !types_equal(_t0, c->param_types[0]))) {
                            if (_asub && self_mismatch_note.empty())
                                self_mismatch_note = std::format(
                                    "the receiver is declared '{}' and the impl "
                                    "declares '{}'", type_display(_t0w ? _t0w : _t0),
                                    type_display(c->param_types[0]));
                            sig_match = false;
                        }
                    }
                    for (size_t k = 1; sig_match && k < check_end; ++k) {
                        auto tp = m.param_types[k];
                        auto cp = c->param_types[k];
                        if (!tp || !cp) { sig_match = false; break; }
                        if (!trait_arg_subst.empty())
                            tp = subst_type_sema(tp, trait_arg_subst);
                        // If the trait param is generic (TypeVar or AssocType),
                        // it matches any concrete impl type.
                        if (is_generic_param(tp)) continue;
                        if (is_generic_param(cp)) continue;
                        // PROBE sigparamlt — M-SIG(c), DECLINED 2026-09-02w:
                        // it refuses a legal ALPHA-RENAMING. See PROBES.md.
                        if (logos::probe::on("sigparamlt") &&
                            !detail::types_equal_with_lifetimes(tp, cp))
                            { sig_match = false; break; }
                        // An impl parameter whose regions are ELIDED where the
                        // trait's are named (`o: &M` for the trait's `&'a M`) is
                        // more general - each elision a fresh late-bound region,
                        // as rustc's compare_impl_method allows.
                        auto all_elided = [&](TypeRef t) {
                            std::function<bool(TypeRef, int)> walk = [&](TypeRef x, int d) -> bool {
                                if (!x || d > 12) return true;
                                std::string_view lt = TypeRef(x).lifetime();
                                if (!lt.empty() && lt != "'_" && lt != "_" && !lt_is_minted(std::string(lt))) return false;
                                if (TypeRef(x).pointee() && TypeRef(x).pointee() != x && !walk(TypeRef(x).pointee(), d + 1)) return false;
                                for (auto a : TypeRef(x).type_args()) if (!walk(a, d + 1)) return false;
                                return true;
                            };
                            return walk(t, 0);
                        };
                        if (all_elided(cp) && type_str_regions_erased(tp) == type_str_regions_erased(cp))
                            continue;
                        if (!types_equal(tp, cp)) {
                            // Only reachable for a `Self`-shaped trait slot
                            // because of the substitution above.
                            if (self_mismatch_note.empty() &&
                                is_generic_param(m.param_types[k]))
                                self_mismatch_note = std::format(
                                    "parameter {} is declared '{}' and the impl "
                                    "declares '{}'", k, type_display(tp), type_display(cp));
                            sig_match = false; break;
                        }
                        if (_apar && !(_asub && _self_shape_artefact(m.param_types[k], tp, cp))
                            && !_alpha_ok(tp, cp, k, false)) {
                            if (_asub && self_mismatch_note.empty())
                                self_mismatch_note = std::format(
                                    "parameter {} is declared '{}' and the impl "
                                    "declares '{}'", k, type_display(tp), type_display(cp));
                            sig_match = false; break;
                        }
                    }
                    // Per-element check past the pack position: each
                    // impl-method param at index k (where k >=
                    // variadic_pos) corresponds to trait_type_args[k -
                    // variadic_pos]. Mismatch rejects the candidate.
                    if (has_pack && sig_match) {
                        for (size_t k = (size_t)variadic_pos;
                             k < c->param_types.size(); ++k) {
                            size_t targ_idx = k - (size_t)variadic_pos;
                            if (targ_idx >= trait_type_args.size()) {
                                // Impl exposes more args than the pack
                                // instantiation has — concrete arity
                                // overflow.
                                sig_match = false; break;
                            }
                            auto exp = trait_type_args[targ_idx];
                            auto cp  = c->param_types[k];
                            if (!exp || !cp) continue;
                            if (is_generic_param(exp)) continue;
                            if (is_generic_param(cp)) continue;
                            if (!types_equal(exp, cp)) {
                                sig_match = false; break;
                            }
                        }
                        // Trait pack carries more args than impl exposes —
                        // arity underflow (less common; the
                        // `c->param_types.size() < variadic_pos` guard
                        // catches the leading-args case but not the
                        // pack-itself-arity).
                        if (sig_match &&
                            (c->param_types.size() - (size_t)variadic_pos)
                                != trait_type_args.size())
                            sig_match = false;
                    }
                    // PROBE sigretlt — M-SIG(b), the return type nothing
                    // compares. DECLINED 2026-09-02w at cost 1099. See PROBES.md.
                    if (sig_match && logos::probe::on("sigretlt") &&
                        m.ret_type && c->ret_type) {
                        TypeRef tr = m.ret_type;
                        if (!trait_arg_subst.empty())
                            tr = subst_type_sema(tr, trait_arg_subst);
                        if (!is_generic_param(tr) &&
                            !is_generic_param(c->ret_type) &&
                            !detail::types_equal_with_lifetimes(tr, c->ret_type))
                            sig_match = false;
                    }
                    // LANDED 2026-09-09sigland: the return slot is compared BY
                    // TYPE, not only by `_alpha_ok`'s lifetime strings. PROBES.md.
                    if (sig_match && _aret && m.ret_type && c->ret_type) {
                        TypeRef tra = m.ret_type;
                        if (!trait_arg_subst.empty())
                            tra = subst_type_sema(tra, trait_arg_subst);
                        // Under the impl's trait-reference arguments (`impl<'z>
                        // Get<'z>` makes the trait's `&'a i64` a `&'z i64`, as
                        // compare_impl_method substitutes them), a return whose
                        // regions are all impl-header binders is related by
                        // SUBTYPING under the header's outlives, in the block
                        // below — not by name here. Only that test sees the
                        // renamed type: the alpha map is built over every slot
                        // in the trait's OWN names.
                        TypeRef tra_r = rename_trait_regions_(tra, tit->lifetime_params, trait_lt_args);
                        const bool by_subtyping =
                            tra_r && regions_all_impl_header_(tra_r, c->ret_type, impl_lt_params) &&
                            region_positions_(tra_r) == region_positions_(c->ret_type);
                        // A return naming a type parameter is still compared by its
                        // REGIONS (`-> &X` against the trait's `-> K = &'h X`); only the
                        // type half is left to the generic-aware compare.
                        // A projection (`[T]::IntoIter`) normalizes to the impl's associated
                        // type, which carries its own regions: that pair keeps the old skip.
                        auto has_proj = [](TypeRef t, auto& self) -> bool {
                            if (!t) return false;
                            if (t.kind() == LogosType::Kind::AssocType) return true;
                            for (auto a : t.type_args()) if (self(a, self)) return true;
                            for (auto e : t.tuple_elems()) if (self(e, self)) return true;
                            return (t.pointee() && self(t.pointee(), self)) || (t.elem() && self(t.elem(), self));
                        };
                        const bool ret_gp = is_generic_param(tra) || is_generic_param(c->ret_type);
                        if (!(ret_gp && (has_proj(tra, has_proj) || has_proj(c->ret_type, has_proj))) &&
                            !(_asub && _self_shape_artefact(m.ret_type, tra, c->ret_type)) &&
                            ((!by_subtyping && !_alpha_ok(tra, c->ret_type, check_end, true)) ||
                             (!ret_gp && !types_equal(tra, c->ret_type)))) {
                            if (_asub && self_mismatch_note.empty()) {
                                // The impl header's elided region, named for the compare,
                                // is spelled as rustc's `'2` against the method's own.
                                std::string td = type_display(tra);
                                const bool hdr = td.find("'__impl_elided") != std::string::npos;
                                for (size_t at; (at = td.find("'__impl_elided")) != std::string::npos;) {
                                    size_t e = at + 14;
                                    while (e < td.size() && std::isdigit((unsigned char)td[e])) ++e;
                                    td.replace(at, e - at, "'_");
                                }
                                self_mismatch_note = std::format(
                                    "the return type is declared '{}' and the "
                                    "impl declares '{}'{}", td, type_display(c->ret_type),
                                    hdr ? " (the trait's region is the impl header's, the impl's is "
                                          "the borrow of `self`)" : "");
                            }
                            sig_match = false;
                        }
                    }
                    // The return's REGIONS against the trait's, when every one is an impl-header binder or 'static.
                    // PROBES.md 2026-09-13f-declarrivalland.
                    if (sig_match && m.ret_type && c->ret_type) {
                        TypeRef tr = m.ret_type;
                        if (!trait_arg_subst.empty()) tr = subst_type_sema(tr, trait_arg_subst);
                        tr = rename_trait_regions_(tr, tit->lifetime_params, trait_lt_args);
                        if (tr && !is_generic_param(tr) && !is_generic_param(c->ret_type) &&
                            regions_all_impl_header_(tr, c->ret_type, impl_lt_params) &&
                            !impl_regions_conform_(c->ret_type, tr, impl_lt_outlives)) {
                            if (self_mismatch_note.empty())
                                self_mismatch_note = std::format(
                                    "the return type is declared '{}' and the impl declares '{}' (lifetime mismatch)",
                                    type_display(tr, true), type_display(c->ret_type, true));
                            sig_match = false;
                        }
                    }
                    if (sig_match) { matching = c; break; }
                }
                if (matching) collecting_method_keys_[m.name] = matching->decl_key;
                if (matching) {
                    // E0276: the impl's method may not require more of its own type
                    // parameters than the trait's declaration does (by position; a
                    // bound the declaration implies through a supertrait counts).
                    {
                        auto own = [&](const std::vector<TypeParam>& tps, auto&& outer) {
                            std::vector<const TypeParam*> r;
                            for (auto& tp : tps) {
                                bool o = false;
                                for (auto& x : outer) o = o || x.name == tp.name;
                                if (!o) r.push_back(&tp);
                            }
                            return r;
                        };
                        auto ip = own(matching->type_params, impl_tps);
                        auto dp = own(m.type_params, tit->type_params);
                        for (size_t pi = 0; pi < ip.size(); ++pi)
                            for (auto& b : ip[pi]->bounds) {
                                if (b.is_relaxed || b.on_ref_subject) continue;
                                const std::string bid = bound_identity_(b);
                                bool implied = false;
                                std::vector<const TraitBound*> work;
                                std::vector<TraitBound> declared_where;   // the declaration's `where T: B`
                                if (pi < dp.size()) {
                                    for (auto& db : dp[pi]->bounds) work.push_back(&db);
                                    for (auto& wb : m.where_param_bounds)
                                        if (wb.param_name == dp[pi]->name) {
                                            TraitBound tb;
                                            tb.trait_name = wb.trait_name;
                                            tb.canonical_trait = wb.canonical_trait;
                                            tb.identity_trait = wb.identity_trait;
                                            tb.trait_def = wb.trait_def;
                                            declared_where.push_back(std::move(tb));
                                        }
                                    for (auto& tb : declared_where) work.push_back(&tb);
                                }
                                std::set<std::string> walked;
                                while (!work.empty() && !implied) {
                                    const TraitBound* db = work.back();
                                    work.pop_back();
                                    const std::string did = bound_identity_(*db);
                                    if (!walked.insert(did).second) continue;
                                    implied = did == bid;
                                    if (const SemaTraitInfo* sti = db->trait_def ? trait_info(db->trait_def) : nullptr)
                                        for (auto& sup : sti->supertraits) work.push_back(&sup);
                                }
                                if (!implied) node_line_ = get_line(node);
                                if (!implied)
                                    error(std::format("impl {} for {}: method '{}' has stricter requirements than the "
                                                      "trait: `{}: {}` (E0276)", trait_name, target, m.name,
                                                      ip[pi]->name, b.trait_name));
                            }
                    }
                    // The trait's list holds the method's own parameters only; so does the impl's side.
                    if (early_bound_lts_(m.lifetime_params, m.lifetime_outlives, m.type_params) !=
                        early_bound_lts_(matching->lifetime_params, matching->lifetime_outlives,
                                         {matching->type_params.begin() + matching->impl_tparam_count,
                                          matching->type_params.end()}))
                        error(std::format("impl {} for {}: lifetime parameters or bounds on method '{}' do not match the trait declaration (E0195)",
                                          trait_name, target, m.name));
                    // The trait's `Self: 'a` / `P: 'a` binds a generic caller of an impl that omits it.
                    for (auto& [x, tl] : m.tparam_outlives) {
                        auto li = std::find(m.lifetime_params.begin(), m.lifetime_params.end(), tl);
                        size_t k = size_t(li - m.lifetime_params.begin());
                        std::string lt = outlives_is_static(tl) ? tl
                                       : k < matching->lifetime_params.size() ? matching->lifetime_params[k] : "";
                        auto sit = trait_arg_subst.find(x);
                        TypeRef xt = x == kSelfTypeParamName ? matching->owner_self
                                   : sit != trait_arg_subst.end() ? sit->second : TypeRef{};
                        std::vector<std::string> tvars, regions;
                        if (!lt.empty()) collect_outlives_components_(xt, tvars, regions);
                        auto& mf = const_cast<SemaFuncInfo&>(*matching);
                        for (size_t q = 0; q < mf.impl_tparam_count; ++q)
                            if (auto& los = mf.type_params[q].lifetime_outlives;
                                std::find(tvars.begin(), tvars.end(), mf.type_params[q].name) != tvars.end() &&
                                std::find(los.begin(), los.end(), lt) == los.end())
                                los.push_back(lt);
                    }
                    if (m.is_unsafe != matching->is_unsafe) {
                        error(std::format("impl {} for {}: method '{}' has mismatched unsafe parity (trait: {}, impl: {})",
                            trait_name, target, m.name,
                            m.is_unsafe ? "unsafe" : "safe",
                            matching->is_unsafe ? "unsafe" : "safe"));
                    }
                } else if (m.has_default && _sigdef_arity_seen &&
                           _sigdef_name_unique) {
                    // A default body does NOT exempt an override from the
                    // conformance check. PROBES.md 2026-09-06a.
                    if (!self_mismatch_note.empty())
                        error(std::format("impl {} for {}: method '{}' does not match "
                              "the trait declaration: {}",
                              trait_name, target, m.name, self_mismatch_note));
                    else
                        error(std::format("impl {} for {}: method '{}' does not match the trait declaration's signature",
                              trait_name, target, m.name));
                } else if (m.has_default && m.requires_sized_self && impl_self_ty &&
                           (is_len_pointee(impl_self_ty) ||
                            TypeRef(impl_self_ty).kind() == LogosType::Kind::UnsizedDyn)) {
                    // `where Self: Sized` (Ord::max) does not exist for an unsized
                    // implementor (`impl Ord for str`): nothing to register.
                } else if (m.has_default && inherits_spec_item_(node, m.name)) {
                    // ADR 0061 D5: a less specific impl this one specializes writes the
                    // item: it is inherited from there (the chain lookup), not the trait's.
                } else if (m.has_default) {
                    // This overload not explicitly provided; register the default.
                    // Build Self type; for generic impls include the type params as TypeVars.
                    TypeRef self_type = nullptr;
                    {
                        auto [spkg_def, ssi_def] = find_struct_by_name(target);
                        auto [dpkg_def, dsi_def] = find_datatype_by_name(target);
                        if (ssi_def) {
                            // A generic target → Self = the impl's pattern (see
                            // sema_decl synthesis; both sides must agree or
                            // declared vs body types of defaults diverge).
                            if (target_resolved && !TypeRef(target_resolved).type_args().empty()) {
                                self_type = target_resolved;
                            } else if (!impl_tps.empty() && !ssi_def->type_params.empty()) {
                                std::vector<TypeRef> tv_args;
                                for (auto& tp : impl_tps)
                                    tv_args.push_back(make_typevar(tp.name));
                                self_type = make_generic_struct(
                                    target, std::move(tv_args),
                                    self_lt_args_(ssi_def->lifetime_params),
                                    spkg_def);
                            } else if (!ssi_def->lifetime_params.empty()) {
                                // The SAME defect as at the impl header above,
                                // in the synthesis of an inherited default.
                                logos::probe::census("self.lts-restored.default");
                                self_type = make_generic_struct(target, {},
                                                                self_lt_args_(ssi_def->lifetime_params),
                                                                spkg_def);
                            } else {
                                self_type = make_struct_type(target, spkg_def);
                            }
                        } else if (dsi_def) {
                            if (target_resolved && !TypeRef(target_resolved).type_args().empty()) {
                                self_type = target_resolved;
                            } else if (!impl_tps.empty() && !dsi_def->type_params.empty()) {
                                std::vector<TypeRef> tv_args;
                                for (auto& tp : impl_tps)
                                    tv_args.push_back(make_typevar(tp.name));
                                self_type = make_generic_datatype(target, std::move(tv_args), {}, dpkg_def);
                            } else {
                                self_type = make_datatype_type(target, dpkg_def);
                            }
                        } else if (auto [epkg_def, esi_def] = find_enum_by_name(target); esi_def) {
                            // An ENUM target: the same arm sema_decl's body
                            // synthesis has, so declared and body types agree.
                            // Without it every default after the first took a
                            // leaked Self, as G160-3 below records for scalars.
                            self_type = target_resolved ? target_resolved : make_enum_type(target, epkg_def);
                        } else if (auto prim_t = lookup_type_by_name(target);
                                   prim_t && [&]{
                                       auto k = TypeRef(prim_t).kind();
                                       using K = LogosType::Kind;
                                       return k==K::I8||k==K::I16||k==K::I24||k==K::I32||
                                              k==K::I56||k==K::I64||k==K::I128||
                                              k==K::U8||k==K::U16||k==K::U24||k==K::U32||
                                              k==K::U56||k==K::U64||k==K::U128||
                                              k==K::Usize||k==K::Isize||
                                              k==K::F32||k==K::F64||k==K::Bool||k==K::Char;
                                   }()) {
                            // G160-3: `impl Trait for <SCALAR primitive>` (i64/
                            // u32/bool/char/…). Bind Self to the primitive so a
                            // default body's `&Self` signature resolves. Without
                            // this, every inherited default beyond the first
                            // (which only worked by inheriting a leaked Self)
                            // failed with "unknown type 'Self'". Scalar kinds
                            // only: `str` takes the header's type below, with
                            // the other structural targets.
                            self_type = prim_t;
                        }
                    }
                    // Blanket impl `impl<T: Bound> Trait for T {}`: the default
                    // method must be synthesized as a generic fn under the
                    // synthetic `$blanket$...` target (so dispatch can find it)
                    // with Self = the blanket TypeVar, and a blanket_impls_
                    // entry pushed so try_blanket_method_dispatch surfaces it on
                    // any concrete receiver satisfying Bound. Without this, the
                    // trait's defaults are invisible on a blanket impl.
                    std::string def_reg_target = is_blanket ? check_target : method_base;
                    // An inherited default's Self takes the header's NAMED anonymous binders.
                    if (!is_blanket && self_type && impl_self_ty &&
                        TypeRef(self_type).kind() == TypeRef(impl_self_ty).kind() &&
                        (TypeRef(self_type).kind() == LogosType::Kind::Struct ||
                         TypeRef(self_type).kind() == LogosType::Kind::ZonedStruct ||
                         TypeRef(self_type).kind() == LogosType::Kind::Enum)) {
                        std::vector<std::string> sl = TypeRef(self_type).lifetime_args();
                        std::vector<std::string> il = TypeRef(impl_self_ty).lifetime_args();
                        bool same = TypeRef(self_type).kind() == LogosType::Kind::Enum
                            ? TypeRef(self_type).enum_name() == TypeRef(impl_self_ty).enum_name()
                            : TypeRef(self_type).struct_name() == TypeRef(impl_self_ty).struct_name();
                        bool any = false;
                        if (same && sl.size() == il.size())
                            for (size_t i = 0; i < sl.size(); ++i)
                                if (sl[i].empty() && lt_is_impl_anon(il[i])) { sl[i] = il[i]; any = true; }
                        if (any) {
                            logos::probe::census("selfregion.default.named");
                            std::vector<TypeRef> ta;
                            for (auto a : TypeRef(self_type).type_args()) ta.push_back(a);
                            self_type = TypeRef(self_type).kind() == LogosType::Kind::Enum
                                ? make_generic_enum(TypeRef(self_type).enum_name(), std::move(ta), std::move(sl), TypeRef(self_type).pkg_name())
                                : make_generic_struct(TypeRef(self_type).struct_name(), std::move(ta), std::move(sl), TypeRef(self_type).pkg_name());
                        }
                    }
                    // A target with no name to re-derive Self from (`&T`, a tuple, `()`, an array,
                    // `str`, `dyn Tr`, a fn pointer, ...): Self is the header's resolved type, for
                    // EVERY default — any kind, not a list (the G160-3 leak: `str`'s second default,
                    // PartialOrd's `le` after `lt`, and `impl Look for dyn Tr`'s met "unknown type 'Self'").
                    if (!is_blanket && !self_type && impl_self_ty &&
                        TypeRef(impl_self_ty).kind() != LogosType::Kind::Error)
                        self_type = impl_self_ty;
                    if (is_blanket)
                        current_type_params_["Self"] = make_typevar(target);
                    else if (self_type)
                        current_type_params_["Self"] = self_type;
                    // Switch holder to the zone that owns the default AST node —
                    // it may live in a different module's zone (cross-module trait).
                    auto* saved_holder = holder_;
                    if (m.default_holder) holder_ = m.default_holder;
                    auto body_scope = default_body_scope_(m.default_holder);
                    auto elided_hdr = name_elided_header_regions_(tit->type_params, trait_type_args);
                    auto dflt_params = bind_trait_param_defaults_(tit->type_params, trait_type_args.size());
                    dm_tparam_alias_ = dm_alias_for_(m.type_params, impl_tps, self_type);
                    pending_fn_hints_ = m.fn_hints;
                    // `where Self::Item: B` the item does not meet: the method exists, its
                    // signature is checked under that clause (vacuous), a call refuses (E0277).
                    const bool where_unmet = !is_blanket && impl_self_ty &&
                        !default_proj_bounds_hold_(m, tit, impl_self_ty, trait_type_args, nullptr);
                    const size_t diags_before = result_.diags.size(), bounds_before = type_sweep_bounds_.size();
                    std::vector<std::pair<std::string, TypeRef>> shadow_saved;
                    for (auto& [tn, ta] : trait_binds_shadowed) {
                        shadow_saved.emplace_back(tn, current_type_params_[tn]);
                        current_type_params_[tn] = ta;
                    }
                    collect_fn(map_of(m.default_ast), def_reg_target, trait_name);
                    for (auto& [tn, prev] : shadow_saved) current_type_params_[tn] = prev;
                    if (where_unmet) {
                        result_.diags.resize(diags_before);
                        type_sweep_bounds_.resize(bounds_before);
                    }
                    dm_tparam_alias_.clear();
                    // The default just collected, by its declaration.
                    const SemaFuncInfo* df = func_by_decl_(decl_key_(map_of(m.default_ast), def_reg_target,
                                                                     trait_type_args));
                    holder_ = saved_holder;
                    if (df) collecting_method_keys_[m.name] = df->decl_key;
                    if (is_blanket) {
                        BlanketImpl bi_rec;
                        bi_rec.trait_name = trait_name;
                        bi_rec.target_typevar = target;
                        bi_rec.bound_trait = blanket_bound_trait;
                        bi_rec.extra_bounds = blanket_extra_bounds;
                        // B-mv-03: trait IDENTITIES alongside the raw spellings.
                        bi_rec.canonical_trait = blanket_trait_canonical;
                        bi_rec.canonical_bound_trait = blanket_bound_canonical;
                        bi_rec.canonical_extra_bounds = blanket_extra_canonical;
                        bi_rec.method_name = m.name;
                        bi_rec.mangled_name = def_reg_target + "__" + m.name;
                        bi_rec.primary_assoc_eqs = blanket_primary_assoc_eqs;
                        bi_rec.extra_assoc_eqs = blanket_extra_assoc_eqs;
                        if (!cur_from_binary_)
                            user_blanket_mangled_.insert(bi_rec.mangled_name);
                        bi_rec.impl_node = node_key_(node);
                        blanket_impls_.push_back(std::move(bi_rec));
                    }
                    // Default trait-method: inherits trait accessibility.
                    if (df) const_cast<SemaFuncInfo*>(df)->vis = trait_item_vis;
                    current_type_params_.erase("Self");
                } else if (!self_mismatch_note.empty()) {
                    error(std::format("impl {} for {}: method '{}' does not match "
                          "the trait declaration: {}",
                          trait_name, target, m.name, self_mismatch_note));
                } else if (logos::probe::on("sigdiagmm") && !cands.empty()) {
                    // PROBE sigdiagmm — M-SIG step 1: the mismatch has no diagnostic.
                    error(std::format("impl {} for {}: method '{}' does not match the trait declaration's signature",
                          trait_name, target, m.name));
                } else if (defer_omitted_items_) {
                    omitted_items_.push_back({node_key_(node), trait_name, target, m.name, ctx_, file_, node_line_});
                } else {
                    error(std::format("impl {} for {}: missing method '{}'",
                          trait_name, target, m.name));
                }
            }
        }
    }
    // Check associated type completeness (skipped for blanket impls — the
    // blanket's assoc types are per-instantiation and not keyed by a single
    // target; the LIR body catches mistakes at monomorphization time).
    if (!trait_name.empty() && !is_blanket) {
        auto* tit = find_trait_iter_scoped(trait_name);
        if (tit) {
            for (auto& at : tit->assoc_types) {
                bool own = false;   // this impl declares it
                for (auto& item : collecting_assoc_types_) own = own || item.name == at.name;
                if (!own) {
                    // §3 c13 Wave 9 — an impl that omits an assoc type falls
                    // back to the trait's default (Rust:
                    // `trait T { type Item = i32; }`); only error when the
                    // trait declared NO default and the impl didn't provide.
                    if (at.default_type) {
                        // The default is written in the TRAIT's terms: `Self` is
                        // this impl's type, a trait parameter this impl's
                        // argument (or that parameter's own default).
                        SemaSubst dsub;
                        if (impl_self_ty) dsub["Self"] = impl_self_ty;
                        auto& tps = tit->type_params;
                        for (size_t ti = 0; ti < tps.size(); ++ti) {
                            if (ti < trait_type_args.size() && trait_type_args[ti])
                                dsub[tps[ti].name] = trait_type_args[ti];
                            else if (tps[ti].default_type)
                                dsub[tps[ti].name] = subst_type_sema(tps[ti].default_type, dsub);
                        }
                        collecting_assoc_types_.push_back({at.name, subst_type_sema(at.default_type, dsub), {}});
                    } else
                        error(std::format("impl {} for {}: missing associated type '{}'",
                              trait_name, target, at.name));
                }
            }
            // Check associated constant completeness
            for (auto& ac : tit->assoc_consts) {
                const AssocKey key = assoc_key(trait_name, target, ac.name);
                bool own = false;   // this impl writes it (another impl of the trait for the target may too)
                for (auto& [n, _i] : collecting_assoc_consts_) own = own || n == ac.name;
                if (!own) {
                    // §6 f1 Wave 9 — a default value in the trait lets the
                    // impl omit the const (Rust:
                    // `trait T { const X: i32 = 42; }`).
                    if (!ac.has_default)
                        error(std::format("impl {} for {}: missing associated constant '{}'",
                              trait_name, target, ac.name));
                    else
                        // T2-14: project the trait DEFAULT into this impl so
                        // `Target::CONST` (and `Trait::CONST` via the unique
                        // impl) resolve to the default value. value_ast lives
                        // in the trait's holder, same as a same-file impl const
                        // — the access-site lowering reads it through the
                        // current holder exactly like an explicit impl const.
                    {
                        if (!assoc_const_impls_.count(key))
                            assoc_const_impls_[key] = { ac.type, ac.default_value_ast, nullptr, ac.doc };
                        impl_assoc_consts_.push_back({ac.type, ac.default_value_ast, nullptr, ac.doc});
                        collecting_assoc_consts_.emplace_back(ac.name, uint32_t(impl_assoc_consts_.size() - 1));
                    }
                }
            }
            // Check unsafe parity
            if (tit->is_unsafe && !impl_is_unsafe)
                error(std::format("impl {} for {}: implementing unsafe trait requires `unsafe impl`",
                      trait_name, target));
            if (!tit->is_unsafe && impl_is_unsafe && !tit->is_auto)
                error(std::format("impl {} for {}: `unsafe impl` for a safe trait",
                      trait_name, target));
        }
    }
    // Register Copy types so is_move_type() can respect them.
    // ⚠ THE LANG ITEM, NOT THE SPELLING — `current_impl_trait_package_` was
    // resolved above through find_trait_iter_scoped (Rust's shadowing order).
    // A16 blesses "a manual `impl Copy`", i.e. an impl of THE `Copy` trait,
    // and keeps `&mut`-carrying structs move. PROBES.md 2026-09-10f.
    const bool impl_is_copy_lang_item_ =
        trait_name == "Copy" &&
        (current_impl_trait_package_.empty() ||
         (lang_item("copy") && current_impl_trait_package_ == lang_item("copy")->package));
    if (impl_is_copy_lang_item_ && !target.empty()) {
        if (impl_is_unsafe)
            error(std::format("impl Copy for {}: `unsafe impl` for a safe built-in trait Copy",
                              target));
        // Conditional Copy (`impl<P: Copy> Copy for Pin<P>`, Rust-style):
        // record target type-arg positions bound to a Copy-bounded impl
        // param — the instance is Copy iff each such arg is Copy
        // (struct_type_is_copy). A bound-less param (true blanket) or a
        // non-generic target registers unconditionally as before.
        std::vector<size_t> cond_positions;
        if (target_resolved && !impl_tps.empty()) {
            auto targs = TypeRef(target_resolved).type_args();
            for (size_t i = 0; i < targs.size(); ++i) {
                if (!targs[i] ||
                    TypeRef(targs[i]).kind() != LogosType::Kind::TypeVar)
                    continue;
                auto tvn = std::string(TypeRef(targs[i]).type_var_name());
                for (auto& tp : impl_tps) {
                    if (tp.name != tvn) continue;
                    for (auto& b : tp.bounds)
                        if (bound_is_copy_lang_item(b.trait_name,
                                                    b.canonical_trait)) {
                            cond_positions.push_back(i);
                            break;
                        }
                    break;
                }
            }
        }
        // ── A LOOKUP KEY IS NOT AN IDENTITY ──────────────────────────────
        // Register BOTH spellings. The bare one is what a package-less TypeRef
        // (generic substitution, mono-produced instance) can look up; the
        // qualified one is the identity, and struct_type_is_copy answers a
        // packaged TypeRef from it ALONE — otherwise a user struct sharing a
        // stdlib name inherits the stdlib's Copy verdict and silently loses its
        // Drop glue (36 of 421 stdlib names, measured).
        std::string_view copy_pkg = target_resolved
                                        ? TypeRef(target_resolved).pkg_name()
                                        : std::string_view{};
        if (copy_pkg.empty()) copy_pkg = cur_package_;
        // #438: the type's own identity, and the ROOT's twin for the
        // package-less TypeRefs (primitives, mono-produced instances) that ask
        // without one — the two spellings this used to insert, as ids.
        DefId copy_qkey = intern_type(DefKind::Struct, copy_pkg, target);
        DefId copy_bare = intern_type(DefKind::Struct, {}, target);
        copy_impl_sites_.push_back({copy_qkey, target, file_, get_line(node)});
        if (cond_positions.empty()) {
            copy_types_.insert(copy_bare);
            if (copy_qkey != copy_bare) copy_types_.insert(copy_qkey);
        } else {
            if (copy_qkey != copy_bare) conditional_copy_[copy_qkey] = cond_positions;
            conditional_copy_[copy_bare] = std::move(cond_positions);
        }
    }
    // Standalone unsafe impl (no trait) makes no semantic sense.
    if (impl_is_unsafe && trait_name.empty())
        error(std::format("unsafe impl {}: standalone impl cannot be unsafe", target));
    // Clean up trait type params from scope
    if (!trait_name.empty() && !trait_type_args.empty()) {
        auto* tit = find_trait_iter_scoped(trait_name);
        if (tit) {
            for (auto& tp : tit->type_params)
                current_type_params_.erase(tp.name);
        }
    }
    // Clean up Self (set at top for all impl blocks)
    current_type_params_.erase("Self");
    // Clean up impl's own type params (pushed at top for standalone generic impl)
    if (!impl_tps.empty()) { pop_type_params(impl_tps); impl_type_params_.clear(); }
    impl_target_typeref_ = nullptr;
    impl_written_ref_slice_ = nullptr;
    // Register the impl mapping (only for trait impls)
    if (!trait_name.empty()) {
        // ADR 0030 S9b: the impl is filed under the same owner base its methods
        // register under (impl_method_base_): one encoder for lookups.
        SemaImplInfo info{trait_name, method_base, impl_is_unsafe, impl_is_negative,
                          target_resolved, impl_tps,
                          trait_type_args, trait_lt_args, impl_lt_params,
                          impl_lt_outlives, impl_doc, {}};
        info.assoc_types = std::move(collecting_assoc_types_);
        info.assoc_consts = std::move(collecting_assoc_consts_);
        info.proj_where = std::move(impl_proj_where);
        info.own_items = impl_own_items_(node);
        impl_items_by_node_[node_key_(node)] = {info.assoc_types, info.assoc_consts, std::move(collecting_method_keys_),
                                                info.trait_type_args, info.impl_lifetime_params,
                                                info.impl_lifetime_outlives};
        info.file = file_;
        info.line = get_line(node);
        info.from_binary = cur_from_binary_;
        info.module_id = cur_module_id_;
        // An impl a metaclass handler generated (a container family's `impl
        // CtrFamily for CtrClass<cfg>`) is the handler's module's: the trait's.
        if (file_ == "<metaprog-blob-subst>" || file_.ends_with(".gen.logos"))
            if (const SemaTraitInfo* gti = trait_info(impl_trait_id(trait_name)))
                if (auto mit = pkg_module_ids_.find(gti->package); mit != pkg_module_ids_.end())
                    info.module_id = mit->second;
        info.impl_node = node_key_(node);
        // B91: coherence — reject a second impl of the same trait for the
        // same target type. Only fires for NON-GENERIC impls (no impl type
        // params and no impl lifetime params): two `impl<T> ... for Map<K,V>`
        // forms with different specialization patterns are legitimate and
        // disambiguated downstream. Negative impls (`impl !T for X {}`)
        // are coherence markers, not impls — skip.
        // Coherence-only key: must include the trait's type-arguments —
        // otherwise `impl From<i8> for i32` and `impl From<i16> for i32`
        // would collide on `"From::i32"`. The main impls_ map stays keyed
        // by the bare `Trait::Target` (so bound-check / has_impl /
        // find_impl callers without trait_args still find a hit); coherence
        // duplicate detection consults a SECOND set keyed with args spelled
        // out. impls_ ends up pointing at one of the legitimate variants
        // (last wins on insertion order); per-call resolution that needs
        // the args-specific impl walks all_impls_ instead.
        // B-mv-02: the CANONICAL (scope-resolved) trait name, for global
        // supertrait verification.
        std::string coh_trait = trait_name.empty() ? trait_name
                                                    : canonical_trait_name(trait_name);
        // The target's package when this package declares a type of that name.
        std::string tgt_pkg;
        if (!cur_package_.empty() && !target.empty()) {
            DefId lk = type_id(cur_package_, target);
            if (structs_.count(lk) || enums_.count(lk) || datatypes_.count(lk))
                tgt_pkg = cur_package_;
        }
        info.target_pkg = tgt_pkg;
        std::string key = trait_name + "::" + target;
        info.canonical_trait = coh_trait;  // for global supertrait verification
        info.trait_def = trait_def_of_key(coh_trait);
        // #438 step 4: ONE key — the trait's IDENTITY plus the target. The raw
        // spelling key and the identity key that used to stand side by side are
        // one thing now: a compiler probe spelling "Drop" and a bound carrying
        // `logos.lang.drop::Drop` both arrive at the same DefId through
        // `impl_trait_id`, and a homonym's impls live under a different one.
        const ImplKey ikey{info.trait_def ? info.trait_def : impl_trait_id(trait_name), method_base};
        info.self_type = impl_self_ty;
        info.written_ref_slice = impl_written_ref_slice;
        if (is_len_pointee(impl_self_ty) || (impl_self_ty &&
                             TypeRef(impl_self_ty).kind() == LogosType::Kind::UnsizedDyn))
            impl_unsized_self_.insert(node_key_(node));
        // The LIR impl's Self is mono's C-OBL fact: the written `&[T]` of an
        // `impl … for &[T]`, as obl_table_ keys it.
        impl_self_by_node_[node_key_(node)] =
            target == "str" ? str_t()
          : impl_written_ref_slice ? impl_written_ref_slice
          : (impl_self_ty ? impl_self_ty : target_resolved);
        impls_[ikey] = info;
        impls_all_[ikey].push_back(info);   // ALL impls (impls_ is last-wins)
        log_impl_(ikey);
        if (!cur_from_binary_) user_impl_keys_.insert(ikey);
        // Logos's bare `str` names the `&str` value too (type_str: "&str"), so
        // the name-keyed probes look for "Trait::&str". Register an alias entry
        // so satisfaction checks find the impl.
        if (target == "str") {
            SemaImplInfo alias{trait_name, "&str", impl_is_unsafe, impl_is_negative,
                               target_resolved, impl_tps,
                               trait_type_args, trait_lt_args, impl_lt_params,
                               impl_lt_outlives, impl_doc, {}};
            const ImplKey akey{ikey.trait_def, "&str"};
            impls_[akey] = alias;
            impls_all_[akey].push_back(alias);
            log_impl_(akey);
        }
    }
}

// Collect a struct specialization into struct_specs_sema_.
// Only full specializations (all patterns concrete) are registered;

void SemaChecker::collect_struct_spec(TinyMapView node,
                                      const StructAttrFlags* attr_flags) {
    auto sname = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("struct {} (specialization)", sname);

    // Parse spec patterns to determine the concrete name.
    std::vector<TypeRef> spec_patterns;
    std::vector<TypeParam> pattern_tvars;
    if (node.has_key(la::TYPE_PARAMS)) {
        AnyVal tpav = node.get(la::TYPE_PARAMS.code);
        if (!tpav.is_null()) {
            auto tplist = map_of(tpav);
            if (tplist.has_key(la::ITEMS)) {
                auto tpitems = arr_of(tplist.get(la::ITEMS.code));
                for (uint64_t i = 0; i < tpitems.size(); ++i) {
                    auto tpnode = map_of(tpitems.get(i));
                    int32_t tc  = code_of(tpnode);
                    if (tc == la::PTR_TYPE || tc == la::ARR_TYPE ||
                        tc == la::SLICE_TYPE || tc == la::UNSIZED_SLICE_TYPE) {
                        extract_typevars_from_type_node(tpnode, pattern_tvars);
                        bool was_uok = unsized_ok_;
                        unsized_ok_ = true;   // [E] pattern = ?Sized position
                        spec_patterns.push_back(resolve_type(tpnode));
                        unsized_ok_ = was_uok;
                    } else if (tc == la::TYPE_PARAM) {
                        auto name = str_of(tpnode.get(la::NAME.code));
                        auto known = try_resolve_as_known_type(name);
                        if (known) {
                            spec_patterns.push_back(known);
                        } else {
                            // Partial spec — skip for sema registration.
                            current_type_params_[std::string(name)] = make_typevar(name);
                            pattern_tvars.push_back({std::string(name), {}, false, false, nullptr, nullptr, {}});
                            spec_patterns.push_back(make_typevar(name));
                        }
                    }
                }
            }
        }
    }

    // Register both full and partial specs (e.g. Map<Bitmap, V>): partial
    // specs are matched via find_best_sema_struct_spec at lookup time.
    auto inst_type = make_generic_struct(sname, spec_patterns);
    std::string concrete = concrete_struct_name(inst_type);

    SemaStructInfo info;
    info.package = cur_package_;
    info.module_id = cur_module_id_;
    info.base_name = sname;
    info.spec_patterns = spec_patterns;
    // Pattern-var BOUNDS (bound-discriminated specs): `struct S<T: Copy>`
    // matches only args satisfying the bounds — keep them for the
    // find_best_sema_struct_spec gate. Name-only reader: parametrized bound
    // args may not resolve in this context and the gate needs trait names.
    info.type_params = read_spec_pattern_bounds(node);
    // Structural attribute flags apply to specs exactly like to base structs
    // (#[self_describing] on the [E] spec of a packed array, #[zoned], …).
    if (attr_flags) {
        info.no_auto_drop    |= attr_flags->no_auto_drop;
        info.self_describing |= attr_flags->self_describing;
        info.rel_ptr         |= attr_flags->rel_ptr;
        info.pinned          |= attr_flags->pinned;
        info.zone_mut        |= attr_flags->zone_mut;
        info.zoned2          |= attr_flags->zoned;
        info.borrow_carrying |= attr_flags->borrow_carrying;
        info.non_null        |= attr_flags->non_null;
    }
    std::string spec_field_sweep_doc;
    if (node.has_key(la::FIELDS)) {
        auto fields = cfg_live_entries_(arr_of(node.get(la::FIELDS.code)));
        uint64_t last_fdef = 0;
        for (uint64_t i = 0; i < fields.size(); ++i)
            if (code_of(fields[i]) == la::FIELD_DEF) last_fdef = i;
        for (uint64_t i = 0; i < fields.size(); ++i) {
            auto fnode = fields[i];
            if (try_append_doc(spec_field_sweep_doc, fnode)) continue;
            if (code_of(fnode) != la::FIELD_DEF) continue;
            auto fname = str_of(fnode.get(la::NAME.code));
            // Phase 1B-13 parity with the base-struct path: the LAST field
            // may be a `[T]` slice tail (custom DST).
            auto ftype_node = map_of(fnode.get(la::TYPE.code));
            bool is_slice_tail = (i == last_fdef) &&
                                 code_of(ftype_node) == la::UNSIZED_SLICE_TYPE;
            bool was_ok2 = unsized_ok_;
            if (is_slice_tail) unsized_ok_ = true;
            auto ftype = resolve_type(ftype_node);
            unsized_ok_ = was_ok2;
            const Visibility fpub = read_vis(fnode);
            info.fields.push_back({fname, ftype, fpub, false, std::move(spec_field_sweep_doc)});
            spec_field_sweep_doc.clear();
        }
    }
    struct_specs_sema_[std::move(concrete)] = std::move(info);

    // Clean up pattern TypeVars.
    for (auto& tp : pattern_tvars)
        current_type_params_.erase(tp.name);
}


void SemaChecker::collect_datatype(TinyMapView node, bool is_annotation_type) {
    auto dname = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("datatype {}", dname);
    SemaStructInfo info;
    info.doc = take_pending_doc();
    info.type_params = read_type_params(node);
    info.lifetime_params = read_lifetime_params(node);
    info.package = cur_package_;
    info.module_id = cur_module_id_;
    info.is_annotation_type = is_annotation_type;
    info.vis = read_vis(node);
    push_type_params(info.type_params);
    std::string dt_field_sweep_doc;
    if (node.has_key(la::FIELDS)) {
        auto fields = cfg_live_entries_(arr_of(node.get(la::FIELDS.code)));
        for (uint64_t i = 0; i < fields.size(); ++i) {
            auto fnode = fields[i];
            if (try_append_doc(dt_field_sweep_doc, fnode)) continue;
            if (code_of(fnode) != la::FIELD_DEF) continue;
            auto fname = str_of(fnode.get(la::NAME.code));
            auto ftype = resolve_type(map_of(fnode.get(la::TYPE.code)));
            const Visibility fpub = read_vis(fnode);
            // Rule 9: datatype fields must be POD-compatible (no heap types).
            // Exception: annotation types are compile-time only and may hold str fields.
            if (!is_annotation_type && ftype && TypeRef(ftype).kind() != LogosType::Kind::Error) {
                auto is_datatype_safe = [&](TypeRef t, auto& self) -> bool {
                    if (!t) return false;
                    switch (TypeRef(t).kind()) {
                    case LogosType::Kind::I8:  case LogosType::Kind::U8:
                    case LogosType::Kind::I16: case LogosType::Kind::U16:
                    case LogosType::Kind::I32: case LogosType::Kind::U32:
                    case LogosType::Kind::I24: case LogosType::Kind::U24:
                    case LogosType::Kind::I56: case LogosType::Kind::U56:
                    case LogosType::Kind::I64: case LogosType::Kind::U64:
                    case LogosType::Kind::I128: case LogosType::Kind::U128:
                    case LogosType::Kind::F32: case LogosType::Kind::F64:
                    case LogosType::Kind::Bool:
                    case LogosType::Kind::IntLit: case LogosType::Kind::FloatLit:
                        return true;
                    case LogosType::Kind::Array:
                        return self(TypeRef(t).elem(), self);
                    case LogosType::Kind::ZonedStruct:
                        return true;  // datatypes in datatypes OK
                    case LogosType::Kind::Struct: {
                        // A #[rel_ptr] self-relative pointer (RelAny / RelPtr<T>) is
                        // POD — an 8-byte offset (target − &field) — and a valid
                        // Writ datatype field: it reaches another tagged object
                        // self-relatively, the never-move-arena analog of legacy's
                        // base-relative inner pointer. Other plain structs stay
                        // disallowed (may carry heap/abs pointers).
                        auto [pkg, ssi] = struct_of(TypeRef(t));
                        return ssi && ssi->rel_ptr;
                    }
                    case LogosType::Kind::TypeVar:
                        return true;  // resolved later by mono
                    default:
                        return false;
                    }
                };
                if (!is_datatype_safe(ftype, is_datatype_safe)) {
                    error(std::format("datatype '{}' field '{}': type '{}' is not allowed "
                                      "(only primitives, arrays, and other datatypes)",
                                      dname, fname, type_display(ftype)));
                }
            }
            // DataPlain detection:
            // Bug 2 fix: for concrete (non-generic) Datatype fields, check the nested
            //   type's own is_data_plain flag.  If the nested type is DataPlain (no
            //   relative-pointer fields), embedding it by value does NOT make the outer
            //   type a DataNode.  Types not yet in datatypes_ are treated conservatively
            //   as DataNode (forward-reference or cross-package).
            // Bug 3 fix: arrays whose element type is a DataNode also mark the outer
            //   type as DataNode.
            // For generic Datatype fields (type_args non-empty) we stay conservative
            //   and always mark as DataNode (e.g. RelPtr<Node> contains zone offsets).
            auto marks_data_node = [&](TypeRef ft) -> bool {
                if (!ft) return false;
                // Strip Array wrapper (Bug 3 fix)
                while (TypeRef(ft).kind() == LogosType::Kind::Array) ft = TypeRef(ft).elem();
                TypeRef fv{ft};
                if (fv.kind() == LogosType::Kind::ZonedStruct) {
                    if (!fv.type_args().empty()) return true;  // generic → conservative
                    // #438: the field type's own identity.
                    const SemaStructInfo* nd = get_datatype_si(fv);
                    if (!nd) return true; // unknown → conservative
                    return !nd->is_data_plain;
                }
                return false;
            };
            if (marks_data_node(ftype))
                info.is_data_plain = false;
            info.fields.push_back({fname, ftype, fpub, false, std::move(dt_field_sweep_doc)});
            dt_field_sweep_doc.clear();
        }
    }
    const DefId dkey = intern_type(DefKind::Datatype, cur_package_, dname);
    info.def = dkey;   // #438
    datatypes_[dkey] = std::move(info);
    pop_type_params(datatypes_[dkey].type_params);
}

// ADR 0011 — collect a `schema S : code(expr)? { name: type = key, … }` item.
// A schema registers as a Struct (a typed VIEW) whose ONLY real field is the
// synthetic `m: *const WMap<Wu6,WAny>`. The user's declared fields are recorded
// in schema_fields/schema_keys and surfaced later via desugared get/set sugar.
void SemaChecker::collect_schema(TinyMapView node) {
    if (!node.has_key(la::NAME.code)) return;
    auto sname = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("schema {}", sname);

    SemaStructInfo info;
    info.is_schema = true;
    info.doc       = take_pending_doc();
    info.package   = cur_package_;
    info.module_id = cur_module_id_;
    info.vis = read_vis(node);

    // ADR 0011 generics — bind the schema's type params (`schema Box<T: WritField>`)
    // so a field type `val: T` resolves to a TypeVar (not "unknown type T"); popped
    // before registration. Mirrors collect_struct.
    info.type_params = read_type_params(node);
    push_type_params(info.type_params);

    // `code(expr)` clause → schema_type_code. The clause keyword is contextual
    // (a bare IDENT validated == "code" here — `code` stays a usable identifier).
    if (node.has_key(la::CODE_EXPR.code)) {
        auto clause = map_of(node.get(la::CODE_EXPR.code));
        if (clause.has_key(la::NAME.code)) {
            auto kw = std::string(str_of(clause.get(la::NAME.code)));
            if (kw != "code")
                error(std::format("schema '{}': unknown clause '{}(...)' (expected 'code')",
                                  sname, kw));
        }
        if (clause.has_key(la::VALUE.code)) {
            auto r = ctfe_eval_const(map_of(clause.get(la::VALUE.code)), holder_);
            if (!r) error(std::format("schema '{}' code(...): {}", sname, r.error().msg));
            else    info.schema_type_code = static_cast<uint64_t>(r.value().i);
        }
    }
    // Real struct fields (layout matches stdlib WSchemaH<'w>): m = the TOM,
    // borrowed for the view's region 'w (ADR 0065 W1: the view is `S<'w>` and
    // cannot outlive its Writ), z = arena allocator (for boxing wide values on
    // write; null for read-only views bound from an erased WAny). Together a
    // 16-byte fat view.
    info.lifetime_params = {std::string(kSchemaRegion)};
    {
        TypeRef wu6  = make_synth_struct("Wu6");
        TypeRef wany = make_synth_enum("WAny");
        TypeRef wmap = make_synth_generic_struct("WMap", {wu6, wany});
        // Visibility as WSchemaH's: `pub m`, `pub z`. A view is that struct retyped, and a
        // command is sent as `WAny::from(view.m)` from any package (ADR 0064). Private here
        // held only where the field read found the view's declaration by its bare name — a
        // generic instance (`OrderedMap__find<P>`) was never checked at all.
        info.fields.push_back({std::string_view{"m"}, make_ref(/*mut=*/false, wmap, std::string(kSchemaRegion)),
                               Visibility{true, {}}, /*is_variadic=*/false, {}});
        info.fields.push_back({std::string_view{"z"}, make_ptr(/*mut=*/true, prim(LogosType::Kind::U8)),
                               Visibility{true, {}}, /*is_variadic=*/false, {}});
    }

    // Declared sugar fields → schema_fields + parallel schema_keys (TOM keys 0..51).
    if (node.has_key(la::FIELDS)) {
        // ADR 0065 W2: an attribute item attaches to the next field (as a
        // struct field's does). `#[default(expr)]` is the only one a schema
        // field takes; `cfg`/`cfg_attr` still decide whether the field exists.
        auto raw = arr_of(node.get(la::FIELDS.code));
        std::vector<TinyMapView> pending;
        int64_t positional = 0;
        for (uint64_t i = 0; i < raw.size(); ++i) {
            auto av = raw.get(i);
            if (av.is_null() || !av.is_pointer()) continue;
            auto fnode = map_of(av);
            if (code_of(fnode) == la::ANNOTATION) { pending.push_back(fnode); continue; }
            if (code_of(fnode) != la::SCHEMA_FIELD_DEF) { pending.clear(); continue; }
            const bool drop = !pending.empty() && cfg_attrs_drop_item(pending);
            std::optional<TinyMapView> dflt_node;
            bool retired = false;
            for (auto& a : pending) {
                auto an = str_of(a.get(la::NAME.code));
                if (an == "retired" && !a.has_key(la::VALUE.code)) {
                    retired = true;
                } else if (an == "default" && a.has_key(la::VALUE.code)) {
                    if (dflt_node)
                        error(std::format("schema '{}': a field has more than one #[default]", sname));
                    dflt_node = map_of(a.get(la::VALUE.code));
                } else if (an != "cfg" && an != "cfg_attr") {
                    error(std::format("schema '{}': unknown attribute '#[{}]' on a field "
                                      "(a schema field takes #[default(expr)] or #[retired])", sname, an));
                }
            }
            pending.clear();
            if (drop) continue;
            std::string_view fname =
                fnode.has_key(la::NAME) ? str_of(fnode.get(la::NAME.code)) : std::string_view{};
            TypeRef ftype;
            {
                ItemSignatureGuard sig_guard(in_item_signature_);
                ftype = resolve_type(map_of(fnode.get(la::TYPE.code)));
            }
            int64_t key = positional;
            if (fnode.has_key(la::VALUE.code)) {
                auto r = ctfe_eval_const(map_of(fnode.get(la::VALUE.code)), holder_);
                if (!r) error(std::format("schema '{}' field '{}' key: {}",
                                          sname, std::string(fname), r.error().msg));
                else    key = r.value().i;
            }
            if (key < 0 || key > 51)
                error(std::format("schema '{}' field '{}': key {} out of TOM range 0..51",
                                  sname, std::string(fname), key));
            uint8_t k8 = static_cast<uint8_t>(key < 0 ? 0 : (key > 51 ? 51 : key));
            for (uint8_t prev : info.schema_keys)
                if (prev == k8)
                    error(std::format("schema '{}' field '{}': duplicate key {}",
                                      sname, std::string(fname), static_cast<int>(k8)));
            if (retired && dflt_node)
                error(std::format("schema '{}' field '{}': a #[retired] field takes no #[default] "
                                  "(it is never read)", sname, std::string(fname)));
            std::string dflt;
            if (dflt_node && !retired) {
                auto r = ctfe_eval_const(*dflt_node, holder_);
                if (!r)
                    error(std::format("schema '{}' field '{}' #[default]: {}",
                                      sname, std::string(fname), r.error().msg));
                else if (dflt = encode_schema_default(r.value(), ftype); dflt.empty())
                    error(std::format("schema '{}' field '{}': #[default] is not a constant of "
                                      "type '{}'{}", sname, std::string(fname), type_display(ftype),
                                      TypeRef(ftype).kind() == LogosType::Kind::Enum &&
                                              TypeRef(ftype).enum_name() == "Option"
                                          ? " (an Option field's absence is None)" : ""));
            }
            const Visibility fpub = read_vis(fnode);
            info.schema_fields.push_back({fname, ftype, fpub, /*is_variadic=*/false, {}});
            info.schema_keys.push_back(k8);
            info.schema_defaults.push_back(std::move(dflt));
            info.schema_retired.push_back(retired ? 1 : 0);
            positional = key + 1;
        }
    }

    pop_type_params(info.type_params);
    {   const DefId sid = intern_type(DefKind::Struct, cur_package_, sname);   // #438
        info.def = sid;
        structs_[sid] = std::move(info);
    }
}

// ADR 0011 — collect a `schema enum E : category(expr)? { V(S), … }` item.
// Registers a Struct-shaped union view (single synthetic `m` field) flagged
// is_schema_enum, with each variant mapping a name → concrete schema view type.
void SemaChecker::collect_schema_enum(TinyMapView node) {
    if (!node.has_key(la::NAME.code)) return;
    auto sname = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("schema enum {}", sname);

    SemaStructInfo info;
    info.is_schema      = true;
    info.is_schema_enum = true;
    info.doc       = take_pending_doc();
    info.package   = cur_package_;
    info.module_id = cur_module_id_;
    info.vis = read_vis(node);

    // ADR 0011 generics — bind type params so variant types `A(Wrap<T>)` resolve T.
    info.type_params = read_type_params(node);
    push_type_params(info.type_params);

    // Optional `category(expr)` clause (contextual keyword == "category").
    if (node.has_key(la::CODE_EXPR.code)) {
        auto clause = map_of(node.get(la::CODE_EXPR.code));
        if (clause.has_key(la::NAME.code)) {
            auto kw = std::string(str_of(clause.get(la::NAME.code)));
            if (kw != "category")
                error(std::format("schema enum '{}': unknown clause '{}(...)' (expected 'category')",
                                  sname, kw));
        }
        if (clause.has_key(la::VALUE.code)) {
            auto r = ctfe_eval_const(map_of(clause.get(la::VALUE.code)), holder_);
            if (!r) error(std::format("schema enum '{}' category(...): {}", sname, r.error().msg));
            else    info.schema_type_code = static_cast<uint64_t>(r.value().i);
        }
    }

    // Real fields {m, z} — same layout and region as a schema view (ADR 0065 W1).
    info.lifetime_params = {std::string(kSchemaRegion)};
    info.fields.push_back({std::string_view{"m"},
        make_ref(false, make_synth_generic_struct("WMap", {make_synth_struct("Wu6"),
                                                     make_synth_enum("WAny")}),
                 std::string(kSchemaRegion)),
        Visibility{true, {}}, false, {}});   // pub, as WSchemaH's (see the schema view above)
    info.fields.push_back({std::string_view{"z"}, make_ptr(true, prim(LogosType::Kind::U8)),
        Visibility{true, {}}, false, {}});

    // Variants: each VARIANT_DEF { NAME, TYPE=concrete schema }.
    if (node.has_key(la::FIELDS)) {
        auto vs = arr_of(node.get(la::FIELDS.code));
        for (uint64_t i = 0; i < vs.size(); ++i) {
            auto v = map_of(vs.get(i));
            if (code_of(v) != la::VARIANT_DEF) continue;
            std::string vname = v.has_key(la::NAME) ? std::string(str_of(v.get(la::NAME.code))) : std::string{};
            TypeRef vty;
            {
                ItemSignatureGuard sig_guard(in_item_signature_);
                vty = resolve_type(map_of(v.get(la::TYPE.code)));
            }
            info.schema_variants.emplace_back(std::move(vname), vty);
        }
    }

    pop_type_params(info.type_params);
    {   const DefId sid = intern_type(DefKind::Struct, cur_package_, sname);   // #438
        info.def = sid;
        structs_[sid] = std::move(info);
    }
}

void SemaChecker::collect_struct(TinyMapView node) {
    // Struct specialisations don't go into structs_ — they're lowered directly.
    if (is_specialization_struct(node)) return;
    auto sname = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("struct {}", sname);
    SemaStructInfo info;
    info.doc = take_pending_doc();
    info.type_params = read_type_params(node);
    info.lifetime_params = read_lifetime_params(node);
    info.lifetime_outlives = read_lifetime_outlives(node);
    {
        auto where_outlives = read_lifetime_outlives_from(node, la::WHERE.code);
        for (auto& p : where_outlives) info.lifetime_outlives.push_back(std::move(p));
    }
    info.package = cur_package_;
    info.module_id = cur_module_id_;
    info.vis = read_vis(node);
    push_type_params(info.type_params);
    // Generic tuple-struct (`struct W<T>(T);`) grammar uses `$...` to
    // collect tuple_field results into FIELDS; the same `$...` collector
    // also folds in the rule-call result of `type_param_list?` (peg_gen
    // rcap_var_ has no opt-out for named slots). Filter: real fields are
    // FIELD_DEF nodes; anything else (notably the type_param_list map
    // emitting `{ITEMS: ...}`) is dropped here. TODO: peg_gen-side fix
    // would let an action mark $N positions as "exclude from $..." and
    // remove this workaround.
    auto is_field_def = [&](TinyMapView fnode) {
        return code_of(fnode) == la::FIELD_DEF;
    };
    // B-ts-01: detect tuple-struct shape — first FIELD_DEF has no NAME slot.
    if (node.has_key(la::FIELDS)) {
        auto fs0 = arr_of(node.get(la::FIELDS.code));
        for (uint64_t i = 0; i < fs0.size(); ++i) {
            auto f0 = map_of(fs0.get(i));
            if (!is_field_def(f0)) continue;
            if (!f0.has_key(la::NAME)) info.is_tuple_struct = true;
            break;
        }
    }
    // Phase A.2: leftover doc-comment after the FIELDS loop carries over
    // into the methods iteration (greedy `field_def_or_doc*` matcher eats
    // a doc that visually preceded the first method).
    std::string field_sweep_doc;
    if (node.has_key(la::FIELDS)) {
        auto fields = cfg_live_entries_(arr_of(node.get(la::FIELDS.code)));
        // Phase 1B-13: identify the LAST real FIELD_DEF (custom-DST support
        // permits an unsized type only at this position).
        uint64_t last_field_idx = UINT64_MAX;
        for (uint64_t i = 0; i < fields.size(); ++i) {
            auto fnode = fields[i];
            if (is_field_def(fnode)) last_field_idx = i;
        }
        uint64_t synth_idx = 0;
        for (uint64_t i = 0; i < fields.size(); ++i) {
            auto fnode = fields[i];
            if (try_append_doc(field_sweep_doc, fnode)) continue;
            if (!is_field_def(fnode)) continue;
            const uint64_t i_for_synth = synth_idx++;
            // B-ts-01: tuple-struct fields have no NAME slot; synthesise
            // "0", "1", … so member access (`foo.0`) and pattern shape
            // (`Foo(a, b)`) reuse the named-field machinery uniformly.
            std::string_view fname;
            if (fnode.has_key(la::NAME)) {
                fname = str_of(fnode.get(la::NAME.code));
            }
            // B-ts-01: tuple-struct fields carry no NAME slot; the
            // synth digit name ("0", "1", …) is interned via the
            // class-level pool below so the string_view stays valid
            // for the SemaFieldInfo's lifetime.
            if (fname.empty())
                fname = intern_synth_field_name(i_for_synth);
            // Phase 1B-13: at the LAST field position, allow `[T]` (custom
            // DST with slice tail). Narrower than generic unsized_ok_:
            // only flips for UNSIZED_SLICE_TYPE node specifically, so
            // existing DYN_TYPE field semantics (legacy TraitObject form)
            // stay unchanged. Bare `dyn Trait` as DST tail would need
            // separate handling.
            auto ftype_node = map_of(fnode.get(la::TYPE.code));
            bool is_slice_tail = (i == last_field_idx) &&
                                  code_of(ftype_node) == la::UNSIZED_SLICE_TYPE;
            bool was_ok = unsized_ok_;
            if (is_slice_tail) unsized_ok_ = true;
            TypeRef ftype;
            {
                // E0121: struct/union field types are item signatures —
                // `_` rejected here (pre-fix it leaked to a late mlir-gen
                // "unknown field type" failure).
                ItemSignatureGuard sig_guard(in_item_signature_);
                ftype = resolve_type(ftype_node);
                if (ftype)
                    check_written_type_wf(ftype, std::format("field '{}' of struct {}", fname, sname),
                                          info.lifetime_outlives, /*decl_site=*/true);
            }
            unsized_ok_ = was_ok;
            // Only the LAST field may be unsized (Rust's DST tail): `struct S { f0: str, id: i64 }`
            // is E0277 at the field (it was accepted and failed at each use).
            if (i != last_field_idx && ftype && (bare_unsized_slice_value(ftype) ||
                                                 TypeRef(ftype).kind() == LogosType::Kind::UnsizedDyn))
                error(std::format("the size for values of type `{}` cannot be known at compilation time (E0277): "
                                  "field '{}' of struct {} — only the last field of a struct may be unsized",
                                  type_display(ftype), fname, sname));
            const Visibility fpub = read_vis(fnode);
            bool fvar = false;
            if (fnode.has_key(la::IS_VARIADIC)) {
                AnyVal av = fnode.get(la::IS_VARIADIC.code);
                fvar = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
            }
            info.fields.push_back({fname, ftype, fpub, fvar, std::move(field_sweep_doc)});
            field_sweep_doc.clear();
        }
    }
    const DefId skey = intern_type(DefKind::Struct, cur_package_, sname);
    info.def = skey;   // #438
    if (!cur_from_binary_) decl_pos_[skey] = {file_, get_line(node)};
    structs_[skey] = std::move(info);
    // Methods declared inline in the struct body (grammar: `method_def_or_doc*`)
    // are collected exactly like impl methods — so they need the same `Self`
    // binding the impl path establishes (collect_impl, above). Without it,
    // `-> Self` return types fail with "unknown type 'Self'" and the
    // `&self`/`self` receiver shorthand fails with "receiver is not a struct".
    bool had_self = current_type_params_.count("Self") > 0;
    TypeRef saved_self = had_self ? current_type_params_["Self"] : nullptr;
    std::vector<TypeParam> saved_impl_tps = impl_type_params_;
    {
        const auto& sinfo = structs_[skey];
        TypeRef self_type;
        if (!sinfo.type_params.empty()) {
            std::vector<TypeRef> tv_args;
            for (auto& tp : sinfo.type_params)
                tv_args.push_back(make_typevar(tp.name));
            std::vector<std::string> lt_args = sinfo.lifetime_params;
            self_type = make_generic_struct(sname, std::move(tv_args),
                                            std::move(lt_args), cur_package_);
            // collect_fn keys genericity on impl_type_params_ (it combines them
            // into the method's type_params) and routes generic methods to
            // generic_funcs_ — so the static-call resolver substitutes the
            // struct's params at `Pair::<i32,i32>::make()`. Mirror collect_impl.
            impl_type_params_ = sinfo.type_params;
        } else {
            self_type = make_struct_type(sname, cur_package_);
        }
        current_type_params_["Self"] = self_type;
    }
    // Methods must be collected with the struct's type params in scope.
    if (node.has_key(la::ITEMS)) {
        auto methods = arr_of(node.get(la::ITEMS.code));
        // Phase A.2: carry any doc that the greedy FIELDS matcher ate from
        // immediately before the first method. collect_fn consumes pending_doc_
        // at its top.
        pending_doc_ = std::move(field_sweep_doc);
        for (uint64_t m = 0; m < methods.size(); ++m) {
            auto method = map_of(methods.get(m));
            if (try_append_doc(pending_doc_, method)) continue;
            int32_t mc = code_of(method);
            // ADR 0030 S9b: a non-generic struct's methods register under the
            // encoder the lookups use (impl_method_base_'s rule).
            if (mc == la::FN || mc == la::STATIC_FN)
                collect_fn(method, structs_[skey].type_params.empty()
                                       ? concrete_struct_name(make_struct_type(sname, cur_package_)) : sname);
        }
    }
    if (had_self) current_type_params_["Self"] = saved_self;
    else current_type_params_.erase("Self");
    impl_type_params_ = std::move(saved_impl_tps);
    pop_type_params(structs_[skey].type_params);
}

TypeRef SemaChecker::try_resolve_as_known_type(std::string_view name) {
    // Type-params bound in current scope (generic-const instantiation, generic
    // fn body, generic struct method) win over global lookups. Ensures that
    // `<type:K>` inside `pub const PMap<K, V>: WritStatic = @{...}` resolves
    // to the substituted concrete type at each use site.
    {
        auto it = current_type_params_.find(std::string(name));
        if (it != current_type_params_.end() && it->second) return it->second;
    }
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
    auto ait = alias_find(name);
    // Non-generic aliases only: generic aliases are resolved at use sites in resolve_type.
    if (ait != type_aliases_.end() && ait->second.type_params.empty())
        return ait->second.type;
    {
        auto [spkg, ssi] = find_struct_by_name(name);
        if (ssi) return make_struct_type(name, spkg);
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

bool SemaChecker::is_known_type_name(std::string_view name) const {
    static constexpr const char* prims[] = {
        "i32","i64","f64","f32","bool","u8","i8","u32","u64","void",
        "i16","u16","i56","u56","i128","u128",nullptr
    };
    for (int i = 0; prims[i]; ++i) if (prims[i] == name) return true;
    if (current_type_params_.count(std::string(name))) return true;
    // is_known_type_name is const — do direct map lookups with qualified key first.
    auto ukey = std::string(name);
    auto has_in = [&](const auto& map) -> bool {
        // #438: this file's scope — own package, its imports, then the root's.
        if (!cur_package_.empty() && map.count(type_id(cur_package_, ukey))) return true;
        for (auto& pkg : cur_imports_.wildcard_packages)
            if (map.count(type_id(pkg, ukey))) return true;
        return map.count(type_id({}, ukey)) != 0;
    };
    if (has_in(structs_) || has_in(datatypes_) || has_in(enums_)) return true;
    // Type aliases: check unqualified (its owner visible), current package, and imports
    if (auto bit = type_aliases_.find(ukey);
        bit != type_aliases_.end() && alias_owner_visible_(bit->second.package)) return true;
    if (!cur_package_.empty() && type_aliases_.count(sema_key(cur_package_, ukey))) return true;
    for (auto& pkg : cur_imports_.wildcard_packages)
        if (type_aliases_.count(sema_key(pkg, ukey))) return true;
    return false;
}

// Walk a type AST node, registering any unresolved IDENT as a TypeVar in

void SemaChecker::extract_typevars_from_type_node(TinyMapView node,
                                         std::vector<TypeParam>& out_tvars) {
    int32_t tc = code_of(node);
    if (tc == la::PTR_TYPE || tc == la::REF_TYPE || tc == la::MUT_REF_TYPE) {
        if (node.has_key(la::POINTEE))
            extract_typevars_from_type_node(
                map_of(node.get(la::POINTEE.code)), out_tvars);
    } else if (tc == la::ARR_TYPE || tc == la::SLICE_TYPE ||
               tc == la::UNSIZED_SLICE_TYPE) {
        if (node.has_key(la::TYPE))
            extract_typevars_from_type_node(
                map_of(node.get(la::TYPE.code)), out_tvars);
    } else if (tc == la::TYPE_REF) {
        auto name = str_of(node.get(la::NAME.code));
        if (!is_known_type_name(name) &&
            !current_type_params_.count(std::string(name))) {
            current_type_params_[std::string(name)] = make_typevar(name);
            out_tvars.push_back({std::string(name), {}, false, false, nullptr, nullptr, {}});
        }
    }
}

// Return true when ANY element of the type_param_list is a concrete type

bool SemaChecker::is_specialization_fn(TinyMapView node) {
    if (!node.has_key(la::TYPE_PARAMS)) return false;
    AnyVal tpav = node.get(la::TYPE_PARAMS.code);
    if (tpav.is_null()) return false;
    auto tplist = map_of(tpav);
    if (!tplist.has_key(la::ITEMS)) return false;
    auto items = arr_of(tplist.get(la::ITEMS.code));
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto n = map_of(items.get(i));
        int32_t c = code_of(n);
        if (c == la::PTR_TYPE || c == la::ARR_TYPE ||
            c == la::SLICE_TYPE || c == la::UNSIZED_SLICE_TYPE)
            return true;  // structured pattern → specialisation ([E] included:
                          // the Sized-partition spec — slices select e.g. the
                          // VLE family of a packed array)
        if (c == la::TYPE_PARAM && !n.has_key(la::ITEMS)) {
            auto name = str_of(n.get(la::NAME.code));
            if (dm_tparam_alias_.count(std::string(name))) continue;   // a default's own, renamed apart
            if (try_resolve_as_known_type(name))
                return true;  // concrete type name → specialisation
            // Pass-0: try_resolve may miss a concrete type whose defining
            // module hasn't been registered yet; the pre-scanned name set
            // makes the classification order-independent.
            if (pass0_decl_names_ && pass0_decl_names_->count(std::string(name)))
                return true;
        }
    }
    return false;
}


bool SemaChecker::is_specialization_struct(TinyMapView node) {
    // §8 fix (Iterator.chain/zip false-spec): the pass0_decl_names_ probe
    // (see is_specialization_fn) misclassifies a GENERIC struct decl
    // whose bare type-param NAME happens to match a user struct in
    // another module. Example: `pub struct ChainIter<A, B, T>` in
    // iter.logos collides with a test file's `struct A` / `struct B`,
    // so ChainIter is flagged as a spec and never registered in
    // structs_ — every later `ChainIter<…>` reference then errors
    // "unknown generic type 'ChainIter'".
    //
    // For a STRUCT decl, a real specialisation by construction matches
    // an EXISTING base of the same name. So gate the pass0 probe on
    // "a struct with this name is already registered" — for `Map<Bitmap,V>`
    // the base `Map<K,V>` is registered first (same module, ordered),
    // and the spec probe falls through normally. For `ChainIter<A,B,T>`
    // no prior `ChainIter` exists → returns false → registered as a
    // fresh generic decl.
    if (!node.has_key(la::TYPE_PARAMS)) return false;
    AnyVal tpav = node.get(la::TYPE_PARAMS.code);
    if (tpav.is_null()) return false;
    auto tplist = map_of(tpav);
    if (!tplist.has_key(la::ITEMS)) return false;
    auto items = arr_of(tplist.get(la::ITEMS.code));
    // Gate: structs/datatypes/enums with this name already registered?
    bool base_exists = false;
    bool base_is_schema = false;
    if (node.has_key(la::NAME.code)) {
        auto sname = std::string(str_of(node.get(la::NAME.code)));
        DefId key_in_pkg = type_id(cur_package_, sname);
        auto sit2 = structs_.find(key_in_pkg);
        auto dit2 = datatypes_.find(key_in_pkg);
        base_exists = sit2 != structs_.end() || dit2 != datatypes_.end();
        // A generic SCHEMA materializes same-named struct decls via metaprog;
        // those are the schema's backing, not specializations of it.
        if (sit2 != structs_.end() && sit2->second.is_schema) base_is_schema = true;
        if (dit2 != datatypes_.end() && dit2->second.is_schema) base_is_schema = true;
    }
    // The FIRST declaration of a name is never a specialisation of itself (the
    // probe runs again when the decl is lowered, when `structs_` already holds it).
    bool is_first_decl_all = false;
    if (node.has_key(la::NAME.code)) {
        auto sname0 = std::string(str_of(node.get(la::NAME.code)));
        auto fit0 = first_struct_decl_.find(sema_key(cur_package_, sname0));
        is_first_decl_all = fit0 != first_struct_decl_.end() && fit0->second.ptr() == node.ptr();
    }
    for (uint64_t i = 0; i < items.size(); ++i) {
        auto n = map_of(items.get(i));
        int32_t c = code_of(n);
        if (c == la::PTR_TYPE || c == la::ARR_TYPE ||
            c == la::SLICE_TYPE || c == la::UNSIZED_SLICE_TYPE)
            return true;  // structured pattern → specialisation ([E] included:
                          // the Sized-partition spec — slices select e.g. the
                          // VLE family of a packed array)
        if (c == la::TYPE_PARAM && !n.has_key(la::ITEMS)) {
            auto name = str_of(n.get(la::NAME.code));
            // A PRIMITIVE (or alias) name → specialisation. A user struct /
            // enum / datatype name only when a generic base exists (below): a
            // fresh `struct W<T>` next to a `struct T` is an ordinary generic.
            if (TypeRef kt = try_resolve_as_known_type(name)) {
                const auto kk = TypeRef(kt).kind();
                const bool user_type = kk == LogosType::Kind::Struct ||
                                       kk == LogosType::Kind::ZonedStruct ||
                                       kk == LogosType::Kind::Enum;
                if (!user_type || (base_exists && !is_first_decl_all)) return true;
            }
            if (base_exists && !is_first_decl_all && pass0_decl_names_
                && pass0_decl_names_->count(std::string(name)))
                return true;  // user-type name AND base exists → spec
        }
        bool is_first_decl = false;
        if (node.has_key(la::NAME.code)) {
            auto sname2 = std::string(str_of(node.get(la::NAME.code)));
            auto key2 = sema_key(cur_package_, sname2);
            auto fit2 = first_struct_decl_.find(key2);
            if (fit2 != first_struct_decl_.end() && fit2->second.ptr() == node.ptr()) is_first_decl = true;
        }
        if (c == la::TYPE_PARAM && n.has_key(la::ITEMS) && base_exists &&
            !base_is_schema && !is_first_decl) {
            // Bound-discriminated spec: a SECOND same-name decl whose param
            // carries real trait bounds (`struct PkdArray<T: Copy + Fst>`
            // after `struct PkdArray<T: ?Sized>`) specializes by the
            // PROPERTIES of T — the C++ `is_fse<T>` predicate as a bound
            // set. `?Trait` relaxed markers don't count (the base decl
            // itself may say `?Sized`).
            auto bitems = arr_of(n.get(la::ITEMS.code));
            for (uint64_t b = 0; b < bitems.size(); ++b) {
                auto bn = map_of(bitems.get(b));
                if (code_of(bn) != la::TRAIT_BOUND) continue;
                AnyVal rv = bn.get(la::RELAXED.code);
                bool relaxed = !rv.is_null() && rv.is_value() &&
                               rv.as_value<uint8_t>() != 0;
                if (!relaxed) return true;
            }
        }
    }
    return false;
}

// Stage E direct-build: like lower_struct_def but for specialization defs.
// Builds the spec's struct mirror STRAIGHT into the program WritCtr via
// DeclBuilder (no Draft) and returns a DeclBuilder the caller finalizes
// (doc/flags/type_code) and pushes into prog.struct_specializations.
DeclBuilder SemaChecker::lower_spec_struct(TinyMapView node) {
    namespace stk = lir_schema::struct_keys;
    auto sname = std::string(str_of(node.get(la::NAME.code)));
    ctx_ = std::format("struct {} (specialization)", sname);

    DeclBuilder sd(*cur_prog_, lir_schema::decl::Code::Struct, /*cap=*/40);
    sd.str_always(stk::NAME, sname);
    sd.str(stk::PKG, cur_package_);
    sd.flag(stk::IS_SPECIALIZATION, true);
    if (cur_from_binary_) sd.flag(stk::FROM_BINARY_MODULE, true);

    // Parse spec type-param list: populate spec_patterns and TypeVar scope.
    std::vector<TypeParam> pattern_tvars;
    std::vector<TypeRef>   spec_patterns;
    if (node.has_key(la::TYPE_PARAMS)) {
        AnyVal tpav = node.get(la::TYPE_PARAMS.code);
        if (!tpav.is_null()) {
            auto tplist = map_of(tpav);
            if (tplist.has_key(la::ITEMS)) {
                auto tpitems = arr_of(tplist.get(la::ITEMS.code));
                for (uint64_t i = 0; i < tpitems.size(); ++i) {
                    auto tpnode = map_of(tpitems.get(i));
                    int32_t tc  = code_of(tpnode);
                    if (tc == la::LIFETIME_PARAM) continue;  // skip — deferred to borrow checker
                    if (tc == la::PTR_TYPE || tc == la::ARR_TYPE ||
                        tc == la::SLICE_TYPE || tc == la::UNSIZED_SLICE_TYPE) {
                        extract_typevars_from_type_node(tpnode, pattern_tvars);
                        bool was_uok = unsized_ok_;
                        unsized_ok_ = true;   // [E] pattern = ?Sized position
                        spec_patterns.push_back(resolve_type(tpnode));
                        unsized_ok_ = was_uok;
                    } else if (tc == la::TYPE_PARAM) {
                        auto name = str_of(tpnode.get(la::NAME.code));
                        if (tpnode.has_key(la::ITEMS)) {
                            // TypeVar with bounds — stays TypeVar in pattern.
                            current_type_params_[std::string(name)] = make_typevar(name);
                            TypeParam tp; tp.name = std::string(name);
                            pattern_tvars.push_back(std::move(tp));
                            spec_patterns.push_back(make_typevar(name));
                        } else {
                            auto known = try_resolve_as_known_type(name);
                            if (known) {
                                spec_patterns.push_back(known);
                            } else {
                                current_type_params_[std::string(name)] = make_typevar(name);
                                pattern_tvars.push_back({std::string(name), {}, false, false, nullptr, nullptr, {}});
                                spec_patterns.push_back(make_typevar(name));
                            }
                        }
                    }
                }
            }
        }
    }
    if (!spec_patterns.empty()) {
        auto pa = sd.array(stk::SPEC_PATTERNS);
        for (auto t : spec_patterns) pa.push_type(t);
    }
    // Bound-discriminated specs: persist the pattern vars' bounds so mono's
    // find_best_struct_spec (and the Stage E impl→spec matcher) can gate
    // selection on bound satisfaction.
    {
        auto tps_full = read_spec_pattern_bounds(node);
        bool any_bounds = false;
        for (auto& tp : tps_full) if (!tp.bounds.empty()) { any_bounds = true; break; }
        if (any_bounds) {
            auto ta2 = sd.array(stk::TYPE_PARAMS);
            for (auto& tp : tps_full) ta2.push_fn_tparam(tp);
        }
    }

    // Lower fields (TypeVars from patterns now in scope). The grammar's
    // `field_def_or_doc*` interleaves `///` DOC nodes with real FIELD_DEFs — skip
    // the docs (accumulating them as F_DOC) and any other stray node, exactly as
    // the sema-info spec path does (collect_struct_spec). Without the guard a
    // field `///` reaches resolve_type as a null TYPE → "unexpected type node
    // code -1" during specialization lowering.
    if (node.has_key(la::FIELDS)) {
        auto fields = cfg_live_entries_(arr_of(node.get(la::FIELDS.code)));
        if (fields.size() > 0) {
            auto fa = sd.array(stk::FIELDS);
            std::string field_doc;
            uint64_t last_fdef = 0;
            for (uint64_t i = 0; i < fields.size(); ++i)
                if (code_of(fields[i]) == la::FIELD_DEF) last_fdef = i;
            for (uint64_t i = 0; i < fields.size(); ++i) {
                auto fnode = fields[i];
                if (try_append_doc(field_doc, fnode)) continue;
                if (code_of(fnode) != la::FIELD_DEF) continue;
                auto fname = str_of(fnode.get(la::NAME.code));
                // Last field may be a `[T]` slice tail (custom DST) —
                // Phase 1B-13 parity with lower_struct_def.
                auto ftype_node = map_of(fnode.get(la::TYPE.code));
                bool is_slice_tail = (i == last_fdef) &&
                                     code_of(ftype_node) == la::UNSIZED_SLICE_TYPE;
                bool was_ok2 = unsized_ok_;
                if (is_slice_tail) unsized_ok_ = true;
                auto ftype = resolve_type(ftype_node);
                unsized_ok_ = was_ok2;
                Visibility fvis = read_vis(fnode);
                lir::LField fld{std::string(fname), ftype, false, std::move(field_doc), !fvis.is_public, fvis.scope};
                fa.push_field(fld);
                field_doc.clear();
            }
        }
    }

    // METHODS array ALWAYS created (even empty) so in-place appends work later.
    auto ma = sd.array(stk::METHODS);
    if (node.has_key(la::ITEMS)) {
        auto methods = arr_of(node.get(la::ITEMS.code));
        for (uint64_t m = 0; m < methods.size(); ++m) {
            auto method = map_of(methods.get(m));
            if (code_of(method) == la::FN) {
                auto mfn = lower_fn(method, sname);
                ma.push_ref(mfn.view<lir_view::FunctionView>().self.addr());
            }
        }
    }

    // Clean up pattern TypeVars.
    for (auto& tp : pattern_tvars)
        current_type_params_.erase(tp.name);

    return sd;
}

// ── lower_spec_fn ─────────────────────────────────────────────
// Like lower_fn but for specialisation definitions.
// Populates spec_patterns and routes the result to prog.specialisations.

DeclBuilder SemaChecker::lower_spec_fn(TinyMapView node) {
    namespace dk = lir_schema::decl_keys;
    auto raw_name = str_of(node.get(la::NAME.code));
    ctx_ = std::format("fn {} (specialization)", raw_name);
    node_line_ = get_line(node);
    node_span_ = get_span(node);

    // Direct-build the Func decl mirror STRAIGHT into the program WritCtr.
    DeclBuilder fn(*cur_prog_, lir_schema::decl::Code::Func, /*cap=*/40);
    fn.str_always(dk::NAME, std::string(raw_name));
    fn.str(dk::DOC, take_pending_doc());
    fn.flag(dk::IS_SPECIALIZATION, true);
    if (cur_from_binary_) fn.flag(dk::FROM_BINARY_MODULE, true);
    if (cur_from_lazy_)   fn.flag(dk::FROM_LAZY_MODULE, true);

    // Parse spec type-param list: populate spec_patterns and scope TypeVars.
    std::vector<TypeParam> pattern_tvars;
    std::vector<TypeRef> spec_patterns;
    if (node.has_key(la::TYPE_PARAMS)) {
        AnyVal tpav = node.get(la::TYPE_PARAMS.code);
        if (!tpav.is_null()) {
            auto tplist = map_of(tpav);
            if (tplist.has_key(la::ITEMS)) {
                auto tpitems = arr_of(tplist.get(la::ITEMS.code));
                for (uint64_t i = 0; i < tpitems.size(); ++i) {
                    auto tpnode = map_of(tpitems.get(i));
                    int32_t tc  = code_of(tpnode);

                    if (tc == la::LIFETIME_PARAM) continue;  // skip — deferred to borrow checker
                    if (tc == la::PTR_TYPE || tc == la::ARR_TYPE ||
                        tc == la::SLICE_TYPE || tc == la::UNSIZED_SLICE_TYPE) {
                        // Structured pattern: extract TypeVars then resolve.
                        extract_typevars_from_type_node(tpnode, pattern_tvars);
                        bool was_uok = unsized_ok_;
                        unsized_ok_ = true;   // [E] pattern = ?Sized position
                        spec_patterns.push_back(resolve_type(tpnode));
                        unsized_ok_ = was_uok;

                    } else if (tc == la::TYPE_PARAM) {
                        auto name = str_of(tpnode.get(la::NAME.code));
                        if (tpnode.has_key(la::ITEMS)) {
                            // TypeVar with bounds — still a TypeVar in patterns.
                            current_type_params_[std::string(name)] =
                                make_typevar(name);
                            TypeParam tp; tp.name = std::string(name);
                            // Read bounds for completeness.
                            auto bounds = arr_of(tpnode.get(la::ITEMS.code));
                            for (uint64_t b = 0; b < bounds.size(); ++b) {
                                auto bn = map_of(bounds.get(b));
                                if (code_of(bn) == la::TRAIT_BOUND)
                                    tp.bounds.push_back(
                                        {trait_slot_name_(bn), {}, {}, {}, {}, {}});
                            }
                            pattern_tvars.push_back(std::move(tp));
                            spec_patterns.push_back(make_typevar(name));
                        } else {
                            // Plain IDENT: known type → concrete; else → TypeVar.
                            auto known = try_resolve_as_known_type(name);
                            if (known) {
                                spec_patterns.push_back(known);
                            } else {
                                current_type_params_[std::string(name)] =
                                    make_typevar(name);
                                pattern_tvars.push_back({std::string(name), {}, false, false, nullptr, nullptr, {}});
                                spec_patterns.push_back(make_typevar(name));
                            }
                        }
                    }
                }
            }
        }
    }
    if (!spec_patterns.empty()) {
        auto a = fn.array(dk::SPEC_PATTERNS);
        for (auto& t : spec_patterns) a.push_type(t);
    }

    // Resolve params and return type (TypeVars from patterns are now in scope).
    TypeRef ret_type = node.has_key(la::RET_TYPE)
        ? resolve_type(map_of(node.get(la::RET_TYPE.code)))
        : void_t();
    ret_type_ = ret_type;
    fn.type(dk::RET_TYPE, ret_type);

    scope_.clear();
    push_scope();

    std::vector<lir::LParam> params;
    if (node.has_key(la::PARAMS)) {
        auto params_av = node.get(la::PARAMS.code);
        if (params_av.is_pointer()) {
            auto params_node = map_of(params_av);
            if (params_node.has_key(la::ITEMS)) {
                auto arr = arr_of(params_node.get(la::ITEMS.code));
                for (uint64_t i = 0; i < arr.size(); ++i) {
                    auto p = map_of(arr.get(i));
                    if (code_of(p) != la::PARAM) continue;
                    auto pname = str_of(p.get(la::NAME.code));
                    TypeRef ptype;
                    if (p.has_key(la::IS_REF)) {
                        auto sit = current_type_params_.find("Self");
                        auto self_t = sit != current_type_params_.end() ? sit->second : error_t();
                        bool is_mut = !p.get(la::IS_MUT.code).is_null();
                        ptype = make_ref(is_mut, self_t);
                    } else {
                        ptype = resolve_type(map_of(p.get(la::TYPE.code)));
                    }
                    define(pname, ptype);
                    params.push_back({std::string(pname), ptype});
                }
            }
        }
    }
    if (!params.empty()) {
        auto a = fn.array(dk::PARAMS);
        for (auto& p : params) a.push_param(p);
    }

    if (node.has_key(la::BODY)) {
        auto body_node = hir_body_(node.get(la::BODY.code), /*fragment=*/false);   // ADR 0030: the core form
        // B-fn-06: TAIL_EXPR acts as implicit return inside fn-body lowering
        // and the reachability check.
        bool saved_tail = tail_as_return_;
        const bool saved_tail_dt = std::exchange(discard_tail_, false);
        tail_as_return_ = true;
        if (ret_type && TypeRef(ret_type).kind() != LogosType::Kind::Void)
            collect_tail_matches_(body_node);   // as lower_fn (ADR 0030 S2)
        fn.block(dk::BODY, lower_block(body_node));
        if (ret_type && TypeRef(ret_type).kind() != LogosType::Kind::Void &&
            TypeRef(ret_type).kind() != LogosType::Kind::Error &&
            !block_always_returns(body_node)) {
            error("not all paths return a value");
        }
        tail_as_return_ = saved_tail;
        discard_tail_ = saved_tail_dt;
    }

    pop_scope();

    // Remove pattern TypeVars from scope.
    for (auto& tp : pattern_tvars)
        current_type_params_.erase(tp.name);

    return fn;
}

// A bare parameter name takes the implied `Self` type only as the FIRST
// parameter spelled `self` (`fn f(self)` / `fn f(mut self)`); `fn f(x)` is a
// parameter with no type.
void SemaChecker::refuse_misplaced_implied_self_(TinyMapView p, uint64_t index) {
    if (!p.has_key(la::IMPLIED_SELF) || !p.has_key(la::NAME)) return;
    auto n = str_of(p.get(la::NAME.code));
    if (n == "self" && index == 0) return;
    error(std::format("expected `: <type>` after parameter '{}'", n));
}

static bool av_is_array_(writ::AnyVal v) noexcept {
    if (v.is_null() || !v.is_pointer()) return false;
    const uint8_t* p = v.resolve();
    return p && writ::TypeTag::read_before(p).type_code() == writ::type_hash::Array;
}

void SemaChecker::collect_nested_fns_(writ::AnyVal v, const std::string& outer, int depth) {
    if (depth > 256) return;
    if (av_is_array_(v)) {
        writ::ArrayView a(v, nullptr);
        // The attributes written before a statement item are its own, as at
        // module level (recorded for the unknown-attribute walk too).
        std::vector<TinyMapView> annots;
        for (uint64_t i = 0; i < a.size(); ++i) {
            TinyMapView e = map_of(a.get(i));
            if (!e.is_null() && code_of(e) == la::ANNOTATION) {
                annots.push_back(e);
                local_annots_.push_back({cur_ast_idx_, e});
                continue;
            }
            if (!annots.empty() && !e.is_null() && local_type_item_(e)) {
                const std::string key = nested_fn_key_(outer, str_of(e.get(la::NAME.code)), get_line(e));
                auto sit = nested_fn_sym_.find(key);
                local_annotated_.push_back({cur_ast_idx_, e, annots, local_home_key_(cur_ast_idx_, e),
                                            sit == nested_fn_sym_.end() ? std::string() : sit->second});
            }
            if (!annots.empty() && !e.is_null()) {
                const std::string saved_ctx = std::exchange(ctx_, std::format("fn {}", outer));
                check_global_allocator_(e, annots);
                ctx_ = saved_ctx;
            }
            local_item_annots_ = std::move(annots);
            annots.clear();
            collect_nested_fns_(a.get(i), outer, depth + 1);
            local_item_annots_.clear();
        }
        return;
    }
    TinyMapView n = map_of(v);
    if (n.is_null()) return;
    if (is_local_deem_(n)) {
        // A block-local deem: a module-level item under a symbol the deem
        // handler can spell (it emits source text), so no `$`.
        const std::string name(str_of(n.get(la::NAME.code)));
        const std::string key = nested_fn_key_(outer, name, get_line(n));
        std::string sym = "__ldeem_";
        for (char ch : outer) sym += (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_') ? ch : '_';
        sym += "_" + name;
        for (auto& [k, sv] : nested_fn_sym_) if (sv == sym && k != key) { sym += "_" + std::to_string(get_line(n)); break; }
        nested_fn_sym_[key] = sym;
        local_deems_.push_back({cur_ast_idx_, n, sym});
        note_deem_attrs_(n, local_item_annots_, sym);
        return;
    }
    // A quote_*! body is a TEMPLATE (its items are emitted elsewhere, names
    // may be antiquotes): no block-local item of this body lives there.
    if (code_of(n) == la::QUOTE_ITEM || code_of(n) == la::QUOTE_EXPR || code_of(n) == la::QUOTE_TY ||
        code_of(n) == la::REPEAT_GROUP)
        return;
    if ((code_of(n) == la::CONST_DEF || code_of(n) == la::STATIC_DEF) && n.has_key(la::NAME) &&
        !str_of(n.get(la::NAME.code)).empty()) {
        // A block-local const: a module const under `<outer>$N` (a copy of the
        // node carrying that name), its value inlined by name like any const.
        // A block-local static: the module static of that symbol, lowered
        // with its module's items.
        const std::string name(str_of(n.get(la::NAME.code)));
        const std::string key = nested_fn_key_(outer, name, get_line(n));
        const std::string sym = hoist_local_sym_(outer, name, get_line(n));
        TinyMapView copy = map_of(synth_with_key(n, la::NAME.code, synth_str(sym)));
        if (code_of(n) == la::CONST_DEF) {
            collect_const(copy);
        } else {
            collect_static_(copy);
            local_type_items_[key] = {cur_ast_idx_, copy, local_type_scopes_, block_imports_snapshot_()};
        }
        return;
    }
    if (local_type_item_(n)) {
        // A block-local type: the module item its symbol names (a copy of the
        // node carrying it), lowered with its module's items.
        const std::string key = nested_fn_key_(outer, str_of(n.get(la::NAME.code)), get_line(n));
        auto sit = nested_fn_sym_.find(key);
        if (sit == nested_fn_sym_.end()) return;
        TinyMapView copy = map_of(synth_with_key(n, la::NAME.code, synth_str(sit->second)));
        local_type_items_[key] = {cur_ast_idx_, copy, local_type_scopes_, block_imports_snapshot_()};
        local_homes_[local_home_key_(cur_ast_idx_, n)] = {outer, local_type_scopes_, block_imports_snapshot_()};
        const std::string saved_ctx = ctx_;
        const std::vector<TinyMapView> annots = std::move(local_item_annots_);
        if (code_of(n) == la::TYPE_ALIAS) collect_type_alias(copy);
        else collect_annotated_type_item_(copy, annots);
        ctx_ = saved_ctx;
        return;
    }
    if (code_of(n) == la::IMPL_BLOCK) {
        // A block-local impl: its target and trait name the body's local types
        // (the scope collect_fn holds); collected now, lowered with its
        // module's items under the same scope.
        // Keyed by its doc too: a homed doc's impl may share a line with the body's own.
        const std::string key = nested_fn_key_(outer, "impl#" + std::to_string(cur_ast_idx_), get_line(n));
        local_type_items_[key] = {cur_ast_idx_, n, local_type_scopes_, block_imports_snapshot_()};
        const std::string saved_ctx = ctx_;
        const uint32_t saved_line = node_line_;
        collect_impl(n);
        ctx_ = saved_ctx;
        node_line_ = saved_line;
        return;
    }
    if (code_of(n) == la::NESTED_FN) {
        const std::string name(str_of(n.get(la::NAME.code)));
        const std::string sym = hoist_local_sym_(outer, name, get_line(n));
        const std::string saved_ctx = ctx_;
        const uint32_t saved_line = node_line_;
        node_line_ = get_line(n);   // a signature diagnostic names the item's own line
        for (auto& ann : local_item_annots_)   // `#[no_mangle]`: the bare symbol, as at module level
            if (str_of(ann.get(la::NAME.code)) == "no_mangle") { pending_no_mangle_ = true; pending_link_name_ = name; }
        collect_fn(n, {}, {}, sym);   // collects its own nested items under `sym`
        ctx_ = saved_ctx;
        node_line_ = saved_line;
        return;
    }
    std::optional<BlockItemScope> bis;
    if (depth > 0 && code_of(n) == la::BLOCK) bis.emplace(*this, n, outer, /*diagnose=*/true);
    const uint64_t bits = n.bitmap();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if ((bits & (1ull << k)) && k != la::CODE.code) collect_nested_fns_(n.get(k), outer, depth + 1);
}

// A body's block-local types get their symbols (and a placeholder record, as
// pass 0 gives a module struct) before any of its local items is collected,
// so they name each other in any order. Nested fns name their own.
void SemaChecker::assign_local_type_syms_(writ::AnyVal v, const std::string& outer, StrMap<uint32_t>& seen,
                                          bool nested, int depth) {
    if (depth > 256) return;
    if (av_is_array_(v)) {
        writ::ArrayView a(v, nullptr);
        for (uint64_t i = 0; i < a.size(); ++i) {
            assign_local_type_syms_(a.get(i), outer, seen, nested, depth + 1);
        }
        return;
    }
    TinyMapView n = map_of(v);
    if (n.is_null()) return;
    const int32_t c = code_of(n);
    if ((c == la::NESTED_FN || c == la::CONST_DEF || c == la::STATIC_DEF) && n.has_key(la::NAME)) {
        // The value namespace of the block: a second fn / const / static of a
        // name is E0428 too (keyed apart from the type names: `value N`).
        const std::string name(str_of(n.get(la::NAME.code)));
        if (auto [it, fresh] = seen.emplace("value " + name, get_line(n)); !fresh && !name.empty()) {
            node_line_ = get_line(n);
            ctx_ = std::format("fn {}", outer);
            error(std::format("the name `{}` is defined multiple times in this block (the first at line {}) (E0428)",
                              name, it->second));
        }
    }
    if (c == la::QUOTE_ITEM || c == la::QUOTE_EXPR || c == la::QUOTE_TY || c == la::REPEAT_GROUP ||
        c == la::NESTED_FN)
        return;
    if (local_type_item_(n)) {
        const std::string name(str_of(n.get(la::NAME.code)));
        if (auto [it, fresh] = seen.emplace(name, get_line(n)); !fresh) {
            node_line_ = get_line(n);
            ctx_ = std::format("fn {}", outer);
            error(std::format("the name `{}` is defined multiple times in this block (the first at line {}) (E0428)",
                              name, it->second));
        }
        const std::string sym = hoist_local_sym_(outer, name, get_line(n));
        if (c == la::STRUCT) {
            const DefId kid = intern_type(DefKind::Struct, cur_package_, sym);
            if (!structs_.count(kid)) {
                SemaStructInfo ph{};
                ph.package = cur_package_;
                ph.def = kid;
                structs_[kid] = std::move(ph);
            }
        } else if (c == la::ENUM) {
            const DefId kid = intern_type(DefKind::Enum, cur_package_, sym);
            if (!enums_.count(kid)) {
                SemaEnumInfo ph{};
                ph.package = cur_package_;
                ph.def = kid;
                enums_[kid] = std::move(ph);
            }
        } else if (c == la::TRAIT_DEF) {
            const DefId kid = defs_.intern(DefKind::Trait, cur_package_, sym);
            if (!traits_.count(kid)) {
                SemaTraitInfo ph{};
                ph.name = sym;
                ph.package = cur_package_;
                ph.predeclared = true;
                traits_[kid] = std::move(ph);
            }
        }
        return;
    }
    // An inner block is a scope of its own: its types may shadow the body's
    // and another block's (BlockItemScope names them there only).
    const bool inner = depth > 0 && c == la::BLOCK;
    StrMap<uint32_t> block_seen;
    const uint64_t bits = n.bitmap();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if ((bits & (1ull << k)) && k != la::CODE.code)
            assign_local_type_syms_(n.get(k), outer, inner ? block_seen : seen, nested || inner, depth + 1);
}

void SemaChecker::local_types_of_(writ::AnyVal v, const std::string& outer, StrMap<std::string>& out, int depth) {
    if (depth > 256) return;
    if (av_is_array_(v)) {
        writ::ArrayView a(v, nullptr);
        for (uint64_t i = 0; i < a.size(); ++i) local_types_of_(a.get(i), outer, out, depth + 1);
        return;
    }
    TinyMapView n = map_of(v);
    if (n.is_null()) return;
    const int32_t c = code_of(n);
    if (c == la::QUOTE_ITEM || c == la::QUOTE_EXPR || c == la::QUOTE_TY || c == la::REPEAT_GROUP ||
        c == la::NESTED_FN)
        return;
    if (depth > 0 && c == la::BLOCK) return;   // its items are its own (BlockItemScope)
    if (local_type_item_(n)) {
        const std::string name(str_of(n.get(la::NAME.code)));
        if (auto it = nested_fn_sym_.find(nested_fn_key_(outer, name, get_line(n))); it != nested_fn_sym_.end())
            out[name] = it->second;
        return;
    }
    const uint64_t bits = n.bitmap();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if ((bits & (1ull << k)) && k != la::CODE.code) local_types_of_(n.get(k), outer, out, depth + 1);
}

void SemaChecker::nested_fn_items_of_(writ::AnyVal v, const std::string& outer, StrMap<std::string>& out, int depth) {
    if (depth > 256) return;
    if (av_is_array_(v)) {
        writ::ArrayView a(v, nullptr);
        for (uint64_t i = 0; i < a.size(); ++i) nested_fn_items_of_(a.get(i), outer, out, depth + 1);
        return;
    }
    TinyMapView n = map_of(v);
    if (n.is_null()) return;
    if (code_of(n) == la::QUOTE_ITEM || code_of(n) == la::QUOTE_EXPR || code_of(n) == la::QUOTE_TY ||
        code_of(n) == la::REPEAT_GROUP)
        return;
    if (depth > 0 && code_of(n) == la::BLOCK) return;   // its items are its own (BlockItemScope)
    if (code_of(n) == la::NESTED_FN || code_of(n) == la::CONST_DEF || code_of(n) == la::STATIC_DEF) {
        const std::string name(str_of(n.get(la::NAME.code)));
        if (auto it = nested_fn_sym_.find(nested_fn_key_(outer, name, get_line(n))); it != nested_fn_sym_.end())
            out[name] = it->second;
        return;   // its own items are its body's
    }
    if (is_local_deem_(n)) {
        // `q` and the companions a caller names (docs/spec/deem.md: the
        // prepared plan, the incremental handle, and the circuit's
        // constructors and row fns: a block-local type name does not resolve,
        // so a local circuit is reached through `q_circuit` / `q_delta_in`).
        const std::string name(str_of(n.get(la::NAME.code)));
        if (auto it = nested_fn_sym_.find(nested_fn_key_(outer, name, get_line(n))); it != nested_fn_sym_.end()) {
            out[name] = it->second;
            for (const char* sfx : {"_prepare", "_run", "_incremental", "_epoch", "_retract", "_apply", "_snapshot",
                                    "_circuit", "_delta_in"})
                out[name + sfx] = it->second + sfx;
            if (n.has_key(la::PARAMS)) {
                auto pl = map_of(n.get(la::PARAMS.code));
                if (!pl.is_null() && pl.has_key(la::ITEMS.code)) {
                    auto pa = arr_of(pl.get(la::ITEMS.code));
                    for (uint64_t j = 0; j < pa.size(); ++j) {
                        auto pp = map_of(pa.get(j));
                        if (pp.is_null() || code_of(pp) != la::PARAM) continue;
                        const std::string pn(str_of(pp.get(la::NAME.code)));
                        out[name + "_row_" + pn] = it->second + "_row_" + pn;
                    }
                }
            }
        }
        return;
    }
    const uint64_t bits = n.bitmap();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if ((bits & (1ull << k)) && k != la::CODE.code) nested_fn_items_of_(n.get(k), outer, out, depth + 1);
}

bool SemaChecker::has_block_items_(writ::AnyVal v, int depth) {
    if (depth > 256) return true;
    if (av_is_array_(v)) {
        writ::ArrayView a(v, nullptr);
        for (uint64_t i = 0; i < a.size(); ++i)
            if (has_block_items_(a.get(i), depth + 1)) return true;
        return false;
    }
    TinyMapView n = map_of(v);
    if (n.is_null()) return false;
    const int32_t c = code_of(n);
    if (c == la::USE || c == la::USE_VARIANTS || c == la::NESTED_FN || c == la::CONST_DEF ||
        c == la::STATIC_DEF || c == la::IMPL_BLOCK || local_type_item_(n) || is_local_deem_(n))
        return true;
    if (c == la::BLOCK) return block_has_items_(n, depth);
    const uint64_t bits = n.bitmap();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if ((bits & (1ull << k)) && k != la::CODE.code && has_block_items_(n.get(k), depth + 1)) return true;
    return false;
}

// ADR 0044 D7, rustc's `cross_crate_inlinable`: a body of at most `budget` nodes that calls
// nothing (no call, method call, macro, closure or `for`) and holds no items.
bool SemaChecker::small_leaf_body_(writ::AnyVal v, int& budget) {
    if (av_is_array_(v)) {
        writ::ArrayView a(v, nullptr);
        for (uint64_t i = 0; i < a.size(); ++i)
            if (!small_leaf_body_(a.get(i), budget)) return false;
        return true;
    }
    TinyMapView n = map_of(v);
    if (n.is_null()) return true;
    if (--budget < 0) return false;
    const int32_t c = code_of(n);
    // A call to a `#[rustc_intrinsic]` is expanded by codegen, not a call (rustc's leaf rule): every
    // candidate the callee's name can resolve to must be one.
    if ((c == la::CALL || c == la::GENERIC_CALL) && n.has_key(la::CALLEE)) {
        const std::string callee(str_of(n.get(la::CALLEE.code)));
        auto cands = find_func_candidates(callee);
        if (const SemaFuncInfo* g = find_generic_func(callee)) cands.push_back(g);
        const bool intrinsic = !cands.empty() && std::ranges::all_of(cands, [](const SemaFuncInfo* fi) {
            return fi && (fi->fn_hints & lir_schema::decl_keys::HintIntrinsic);
        });
        if (intrinsic) {
            const uint64_t bits = n.bitmap();
            for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
                if ((bits & (1ull << k)) && k != la::CODE.code && !small_leaf_body_(n.get(k), budget)) return false;
            return true;
        }
    }
    switch (c) {
    case la::CALL: case la::METHOD_CALL: case la::GENERIC_CALL: case la::STATIC_CALL: case la::FN_MACRO_CALL:
    case la::METACALL: case la::CLOSURE_EXPR: case la::FOR: case la::NESTED_FN: case la::IMPL_BLOCK:
    case la::CONST_DEF: case la::STATIC_DEF: case la::USE: case la::USE_VARIANTS:
    case la::DYN_TYPE:   // a coercion to `dyn` names a vtable: the trait's methods and the drop glue
        return false;
    default: break;
    }
    const uint64_t bits = n.bitmap();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if ((bits & (1ull << k)) && k != la::CODE.code && !small_leaf_body_(n.get(k), budget)) return false;
    return true;
}

bool SemaChecker::block_has_items_(TinyMapView block, int depth) {
    if (auto it = block_items_memo_.find(block.ptr()); it != block_items_memo_.end()) return it->second;
    bool any = false;
    const uint64_t bits = block.bitmap();
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS && !any; ++k)
        if ((bits & (1ull << k)) && k != la::CODE.code) any = has_block_items_(block.get(k), depth + 1);
    block_items_memo_[block.ptr()] = any;
    return any;
}

void SemaChecker::collect_fn(TinyMapView node, std::string_view struct_ctx,
                             std::string_view trait_ctx, std::string_view name_override) {
    int64_t fn_hints = std::exchange(pending_fn_hints_, 0);   // before the body's own fns are collected
    const auto defines = std::exchange(pending_define_opaque_, {});
    auto raw_name = name_override.empty() ? str_of(node.get(la::NAME.code)) : name_override;
    std::string base_name = struct_ctx.empty()
        ? std::string(raw_name)
        : std::string(struct_ctx) + "__" + std::string(raw_name);
    if (struct_ctx.empty() && trait_ctx.empty())   // the query fn of a `deem` item (note_deem_attrs_)
        if (auto dh = deem_fn_hints_.find(cur_package_ + "$" + base_name); dh != deem_fn_hints_.end()) fn_hints |= dh->second;
    // The body's block-local items, registered under `<base_name>$<name>`; its
    // local types are named in its other local items (LocalTypeScope).
    if (node.has_key(la::BODY) && has_block_items_(node.get(la::BODY.code))) {
        StrMap<uint32_t> seen;
        assign_local_type_syms_(node.get(la::BODY.code), base_name, seen);
        StrMap<std::string> types;
        local_types_of_(node.get(la::BODY.code), base_name, types);
        local_type_scopes_.push_back(std::move(types));
        {
            LocalTypeScope lts(*this);
            BlockItemScope uses(*this, map_of(node.get(la::BODY.code)), base_name, /*diagnose=*/true);
            collect_nested_fns_(node.get(la::BODY.code), base_name);
        }
        local_type_scopes_.pop_back();
    }
    ctx_ = std::format("fn {}", base_name);
    node_line_ = get_line(node);
    node_span_ = get_span(node);

    // Specialisations are validated and lowered inline by lower_spec_fn;
    // skip collection-phase registration entirely.
    if (is_specialization_fn(node)) {
        // B-gn-08: warn when a method's bare-IDENT type-param happens to
        // match an impl-block-level type-param. is_specialization_fn returns
        // true here because try_resolve_as_known_type sees the impl's pushed
        // T — but the user almost certainly meant a fresh method-level T,
        // not an "implicit specialisation" on the impl's T. Diagnose at the
        // collect site (impl_type_params_ is still populated; lower_spec_fn
        // runs later in a different scope and can't see them).
        if (!impl_type_params_.empty() && node.has_key(la::TYPE_PARAMS)) {
            AnyVal tpav = node.get(la::TYPE_PARAMS.code);
            if (!tpav.is_null()) {
                auto tplist = map_of(tpav);
                if (tplist.has_key(la::ITEMS)) {
                    auto items = arr_of(tplist.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < items.size(); ++i) {
                        auto tpnode = map_of(items.get(i));
                        if (code_of(tpnode) != la::TYPE_PARAM) continue;
                        if (tpnode.has_key(la::ITEMS)) continue;  // bounded → not a spec leg
                        auto tpname = std::string(str_of(tpnode.get(la::NAME.code)));
                        for (auto& itp : impl_type_params_) {
                            if (itp.name == tpname) {
                                warn(std::format(
                                    "type parameter '{}' on method '{}' "
                                    "shadows the impl-block's '{}'; the method "
                                    "is silently treated as a specialisation "
                                    "on the impl's '{}'. Rename one if that "
                                    "wasn't intended.",
                                    tpname, base_name, itp.name, itp.name));
                                break;
                            }
                        }
                    }
                }
            }
        }
        return;
    }

    SemaFuncInfo info;
    info.trait_name = std::string(trait_ctx);
    // Carry the trait's package alongside its spelling — see
    // SemaFuncInfo::trait_package. Only meaningful when this fn is being
    // collected inside the impl block current_impl_trait_* describes.
    if (!trait_ctx.empty() && std::string(trait_ctx) == current_impl_trait_name_)
        info.trait_package = current_impl_trait_package_;
    // G156-1: carry the impl's concrete trait type-args (when this method is
    // collected within the current trait-impl) so collision detection + mangling
    // can distinguish `impl Trait<u64> for X` from `impl Trait<u8> for X`.
    if (!trait_ctx.empty() && std::string(trait_ctx) == current_impl_trait_name_) {
        info.trait_type_args = current_impl_trait_args_;
        info.trait_lifetime_args = current_impl_trait_lts_;
    }
    // Free fn: pending_doc_ holds module-level doc. Methods (collect_fn called
    // from collect_impl/collect_trait/collect_struct method loops) — caller
    // has already cleared pending_doc_ via take_pending_doc(), so this is a
    // no-op there. Method-level docs are Phase A.2.
    info.doc = take_pending_doc();
    info.type_params = read_type_params(node);
    info.lifetime_params = read_lifetime_params(node);
    // B69: capture fn's declared outlives bounds (header + where) so
    // call-site cross-check can validate caller satisfies callee's
    // where-clauses under arg-type lifetime substitution.
    info.lifetime_outlives = read_lifetime_outlives(node);
    {
        auto w = read_lifetime_outlives_from(node, la::WHERE.code);
        for (auto& p : w) info.lifetime_outlives.push_back(std::move(p));
    }
    info.base_name = base_name;
    // The impl's trait arguments are the declaration's own (set above only
    // inside the trait impl being collected), never the collector's last impl.
    info.decl_key = decl_key_(node, struct_ctx, info.trait_type_args);
    info.owner_struct = std::string(struct_ctx);   // CARRIED, not re-derived
    info.is_method    = !struct_ctx.empty();
    // S9b row 1: the owner by identity — the impl's (or struct body's) Self.
    info.reg_seq = ++reg_seq_next_;
    // Q1 row 1: a free fn's identity is its overload set — package + name
    // (Logos overloads by signature; the members stay funcs_ symbols). A
    // `#[fn_macro]` fn is a macro: the macro namespace, as in Rust.
    if (struct_ctx.empty() && !raw_name.empty() && !pending_fn_macro_)
        info.def = intern_item_(DefKind::Fn, raw_name, get_line(node));
    if (info.is_method) {
        info.method_name = std::string(raw_name);
        if (auto sit = current_type_params_.find("Self"); sit != current_type_params_.end()) {
            info.owner_id = owner_id_of_(sit->second);
            info.owner_self = sit->second;
            // `impl<A...> Tr for (A...)`: Self is a one-element tuple of the
            // pack, and the impl owns every tuple, not the 1-tuples.
            if (TypeRef self_t = sit->second; info.owner_id.shape == "(1)") {
                if (is_ref_like(self_t.kind())) self_t = self_t.pointee();
                TypeRef e = self_t.tuple_elems()[0];
                for (auto& tp : impl_type_params_)
                    if (tp.is_variadic && e && e.kind() == LogosType::Kind::TypeVar && e.type_var_name() == tp.name)
                        info.owner_id.shape = "(..)";
            }
        }
    }
    info.source_file = file_;
    info.package = emit_pkg_();
    info.module_id = emit_mod_();
    info.unit_key = cur_unit_key_;   // UnitGraph §1.2 — declared, not derived
    // B-gn-05: warn when a type-param shadows a known type/trait — this
    // currently breaks fn-name resolution at the call site, surfacing as
    // a misleading "undefined function" error.  Use the qualified
    // find_*_by_name lookups so cur_package_-qualified entries are seen.
    for (auto& tp : in_default_body_ ? std::vector<TypeParam>{} : info.type_params) {
        bool shadows = find_struct_by_name(tp.name).second   != nullptr ||
                       find_datatype_by_name(tp.name).second != nullptr ||
                       find_enum_by_name(tp.name).second     != nullptr ||
                       find_trait_by_name(tp.name).second    != nullptr;
        if (shadows) {
            warn(std::format(
                "type parameter '{}' shadows an existing type / trait — "
                "this currently breaks fn-name resolution at use sites; "
                "rename the type parameter", tp.name));
        }
    }

    auto read_param_types = [&]() {
        if (!node.has_key(la::PARAMS)) return;
        auto params_av = node.get(la::PARAMS.code);
        if (!params_av.is_pointer()) return;
        auto params_node = map_of(params_av);
        if (!params_node.has_key(la::ITEMS)) return;
        auto arr = arr_of(params_node.get(la::ITEMS.code));
        for (uint64_t i = 0; i < arr.size(); ++i) {
            auto p = map_of(arr.get(i));
            if (code_of(p) != la::PARAM) continue;
            refuse_misplaced_implied_self_(p, i);
            TypeRef pt;
            if (p.has_key(la::IS_REF)) {
                auto sit = current_type_params_.find("Self");
                auto self_t = sit != current_type_params_.end() ? sit->second : error_t();
                bool is_mut = !p.get(la::IS_MUT.code).is_null();
                pt = make_ref(is_mut, self_t);
            } else {
                pt = p.has_key(la::TYPE) ? resolve_type(map_of(p.get(la::TYPE.code))) : error_t();
            }
            if (i == 0 && p.has_key(la::TYPE) && p.has_key(la::NAME) && str_of(p.get(la::NAME.code)) == "self")
                note_receiver_decl_(info.owner_self, pt, info.type_params);
            info.param_types.push_back(pt);
        }
    };

    push_type_params(info.type_params);
    info.concrete_where = read_concrete_where_(node, info.type_params);
    // g4/K5: desugar `impl Trait` PARAMS into synthetic generic type-params.
    impl_param_desugar_active_ = true;
    pending_impl_trait_params_.clear();
    {
        // E0121: `_` is rejected in fn-signature type positions.
        ItemSignatureGuard sig_guard(in_item_signature_);
        read_param_types();
    }
    impl_param_desugar_active_ = false;
    for (auto& tp : pending_impl_trait_params_) info.type_params.push_back(tp);
    pending_impl_trait_params_.clear();
    std::vector<TypeParam> rpit_bounds;
    {
        ItemSignatureGuard sig_guard(in_item_signature_);
        auto saved_sink = std::exchange(rpit_bounds_sink_, &rpit_bounds);
        info.ret_type = node.has_key(la::RET_TYPE)
            ? resolve_type(map_of(node.get(la::RET_TYPE.code)))
            : void_t();
        rpit_bounds_sink_ = saved_sink;
    }
    // logos-core 1.1: precompute "body always diverges" for the
    // Rust-2024 `!`-fallback rule at infer_type_args. Cheap AST walk over
    // the body's last-stmt — see body_always_diverges_simple.
    if (node.has_key(la::BODY)) {
        info.body_always_diverges =
            body_always_diverges_simple(map_of(node.get(la::BODY.code)));
    }
    if (node.has_key(la::IS_VARARG)) {
        AnyVal av = node.get(la::IS_VARARG.code);
        info.is_vararg = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
    }
    // Rust: an extern block item is private unless declared `pub fn` (its VIS alone).
    info.vis = read_vis(node);
    // ADR 0054 D3: a trait impl's method takes the trait's visibility, under
    // whichever base it is filed (a trait-qualified one on a name collision).
    if (!trait_ctx.empty() && std::string(trait_ctx) == current_impl_trait_name_)
        if (const SemaTraitInfo* ti = find_trait_iter_scoped(trait_ctx)) info.vis = ti->vis;
    if (code_of(node) == la::EXTERN_FN) {
        info.is_unsafe = true;
        info.is_extern = true;
        // Its own `extern "ABI"`, else its block's, else "C" (a bare `extern`).
        std::string_view ea = node.has_key(la::VALUE) ? str_of(node.get(la::VALUE.code))
                                                      : std::string_view(pending_extern_block_abi_);
        if (ea.size() >= 2 && ea.front() == '"' && ea.back() == '"') ea = ea.substr(1, ea.size() - 2);
        info.abi = ea.empty() ? "C" : ea == "Rust" ? "" : std::string(ea);
        // `safe fn f();` in an `unsafe extern` block: callable without `unsafe`.
        if (node.has_key(la::REL_KW)) {
            if (str_of(node.get(la::REL_KW.code)) == "safe") info.is_unsafe = false;
            else error(std::format("expected `safe` or `unsafe` before `fn {}` in an extern block, found `{}`",
                                   str_of(node.get(la::NAME.code)), str_of(node.get(la::REL_KW.code))));
        }
    }
    if (node.has_key(la::IS_UNSAFE)) {
        AnyVal av = node.get(la::IS_UNSAFE.code);
        info.is_unsafe = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
    }
    info.spec_default = node.has_key(la::spec::SPEC_DEFAULT);
    info.is_fn_macro = pending_fn_macro_;
    info.is_token_macro = pending_token_macro_;
    info.fn_hints = fn_hints;
    pending_fn_macro_ = false;
    pending_token_macro_ = false;
    pop_type_params(info.type_params);
    if (!impl_type_params_.empty()) {
        auto combined = impl_type_params_;
        combined.insert(combined.end(), info.type_params.begin(), info.type_params.end());
        info.type_params = std::move(combined);
        info.impl_tparam_count = uint32_t(impl_type_params_.size());
        // `where A: 'a` naming an impl parameter is the method's bound on its copy of A: a caller proves it.
        auto wh = node.has_key(la::WHERE) ? node.get(la::WHERE.code) : AnyVal{};
        auto wm = wh.is_pointer() ? map_of(wh) : TinyMapView{};
        auto wi = arr_of(!wm.is_null() && wm.has_key(la::ITEMS) ? wm.get(la::ITEMS.code) : AnyVal{});
        for (uint64_t i = 0; i < wi.size(); ++i) {
            auto c = map_of(wi.get(i));
            if (code_of(c) != la::TYPE_PARAM || !c.has_key(la::NAME) || !c.has_key(la::ITEMS)) continue;
            std::vector<std::string> subjects{dm_alias_of_(str_of(c.get(la::NAME.code)))}, regions;
            if (subjects[0] == kSelfTypeParamName && info.owner_self)   // `Self: 'a`, as lower_fn reads it
                collect_outlives_components_(info.owner_self, subjects, regions);
            for (size_t k = 0; k < info.impl_tparam_count; ++k) {
                auto& los = info.type_params[k].lifetime_outlives;
                if (std::find(subjects.begin(), subjects.end(), info.type_params[k].name) == subjects.end()) continue;
                auto bs = arr_of(c.get(la::ITEMS.code));
                for (uint64_t j = 0; j < bs.size(); ++j)
                    if (auto b = map_of(bs.get(j)); code_of(b) == la::LIFETIME_PARAM)
                        if (std::string lt = trait_slot_name_(b); std::find(los.begin(), los.end(), lt) == los.end())
                            los.push_back(lt);
            }
        }
        // CP-cm-16 follow-up: stamp impl-target pattern onto methods of
        // generic impl blocks (impl_type_params_ non-empty). Null for
        // non-generic impls / blanket impls / primitive targets / etc.
        info.impl_target_pattern = impl_target_typeref_;
    }
    info.written_ref_slice = impl_written_ref_slice_;

    info.signature_key = function_signature_key(base_name, info.param_types, info.is_vararg);
    info.symbol_name = base_name;
    // ADR 0041 D2: a caller sees the opaque types, whatever order the bodies lower in.
    // A trait impl's method (an RPITIT) stays as it was.
    if (!rpit_bounds.empty() && !info.is_extern &&
        count_impl_positions_(info.ret_type) == rpit_bounds.size() &&
        std::none_of(info.type_params.begin(), info.type_params.end(),
                     [](const TypeParam& tp) { return tp.is_variadic; })) {
        std::vector<std::string> params;
        std::vector<TypeRef> args;
        for (auto& tp : info.type_params) {
            params.push_back(tp.name);
            if (tp.is_const) {
                LogosTypeBuilder c; c.kind = LogosType::Kind::ConstVar;
                c.type_var_name = tp.name; c.pointee = tp.const_type;
                args.push_back(pool_->alloc(std::move(c)));
            } else {
                args.push_back(make_typevar(tp.name));
            }
        }
        std::vector<TypeRef> ops;
        for (size_t i = 0; i < rpit_bounds.size(); ++i) {
            const std::string key = "impl#" + sema_key(emit_pkg_(), info.signature_key) + "#" + std::to_string(i);
            std::string shown;
            for (auto& b : rpit_bounds[i].bounds) shown += (shown.empty() ? "" : " + ") + b.trait_name;
            bool regions = !info.lifetime_params.empty() || !current_impl_lifetime_params_.empty();
            for (auto pt : info.param_types) regions = regions || type_has_region_slot_(pt);
            opaque_defs_[key] = OpaqueDef{params, rpit_bounds[i].bounds, shown, regions};
            ops.push_back(make_opaque_(key, args));
        }
        size_t at = 0;
        info.rpit_written = info.ret_type;
        info.ret_type = opaque_positions_(info.ret_type, ops, at);
        // ADR 0041 D6: a trait impl's method is the hidden type of the trait's opaque type at this Self.
        if (!current_impl_trait_name_.empty() && info.owner_self && cur_prog_)
            if (const SemaTraitInfo* ti = resolve_trait(current_impl_trait_name_))
                for (size_t i = 0; i < ops.size(); ++i)
                    cur_prog_->opaque_impls[trait_opaque_key_(ti->package, ti->name, info.method_name, i)]
                        .push_back({info.owner_self, std::string(ops[i].struct_name()),
                                    info.impl_tparam_count, uint32_t(ti->type_params.size())});
    }
    // ADR 0058 D2: a `#[define_opaque(X)]` item infers X's hidden type; where its return type names X,
    // the body is checked against X's written `impl`, as an RPIT's is.
    if (!defines.empty()) {
        std::vector<std::string> keys;
        for (auto& n : defines) {
            auto ait = alias_find(n);
            const std::string pre = ait == type_aliases_.end() ? std::string("?") : "impl#" + sema_key(ait->second.package, n) + "#";
            const size_t had = keys.size();
            for (size_t i = 0; tait_defs_.count(pre + std::to_string(i)); ++i) keys.push_back(pre + std::to_string(i));
            if (keys.size() == had)
                error(std::format("`#[define_opaque]` names `{}`, which is not a type alias of an `impl Trait`", n));
        }
        define_opaque_[sema_key(emit_pkg_(), info.signature_key)] = keys;
        std::vector<TypeRef> uses;
        TypeRef w = rpit_bounds.empty() ? tait_written_ret_(info.ret_type, keys, uses) : TypeRef{};
        if (!uses.empty()) info.rpit_written = w;
    }
    if (info.is_extern && !pending_link_name_.empty()) info.symbol_name = pending_link_name_;

    // Extern declarations are ABI symbols, not overloadable implementation
    // names.  Keep the raw callee name stable so repeated declarations across
    // stdlib modules (e.g. `malloc` / `free`) still link to the same libc
    // symbol instead of being mangled into `malloc__f__i64`.
    // Each package's declaration is an item of that package (Rust: an extern
    // block item belongs to its module), filed under `pkg::name`; the C
    // symbol, shared, is the link name. One symbol declared with two
    // signatures is refused: a call can carry only the one the backend
    // declares (rustc lints it as clashing_extern_declarations).
    if (info.is_extern) {
        const std::string key = sema_key(cur_package_, base_name);
        auto& overloads = func_overloads_[base_name];
        for (auto& sym : overloads) {
            auto fit = funcs_.find(sym);
            if (fit == funcs_.end() || !fit->second.is_extern || fit->second.symbol_name != info.symbol_name) continue;
            // The ABI decides: a C symbol has one lowered signature; types that
            // lower alike (an integer's signedness, `!` and `()`) are one.
            auto abi = [](TypeRef t) -> std::string {
                using K = LogosType::Kind;
                if (!t) return "void";
                const K k = TypeRef(t).kind();
                if (k == K::Void || k == K::Never) return "void";
                if (auto [w, sg] = int_rank(k); w) return "i" + std::to_string(w);
                if (k == K::Ptr || k == K::Ref || k == K::MutRef || k == K::FnPtr) return "ptr";
                return type_str(t);
            };
            auto same_abi = [&](const SemaFuncInfo& a, const SemaFuncInfo& b) {
                if (a.is_vararg != b.is_vararg || a.param_types.size() != b.param_types.size() ||
                    abi(a.ret_type) != abi(b.ret_type)) return false;
                for (size_t i = 0; i < a.param_types.size(); ++i)
                    if (abi(a.param_types[i]) != abi(b.param_types[i])) return false;
                return true;
            };
            if (!same_abi(fit->second, info)) {
                const auto saved = node_line_;
                node_line_ = get_line(node);
                error(std::format("extern fn `{}` declared with a different signature than in `{}` "
                                  "(clashing extern declarations)",
                                  base_name, fit->second.package.empty() ? "<root>" : fit->second.package));
                node_line_ = saved;
                return;
            }
            if (sym == key) {
                decl_symbols_[info.decl_key] = sym;   // declared again in the same package
                return;
            }
        }
        overloads.push_back(key);
        decl_symbols_[info.decl_key] = key;
        note_registered_(info, key, false);
        put_func_(funcs_, key, std::move(info));
        return;
    }

    // Trait-aware method mangling: when two distinct traits define a method
    // with the same name + signature on the same type, Logos's flat
    // `<target>__<method>` registry would reject the second as a duplicate.
    // Detect the collision and lazily re-key the colliding methods under the
    // trait-qualified base `<target>__<trait>__<method>` so both coexist.
    // The trait is threaded to the call site (TypeVar-bound dispatch emits a
    // `$traitqual$` sentinel that mono resolves). Non-colliding methods stay
    // on the plain base — byte-identical to before — so the hot path and the
    // ~30 plain lookup sites are unaffected for the common case.
    if (!info.trait_name.empty() && struct_ctx.size() && raw_name.size()) {
        const std::string plain_base = base_name;
        // G156-1: fold the trait's concrete type-args into the qualified base so
        // `impl Trait<u64> for X` and `impl Trait<u8> for X` mangle distinctly
        // (`X__Trait$u64__m` vs `X__Trait$u8__m`). No args → bare `X__Trait__m`.
        auto qual_for = [&](const std::string& tname, const std::vector<TypeRef>& targs) {
            return std::string(struct_ctx) + "__" + tname + trait_targ_suffix(targs)
                   + "__" + std::string(raw_name);
        };
        const std::string qual_base = qual_for(info.trait_name, info.trait_type_args);
        bool generic = !info.type_params.empty();
        auto& ov  = generic ? generic_overloads_ : func_overloads_;
        auto& tbl = generic ? generic_funcs_     : funcs_;
        const std::string plain_sig =
            function_signature_key(plain_base, info.param_types, info.is_vararg);
        auto args_differ = [&](const std::vector<TypeRef>& a,
                               const std::vector<TypeRef>& b) {
            if (a.size() != b.size()) return true;
            for (size_t i = 0; i < a.size(); ++i)
                if (type_str(a[i] ? a[i] : error_t()) != type_str(b[i] ? b[i] : error_t()))
                    return true;
            return false;
        };

        // Two traits are one when their identity is: a homonym of another
        // package is another trait.
        auto same_trait = [&](const SemaFuncInfo& a) {
            return a.trait_name == info.trait_name && a.trait_package == info.trait_package;
        };
        bool already = collided_method_bases_.count(plain_base) > 0;
        std::string clash_sym;
        bool clash_inherent = false;   // G156-5: an INHERENT method of the same
                                       // NAME already holds the plain base.
        if (!already) {
            if (auto oit = ov.find(plain_base); oit != ov.end()) {
                for (auto& sym : oit->second) {
                    auto fit = tbl.find(sym);
                    if (fit == tbl.end()) continue;
                    std::string esig = function_signature_key(
                        plain_base, fit->second.param_types, fit->second.is_vararg);
                    const bool same_sig = (esig == plain_sig);
                    if (fit->second.trait_name.empty()) {
                        // G156-5b. same_sig here left a trait method on the
                        // plain base when it differed from the inherent one in
                        // arity or receiver, and the by-NAME-only consumers then
                        // answered by DECLARATION ORDER — the drop glue among them.
                        // KEY-IDENTITY: the bare name `Drop`, the carried decision
                        // `drop_fn_for` and `explicit_destructor_call` also use.
                        // ⚠ `Drop` ONLY, and a MEASUREMENT keeps it that way: the
                        // general form cost SIX pass fixtures at RUN time.
                        // PROBES.md 2026-09-09drop.
                        if (!same_sig) {
                            const LangItem* drop_li = lang_item("drop");
                            if (!drop_li || info.trait_name != drop_li->name ||
                                (!info.trait_package.empty() && info.trait_package != drop_li->package))
                                continue;
                            logos::probe::census("g156.inherent.diffsig");
                        }
                        clash_inherent = true;   // keep inherent; qualify trait
                    } else if (same_sig &&
                               (!same_trait(fit->second) ||
                                // G156-1: same trait NAME, distinct trait type-args.
                                args_differ(fit->second.trait_type_args,
                                            info.trait_type_args))) {
                        clash_sym = sym; break;
                    }
                }
            }
        }
        if (clash_inherent && clash_sym.empty()) {
            // G156-5: Rust prefers the inherent method over a same-named trait
            // method. Leave the inherent on the plain base (concrete-receiver
            // dispatch finds it directly) and qualify ONLY this trait method so
            // both coexist. Record the trait in the registry so a `T: Trait`
            // BOUND dispatch resolves to the qualified `<type>__<trait>__<m>`
            // (not the inherent on the plain base). With a single trait the
            // registry size stays 1 → no disambiguation error for concrete.
            collided_method_bases_.insert(plain_base);
            base_name      = qual_base;
            info.base_name = qual_base;
        } else if (already || !clash_sym.empty()) {
            // First collision: re-key the pre-existing plain entry to its
            // own trait-qualified base, and pull it out of the plain index.
            if (!clash_sym.empty()) {
                if (auto fit = tbl.find(clash_sym); fit != tbl.end()) {
                    SemaFuncInfo ex = take_func_(tbl, fit);
                    std::string ex_trait = ex.trait_name;
                    // Re-key WITH the existing method's own trait type-args, so a
                    // same-trait-different-args clash (G156-1) doesn't re-key both
                    // to the same bare `X__Trait__m` and re-collide.
                    std::string ex_qual = qual_for(ex_trait, ex.trait_type_args);
                    ex.base_name   = ex_qual;
                    ex.symbol_name = function_symbol_name(ex_qual, ex);
                    if (!ex.decl_key.empty()) decl_symbols_[ex.decl_key] = ex.symbol_name;
                    auto& plist = ov[plain_base];
                    plist.erase(std::remove(plist.begin(), plist.end(), clash_sym),
                                plist.end());
                    ov[ex_qual].push_back(ex.symbol_name);
                    { const std::string k = ex.symbol_name; put_func_(tbl, k, std::move(ex)); }
                }
            }
            collided_method_bases_.insert(plain_base);
            // Re-target this method onto its qualified base; the normal
            // registration below recomputes symbol_name from it.
            base_name = qual_base;
            info.base_name = qual_base;
        }
    }
    // G156-5, THE OTHER DECLARATION ORDER. The block above qualifies a TRAIT
    // method that arrives after an inherent one. When the impls appear the other
    // way round the trait method already holds the plain base and the inherent
    // one collides with it — which Rust does not: the inherent method always
    // wins the plain name and the trait method is only reachable as
    // `<Trait>::m`. Re-key the sitting trait entry here so the outcome does not
    // depend on declaration order. PROBES.md 2026-09-04drop §3 site B.
    if (info.trait_name.empty() && struct_ctx.size() && raw_name.size()) {
        bool generic = !info.type_params.empty();
        auto& ov  = generic ? generic_overloads_ : func_overloads_;
        auto& tbl = generic ? generic_funcs_     : funcs_;
        const std::string plain_sig =
            function_signature_key(base_name, info.param_types, info.is_vararg);
        // ⚠ THE SIGNATURE TEST STAYS HERE, and a MEASUREMENT keeps it: relaxing
        // it in THIS declaration order fires 9536 times over the 5205-file tree
        // and closes nothing — both drop-identity rows were already correct with
        // `impl Drop` declared first. PROBES.md 2026-09-09drop.
        std::string sitting;
        if (auto oit = ov.find(base_name); oit != ov.end()) {
            for (auto& sym : oit->second) {
                auto fit = tbl.find(sym);
                if (fit == tbl.end()) continue;
                if (fit->second.trait_name.empty()) continue;
                if (function_signature_key(base_name, fit->second.param_types,
                                           fit->second.is_vararg) != plain_sig)
                    continue;
                sitting = sym;
                break;
            }
        }
        if (!sitting.empty()) {
            if (auto fit = tbl.find(sitting); fit != tbl.end()) {
                SemaFuncInfo ex = take_func_(tbl, fit);
                std::string ex_qual = std::string(struct_ctx) + "__" + ex.trait_name +
                                      trait_targ_suffix(ex.trait_type_args) + "__" +
                                      std::string(raw_name);
                ex.base_name   = ex_qual;
                ex.symbol_name = function_symbol_name(ex_qual, ex);
                if (!ex.decl_key.empty()) decl_symbols_[ex.decl_key] = ex.symbol_name;
                auto& plist = ov[base_name];
                plist.erase(std::remove(plist.begin(), plist.end(), sitting), plist.end());
                ov[ex_qual].push_back(ex.symbol_name);
                collided_method_bases_.insert(base_name);
                { const std::string k = ex.symbol_name; put_func_(tbl, k, std::move(ex)); }
            }
        }
    }

    info.target_features = std::move(pending_target_features_);
    pending_target_features_.clear();
    // The entry point's form (rustc E0131 / E0580 / E0646); its return type is
    // Logos's (`-> i32`).
    // A defined fn's `extern "ABI"` (the FN's ABI node; `extern fn` is "C"), a
    // block-local fn item's too.
    std::string fn_abi;
    if ((code_of(node) == la::FN || code_of(node) == la::NESTED_FN) && node.has_key(la::ABI) && !node.get(la::ABI.code).is_null())
        if (auto an = map_of(node.get(la::ABI.code)); an.has_key(la::ABI)) {
            std::string_view s = str_of(an.get(la::ABI.code));
            if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
            fn_abi = std::string(s);
            if (fn_abi != "Rust") info.abi = fn_abi;
            if (!known_abi_(fn_abi))
                error(std::format("invalid ABI: found `\"{}\"` (E0703) — expected one of \"C\", \"C-unwind\", "
                                  "\"system\", \"system-unwind\", \"Rust\"", fn_abi));
        }
    if (base_name == "main" && code_of(node) != la::EXTERN_FN && !file_no_main_) {
        if (!fn_abi.empty() && fn_abi != "Rust")
            error(std::format("`main` function has wrong type: expected \"Rust\" fn, found \"{}\" fn (E0580)", fn_abi));
        if (info.is_unsafe)
            error("`main` function has wrong type: expected safe fn, found unsafe fn (E0580)");
        if (!info.type_params.empty() || !info.lifetime_params.empty())
            error("`main` function is not allowed to have generic parameters (E0131)");
        if (!info.param_types.empty())
            error("`main` function has wrong type: it takes no parameters (E0580)");
        if (node.has_key(la::WHERE) && !node.get(la::WHERE.code).is_null())
            error("`main` function is not allowed to have a `where` clause (E0646)");
    }
    if (!info.type_params.empty()) {
        info.symbol_name = function_symbol_name(base_name, info);
        auto& gen_overloads = generic_overloads_[base_name];
        for (auto& sym : gen_overloads) {
            auto it = generic_funcs_.find(sym);
            if (it == generic_funcs_.end()) continue;
            // Pkg-qualified mangling: cross-pkg same-base+sig produce
            // distinct symbol_names → coexist. Duplicate flagged only on
            // exact symbol_name match (same pkg, base, signature).
            if (it->second.symbol_name == info.symbol_name) {
                if (code_of(node) == la::EXTERN_FN && it->second.is_extern) {
                    decl_symbols_[info.decl_key] = info.symbol_name;
                    return;
                }
                // ADR 0061: a method of another impl of the same trait over the same head
                // (the chain is judged by check_impl_overlap_) takes a symbol of its own.
                auto owner = sym_impl_node_.find(info.symbol_name);
                if (!info.trait_name.empty() && it->second.trait_name == info.trait_name && !current_impl_node_.empty() &&
                    owner != sym_impl_node_.end() && owner->second != current_impl_node_) {
                    const std::string base = info.symbol_name;
                    for (int n = 1; generic_funcs_.find(info.symbol_name) != generic_funcs_.end(); ++n)
                        info.symbol_name = base + "$spec" + std::to_string(n);
                    break;
                }
                error(std::format("duplicate function '{}'", base_name));
                return;
            }
        }
        if (!current_impl_node_.empty() && !info.trait_name.empty()) sym_impl_node_[info.symbol_name] = current_impl_node_;
        gen_overloads.push_back(info.symbol_name);
        decl_symbols_[info.decl_key] = info.symbol_name;
        note_registered_(info, info.symbol_name, true);
        put_func_(generic_funcs_, info.symbol_name, std::move(info));
        return;
    }

    // `main` is the program entry — ld.lld looks for the bare symbol.
    // `__metacall_thunk_*` are JIT-resolved by bare name in main.cpp.
    // `#[no_mangle]` suppresses pkg+sig mangling so a fn called from
    // inline asm / extern "C" callers keeps its bare name.
    const bool no_mangle = std::exchange(pending_no_mangle_, false);
    bool is_runtime_abi = (base_name == "main" && !file_no_main_) || no_mangle ||
                          base_name.rfind("__metacall_thunk_", 0) == 0;
    auto& overloads = func_overloads_[base_name];
    if (!is_runtime_abi) {
        info.symbol_name = function_symbol_name(base_name, info);
    }
    if (!pending_link_name_.empty()) info.symbol_name = pending_link_name_;   // #[export_name = "x"]
    pending_link_name_.clear();
    // A weak definition yields to a strong one of its bare symbol, as at link: the `__logos_*`
    // shims a `#[global_allocator]` defines (ADR 0056 R2c). This program's own is emitted though an
    // archive defines the symbol (its index answers; the archive's entry may be uncollected).
    namespace dk = lir_schema::decl_keys;
    const bool bare_def = no_mangle && code_of(node) != la::EXTERN_FN;
    if (bare_def && !cur_from_binary_ && binary_symbols_ && binary_symbols_->count(info.symbol_name))
        info.fn_hints |= dk::HintOverWeak;
    bool over_weak = false;
    if (auto wit = bare_def ? funcs_.find(info.symbol_name) : funcs_.end(); wit != funcs_.end() && !wit->second.is_extern) {
        const bool weak = info.fn_hints & dk::HintWeak, was_weak = wit->second.fn_hints & dk::HintWeak;
        if (weak && !was_weak) return;
        over_weak = was_weak && !weak;
    }
    for (auto& sym : overloads) {
        auto fit = funcs_.find(sym);
        if (fit == funcs_.end() || over_weak) continue;
        if (fit->second.symbol_name == info.symbol_name) {
            if (code_of(node) == la::EXTERN_FN && fit->second.is_extern) {
                decl_symbols_[info.decl_key] = info.symbol_name;   // one extern, declared again
                return;
            }
            // ADR 0053 N7: a definition with an extern declaration's bare symbol (`#[no_mangle] fn malloc`)
            // is what the declaration resolves to at link, as in Rust; each keeps its own entry.
            if (fit->second.is_extern && is_runtime_abi) continue;
            error(std::format("duplicate function '{}'", base_name));
            return;
        }
    }

    if (std::find(overloads.begin(), overloads.end(), info.symbol_name) == overloads.end() || !over_weak)
        overloads.push_back(info.symbol_name);
    decl_symbols_[info.decl_key] = info.symbol_name;
    note_registered_(info, info.symbol_name, false);
    put_func_(funcs_, info.symbol_name, std::move(info));
}


// ---------------------------------------------------------------------------
// check_rel_column_types — deferred rel-column admissibility (ADR 0024 S1/S2).
//
// A rel is a SET of rows and its columns are join keys, so the requirement on a
// column type is that it can be hashed and compared. That used to be spelled as
// a three-name allowlist (`i64`/`str`/`bool`), which is neither the requirement
// nor extensible: it rejected `u64` — forcing every generated container
// producer to cast, so a stored `u64::MAX` arrived as `-1` — while admitting
// nothing a user could bring.
//
// `Hash` is the requirement in checkable form. The stdlib implements it for
// i8/i32/i64/u8/u32/u64/usize/bool/str and, correctly, not for floats: NaN
// breaks both the hash-key contract and the total order a join needs. A user
// type joins the query plane by deriving it — which is the extension path the
// universal query compiler is built around.
void SemaChecker::check_rel_column_types() {
    // DRAIN BEFORE JUDGING. `#[derive_hash]` synthesizes `impl Hash for T` in a
    // later metaprog round, so a check that runs while emission is still
    // pending would reject exactly the types the user asked the compiler to
    // make hashable. Nothing is lost by waiting: the round where nothing is
    // pending is the round that judges.
    if (!metaprog_pending_pkgs_.empty()) return;
    for (auto& [tdef, sigs] : trait_rels_) {
        const SemaTraitInfo* trel = trait_info(tdef);
        const std::string tname = trel ? trel->name : std::string{};
        for (auto& sig : sigs) {
            // A column typed by one of the trait's TYPE PARAMETERS names no
            // concrete type here — `trait Src<K> { rel r(k: K) }` says what the
            // shape is, and the impl says what K is. The capability is checked
            // where the answer exists: at the impl, against its trait args.
            const SemaTraitInfo* tit = trel;
            auto is_trait_param = [&](const std::string& ty) {
                if (!tit) return false;
                for (const auto& tp : tit->type_params)
                    if (tp.name == ty) return true;
                return false;
            };
            for (auto& col : sig.cols) {
                if (col.ty.empty() || is_trait_param(col.ty)) continue;
                if (rel_col_type_hashable(col.ty, defs_[tdef].package, col.node)) continue;
                // A type whose capability is still being SYNTHESIZED is not a
                // type that lacks it. `#[derive_hash] struct Sku` asks the
                // compiler for `impl Hash for Sku`, and the handler runs in a
                // later round — but this check runs ONCE, during the collect of
                // the round that fails, so it judged before the answer existed
                // and rejected exactly the type the user had asked to be made
                // hashable. The same `Sku` worked as a HashMap key in the same
                // file, which is how sharp the inconsistency was.
                //
                // ⚠ The guard above (`metaprog_pending_pkgs_`) reads as if it
                // covered this and does not: pending-ness is discovered during
                // LOWERING, one phase after this runs, so in the round that
                // matters the set is always empty. "Nothing is pending" and
                // "nothing has been examined yet" are indistinguishable there.
                // The signal that IS available here is the staged handler
                // target list, built earlier in this same collect.
                if (metaprog_annotated_types_.count(col.ty)) continue;
                // Restore the declaration's place — see TraitRelSig.
                if (!sig.file.empty()) file_ = sig.file;
                node_line_ = sig.line;
                node_span_ = 0;
                ctx_ = std::format("trait {}", tname);
                error(std::format(
                    "trait '{}': rel '{}' column '{}: {}' — a rel column type "
                    "must implement `Hash` (rows are set-deduplicated and "
                    "columns are join keys). `{}` does not; derive it with "
                    "#[derive(Hash)], or use a hashable column type",
                    tname, sig.rel, col.name, col.ty, col.ty));
            }
        }
    }
}

// check_supertrait_impls — deferred supertrait impl completeness check
//
// For every registered impl "Trait::Type", walk Trait's supertrait chain and
// verify that a corresponding impl "SuperTrait::Type" also exists.
// This is deferred (not inline in collect_impl) so that ordering within a
// file or across files does not matter.
// ---------------------------------------------------------------------------
// ── Supertrait-closure vtable layout (single source of truth) ────────────
// Flatten a trait's transitive supertrait graph into the dyn-Trait vtable slot
// order. Post-order DFS over supertraits (deepest ancestors first, deduped),
// each trait contributing its OWN methods; the root trait's own methods come
// last. A method's position here is its vtable slot index (+3 header at
// codegen). `upcast_supers` collects the transitive supertraits (every visited
// trait except the root) in the same deepest-first order — one stored
// super-vtable-pointer slot is emitted per entry after the methods, and an
// upcast `&dyn Sub → &dyn Super` indexes it by position. Both sema dispatch and
// mlir-gen's vtable builder consume this, so the ordering cannot drift.
void SemaChecker::trait_vtable_layout(
        const std::string& trait,
        std::vector<std::pair<std::string, const SemaTraitMethodInfo*>>& method_order,
        std::vector<std::string>& upcast_supers) {
    logos::compiler::StrSet seen;
    std::function<void(const std::string&)> walk = [&](const std::string& tn) {
        if (!seen.insert(tn).second) return;
        // ADV1-H: resolve scope-aware (cur_package::name first), so a trait OR a
        // SUPERTRAIT whose bare name shadows a prelude/imported one (e.g. user
        // `Sub: Add` both shadowing operators) walks the USER traits' methods,
        // not the incumbents'. No-op for non-colliding names (falls to bare).
        auto* it = find_trait_iter_scoped(tn);
        if (!it) return;
        for (auto& s : it->supertraits) {
            // Only the LANG ITEM is the methodless marker with no vtable slot.
            if (bound_is_copy_lang_item(s.trait_name, s.canonical_trait))
                continue;   // marker, no vtable
            walk(s.trait_name);
        }
        // Owners and upcast targets by identity (`pkg::Name`): a supertrait's
        // spelling can name another package's trait elsewhere (`Add`).
        const std::string id = trait_path(*it);
        if (tn != trait) upcast_supers.push_back(id);
        for (auto& m : it->methods)
            if (!m.requires_sized_self) method_order.push_back({id, &m});
    };
    walk(trait);
}

void SemaChecker::check_concrete_where_() {
    std::set<std::string> seen;   // collection may fold one clause more than once
    const std::string saved_ctx = ctx_, saved_file = file_;
    const uint32_t saved_line = node_line_;
    for (auto& w : concrete_where_) {
        const std::string id = bound_identity_(w.bound);
        if (!seen.insert(std::format("{}:{}:{}:{}", w.file, w.line, type_str(w.subject), id)).second) continue;
        if (obl::select(obl_table_now_(), obl_env_(), id, w.subject, w.bound.type_args).holds()) continue;
        ctx_ = w.ctx; file_ = w.file; node_line_ = w.line;
        error(std::format("the trait bound `{}: {}` is not satisfied (E0277)", type_display(w.subject), w.bound.trait_name));
    }
    concrete_where_.clear();
    ctx_ = saved_ctx; file_ = saved_file; node_line_ = saved_line;
}

// A type of `module_id`: its struct / enum, or an object of its trait (`Box<dyn Tr>` is Box's).
bool SemaChecker::type_local_to_module_(TypeRef t, const std::string& module_id) {
    using K = LogosType::Kind;
    auto module_of = [&](std::string_view pkg) {
        auto it = pkg_module_ids_.find(std::string(pkg));
        return it == pkg_module_ids_.end() ? std::string() : it->second;
    };
    if (!t) return false;
    auto tk = TypeRef(t).kind();
    if (tk == K::Struct || tk == K::ZonedStruct || tk == K::Enum)
        return module_of(TypeRef(t).pkg_name()) == module_id;
    if (TypeRef dp = tk != K::Ptr ? dyn_pointee_of(t) : TypeRef{}) t = dp, tk = K::UnsizedDyn;   // `&dyn Local`: `&` is fundamental
    if (tk == K::UnsizedDyn) {
        // The object's trait, by its package when the type carries one.
        std::string_view tn = TypeRef(t).trait_name();
        std::string_view tp = TypeRef(t).pkg_name();
        if (!tp.empty()) return module_of(tp) == module_id;
        if (DefId d = trait_def_of_key(tn)) return module_of(defs_[d].package) == module_id;
        if (const SemaTraitInfo* oti = resolve_trait(tn)) return module_of(oti->package) == module_id;
    }
    return false;
}

// Two impls overlap when their heads (Self and the trait's arguments) unify and
// no bound of either is provably false at that unifier: a bound on a concrete
// type that does not hold, or on a type no impl of the bound's trait can match
// (no head unifies and no compiler rule could answer). As rustc: two blankets
// whose bounds merely differ overlap. Reported at the later impl.
// The orphan rule (RFC 2451): an impl is the impl's module's to write when its
// trait is that module's, or when, reading Self then the trait's arguments, a
// type of that module comes before any uncovered type parameter. `&T`, `&mut T`,
// `Box<T>` and `Pin<T>` are fundamental: what they wrap is what counts; a trait
// object is its trait's. An archive's impls were checked where it was built.
void SemaChecker::note_receiver_decl_(TypeRef self_ty, TypeRef recv, const std::vector<TypeParam>& method_tparams) {
    if (cur_from_binary_ || !recv || !self_ty) return;
    if (!recv_seen_.insert(file_ + ":" + std::to_string(node_line_) + ":" + ctx_).second) return;
    RecvDecl d{self_ty, recv, {}, file_, ctx_, node_line_};
    for (auto& tp : method_tparams) d.method_tparams.push_back(tp.name);
    recv_decls_.push_back(std::move(d));
}

// rustc's check_method_receiver: walk `R` by `&` / `&mut` and by `Receiver::Target` (every `Deref` type is
// a `Receiver` by the blanket impl) until it is `Self`. A method's own type parameter is E0801, anything
// else E0307. A raw pointer on the way is walked as `arbitrary_self_types_pointers` does: the tag-dispatch
// and DST protocols declare such receivers (ADR 0057 U1 is reopened by that census, not applied here).
void SemaChecker::check_receivers_() {
    const std::string saved_ctx = ctx_, saved_file = file_;
    const uint32_t saved_line = node_line_;
    for (auto& d : recv_decls_) {
        TypeRef t = d.recv;
        bool ok = false, tparam = false;
        for (int depth = 0; t && depth < 16; ++depth) {
            if (types_equal(t, d.self_ty)) { ok = true; break; }
            const auto k = TypeRef(t).kind();
            if (k == LogosType::Kind::Error) { ok = true; break; }
            if (k == LogosType::Kind::TypeVar) {
                // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the method's own signature.
                const std::string tn(TypeRef(t).type_var_name());
                tparam = depth == 0 && std::ranges::count(d.method_tparams, tn) > 0;
                break;
            }
            if (k == LogosType::Kind::Ptr) { t = TypeRef(t).pointee(); continue; }
            TypeRef next = deref_target_of_(t);   // `&`, `&mut`, a fat borrow, Box, a `Deref` impl
            if (!next) next = fat_pointee_any_(t);  // a raw fat pointer, as `*const` above
            if (!next)
                if (const SemaImplInfo* ri = find_lang_impl_("receiver", t); ri && !ri->trait_type_args.empty()) {
                    StrMap<TypeRef> binds;
                    if (ri->target_typeref) unify_types(ri->target_typeref, t, binds);
                    next = subst_type_sema(ri->trait_type_args[0], SemaSubst(binds.begin(), binds.end()));
                }
            t = next;
        }
        ctx_ = d.ctx; file_ = d.file; node_line_ = d.line;
        if (tparam)
            error(std::format("invalid generic `self` parameter type: `{}` (E0801); type of `self` must not be a "
                              "method generic parameter type", type_display(d.recv)));
        else if (!ok)
            error(std::format("invalid `self` parameter type: `{}` (E0307); type of `self` must be `Self` or some "
                              "type implementing `Receiver`", type_display(d.recv)));
    }
    ctx_ = saved_ctx; file_ = saved_file; node_line_ = saved_line;
}

void SemaChecker::check_orphan_rule_() {
    using K = LogosType::Kind;
    auto module_of = [&](std::string_view pkg) {
        auto it = pkg_module_ids_.find(std::string(pkg));
        return it == pkg_module_ids_.end() ? std::string() : it->second;
    };
    std::set<std::string> seen;
    const std::string saved_ctx = ctx_, saved_file = file_;
    const uint32_t saved_line = node_line_;
    for (auto& [k, infos] : impls_all_)
        for (auto& info : infos) {
            if (info.from_binary || info.impl_node.empty() || !seen.insert(info.impl_node).second) continue;
            if (info.target_type == "&str") continue;   // the `str` alias of an impl checked as itself
            const SemaTraitInfo* ti = trait_info(info.trait_def);
            if (!ti || module_of(ti->package) == info.module_id) continue;
            auto is_param = [&](TypeRef t) {
                if (!t || TypeRef(t).kind() != K::TypeVar) return std::string();
                for (auto& tp : info.impl_type_params)
                    if (tp.name == TypeRef(t).type_var_name()) return tp.name;
                return std::string();
            };
            auto peel = [&](TypeRef t) {
                for (int n = 0; t && n < 16; ++n) {
                    auto tk = TypeRef(t).kind();
                    if ((tk == K::Ref || tk == K::MutRef) && TypeRef(t).pointee()) { t = TypeRef(t).pointee(); continue; }
                    if ((type_is_lang_item(t, "owned_box") || type_is_lang_item(t, "pin")) &&
                        !TypeRef(t).type_args().empty()) { t = TypeRef(t).type_args()[0]; continue; }
                    break;
                }
                return t;
            };
            auto local = [&](TypeRef t) { return type_local_to_module_(t, info.module_id); };
            std::vector<TypeRef> header{info.self_type ? info.self_type : info.target_typeref};
            for (auto a : info.trait_type_args) header.push_back(a);
            bool ok = false;
            std::string uncovered;
            for (auto t : header) {
                // A local wrapper is local (`Box<T>` in Box's own module); a foreign
                // fundamental one counts as what it wraps.
                TypeRef p = t;
                while (p && !local(p) && peel(p) != p) {
                    TypeRef q = TypeRef(p).kind() == K::Ref || TypeRef(p).kind() == K::MutRef
                                    ? TypeRef(p).pointee() : TypeRef(p).type_args()[0];
                    p = q;
                }
                if (local(p)) { ok = true; break; }
                if (auto n = is_param(p); !n.empty()) { uncovered = n; break; }
            }
            if (ok) continue;
            ctx_ = std::format("impl {} for {}", info.trait_name, info.target_type);
            file_ = info.file;
            node_line_ = info.line;
            if (!uncovered.empty())
                error(std::format("type parameter `{}` must be used as the type parameter for some local type: "
                                  "only traits defined in the current crate can be implemented for a type "
                                  "parameter (E0210)", uncovered));
            else
                error(std::format("only traits defined in the current crate can be implemented for types defined "
                                  "outside of the crate: impl of '{}' for '{}' (E0117)", info.trait_name,
                                  type_display(header[0])));
        }
    ctx_ = saved_ctx; file_ = saved_file; node_line_ = saved_line;
}

std::string SemaChecker::region_blind_refusal_(const obl::ImplFact& lo, const std::vector<TypeRef>& lo_args,
                                               const obl::ImplFact* up, const std::vector<TypeRef>& up_args,
                                               int depth) {
    using K = LogosType::Kind;
    const SemaImplInfo* il = obl_infos_[lo.source];
    auto bare = [](std::string_view l) { return std::string(!l.empty() && l[0] == '\'' ? l.substr(1) : l); };
    // The less specific impl's generics in the specializing one's terms.
    obl::Subst theta;
    std::vector<std::string> uvars;
    SemaSubst ren;
    if (up) {
        for (auto& g : up->generics) {
            std::string n = g + "'up";
            ren[g] = make_typevar(n);
            uvars.push_back(std::move(n));
        }
        (void)obl::heads_unify(subst_type_sema(up->self, ren), lo.self, uvars, theta);
        for (size_t k = 0; k < up_args.size() && k < lo_args.size(); ++k)
            (void)obl::heads_unify(subst_type_sema(up_args[k], ren), lo_args[k], uvars, theta);
    }
    // 1. The head names a lifetime only as a distinct generic lifetime (an elided one is one).
    // 2. No generic type parameter appears twice in the head.
    // Both relative to the less specific impl, as rustc's check_static_lifetimes /
    // check_duplicate_params: only what B puts where A has a generic counts (`impl<T: Copy> Tr<T>
    // for [T]` under `impl<T: Clone> Tr<T> for [T]` repeats nothing A did not), each A
    // generic once. With no A (clause 4's "by itself"), the whole head counts.
    std::map<std::string, int> lifetimes, params;
    std::function<void(TypeRef, int)> walk = [&](TypeRef t, int d) {
        if (!t || d > 16) return;
        if (t.kind() == K::TypeVar) {
            const std::string n(t.type_var_name());
            if (std::ranges::find(lo.generics, n) != lo.generics.end()) ++params[n];
            return;
        }
        if (std::string l = bare(t.lifetime()); !l.empty() && l != "_") ++lifetimes[l];
        for (auto& l : t.lifetime_args())
            if (std::string b = bare(l); !b.empty() && b != "_") ++lifetimes[b];
        if (t.pointee()) walk(t.pointee(), d + 1);
        if (t.elem()) walk(t.elem(), d + 1);
        for (auto a : t.type_args()) walk(a, d + 1);
        for (auto e : t.tuple_elems()) walk(e, d + 1);
    };
    if (!up) {
        walk(lo.self, 0);
        for (auto a : lo_args) walk(a, 0);
    } else {
        std::set<std::string> seen_ty, seen_lt;
        auto lt_pair = [&](std::string_view al, std::string_view bl) {
            const std::string x = bare(al), y = bare(bl);
            if (y.empty() || y == "_") return;
            if (x == "static" && y == "static") return;              // A's own `'static`
            if (!x.empty() && x != "_" && !seen_lt.insert(x).second) return;   // A repeats it
            ++lifetimes[y];
        };
        std::function<void(TypeRef, TypeRef, int)> pair = [&](TypeRef at, TypeRef bt, int d) {
            if (!at || !bt || d > 16) return;
            if (at.kind() == K::TypeVar) {
                const std::string g(at.type_var_name());
                if (std::ranges::find(uvars, g) != uvars.end()) {
                    if (seen_ty.insert(g).second) walk(bt, d);
                    return;
                }
            }
            lt_pair(at.lifetime(), bt.lifetime());
            auto al = at.lifetime_args(), bl = bt.lifetime_args();
            for (size_t k = 0; k < al.size() && k < bl.size(); ++k) lt_pair(al[k], bl[k]);
            pair(at.pointee(), bt.pointee(), d + 1);
            pair(at.elem(), bt.elem(), d + 1);
            auto ata = at.type_args(), bta = bt.type_args();
            for (size_t k = 0; k < ata.size() && k < bta.size(); ++k) pair(ata[k], bta[k], d + 1);
            auto ate = at.tuple_elems(), bte = bt.tuple_elems();
            for (size_t k = 0; k < ate.size() && k < bte.size(); ++k) pair(ate[k], bte[k], d + 1);
        };
        pair(subst_type_sema(up->self, ren), lo.self, 0);
        for (size_t k = 0; k < up_args.size() && k < lo_args.size(); ++k)
            pair(subst_type_sema(up_args[k], ren), lo_args[k], 0);
    }
    for (auto& [l, n] : lifetimes) {
        if (l == "static") return "it names the `'static` lifetime (clause 1)";
        if (n > 1) return std::format("it names the lifetime `'{}` twice (clause 1)", l);
    }
    for (auto& [p, n] : params)
        if (n > 1) return std::format("it repeats the parameter `{}` (clause 2)", p);
    auto image = [&](const std::string& g) -> TypeRef {
        auto it = theta.find(g + "'up");
        return it != theta.end() ? it->second : TypeRef{};
    };
    // 3. No outlives bound beyond the less specific impl's.
    std::set<std::string> up_outlives;
    if (up) {
        const SemaImplInfo* iu = obl_infos_[up->source];
        for (auto& tp : iu->impl_type_params)
            for (auto& l : tp.lifetime_outlives)
                if (TypeRef t = image(tp.name)) up_outlives.insert(type_str(t) + ":" + bare(l));
        for (auto& [x, y] : iu->impl_lifetime_outlives) up_outlives.insert(bare(x) + ":" + bare(y));
    }
    for (auto& tp : il->impl_type_params)
        for (auto& l : tp.lifetime_outlives)
            if (!up_outlives.count(tp.name + ":" + bare(l)))
                return std::format("it adds the outlives bound `{}: '{}` (clause 3)", tp.name, bare(l));
    for (auto& [x, y] : il->impl_lifetime_outlives)
        if (!up_outlives.count(bare(x) + ":" + bare(y)))
            return std::format("it adds the outlives bound `'{}: '{}` (clause 3)", bare(x), bare(y));
    // 4. A trait bound beyond the less specific impl's is on a region-blind trait: one
    // whose every impl satisfies 1-3 by itself.
    std::map<std::string, std::vector<std::string>> implied;
    if (up)
        for (auto& b : up->bounds)
            if (TypeRef t = image(b.param); t && t.kind() == K::TypeVar)
                implied[std::string(t.type_var_name())].push_back(b.trait);
    const obl::ImplTable& table = obl_table_now_();
    const obl::Env& env = obl_env_();
    for (auto& b : lo.bounds) {
        auto& have = implied[b.param];
        if (std::ranges::find(have, b.trait) != have.end() || obl::bounds_imply(env, have, b.trait)) continue;
        bool blind = true;
        if (auto it = region_blind_trait_.find(b.trait); it != region_blind_trait_.end()) blind = it->second;
        else {
            region_blind_trait_[b.trait] = true;   // provisional: a trait whose impls bound on itself
            blind = depth <= 4;
            for (uint32_t k : table.of(b.trait)) {
                const obl::ImplFact& f = table.at(k);
                if (!blind) break;
                if (!f.negative && !region_blind_refusal_(f, f.trait_args, nullptr, {}, depth + 1).empty()) blind = false;
            }
            region_blind_trait_[b.trait] = blind;
        }
        if (!blind)
            return std::format("its bound `{}: {}` is on a trait an impl of which depends on regions (clause 4)",
                               b.param, b.trait.substr(b.trait.rfind(':') == std::string::npos ? 0 : b.trait.rfind(':') + 1));
    }
    return {};
}

void SemaChecker::check_impl_overlap_() {
    using K = LogosType::Kind;
    const obl::ImplTable& table = obl_table_now_();
    const obl::Env& env = obl_env_();
    std::map<std::string, std::vector<uint32_t>> by_trait;
    for (uint32_t i = 0; i < table.size(); ++i) {
        const obl::ImplFact& f = table.at(i);
        // `impl Tr for str`'s facts answer last: Rust's `str` is a type of its own beside
        // `[u8]` (`impl Hash for str` and `impl<T: Hash> Hash for [T]` coexist there).
        if (f.negative || f.fallback) continue;
        by_trait[f.trait].push_back(i);
    }
    auto args_of = [&](const obl::ImplFact& f) {
        if (!f.trait_args.empty()) return f.trait_args;
        std::vector<TypeRef> args;   // omitted: the trait's defaults, read with Self = the impl's
        const SemaTraitInfo* ti = trait_info(obl_infos_[f.source]->trait_def);
        if (!ti) return args;
        SemaSubst ds{{"Self", f.self}};
        for (auto& tp : ti->type_params) {
            if (!tp.default_type) return std::vector<TypeRef>{};
            args.push_back(subst_type_sema(tp.default_type, ds));
            ds[tp.name] = args.back();
        }
        return args;
    };
    auto rule_could_answer = [&](const std::string& trait) {
        const auto& l = env.lang;
        if (trait == l.copy || trait == l.sized || trait == l.fn || trait == l.fn_mut || trait == l.fn_once) return true;
        const SemaTraitInfo* ti = trait_info(impl_trait_id(trait));
        return ti && ti->is_auto;
    };
    // An impl's generics renamed apart (`T` -> `T'…`), so two impls' unifier is one map.
    auto renaming = [&](const std::vector<std::string>& gs, std::string_view mark, std::vector<std::string>& vars) {
        SemaSubst r;
        for (auto& g : gs) {
            std::string n = g + std::string(mark);
            r[g] = make_typevar(n);
            vars.push_back(std::move(n));
        }
        return r;
    };
    auto resolved = [&](TypeRef t, const obl::Subst& u) {
        SemaSubst ss(u.begin(), u.end());
        for (int n = 0; n < 16 && t; ++n) {
            TypeRef nt = subst_type_sema(t, ss);
            if (nt == t) break;
            t = nt;
        }
        return t;
    };
    // Is a bound `param: B<args>` (names already renamed) provably false under `u`?
    // An impl whose head unifies answers only if its own bounds are not refuted in turn.
    std::function<bool(const std::vector<obl::Bound>&, const SemaSubst&, const obl::Subst&,
                       const std::vector<std::string>&, int)> refuted;
    refuted = [&](const std::vector<obl::Bound>& bounds, const SemaSubst& ren, const obl::Subst& u,
                  const std::vector<std::string>& vars, int depth) -> bool {
        for (auto& b : bounds) {
            auto rit = ren.find(b.param);
            TypeRef t = resolved(rit != ren.end() ? rit->second : make_typevar(b.param), u);
            if (!t || TypeRef(t).kind() == K::TypeVar) continue;   // still open
            std::vector<TypeRef> bargs;
            for (auto a : b.args) bargs.push_back(resolved(subst_type_sema(a, ren), u));
            if (!obl::mentions_generic(t, vars) && !(env.mentions_tv && env.mentions_tv(t))) {
                if (!obl::select(table, env, b.trait, t, bargs).holds()) return true;
                continue;
            }
            if (rule_could_answer(b.trait)) continue;
            bool some = false;
            for (uint32_t k : table.of(b.trait)) {
                const obl::ImplFact& g = table.at(k);
                if (g.negative) continue;
                std::vector<std::string> gv = vars;
                SemaSubst gr = renaming(g.generics, "\"", gv);
                obl::Subst x = u;
                if (obl::heads_unify(t, subst_type_sema(g.self, gr), gv, x) &&
                    !(depth < 3 && refuted(g.bounds, gr, x, gv, depth + 1))) { some = true; break; }
            }
            if (!some) return true;
        }
        return false;
    };
    const std::string saved_ctx = ctx_, saved_file = file_;
    const uint32_t saved_line = node_line_;
    for (auto& [trait, ids] : by_trait)
        for (size_t i = 0; i < ids.size(); ++i)
            for (size_t j = i + 1; j < ids.size(); ++j) {
                const obl::ImplFact& a = table.at(ids[i]);
                const obl::ImplFact& b = table.at(ids[j]);
                if (a.source == b.source) continue;
                const SemaImplInfo* ia = obl_infos_[a.source];
                const SemaImplInfo* ib = obl_infos_[b.source];
                if (ia->impl_node == ib->impl_node) continue;            // one impl, collected twice
                if (ia->from_binary && ib->from_binary) continue;       // checked where it was built
                std::vector<std::string> vars;
                SemaSubst ra = renaming(a.generics, "'a", vars), rb = renaming(b.generics, "'b", vars);
                obl::Subst u;
                if (!obl::heads_unify(subst_type_sema(a.self, ra), subst_type_sema(b.self, rb), vars, u)) continue;
                auto aa = args_of(a), ab = args_of(b);
                bool args_unify = aa.size() == ab.size();
                for (size_t k = 0; args_unify && k < aa.size(); ++k)
                    args_unify = obl::heads_unify(subst_type_sema(aa[k], ra), subst_type_sema(ab[k], rb), vars, u);
                if (!args_unify) continue;
                if (refuted(a.bounds, ra, u, vars, 0) || refuted(b.bounds, rb, u, vars, 0)) continue;
                // A generic is `Sized` unless it says `?Sized`: an unsized binding refutes.
                auto unsized_binding = [&](const SemaImplInfo* info, const SemaSubst& ren) {
                    for (auto& tp : info->impl_type_params) {
                        bool relaxed = false;
                        for (auto& tb : tp.bounds) relaxed = relaxed || tb.is_relaxed;
                        auto rit = ren.find(tp.name);
                        if (relaxed || rit == ren.end()) continue;
                        TypeRef t = resolved(rit->second, u);
                        if (type_is_unsized(t)) return true;
                    }
                    return false;
                };
                if (unsized_binding(ia, ra) || unsized_binding(ib, rb)) continue;
                // ADR 0061 D2: two overlapping impls one of which specializes the other
                // are a chain (any three over one type are then ordered pairwise). D1: the
                // more specific one redefines only what the other marks `default`; an
                // item the other inherits from the trait is final.
                const bool b_under = obl::specializes(table, env, b, ab, a, aa);
                if (b_under || obl::specializes(table, env, a, aa, b, ab)) {
                    const SemaImplInfo* lower = b_under ? ib : ia;
                    const SemaImplInfo* upper = b_under ? ia : ib;
                    if (lower->from_binary || !overlap_reported_.insert(upper->impl_node + "<" + lower->impl_node).second)
                        continue;
                    if (std::string why = region_blind_refusal_(b_under ? b : a, b_under ? ab : aa,
                                                                &(b_under ? a : b), b_under ? aa : ab);
                        !why.empty()) {
                        ctx_ = std::format("impl {} for {}", lower->trait_name, type_display((b_under ? b : a).self));
                        file_ = lower->file;
                        node_line_ = lower->line;
                        error(std::format("`impl {} for {}` cannot specialize `impl {} for {}`: {} (ADR 0061 D3: "
                                          "selection is region-blind)", lower->trait_name,
                                          type_display((b_under ? b : a).self), upper->trait_name,
                                          type_display((b_under ? a : b).self), why));
                        continue;
                    }
                    for (auto& [item, _] : lower->own_items) {
                        bool overridable = false;
                        for (auto& [uitem, udef] : upper->own_items) overridable = overridable || (uitem == item && udef);
                        if (overridable) continue;
                        ctx_ = std::format("impl {} for {}", lower->trait_name, type_display((b_under ? b : a).self));
                        file_ = lower->file;
                        node_line_ = lower->line;
                        error(std::format("`{}` specializes an item of `impl {} for {}`, which is not marked `default` "
                                          "(E0520)", item, upper->trait_name, type_display((b_under ? a : b).self)));
                    }
                    continue;
                }
                // Reported at the later impl (source order within a file; the
                // program's own over an archive's), naming the type both apply to.
                bool b_later = ia->from_binary || (!ib->from_binary && ia->file == ib->file && ib->line >= ia->line) ||
                               (!ib->from_binary && ia->file != ib->file);
                const SemaImplInfo* later = b_later ? ib : ia;
                const SemaImplInfo* earlier = b_later ? ia : ib;
                if (!overlap_reported_.insert(earlier->impl_node + "|" + later->impl_node).second) continue;
                TypeRef shared = resolved(subst_type_sema(b_later ? b.self : a.self, b_later ? rb : ra), u);
                if (!shared || obl::mentions_generic(shared, vars)) shared = b_later ? b.self : a.self;
                ctx_ = std::format("impl {} for {}", later->trait_name, type_display(b_later ? b.self : a.self));
                file_ = later->file;
                node_line_ = later->line;
                error(std::format("conflicting implementations of trait '{}' for type '{}' (E0119): neither impl "
                                  "specializes the other (overlapping impls must form a chain, ADR 0061)",
                                  later->trait_name, type_display(shared)));
            }
    // ADR 0061 D5: an omitted item is inherited from a less specific impl the
    // omitting one specializes, when that impl defines it.
    defer_omitted_items_ = false;
    for (auto& o : std::exchange(omitted_items_, {})) {
        bool inherited = false;
        for (uint32_t i = 0; i < table.size() && !inherited; ++i) {
            const obl::ImplFact& lo = table.at(i);
            if (lo.negative || obl_infos_[lo.source]->impl_node != o.impl_node) continue;
            for (uint32_t k : table.of(lo.trait)) {
                const obl::ImplFact& up = table.at(k);
                const SemaImplInfo* iu = obl_infos_[up.source];
                bool writes = false;
                for (auto& [n, _] : iu->own_items) writes = writes || n == o.item;
                if (writes && obl::specializes(table, env, lo, args_of(lo), up, args_of(up))) { inherited = true; break; }
            }
        }
        if (inherited) continue;
        ctx_ = o.ctx; file_ = o.file; node_line_ = o.line;
        error(std::format("impl {} for {}: missing method '{}'", o.trait_name, o.target, o.item));
    }
    ctx_ = saved_ctx; file_ = saved_file; node_line_ = saved_line;
}

// A header's `where` items whose subject is a projection (`I::Item: Clone`),
// resolved with the impl's parameters in scope.
std::vector<std::pair<TypeRef, TraitBound>> SemaChecker::read_proj_where_(writ::TinyMapView node) {
    std::vector<std::pair<TypeRef, TraitBound>> out;
    if (!node.has_key(la::WHERE)) return out;
    AnyVal wav = node.get(la::WHERE.code);
    if (wav.is_null()) return out;
    auto wmap = map_of(wav);
    if (!wmap.has_key(la::ITEMS)) return out;
    auto witems = arr_of(wmap.get(la::ITEMS.code));
    for (uint64_t i = 0; i < witems.size(); ++i) {
        auto witem = map_of(witems.get(i));
        if (code_of(witem) != la::TYPE_PARAM || !witem.has_key(la::ITEMS) || witem.has_key(la::NAME)) continue;
        if (!witem.has_key(la::TYPE) || code_of(map_of(witem.get(la::TYPE.code))) != la::ASSOC_TYPE_REF) continue;
        TypeRef subj = resolve_type(map_of(witem.get(la::TYPE.code)));
        if (!subj || TypeRef(subj).kind() == LogosType::Kind::Error) continue;
        auto inner = arr_of(witem.get(la::ITEMS.code));
        for (uint64_t j = 0; j < inner.size(); ++j) {
            auto inode = map_of(inner.get(j));
            if (code_of(inode) != la::TRAIT_BOUND) continue;
            TraitBound tb;
            tb.trait_name = trait_slot_name_(inode);
            read_trait_bound_args(inode, tb);
            resolve_bound_trait_(tb);
            out.emplace_back(subj, std::move(tb));
        }
    }
    return out;
}

// Bounds a scope assumes (on a parameter's projection) discharge `trait`
// directly or through a supertrait (Copy implies Clone, as obl_env_ says).
bool SemaChecker::assumed_bound_implies_(const std::vector<TraitBound>& assumed, const std::string& trait) {
    std::vector<const TraitBound*> work;
    for (auto& b : assumed) work.push_back(&b);
    std::unordered_set<std::string> seen;
    const auto& L = obl_env_().lang;
    while (!work.empty()) {
        const TraitBound* b = work.back();
        work.pop_back();
        std::string id = bound_identity_(*b);
        if (!seen.insert(id).second) continue;
        if (id == trait || (id == L.copy && trait == L.clone)) return true;
        if (const SemaTraitInfo* ti = b->trait_def ? trait_info(b->trait_def) : nullptr)
            for (auto& sp : ti->supertraits) work.push_back(&sp);
    }
    return false;
}

// A fn's `where` items whose subject is a concrete type (not one of `tps`, not
// Self), with a bound that mentions one of `tps` (`where X: From<T>`): what each
// call must meet once T is known. A bound with no parameter is checked once,
// at collection (check_concrete_where_).
std::vector<std::pair<TypeRef, TraitBound>> SemaChecker::read_concrete_where_(TinyMapView node,
                                                                             const std::vector<TypeParam>& tps) {
    std::vector<std::pair<TypeRef, TraitBound>> out;
    if (tps.empty() || !node.has_key(la::WHERE)) return out;
    AnyVal wav = node.get(la::WHERE.code);
    if (wav.is_null()) return out;
    auto wmap = map_of(wav);
    if (!wmap.has_key(la::ITEMS)) return out;
    auto witems = arr_of(wmap.get(la::ITEMS.code));
    for (uint64_t i = 0; i < witems.size(); ++i) {
        auto witem = map_of(witems.get(i));
        if (code_of(witem) != la::TYPE_PARAM || !witem.has_key(la::NAME) || !witem.has_key(la::ITEMS)) continue;
        const std::string tname(str_of(witem.get(la::NAME.code)));
        bool is_param = tname == "Self";
        for (auto& tp : tps) is_param = is_param || tp.name == tname;
        if (is_param) continue;
        TypeRef subj = lookup_type_by_name(tname);
        if (!subj || TypeRef(subj).kind() == LogosType::Kind::Error || !type_is_concrete(subj)) continue;
        auto bs = arr_of(witem.get(la::ITEMS.code));
        for (uint64_t b = 0; b < bs.size(); ++b) {
            auto bn = map_of(bs.get(b));
            if (code_of(bn) != la::TRAIT_BOUND) continue;
            TraitBound tb;
            tb.trait_name = trait_slot_name_(bn);
            read_trait_bound_args(bn, tb);
            resolve_bound_trait_(tb);
            bool generic = false;
            for (auto& ta : tb.type_args) generic = generic || (ta && !type_is_concrete(ta));
            if (generic) out.emplace_back(subj, std::move(tb));
        }
    }
    return out;
}

// The callee's `where X: Tr<T>` (concrete X) under this call's type arguments.
// A call from a generic body whose arguments are still parameters waits for mono.
void SemaChecker::check_concrete_where_at_call_(const std::string& callee, const SemaFuncInfo& fi,
                                                const std::vector<TypeRef>& type_args) {
    if (fi.concrete_where.empty()) return;
    SemaSubst s;
    for (size_t i = 0; i < fi.type_params.size() && i < type_args.size(); ++i)
        if (type_args[i]) s[fi.type_params[i].name] = type_args[i];
    for (auto& [subj, tb] : fi.concrete_where) {
        std::vector<TypeRef> args;
        bool open = false;
        for (auto& ta : tb.type_args) {
            TypeRef a = ta ? subst_type_sema(TypeRef(ta), s) : TypeRef(ta);
            open = open || (a && !type_is_concrete(a));
            args.push_back(a);
        }
        if (open) continue;
        // A literal's variable among the arguments selects as rustc; one still open waits for its solution.
        if (std::any_of(args.begin(), args.end(), [&](TypeRef a) { return has_lit_var_(a); })) {
            std::vector<TypeParam> tps(1);
            tps[0].name = "Self";
            TraitBound b = tb;
            b.type_args.clear();
            std::vector<TypeRef> cargs{subj};
            for (size_t k = 0; k < args.size(); ++k) {
                if (TypeRef p = lit_obligation_pick_(bound_identity_(tb), subj, args, k)) lit_solve_(args[k], p);
                tps.emplace_back().name = std::format("?w{}", k);
                b.type_args.push_back(make_typevar(tps.back().name));
                cargs.push_back(lit_zonk_(args[k]));
            }
            tps[0].bounds.push_back(std::move(b));
            check_type_bounds(callee, tps, cargs);
            continue;
        }
        if (obl::select(obl_table_now_(), obl_env_(), bound_identity_(tb), subj, args).holds()) continue;
        if (bounds_probe_) { bounds_probe_ok_ = false; continue; }
        std::string ta;
        for (size_t k = 0; k < args.size(); ++k) ta += (k ? ", " : "") + type_str(args[k]);
        error(std::format("'{}': the trait bound `{}: {}<{}>` is not satisfied, required by its where clause (E0277)",
                          callee, type_display(subj), tb.trait_name, ta));
    }
}

// An attribute on a trait / impl item: Rust's code-generation hints and lint
// levels are accepted (no observable effect here); any other attribute would be
// silently dropped on such an item, so it is refused.
void SemaChecker::check_member_attr_(TinyMapView ann) {
    const std::string nm(str_of(ann.get(la::NAME.code)));
    static const char* const ok[] = {"inline", "cold", "track_caller", "allow", "warn", "deny", "forbid",
                                     "expect", "deprecated", "doc", "must_use", "rustc_no_implicit_autorefs",
                                     "define_opaque"};
    for (auto* k : ok) if (nm == k) return;
    node_line_ = get_line(ann);
    error(std::format("attribute `#[{}]` is not supported on a trait or impl item", nm));
}

// ADR 0044 D1: the FnHint bit of `#[inline]`, `#[inline(always)]`, `#[inline(never)]`, `#[cold]`; 0 for any other
// attribute. A malformed form is refused as rustc does.
std::optional<std::string> SemaChecker::must_use_attr_(const std::vector<TinyMapView>& annots) {
    for (auto& ann : annots) {
        if (str_of(ann.get(la::NAME.code)) != "must_use") continue;
        std::string why;
        if (ann.has_key(la::VALUE.code))
            if (auto v = map_of(ann.get(la::VALUE.code)); code_of(v) == la::LIT_STR) {
                why = std::string(str_of(v.get(la::VALUE.code)));
                if (why.size() >= 2 && why.front() == '"' && why.back() == '"') why = why.substr(1, why.size() - 2);
            }
        return why;
    }
    return std::nullopt;
}

// ADR 0058 D2: the aliases `#[define_opaque(X, ..)]` names, for the next collect_fn.
void SemaChecker::read_define_opaque_(TinyMapView ann) {
    if (str_of(ann.get(la::NAME.code)) != "define_opaque" || !ann.has_key(la::ARGS.code)) return;
    auto am = map_of(ann.get(la::ARGS.code));
    if (!am.has_key(la::ITEMS.code)) return;
    auto its = arr_of(am.get(la::ITEMS.code));
    for (uint64_t k = 0; k < its.size(); ++k)
        if (auto a = map_of(its.get(k)); a.has_key(la::NAME.code))
            pending_define_opaque_.emplace_back(str_of(a.get(la::NAME.code)));
}

// A `deem` item is a fn the handler emits a round later. Its code-generation hints reach that fn (collect_fn
// reads deem_fn_hints_); the attributes any item takes are accepted; any other would be dropped on the way —
// an attribute is applied or refused, never accepted and lost — so it is refused, once, on the fresh item.
void SemaChecker::note_deem_attrs_(TinyMapView item, const std::vector<TinyMapView>& annots,
                                   std::string_view sym) {
    const bool fresh = code_of(item) == la::DEEM_DEF;
    int64_t hints = 0;
    for (auto& ann : annots) {
        const std::string nm(str_of(ann.get(la::NAME.code)));
        if (nm == "inline" || nm == "cold") { hints |= fn_hint_of_(ann); continue; }
        static const char* const ok[] = {"deem_source", "doc", "allow", "warn", "deny", "forbid", "expect",
                                         "deprecated", "cfg", "cfg_attr"};
        if (!fresh || std::ranges::find_if(ok, [&](const char* k) { return nm == k; }) != std::end(ok)) continue;
        node_line_ = get_line(ann);
        ctx_ = std::format("deem {}", str_of(item.get(la::NAME.code)));
        error(std::format("attribute `#[{}]` is not supported on a deem item", nm));
    }
    if (hints) deem_fn_hints_[cur_package_ + "$" + std::string(sym)] = hints;
}

int64_t SemaChecker::fn_hint_of_(TinyMapView ann) {
    namespace dk = lir_schema::decl_keys;
    const std::string nm(str_of(ann.get(la::NAME.code)));
    if (nm == "must_use") return dk::HintMustUse;
    if (nm == "rustc_no_implicit_autorefs") return dk::HintNoImplicitAutorefs;
    if (nm == "rustc_intrinsic") {   // rustc's, internal: the stdlib's, never a user package's
        node_line_ = get_line(ann);
        if (!cur_package_.starts_with("logos.lang.")) {
            error("the `#[rustc_intrinsic]` attribute is used to declare intrinsics as function items (E0658)");
            return 0;
        }
        return dk::HintIntrinsic;
    }
    if (nm == "linkage") {   // rustc's `#[linkage = "weak"]`, nightly-only: the stdlib's, never a user package's
        node_line_ = get_line(ann);
        if (!cur_package_.starts_with("logos.lang.") && !cur_package_.starts_with("logos.std.")) {
            error("the `linkage` attribute is experimental and not portable across platforms (E0658)");
            return 0;
        }
        auto v = ann.has_key(la::VALUE.code) ? map_of(ann.get(la::VALUE.code)) : TinyMapView{};
        if (code_of(v) == la::LIT_STR && str_of(v.get(la::VALUE.code)) == "\"weak\"") return dk::HintWeak;
        error("`#[linkage]` is supported only as `#[linkage = \"weak\"]`");
        return 0;
    }
    if (nm != "inline" && nm != "cold") return 0;
    std::vector<std::string> args;
    bool bad = ann.has_key(la::VALUE.code);
    if (ann.has_key(la::ARGS.code)) {
        auto am = map_of(ann.get(la::ARGS.code));
        if (am.has_key(la::ITEMS.code)) {
            auto its = arr_of(am.get(la::ITEMS.code));
            for (uint64_t k = 0; k < its.size(); ++k) {
                auto a = map_of(its.get(k));
                if (code_of(a) == la::ANNOT_POS || !a.has_key(la::NAME.code) || a.has_key(la::VALUE.code) ||
                    a.has_key(la::ARGS.code)) bad = true;
                else args.emplace_back(str_of(a.get(la::NAME.code)));
            }
        }
    }
    node_line_ = get_line(ann);
    if (nm == "cold") {
        if (bad || !args.empty()) error("malformed `cold` attribute input: it takes no arguments");
        return dk::HintCold;
    }
    if (bad || args.size() > 1) { error("expected one argument to `#[inline]` (E0534)"); return 0; }
    if (args.empty()) return dk::HintInline;
    if (args[0] == "always") return dk::HintAlways;
    if (args[0] == "never") return dk::HintNever;
    error(std::format("invalid argument `{}` to `#[inline]`: expected `always` or `never` (E0535)", args[0]));
    return 0;
}

// The impl header's `where` bounds on a projection discharge `proj: trait`
// directly or through a supertrait (Copy implies Clone, as obl_env_ says).
bool SemaChecker::proj_where_holds_(const SemaImplInfo& impl, TypeRef proj, const std::string& trait) {
    std::vector<const TraitBound*> work;
    for (auto& [subj, tb] : impl.proj_where)
        if (types_equal(subj, proj)) work.push_back(&tb);
    std::unordered_set<std::string> seen;
    const auto& L = obl_env_().lang;
    while (!work.empty()) {
        const TraitBound* b = work.back();
        work.pop_back();
        std::string id = bound_identity_(*b);
        if (!seen.insert(id).second) continue;
        if (id == trait || (id == L.copy && trait == L.clone)) return true;
        if (const SemaTraitInfo* ti = b->trait_def ? trait_info(b->trait_def) : nullptr)
            for (auto& s : ti->supertraits) work.push_back(&s);
    }
    return false;
}

void SemaChecker::check_supertrait_impls() {
    // Bug 5: Validate that all supertrait names refer to known traits.
    // This pass must iterate over traits_ (not impls_) so that traits defined
    // but never implemented are also checked — check_supertrait_impls via impls_
    // would silently miss them.
    for (auto& [tname_def, tinfo] : traits_) {
            // ⚠ The trait's own NAME: the assoc-type / assoc-const / impl key
            // spaces are composed from the spelling at the impl (collect_impl),
            // so a path here would miss every one of them. (Those key spaces
            // move to identities in a later step of #438.)
            const std::string& tname = tinfo.name;
        for (auto& super : tinfo.supertraits) {
            if (bound_is_copy_lang_item(super.trait_name,
                                        super.canonical_trait)) continue;
            if (!trait_info(super.trait_def)) {
                ctx_ = std::format("trait {}", tname);
                error(std::format("trait {}: unknown supertrait '{}'",
                                  tname, super.trait_name));
            }
        }
    }

    // E0391: a trait reachable from itself through its supertraits (`trait A: B`,
    // `trait B: A`). Reported once per cycle, at the trait the walk entered it by.
    {
        std::set<const SemaTraitInfo*> reported;
        for (auto& [tname_def, tinfo] : traits_) {
            if (reported.count(&tinfo)) continue;
            std::vector<const SemaTraitInfo*> path;
            std::set<const SemaTraitInfo*> on_path;
            std::function<bool(const SemaTraitInfo*)> dfs = [&](const SemaTraitInfo* t) -> bool {
                if (on_path.count(t)) return t == &tinfo;
                if (path.size() > 64) return false;
                path.push_back(t); on_path.insert(t);
                for (auto& sp : t->supertraits) {
                    const SemaTraitInfo* st = sp.trait_def ? trait_info(sp.trait_def) : nullptr;
                    if (st && dfs(st)) return true;
                }
                path.pop_back(); on_path.erase(t);
                return false;
            };
            if (dfs(&tinfo)) {
                std::string chain;
                for (auto* t : path) { chain += t->name; chain += " -> "; reported.insert(t); }
                chain += tinfo.name;
                ctx_ = std::format("trait {}", tinfo.name);
                error(std::format("cycle detected when computing the supertraits of `{}`: {} (E0391)",
                                  tinfo.name, chain));
            }
        }
    }


    // Every impl of a trait implies its supertraits' impls for the same Self:
    // C-OBL is asked with the impl's own bounds as the parameter environment
    // (`impl<T: Super> Child for T` discharges `T: Super` by its bound; a
    // generic `impl<T: B> Child for Vec<T>` needs `Vec<T>: Super` under `T: B`).
    for (auto& [key, impl] : impls_) {
        const std::string& tname  = impl.trait_name;
        const std::string& target = impl.target_type;
        // B-mv-02: resolve the impl's OWN trait (captured canonically at collect
        // time), not whatever same-name trait holds the bare slot.
        auto* tit = impl.trait_def ? trait_info(impl.trait_def)
                                   : resolve_trait(tname);
        if (!tit) continue;
        const TypeRef self = impl.self_type ? impl.self_type : impl.target_typeref;
        if (!self || impl.is_negative) continue;
        ctx_ = std::format("impl {} for {}", tname, target);  // set once per impl
        auto saved_bounds = current_type_bounds_;
        for (auto& tp : impl.impl_type_params) current_type_bounds_[tp.name] = tp.bounds;
        for (auto& super : tit->supertraits) {
            // Only the LANG ITEM is exempt from supertrait impl parity.
            if (bound_is_copy_lang_item(super.trait_name,
                                        super.canonical_trait)) continue;
            if (!super.trait_def || !trait_info(super.trait_def)) continue;  // reported above
            if (obl::select(obl_table_now_(), obl_env_(), defs_.path(super.trait_def), self, {}).holds())
                continue;
            // A metaprogram round may still owe the impl (`#[derive_clone]` on
            // the target is a pending metacall): the final strict sema decides.
            if (metaprog_mode_) continue;
            error(std::format("impl {} for {}: missing impl {} for {} (required by supertrait)",
                              tname, target, super.trait_name, target));
        }
        // The impl's associated types satisfy the trait's bounds on them
        // (`type Item: Clone;` with `type Item = X;` needs `X: Clone`), the
        // bounds read with this impl's Self and trait arguments (rustc E0277).
        SemaSubst tsub;
        tsub["Self"] = self;
        for (size_t ti = 0; ti < tit->type_params.size() && ti < impl.trait_type_args.size(); ++ti)
            if (impl.trait_type_args[ti]) tsub[tit->type_params[ti].name] = impl.trait_type_args[ti];
        for (auto& at : tit->assoc_types) {
            if (at.bounds.empty() || !at.type_params.empty()) continue;
            TypeRef bound_ty;
            for (auto& item : impl.assoc_types)
                if (item.name == at.name) { bound_ty = item.type; break; }
            if (!bound_ty) continue;
            for (auto& tb : at.bounds) {
                if (bound_identity_(tb) == obl_env_().lang.sized) continue;
                std::vector<TypeRef> targs;
                for (auto& ta : tb.type_args)
                    targs.push_back(ta ? subst_type_sema(TypeRef(ta), tsub) : TypeRef(ta));
                if (obl::select(obl_table_now_(), obl_env_(), bound_identity_(tb), bound_ty, targs).holds())
                    continue;
                if (TypeRef(bound_ty).kind() == LogosType::Kind::AssocType &&
                    proj_where_holds_(impl, bound_ty, bound_identity_(tb)))
                    continue;
                if (metaprog_mode_) continue;
                std::string shown = tb.trait_name;
                for (size_t ai = 0; ai < targs.size(); ++ai)
                    shown += std::format("{}{}", ai ? ", " : "<", targs[ai] ? type_display(targs[ai]) : "_");
                if (!targs.empty()) shown += ">";
                error(std::format("the trait bound `{}: {}` is not satisfied, required by the bound on `{}::{}` (E0277)",
                                  type_display(bound_ty), shown, tname, at.name));
            }
        }
        current_type_bounds_ = std::move(saved_bounds);
    }
}

// `impl Drop for X` well-formedness: E0120 / E0366 / E0367 / E0277. PROBES.md 2026-09-02u §2.
void SemaChecker::check_drop_impl_wf(const std::string& target, TypeRef target_resolved,
                                     const std::vector<TypeParam>& impl_tps, TinyMapView node) {
    const std::string src = target_resolved ? type_display(target_resolved) : target;
    std::string bt = target;
    if (auto d = bt.find('$'); d != std::string::npos) bt = bt.substr(0, d);
    auto [sp, ss] = find_struct_by_name(bt);
    auto [dp, ds] = find_datatype_by_name(bt);
    auto [ep, ei] = find_enum_by_name(bt);
    if (logos::probe::census_armed()) logos::probe::census("dropwf.arrival");
    const SemaStructInfo* si = ss ? ss : ds;
    const std::string owner = ss ? sp : ds ? dp : ei ? ep : std::string();
    if ((!si && !ei) || owner != cur_package_) {
        if (logos::probe::census_armed()) logos::probe::census("dropwf.e0120");
        error(std::format("impl Drop for {}: the `Drop` trait may only be implemented for local structs, enums, and unions (E0120)", src));
        return;
    }
    std::vector<std::string> arg_names;
    if (target_resolved)
        for (auto a : TypeRef(target_resolved).type_args()) {
            if (!a) continue;
            auto k = TypeRef(a).kind();
            const bool param = k == LogosType::Kind::TypeVar || k == LogosType::Kind::ConstVar ||
                               k == LogosType::Kind::CfgSlotType;
            std::string nm = param ? std::string(TypeRef(a).type_var_name()) : std::string();
            if (!param || std::find(arg_names.begin(), arg_names.end(), nm) != arg_names.end()) {
                if (logos::probe::census_armed()) logos::probe::census("dropwf.e0366");
                error(std::format("impl Drop for {}: `Drop` impls cannot be specialized (E0366)", src));
                return;
            }
            arg_names.push_back(nm);
        }
    const std::vector<TypeParam>& def_tps = si ? si->type_params : ei->type_params;
    if (arg_names.empty() || arg_names.size() != def_tps.size()) return;
    std::vector<TypeParam> itps = impl_tps;
    fold_where_bounds(node, itps);
    for (auto& tp : itps) finalize_relaxed_bounds(tp);
    // impl parameter name -> the definition's parameter it stands for
    SemaSubst ren;
    for (size_t j = 0; j < arg_names.size(); ++j) ren[arg_names[j]] = make_typevar(def_tps[j].name);
    // KEY-IDENTITY: `Sized` is the compiler's own marker (finalize_relaxed_bounds intercepts it by name).
    auto is_sized = [](const TraitBound& b) { return b.trait_name == "Sized"; };
    auto render = [&](const TraitBound& b, bool ident) {
        std::string k = ident ? (!b.identity_trait.empty() ? b.identity_trait
                               : !b.canonical_trait.empty() ? b.canonical_trait : b.trait_name)
                              : b.trait_name;
        if (b.type_args.empty() && b.assoc_eqs.empty()) return k;
        k += "<";
        for (size_t i = 0; i < b.type_args.size(); ++i)
            k += (i ? ", " : "") + (b.type_args[i] ? type_str(subst_type_sema(b.type_args[i], ren)) : std::string("?"));
        for (auto& ae : b.assoc_eqs)
            k += (k.back() == '<' ? "" : ", ") + ae.first + " = " + (ae.second ? type_str(subst_type_sema(ae.second, ren)) : std::string("?"));
        return k + ">";
    };
    // a bound set with its supertraits, as identity keys
    auto elaborate = [&](const std::vector<TraitBound>& bs) {
        std::set<std::string> out; std::vector<TraitBound> work(bs.begin(), bs.end());
        while (!work.empty()) {
            TraitBound b = std::move(work.back()); work.pop_back();
            if (b.is_relaxed || is_sized(b)) continue;
            if (!out.insert(render(b, true)).second) continue;
            if (auto* it = find_trait_iter_scoped(b.trait_name); it)
                for (auto& sb : it->supertraits) work.push_back(sb);
        }
        return out;
    };
    for (size_t j = 0; j < arg_names.size(); ++j) {
        const TypeParam* itp = nullptr;
        for (auto& tp : itps) if (tp.name == arg_names[j]) { itp = &tp; break; }
        if (!itp) continue;
        const TypeParam& dtp = def_tps[j];
        if (itp->implicit_sized && !dtp.implicit_sized && !itp->is_const) {
            if (logos::probe::census_armed()) logos::probe::census("dropwf.e0367");
            error(std::format("impl Drop for {}: `{}: Sized` is required by the `Drop` impl but not by `{}` (E0367)", src, dtp.name, bt));
            return;
        }
        auto dset = elaborate(dtp.bounds);
        for (auto& b : itp->bounds) {
            if (b.is_relaxed || is_sized(b)) continue;
            if (dset.count(render(b, true))) continue;
            if (logos::probe::census_armed()) logos::probe::census("dropwf.e0367");
            error(std::format("impl Drop for {}: `{}: {}` is required by the `Drop` impl but not by `{}` (E0367)", src, dtp.name, render(b, false), bt));
            return;
        }
        auto iset = elaborate(itp->bounds);
        for (auto& b : dtp.bounds) {
            if (b.is_relaxed || is_sized(b)) continue;
            if (iset.count(render(b, true))) continue;
            if (logos::probe::census_armed()) logos::probe::census("dropwf.e0277");
            error(std::format("impl Drop for {}: the trait bound `{}: {}` is not satisfied; required by a bound in `{}` (E0277)", src, dtp.name, render(b, false), bt));
            return;
        }
    }
}
} // namespace logos::compiler
