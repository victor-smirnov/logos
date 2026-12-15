// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R7e-2b: a path is an EL expression, parsed by the parser peg_gen_cpp
// generates from el.peg (the grammar Writ/Logos mem.writ.path parses with); the
// walk covers the path subset: a root name, `.key` steps, `[n]` integer indices
// and `["key"]` map keys (R7e-2b-2: a key that is no identifier).
#include <logos/writ/path.hpp>
#include <logos/writ/document.hpp>

#include "el_parser.hpp"
#include "el_ir.hpp"

namespace logos::writ {
namespace {

using namespace el_ir;

AnyVal field(const Object& n, uint8_t k) { auto f = n.get(k); return f ? f->tagged() : AnyVal{}; }
size_t soff(const Object& n) { auto f = n.get(soff_field(n)); return f ? size_t(f->as_i64().value_or(0)) : 0; }

// Err(offset) outside the subset; a value or nullopt otherwise.
std::expected<MaybeObject, size_t> walk(const Object& v, const Object& e, MemHolder* tree) {
    if (code(e) == kSField) {
        MaybeObject cur = v;
        if (AnyVal b = field(e, 0); !b.is_null()) {
            auto r = walk(v, Object(b, tree), tree);
            if (!r || !*r) return r;
            cur = *r;
        }
        auto key = e.get(uint8_t(1));
        if (!cur->is_map() || !key || !key->is_string()) return MaybeObject{};
        return cur->get(*key->as_str());
    }
    if (code(e) == kSIndex) {
        const Object k(field(e, 1), tree);
        auto lv = code(k) == kSLit ? k.get(uint8_t(0)) : std::nullopt;
        if (lv && lv->is_string()) {                    // `a["k"]`: a map key, its literal's value
            std::string key;
            if (!el_str_unescape(*lv->as_str(), key)) return std::unexpected(soff(k));
            auto r = walk(v, Object(field(e, 0), tree), tree);
            if (!r || !*r) return r;
            return (*r)->is_map() ? (*r)->get(key) : MaybeObject{};
        }
        int64_t idx = -1;
        if (lv && lv->is_int()) idx = lv->as_i64().value_or(-1);
        if (idx < 0) return std::unexpected(soff(k));   // also a literal past i64 (poisoned to i64::MIN)
        auto r = walk(v, Object(field(e, 0), tree), tree);
        if (!r || !*r) return r;
        return (*r)->is_array() ? (*r)->at(uint64_t(idx)) : MaybeObject{};
    }
    return std::unexpected(soff(e));
}

} // namespace

std::expected<MaybeObject, size_t> search(const Object& v, std::string_view p) noexcept {
    auto doc = make_doc(4096);
    if (!doc) return std::unexpected(size_t{0});
    el::ElParser parser(p, *doc);
    AnyVal root = parser.parse_expr();
    if (root.is_null() || !parser.at_eof()) {
        std::string_view far = parser.furthest_text();
        if (far.data() < p.data() || far.data() > p.data() + p.size()) return std::unexpected(size_t{0});
        return std::unexpected(size_t(far.data() - p.data()) + far.size());
    }
    return walk(v, Object(root, doc->holder()), doc->holder());
}

} // namespace logos::writ
