// Logos project — https://github.com/victor-smirnov/logos

#include <logos/writ/user_datatype.hpp>
#include <logos/writ/binary_codec.hpp>
#include <logos/writ/type_tag.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/varint.hpp>
#include <logos/writ/any_val.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/ordered_map.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/typed_array.hpp>
#include <logos/writ/map.hpp>
#include <logos/writ/compound_types.hpp>
#include <logos/writ/row.hpp>

#include <algorithm>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace logos::writ {
namespace {

// Nesting bound of both walkers (as Writ/Logos `mem.writ.wbs`): a stream can nest an
// array in 3 bytes per level, so byte bounds alone do not bound recursion.
constexpr int kMaxDepth = 4096;

// The writer's refusal: a kind with no body in the format, or nesting past kMaxDepth.
struct EncodeState { bool ok = true; };

// ── write helpers (append to a byte vector) ────────────────────────────────────
void w_byte(std::vector<uint8_t>& o, uint8_t b) { o.push_back(b); }
void w_varint(std::vector<uint8_t>& o, uint64_t v) {
    uint8_t buf[8]; size_t n = varint_encode(v, buf); o.insert(o.end(), buf, buf + n);
}
void w_raw(std::vector<uint8_t>& o, const void* p, size_t n) {
    auto* b = static_cast<const uint8_t*>(p); o.insert(o.end(), b, b + n);
}

void enc_av(AnyVal av, std::vector<uint8_t>& o, EncodeState& st, int depth);

template <typename T>
void enc_typed_array(const uint8_t* obj, std::vector<uint8_t>& o) {
    auto* a = reinterpret_cast<const TypedArray<T>*>(obj);
    w_varint(o, a->size());
    for (uint64_t i = 0; i < a->size(); ++i) { T v = a->get(i); w_raw(o, &v, sizeof(T)); }
}
template <typename K>
void enc_typed_map(const uint8_t* obj, std::vector<uint8_t>& o, EncodeState& st, int depth) {
    auto* m = reinterpret_cast<const TypedMap<K>*>(obj);
    w_varint(o, m->size());
    m->for_each([&](K key, AnyVal val) { w_raw(o, &key, sizeof(K)); enc_av(val, o, st, depth + 1); });
}

void enc_obj(const uint8_t* obj, std::vector<uint8_t>& o, EncodeState& st, int depth) {
    uint64_t tag = TypeTag::read_before(obj).type_code();
    w_varint(o, tag);
    switch (tag) {
    case tc::STRING: {
        auto* s = reinterpret_cast<const ArenaString*>(obj);
        auto sv = s->view(); w_varint(o, sv.size()); w_raw(o, sv.data(), sv.size()); break;
    }
    case tc::ARRAY: {
        auto* a = reinterpret_cast<const ObjectArray*>(obj);
        w_varint(o, a->size());
        for (uint64_t i = 0; i < a->size(); ++i) enc_av(a->get(i), o, st, depth + 1); break;
    }
    case tc::MAP: {
        // Entries in key byte order (U1): one map is one byte sequence on both sides.
        auto* m = reinterpret_cast<const ObjectMap*>(obj);
        std::vector<std::pair<std::string_view, AnyVal>> es;
        m->for_each([&](std::string_view k, AnyVal v) { es.emplace_back(k, v); });
        std::sort(es.begin(), es.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        w_varint(o, es.size());
        for (const auto& [k, v] : es) {
            w_varint(o, k.size()); w_raw(o, k.data(), k.size()); enc_av(v, o, st, depth + 1);
        }
        break;
    }
    case tc::ORDMAP: {   // flags, then the entries in stored order (the order is the value)
        auto* m = reinterpret_cast<const OrderedMap*>(obj);
        w_varint(o, m->flags()); w_varint(o, m->size());
        m->for_each([&](std::string_view k, AnyVal v) {
            w_varint(o, k.size()); w_raw(o, k.data(), k.size()); enc_av(v, o, st, depth + 1);
        });
        break;
    }
    case tc::TINYMAP: {
        auto* t = reinterpret_cast<const TinyObjectMap*>(obj);
        w_varint(o, t->capacity()); w_varint(o, t->size());
        w_varint(o, t->schema_type_code());
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k)
            if (t->has_key(k)) { w_byte(o, k); enc_av(t->get(k), o, st, depth + 1); }
        break;
    }
    case tc::DECIMAL: {
        auto* d = reinterpret_cast<const Decimal*>(obj);
        w_raw(o, &d->spec, sizeof(uint32_t)); w_raw(o, &d->coeff, sizeof(uint64_t)); break;
    }
    case tc::I64: case tc::U64: case tc::F32: case tc::F64:
        w_raw(o, obj, 8); break;
    case tc::TYPEDVALUE: {
        auto* t = reinterpret_cast<const TypedValue*>(obj);
        enc_av(t->type_name, o, st, depth + 1); enc_av(t->params, o, st, depth + 1);
        enc_av(t->init, o, st, depth + 1); break;
    }
    case tc::PARAMETER: {
        auto* p = reinterpret_cast<const Parameter*>(obj);
        enc_av(p->name, o, st, depth + 1); enc_av(p->value, o, st, depth + 1); break;
    }
    case tc::ARRAY_U8:  enc_typed_array<uint8_t>(obj, o);  break;
    case tc::ARRAY_U16: enc_typed_array<uint16_t>(obj, o); break;
    case tc::ARRAY_U32: enc_typed_array<uint32_t>(obj, o); break;
    case tc::ARRAY_U64: enc_typed_array<uint64_t>(obj, o); break;
    case tc::ARRAY_I8:  enc_typed_array<int8_t>(obj, o);   break;
    case tc::ARRAY_I16: enc_typed_array<int16_t>(obj, o);  break;
    case tc::ARRAY_I32: enc_typed_array<int32_t>(obj, o);  break;
    case tc::ARRAY_I64: enc_typed_array<int64_t>(obj, o);  break;
    case tc::ARRAY_F32: enc_typed_array<float>(obj, o);    break;
    case tc::ARRAY_F64: enc_typed_array<double>(obj, o);   break;
    case tc::MAP_I32: enc_typed_map<int32_t>(obj, o, st, depth);  break;
    case tc::MAP_U32: enc_typed_map<uint32_t>(obj, o, st, depth); break;
    case tc::MAP_I64: enc_typed_map<int64_t>(obj, o, st, depth);  break;
    case tc::MAP_U64: enc_typed_map<uint64_t>(obj, o, st, depth); break;
    case tc::ROW: {
        // The M presence atoms verbatim, then each present value in column order.
        auto* rw = reinterpret_cast<const Row*>(obj);
        w_raw(o, rw->atom_words(), static_cast<size_t>(8 * rw->atoms()));
        for (int64_t i = 0; i < rw->count(); ++i) enc_av(rw->slots()[i], o, st, depth + 1);
        break;
    }
    // Anything else: no body in the format. Refused, never written as a tag with no body.
    default:
        // A registered user datatype: its bytes (ADR 0062 R11g).
        if (const UserDatatype* dt = find_user_datatype(tag)) {   // a fixed value's bytes; a variable one's length first
            const UserValue uv = user_value_of(*dt, obj);
            if (dt->size == 0) w_varint(o, uv.len);
            w_raw(o, uv.data, uv.len);
            break;
        }
        st.ok = false; break;
    }
}

void enc_av(AnyVal av, std::vector<uint8_t>& o, EncodeState& st, int depth) {
    if (!st.ok) return;
    if (depth > kMaxDepth) { st.ok = false; return; }
    if (av.is_null()) { w_byte(o, 0); return; }
    if (av.is_pod())  { w_byte(o, 1); int64_t w = av.raw(); w_raw(o, &w, 8); return; }
    w_byte(o, 2); enc_obj(av.resolve(), o, st, depth);
}

// ── read cursor (bounds-checked; sets ok=false on overrun) ──────────────────────
struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;

    uint8_t u8() { if (p >= end) { ok = false; return 0; } return *p++; }
    uint64_t varint() {
        if (p >= end) { ok = false; return 0; }
        // The prefix sizes the varint: check it fits BEFORE decoding past it.
        const size_t n = *p < 249 ? 1 : size_t(*p - 248) + 1;
        if (size_t(end - p) < n) { ok = false; return 0; }
        VarIntResult r = varint_decode(p);
        p += r.bytes_read; return r.value;
    }
    // A count of items each at least `min_bytes` long, bounded by the bytes left
    // before any (untrusted) allocation.
    uint64_t count(size_t min_bytes) {
        uint64_t n = varint();
        if (ok && n > uint64_t(end - p) / min_bytes) { ok = false; return 0; }
        return n;
    }
    const uint8_t* take(size_t n) {
        if (!ok || n > size_t(end - p)) { ok = false; return nullptr; }
        const uint8_t* r = p; p += n; return r;
    }
};

AnyVal dec_av(Reader& r, Arena& a, int depth);

template <typename T>
void* dec_typed_array(Reader& r, Arena& a) {
    uint64_t n = r.count(sizeof(T)); if (!r.ok) return nullptr;
    auto res = TypedArray<T>::create(a, n ? n : 1); if (!res) { r.ok = false; return nullptr; }
    TypedArray<T>* d = *res;
    for (uint64_t i = 0; i < n; ++i) {
        const uint8_t* b = r.take(sizeof(T)); if (!b) return d;
        T v; std::memcpy(&v, b, sizeof(T)); (void)d->push_back(v, a);
    }
    return d;
}
template <typename K>
void* dec_typed_map(Reader& r, Arena& a, int depth) {
    uint64_t n = r.count(sizeof(K) + 1); if (!r.ok) return nullptr;
    auto res = TypedMap<K>::create(a, n ? n : 1); if (!res) { r.ok = false; return nullptr; }
    TypedMap<K>* d = *res;
    for (uint64_t i = 0; i < n; ++i) {
        const uint8_t* b = r.take(sizeof(K)); if (!b) return d;
        K key; std::memcpy(&key, b, sizeof(K)); d->put(key, dec_av(r, a, depth + 1));
    }
    return d;
}

void* dec_obj(Reader& r, Arena& a, int depth) {
    uint64_t tag = r.varint();
    switch (tag) {
    case tc::STRING: {
        uint64_t len = r.count(1); const uint8_t* b = r.take(len); if (!b) return nullptr;
        auto res = ArenaString::create(a, {reinterpret_cast<const char*>(b), len});
        if (!res) { r.ok = false; return nullptr; } return *res;
    }
    case tc::ARRAY: {
        uint64_t n = r.count(1); if (!r.ok) return nullptr;
        auto res = ObjectArray::create(a, n ? n : 1); if (!res) { r.ok = false; return nullptr; }
        ObjectArray* d = *res;
        for (uint64_t i = 0; i < n && r.ok; ++i) (void)d->push_back(dec_av(r, a, depth + 1), a);
        return d;
    }
    case tc::MAP: {
        uint64_t n = r.count(2); if (!r.ok) return nullptr;
        auto res = ObjectMap::create(a, n ? n * 2 : 8); if (!res) { r.ok = false; return nullptr; }
        ObjectMap* d = *res;
        for (uint64_t i = 0; i < n && r.ok; ++i) {
            uint64_t kl = r.count(1); const uint8_t* kb = r.take(kl); if (!kb) return d;
            std::string_view key{reinterpret_cast<const char*>(kb), kl};
            AnyVal v = dec_av(r, a, depth + 1);
            const uint64_t before = d->size();
            (void)d->put(key, v, a);
            if (d->size() != before + 1) r.ok = false;               // a key twice
        }
        return d;
    }
    case tc::ORDMAP: {
        const uint64_t fl = r.varint();
        uint64_t n = r.count(2); if (!r.ok || (fl & ~OrderedMap::SORTED_PG)) { r.ok = false; return nullptr; }
        // Appended as given (no flag yet), so a misordered SORTED_PG stream is refused, not re-sorted.
        auto res = OrderedMap::create(a, n ? n : 1); if (!res) { r.ok = false; return nullptr; }
        OrderedMap* d = *res;
        for (uint64_t i = 0; i < n && r.ok; ++i) {
            uint64_t kl = r.count(1); const uint8_t* kb = r.take(kl); if (!kb) return d;
            std::string_view key{reinterpret_cast<const char*>(kb), kl};
            if ((fl & OrderedMap::SORTED_PG) && i && !OrderedMap::pg_less(d->key_at(i - 1), key)) { r.ok = false; return d; }
            AnyVal v = dec_av(r, a, depth + 1);
            const uint64_t before = d->size();
            (void)d->put(key, v, a);
            if (d->size() != before + 1) r.ok = false;               // a key twice
        }
        if (r.ok && (fl & OrderedMap::SORTED_PG)) { auto k = d->adopt_sorted_pg(a); if (!k || !*k) r.ok = false; }
        return d;
    }
    case tc::TINYMAP: {
        uint64_t cap = r.varint(); uint64_t cnt = r.varint();
        uint64_t schema = r.varint();
        if (!r.ok || cap > TinyObjectMap::MAX_KEYS || cnt > cap) { r.ok = false; return nullptr; }
        auto res = TinyObjectMap::create(a, cap); if (!res) { r.ok = false; return nullptr; }
        TinyObjectMap* d = *res;
        d->set_schema_type_code(schema);
        for (uint64_t i = 0; i < cnt && r.ok; ++i) {
            uint8_t k = r.u8();
            if (!r.ok || k >= TinyObjectMap::MAX_KEYS || d->has_key(k)) { r.ok = false; return d; }
            (void)d->put(k, dec_av(r, a, depth + 1), a);
        }
        return d;
    }
    case tc::DECIMAL: {
        const uint8_t* sp = r.take(4); const uint8_t* cf = r.take(8); if (!sp || !cf) return nullptr;
        uint32_t spec; uint64_t coeff; std::memcpy(&spec, sp, 4); std::memcpy(&coeff, cf, 8);
        auto res = Decimal::create(a, coeff, spec & Decimal::SCALE_MASK, (spec & Decimal::SIGN_BIT) != 0);
        if (!res) { r.ok = false; return nullptr; } return *res;
    }
    case tc::I64: case tc::U64: case tc::F32: case tc::F64: {
        const uint8_t* b = r.take(8); if (!b) return nullptr;
        auto res = a.allocate(8, 8, TypeTag{tag}); if (!res) { r.ok = false; return nullptr; }
        std::memcpy(*res, b, 8); return *res;
    }
    case tc::TYPEDVALUE: {
        auto res = TypedValue::create(a, AnyVal::null(), AnyVal::null(), AnyVal::null());
        if (!res) { r.ok = false; return nullptr; } TypedValue* d = *res;
        d->type_name = dec_av(r, a, depth + 1); d->params = dec_av(r, a, depth + 1);
        d->init = dec_av(r, a, depth + 1); return d;
    }
    case tc::PARAMETER: {
        auto res = Parameter::create(a, AnyVal::null(), AnyVal::null());
        if (!res) { r.ok = false; return nullptr; } Parameter* d = *res;
        d->name = dec_av(r, a, depth + 1); d->value = dec_av(r, a, depth + 1); return d;
    }
    case tc::ROW: {
        // Atom 0 carries the span; the span sizes the bitmap. Canonical: the span is
        // the highest present column + 1 (0 when empty), no bit at or above it.
        const uint8_t* a0p = r.take(8); if (!a0p) return nullptr;
        uint64_t a0; std::memcpy(&a0, a0p, 8);
        const int64_t span = static_cast<int64_t>((a0 >> 48) & 0xFFFF);
        const int64_t m = Row::atoms_for_span(span);
        const uint8_t* rest = r.take(static_cast<size_t>(8 * (m - 1))); if (!r.ok) return nullptr;
        std::vector<uint64_t> atoms(static_cast<size_t>(m));
        atoms[0] = a0;
        if (m > 1) std::memcpy(atoms.data() + 1, rest, static_cast<size_t>(8 * (m - 1)));
        int64_t n = 0, top = -1;
        for (int64_t k = 0; k < m; ++k) {
            const uint64_t w = k == 0 ? a0 & 0x0000FFFFFFFFFFFFull : atoms[k];
            n += std::popcount(w);
            if (w) top = (k == 0 ? 0 : Row::ATOM0_BITS + (k - 1) * 64) + (63 - std::countl_zero(w));
        }
        if (top + 1 != span || uint64_t(n) > uint64_t(r.end - r.p)) { r.ok = false; return nullptr; }
        auto res = Row::create(a, atoms.data(), m); if (!res) { r.ok = false; return nullptr; }
        Row* d = *res;
        for (int64_t i = 0; i < n && r.ok; ++i) d->slots()[i] = dec_av(r, a, depth + 1);
        return d;
    }
    case tc::ARRAY_U8:  return dec_typed_array<uint8_t>(r, a);
    case tc::ARRAY_U16: return dec_typed_array<uint16_t>(r, a);
    case tc::ARRAY_U32: return dec_typed_array<uint32_t>(r, a);
    case tc::ARRAY_U64: return dec_typed_array<uint64_t>(r, a);
    case tc::ARRAY_I8:  return dec_typed_array<int8_t>(r, a);
    case tc::ARRAY_I16: return dec_typed_array<int16_t>(r, a);
    case tc::ARRAY_I32: return dec_typed_array<int32_t>(r, a);
    case tc::ARRAY_I64: return dec_typed_array<int64_t>(r, a);
    case tc::ARRAY_F32: return dec_typed_array<float>(r, a);
    case tc::ARRAY_F64: return dec_typed_array<double>(r, a);
    case tc::MAP_I32: return dec_typed_map<int32_t>(r, a, depth);
    case tc::MAP_U32: return dec_typed_map<uint32_t>(r, a, depth);
    case tc::MAP_I64: return dec_typed_map<int64_t>(r, a, depth);
    case tc::MAP_U64: return dec_typed_map<uint64_t>(r, a, depth);
    default:
        if (const UserDatatype* dt = find_user_datatype(tag)) {
            uint64_t len = dt->size;
            if (len == 0) { len = r.varint(); if (!r.ok || len > USER_VALUE_MAX) { r.ok = false; return nullptr; } }
            const uint8_t* b = r.take(len); if (!b) return nullptr;
            auto res = new_user_value(a, tag, b, uint32_t(len)); if (!res) { r.ok = false; return nullptr; }
            return const_cast<uint8_t*>(res->resolve());
        }
        r.ok = false; return nullptr;
    }
}

AnyVal dec_av(Reader& r, Arena& a, int depth) {
    if (!r.ok) return AnyVal::null();
    if (depth > kMaxDepth) { r.ok = false; return AnyVal::null(); }
    uint8_t kind = r.u8();
    if (!r.ok || kind == 0) return AnyVal::null();
    if (kind == 1) {
        const uint8_t* b = r.take(8); if (!b) return AnyVal::null();
        int64_t w; std::memcpy(&w, b, 8);
        if ((w & 1) != 1) { r.ok = false; return AnyVal::null(); }   // a Pod word has its tag bit
        return AnyVal::pod(w >> 8, static_cast<uint8_t>((w >> 1) & 0x7F));   // reconstruct Pod
    }
    if (kind != 2) { r.ok = false; return AnyVal::null(); }
    void* obj = dec_obj(r, a, depth);
    if (!r.ok || !obj) { r.ok = false; return AnyVal::null(); }
    AnyVal av; av.set_ref(obj); return av;
}

} // namespace

logos::expected<std::vector<uint8_t>> binary_encode(const WritCtr& doc) noexcept {
    std::vector<uint8_t> out;
    EncodeState st;
    enc_av(doc.root(), out, st, 0);
    if (!st.ok) return std::unexpected(logos::err(ErrCode::unencodable));
    return out;
}

logos::expected<WritCtr> binary_decode(const uint8_t* data, size_t size) noexcept {
    LOGOS_TRY(auto ctr, WritCtr::make());
    Reader r{data, data + size};
    AnyVal root = dec_av(r, ctr.arena(), 0);
    if (!r.ok || r.p != r.end) return std::unexpected(logos::err(ErrCode::parse_error));   // bytes left over: malformed
    ctr.set_root(root);
    return ctr;
}

} // namespace logos::writ
