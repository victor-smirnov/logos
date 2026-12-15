// Logos project — https://github.com/victor-smirnov/logos
//
// W1 / W2 (Memoria request, docs/adr/0062-writ-cxx-parity.md U21): the bulk fill
// of TypedArray / ObjectArray (reserve, append, extend_uninit, create_from, data) and the
// arena's uninitialised allocation (allocate_uninit / allocate_raw_uninit), under the image
// law: every byte of a document's [0, used) is written by the writer exactly once, so the
// image is a function of the value. The memory resource poisons each chunk with a byte of
// its own; a document built twice (and its compactify) under two poisons must give the
// same bytes, with none of either poison left in a padding, a tag gap or a spare slot.
// Returns 0 on success, else the first failing check code.

#include <logos/writ/document.hpp>
#include <logos/writ/arena.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/typed_array.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/image_check.hpp>

#include <cstdio>
#include <cstring>
#include <memory_resource>
#include <string>
#include <vector>

using namespace logos::writ;

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

namespace {

// Hands out memory filled with `poison`: a byte the writer never wrote reads as it.
struct Poison final : std::pmr::memory_resource {
    uint8_t poison;
    explicit Poison(uint8_t p) : poison(p) {}
    void* do_allocate(size_t n, size_t a) override {
        void* p = std::pmr::new_delete_resource()->allocate(n, a);
        std::memset(p, poison, n);
        return p;
    }
    void do_deallocate(void* p, size_t n, size_t a) override { std::pmr::new_delete_resource()->deallocate(p, n, a); }
    bool do_is_equal(const std::pmr::memory_resource& o) const noexcept override { return this == &o; }
};

// One document: typed arrays filled each way, an object array appended in bulk and grown,
// strings of odd lengths (tag gaps and alignment padding between them).
logos::expected<void> build(WritCtr& d) {
    Arena& a = d.arena();
    LOGOS_TRY(auto* root, ObjectArray::create(a, 2));
    const int64_t xs[5] = {1, -2, 3, -4, 5};
    LOGOS_TRY(auto* t1, TypedArray<int64_t>::create(a, 0));
    LOGOS_TRY_VOID(t1->append(xs, 5, a));                     // grows to exactly 5
    LOGOS_TRY_VOID(t1->append(xs, 2, a));                     // grows to 10: 3 spare slots
    LOGOS_TRY(auto* t2, TypedArray<uint8_t>::create(a, 3));
    LOGOS_TRY(uint8_t* w, t2->extend_uninit(7, a));           // past the capacity: 4 more
    for (int i = 0; i < 7; ++i) w[i] = uint8_t(10 + i);
    LOGOS_TRY_VOID(t2->reserve(40, a));                       // 33 spare
    LOGOS_TRY_VOID(t2->push_back(99, a));
    const double ds[3] = {0.5, 1.5, 2.5};
    LOGOS_TRY(auto* t3, TypedArray<double>::create_from(a, ds, 3));
    LOGOS_TRY(auto* t4, TypedArray<int32_t>::create_from(a, nullptr, 0));
    std::vector<AnyVal> vals;
    for (const char* s : {"a", "bcd", "efghijk", ""}) {
        LOGOS_TRY(auto* str, ArenaString::create(a, s));
        AnyVal v; v.set_ref(str); vals.push_back(v);
    }
    for (auto* p : std::initializer_list<void*>{t1, t2, t3, t4}) { AnyVal v; v.set_ref(p); vals.push_back(v); }
    vals.push_back(AnyVal::pod(7, tc::WA_I56));
    LOGOS_TRY_VOID(root->append(vals.data(), vals.size(), a)); // one growth past 2
    LOGOS_TRY_VOID(root->append(vals.data(), 3, a));           // Refs re-anchored again
    LOGOS_TRY_VOID(root->reserve(64, a));
    AnyVal rv; rv.set_ref(root);
    d.set_root(rv);
    return {};
}

std::vector<uint8_t> head_bytes(const WritCtr& d) {
    const Chunk& c = d.arena().head();
    return std::vector<uint8_t>(c.data(), c.data() + c.used);
}

} // namespace

int main() {
    std::vector<uint8_t> img[2], comp[2];
    for (int k = 0; k < 2; ++k) {
        Poison res(k == 0 ? 0xA5 : 0x5A);
        auto* prev = set_default_memory_resource(&res);
        {
            auto d = WritCtr::make(16384, ArenaMode::GrowableSingleChunk, &res);
            CHECK(d.has_value(), 1);
            CHECK(build(*d).has_value(), 2);
            CHECK(d->arena().chunk_count() == 1, 3);
            CHECK(!check_image(*d).has_value(), 4);
            img[k] = head_bytes(*d);

            // The values read back.
            const auto* root = reinterpret_cast<const ObjectArray*>(d->root().resolve());
            CHECK(root->size() == 12 && root->capacity() == 64, 10);
            const auto* t1 = reinterpret_cast<const TypedArray<int64_t>*>(root->get(4).resolve());
            CHECK(t1->size() == 7 && t1->capacity() == 10 && t1->get(5) == 1 && t1->get(6) == -2, 11);
            const auto* t2 = reinterpret_cast<const TypedArray<uint8_t>*>(root->get(5).resolve());
            CHECK(t2->size() == 8 && t2->capacity() == 40 && t2->get(0) == 10 && t2->get(6) == 16 && t2->get(7) == 99, 12);
            const auto* t3 = reinterpret_cast<const TypedArray<double>*>(root->get(6).resolve());
            CHECK(t3->size() == 3 && t3->capacity() == 3 && t3->data()[2] == 2.5, 13);
            const auto* t4 = reinterpret_cast<const TypedArray<int32_t>*>(root->get(7).resolve());
            CHECK(t4->size() == 0 && t4->capacity() == 1, 14);
            CHECK(reinterpret_cast<const ArenaString*>(root->get(2).resolve())->view() == "efghijk", 15);
            CHECK(reinterpret_cast<const ArenaString*>(root->get(10).resolve())->view() == "bcd", 16);
            CHECK(root->get(8).is_pod(), 17);

            auto c = compactify(*d);
            CHECK(c.has_value(), 20);
            CHECK(!check_image(*c).has_value(), 21);
            comp[k] = head_bytes(*c);
            const auto* ct2 = reinterpret_cast<const TypedArray<uint8_t>*>(
                reinterpret_cast<const ObjectArray*>(c->root().resolve())->get(5).resolve());
            CHECK(ct2->size() == 8 && ct2->capacity() == 8 && ct2->get(7) == 99, 22);
        }
        set_default_memory_resource(prev);
    }
    // The image law: equal bytes under either poison, and no poison byte anywhere they
    // could only have come from (a run of 4 is not a value this document holds).
    CHECK(img[0] == img[1], 30);
    CHECK(comp[0] == comp[1], 31);
    for (const auto* v : {&img[0], &comp[0]})
        for (size_t i = 0; i + 4 <= v->size(); ++i)
            CHECK(!(((*v)[i] == 0xA5) && (*v)[i + 1] == 0xA5 && (*v)[i + 2] == 0xA5 && (*v)[i + 3] == 0xA5), 32);
    std::printf("writ_exerciser_bulk_fill: OK (image %zu bytes, compactified %zu)\n", img[0].size(), comp[0].size());
    return 0;
}
