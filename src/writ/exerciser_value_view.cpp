// Logos project — https://github.com/victor-smirnov/logos
//
// Memoria L2: ValueView, a Writ value given as "type code + raw body" with no
// tag before the body. The oracle is the AnyVal path: each value is made in a document the
// way WritCtr makes it (box_in / make_i64_in / make_str_in / TypedArray::create_from) and
// read through Object; the same value is then read through ValueView three ways — over the
// tagged arena object (ValueView::of_ref), over the arena body with the code given from
// outside, and over a TAGLESS copy of the body at an odd offset in a plain buffer (a dense
// row's slot / extension block). All readings must agree. Randomised over many seeds.

#include <logos/writ/document.hpp>
#include <logos/writ/value_view.hpp>
#include <logos/writ/view.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace logos::writ;

static int g_fail = 0;
#define CHECK(cond, what, seed) do { if (!(cond)) { if (g_fail++ < 20) std::printf("FAIL seed %llu: %s (%s)\n", (unsigned long long)(seed), #cond, (what)); } } while (0)

// A body copied into a buffer at offset `off` (no tag before it).
struct Tagless {
    std::vector<uint8_t> buf;
    size_t off;
    Tagless(const void* body, size_t n, size_t off_) : buf(n + off_ + 8, 0xA5), off(off_) { std::memcpy(buf.data() + off, body, n); }
    const void* body() const { return buf.data() + off; }
};

static bool same_bits(std::optional<double> a, std::optional<double> b) {
    if (a.has_value() != b.has_value()) return false;
    if (!a) return true;
    return std::memcmp(&*a, &*b, 8) == 0;
}

// Every scalar reading of `o` (the AnyVal path) and `v` (a ValueView) agrees.
static void agree(const Object& o, const ValueView& v, const char* what, uint64_t seed) {
    CHECK(o.as_i64() == v.as_i64(), what, seed);
    CHECK(o.as_u64() == v.as_u64(), what, seed);
    CHECK(same_bits(o.as_f64(), v.as_f64()), what, seed);
    CHECK(o.as_bool() == v.as_bool(), what, seed);
    CHECK(o.as_str() == v.as_str(), what, seed);
    CHECK(o.is_int() == v.is_int() && o.is_float() == v.is_float() && o.is_string() == v.is_string() && o.is_bool() == v.is_bool(), what, seed);
}

template <typename T>
static void typed_array_case(WritCtr& d, std::mt19937_64& rng, uint64_t seed) {
    const size_t n = rng() % 40;
    std::vector<T> xs(n);
    for (auto& x : xs) { uint64_t w = rng(); std::memcpy(&x, &w, sizeof(T)); }
    auto r = TypedArray<T>::create_from(d.arena(), xs.data(), n);
    CHECK(r.has_value(), "typed array alloc", seed);
    if (!r) return;
    const TypedArray<T>* a = *r;
    AnyVal av; av.set_ref(a);
    const ValueView tagged = ValueView::of_ref(av);
    CHECK(tagged.code() == typed_array_code<T>() && kind_code(tagged) == kind_code(av), "typed array code", seed);
    const ValueView outside(typed_array_code<T>(), a);
    for (const ValueView& v : {tagged, outside}) {
        auto s = v.template as_typed_array<T>();
        CHECK(s.has_value() && s->size() == n && v.size() == n, "typed array size", seed);
        if (s && s->size() == n && n) CHECK(std::memcmp(s->data(), xs.data(), n * sizeof(T)) == 0, "typed array elements", seed);
        CHECK(v.is_typed_array() && !v.is_int() && !v.as_i64() && !v.as_str(), "typed array kind", seed);
    }
    // Another element type of the same width is another code: nullopt, not a reinterpretation.
    if constexpr (std::is_same_v<T, int64_t>) CHECK(!outside.template as_typed_array<uint64_t>() && !outside.template as_typed_array<double>(), "typed array wrong T", seed);
    if constexpr (std::is_same_v<T, float>)   CHECK(!outside.template as_typed_array<int32_t>(), "typed array wrong T", seed);
    // A tagless copy of header + elements (one contiguous block when the elements follow the header
    // in the same chunk).
    const auto* hb = reinterpret_cast<const uint8_t*>(a);
    const auto* eb = reinterpret_cast<const uint8_t*>(a->data());
    const Chunk& head = d.arena().head();   // one allocation: the block must lie in one chunk
    if (n && eb > hb && hb >= head.data() && eb + n * sizeof(T) <= head.data() + head.capacity) {
        const size_t len = size_t(eb - hb) + n * sizeof(T);
        Tagless t(hb, len, 8 * (1 + rng() % 3));   // the header's u64 fields stay 8-aligned
        auto s = ValueView(typed_array_code<T>(), t.body()).template as_typed_array<T>();
        CHECK(s && s->size() == n && std::memcmp(s->data(), xs.data(), n * sizeof(T)) == 0, "typed array tagless", seed);
    }
}

static int64_t sext(uint64_t w, unsigned bits) { const unsigned sh = 64 - bits; return int64_t(w << sh) >> sh; }

static void run_seed(uint64_t seed) {
    std::mt19937_64 rng(seed);
    auto d = WritCtr::make();
    CHECK(d.has_value(), "document", seed);
    if (!d) return;
    Arena& a = d->arena();
    auto odd = [&] { return size_t(1 + rng() % 7); };

    for (int it = 0; it < 64; ++it) {
        // Full-width i64 / u64 / f64 / f32: boxed in the arena (the AnyVal path) vs the 8-byte slot.
        const uint64_t w = (it % 4 == 0) ? (it % 8 == 0 ? 0x8000000000000000ull : 0x7fffffffffffffffull) : rng();
        int64_t i; std::memcpy(&i, &w, 8);
        double f; std::memcpy(&f, &w, 8);
        float g; { uint32_t w32 = uint32_t(w); std::memcpy(&g, &w32, 4); }
        struct Case { uint64_t code; logos::expected<AnyVal> av; const void* raw; size_t n; const char* what; };
        Case cases[] = {
            {tc::I64, box_in<int64_t>(a, i, tc::I64), &i, 8, "i64"},
            {tc::U64, box_in<uint64_t>(a, w, tc::U64), &w, 8, "u64"},
            {tc::F64, box_in<double>(a, f, tc::F64), &f, 8, "f64"},
            {tc::F32, box_in<float>(a, g, tc::F32), &g, 4, "f32"},
        };
        for (auto& c : cases) {
            CHECK(c.av.has_value(), c.what, seed);
            if (!c.av) continue;
            const Object o(*c.av, d->holder());
            const ValueView tagged = ValueView::of_ref(*c.av);
            CHECK(tagged.code() == c.code && is_ref_of(tagged, c.code) && kind_code(tagged) == kind_code(*c.av), c.what, seed);
            agree(o, tagged, c.what, seed);
            agree(o, ValueView(c.code, c.av->resolve()), c.what, seed);
            Tagless t(c.raw, c.n, odd());
            agree(o, ValueView(c.code, t.body()), c.what, seed);
        }
        { const auto v = ValueView(tc::F32, &g).as_f32(); CHECK(v && std::memcmp(&*v, &g, 4) == 0, "as_f32", seed); }

        // An integer that fits i56: WritCtr makes an inline Pod; the slot holds the whole int64.
        const int64_t small = sext(rng(), 56);
        auto pod = make_i64_in(a, small);
        CHECK(pod.has_value() && pod->is_pod(), "i56 pod", seed);
        if (pod) {
            Tagless t(&small, 8, odd());
            agree(Object(*pod, d->holder()), ValueView(tc::WA_I56, t.body()), "i56", seed);
            CHECK(ValueView::of_ref(*pod).is_null(), "pod has no body", seed);
        }

        // Narrow inline codes: the body holds the narrow bytes.
        const uint64_t r = rng();
        Tagless tn(&r, 8, odd());
        CHECK(ValueView(tc::WT_I8, tn.body()).as_i64()  == sext(r & 0xff, 8), "i8", seed);
        CHECK(ValueView(tc::WT_U8, tn.body()).as_i64()  == int64_t(r & 0xff), "u8", seed);
        CHECK(ValueView(tc::WT_I16, tn.body()).as_i64() == sext(r & 0xffff, 16), "i16", seed);
        CHECK(ValueView(tc::WT_U16, tn.body()).as_i64() == int64_t(r & 0xffff), "u16", seed);
        CHECK(ValueView(tc::WT_I24, tn.body()).as_i64() == sext(r & 0xffffff, 24), "i24", seed);
        CHECK(ValueView(tc::WT_U24, tn.body()).as_u64() == (r & 0xffffff), "u24", seed);

        // Bool: the AnyVal Pod vs a one-byte body.
        const bool b = (r >> 13) & 1;
        const uint8_t bb = b ? uint8_t(1 + (r >> 20) % 255) : 0;   // any non-zero byte is true
        agree(Object(AnyVal::pod(b ? 1 : 0, uint8_t(tc::WA_BOOL)), d->holder()), ValueView(tc::WA_BOOL, &bb), "bool", seed);

        // Strings: random bytes (NULs included), lengths across the varint boundaries.
        const size_t len = (it % 5 == 0) ? 0 : (it % 5 == 1 ? 127 + rng() % 3 : rng() % 400);
        std::string s(len, '\0');
        for (auto& ch : s) ch = char(rng());
        auto sv = make_str_in(a, s);
        CHECK(sv.has_value(), "string alloc", seed);
        if (sv) {
            const Object o(*sv, d->holder());
            const ValueView tagged = ValueView::of_ref(*sv);
            CHECK(tagged.code() == tc::STRING && tagged.size() == len, "string code", seed);
            agree(o, tagged, "string", seed);
            const auto* body = sv->resolve();
            const std::string_view in = reinterpret_cast<const ArenaString*>(body)->view();
            const size_t n = size_t(reinterpret_cast<const uint8_t*>(in.data()) - body) + in.size();
            Tagless t(body, n, odd());
            const ValueView raw(tc::STRING, t.body());
            agree(o, raw, "string tagless", seed);
            CHECK(raw.as_str() == std::string_view(s) && !raw.as_i64() && !raw.as_bool(), "string tagless value", seed);
        }
    }
    typed_array_case<uint8_t>(*d, rng, seed);  typed_array_case<uint16_t>(*d, rng, seed);
    typed_array_case<uint32_t>(*d, rng, seed); typed_array_case<uint64_t>(*d, rng, seed);
    typed_array_case<int8_t>(*d, rng, seed);   typed_array_case<int16_t>(*d, rng, seed);
    typed_array_case<int32_t>(*d, rng, seed);  typed_array_case<int64_t>(*d, rng, seed);
    typed_array_case<float>(*d, rng, seed);    typed_array_case<double>(*d, rng, seed);
}

// A holder that counts its live instances (moved-from ones excluded).
static int g_live = 0;
struct CountingHolder {
    std::unique_ptr<std::vector<uint8_t>> mem;
    explicit CountingHolder(std::unique_ptr<std::vector<uint8_t>> m) : mem(std::move(m)) { ++g_live; }
    CountingHolder(CountingHolder&& o) noexcept : mem(std::move(o.mem)) {}   // ownership moves; the count stays
    ~CountingHolder() { if (mem) --g_live; }
};

static void fixed_cases() {
    // A null view: no kind, every reader nullopt.
    const ValueView z;
    CHECK(z.is_null() && kind_code(z) == 0 && !is_ref_of(z, 0) && !z.as_i64() && !z.as_f64() && !z.as_str() && !z.as_bool() && z.size() == 0, "null", 0);
    const ValueView nb(tc::I64, nullptr, 7);
    CHECK(nb.is_null() && nb.code() == 0 && nb.meta() == 0, "null body", 0);
    // A code ValueView does not read (a composite, a decimal): nothing, never a reinterpretation.
    const uint64_t w = 42;
    for (uint64_t c : {tc::ARRAY, tc::MAP, tc::TINYMAP, tc::ROW, tc::DECIMAL, tc::TYPEDVALUE, uint64_t(0), uint64_t(9999)}) {
        const ValueView v(c, &w);
        CHECK(!v.as_i64() && !v.as_u64() && !v.as_f64() && !v.as_str() && !v.as_bool() && v.size() == 0 && !v.as_typed_array<uint64_t>(), "unread code", c);
    }
    // meta rides along unread.
    CHECK(ValueView(tc::I64, &w, 0x1234).meta() == 0x1234 && ValueView(tc::I64, &w, 0x1234).as_i64() == 42, "meta", 0);
    // u64 above i64::MAX: as_u64 yes, as_i64 no; a negative i64: as_u64 no.
    const uint64_t big = ~0ull; const int64_t neg = -5;
    CHECK(ValueView(tc::U64, &big).as_u64() == big && !ValueView(tc::U64, &big).as_i64(), "u64 max", 0);
    CHECK(ValueView(tc::I64, &neg).as_i64() == -5 && !ValueView(tc::I64, &neg).as_u64(), "i64 neg", 0);

    // ValueHold: the holder owns the body; the view reads after the caller's pointer is gone.
    {
        auto mem = std::make_unique<std::vector<uint8_t>>(16, 0);
        const double pi = 3.25; std::memcpy(mem->data() + 3, &pi, 8);
        const void* body = mem->data() + 3;
        ValueHold<CountingHolder> h(ValueView(tc::F64, body), CountingHolder(std::move(mem)));
        CHECK(g_live == 1 && h->as_f64() == 3.25 && kind_code(h) == tc::F64 && is_ref_of(h, tc::F64), "hold", 0);
        ValueHold<CountingHolder> h2(std::move(h));
        CHECK(g_live == 1 && (*h2).as_f64() == 3.25, "hold moved", 0);
    }
    CHECK(g_live == 0, "hold released once", 0);
    {
        auto sp = std::make_shared<std::vector<uint8_t>>(8, 0);
        const int64_t v = -77; std::memcpy(sp->data(), &v, 8);
        ValueHold<std::shared_ptr<std::vector<uint8_t>>> h(ValueView(tc::I64, sp->data()), sp);
        sp.reset();
        CHECK(h.view().as_i64() == -77 && h.holder().use_count() == 1, "hold shared_ptr", 0);
    }
}

int main(int argc, char** argv) {
    const uint64_t base = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 0x5eed0001ull;
    const int seeds = argc > 2 ? std::atoi(argv[2]) : 64;
    for (int k = 0; k < seeds; ++k) run_seed(base + uint64_t(k) * 0x9e3779b97f4a7c15ull);
    fixed_cases();
    if (g_fail) { std::printf("value_view: %d failure(s) (base seed %llu, %d seeds)\n", g_fail, (unsigned long long)base, seeds); return 1; }
    std::printf("value_view: ok (%d seeds)\n", seeds);
    return 0;
}
