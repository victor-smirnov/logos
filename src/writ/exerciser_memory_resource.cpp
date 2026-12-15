// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R9 (D6): every allocation of a Writ/C++ container goes through its memory
// resource — chunks and their growth, the chunk table, the MemHolder — and every byte
// is returned. An embedding allocator (Memoria/C++) is a std::pmr::memory_resource,
// given per document or installed as the default.

#include <logos/writ/document.hpp>
#include <logos/writ/arena.hpp>
#include <logos/writ/binary_codec.hpp>
#include <logos/writ/text_parser.hpp>
#include <logos/writ/stringify.hpp>

#include <cstdio>
#include <memory_resource>
#include <set>
#include <string>

using namespace logos::writ;

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

namespace {

// Counts what passes through to new/delete; refuses past `limit` bytes outstanding.
struct Counting final : std::pmr::memory_resource {
    size_t live = 0, calls = 0, limit = ~size_t(0);
    std::set<const void*> blocks;                       // what is out now
    void* do_allocate(size_t n, size_t a) override {
        if (live + n > limit) throw std::bad_alloc();
        ++calls; live += n;
        void* p = std::pmr::new_delete_resource()->allocate(n, a);
        blocks.insert(p);
        return p;
    }
    void do_deallocate(void* p, size_t n, size_t a) override {
        live -= n;
        blocks.erase(p);
        std::pmr::new_delete_resource()->deallocate(p, n, a);
    }
    bool do_is_equal(const std::pmr::memory_resource& o) const noexcept override { return this == &o; }
};

// A document that grows past its first chunk in both arena modes.
const char* const TEXT =
    "{\"name\": \"Ada\", \"xs\": [1, 2, 3, 4, 5, 6, 7, 8, 9, 10], \"m\": {\"k\": [<I32> [1, 2], 1.5m, \"long string "
    "long string long string long string long string long string long string long string\"]}}";

} // namespace

int main() {
    // ── a document given its resource: every byte from it, every byte back ────────
    for (ArenaMode mode : {ArenaMode::MultiChunk, ArenaMode::GrowableSingleChunk}) {
        Counting mine, dflt;
        auto* prev = set_default_memory_resource(&dflt);
        {
            auto d = WritCtr::make(64, mode, &mine);                 // small: forces growth
            CHECK(d.has_value(), 1);
            CHECK(d->arena().resource() == &mine, 2);
            auto src = text_parse(TEXT);                             // a default-resource document
            CHECK(src.has_value(), 3);
            auto bytes = binary_encode(*src);
            CHECK(bytes.has_value(), 4);
            for (int i = 0; i < 200; ++i) {                          // grow: chunks, the table
                auto r = d->arena().allocate(48, 8, TypeTag{1});
                CHECK(r.has_value(), 5);
            }
            CHECK(mine.calls >= 3 && mine.live > 0, 6);              // chunk(s), table, holder
            CHECK(mine.blocks.count(d->holder()), 17);               // the holder itself
            CHECK(mine.blocks.count(d->arena().head().data()) && mine.blocks.count(d->arena().tail().data()), 19);
            CHECK(dflt.live > 0, 7);                                 // the parsed one used the default
            auto img = WritCtr::from_bytes(d->arena().head().data(), d->arena().head().used, mode, &mine);
            CHECK(img.has_value(), 8);
        }
        CHECK(mine.live == 0, 9);                                    // all returned
        CHECK(dflt.live == 0, 10);
        CHECK(set_default_memory_resource(prev) == &dflt, 11);
    }

    // ── a refusing resource is an error, never a crash ─────────────────────────────
    {
        Counting tight;
        tight.limit = 256;
        auto d = WritCtr::make(64, ArenaMode::MultiChunk, &tight);
        CHECK(d.has_value(), 12);
        bool refused = false;
        for (int i = 0; i < 100 && !refused; ++i) refused = !d->arena().allocate(64, 8, TypeTag{1}).has_value();
        CHECK(refused, 13);
        auto big = WritCtr::make(4096, ArenaMode::MultiChunk, &tight);
        CHECK(!big.has_value(), 14);
    }

    // ── the default is new/delete when nothing is installed ───────────────────────
    CHECK(default_memory_resource() == std::pmr::new_delete_resource(), 15);
    {
        auto d = WritCtr::make();
        CHECK(d.has_value() && d->arena().resource() == std::pmr::new_delete_resource(), 16);
    }
    std::printf("writ_exerciser_memory_resource: ok\n");
    return 0;
}
