// Logos project — https://github.com/victor-smirnov/logos

#include <logos/writ/text_parser.hpp>

#include <unordered_set>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/ordered_map.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/typed_array.hpp>
#include <logos/writ/map.hpp>
#include <logos/writ/compound_types.hpp>
#include <logos/writ/row.hpp>
#include <logos/writ/external_ref.hpp>
#include <logos/writ/any_val.hpp>
#include <logos/writ/type_tag.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace logos::writ {
namespace {

// The SDN grammar of Writ/Logos mem.writ.parser (ADR 0062 D1, U3, U5), arm for arm;
// the grammar is written down in text_parser.hpp.

constexpr int MAX_DEPTH = 512;

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_ident_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_ident_char(char c) { return is_ident_start(c) || is_digit(c); }

struct Num {
    bool neg = false; const char* start = nullptr; const char* end = nullptr;
    size_t frac_digits = 0; bool has_dot = false, has_exp = false;
    int special = 0;   // 1 NaN, 2 inf
    int suffix = 0;    // 1 m, 2 f32
    bool integer() const { return special == 0 && !has_dot && !has_exp && suffix == 0; }
};
struct IntVal { bool ok; bool neg; uint64_t mag; };

struct Parser {
    const char* p;
    const char* begin;
    const char* end;
    Arena&      a;
    bool        ordered_objects = false;   // TextParseOptions::ordered_maps
    bool        ok = true;
    size_t      epos = 0;
    const char* emsg = "";

    AnyVal fail(const char* msg) {
        if (ok) { ok = false; epos = static_cast<size_t>(p - begin); emsg = msg; }
        return AnyVal::null();
    }
    char peek(size_t k = 0) const { return p + k < end ? p[k] : '\0'; }
    bool at_end() const { return p >= end; }
    // Whitespace and comments (writ.peg %skip): `// ..` to the end of the line, `/* .. */`
    // (not nested). An unterminated block comment fails at its `/*`.
    void skip_ws() {
        for (;;) {
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
            if (peek() != '/') return;
            if (peek(1) == '/') {
                while (p < end && *p != '\n') ++p;
            } else if (peek(1) == '*') {
                const char* open = p;
                p += 2;
                while (p < end && !(*p == '*' && peek(1) == '/')) ++p;
                if (p >= end) { p = open; fail("an unterminated comment"); p = end; return; }
                p += 2;
            } else {
                return;
            }
        }
    }
    bool kw(const char* s) {
        size_t n = std::strlen(s);
        if (static_cast<size_t>(end - p) < n || std::memcmp(p, s, n) != 0) return false;
        if (is_ident_char(peek(n))) return false;
        p += n; return true;
    }
    bool expect(char c, const char* msg) {
        skip_ws();
        if (peek() != c) { fail(msg); return false; }
        ++p; return true;
    }
    template <typename T> AnyVal ref(logos::expected<T*>&& r) {
        if (!r) return fail("out of memory");
        AnyVal av; av.set_ref(*r); return av;
    }
    AnyVal box(uint64_t code, const void* src8) {
        auto r = a.allocate(8, 8, TypeTag{code});
        if (!r) return fail("out of memory");
        std::memcpy(*r, src8, 8);
        AnyVal av; av.set_ref(*r); return av;
    }
    AnyVal make_int(int64_t v) {
        if (v >= -(1LL << 55) && v < (1LL << 55)) return AnyVal::pod(v, tc::WA_I56);
        return box(tc::I64, &v);
    }
    AnyVal make_f64(double d) { return box(tc::F64, &d); }
    AnyVal make_string(const std::string& s) { return ref(ArenaString::create(a, s)); }

    // ── strings and names ────────────────────────────────────────────────
    int hex4() {
        int v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = peek(); int d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else { fail("a \\u escape needs four hex digits"); return -1; }
            ++p; v = v * 16 + d;
        }
        return v;
    }
    static void push_utf8(std::string& s, uint32_t cp) {
        if (cp < 0x80) s += static_cast<char>(cp);
        else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12)); s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18)); s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    // A quoted string, escapes decoded; the cursor is on the opening quote.
    std::string str_raw() {
        ++p;
        std::string s;
        for (;;) {
            if (at_end()) { fail("an unterminated string"); return s; }
            char c = *p++;
            if (c == '"') return s;
            if (static_cast<unsigned char>(c) < 32) { --p; fail("a raw control byte in a string"); return s; }
            if (c != '\\') { s += c; continue; }
            char e = *p++;
            switch (e) {
            case '"': case '\\': case '/': s += e; break;
            case 'n': s += '\n'; break;
            case 't': s += '\t'; break;
            case 'r': s += '\r'; break;
            case 'b': s += '\b'; break;
            case 'f': s += '\f'; break;
            case 'u': {
                int cp = hex4(); if (cp < 0) return s;
                if (cp >= 0xD800 && cp < 0xDC00) {
                    if (peek() != '\\' || peek(1) != 'u') { fail("a high surrogate without its low half"); return s; }
                    p += 2;
                    int lo = hex4();
                    if (lo < 0xDC00 || lo >= 0xE000) { fail("a high surrogate without its low half"); return s; }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp < 0xE000) { fail("a lone low surrogate"); return s; }
                push_utf8(s, static_cast<uint32_t>(cp));
                break;
            }
            default: --p; fail("an unknown escape"); return s;
            }
        }
    }
    std::string name() {
        if (peek() == '"') return str_raw();
        const char* st = p;
        if (is_ident_start(peek())) while (is_ident_char(peek())) ++p;
        if (p == st) { fail("a name expected"); return {}; }
        return std::string(st, p);
    }

    // ── numbers ──────────────────────────────────────────────────────────
    Num scan_number() {
        Num n; n.start = p;
        if (peek() == '-') { n.neg = true; ++p; }
        if (kw("NaN")) n.special = 1;
        else if (kw("inf")) n.special = 2;
        else {
            if (!is_digit(peek())) { fail("a value expected"); return n; }
            while (is_digit(peek())) ++p;
            if (peek() == '.') {
                n.has_dot = true; ++p;
                if (!is_digit(peek())) { fail("a digit after the decimal point"); return n; }
                while (is_digit(peek())) { ++p; ++n.frac_digits; }
            }
            if (peek() == 'e' || peek() == 'E') {
                n.has_exp = true; ++p;
                if (peek() == '+' || peek() == '-') ++p;
                if (!is_digit(peek())) { fail("a digit in the exponent"); return n; }
                while (is_digit(peek())) ++p;
            }
        }
        n.end = p;
        if (peek() == 'm' && !is_ident_char(peek(1))) { ++p; n.suffix = 1; }
        else if (peek() == 'f' && peek(1) == '3' && peek(2) == '2' && !is_ident_char(peek(3))) { p += 3; n.suffix = 2; }
        if (is_ident_char(peek())) fail("an unknown number suffix");
        return n;
    }
    static bool digits_u64(const char* from, const char* to, uint64_t& v) {
        v = 0;
        for (const char* q = from; q < to; ++q) {
            if (*q == '.') continue;
            uint64_t d = static_cast<uint64_t>(*q - '0');
            if (v > (std::numeric_limits<uint64_t>::max() - d) / 10) return false;
            v = v * 10 + d;
        }
        return true;
    }
    // Writ/Logos reads an f32 as its f64 rounded to f32 (lang.num.parse f32_from_str).
    static double num_f64(const Num& n) {
        if (n.special == 1) return std::numeric_limits<double>::quiet_NaN();
        if (n.special == 2) return n.neg ? -HUGE_VAL : HUGE_VAL;
        std::string tok(n.start, n.end);
        return std::strtod(tok.c_str(), nullptr);
    }
    static IntVal num_int(const Num& n) {
        uint64_t m;
        if (!digits_u64(n.neg ? n.start + 1 : n.start, n.end, m)) return {false, n.neg, 0};
        if (n.neg && m > (1ULL << 63)) return {false, true, m};
        return {true, n.neg && m != 0, m};
    }

    AnyVal number() {
        Num n = scan_number();
        if (!ok) return AnyVal::null();
        if (n.suffix == 1) {
            if (n.special != 0 || n.has_exp) return fail("a decimal has digits only, no exponent");
            uint64_t c;
            if (!digits_u64(n.neg ? n.start + 1 : n.start, n.end, c)) return fail("a decimal coefficient past u64");
            if (n.frac_digits > 4095) return fail("a decimal scale past 4095");
            return ref(Decimal::create(a, c, static_cast<uint32_t>(n.frac_digits), n.neg));
        }
        if (n.suffix == 2) {
            float f = static_cast<float>(num_f64(n));
            uint64_t w = 0; std::memcpy(&w, &f, 4);
            return box(tc::F32, &w);
        }
        if (!n.integer()) return make_f64(num_f64(n));
        IntVal iv = num_int(n);
        if (!iv.ok) return make_f64(num_f64(n));               // past i64 and u64: an f64, as serde_json
        if (iv.neg) return make_int(static_cast<int64_t>(~iv.mag + 1));
        if (iv.mag <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
            return make_int(static_cast<int64_t>(iv.mag));
        uint64_t w = iv.mag; return box(tc::U64, &w);
    }

    // ── typed containers ─────────────────────────────────────────────────
    static uint64_t type_hi(uint64_t t) {
        switch (t) {
        case tc::ARRAY_U8: return 255; case tc::ARRAY_U16: return 65535;
        case tc::ARRAY_U32: case tc::MAP_U32: return 4294967295ULL;
        case tc::ARRAY_U64: case tc::MAP_U64: return std::numeric_limits<uint64_t>::max();
        case tc::ARRAY_I8: return 127; case tc::ARRAY_I16: return 32767;
        case tc::ARRAY_I32: case tc::MAP_I32: return 2147483647ULL;
        default: return 9223372036854775807ULL;
        }
    }
    static uint64_t type_neg_mag(uint64_t t) {
        switch (t) {
        case tc::ARRAY_I8: return 128; case tc::ARRAY_I16: return 32768;
        case tc::ARRAY_I32: case tc::MAP_I32: return 2147483648ULL;
        case tc::ARRAY_I64: case tc::MAP_I64: return 9223372036854775808ULL;
        default: return 0;
        }
    }
    // An integer token checked against type `t`, as its two's-complement word.
    uint64_t typed_int(uint64_t t) {
        skip_ws();
        Num n = scan_number();
        if (!ok) return 0;
        if (!n.integer()) { fail("an integer expected"); return 0; }
        IntVal iv = num_int(n);
        if (!iv.ok || (iv.neg && iv.mag > type_neg_mag(t)) || (!iv.neg && iv.mag > type_hi(t))) {
            fail("an integer outside its type's range"); return 0;
        }
        return iv.neg ? ~iv.mag + 1 : iv.mag;
    }
    uint64_t typed_type() {
        if (kw("I8")) return tc::ARRAY_I8;   if (kw("U8")) return tc::ARRAY_U8;
        if (kw("I16")) return tc::ARRAY_I16; if (kw("U16")) return tc::ARRAY_U16;
        if (kw("I32")) return tc::ARRAY_I32; if (kw("U32")) return tc::ARRAY_U32;
        if (kw("I64")) return tc::ARRAY_I64; if (kw("U64")) return tc::ARRAY_U64;
        if (kw("F32")) return tc::ARRAY_F32; if (kw("F64")) return tc::ARRAY_F64;
        return 0;
    }
    static uint64_t map_code(uint64_t t) {
        switch (t) {
        case tc::ARRAY_I32: return tc::MAP_I32; case tc::ARRAY_U32: return tc::MAP_U32;
        case tc::ARRAY_I64: return tc::MAP_I64; case tc::ARRAY_U64: return tc::MAP_U64;
        default: return 0;
        }
    }

    template <typename T>
    AnyVal fill_array(const std::vector<uint64_t>& words) {
        auto r = TypedArray<T>::create(a, words.empty() ? 1 : words.size());
        if (!r) return fail("out of memory");
        for (uint64_t w : words) {
            T v; std::memcpy(&v, &w, sizeof(T));
            if (!(*r)->push_back(v, a)) return fail("out of memory");
        }
        return ref(std::move(r));
    }
    AnyVal typed_array(uint64_t t) {
        if (!expect('[', "a '[' after the element type")) return AnyVal::null();
        std::vector<uint64_t> words;
        skip_ws();
        if (peek() != ']') {
            for (;;) {
                if (t == tc::ARRAY_F32 || t == tc::ARRAY_F64) {
                    skip_ws();
                    Num n = scan_number();
                    if (!ok) return AnyVal::null();
                    if (n.suffix != 0) return fail("an element of a float array has no suffix");
                    double d = num_f64(n);
                    uint64_t w = 0;
                    if (t == tc::ARRAY_F32) { float f = static_cast<float>(d); std::memcpy(&w, &f, 4); }
                    else std::memcpy(&w, &d, 8);
                    words.push_back(w);
                } else {
                    uint64_t w = typed_int(t);
                    if (!ok) return AnyVal::null();
                    words.push_back(w);
                }
                skip_ws();
                if (peek() == ',') { ++p; continue; }
                break;
            }
        }
        if (!expect(']', "a ',' or ']' in a typed array")) return AnyVal::null();
        switch (t) {
        case tc::ARRAY_U8:  return fill_array<uint8_t>(words);
        case tc::ARRAY_U16: return fill_array<uint16_t>(words);
        case tc::ARRAY_U32: return fill_array<uint32_t>(words);
        case tc::ARRAY_U64: return fill_array<uint64_t>(words);
        case tc::ARRAY_I8:  return fill_array<int8_t>(words);
        case tc::ARRAY_I16: return fill_array<int16_t>(words);
        case tc::ARRAY_I32: return fill_array<int32_t>(words);
        case tc::ARRAY_I64: return fill_array<int64_t>(words);
        case tc::ARRAY_F32: return fill_array<float>(words);
        default:            return fill_array<double>(words);
        }
    }

    template <typename K>
    AnyVal fill_map(const std::vector<uint64_t>& keys, const std::vector<AnyVal>& vals) {
        auto r = TypedMap<K>::create(a, keys.empty() ? 1 : keys.size());
        if (!r) return fail("out of memory");
        for (size_t i = 0; i < keys.size(); ++i) {
            K k; std::memcpy(&k, &keys[i], sizeof(K));
            (*r)->put(k, vals[i]);
        }
        return ref(std::move(r));
    }
    AnyVal typed_map(uint64_t mtc, int depth) {
        if (!expect('{', "a '{' after the key type")) return AnyVal::null();
        std::vector<uint64_t> keys;
        std::vector<AnyVal> vals;
        skip_ws();
        if (peek() != '}') {
            for (;;) {
                uint64_t k = typed_int(mtc);
                if (!ok) return AnyVal::null();
                for (uint64_t x : keys) if (x == k) return fail("a key twice");
                if (!expect(':', "a ':' after the key")) return AnyVal::null();
                AnyVal v = value(depth + 1);
                if (!ok) return AnyVal::null();
                keys.push_back(k); vals.push_back(v);
                skip_ws();
                if (peek() == ',') { ++p; continue; }
                break;
            }
        }
        if (!expect('}', "a ',' or '}' in a typed map")) return AnyVal::null();
        switch (mtc) {
        case tc::MAP_I32: return fill_map<int32_t>(keys, vals);
        case tc::MAP_U32: return fill_map<uint32_t>(keys, vals);
        case tc::MAP_I64: return fill_map<int64_t>(keys, vals);
        default:          return fill_map<uint64_t>(keys, vals);
        }
    }

    // `{k: v, ..}` with small integer keys below `limit`: a tiny map's or a row's body.
    void int_keyed(int depth, uint64_t limit, std::vector<uint64_t>& keys, std::vector<AnyVal>& vals) {
        if (!expect('{', "a '{'")) return;
        skip_ws();
        if (peek() == '}') { ++p; return; }
        for (;;) {
            uint64_t k = typed_int(tc::ARRAY_U64);
            if (!ok) return;
            if (k >= limit) { fail("a key outside its range"); return; }
            for (uint64_t x : keys) if (x == k) { fail("a key twice"); return; }
            if (!expect(':', "a ':' after the key")) return;
            AnyVal v = value(depth + 1);
            if (!ok) return;
            keys.push_back(k); vals.push_back(v);
            skip_ws();
            if (peek() == ',') { ++p; continue; }
            break;
        }
        expect('}', "a ',' or '}'");
    }

    // `{ k: v, .. }`: an ObjectMap (kind 0), an OrderedMap in the given order (1, a key twice
    // is an error as in a map), or in jsonb's canonical order (2: sorted, the last of a key wins).
    AnyVal object(int depth, int kind) {
        // A key twice is refused right after its value, as the map always did (the
        // corpus pins the byte); jsonb's order keeps the last instead.
        ++p;                                              // '{'
        logos::expected<ObjectMap*> om = kind == 0 ? ObjectMap::create(a, 8) : logos::expected<ObjectMap*>(nullptr);
        if (!om) return fail("out of memory");
        std::vector<std::pair<std::string, AnyVal>> es;
        std::unordered_set<std::string> seen_keys;
        skip_ws();
        if (peek() != '}')
            for (;;) {
                skip_ws();
                std::string key = name();
                if (!ok) return AnyVal::null();
                if (!expect(':', "a ':' after the key")) return AnyVal::null();
                AnyVal v = value(depth + 1);
                if (!ok) return AnyVal::null();
                if (kind == 0) {
                    const uint64_t before = (*om)->size();
                    if (!(*om)->put(key, v, a)) return fail("out of memory");
                    if ((*om)->size() != before + 1) return fail("a key twice");
                } else {
                    if (kind == 1 && !seen_keys.insert(key).second) return fail("a key twice");
                    es.emplace_back(std::move(key), v);
                }
                skip_ws();
                if (peek() == ',') { ++p; continue; }
                break;
            }
        if (!expect('}', "a ',' or '}' in a map")) return AnyVal::null();
        if (kind == 0) return ref(std::move(om));
        std::vector<std::pair<std::string_view, AnyVal>> ps;
        ps.reserve(es.size());
        for (auto& [k, v] : es) ps.emplace_back(k, v);
        auto r = OrderedMap::build(a, ps, kind == 2 ? OrderedMap::Build::PG_CANONICAL : OrderedMap::Build::AS_GIVEN);
        if (!r) return fail("out of memory");
        return ref(std::move(r));
    }

    AnyVal typed(int depth) {
        ++p;                                              // '<'
        skip_ws();
        if (kw("Varchar")) {
            skip_ws();
            if (peek() == ',') { ++p; skip_ws(); if (!kw("AnyVal")) return fail("AnyVal expected"); }
            if (!expect('>', "a '>'")) return AnyVal::null();
            skip_ws();
            if (peek() != '{') return fail("a '{' after <Varchar>");
            return value(depth + 1);
        }
        if (kw("Tiny")) {
            skip_ws();
            uint64_t scode = 0;
            if (is_digit(peek())) { scode = typed_int(tc::ARRAY_U64); if (!ok) return AnyVal::null(); }
            if (!expect('>', "a '>' after the schema code")) return AnyVal::null();
            std::vector<uint64_t> keys; std::vector<AnyVal> vals;
            int_keyed(depth, TinyObjectMap::MAX_KEYS, keys, vals);
            if (!ok) return AnyVal::null();
            auto r = TinyObjectMap::create(a, keys.empty() ? 1 : keys.size());
            if (!r) return fail("out of memory");
            (*r)->set_schema_type_code(scode);
            for (size_t i = 0; i < keys.size(); ++i)
                if (!(*r)->put(static_cast<uint8_t>(keys[i]), vals[i], a)) return fail("out of memory");
            return ref(std::move(r));
        }
        if (kw("Ordered")) {                             // `<Ordered> {..}` / `<Ordered pg> {..}` (OrderedMap)
            skip_ws();
            const bool pg = kw("pg");
            if (!expect('>', "a '>' after Ordered")) return AnyVal::null();
            skip_ws();
            if (peek() != '{') return fail("a '{' after <Ordered>");
            return object(depth, pg ? 2 : 1);
        }
        if (kw("ExtRef")) {                              // `<ExtRef> [arena, object]` (ADR 0062 U9)
            if (!expect('>', "a '>' after ExtRef")) return AnyVal::null();
            if (!expect('[', "a '[' after <ExtRef>")) return AnyVal::null();
            uint64_t aid = typed_int(tc::ARRAY_U32);
            if (!ok) return AnyVal::null();
            if (aid > MAX_ARENA_ID_VALUE) return fail("an external ref's arena id is 24 bits");
            if (!expect(',', "a ','")) return AnyVal::null();
            uint64_t oid = typed_int(tc::ARRAY_U32);
            if (!ok) return AnyVal::null();
            if (!expect(']', "a ']'")) return AnyVal::null();
            return external_ref_av(arena_id_t{static_cast<uint32_t>(aid)}, static_cast<uint32_t>(oid));
        }
        if (kw("Row")) {
            if (!expect('>', "a '>' after Row")) return AnyVal::null();
            std::vector<uint64_t> keys; std::vector<AnyVal> vals;
            int_keyed(depth, Row::MAX_SPAN, keys, vals);
            if (!ok) return AnyVal::null();
            int64_t span = 0;
            for (uint64_t k : keys) span = std::max<int64_t>(span, static_cast<int64_t>(k) + 1);
            const int64_t m = Row::atoms_for_span(span);
            std::vector<uint64_t> atoms(static_cast<size_t>(m), 0);
            atoms[0] = static_cast<uint64_t>(span) << 48;
            for (uint64_t k : keys) atoms[Row::atom_of(int64_t(k))] |= Row::bit_of(int64_t(k));
            auto r = Row::create(a, atoms.data(), m);
            if (!r) return fail("out of memory");
            for (size_t i = 0; i < keys.size(); ++i) (*r)->slots()[(*r)->slot_of(int64_t(keys[i]))] = vals[i];
            return ref(std::move(r));
        }
        uint64_t t = typed_type();
        if (t == 0) return fail("an element type expected");
        skip_ws();
        if (peek() == ',') {                              // ', AnyVal' — a typed map
            ++p; skip_ws();
            if (!kw("AnyVal")) return fail("AnyVal expected");
            if (!expect('>', "a '>'")) return AnyVal::null();
            uint64_t m = map_code(t);
            if (m == 0) return fail("a typed map's key is I32, U32, I64 or U64");
            return typed_map(m, depth);
        }
        if (!expect('>', "a '>'")) return AnyVal::null();
        skip_ws();
        if (peek() == '{') {                              // `<K> {..}`: short for `<K, AnyVal> {..}`
            uint64_t m = map_code(t);
            if (m == 0) return fail("a typed map's key is I32, U32, I64 or U64");
            return typed_map(m, depth);
        }
        return typed_array(t);
    }

    // ── typed values ─────────────────────────────────────────────────────
    // `(v, ..)` after a typed value's name; false when there are no parentheses.
    bool params(int depth, std::vector<AnyVal>& out) {
        skip_ws();
        if (peek() != '(') return false;
        ++p;
        skip_ws();
        if (peek() == ')') { ++p; return true; }
        for (;;) {
            AnyVal v = value(depth + 1);
            if (!ok) return true;
            if (out.size() >= 32) { fail("more than 32 parameters"); return true; }
            out.push_back(v);
            skip_ws();
            if (peek() == ',') { ++p; continue; }
            break;
        }
        expect(')', "a ',' or ')' in the parameters");
        return true;
    }
    static bool decimal_text(const ArenaString* s, uint32_t& scale) {
        std::string_view v = s->view();
        size_t i = 0, digits = 0; long sc = -1;
        if (i < v.size() && v[i] == '-') ++i;
        for (; i < v.size(); ++i) {
            char c = v[i];
            if (c == '.') { if (sc >= 0) return false; sc = 0; continue; }
            if (!is_digit(c) || digits >= 19) return false;
            ++digits; if (sc >= 0) ++sc;
        }
        if (digits == 0) return false;
        if (sc < 0) sc = 0;
        if (sc > 4095) return false;
        scale = static_cast<uint32_t>(sc);
        return true;
    }
    // Build + validate the typed value (Writ/Logos tv_build).
    AnyVal tv_build(const std::string& nm, const std::vector<AnyVal>& ps, AnyVal init) {
        if (nm == "Decimal") {
            if (ps.size() != 2 || !ps[0].is_pod() || !ps[1].is_pod()
                || ps[0].pod_code() != tc::WA_I56 || ps[1].pod_code() != tc::WA_I56)
                return fail("a typed value its type refuses");
            int64_t prec = ps[0].as_i56(), scl = ps[1].as_i56();
            if (prec <= 0 || scl < 0 || scl > prec) return fail("a typed value its type refuses");
            const ArenaString* s = init.is_ref() && TypeTag::read_before(init.resolve()).type_code() == tc::STRING
                ? init.as_ptr<ArenaString>() : nullptr;
            uint32_t sc = 0;
            if (!s || !decimal_text(s, sc) || static_cast<int64_t>(sc) > scl)
                return fail("a typed value its type refuses");
        }
        AnyVal name_v = make_string(nm);
        if (!ok) return AnyVal::null();
        AnyVal params_v = AnyVal::null();
        if (!ps.empty()) {
            auto r = ObjectArray::create(a, ps.size() < 8 ? 8 : ps.size());
            if (!r) return fail("out of memory");
            for (AnyVal v : ps) if (!(*r)->push_back(v, a)) return fail("out of memory");
            params_v = ref(std::move(r));
        }
        return ref(TypedValue::create(a, name_v, params_v, init));
    }
    AnyVal tv_prefix(int depth) {
        ++p;                                              // '@'
        std::string nm = name();
        if (!ok) return AnyVal::null();
        std::vector<AnyVal> ps;
        params(depth, ps);
        if (!ok) return AnyVal::null();
        if (!expect('=', "a '=' and the typed value's init")) return AnyVal::null();
        AnyVal init = value(depth + 1);
        if (!ok) return AnyVal::null();
        return tv_build(nm, ps, init);
    }

    // ── values ───────────────────────────────────────────────────────────
    AnyVal value(int depth) {
        skip_ws();
        if (depth > MAX_DEPTH) return fail("nesting deeper than 512");
        if (at_end()) return fail("a value expected");
        char c = peek();
        if (c == '<') return typed(depth);
        if (c == '@') return tv_prefix(depth);
        if (c == '$') {
            ++p;
            std::string nm = name();
            if (!ok) return AnyVal::null();
            skip_ws();
            AnyVal v = AnyVal::null();
            if (peek() == '=') { ++p; v = value(depth + 1); if (!ok) return AnyVal::null(); }
            AnyVal name_v = make_string(nm);
            if (!ok) return AnyVal::null();
            return ref(Parameter::create(a, name_v, v));
        }
        if (c == '{') return object(depth, ordered_objects ? 1 : 0);
        if (c == '[') {
            ++p;
            auto r = ObjectArray::create(a, 8);
            if (!r) return fail("out of memory");
            skip_ws();
            if (peek() == ']') { ++p; return ref(std::move(r)); }
            for (;;) {
                AnyVal v = value(depth + 1);
                if (!ok) return AnyVal::null();
                if (!(*r)->push_back(v, a)) return fail("out of memory");
                skip_ws();
                if (peek() == ',') { ++p; continue; }
                break;
            }
            if (!expect(']', "a ',' or ']' in an array")) return AnyVal::null();
            return ref(std::move(r));
        }
        if (c == '"') {
            std::string s = str_raw();
            if (!ok) return AnyVal::null();
            AnyVal sv = make_string(s);
            if (!ok) return AnyVal::null();
            skip_ws();
            if (peek() == '@') {                          // "init"@Type(params): the older postfix form
                ++p;
                std::string nm = name();
                if (!ok) return AnyVal::null();
                std::vector<AnyVal> ps;
                params(depth, ps);
                if (!ok) return AnyVal::null();
                return tv_build(nm, ps, sv);
            }
            return sv;
        }
        if (kw("true"))  return AnyVal::pod_bool(true,  tc::WA_BOOL);
        if (kw("false")) return AnyVal::pod_bool(false, tc::WA_BOOL);
        if (kw("null"))  return AnyVal::null();
        return number();
    }
};

} // namespace

logos::expected<WritCtr> text_parse(std::string_view text) noexcept {
    return text_parse(text, nullptr);
}

logos::expected<WritCtr> text_parse(std::string_view text, TextParseError* err) noexcept {
    return text_parse(text, TextParseOptions{}, err);
}

logos::expected<WritCtr> text_parse(std::string_view text, const TextParseOptions& opts, TextParseError* err) noexcept {
    LOGOS_TRY(auto ctr, WritCtr::make());
    Parser ps{text.data(), text.data(), text.data() + text.size(), ctr.arena()};
    ps.ordered_objects = opts.ordered_maps;
    AnyVal root = ps.value(0);
    if (ps.ok) { ps.skip_ws(); if (!ps.at_end()) ps.fail("text after the value"); }
    if (!ps.ok) {
        if (err) { err->pos = ps.epos; err->msg = ps.emsg; }
        return std::unexpected(logos::err(ErrCode::parse_error));
    }
    ctr.set_root(root);
    return ctr;
}

} // namespace logos::writ
