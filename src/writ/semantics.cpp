// Logos project — https://github.com/victor-smirnov/logos
//
// The Writ value semantics in C++ (ADR 0062 R3). Each function follows its Writ/Logos
// reference arm for arm: equality `mem.writ.equal`, order `mem.writ.order`, hash
// `mem.writ.hashing`, validation `mem.writ.check`. A difference between the two is a
// battery red (writ_xparity_text), not a C++ design choice.

#include <logos/writ/user_datatype.hpp>
#include <logos/writ/semantics.hpp>

#include <logos/writ/arena_string.hpp>
#include <logos/writ/compound_types.hpp>
#include <logos/writ/row.hpp>
#include <logos/writ/map.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/ordered_map.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/type_tag.hpp>

#include <unordered_set>
#include <logos/writ/typed_array.hpp>

#include <cstring>
#include <unordered_set>
#include <string_view>
#include <vector>

namespace logos::writ {
namespace {

constexpr int kMaxDepth = 4096;

uint64_t tag_of(const uint8_t* obj) noexcept { return TypeTag::read_before(obj).type_code(); }
uint64_t ref_tag(AnyVal v) noexcept { return v.is_ref() ? tag_of(v.resolve()) : 0; }

// The kind predicates of Writ/Logos `WAny`.
bool is_bool(AnyVal v) noexcept { return v.is_pod() && v.pod_code() == tc::WA_BOOL; }
bool is_int(AnyVal v) noexcept {
    if (v.is_pod()) { uint8_t c = v.pod_code(); return c == tc::WA_I56 || (c >= tc::WT_I8 && c <= tc::WT_U24); }
    uint64_t t = ref_tag(v); return t == tc::I64 || t == tc::U64;
}
bool is_float(AnyVal v) noexcept { uint64_t t = ref_tag(v); return t == tc::F32 || t == tc::F64; }
bool is_string(AnyVal v) noexcept { return ref_tag(v) == tc::STRING; }
bool is_array(AnyVal v) noexcept { return ref_tag(v) == tc::ARRAY; }
bool is_map(AnyVal v) noexcept { return ref_tag(v) == tc::MAP; }
bool is_tinymap(AnyVal v) noexcept { return ref_tag(v) == tc::TINYMAP; }
bool is_ordmap(AnyVal v) noexcept { return ref_tag(v) == tc::ORDMAP; }

int64_t as_i64(AnyVal v) noexcept {
    if (v.is_pod()) return v.as_i56();
    if (v.is_null()) return 0;
    int64_t x; std::memcpy(&x, v.resolve(), 8); return x;
}
double as_f64(AnyVal v) noexcept {
    if (!v.is_ref()) return 0.0;
    if (tag_of(v.resolve()) == tc::F32) { float f; std::memcpy(&f, v.resolve(), 4); return f; }
    double d; std::memcpy(&d, v.resolve(), 8); return d;
}
std::string_view str_of(AnyVal v) noexcept { return reinterpret_cast<const ArenaString*>(v.resolve())->view(); }
AnyVal at_rest(const uint8_t* slot) noexcept { return *reinterpret_cast<const AnyVal*>(slot); }

int elem_width(uint64_t t) noexcept {
    if (t == tc::ARRAY_U8 || t == tc::ARRAY_I8) return 1;
    if (t == tc::ARRAY_U16 || t == tc::ARRAY_I16) return 2;
    if (t == tc::ARRAY_U32 || t == tc::ARRAY_I32 || t == tc::ARRAY_F32) return 4;
    return 8;
}

// Typed dense array {size, cap, data}: its elements' bytes.
const uint8_t* typed_elems(const uint8_t* p) noexcept {
    const uint8_t* f = p + 16; int64_t d; std::memcpy(&d, f, 8); return f + d;
}
// Typed dense map {size, cap, keys, vals}: key i read as Writ/Logos reads it (a
// 4-byte key sign-extended), value i at rest.
struct TMap {
    int64_t n; int kw; const uint8_t* keys; const uint8_t* vals;
    explicit TMap(const uint8_t* p, uint64_t t) noexcept {
        std::memcpy(&n, p, 8);
        kw = (t == tc::MAP_I32 || t == tc::MAP_U32) ? 4 : 8;
        int64_t d; std::memcpy(&d, p + 16, 8); keys = p + 16 + d;
        std::memcpy(&d, p + 24, 8); vals = p + 24 + d;
    }
    int64_t key(int64_t i) const noexcept {
        if (kw == 4) { int32_t k; std::memcpy(&k, keys + i * 4, 4); return k; }
        int64_t k; std::memcpy(&k, keys + i * 8, 8); return k;
    }
    AnyVal val(int64_t i) const noexcept { return at_rest(vals + i * 8); }
};

// ── numbers (mem.writ.order) ────────────────────────────────────────────────────
enum { NK_INT = 0, NK_DEC = 1, NK_FLT = 2 };
struct Num { int sign; int kind; int special; uint64_t n, p10, p2, up2; };

Num num_new(int sign, int kind, int special, uint64_t n) noexcept { return Num{sign, kind, special, n, 0, 0, 0}; }
Num int_num(bool neg, uint64_t mag) noexcept {
    if (mag == 0) return num_new(0, NK_INT, 0, 0);
    return num_new(neg ? -1 : 1, NK_INT, 0, mag);
}
Num float_num(bool neg, uint64_t e, uint64_t m, uint64_t ebits, uint64_t mbits) noexcept {
    const uint64_t emax = (uint64_t(1) << ebits) - 1, bias = (uint64_t(1) << (ebits - 1)) - 1;
    const int s = neg ? -1 : 1;
    if (e == emax) return m != 0 ? num_new(1, NK_FLT, 2, 0) : num_new(s, NK_FLT, 1, 0);
    if (e == 0 && m == 0) return num_new(0, NK_FLT, 0, 0);
    const uint64_t mant = e == 0 ? m : (m | (uint64_t(1) << mbits));
    const uint64_t eu = e == 0 ? 1 : e;
    Num r = num_new(s, NK_FLT, 0, mant);
    if (eu >= bias + mbits) r.up2 = eu - bias - mbits; else r.p2 = bias + mbits - eu;
    return r;
}
bool is_int_code(uint64_t c) noexcept {
    return c == tc::WA_I56 || c == tc::WT_I8 || c == tc::WT_U8 || c == tc::WT_I16 || c == tc::WT_I24
        || c == tc::WT_U16 || c == tc::WT_U24 || c == tc::I64 || c == tc::U64;
}
uint64_t code_of(AnyVal v) noexcept { return v.is_pod() ? v.pod_code() : ref_tag(v); }

Num num_of(AnyVal v) noexcept {
    if (v.is_pod()) { int64_t x = v.as_i56(); return int_num(x < 0, x < 0 ? 0 - uint64_t(x) : uint64_t(x)); }
    const uint8_t* p = v.resolve();
    const uint64_t c = tag_of(p);
    if (c == tc::I64) { int64_t x; std::memcpy(&x, p, 8); return int_num(x < 0, x < 0 ? 0 - uint64_t(x) : uint64_t(x)); }
    if (c == tc::U64) { uint64_t x; std::memcpy(&x, p, 8); return int_num(false, x); }
    if (c == tc::F64) {
        uint64_t b; std::memcpy(&b, p, 8);
        return float_num((b >> 63) != 0, (b >> 52) & 0x7FF, b & 0xFFFFFFFFFFFFFull, 11, 52);
    }
    if (c == tc::F32) {
        uint32_t b; std::memcpy(&b, p, 4);
        return float_num((b >> 31) != 0, (b >> 23) & 0xFF, b & 0x7FFFFF, 8, 23);
    }
    // DECIMAL: spec (scale bits 0..11, sign bit 31), then the coefficient.
    const auto* d = reinterpret_cast<const Decimal*>(p);
    if (d->coeff == 0) return num_new(0, NK_DEC, 0, 0);
    Num r = num_new((d->spec & 0x80000000u) ? -1 : 1, NK_DEC, 0, d->coeff);
    r.p10 = d->spec & 0xFFF;
    return r;
}

using Big = std::vector<uint64_t>;   // little-endian limbs
void big_mul_small(Big& a, uint64_t m) {
    unsigned __int128 carry = 0;
    for (auto& x : a) { unsigned __int128 t = (unsigned __int128)x * m + carry; x = uint64_t(t); carry = t >> 64; }
    if (carry) a.push_back(uint64_t(carry));
}
void big_mul_pow10(Big& a, uint64_t p) {
    while (p >= 9) { big_mul_small(a, 1000000000ull); p -= 9; }
    uint64_t m = 1; while (p > 0) { m *= 10; --p; }
    if (m > 1) big_mul_small(a, m);
}
void big_shl(Big& a, uint64_t k) {
    a.insert(a.begin(), k / 64, 0);
    const uint64_t b = k % 64; if (b == 0) return;
    uint64_t carry = 0;
    for (auto& x : a) { uint64_t nx = (x << b) | carry; carry = x >> (64 - b); x = nx; }
    if (carry) a.push_back(carry);
}
int big_cmp(const Big& a, const Big& b) {
    size_t la = a.size(), lb = b.size();
    while (la > 0 && a[la - 1] == 0) --la;
    while (lb > 0 && b[lb - 1] == 0) --lb;
    if (la != lb) return la < lb ? -1 : 1;
    for (size_t i = la; i > 0; --i) if (a[i - 1] != b[i - 1]) return a[i - 1] < b[i - 1] ? -1 : 1;
    return 0;
}
int mag_cmp(const Num& a, const Num& b) {
    if (a.p10 == b.p10 && a.p2 == b.p2 && a.up2 == b.up2) return a.n == b.n ? 0 : (a.n < b.n ? -1 : 1);
    Big x{a.n}; big_shl(x, a.up2 + b.p2); big_mul_pow10(x, b.p10);
    Big y{b.n}; big_shl(y, b.up2 + a.p2); big_mul_pow10(y, a.p10);
    return big_cmp(x, y);
}
int num_cmp(const Num& a, const Num& b) {
    if (a.special == 2 || b.special == 2) {
        if (a.special == 2 && b.special == 2) return 0;
        return a.special == 2 ? 1 : -1;
    }
    int r = 0;
    if (a.sign != b.sign) r = a.sign < b.sign ? -1 : 1;
    else if (a.sign != 0) {
        int m = (a.special == 1 || b.special == 1)
                    ? (a.special == b.special ? 0 : (a.special == 1 ? 1 : -1))
                    : mag_cmp(a, b);
        r = a.sign < 0 ? -m : m;
    }
    if (r != 0) return r;
    if (a.kind != b.kind) return a.kind < b.kind ? -1 : 1;
    return 0;
}

// A registered user datatype (ADR 0062 R11g) orders after arrays, by code, then
// by its compare or its bytes.
enum { CL_NULL, CL_BOOL, CL_NUM, CL_STR, CL_ARR, CL_USER, CL_OTHER };
const UserDatatype* user_of(AnyVal v) noexcept { return v.is_ref() ? find_user_datatype(ref_tag(v)) : nullptr; }
int user_cmp(const UserDatatype* dt, const uint8_t* a, const uint8_t* b) noexcept {
    const UserValue x = user_value_of(*dt, a), y = user_value_of(*dt, b);
    int r;
    if (dt->compare) r = dt->compare(x.data, x.len, y.data, y.len);
    else {   // bytes, then the shorter first
        const uint32_t n = x.len < y.len ? x.len : y.len;
        r = n ? std::memcmp(x.data, y.data, n) : 0;
        if (r == 0 && x.len != y.len) r = x.len < y.len ? -1 : 1;
    }
    return r < 0 ? -1 : (r > 0 ? 1 : 0);
}
int class_of(AnyVal e) noexcept {
    if (e.is_null()) return CL_NULL;
    const uint64_t c = code_of(e);
    if (e.is_pod() && c == tc::WA_BOOL) return CL_BOOL;
    if (is_int_code(c) || c == tc::F32 || c == tc::F64 || c == tc::DECIMAL) return CL_NUM;
    if (e.is_ref() && c == tc::STRING) return CL_STR;
    if (e.is_ref() && c == tc::ARRAY) return CL_ARR;
    if (user_of(e)) return CL_USER;
    return CL_OTHER;
}

int bytes_cmp(std::string_view a, std::string_view b) noexcept {
    const size_t n = a.size() < b.size() ? a.size() : b.size();
    const int r = n ? std::memcmp(a.data(), b.data(), n) : 0;
    if (r != 0) return r < 0 ? -1 : 1;
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return 0;
}

std::optional<int> order_d(AnyVal a, AnyVal b, int depth = 0) noexcept {
    if (depth > kMaxDepth) return std::nullopt;     // a cycle or an over-deep chain: unordered
    const int ca = class_of(a), cb = class_of(b);
    // Classes decide first: a map orders after every array. Two values both of the
    // unordered class are refused, where Writ/Logos panics.
    if (ca != cb) return ca < cb ? -1 : 1;
    if (ca == CL_OTHER) return std::nullopt;
    if (ca == CL_NULL) return 0;
    if (ca == CL_BOOL) { bool x = a.as_bool(), y = b.as_bool(); return x == y ? 0 : (y ? -1 : 1); }
    if (ca == CL_NUM) return num_cmp(num_of(a), num_of(b));
    if (ca == CL_STR) return bytes_cmp(str_of(a), str_of(b));
    if (ca == CL_USER) {
        const UserDatatype *da = user_of(a), *db = user_of(b);
        if (da != db) return da->code < db->code ? -1 : 1;
        return user_cmp(da, a.resolve(), b.resolve());
    }
    const auto* xa = reinterpret_cast<const ObjectArray*>(a.resolve());
    const auto* xb = reinterpret_cast<const ObjectArray*>(b.resolve());
    const uint64_t la = xa->size(), lb = xb->size(), n = la < lb ? la : lb;
    for (uint64_t i = 0; i < n; ++i) {
        auto r = order_d(xa->get(i), xb->get(i), depth + 1);
        if (!r || *r != 0) return r;
    }
    if (la != lb) return la < lb ? -1 : 1;
    return 0;
}

// ── equality (mem.writ.equal) ───────────────────────────────────────────────────
// A pair of objects already on the comparison path is assumed equal (coinductive,
// as Writ/Logos writ_equal): cyclic documents compare and the walk ends.
struct EqPath { const uint8_t* a; const uint8_t* b; const EqPath* up; };
bool equal_v(AnyVal a, AnyVal b, int depth, const EqPath* path) noexcept;

bool equal_d(AnyVal a, AnyVal b, int depth, const EqPath* path = nullptr) noexcept {
    if (depth > kMaxDepth) return false;
    if (a.is_ref() && b.is_ref()) {
        const uint8_t* pa = a.resolve(); const uint8_t* pb = b.resolve();
        for (const EqPath* q = path; q; q = q->up) if (q->a == pa && q->b == pb) return true;
        const EqPath here{pa, pb, path};
        return equal_v(a, b, depth, &here);
    }
    return equal_v(a, b, depth, path);
}

bool equal_v(AnyVal a, AnyVal b, int depth, const EqPath* path) noexcept {
    if (a.is_null()) return b.is_null();
    if (b.is_null()) return false;
    if (is_bool(a) || is_bool(b)) return is_bool(a) && is_bool(b) && a.as_bool() == b.as_bool();
    if (is_int(a) || is_int(b)) return is_int(a) && is_int(b) && num_cmp(num_of(a), num_of(b)) == 0;
    if (is_float(a) || is_float(b)) return is_float(a) && is_float(b) && as_f64(a) == as_f64(b);
    if (is_string(a) || is_string(b)) return is_string(a) && is_string(b) && str_of(a) == str_of(b);
    if (is_array(a) || is_array(b)) {
        if (!(is_array(a) && is_array(b))) return false;
        const auto* xa = reinterpret_cast<const ObjectArray*>(a.resolve());
        const auto* xb = reinterpret_cast<const ObjectArray*>(b.resolve());
        if (xa->size() != xb->size()) return false;
        for (uint64_t i = 0; i < xa->size(); ++i)
            if (!equal_d(xa->get(i), xb->get(i), depth + 1, path)) return false;
        return true;
    }
    if (is_tinymap(a) || is_tinymap(b)) {
        if (!(is_tinymap(a) && is_tinymap(b))) return false;
        const auto* ta = reinterpret_cast<const TinyObjectMap*>(a.resolve());
        const auto* tb = reinterpret_cast<const TinyObjectMap*>(b.resolve());
        if (ta->schema_type_code() != tb->schema_type_code() || ta->size() != tb->size()) return false;
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k) {
            if (ta->has_key(k) != tb->has_key(k)) return false;
            if (ta->has_key(k) && !equal_d(ta->get(k), tb->get(k), depth + 1, path)) return false;
        }
        return true;
    }
    // Entrywise in stored order (a SORTED_PG map's order is its keys', so set equality).
    if (is_ordmap(a) || is_ordmap(b)) {
        if (!(is_ordmap(a) && is_ordmap(b))) return false;
        const auto* oa = reinterpret_cast<const OrderedMap*>(a.resolve());
        const auto* ob = reinterpret_cast<const OrderedMap*>(b.resolve());
        if (oa->size() != ob->size()) return false;
        for (uint64_t i = 0; i < oa->size(); ++i)
            if (oa->key_at(i) != ob->key_at(i) || !equal_d(oa->val_at(i), ob->val_at(i), depth + 1, path)) return false;
        return true;
    }
    if (is_map(a) || is_map(b)) {
        if (!(is_map(a) && is_map(b))) return false;
        const auto* ma = reinterpret_cast<const ObjectMap*>(a.resolve());
        const auto* mb = reinterpret_cast<const ObjectMap*>(b.resolve());
        if (ma->size() != mb->size()) return false;
        bool eq = true;
        ma->for_each([&](std::string_view k, AnyVal v) { if (eq && !equal_d(v, mb->get(k), depth + 1, path)) eq = false; });
        return eq;
    }
    if (!a.is_ref() || !b.is_ref()) return a.raw() == b.raw();
    const uint8_t* pa = a.resolve();
    const uint8_t* pb = b.resolve();
    const uint64_t ta = tag_of(pa);
    if (ta != tag_of(pb)) return false;
    if (ta >= tc::ARRAY_U8 && ta <= tc::ARRAY_F64) {
        uint64_t na, nb; std::memcpy(&na, pa, 8); std::memcpy(&nb, pb, 8);
        if (na != nb) return false;
        const size_t bytes = size_t(na) * size_t(elem_width(ta));
        return bytes == 0 || std::memcmp(typed_elems(pa), typed_elems(pb), bytes) == 0;
    }
    if (ta >= tc::MAP_I32 && ta <= tc::MAP_U64) {
        const TMap ma(pa, ta), mb(pb, ta);
        if (ma.n != mb.n) return false;
        for (int64_t i = 0; i < ma.n; ++i) {
            bool found = false;
            for (int64_t j = 0; j < ma.n; ++j) {
                if (mb.key(j) == ma.key(i)) {
                    if (!equal_d(ma.val(i), mb.val(j), depth + 1, path)) return false;
                    found = true; break;
                }
            }
            if (!found) return false;
        }
        return true;
    }
    if (ta == tc::TYPEDVALUE) {
        for (int f = 0; f < 3; ++f)
            if (!equal_d(at_rest(pa + f * 8), at_rest(pb + f * 8), depth + 1, path)) return false;
        return true;
    }
    if (ta == tc::DECIMAL) return num_cmp(num_of(a), num_of(b)) == 0;
    if (ta == tc::PARAMETER)
        return equal_d(at_rest(pa), at_rest(pb), depth + 1, path) && equal_d(at_rest(pa + 8), at_rest(pb + 8), depth + 1, path);
    if (ta == tc::ROW) {
        const auto* ra = reinterpret_cast<const Row*>(pa);
        const auto* rb = reinterpret_cast<const Row*>(pb);
        if (ra->span() != rb->span()) return false;
        for (int64_t c = 0; c < ra->span(); ++c) {
            if (ra->contains(c) != rb->contains(c)) return false;
            if (ra->contains(c) && !equal_d(ra->get(c), rb->get(c), depth + 1, path)) return false;
        }
        return true;
    }
    // A registered user datatype: compare == 0 when it has one (a value equality), else
    // its bytes (ADR 0062 R11g).
    if (const UserDatatype* dt = find_user_datatype(ta)) {
        if (dt->compare) return user_cmp(dt, pa, pb) == 0;
        const UserValue x = user_value_of(*dt, pa), y = user_value_of(*dt, pb);
        return x.len == y.len && (x.len == 0 || std::memcmp(x.data, y.data, x.len) == 0);
    }
    // An unknown tagged object: identity.
    return pa == pb;
}

// ── hash (mem.writ.hashing) ─────────────────────────────────────────────────────
constexpr uint64_t kFnvInit = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;
uint64_t mix_byte(uint64_t h, uint8_t b) noexcept { return (h ^ b) * kFnvPrime; }
uint64_t mix(uint64_t h, uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) h = (h ^ ((v >> (i * 8)) & 0xFF)) * kFnvPrime;
    return h;
}
uint64_t float_hash_bits(double x) noexcept {
    if (x == 0.0) return 0;
    if (x != x) return 0x7FF8000000000000ull;
    uint64_t b; std::memcpy(&b, &x, 8); return b;
}
uint64_t hash_str(std::string_view s) noexcept {
    uint64_t h = mix(mix(kFnvInit, 5), s.size());
    for (unsigned char c : s) h = mix_byte(h, c);
    return h;
}

uint64_t hash_v(AnyVal v, int depth = 0) noexcept {
    // Past kMaxDepth a subtree hashes as null, as Writ/Logos writ_hash (a cycle stays bounded).
    if (v.is_null() || depth > kMaxDepth) return mix(kFnvInit, 0);
    if (is_bool(v)) return mix(mix(kFnvInit, 2), v.as_bool() ? 1 : 0);
    if (is_int(v)) return mix(mix(kFnvInit, 3), uint64_t(as_i64(v)));
    if (is_float(v)) return mix(mix(kFnvInit, 4), float_hash_bits(as_f64(v)));
    if (is_string(v)) return hash_str(str_of(v));
    if (is_array(v)) {
        const auto* a = reinterpret_cast<const ObjectArray*>(v.resolve());
        uint64_t h = mix(mix(kFnvInit, 6), a->size());
        for (uint64_t i = 0; i < a->size(); ++i) h = mix(h, hash_v(a->get(i), depth + 1));
        return h;
    }
    if (is_ordmap(v)) {   // order-sensitive, as its equality
        const auto* m = reinterpret_cast<const OrderedMap*>(v.resolve());
        uint64_t h = mix(mix(kFnvInit, 8), m->size());
        m->for_each([&](std::string_view k, AnyVal x) { h = mix(mix(h, hash_str(k)), hash_v(x, depth + 1)); });
        return h;
    }
    if (is_map(v)) {
        const auto* m = reinterpret_cast<const ObjectMap*>(v.resolve());
        uint64_t h = mix(mix(kFnvInit, 7), m->size());
        uint64_t acc = 0;
        m->for_each([&](std::string_view k, AnyVal x) { acc ^= mix(hash_str(k), hash_v(x, depth + 1)); });
        return mix(h, acc);
    }
    if (!v.is_ref()) return mix(kFnvInit, uint64_t(v.raw()));
    const uint8_t* p = v.resolve();
    const uint64_t t = tag_of(p);
    if (t >= tc::ARRAY_U8 && t <= tc::ARRAY_F64) {
        uint64_t n; std::memcpy(&n, p, 8);
        uint64_t h = mix(mix(kFnvInit, t), n);
        const uint8_t* e = typed_elems(p);
        for (uint64_t i = 0; i < n * uint64_t(elem_width(t)); ++i) h = mix_byte(h, e[i]);
        return h;
    }
    if (t >= tc::MAP_I32 && t <= tc::MAP_U64) {
        const TMap m(p, t);
        uint64_t acc = 0;
        for (int64_t i = 0; i < m.n; ++i) acc ^= mix(mix(kFnvInit, uint64_t(m.key(i))), hash_v(m.val(i), depth + 1));
        return mix(mix(kFnvInit, t), acc);
    }
    if (t == tc::TYPEDVALUE) {
        uint64_t h = mix(kFnvInit, t);
        for (int f = 0; f < 3; ++f) h = mix(h, hash_v(at_rest(p + f * 8), depth + 1));
        return h;
    }
    if (t == tc::TINYMAP) {
        const auto* m = reinterpret_cast<const TinyObjectMap*>(p);
        uint64_t h = mix(mix(kFnvInit, t), m->schema_type_code());
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k)
            if (m->has_key(k)) h = mix(mix(h, k), hash_v(m->get(k), depth + 1));
        return h;
    }
    if (t == tc::DECIMAL) {
        const auto* d = reinterpret_cast<const Decimal*>(p);
        uint64_t c = d->coeff, s = d->spec & 0xFFF;
        const uint64_t neg = (c != 0 && (d->spec >> 31) != 0) ? 1 : 0;
        if (c == 0) s = 0;
        while (c != 0 && s > 0 && c % 10 == 0) { c /= 10; --s; }
        return mix(mix(mix(mix(kFnvInit, t), neg), c), s);
    }
    if (t == tc::PARAMETER) return mix(mix(mix(kFnvInit, t), hash_v(at_rest(p), depth + 1)), hash_v(at_rest(p + 8), depth + 1));
    if (t == tc::ROW) {                                   // span, then each present column and value
        const auto* rw = reinterpret_cast<const Row*>(p);
        uint64_t h = mix(mix(kFnvInit, t), static_cast<uint64_t>(rw->span()));
        for (int64_t c = 0; c < rw->span(); ++c)
            if (rw->contains(c)) h = mix(mix(h, static_cast<uint64_t>(c)), hash_v(rw->get(c), depth + 1));
        return h;
    }
    if (const UserDatatype* dt = find_user_datatype(t)) {   // its hash, or its bytes (ADR 0062 R11g)
        const UserValue uv = user_value_of(*dt, p);
        if (dt->hash) return mix(mix(kFnvInit, t), dt->hash(uv.data, uv.len));
        uint64_t h = mix(kFnvInit, t);
        if (dt->size == 0) h = mix(h, uv.len);
        for (uint32_t i = 0; i < uv.len; ++i) h = mix_byte(h, uv.data[i]);
        return h;
    }
    return mix(kFnvInit, t);
}

// ── validation (mem.writ.check) ─────────────────────────────────────────────────
bool check_v(AnyVal v, std::unordered_set<const uint8_t*>& seen, int depth) noexcept {
    if (v.is_null()) return true;
    if (v.is_pod()) {
        const uint8_t c = v.pod_code();
        if (c == 1 || c == 2 || c == 23 || c == 110 || c == 127) return true;
        if (c >= 16 && c <= 22) return true;
        return is_int(v) || is_bool(v);
    }
    const uint8_t* p = v.resolve();
    if (!p) return false;
    const uint64_t t = tag_of(p);
    if (t == 0) return false;
    // Each object once: shared subtrees and cycles (legal) are not re-walked; as Writ/Logos.
    if (depth > kMaxDepth) return false;
    if (!seen.insert(p).second) return true;
    if (t == tc::STRING) return true;
    if (t == tc::ARRAY) {
        const auto* a = reinterpret_cast<const ObjectArray*>(p);
        for (uint64_t i = 0; i < a->size(); ++i) if (!check_v(a->get(i), seen, depth + 1)) return false;
        return true;
    }
    if (t == tc::ORDMAP) {
        const auto* m = reinterpret_cast<const OrderedMap*>(p);
        if (m->size() > m->capacity() || (m->flags() & ~OrderedMap::SORTED_PG)) return false;
        for (uint64_t i = 0; i < m->size(); ++i) {
            if (m->sorted_pg() && i && !OrderedMap::pg_less(m->key_at(i - 1), m->key_at(i))) return false;
            if (!check_v(m->val_at(i), seen, depth + 1)) return false;
        }
        return true;
    }
    if (t == tc::MAP) {
        const auto* m = reinterpret_cast<const ObjectMap*>(p);
        if (m->size() > m->capacity()) return false;
        bool ok = true;
        m->for_each([&](std::string_view, AnyVal x) { if (ok && !check_v(x, seen, depth + 1)) ok = false; });
        return ok;
    }
    if (t == tc::I64 || t == tc::U64 || t == tc::F32 || t == tc::F64) return true;
    if (t >= tc::ARRAY_U8 && t <= tc::ARRAY_F64) {
        uint64_t sz, cap; std::memcpy(&sz, p, 8); std::memcpy(&cap, p + 8, 8);
        return sz <= cap;
    }
    if (t >= tc::MAP_I32 && t <= tc::MAP_U64) {
        int64_t sz, cap; std::memcpy(&sz, p, 8); std::memcpy(&cap, p + 8, 8);
        if (sz < 0 || sz > cap) return false;
        const TMap m(p, t);
        for (int64_t i = 0; i < sz; ++i) if (!check_v(m.val(i), seen, depth + 1)) return false;
        return true;
    }
    if (t == tc::TYPEDVALUE) {
        for (int f = 0; f < 3; ++f) if (!check_v(at_rest(p + f * 8), seen, depth + 1)) return false;
        return true;
    }
    if (t == tc::TINYMAP) {
        const auto* m = reinterpret_cast<const TinyObjectMap*>(p);
        if (m->size() > m->capacity()) return false;
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k)
            if (m->has_key(k) && !check_v(m->get(k), seen, depth + 1)) return false;
        return true;
    }
    if (t == tc::DECIMAL) return true;
    if (t == tc::PARAMETER) return is_string(at_rest(p)) && check_v(at_rest(p + 8), seen, depth + 1);
    if (t == tc::ROW) {
        const auto* rw = reinterpret_cast<const Row*>(p);
        for (int64_t c = 0; c < rw->span(); ++c)
            if (rw->contains(c) && !check_v(rw->get(c), seen, depth + 1)) return false;
        return true;
    }
    // A registered user datatype: its check (ADR 0062 R11g); other user datatype
    // tags (>= 129) are opaque but legal.
    if (const UserDatatype* dt = find_user_datatype(t)) {
        const UserValue uv = user_value_of(*dt, p);
        return (dt->size || uv.len <= USER_VALUE_MAX) && (!dt->check || !dt->check(uv.data, uv.len));
    }
    return t >= 129;
}

} // namespace

bool writ_equal(AnyVal a, AnyVal b) noexcept { return equal_d(a, b, 0); }
int writ_num_order(AnyVal a, AnyVal b) noexcept { return num_cmp(num_of(a), num_of(b)); }
std::optional<int> writ_order(AnyVal a, AnyVal b) noexcept { return order_d(a, b); }
uint64_t writ_hash(AnyVal v) noexcept { return hash_v(v); }
bool writ_check(AnyVal v) noexcept { std::unordered_set<const uint8_t*> seen; return check_v(v, seen, 0); }

} // namespace logos::writ
