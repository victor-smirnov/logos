// Logos project — https://github.com/victor-smirnov/logos
//
// Pooled documents (pooled.hpp): the pluggable DocumentPool and Writ's default,
// ThreadCachedPool — per-thread, lock-free free lists of power-of-two blocks.

#include <logos/writ/pooled.hpp>
#include <logos/writ/clone.hpp>

#include <algorithm>
#include <utility>
#include <bit>
#include <cstring>
#include <new>
#include <vector>

namespace logos::writ {

namespace {

constexpr unsigned MIN_SHIFT = std::countr_zero(POOL_MIN_CLASS);
constexpr unsigned N_CLASSES = std::countr_zero(POOL_MAX_CLASS) - MIN_SHIFT + 1;

// The class index of a request, or -1 when the pool does not serve it.
int class_of(size_t bytes, size_t align) noexcept {
    if (bytes > POOL_MAX_CLASS || align > CHUNK_ALIGN) return -1;
    const size_t c = std::bit_ceil(std::max(bytes, POOL_MIN_CLASS));
    return int(std::countr_zero(c) - MIN_SHIFT);
}
constexpr size_t class_bytes(int i) noexcept { return size_t(1) << (unsigned(i) + MIN_SHIFT); }
// A cache keeps at most 4 MiB of one class (2..1024 blocks).
constexpr uint32_t class_limit(int i) noexcept {
    return uint32_t(std::clamp<size_t>((size_t(4) << 20) / class_bytes(i), 2, 1024));
}

struct FreeBlock { FreeBlock* next; };

// One thread's cache for one pool.
struct Cache {
    const ThreadCachedPool* pool = nullptr;
    FreeBlock* head[N_CLASSES] = {};
    uint32_t   count[N_CLASSES] = {};
    ThreadCachedPool::Stats st;

    void drain() noexcept {
        for (unsigned i = 0; i < N_CLASSES; ++i)
            while (FreeBlock* b = head[i]) {
                head[i] = b->next;
                pool->upstream()->deallocate(b, class_bytes(int(i)), CHUNK_ALIGN);
                ++st.upstream_frees;
            }
        std::fill(std::begin(count), std::end(count), 0u);
        st.cached_blocks = st.cached_bytes = 0;
    }
};

// The calling thread's caches, one per pool it used. At thread exit each is returned
// to its pool's upstream; a block released after that goes straight upstream.
thread_local bool tl_gone = false;
struct ThreadCaches {
    std::vector<Cache*> caches;
    ~ThreadCaches();
    Cache* find(const ThreadCachedPool* p, bool make) {
        for (Cache* c : caches) if (c->pool == p) return c;
        if (!make) return nullptr;
        auto* c = new (std::nothrow) Cache;
        if (!c) return nullptr;
        c->pool = p;
        try { caches.push_back(c); } catch (...) { delete c; return nullptr; }
        return c;
    }
    void drop(const ThreadCachedPool* p) noexcept;
};
thread_local ThreadCaches tl_caches;
// The last cache this thread used: one compare on the hot path.
thread_local Cache* tl_last = nullptr;

ThreadCaches::~ThreadCaches() {
    tl_last = nullptr;
    for (Cache* c : caches) { c->drain(); delete c; }
    caches.clear();
    tl_gone = true;
}
void ThreadCaches::drop(const ThreadCachedPool* p) noexcept {
    auto it = std::find_if(caches.begin(), caches.end(), [&](Cache* c) { return c->pool == p; });
    if (it == caches.end()) return;
    if (tl_last == *it) tl_last = nullptr;
    (*it)->drain();
    delete *it;
    caches.erase(it);
}

Cache* cache_for(const ThreadCachedPool* p, bool make) noexcept {
    if (tl_last && tl_last->pool == p) return tl_last;
    if (tl_gone) return nullptr;
    Cache* c = tl_caches.find(p, make);
    if (c) tl_last = c;
    return c;
}

thread_local DocumentPool* tl_pool = nullptr;

} // namespace

// ── DocumentPool ────────────────────────────────────────────────────────────

DocumentPool& document_pool() noexcept {
    return tl_pool ? *tl_pool : ThreadCachedPool::instance();
}

DocumentPool* set_document_pool(DocumentPool* p) noexcept {
    DocumentPool* prev = std::exchange(tl_pool, p);
    return prev ? prev : &ThreadCachedPool::instance();
}

// ── ThreadCachedPool ────────────────────────────────────────────────────────

ThreadCachedPool::ThreadCachedPool(std::pmr::memory_resource* upstream) noexcept
    : upstream_(upstream ? upstream : default_memory_resource()) {}

ThreadCachedPool::~ThreadCachedPool() {
    if (!tl_gone) tl_caches.drop(this);
}

ThreadCachedPool& ThreadCachedPool::instance() noexcept {
    static ThreadCachedPool* p = new ThreadCachedPool();   // never destroyed: threads may outlive statics
    return *p;
}

size_t ThreadCachedPool::size_class(size_t n) const noexcept {
    const int i = class_of(n, CHUNK_ALIGN);
    return i < 0 ? n : class_bytes(i);
}

void* ThreadCachedPool::do_allocate(size_t bytes, size_t align) {
    const int i = class_of(bytes, align);
    Cache* c = i < 0 ? nullptr : cache_for(this, true);
    if (i < 0) return upstream_->allocate(bytes, align);
    if (c && c->head[i]) {
        FreeBlock* b = c->head[i];
        c->head[i] = b->next;
        --c->count[i];
        ++c->st.hits;
        --c->st.cached_blocks;
        c->st.cached_bytes -= class_bytes(i);
        return b;
    }
    void* p = upstream_->allocate(class_bytes(i), CHUNK_ALIGN);
    if (c) ++c->st.upstream_allocs;
    return p;
}

void ThreadCachedPool::do_deallocate(void* p, size_t bytes, size_t align) {
    const int i = class_of(bytes, align);
    if (i < 0) { upstream_->deallocate(p, bytes, align); return; }
    Cache* c = cache_for(this, true);
    if (!c || c->count[i] >= class_limit(i)) {
        upstream_->deallocate(p, class_bytes(i), CHUNK_ALIGN);
        if (c) ++c->st.upstream_frees;
        return;
    }
    auto* b = static_cast<FreeBlock*>(p);
    b->next = c->head[i];
    c->head[i] = b;
    ++c->count[i];
    ++c->st.cached_blocks;
    c->st.cached_bytes += class_bytes(i);
}

ThreadCachedPool::Stats ThreadCachedPool::thread_stats() const noexcept {
    Cache* c = cache_for(this, false);
    return c ? c->st : Stats{};
}

void ThreadCachedPool::trim_thread_cache() noexcept {
    if (Cache* c = cache_for(this, false)) c->drain();
}

// ── Pooled documents ────────────────────────────────────────────────────────

logos::expected<WritCtr> make_pooled_doc(size_t capacity, ArenaMode mode, size_t front) noexcept {
    DocumentPool& pool = document_pool();
    // The first chunk takes the whole block its size class hands out.
    const size_t cls = pool.size_class(capacity + front);
    LOGOS_TRY(auto doc, WritCtr::make(capacity, mode, pool.resource(), front));
    if (cls > capacity + front) doc.arena().head().capacity = cls - front;
    return doc;
}

logos::expected<WritCtr> compact_small(const WritCtr& src, size_t front) noexcept {
    DocumentPool& pool = document_pool();
    // Compactify into a pooled scratch document (its upper-bound estimate), then copy the
    // image into one block of the smallest class that holds it; the scratch goes back.
    LOGOS_TRY(auto tmp, compactify(src, CompactifyOpts{.front = front, .res = pool.resource()}));
    const size_t used = tmp.arena().head().used;
    LOGOS_TRY(auto dst, WritCtr::make(used, ArenaMode::GrowableSingleChunk, pool.resource(), front));
    Chunk& h = dst.arena().head();
    std::memcpy(h.framed(), tmp.arena().head().framed(), front + used);
    h.used = used;
    if (const size_t cls = pool.size_class(used + front); cls > used + front) h.capacity = cls - front;
    return dst;
}

} // namespace logos::writ
