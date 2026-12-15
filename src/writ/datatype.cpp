// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R11f: datatype declarations (see logos/writ/datatype.hpp). The tree is
// datatype.peg's; an integer stays its token until checked and spelled here, as
// logos.mem.writ.datatype does on the Logos side.
#include <logos/writ/datatype.hpp>

#include "datatype_parser.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace logos::writ::datatype {

namespace {

namespace A = datatype_ast;

int64_t code_of(const Object& node) {
    auto c = node.get(uint8_t(A::CODE.code));
    return c ? c->as_i64().value_or(-1) : -1;
}

Object field(const Object& node, A::Key key) {
    auto f = node.get(uint8_t(key.code));
    return f ? *f : Object{};
}

std::string text(const Object& node, A::Key key) {
    auto s = field(node, key).as_str();
    return s ? std::string(*s) : std::string();
}

std::vector<Object> items(const Object& node, A::Key key = A::ITEMS) {
    std::vector<Object> out;
    Object arr = field(node, key);
    if (!arr.is_array()) return out;
    for (uint64_t i = 0; i < arr.size(); i++) {
        if (auto e = arr.at(i)) out.push_back(*e);
    }
    return out;
}

bool is(const Object& node, A::Code code) { return code_of(node) == code.code; }

// An integer token: Hermes's eight kinds by suffix, each with its spelling.
struct IntKind { std::string_view suffix; bool is_signed; unsigned bits; std::string_view spelled; };
constexpr IntKind kKinds[] = {
    {"ull", false, 64, "ull"}, {"ul", false, 64, "ull"}, {"_u64", false, 64, "ull"},
    {"_u32", false, 32, "u"}, {"_u16", false, 16, "_u16"}, {"_u8", false, 8, "_u8"},
    {"ll", true, 64, "ll"}, {"_s64", true, 64, "ll"}, {"_s32", true, 32, ""},
    {"_s16", true, 16, "_s16"}, {"_s8", true, 8, "_s8"},
    {"u", false, 32, "u"},
};

// The canonical spelling of an integer token, or nullopt when Hermes refused it.
std::optional<std::string> spell_int(std::string_view tok) {
    const IntKind* kind = nullptr;
    for (const auto& k: kKinds) {
        if (tok.size() > k.suffix.size() && tok.ends_with(k.suffix)) { kind = &k; break; }
    }
    static constexpr IntKind kPlain{"", true, 32, ""};
    if (!kind) kind = &kPlain;
    std::string_view body = tok.substr(0, tok.size() - kind->suffix.size());

    bool neg = false;
    if (!body.empty() && (body[0] == '-' || body[0] == '+')) {
        if (!kind->is_signed) return std::nullopt;          // an unsigned literal has no sign
        neg = body[0] == '-';
        body.remove_prefix(1);
    }
    if (body.empty()) return std::nullopt;

    unsigned base = 10;
    if (!kind->is_signed) {
        if (body.starts_with("0x")) { base = 16; body.remove_prefix(2); }
        else if (body.starts_with("0b")) { base = 2; body.remove_prefix(2); }
        else if (body.size() > 1 && body[0] == '0') { base = 8; body.remove_prefix(1); }
    }
    else if (body.starts_with("0x") || body.starts_with("0b")) {
        return std::nullopt;                                 // signed literals are decimal
    }
    if (body.empty()) return std::nullopt;

    unsigned __int128 v = 0;
    for (char c: body) {
        unsigned d;
        if (c >= '0' && c <= '9') d = unsigned(c - '0');
        else if (c >= 'a' && c <= 'f') d = unsigned(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = unsigned(c - 'A' + 10);
        else return std::nullopt;
        if (d >= base) return std::nullopt;
        v = v * base + d;
        if (v > (unsigned __int128)UINT64_MAX + 1) return std::nullopt;
    }

    unsigned __int128 limit = kind->is_signed
        ? ((unsigned __int128)1 << (kind->bits - 1)) - (neg ? 0 : 1)
        : ((unsigned __int128)1 << kind->bits) - 1;
    if (v > limit) return std::nullopt;

    std::string digits;
    if (v == 0) digits = "0";
    for (unsigned __int128 x = v; x > 0; x /= 10) digits.insert(digits.begin(), char('0' + int(x % 10)));
    std::string out = (neg && v != 0) ? "-" + digits : digits;
    out += kind->spelled;
    return out;
}

// Every integer of the tree is one Hermes accepted.
bool ints_valid(const Object& node) {
    if (node.is_array()) {
        for (uint64_t i = 0; i < node.size(); i++) {
            if (auto e = node.at(i); e && !ints_valid(*e)) return false;
        }
        return true;
    }
    if (!node.is_tiny_map()) return true;
    if (is(node, A::P_INT) || is(node, A::A_INT)) return spell_int(text(node, A::VALUE)).has_value();
    for (A::Key k: {A::NAME, A::PARAMS, A::TAIL, A::ITEMS, A::PTRS, A::REFS}) {
        if (!ints_valid(field(node, k))) return false;
    }
    return true;
}

std::string spell_bool(const Object& node) {
    Object v = field(node, A::VALUE);
    if (auto b = v.as_bool()) return *b ? "true" : "false";
    auto i = v.as_i64();
    return i && *i ? "true" : "false";
}

std::string spell_name(const Object& name) {
    if (is(name, A::BASIC)) return text(name, A::NAME);
    std::string out;
    for (const Object& id: items(name)) {
        if (!out.empty()) out += "::";
        out += text(id, A::NAME);
    }
    return out;
}

void spell(std::string& out, const Object& dt, bool cxx);

void spell_param(std::string& out, const Object& p, bool cxx) {
    if (is(p, A::DATATYPE)) spell(out, p, cxx);
    else if (is(p, A::P_BOOL)) out += spell_bool(p);
    else out += *spell_int(text(p, A::VALUE));
}

void spell_quals(std::string& out, const Object& quals) {
    bool is_const = !field(quals, A::CONST).is_null();
    bool is_volatile = !field(quals, A::VOLATILE).is_null();
    size_t refs = 0;
    for (const Object& p: items(quals, A::PTRS)) {
        if (!is(p, A::PTR)) continue;
        if (!field(p, A::CONST).is_null()) out += " const";
        if (!field(p, A::VOLATILE).is_null()) out += " volatile";
        out += "*";
    }
    Object ref = field(quals, A::REFS);
    if (ref.is_tiny_map()) {
        is_const = is_const || !field(ref, A::CONST).is_null();
        is_volatile = is_volatile || !field(ref, A::VOLATILE).is_null();
        refs = items(ref).size();
    }
    if (is_const) out += " const";
    if (is_volatile) out += " volatile";
    out.append(refs, '&');
}

void spell(std::string& out, const Object& dt, bool cxx) {
    out += spell_name(field(dt, A::NAME));
    Object params = field(dt, A::PARAMS);
    if (params.is_tiny_map()) {
        out += "<";
        bool first = true;
        for (const Object& p: items(params)) {
            if (!first) out += cxx ? ", " : ",";
            first = false;
            spell_param(out, p, cxx);
        }
        out += ">";
    }
    Object tail = field(dt, A::TAIL);
    if (is(tail, A::CTOR)) {
        auto args = items(tail);
        if (!cxx && !args.empty()) {
            out += "(";
            for (size_t i = 0; i < args.size(); i++) {
                if (i) out += ",";
                out += is(args[i], A::A_BOOL) ? spell_bool(args[i]) : *spell_int(text(args[i], A::VALUE));
            }
            out += ")";
        }
    }
    else if (is(tail, A::QUALS)) {
        spell_quals(out, tail);
    }
}

} // namespace

std::expected<Datatype, std::string> Datatype::parse(std::string_view text) {
    DatatypeParser p(text);
    auto doc = std::make_shared<WritCtr>(p.parse_datatype());
    if (doc->is_null() || doc->root().is_null() || !p.at_eof())
        return std::unexpected(std::string("datatype: not a datatype declaration: ") + std::string(text));
    Object root = doc->root_object();
    if (!ints_valid(root))
        return std::unexpected(std::string("datatype: an integer parameter out of its kind: ") + std::string(text));
    return Datatype(std::move(doc), root);
}

std::string Datatype::to_string() const { std::string s; spell(s, node_, false); return s; }
std::string Datatype::to_cxx_string() const { std::string s; spell(s, node_, true); return s; }
std::string Datatype::name() const { return spell_name(field(node_, A::NAME)); }

size_t Datatype::param_count() const {
    Object params = field(node_, A::PARAMS);
    return params.is_tiny_map() ? items(params).size() : 0;
}

bool Datatype::param_is_type(size_t i) const {
    auto ps = items(field(node_, A::PARAMS));
    return i < ps.size() && is(ps[i], A::DATATYPE);
}

Datatype Datatype::param_type(size_t i) const {
    auto ps = items(field(node_, A::PARAMS));
    return Datatype(doc_, i < ps.size() && is(ps[i], A::DATATYPE) ? ps[i] : Object{});
}

std::string Datatype::param_value(size_t i) const {
    auto ps = items(field(node_, A::PARAMS));
    if (i >= ps.size() || is(ps[i], A::DATATYPE)) return {};
    std::string s;
    spell_param(s, ps[i], false);
    return s;
}

bool Datatype::has_constructor() const { return constructor_size() > 0; }

size_t Datatype::constructor_size() const {
    Object tail = field(node_, A::TAIL);
    return is(tail, A::CTOR) ? items(tail).size() : 0;
}

std::string Datatype::constructor_arg(size_t i) const {
    Object tail = field(node_, A::TAIL);
    auto args = is(tail, A::CTOR) ? items(tail) : std::vector<Object>{};
    if (i >= args.size()) return {};
    return is(args[i], A::A_BOOL) ? spell_bool(args[i]) : *spell_int(text(args[i], A::VALUE));
}

} // namespace logos::writ::datatype
