// Logos project — https://github.com/victor-smirnov/logos
//
// OrderedMap (tc::ORDMAP): stored order is the meaning. The laws, each by a run:
//   1 iteration order == stored order;  2 PG_CANONICAL is idempotent and insensitive to
//   the input's order (byte-identical);  3 equality is entrywise;  4 put of an existing
//   key keeps positions;  5 SORTED_PG survives put and remove;  6 absent != present null.
// Then every path that carries a document: text (option and `<Ordered [pg]>`), stringify,
// clone, binary codec, image_check, read-only over borrowed bytes.

#include <logos/writ/document.hpp>
#include <logos/writ/ordered_map.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/text_parser.hpp>
#include <logos/writ/stringify.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/binary_codec.hpp>
#include <logos/writ/image_check.hpp>
#include <logos/writ/semantics.hpp>
#include <logos/writ/view.hpp>
#include <logos/writ/config.hpp>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace logos::writ;

static_assert(LOGOS_WRIT_ORDERED_MAP == 1);
static_assert(tc::ORDMAP == 103);

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

using Pairs = std::vector<std::pair<std::string_view, AnyVal>>;

static AnyVal I(int64_t v) { return AnyVal::pod(v, tc::WA_I56); }
static std::string keys(const OrderedMap* m) {
    std::string s; bool first = true;
    m->for_each([&](std::string_view k, AnyVal) { if (!first) s += ','; first = false; s += k; });
    return s;
}
static AnyVal ref(const void* p) { AnyVal v; v.set_ref(p); return v; }

// The bytes of the map's subtree in a fresh, compact document (layout identity).
static std::vector<uint8_t> image_of(const OrderedMap* m) {
    auto c = compactify_root(ref(m));
    if (!c) return {};
    auto b = binary_encode(*c);
    return b ? *b : std::vector<uint8_t>{};
}

int main() {
    auto d0 = WritCtr::make();
    CHECK(d0.has_value(), 1);
    WritCtr doc = std::move(*d0);
    Arena& a = doc.arena();

    // ── Law 1: iteration is stored (build) order, not key order ──
    Pairs p1{{"zeta", I(1)}, {"a", I(2)}, {"mm", I(3)}};
    auto r1 = OrderedMap::build(a, p1, OrderedMap::Build::AS_GIVEN);
    CHECK(r1.has_value(), 10);
    OrderedMap* m1 = *r1;
    CHECK(keys(m1) == "zeta,a,mm", 11);
    CHECK(!m1->sorted_pg(), 12);
    CHECK(m1->key_at(1) == "a" && m1->val_at(2).as_i56() == 3, 13);
    // AS_GIVEN refuses a key twice.
    Pairs dup{{"x", I(1)}, {"y", I(2)}, {"x", I(3)}};
    auto rd = OrderedMap::build(a, dup, OrderedMap::Build::AS_GIVEN);
    CHECK(!rd.has_value() && rd.error().code() == uint64_t(ErrCode::duplicate_key), 14);

    // ── Law 2: PG_CANONICAL sorts by (length, bytes), the last duplicate wins; idempotent,
    //    and the input's order does not reach the bytes ──
    auto rc = OrderedMap::build(a, dup, OrderedMap::Build::PG_CANONICAL);
    CHECK(rc.has_value(), 20);
    CHECK(keys(*rc) == "x,y" && (*rc)->get("x").as_i56() == 3 && (*rc)->sorted_pg(), 21);
    Pairs p2{{"bb", I(1)}, {"a", I(2)}, {"ccc", I(3)}, {"ab", I(4)}, {"b", I(5)}};
    Pairs p2r(p2.rbegin(), p2.rend());
    auto c1 = OrderedMap::build(a, p2, OrderedMap::Build::PG_CANONICAL);
    auto c2 = OrderedMap::build(a, p2r, OrderedMap::Build::PG_CANONICAL);
    CHECK(c1.has_value() && c2.has_value(), 22);
    CHECK(keys(*c1) == "a,b,ab,bb,ccc", 23);
    Pairs again;
    (*c1)->for_each([&](std::string_view k, AnyVal v) { again.emplace_back(k, v); });
    auto c3 = OrderedMap::build(a, again, OrderedMap::Build::PG_CANONICAL);
    CHECK(c3.has_value(), 24);
    const auto i1 = image_of(*c1), i2 = image_of(*c2), i3 = image_of(*c3);
    CHECK(!i1.empty() && i1 == i2 && i1 == i3, 25);
    // The duplicate rule only within one input order: reversed, the OTHER x is last.
    Pairs dupr(dup.rbegin(), dup.rend());
    auto rcr = OrderedMap::build(a, dupr, OrderedMap::Build::PG_CANONICAL);
    CHECK(rcr.has_value() && (*rcr)->get("x").as_i56() == 1, 26);

    // ── Law 3: equality is entrywise; order matters unless both are SORTED_PG ──
    Pairs p3{{"a", I(2)}, {"zeta", I(1)}, {"mm", I(3)}};
    auto r3 = OrderedMap::build(a, p3, OrderedMap::Build::AS_GIVEN);
    CHECK(r3.has_value(), 30);
    CHECK(!writ_equal(ref(m1), ref(*r3)), 31);
    auto r1b = OrderedMap::build(a, p1, OrderedMap::Build::AS_GIVEN);
    CHECK(writ_equal(ref(m1), ref(*r1b)) && writ_hash(ref(m1)) == writ_hash(ref(*r1b)), 32);
    CHECK(writ_equal(ref(*c1), ref(*c2)) && writ_hash(ref(*c1)) == writ_hash(ref(*c2)), 33);
    // An ordered map never equals an ObjectMap of the same entries.
    auto om = *ObjectMap::create(a, 8);
    for (auto& [k, v] : p1) CHECK(om->put(k, v, a).has_value(), 34);
    CHECK(!writ_equal(ref(m1), ref(om)), 35);

    // ── Law 4: put of an existing key replaces in place; a new key appends ──
    CHECK(m1->put("a", I(20), a).has_value(), 40);
    CHECK(keys(m1) == "zeta,a,mm" && m1->get("a").as_i56() == 20, 41);
    CHECK(m1->put("b", I(4), a).has_value(), 42);
    CHECK(keys(m1) == "zeta,a,mm,b", 43);
    // remove keeps the others' order.
    auto rm = m1->remove("a", a);
    CHECK(rm.has_value() && *rm && keys(m1) == "zeta,mm,b", 44);
    auto rm2 = m1->remove("a", a);
    CHECK(rm2.has_value() && !*rm2, 45);
    // Growth past capacity keeps order.
    for (int i = 0; i < 40; ++i) CHECK(m1->put("k" + std::to_string(i), I(i), a).has_value(), 46);
    CHECK(m1->size() == 43 && m1->key_at(3) == "k0" && m1->key_at(42) == "k39", 47);

    // ── Law 5: SORTED_PG survives put (new key at its place) and remove ──
    OrderedMap* s = *c1;   // a,b,ab,bb,ccc
    CHECK(s->put("c", I(9), a).has_value(), 50);
    CHECK(keys(s) == "a,b,c,ab,bb,ccc" && s->sorted_pg(), 51);
    CHECK(s->put("", I(0), a).has_value() && s->put("dddd", I(0), a).has_value(), 52);
    CHECK(keys(s) == ",a,b,c,ab,bb,ccc,dddd", 53);
    CHECK(s->put("bb", I(77), a).has_value() && s->key_at(5) == "bb" && s->get("bb").as_i56() == 77, 54);
    CHECK(s->remove("ab", a).has_value() && keys(s) == ",a,b,c,bb,ccc,dddd" && s->sorted_pg(), 55);
    for (const char* k : {"", "a", "b", "c", "bb", "ccc", "dddd"}) CHECK(s->has(k), 56);
    CHECK(!s->has("ab") && !s->has("d") && !s->has("zzzzz"), 57);
    CHECK(writ_check(ref(s)), 58);

    // ── Law 6: absent is not a present null ──
    CHECK(m1->put("n", AnyVal::null(), a).has_value(), 60);
    CHECK(m1->has("n") && m1->get("n").is_null(), 61);
    CHECK(!m1->has("absent") && m1->get("absent").is_null(), 62);
    CHECK(m1->find("absent") == m1->size(), 63);
    Object o1(ref(m1), nullptr);
    CHECK(o1.is_ordmap() && o1.get("n").has_value() && !o1.get("absent").has_value(), 64);
    CHECK(o1.size() == m1->size(), 65);

    // ── Text: the option builds plain `{..}` AS_GIVEN; `<Ordered [pg]>` either way ──
    const char* src = R"({"b": 1, "a": {"y": null, "x": [1, 2]}})";
    auto t0 = text_parse(src);
    CHECK(t0.has_value() && Object(t0->root(), nullptr).is_map(), 70);   // the default stays ObjectMap
    TextParseOptions ord; ord.ordered_maps = true;
    auto t1 = text_parse(src, ord);
    CHECK(t1.has_value(), 71);
    const std::string s1 = stringify(*t1);
    CHECK(s1 == R"(<Ordered> {"b": 1, "a": <Ordered> {"y": null, "x": [1, 2]}})", 72);
    auto t2 = text_parse(s1);   // stringify ∘ parse round-trips without the option
    CHECK(t2.has_value() && writ_equal(t1->root(), t2->root()) && stringify(*t2) == s1, 73);
    auto tp = text_parse(R"(<Ordered pg> {"bb": 1, "a": 2, "bb": 3, "c": 4})");
    CHECK(tp.has_value() && stringify(*tp) == R"(<Ordered pg> {"a": 2, "c": 4, "bb": 3})", 74);
    auto tpr = text_parse(stringify(*tp));
    CHECK(tpr.has_value() && stringify(*tpr) == stringify(*tp), 75);
    TextParseError e;
    CHECK(!text_parse(R"({"a": 1, "a": 2})", ord, &e).has_value() && std::string(e.msg) == "a key twice", 76);
    CHECK(!text_parse(R"(<Ordered> {"a": 1, "a": 2})", TextParseOptions{}, &e).has_value(), 77);
    CHECK(text_parse("<Ordered> {}").has_value() && stringify(*text_parse("<Ordered> {}")) == "<Ordered> {}", 78);

    // ── Clone (order and flag kept), binary codec, image_check ──
    auto cl = compactify(*t1);
    CHECK(cl.has_value() && stringify(*cl) == s1, 80);
    auto ctp = compactify(*tp);
    CHECK(ctp.has_value() && stringify(*ctp) == stringify(*tp), 81);
    CHECK(Object(ctp->root(), nullptr).as_ordmap().sorted_pg(), 82);
    auto enc = binary_encode(*t1);
    CHECK(enc.has_value(), 83);
    auto dec = binary_decode(enc->data(), enc->size());
    CHECK(dec.has_value() && stringify(*dec) == s1, 84);
    auto encp = binary_encode(*tp);
    auto decp = binary_decode(encp->data(), encp->size());
    CHECK(decp.has_value() && stringify(*decp) == stringify(*tp), 85);
    CHECK(!check_image(*cl).has_value() && !check_image(*ctp).has_value(), 86);

    // A SORTED_PG stream out of order is refused, not re-sorted: swap the encoded keys' bytes
    // `a` and `c` (both 1 byte) so the stream reads c, a, bb.
    {
        std::vector<uint8_t> bad = *encp;
        size_t ia = SIZE_MAX, ic = SIZE_MAX;
        for (size_t i = 0; i + 1 < bad.size(); ++i) {
            if (bad[i] == 1 && bad[i + 1] == 'a' && ia == SIZE_MAX) ia = i + 1;
            if (bad[i] == 1 && bad[i + 1] == 'c' && ic == SIZE_MAX) ic = i + 1;
        }
        CHECK(ia != SIZE_MAX && ic != SIZE_MAX, 87);
        std::swap(bad[ia], bad[ic]);
        CHECK(!binary_decode(bad.data(), bad.size()).has_value(), 88);
    }

    // ── Read-only over borrowed bytes: put / remove / adopt refuse ──
    {
        auto cdoc = compactify(*tp);
        CHECK(cdoc.has_value(), 90);
        auto store = std::make_shared<std::vector<uint64_t>>((cdoc->blob_size() + 7) / 8);
        std::memcpy(store->data(), cdoc->blob_data(), cdoc->blob_size());
        auto ro = WritCtr::over_bytes(store->data(), cdoc->blob_size(), store, ArenaMode::MultiChunk);
        CHECK(ro.has_value(), 92);
        OrdMapView v = Object(ro->root(), nullptr).as_ordmap();
        CHECK(v.size() == 3 && v.key_at(2) == "bb", 93);
        auto* om2 = reinterpret_cast<OrderedMap*>(const_cast<uint8_t*>(ro->root().resolve()));
        auto pr = om2->put("a", I(1), ro->arena());
        CHECK(!pr.has_value() && pr.error().code() == uint64_t(ErrCode::read_only), 94);
        auto rr = om2->remove("a", ro->arena());
        CHECK(!rr.has_value() && rr.error().code() == uint64_t(ErrCode::read_only), 95);
        CHECK(!check_image(*ro).has_value(), 96);
    }

    std::printf("ordered map: OK\n");
    return 0;
}
