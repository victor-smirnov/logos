// Logos project — https://github.com/victor-smirnov/logos
//
// A document over BORROWED bytes (WritCtr::over_bytes / from_buffer: a store block, a
// received buffer) is read in place and never written. Every in-place mutator asks
// Arena::is_borrowed of its own object: one returning expected refuses with
// ErrCode::read_only, a void one terminates (WRIT-RO-*). Allocation stays open: objects
// made after the load live in the arena's own chunks and are writable. Reads are unchanged.

#include <logos/writ/document.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/view.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/typed_array.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/config.hpp>

#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

using namespace logos::writ;

static_assert(LOGOS_WRIT_BORROWED_READ_ONLY == 1);

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

template <typename E>
static bool read_only(const E& e) {
    return !e.has_value() && e.error().code() == uint64_t(ErrCode::read_only);
}

// Runs `f` in a child: true when it terminated abnormally (the void mutators' contract).
static bool dies(const std::function<void()>& f) {
    std::fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        std::freopen("/dev/null", "w", stderr);
        f();
        _exit(0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return !(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

int main() {
    // ── An owned document: root = { "m": {..}, "a": [1], "t": tiny{0: 1}, "u": [u32 7] } ──
    auto d0 = WritCtr::make();
    CHECK(d0.has_value(), 1);
    WritCtr doc = std::move(*d0);
    Arena& a = doc.arena();
    auto* root = *ObjectMap::create(a, 8);
    auto* inner = *ObjectMap::create(a, 8);
    CHECK(inner->put("k", AnyVal::pod(5, tc::WA_I56), a).has_value(), 2);
    auto* arr = *ObjectArray::create(a, 4);
    CHECK(arr->push_back(AnyVal::pod(1, tc::WA_I56), a).has_value(), 3);
    auto* tiny = *TinyObjectMap::create(a, 4);
    CHECK(tiny->put(0, AnyVal::pod(1, tc::WA_I56), a).has_value(), 4);
    const uint32_t seven = 7;
    auto* u32s = *TypedArray<uint32_t>::create_from(a, &seven, 1);
    AnyVal v;
    v.set_ref(inner); CHECK(root->put("m", v, a).has_value(), 5);
    v.set_ref(arr);   CHECK(root->put("a", v, a).has_value(), 6);
    v.set_ref(tiny);  CHECK(root->put("t", v, a).has_value(), 7);
    v.set_ref(u32s);  CHECK(root->put("u", v, a).has_value(), 8);
    v.set_ref(root);  doc.set_root(v);
    CHECK(!a.is_borrowed(root), 9);   // nothing of an owned document is borrowed

    auto comp = compactify(doc);
    CHECK(comp.has_value(), 10);
    // The image, in memory another owner holds (8-aligned).
    auto store = std::make_shared<std::vector<uint64_t>>((comp->blob_size() + 7) / 8);
    std::memcpy(store->data(), comp->blob_data(), comp->blob_size());
    const size_t size = comp->blob_size();
    std::vector<uint64_t> pristine = *store;

    for (ArenaMode mode : {ArenaMode::MultiChunk, ArenaMode::GrowableSingleChunk}) {
        const int base = mode == ArenaMode::MultiChunk ? 100 : 200;
        auto b0 = WritCtr::over_bytes(store->data(), size, store, mode);
        CHECK(b0.has_value(), base + 1);
        WritCtr ro = std::move(*b0);
        Arena& ra = ro.arena();
        MapView rm = as_map(ro.root(), ro.holder());
        MapView im = as_map(rm.get("m"), ro.holder());
        ArrayView av = as_array(rm.get("a"), ro.holder());
        TinyMapView tv = as_tinymap(rm.get("t"), ro.holder());
        auto* ta = reinterpret_cast<TypedArray<uint32_t>*>(const_cast<uint8_t*>(rm.get("u").resolve()));
        CHECK(ra.is_borrowed(rm.ptr()) && ra.is_borrowed(ta) && ra.is_borrowed(ro.live_header()), base + 2);

        // Reads are unchanged.
        CHECK(as_map(rm.get("m"), ro.holder()).get("k").as_i56() == 5, base + 3);
        CHECK(av.get(0).as_i56() == 1 && tv.get(0).as_i56() == 1 && ta->get(0) == 7, base + 4);

        // Every expected-returning mutator refuses: a new key, an existing key, a push, a bulk fill.
        CHECK(read_only(im.put("k", AnyVal::pod(6, tc::WA_I56))), base + 5);       // overwrite
        CHECK(read_only(im.put("new", AnyVal::pod(6, tc::WA_I56))), base + 6);     // insert
        // A convenience that allocates first (put_array, push_str) grows a GrowableSingleChunk
        // arena, which copies the head away and leaves every earlier view stale (that mode's
        // contract): only a MultiChunk document (from_buffer's) keeps its views across growth.
        const bool mc = mode == ArenaMode::MultiChunk;
        CHECK(!mc || read_only(rm.put_array("x")), base + 7);
        CHECK(read_only(av.push_back(AnyVal::pod(2, tc::WA_I56))), base + 8);
        CHECK(!mc || read_only(av.push_str("s")), base + 9);
        CHECK(read_only(av.ptr()->reserve(64, ra)), base + 10);
        AnyVal one = AnyVal::pod(1, tc::WA_I56);
        CHECK(read_only(av.ptr()->append(&one, 1, ra)), base + 11);
        CHECK(read_only(tv.put(0, AnyVal::pod(9, tc::WA_I56))), base + 12);
        CHECK(read_only(tv.put_i64(1, 9)), base + 13);
        CHECK(read_only(ta->push_back(8, ra)), base + 14);
        CHECK(read_only(ta->reserve(64, ra)), base + 15);
        CHECK(read_only(ta->append(&seven, 1, ra)), base + 16);
        CHECK(read_only(ta->extend_uninit(1, ra)), base + 17);
        CHECK(read_only(ro.make_root_tiny_map()), base + 18);

        // Every void mutator terminates.
        CHECK(dies([&] { ro.set_root(AnyVal{}); }), base + 19);
        CHECK(dies([&] { av.set(0, AnyVal::pod(3, tc::WA_I56)); }), base + 20);
        CHECK(dies([&] { av.pop_back(); }), base + 21);
        CHECK(dies([&] { tv.set_schema_type_code(42); }), base + 22);
        CHECK(dies([&] { (void)tv.remove(0); }), base + 23);

        // Not one byte of the borrowed image moved.
        CHECK(std::memcmp(store->data(), pristine.data(), size) == 0, base + 24);

        // Allocation stays open, and what it makes is the document's own: writable.
        auto fresh = ObjectMap::create(ra, 8);
        CHECK(fresh.has_value() && !ra.is_borrowed(*fresh), base + 25);
        CHECK((*fresh)->put("k", AnyVal::pod(1, tc::WA_I56), ra).has_value(), base + 26);
        auto fa = ObjectArray::create(ra, 1);
        CHECK(fa.has_value() && (*fa)->push_back(AnyVal::pod(1, tc::WA_I56), ra).has_value(), base + 27);
        ArrayView fav(*fa, ro.holder());
        fav.set(0, AnyVal::pod(4, tc::WA_I56));
        CHECK(fav.get(0).as_i56() == 4, base + 28);
        CHECK(std::memcmp(store->data(), pristine.data(), size) == 0, base + 29);

        // GrowableSingleChunk: growth copied the head away, so the document is its own now.
        if (mode == ArenaMode::GrowableSingleChunk) {
            CHECK(!ra.is_borrowed(ro.live_header()), base + 30);
            MapView gm = as_map(ro.root(), ro.holder());
            CHECK(gm.put("k2", AnyVal::pod(2, tc::WA_I56)).has_value(), base + 31);
            ro.set_root(ro.root());
        }
    }

    // from_buffer: a received message, the same contract.
    {
        auto buf = std::unique_ptr<uint8_t[]>(new uint8_t[size + 8]);
        std::memcpy(buf.get() + 8, comp->blob_data(), size);
        auto r = WritCtr::from_buffer(std::move(buf), size + 8, 8);
        CHECK(r.has_value(), 300);
        MapView rm = as_map(r->root(), r->holder());
        CHECK(read_only(rm.put("z", AnyVal::pod(1, tc::WA_I56))), 301);
        CHECK(dies([&] { r->set_root(AnyVal{}); }), 302);
    }

    // Borrowed is its own fact, not keep's pointer (Memoria M-R16): an owner with an empty
    // pointer (shared_ptr<const void>(nullptr, deleter) / an aliasing one), or no keep.
    {
        std::shared_ptr<const void> empty_ptr_owner(std::shared_ptr<const void>(store), nullptr);
        CHECK(empty_ptr_owner.get() == nullptr && empty_ptr_owner.use_count() > 0, 400);
        for (auto keep : {empty_ptr_owner, std::shared_ptr<const void>{}}) {
            auto b = WritCtr::over_bytes(store->data(), size, keep, ArenaMode::MultiChunk);
            CHECK(b.has_value(), 401);
            MapView rm = as_map(b->root(), b->holder());
            CHECK(b->arena().is_borrowed(rm.ptr()), 402);
            CHECK(read_only(rm.put("z", AnyVal::pod(1, tc::WA_I56))), 403);
            CHECK(*store == pristine, 404);
        }
    }

    std::printf("writ_exerciser_read_only: OK\n");
    return 0;
}
