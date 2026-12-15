// Logos project — https://github.com/victor-smirnov/logos
//
// Pooled documents: a small document costs no mmap and, once its thread is warm, no
// malloc (Hermes make_pooled() / get_ctr_instance(size), the levels Writ/C++ lacked).
//
// A DocumentPool is where pooled documents take their memory: a std::pmr resource and
// the size classes it serves. It is PLUGGABLE: an embedder with its own pooling (the
// Memoria/C++ memory manager) installs a DocumentPool through set_document_pool; Writ's
// own (ThreadCachedPool) is the default. The installed pool is PER THREAD: pools are
// thread-local, so each reactor thread installs its own. Every pooled document's chunks, its MemHolder
// and its chunk table come from the pool's resource, and go back to it when the last
// handle is released.
//
// Threads and lifetime (the pool contract):
// - A document may be released on any thread, not only the one that made it (Memoria
//   passes sealed documents between reactor threads). The release goes to the resource
//   the document was made with, i.e. to the making thread's pool, called on the
//   releasing thread: a pool's resource must accept that.
// - ThreadCachedPool keeps a cache per thread and size class, without locks: a block
//   released on thread B joins B's cache, and a cache past its bound returns blocks to
//   the upstream resource (which must be thread-safe; new/delete is). A thread's cache
//   is returned upstream when the thread exits, or by trim_thread_cache().
// - A document keeps the resource it was made with, so a pool installed later does
//   not move existing documents. A pool, and its upstream, must outlive every document
//   made from it and every thread that used it. The default pool lives for the process.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory_resource>

#include <logos/writ/document.hpp>
#include <logos/core/expected.hpp>

namespace logos::writ {

// Where pooled documents take their memory (pluggable).
class DocumentPool {
public:
    virtual ~DocumentPool() = default;
    // The resource every pooled document is made with.
    virtual std::pmr::memory_resource* resource() noexcept = 0;
    // The bytes the resource actually hands out for a request of `n` (its size class),
    // so a pooled document may use the whole block. `n` itself when it has no classes.
    virtual size_t size_class(size_t n) const noexcept { return n; }
};

// The calling thread's pool (ThreadCachedPool::instance() unless this thread installed one).
DocumentPool& document_pool() noexcept;
// Installs `p` for the calling thread (nullptr restores the default); returns the
// previous one. Documents already made keep the resource they were made with.
DocumentPool* set_document_pool(DocumentPool* p) noexcept;

// Writ's pool: per-thread caches of power-of-two blocks, POOL_MIN_CLASS..POOL_MAX_CLASS;
// a larger request, or one aligned past CHUNK_ALIGN, goes straight to the upstream.
inline constexpr size_t POOL_MIN_CLASS = 64;
inline constexpr size_t POOL_MAX_CLASS = size_t(1) << 20;

class ThreadCachedPool final : public DocumentPool, public std::pmr::memory_resource {
public:
    // `upstream` nullptr = default_memory_resource() as it is now.
    explicit ThreadCachedPool(std::pmr::memory_resource* upstream = nullptr) noexcept;
    ~ThreadCachedPool() override;   // returns the destroying thread's cache only (see the contract)

    ThreadCachedPool(const ThreadCachedPool&) = delete;
    ThreadCachedPool& operator=(const ThreadCachedPool&) = delete;

    // The process-wide default pool, over default_memory_resource() at first use.
    static ThreadCachedPool& instance() noexcept;

    std::pmr::memory_resource* resource() noexcept override { return this; }
    size_t size_class(size_t n) const noexcept override;
    std::pmr::memory_resource* upstream() const noexcept { return upstream_; }

    // The calling thread's counters for this pool.
    struct Stats {
        uint64_t hits = 0;             // requests served from the cache
        uint64_t upstream_allocs = 0;  // requests that reached the upstream
        uint64_t upstream_frees = 0;   // blocks returned to the upstream
        uint64_t cached_blocks = 0;    // blocks the cache holds now
        uint64_t cached_bytes = 0;
    };
    Stats thread_stats() const noexcept;
    // Returns the calling thread's cached blocks to the upstream.
    void trim_thread_cache() noexcept;

private:
    void* do_allocate(size_t bytes, size_t align) override;
    void  do_deallocate(void* p, size_t bytes, size_t align) override;
    bool  do_is_equal(const std::pmr::memory_resource& o) const noexcept override { return this == &o; }

    std::pmr::memory_resource* upstream_;
};

// A document over the installed pool (WritCtr::make with its resource): the first chunk
// holds `capacity` bytes. MultiChunk by default: the parser's never-move document.
[[nodiscard]] logos::expected<WritCtr>
make_pooled_doc(size_t capacity = 4096, ArenaMode mode = ArenaMode::MultiChunk, size_t front = 0) noexcept;

// `src` compactified into ONE pooled segment of the smallest size class that holds it
// (Hermes from_buffer → get_ctr_instance(size)): a parse result, a message or a value
// kept small. `front` bytes are reserved before the image (CompactifyOpts::front).
[[nodiscard]] logos::expected<WritCtr> compact_small(const WritCtr& src, size_t front = 0) noexcept;

} // namespace logos::writ
