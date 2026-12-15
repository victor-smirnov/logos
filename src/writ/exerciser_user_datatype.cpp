// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R11g: user datatypes through the engine's operations. A registered type
// (16 bytes, text = hex) through stringify, try_stringify, compactify, the binary
// codec, check_image (with its check hook) and equal/hash/order; an unregistered
// one refused by try_stringify and compactify, and stringify stopping the process
// on it. Expected values are written here by hand.
#include <logos/writ/binary_codec.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/image_check.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/semantics.hpp>
#include <logos/writ/stringify.hpp>
#include <logos/writ/type_tag.hpp>
#include <logos/writ/user_datatype.hpp>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

using namespace logos::writ;

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

namespace {

constexpr uint64_t kUid = USER_DATATYPE_CODE_BASE + 7;
constexpr uint64_t kUnknown = USER_DATATYPE_CODE_BASE + 99;

void uid_text(const uint8_t* v, uint32_t, std::string& out) {
    static const char* hex = "0123456789abcdef";
    for (int i = 0; i < 16; i++) { out += hex[v[i] >> 4]; out += hex[v[i] & 15]; }
}
// A UID whose first byte is 0xFF is malformed.
const char* uid_check(const uint8_t* v, uint32_t) { return v[0] == 0xFF ? "a malformed uid" : nullptr; }

struct Uid { uint8_t b[16]; };
Uid uid(uint8_t first, uint8_t last) { Uid u{}; u.b[0] = first; u.b[15] = last; return u; }

// {"id": <a user value>, "n": 1}
WritCtr doc_with(uint64_t code, const Uid& u) {
    WritCtr doc = std::move(*WritCtr::make());
    Arena& a = doc.arena();
    ObjectMap* m = *ObjectMap::create(a, 4);
    AnyVal v;
    if (code == kUid) v = *new_user_value(a, code, &u);
    else { void* mem = *a.allocate(16, 8, TypeTag{code}); std::memcpy(mem, &u, 16); v.set_ref(mem); }
    (void)m->put("id", v, a);
    (void)m->put("n", AnyVal::pod(1, tc::WA_I56), a);
    AnyVal root; root.set_ref(m);
    doc.set_root(root);
    return doc;
}

// A Ref read through a LOCAL copy: the copy's address is the only pointer the
// target is computed from, so self-relative arithmetic on a pointer to the copy
// would let the optimizer treat the 16-byte read as out of the copy's bounds and
// drop it (clang dropped it in Memoria's writ_as_uid256). Kept out of line.
[[gnu::noinline]] Uid read_through_copy(const AnyVal& v) {
    AnyVal local = v;
    Uid u;
    std::memcpy(&u, local.resolve(), sizeof(Uid));
    return u;
}

// The same through by-value parameters, as Memoria's writ_as_uid256 has it.
template <typename T>
std::optional<T> as_t(AnyVal v) {
    if (!v.is_ref()) return std::nullopt;
    const uint8_t* p = v.resolve();
    if (TypeTag::read_before(p).type_code() != kUid) return std::nullopt;
    T u;
    std::memcpy(&u, p, sizeof(T));
    return u;
}
[[gnu::noinline]] std::optional<Uid> read_by_value(AnyVal v) { return as_t<Uid>(v); }

// A VARIABLE type: a decimal's text ("1.50"), equal by value — trailing fraction zeros
// (and a bare point) do not count, so "1.5" == "1.50" though their bytes differ. Its
// compare and hash work on that canonical text; an 'x' anywhere is malformed.
constexpr uint64_t kDec = USER_DATATYPE_CODE_BASE + 8;
std::string_view dec_canon(const uint8_t* v, uint32_t len) {
    std::string_view s(reinterpret_cast<const char*>(v), len);
    if (s.find('.') != std::string_view::npos) {
        while (!s.empty() && s.back() == '0') s.remove_suffix(1);
        if (!s.empty() && s.back() == '.') s.remove_suffix(1);
    }
    return s;
}
void dec_text(const uint8_t* v, uint32_t len, std::string& out) { out.append(reinterpret_cast<const char*>(v), len); }
const char* dec_check(const uint8_t* v, uint32_t len) {
    return std::string_view(reinterpret_cast<const char*>(v), len).find('x') != std::string_view::npos ? "a malformed decimal" : nullptr;
}
int dec_compare(const uint8_t* a, uint32_t al, const uint8_t* b, uint32_t bl) {
    const int r = dec_canon(a, al).compare(dec_canon(b, bl));
    return r < 0 ? -1 : r > 0;
}
uint64_t dec_hash(const uint8_t* v, uint32_t len) {
    uint64_t h = 1469598103934665603ull;
    for (char c : dec_canon(v, len)) h = (h ^ uint8_t(c)) * 1099511628211ull;
    return h;
}
// {"v": <a test::Dec value>}
WritCtr dec_doc(std::string_view text) {
    WritCtr doc = std::move(*WritCtr::make());
    Arena& a = doc.arena();
    ObjectMap* m = *ObjectMap::create(a, 4);
    (void)m->put("v", *new_user_value(a, kDec, text.data(), uint32_t(text.size())), a);
    AnyVal root; root.set_ref(m);
    doc.set_root(root);
    return doc;
}
AnyVal v_of(const WritCtr& d) { return reinterpret_cast<const ObjectMap*>(d.root().resolve())->get("v"); }

AnyVal id_of(const WritCtr& d) { return reinterpret_cast<const ObjectMap*>(d.root().resolve())->get("id"); }

} // namespace

int main() {
    // Registration refusals.
    UserDatatype bad{.code = 200, .name = "x", .size = 8, .to_text = uid_text};
    CHECK(!register_user_datatype(bad), 1);                                  // a Writ code
    bad.code = USER_DATATYPE_CODE_LIMIT;
    CHECK(!register_user_datatype(bad), 2);                                  // past 7 tag bytes
    bad.code = kUid; bad.name = nullptr;
    CHECK(!register_user_datatype(bad), 3);
    bad.name = "x"; bad.size = 4097;
    CHECK(!register_user_datatype(bad), 4);
    CHECK(!find_user_datatype(kUid), 5);

    UserDatatype ud{.code = kUid, .name = "test::Uid", .size = 16, .to_text = uid_text, .check = uid_check};
    CHECK(register_user_datatype(ud).has_value(), 6);
    CHECK(!register_user_datatype(ud), 7);                                   // registered before
    CHECK(find_user_datatype(kUid) && find_user_datatype(kUid)->size == 16, 8);

    // A registered value: text, copy, codec, check.
    const std::string want = R"({"id": @test::Uid = "0a000000000000000000000000000001", "n": 1})";
    WritCtr d = doc_with(kUid, uid(0x0a, 0x01));
    CHECK(stringify(d) == want, 10);
    CHECK(try_stringify(d).value_or("") == want, 11);
    auto c = compactify(d);
    CHECK(c.has_value(), 12);
    CHECK(stringify(*c) == want, 13);
    CHECK(!check_image(*c), 14);
    auto enc = binary_encode(d);
    CHECK(enc.has_value(), 15);
    auto dec = binary_decode(enc->data(), enc->size());
    CHECK(dec.has_value() && stringify(*dec) == want, 16);
    auto bad_c = compactify(doc_with(kUid, uid(0xFF, 0x01)));
    CHECK(bad_c.has_value(), 17);
    auto f = check_image(*bad_c);
    CHECK(f && f->what == "a malformed uid" && f->path == "$.id", 18);

    // The bytes read back through a local AnyVal copy.
    {
        Uid r = read_through_copy(id_of(d));
        CHECK(r.b[0] == 0x0a && r.b[15] == 0x01, 19);
        auto q = read_by_value(id_of(d));
        CHECK(q && q->b[0] == 0x0a && q->b[15] == 0x01, 9);
    }

    // equal / hash / order by the bytes.
    WritCtr same = doc_with(kUid, uid(0x0a, 0x01)), more = doc_with(kUid, uid(0x0a, 0x02));
    CHECK(writ_equal(id_of(d), id_of(same)) && writ_hash(id_of(d)) == writ_hash(id_of(same)), 20);
    CHECK(!writ_equal(id_of(d), id_of(more)) && writ_hash(id_of(d)) != writ_hash(id_of(more)), 21);
    CHECK(writ_order(id_of(d), id_of(more)) == -1 && writ_order(id_of(more), id_of(d)) == 1, 22);
    CHECK(writ_order(id_of(d), id_of(same)) == 0, 23);
    CHECK(writ_check(d.root()) && !writ_check(id_of(*bad_c)), 24);

    // A variable-size type: each value its own length; equal / hash / order by value.
    {
        UserDatatype vd{.code = kDec, .name = "test::Dec", .size = 0, .to_text = dec_text, .check = dec_check,
                        .compare = dec_compare, .hash = dec_hash};
        CHECK(register_user_datatype(vd).has_value(), 40);
        WritCtr scratch = std::move(*WritCtr::make());
        auto nolen = new_user_value(scratch.arena(), kDec, "1");
        CHECK(!nolen && nolen.error().code() == uint64_t(ErrCode::invalid_value), 41);   // a variable type needs the length
        Uid u0 = uid(1, 2);
        auto wrong = new_user_value(scratch.arena(), kUid, &u0, 15);
        CHECK(!wrong && wrong.error().code() == uint64_t(ErrCode::invalid_value), 42);   // a fixed type takes its size
        CHECK(new_user_value(scratch.arena(), kUid, &u0, 16).has_value(), 43);

        WritCtr a = dec_doc("1.5"), b = dec_doc("1.50"), two = dec_doc("2"), empty = dec_doc("");
        CHECK(stringify(a) == R"({"v": @test::Dec = "1.5"})" && stringify(b) == R"({"v": @test::Dec = "1.50"})", 44);
        CHECK(stringify(empty) == R"({"v": @test::Dec = ""})", 45);
        auto uv = user_value(v_of(b));
        CHECK(uv && uv->len == 4 && std::memcmp(uv->data, "1.50", 4) == 0, 46);
        CHECK(!user_value(AnyVal::pod(1, tc::WA_I56)) && !user_value(d.root()), 47);
        CHECK(writ_equal(v_of(a), v_of(b)) && writ_hash(v_of(a)) == writ_hash(v_of(b)), 48);
        CHECK(!writ_equal(v_of(a), v_of(two)) && writ_hash(v_of(a)) != writ_hash(v_of(two)), 49);
        CHECK(writ_order(v_of(a), v_of(two)) == -1 && writ_order(v_of(b), v_of(a)) == 0, 50);
        CHECK(writ_check(a.root()) && writ_check(empty.root()), 51);
        // Copies keep each value's length.
        for (const WritCtr* x : {&a, &b, &two, &empty}) {
            auto cx = compactify(*x);
            CHECK(cx.has_value() && stringify(*cx) == stringify(*x) && !check_image(*cx), 52);
            auto ex = binary_encode(*x);
            CHECK(ex.has_value(), 53);
            auto dx = binary_decode(ex->data(), ex->size());
            CHECK(dx.has_value() && stringify(*dx) == stringify(*x), 54);
            auto ux = user_value(v_of(*dx));
            CHECK(ux && ux->len == user_value(v_of(*x))->len, 55);
        }
        // check_image: the client's check, then the header and the bounds before it.
        auto bad = compactify(dec_doc("1x"));
        CHECK(bad.has_value(), 56);
        auto fb = check_image(*bad);
        CHECK(fb && fb->what == "a malformed decimal" && fb->path == "$.v", 57);
        auto good = compactify(dec_doc("98765.4321"));
        std::vector<uint8_t> img(good->blob_data(), good->blob_data() + good->blob_size());
        const std::string_view sv(reinterpret_cast<const char*>(img.data()), img.size());
        const size_t at = sv.find("98765.4321");
        CHECK(at != std::string_view::npos && at >= 8, 58);
        const size_t hdr = at - 8;
        uint32_t len; std::memcpy(&len, img.data() + hdr, 4);
        CHECK(len == 10, 59);
        std::vector<uint8_t> m1 = img;
        const uint32_t huge = uint32_t(img.size());
        std::memcpy(m1.data() + hdr, &huge, 4);
        auto f1 = check_image(m1);
        CHECK(f1 && f1->what == "body out of bounds", 60);
        std::vector<uint8_t> m2 = img;
        m2[hdr + 5] = 1;
        auto f2 = check_image(m2);
        CHECK(f2 && f2->what == "user value header", 61);
        CHECK(!check_image(img), 62);
    }

    // An unregistered type: refused.
    WritCtr u = doc_with(kUnknown, uid(0x0a, 0x01));
    auto t = try_stringify(u);
    CHECK(!t && t.error() == "stringify: a value of unknown type code 4294967395", 30);
    CHECK(!compactify(u), 31);
    CHECK(!binary_encode(u), 32);
    CHECK(!writ_order(id_of(u), id_of(u)), 33);
    // A code below the user range Writ does not lay out: the words of the Writ/Logos
    // fixture writ_r11g_stringify_refusal.
    auto t200 = try_stringify_value(id_of(doc_with(200, uid(0x0a, 0x01))));
    CHECK(!t200 && t200.error() == "stringify: a value of unknown type code 200", 35);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        std::freopen("/dev/null", "w", stderr);
        (void)stringify(u);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, 34);

    std::printf("writ_exerciser_user_datatype: registered and unknown user datatypes as expected\n");
    return 0;
}
