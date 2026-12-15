// Logos project — https://github.com/victor-smirnov/logos
//
// Pooled documents (writ/pooled.hpp) under a generated parser and a hand-built small
// document. The thread's pool is a ThreadCachedPool over a COUNTING upstream: every
// byte a pooled document takes reaches the system only through that upstream, so
// "after warm-up the upstream sees no call" is "no malloc and no mmap per parse".
//
//   pooled_test            checks (the lt row)
//   pooled_test --bench    the same plus 1M-iteration timings on stdout

#include "writ_parser.hpp"
#include <logos/writ/pooled.hpp>
#include <logos/writ/stringify.hpp>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory_resource>
#include <string>
#include <thread>
#include <vector>

using namespace logos::writ;

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

namespace {

// new/delete, counted (thread-safe: atomics).
struct Counting final : std::pmr::memory_resource {
    std::atomic<uint64_t> allocs{0}, frees{0};
    void* do_allocate(size_t b, size_t a) override { ++allocs; return std::pmr::new_delete_resource()->allocate(b, a); }
    void  do_deallocate(void* p, size_t b, size_t a) override { ++frees; std::pmr::new_delete_resource()->deallocate(p, b, a); }
    bool  do_is_equal(const std::pmr::memory_resource& o) const noexcept override { return this == &o; }
};

// A 64-byte Writ text: a map with a string, integers and an array.
const std::string kInput = R"({"host": "10.0.0.1", "port": 8080, "tags": ["a", "b"], "w": 777})";
static_assert(sizeof(R"({"host": "10.0.0.1", "port": 8080, "tags": ["a", "b"], "w": 777})") - 1 == 64);

bool parse_once() {
    WritParser p(kInput);
    Writ d = p.parse_value();
    return !d.is_null();
}

bool small_doc_once() {
    auto d = make_pooled_doc(256);
    if (!d) return false;
    auto m = d->make_root_tiny_map(4);
    if (!m) return false;
    auto s = d->make_string("reactor-7");
    if (!s) return false;
    return m->put_i64(1, 42).has_value() && m->put_f64(2, 0.5).has_value() && m->put(3, s->to_anyval()).has_value();
}

template <typename F>
double ns_per(F f, int n) {
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) if (!f()) return -1;
    auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::nano>(t1 - t0).count() / n;
}

} // namespace

int main(int argc, char** argv) {
    const bool bench = argc > 1 && std::strcmp(argv[1], "--bench") == 0;
    Counting up;
    ThreadCachedPool pool(&up);
    CHECK(set_document_pool(&pool) == &ThreadCachedPool::instance(), 1);   // per thread; the default before
    CHECK(&document_pool() == &pool, 2);

    // 1. A generated parser: after warm-up, no upstream call per parse.
    for (int i = 0; i < 64; ++i) CHECK(parse_once(), 3);
    uint64_t a0 = up.allocs, f0 = up.frees;
    for (int i = 0; i < 20000; ++i) CHECK(parse_once(), 4);
    CHECK(up.allocs == a0 && up.frees == f0, 5);
    CHECK(pool.thread_stats().hits > 0, 6);

    // 2. A small document made, filled and released: the same.
    for (int i = 0; i < 64; ++i) CHECK(small_doc_once(), 7);
    a0 = up.allocs, f0 = up.frees;
    for (int i = 0; i < 20000; ++i) CHECK(small_doc_once(), 8);
    CHECK(up.allocs == a0 && up.frees == f0, 9);

    // 3. compact_small: one segment of the smallest class that holds the image.
    {
        WritParser p(kInput);
        Writ d = p.parse_value();
        CHECK(!d.is_null(), 10);
        const std::string canon = stringify(d);
        auto s = compact_small(d);
        CHECK(s.has_value() && s->arena().chunk_count() == 1, 11);
        CHECK(stringify(*s) == canon, 12);
        const size_t used = s->blob_size();
        CHECK(s->memory_size() == pool.size_class(used), 13);                // the whole block, no more
        CHECK(pool.size_class(used) < 2 * used || used < POOL_MIN_CLASS, 14);
        auto f = compact_small(d, 24);                                       // a message header in front
        CHECK(f.has_value() && f->framed_span()->size() == 24 + f->blob_size(), 15);
        CHECK(stringify(*f) == canon, 16);
        auto r = WritCtr::from_bytes(s->blob_data(), s->blob_size());          // the image reloads
        CHECK(r.has_value() && stringify(*r) == canon, 17);
    }

    // 4. Released on another thread: the block goes to that thread's cache for this pool,
    // and back to the upstream when the thread exits. Nothing leaks.
    {
        std::vector<Writ> made;
        for (int i = 0; i < 100; ++i) {
            WritParser p(kInput);
            made.push_back(p.parse_value());
            CHECK(!made.back().is_null(), 18);
        }
        std::thread([&] { made.clear(); }).join();
        CHECK(made.empty(), 19);
    }

    // 5. Restoring the default pool; this thread's cache goes back upstream.
    CHECK(set_document_pool(nullptr) == &pool, 20);
    CHECK(&document_pool() == &ThreadCachedPool::instance(), 21);
    pool.trim_thread_cache();
    CHECK(pool.thread_stats().cached_blocks == 0, 22);
    CHECK(up.allocs == up.frees, 23);                                        // every block returned

    // 6. The arena_initial constructor argument: a 64-byte first chunk grows by chunks.
    {
        WritParser p(kInput, 64);                                            // the constructor argument
        Writ d = p.parse_value();
        CHECK(!d.is_null() && d.arena().chunk_count() > 1, 24);
    }

    if (bench) {
        set_document_pool(&pool);
        const int n = 1000000;
        const double parse = ns_per(parse_once, n), doc = ns_per(small_doc_once, n);
        set_document_pool(nullptr);
        pool.trim_thread_cache();
        std::printf("pooled parse (64 B, writ.peg): %.0f ns\n", parse);
        std::printf("pooled small document (3 values): %.0f ns\n", doc);
        // Before: the parser's old first chunk, 64 MiB, one mmap + munmap per parse.
        auto before = [] { WritParser p(kInput, 64ull * 1024 * 1024); return !p.parse_value().is_null(); };
        std::printf("parse with a 64 MiB first chunk (the old default): %.0f ns\n", ns_per(before, 100000));
        auto before_doc = [] {   // the same document over new/delete
            auto d = WritCtr::make(256);
            if (!d) return false;
            auto m = d->make_root_tiny_map(4);
            auto t = d->make_string("reactor-7");
            return m && t && m->put_i64(1, 42).has_value() && m->put_f64(2, 0.5).has_value() && m->put(3, t->to_anyval()).has_value();
        };
        std::printf("small document over new/delete: %.0f ns\n", ns_per(before_doc, n));
    }
    std::printf("pooled: OK\n");
    return 0;
}
