// Logos project — https://github.com/victor-smirnov/logos

#include <logos/writ/arena.hpp>
#include <logos/writ/config.hpp>
#include <logos/verification/assert.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>

namespace logos::writ {

// --- memory resource ---

namespace {
std::atomic<std::pmr::memory_resource*> g_default{nullptr};
}

std::pmr::memory_resource* default_memory_resource() noexcept {
    auto* r = g_default.load(std::memory_order_acquire);
    return r ? r : std::pmr::new_delete_resource();
}

std::pmr::memory_resource* set_default_memory_resource(std::pmr::memory_resource* r) noexcept {
    auto* prev = g_default.exchange(r, std::memory_order_acq_rel);
    return prev ? prev : std::pmr::new_delete_resource();
}

uint8_t* resource_allocate(std::pmr::memory_resource* r, size_t size, size_t align) noexcept {
    try {
        return static_cast<uint8_t*>(r->allocate(size, align));
    } catch (...) {
        return nullptr;
    }
}

// --- Chunk ---

logos::expected<Chunk> Chunk::make(size_t cap, std::pmr::memory_resource* res, size_t front) noexcept {
    auto* mem = resource_allocate(res, cap + front);
    if (!mem) [[unlikely]]
        return std::unexpected(logos::err(ErrCode::out_of_memory));

    // NOT zeroed here — allocate()/allocate_raw() zero each [old_used, new_used)
    // region on demand. This keeps a large pre-sized chunk LAZY (only touched pages
    // commit), which lets the mirror/TypePool reserve a big single segment up front
    // so it never reallocs (a realloc would dangle the live container `this` ptrs).

    Chunk c;
    c.memory = std::unique_ptr<uint8_t[], ChunkFree>(mem, ChunkFree{res, cap + front});
    if (front) std::memset(mem, 0, front);
    c.capacity = cap;
    c.used     = 0;
    c.front    = front;
    return c;
}

namespace {
// Appends a chunk to the table; the table's own growth goes through the resource
// and may be refused.
bool push_chunk(std::pmr::vector<Chunk>& chunks, Chunk&& c) noexcept {
    try {
        chunks.push_back(std::move(c));
        return true;
    } catch (...) {
        return false;
    }
}
}

// --- Arena ---

Arena::Arena(logos::InitTag& tag, ArenaMode mode, size_t initial_capacity,
             std::pmr::memory_resource* res, size_t front) noexcept
    : mode_(mode), res_(res ? res : default_memory_resource()), chunks_(res_)
{
    auto chunk_exp = Chunk::make(initial_capacity, res_, front);
    if (!chunk_exp) [[unlikely]] {
        tag.fail(std::move(chunk_exp.error()));
        return;
    }
    if (!push_chunk(chunks_, std::move(*chunk_exp))) [[unlikely]]
        tag.fail(logos::err(ErrCode::out_of_memory));
}

logos::expected<Arena> Arena::make(ArenaMode mode, size_t initial_capacity,
                                   std::pmr::memory_resource* res, size_t front) noexcept {
    logos::InitTag tag;
    Arena arena(tag, mode, initial_capacity, res, front);
    if (!tag.ok())
        return std::unexpected(std::move(tag.err));
    return arena;
}

logos::expected<Arena> Arena::from_bytes(const void* data, size_t size, ArenaMode mode,
                                         std::pmr::memory_resource* res) noexcept {
    Arena arena(mode, res ? res : default_memory_resource());
    auto chunk_exp = Chunk::make(size ? size : 1, arena.res_);
    if (!chunk_exp) [[unlikely]]
        return std::unexpected(std::move(chunk_exp.error()));
    std::memcpy(chunk_exp->data(), data, size);
    chunk_exp->used = size;
    if (!push_chunk(arena.chunks_, std::move(*chunk_exp))) [[unlikely]]
        return std::unexpected(logos::err(ErrCode::out_of_memory));
    return arena;
}

logos::expected<Arena> Arena::over_bytes(const void* data, size_t size, std::shared_ptr<const void> keep,
                                         ArenaMode mode, std::pmr::memory_resource* res) noexcept {
    Arena arena(mode, res ? res : default_memory_resource());
    Chunk c;
    c.memory = std::unique_ptr<uint8_t[], ChunkFree>(static_cast<uint8_t*>(const_cast<void*>(data)), ChunkFree{});
    c.keep = std::move(keep);
    c.borrowed = true;
    c.capacity = c.used = size;
    if (!push_chunk(arena.chunks_, std::move(c))) [[unlikely]]
        return std::unexpected(logos::err(ErrCode::out_of_memory));
    return arena;
}

logos::expected<void> Arena::pad_to_word() noexcept {
    const size_t pad = (8 - head().used % 8) % 8;
    if (pad == 0) return {};
    LOGOS_TRY(auto* p, allocate_raw(pad, 1));
    (void)p;                                       // allocate_raw zeroes what it hands out
    return {};
}

void Arena::rollback(size_t pos) noexcept {
    LOGOS_ASSERT(mode_ == ArenaMode::GrowableSingleChunk, "WRIT-ARENA-004",
        "Arena::rollback requires GrowableSingleChunk mode");
    LOGOS_ASSERT(pos <= head().used, "WRIT-ARENA-004",
        "Arena::rollback: pos {} > used {}", pos, head().used);
    std::memset(head().data() + pos, 0, head().used - pos);
    head().used = pos;
}

void Arena::seal() noexcept {
    sealed_.store(true, std::memory_order_release);
}

logos::expected<void*>
Arena::allocate_slow(size_t size, size_t alignment, TypeTag tag, bool zero) noexcept {
    LOGOS_ASSERT(!is_sealed(), "WRIT-ARENA-002",
        "Arena::allocate() called on a sealed arena");
    LOGOS_ASSERT(alignment >= 2, "WRIT-ARENA-001",
        "Arena alignment must be >= 2 (got {}), required for TypeTag placement", alignment);
    LOGOS_ASSERT(size > 0, "WRIT-ARENA-001",
        "Arena allocation size must be > 0");

    size_t tag_bytes = tag.byte_length();

    uint8_t* addr = try_allocate_in_tail(size, alignment, tag_bytes);
    if (!addr) {
        auto res = grow(tag_bytes + size + alignment);
        if (!res) [[unlikely]]
            return std::unexpected(std::move(res.error()));
        addr = try_allocate_in_tail(size, alignment, tag_bytes);
        LOGOS_ASSERT(addr != nullptr, "WRIT-ARENA-001",
            "Arena allocation failed after grow for size={}, alignment={}", size, alignment);
    }

    // Advance the used pointer past the object.
    Chunk& chunk = tail();
    size_t offset_in_chunk = static_cast<size_t>(addr - chunk.data());
    size_t end = offset_in_chunk + size;
    // Zero the freshly-claimed region (alignment padding + tag gap + object), then
    // write the tag (after the memset, which would clobber it). Chunk memory is no
    // longer pre-zeroed — this keeps a large pre-sized chunk lazy.
    std::memset(chunk.data() + chunk.used, 0, (zero ? end : offset_in_chunk) - chunk.used);
    tag.write_before(addr);
    chunk.used = end;

    return addr;
}

logos::expected<void*>
Arena::allocate_raw_slow(size_t size, size_t alignment, bool zero) noexcept {
    LOGOS_ASSERT(!is_sealed(), "WRIT-ARENA-002",
        "Arena::allocate_raw() called on a sealed arena");
    uint8_t* addr = try_allocate_in_tail(size, alignment, 0);
    if (!addr) {
        auto res = grow(size + alignment);
        if (!res) [[unlikely]]
            return std::unexpected(std::move(res.error()));
        addr = try_allocate_in_tail(size, alignment, 0);
        LOGOS_ASSERT(addr != nullptr, "WRIT-ARENA-001",
            "Arena raw allocation failed after grow for size={}, alignment={}", size, alignment);
    }

    Chunk& chunk = tail();
    size_t offset_in_chunk = static_cast<size_t>(addr - chunk.data());
    size_t end = offset_in_chunk + size;
    std::memset(chunk.data() + chunk.used, 0, (zero ? end : offset_in_chunk) - chunk.used);   // lazy zero (see allocate)
    chunk.used = end;

    return addr;
}

size_t Arena::total_used() const noexcept {
    size_t total = 0;
    for (const auto& c : chunks_) {
        total += c.used;
    }
    return total;
}

uint8_t* Arena::try_allocate_in_tail(size_t size, size_t alignment,
                                     size_t tag_bytes) noexcept {
    Chunk& chunk = tail();
    uint8_t* base = chunk.data();
    size_t pos = chunk.used;

    // Find the next aligned address that also leaves room for the tag.
    // The tag occupies the bytes immediately before the aligned address,
    // so we need: aligned_pos - tag_bytes >= pos (previous allocation end).
    //
    // Strategy: align (pos + tag_bytes), which guarantees the gap.
    size_t candidate = pos + tag_bytes;
    size_t aligned   = (candidate + alignment - 1) & ~(alignment - 1);

    if (aligned + size > chunk.capacity) {
        return nullptr;
    }

    return base + aligned;
}

logos::expected<void> Arena::reserve(size_t free_bytes) noexcept {
    if (mode_ == ArenaMode::GrowableSingleChunk) {
        const Chunk& chunk = chunks_.front();
        if (chunk.capacity - chunk.used < free_bytes)
            return grow(free_bytes);
    }
    return {};
}

logos::expected<void> Arena::grow(size_t needed) noexcept {
    if (mode_ == ArenaMode::GrowableSingleChunk) {
        // Double the single chunk until it fits.
        Chunk& chunk = chunks_.front();
        size_t new_cap = chunk.capacity;
        while (new_cap - chunk.used < needed) {
            new_cap *= 2;
        }

        auto* new_mem = resource_allocate(res_, new_cap + chunk.front);
        if (!new_mem) [[unlikely]]
            return std::unexpected(logos::err(ErrCode::out_of_memory));

        // Not zeroed — per-allocation memset handles [old_used, new_used). Only the
        // copied live prefix (the front with it) matters; the tail commits lazily.
        std::memcpy(new_mem, chunk.framed(), chunk.front + chunk.used);

        chunk.memory = std::unique_ptr<uint8_t[], ChunkFree>(new_mem, ChunkFree{res_, new_cap + chunk.front});
        chunk.keep.reset();
        chunk.borrowed = false;
        chunk.capacity = new_cap;
    } else {
        // MultiChunk: append a new chunk (existing chunks never move). Size it to
        // at least the current tail's capacity so a big initial chunk isn't
        // followed by a swarm of tiny ones — keeps the chunk count low (cheap
        // total_used(), good locality) while still honouring an oversized single
        // allocation via `needed`.
        size_t cap = std::max(needed, chunks_.back().capacity);

        // Not zeroed up front — allocate()/allocate_raw() zero each
        // [old_used, new_used) region on demand, so a large appended chunk stays
        // lazily paged (only touched pages commit).
        auto chunk_exp = Chunk::make(cap, res_);
        if (!chunk_exp) [[unlikely]]
            return std::unexpected(std::move(chunk_exp.error()));
        if (!push_chunk(chunks_, std::move(*chunk_exp))) [[unlikely]]
            return std::unexpected(logos::err(ErrCode::out_of_memory));
    }

    return {};
}

} // namespace logos::writ
