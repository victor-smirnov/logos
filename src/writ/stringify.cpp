// Logos project — https://github.com/victor-smirnov/logos

#include <logos/writ/stringify.hpp>
#include <logos/writ/type_tag.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/ordered_map.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/typed_array.hpp>
#include <logos/writ/map.hpp>
#include <logos/writ/compound_types.hpp>
#include <logos/writ/external_ref.hpp>
#include <logos/writ/row.hpp>
#include <logos/writ/user_datatype.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>
#include <algorithm>
#include <utility>

namespace logos::writ {
namespace {

void str_av(AnyVal av, std::string& out);

// The first type code of the stringify in progress that has no text: no kind Writ
// lays out and no registered user datatype (ADR 0062 R11g). `?` holds its place.
thread_local bool t_refused = false;
thread_local uint64_t t_refused_code = 0;
void refuse(uint64_t code, std::string& out) {
    if (!t_refused) { t_refused = true; t_refused_code = code; }
    out += '?';
}

void quote(std::string_view s, std::string& out) {
    out += '"';
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\t': out += "\\t";  break;
        case '\r': out += "\\r";  break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8]; std::snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf;
            } else out += c;
        }
    }
    out += '"';
}

// A float as Rust's `{:?}` writes it (ADR 0062 U5), the algorithm of the Logos
// runtime's logos_fmt_f64_rust (stdlib/rt/fmt_native.c), so both sides print the
// same digits: the shortest decimal that reads back to the same value, `.0` on an
// integral value, scientific when the decimal exponent is >= 16 or < -4, `NaN`,
// `inf`, `-inf`.
void shortest(double x, bool is_f32, char* digits, int* exp10) {
    char tmp[64];
    const int maxp = is_f32 ? 9 : 17;
    for (int p = 1; p <= maxp; ++p) {
        std::snprintf(tmp, sizeof tmp, "%.*e", p - 1, x);
        const bool ok = is_f32 ? (std::strtof(tmp, nullptr) == float(x)) : (std::strtod(tmp, nullptr) == x);
        if (ok || p == maxp) break;
    }
    int k = 0;
    const char* c = tmp;
    for (; *c && *c != 'e'; ++c) if (*c >= '0' && *c <= '9') digits[k++] = *c;
    while (k > 1 && digits[k - 1] == '0') --k;
    digits[k] = 0;
    *exp10 = (*c == 'e') ? std::atoi(c + 1) : 0;
}
std::string fmt_float(double x, bool is_f32) {
    std::string out;
    if (std::isnan(x)) return "NaN";
    if (std::signbit(x)) { out += '-'; x = -x; }
    if (std::isinf(x)) return out + "inf";
    if (x == 0.0) return out + "0.0";
    char d[32]; int e;
    shortest(x, is_f32, d, &e);
    const int nd = int(std::strlen(d));
    if (e >= 16 || e < -4) {
        out += d[0];
        if (nd > 1) { out += '.'; out.append(d + 1, nd - 1); }
        out += 'e'; out += std::to_string(e);
        return out;
    }
    if (e >= 0) {
        for (int i = 0; i <= e; ++i) out += i < nd ? d[i] : '0';
        if (nd > e + 1) { out += '.'; out.append(d + e + 1, nd - e - 1); }
        else out += ".0";
    } else {
        out += "0.";
        out.append(size_t(-e - 1), '0');
        out.append(d, nd);
    }
    return out;
}

bool is_ident(std::string_view s) {
    if (s.empty()) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        if (!(alpha || (i > 0 && c >= '0' && c <= '9'))) return false;
    }
    return true;
}
// A name (`$p`, `@Name`): bare when an identifier, quoted otherwise.
void name(std::string_view s, std::string& out) { if (is_ident(s)) out += s; else quote(s, out); }

const char* typed_name(uint64_t t) {
    switch (t) {
    case tc::ARRAY_U8: return "U8";   case tc::ARRAY_U16: return "U16";
    case tc::ARRAY_U32: return "U32"; case tc::ARRAY_U64: return "U64";
    case tc::ARRAY_I8: return "I8";   case tc::ARRAY_I16: return "I16";
    case tc::ARRAY_I32: return "I32"; case tc::ARRAY_I64: return "I64";
    case tc::ARRAY_F32: return "F32"; case tc::ARRAY_F64: return "F64";
    case tc::MAP_I32: return "I32";   case tc::MAP_U32: return "U32";
    case tc::MAP_I64: return "I64";   default: return "U64";
    }
}

template <typename T>
void str_typed_array(const uint8_t* obj, uint64_t t, std::string& out) {
    auto* a = reinterpret_cast<const TypedArray<T>*>(obj);
    out += '<'; out += typed_name(t); out += "> [";
    for (uint64_t i = 0; i < a->size(); ++i) {
        if (i) out += ", ";
        if constexpr (std::is_floating_point_v<T>) out += fmt_float(a->get(i), std::is_same_v<T, float>);
        else out += std::to_string(a->get(i));
    }
    out += ']';
}
// Keys ascending (U1): one map, one text, whatever its insertion order.
template <typename K>
void str_typed_map(const uint8_t* obj, uint64_t t, std::string& out) {
    auto* m = reinterpret_cast<const TypedMap<K>*>(obj);
    std::vector<std::pair<K, AnyVal>> es;
    m->for_each([&](K key, AnyVal val) { es.emplace_back(key, val); });
    std::sort(es.begin(), es.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    out += '<'; out += typed_name(t); out += ", AnyVal> {";
    for (size_t i = 0; i < es.size(); ++i) {
        if (i) out += ", ";
        out += std::to_string(es[i].first); out += ": "; str_av(es[i].second, out);
    }
    out += '}';
}

void str_obj(const uint8_t* obj, std::string& out) {
    uint64_t tag = TypeTag::read_before(obj).type_code();
    switch (tag) {
    case tc::STRING: quote(reinterpret_cast<const ArenaString*>(obj)->view(), out); break;
    case tc::ARRAY: {
        auto* a = reinterpret_cast<const ObjectArray*>(obj);
        out += '[';
        for (uint64_t i = 0; i < a->size(); ++i) { if (i) out += ", "; str_av(a->get(i), out); }
        out += ']'; break;
    }
    case tc::MAP: {
        // Keys in byte order (U1): ObjectMap is hash-ordered.
        auto* m = reinterpret_cast<const ObjectMap*>(obj);
        std::vector<std::pair<std::string_view, AnyVal>> entries;
        m->for_each([&](std::string_view k, AnyVal v) { entries.emplace_back(k, v); });
        std::sort(entries.begin(), entries.end(),
                  [](const auto& x, const auto& y) { return x.first < y.first; });
        out += '{';
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i) out += ", ";
            quote(entries[i].first, out); out += ": "; str_av(entries[i].second, out);
        }
        out += '}'; break;
    }
    case tc::ORDMAP: {   // in stored order: the order is the value
        auto* m = reinterpret_cast<const OrderedMap*>(obj);
        out += m->sorted_pg() ? "<Ordered pg> {" : "<Ordered> {";
        bool first = true;
        m->for_each([&](std::string_view k, AnyVal v) {
            if (!first) out += ", ";
            first = false;
            quote(k, out); out += ": "; str_av(v, out);
        });
        out += '}'; break;
    }
    case tc::TINYMAP: {
        auto* t = reinterpret_cast<const TinyObjectMap*>(obj);
        out += "<Tiny";
        if (t->schema_type_code() != 0) { out += ' '; out += std::to_string(t->schema_type_code()); }
        out += "> {"; bool first = true;
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k)
            if (t->has_key(k)) {
                if (!first) out += ", "; first = false;
                out += std::to_string(k); out += ": "; str_av(t->get(k), out);
            }
        out += '}'; break;
    }
    case tc::DECIMAL: {
        // The coefficient's digits with the point `scale` from the right, suffix m.
        auto* d = reinterpret_cast<const Decimal*>(obj);
        std::string digits = std::to_string(d->coefficient());
        const size_t sc = d->scale();
        if (digits.size() <= sc) digits.insert(0, sc + 1 - digits.size(), '0');
        if (d->is_neg()) out += '-';
        out.append(digits, 0, digits.size() - sc);
        if (sc) { out += '.'; out.append(digits, digits.size() - sc, sc); }
        out += 'm'; break;
    }
    case tc::I64: out += std::to_string(*reinterpret_cast<const int64_t*>(obj)); break;
    case tc::U64: out += std::to_string(*reinterpret_cast<const uint64_t*>(obj)); break;
    case tc::F32: out += fmt_float(*reinterpret_cast<const float*>(obj), true); out += "f32"; break;
    case tc::F64: out += fmt_float(*reinterpret_cast<const double*>(obj), false); break;
    case tc::TYPEDVALUE: {
        auto* t = reinterpret_cast<const TypedValue*>(obj);
        out += '@';
        if (t->type_name.is_ref()) name(reinterpret_cast<const ArenaString*>(t->type_name.resolve())->view(), out);
        if (!t->params.is_null()) {
            out += '(';
            if (t->params.is_ref() && TypeTag::read_before(t->params.resolve()).type_code() == tc::ARRAY) {
                auto* a = reinterpret_cast<const ObjectArray*>(t->params.resolve());
                for (uint64_t i = 0; i < a->size(); ++i) { if (i) out += ", "; str_av(a->get(i), out); }
            } else str_av(t->params, out);
            out += ')';
        }
        out += " = "; str_av(t->init, out); break;
    }
    case tc::PARAMETER: {
        auto* p = reinterpret_cast<const Parameter*>(obj);
        out += '$';
        if (p->name.is_ref()) name(reinterpret_cast<const ArenaString*>(p->name.resolve())->view(), out);
        if (!p->value.is_null()) { out += " = "; str_av(p->value, out); }
        break;
    }
    case tc::ARRAY_U8:  str_typed_array<uint8_t>(obj, tag, out);  break;
    case tc::ARRAY_U16: str_typed_array<uint16_t>(obj, tag, out); break;
    case tc::ARRAY_U32: str_typed_array<uint32_t>(obj, tag, out); break;
    case tc::ARRAY_U64: str_typed_array<uint64_t>(obj, tag, out); break;
    case tc::ARRAY_I8:  str_typed_array<int8_t>(obj, tag, out);   break;
    case tc::ARRAY_I16: str_typed_array<int16_t>(obj, tag, out);  break;
    case tc::ARRAY_I32: str_typed_array<int32_t>(obj, tag, out);  break;
    case tc::ARRAY_I64: str_typed_array<int64_t>(obj, tag, out);  break;
    case tc::ARRAY_F32: str_typed_array<float>(obj, tag, out);    break;
    case tc::ARRAY_F64: str_typed_array<double>(obj, tag, out);   break;
    case tc::MAP_I32: str_typed_map<int32_t>(obj, tag, out);  break;
    case tc::MAP_U32: str_typed_map<uint32_t>(obj, tag, out); break;
    case tc::MAP_I64: str_typed_map<int64_t>(obj, tag, out);  break;
    case tc::MAP_U64: str_typed_map<uint64_t>(obj, tag, out); break;
    case tc::ROW: {
        auto* rw = reinterpret_cast<const Row*>(obj);
        out += "<Row> {";
        bool first = true;
        for (int64_t c = 0; c < rw->span(); ++c) {
            if (!rw->contains(c)) continue;
            if (!first) out += ", ";
            first = false;
            out += std::to_string(c); out += ": "; str_av(rw->get(c), out);
        }
        out += '}';
        break;
    }
    default:
        if (const UserDatatype* dt = find_user_datatype(tag)) {
            out += '@'; out += dt->name; out += " = ";
            std::string text;
            const UserValue uv = user_value_of(*dt, obj);
            dt->to_text(uv.data, uv.len, text);
            quote(text, out);
        }
        else refuse(tag, out);
        break;
    }
}

// Nesting depth of the str_av in progress, the top value at 0. Past kStringifyMaxDepth
// a subtree renders as `null`, as Writ/Logos write_val (STRINGIFY_MAX_DEPTH): a cycle
// (legal) or an over-deep chain gives a bounded text, never a stack overflow.
constexpr int kStringifyMaxDepth = 4096;
thread_local int t_depth = -1;
struct DepthGuard { DepthGuard() noexcept { ++t_depth; } ~DepthGuard() { --t_depth; } };

void str_av(AnyVal av, std::string& out) {
    const DepthGuard guard;
    if (t_depth > kStringifyMaxDepth || av.is_null()) { out += "null"; return; }
    if (av.is_pod()) {
        const uint8_t c = av.pod_code();
        if (c == tc::WA_BOOL) out += av.as_bool() ? "true" : "false";
        else if (c == tc::WA_I56 || (c >= tc::WT_I8 && c <= tc::WT_U24)) out += std::to_string(av.as_i56());
        else if (c == EXTERNAL_REF_CODE) {
            const ExternalRef r = decode_external_ref(av);
            out += "<ExtRef> [" + std::to_string(r.aid.value) + ", " + std::to_string(r.oid) + "]";
        }
        else refuse(c, out);
        return;
    }
    str_obj(av.resolve(), out);
}

} // namespace

std::expected<std::string, std::string> try_stringify_value(AnyVal value) {
    t_refused = false;
    std::string s;
    str_av(value, s);
    if (t_refused) {
        t_refused = false;
        return std::unexpected("stringify: a value of unknown type code " + std::to_string(t_refused_code));
    }
    return s;
}
std::expected<std::string, std::string> try_stringify(const WritCtr& doc) { return try_stringify_value(doc.root()); }

std::string stringify_value(AnyVal value) {
    auto s = try_stringify_value(value);
    if (!s) {
        std::fprintf(stderr, "%s\n", s.error().c_str());
        std::abort();
    }
    return std::move(*s);
}
std::string stringify(const WritCtr& doc) { return stringify_value(doc.root()); }

std::string reindent(std::string_view s, size_t indent) {
    std::string out;
    out.reserve(s.size() * 2);
    size_t level = 0, flat = 0;
    auto nl = [&] { out += '\n'; out.append(level * indent, ' '); };
    for (size_t i = 0, n = s.size(); i < n;) {
        const char b = s[i];
        if (b == '"') {                                      // a string, through its closing quote
            out += b; ++i;
            while (i < n) {
                const char x = s[i]; out += x; ++i;
                if (x == '\\') { if (i < n) { out += s[i]; ++i; } }
                else if (x == '"') break;
            }
            continue;
        }
        if (b == '(' || b == '<') { ++flat; out += b; ++i; continue; }
        if (b == ')' || b == '>') { --flat; out += b; ++i; continue; }
        if (flat > 0) { out += b; ++i; continue; }
        if (b == '[' || b == '{') {
            const char close = b == '[' ? ']' : '}';
            out += b;
            if (i + 1 < n && s[i + 1] == close) { out += close; i += 2; continue; }
            ++level; nl(); ++i;
            continue;
        }
        if (b == ']' || b == '}') { --level; nl(); out += b; ++i; continue; }
        if (b == ',') { out += b; nl(); ++i; if (i < n && s[i] == ' ') ++i; continue; }
        out += b; ++i;
    }
    return out;
}
std::string stringify_value(AnyVal value, const StringifyCfg& cfg) {
    std::string s = stringify_value(value);
    return cfg.indent == 0 ? s : reindent(s, cfg.indent);
}
std::string stringify(const WritCtr& doc, const StringifyCfg& cfg) { return stringify_value(doc.root(), cfg); }

std::string Object::to_string() const { return stringify_value(av_); }
std::string Object::to_pretty_string() const { return stringify_value(av_, StringifyCfg::pretty()); }
std::string TinyObjectBase::to_string() const { return as_object().to_string(); }
std::string TinyObjectBase::to_pretty_string() const { return as_object().to_pretty_string(); }

} // namespace logos::writ
