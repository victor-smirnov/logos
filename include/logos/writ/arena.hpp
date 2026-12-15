// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <atomic>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <vector>

#include <logos/writ/type_tag.hpp>
#include <logos/core/expected.hpp>   // includes err.hpp (InitTag, Err, logos::err)

namespace logos::writ {

// How the arena manages its backing memory.
enum class ArenaMode {
    // Single contiguous buffer, doubled on overflow.
    // Used for immutable/compacted documents and zero-copy serialization.
    GrowableSingleChunk,

    // Multiple independently allocated chunks.
    // Used for mutable documents under construction.
    MultiChunk,
};

// Where every Writ/C++ container takes its memory (ADR 0062 D6, R9): an arena's
// chunks and their growth, its chunk table and the MemHolder that owns it. An
// arena made with no resource takes the process default, which starts as
// std::pmr::new_delete_resource() and is replaced by an embedding allocator (the
// Memoria/C++ memory manager) through set_default_memory_resource. A resource must
// outlive every arena made with it.
std::pmr::memory_resource* default_memory_resource() noexcept;
// Installs `r` as the default (nullptr restores new/delete); returns the previous one.
// Arenas already made keep the resource they were made with.
std::pmr::memory_resource* set_default_memory_resource(std::pmr::memory_resource* r) noexcept;

// The alignment of every chunk.
inline constexpr size_t CHUNK_ALIGN = alignof(std::max_align_t);

// `size` bytes from `r` at CHUNK_ALIGN, or nullptr when it refuses (bad_alloc).
uint8_t* resource_allocate(std::pmr::memory_resource* r, size_t size, size_t align = CHUNK_ALIGN) noexcept;

// Returns an owned chunk to its resource; a borrowed one (read-only bytes over a
// mapping, res == nullptr) is not freed.
struct ChunkFree {
    std::pmr::memory_resource* res = nullptr;
    size_t size = 0;
    void operator()(uint8_t* p) const noexcept { if (res && p) res->deallocate(p, size, CHUNK_ALIGN); }
};

// A contiguous block of memory owned by an Arena, or borrowed (`borrowed`): then the
// block is never written, and `keep` holds what keeps the bytes alive (a file mapping).
// Borrowed is its own fact: a keep may own the bytes with an empty or aliasing pointer.
struct Chunk {
    std::unique_ptr<uint8_t[], ChunkFree> memory;
    std::shared_ptr<const void> keep;
    bool borrowed = false;
    size_t capacity = 0;
    size_t used     = 0;
    // Bytes reserved in front of the data, outside the arena (a message header the
    // caller writes there: Hermes compactify(.., header_size), ADR 0062 R7d). `memory`
    // is the allocation; data() starts past the front.
    size_t front    = 0;

    Chunk() noexcept = default;
    Chunk(Chunk&&) noexcept = default;
    Chunk& operator=(Chunk&&) noexcept = default;

    // Allocate a chunk of the given capacity from `res` (not zeroed: the arena
    // zeroes each region as it hands it out). Returns an error on allocation failure.
    static logos::expected<Chunk> make(size_t cap, std::pmr::memory_resource* res, size_t front = 0) noexcept;

    uint8_t*       data()      noexcept { return memory.get() + front; }
    const uint8_t* data() const noexcept { return memory.get() + front; }
    // The front and the used data, one contiguous block.
    uint8_t*       framed()    noexcept { return memory.get(); }
    size_t         available() const noexcept { return capacity - used; }
};

// Arena: bump-pointer allocator for Writ objects.
//
// Objects are allocated sequentially within chunks. Each tagged object has its
// TypeTag written in the bytes immediately before the object's address. The
// allocator ensures proper alignment and leaves enough gap for the tag.
//
// Arena memory is fully relocatable: all internal references use RelativePtr,
// so segments can be mmap'd, serialized, or shared across processes.
class Arena {
public:
    // Default-constructed arena: empty/invalid — no chunks.
    // Safe to move into; must not attempt any allocation.
    Arena() noexcept = default;

    // Fallible constructor (InitTag protocol).
    // Allocates the initial chunk; signals failure via tag.fail() on OOM.
    // `res` nullptr = the default resource.
    Arena(logos::InitTag& tag, ArenaMode mode, size_t initial_capacity,
          std::pmr::memory_resource* res = nullptr, size_t front = 0) noexcept;

    // Factory: returns an Arena or an OOM error. `front` bytes are reserved before
    // the head chunk's data (Chunk::front).
    static logos::expected<Arena> make(ArenaMode mode, size_t initial_capacity,
                                       std::pmr::memory_resource* res = nullptr, size_t front = 0) noexcept;

    // Wrap an existing rigid single-segment blob (e.g. a compactify() result dumped
    // to bytes): a GrowableSingleChunk arena whose head chunk is a copy of `data`,
    // used == size. Self-relative pointers inside resolve in place wherever loaded
    // (the block moved rigidly). Returns OOM on allocation failure. MultiChunk:
    // the blob is the first chunk and growth appends chunks (it never moves).
    static logos::expected<Arena> from_bytes(const void* data, size_t size,
                                             ArenaMode mode = ArenaMode::GrowableSingleChunk,
                                             std::pmr::memory_resource* res = nullptr) noexcept;

    // The same over borrowed read-only bytes, no copy: the head chunk IS `data`
    // (full: used == capacity), kept alive by `keep`. Growth never writes into it.
    static logos::expected<Arena> over_bytes(const void* data, size_t size, std::shared_ptr<const void> keep,
                                             ArenaMode mode, std::pmr::memory_resource* res = nullptr) noexcept;

    // Non-copyable, movable.
    Arena(const Arena&)            = delete;
    Arena& operator=(const Arena&) = delete;

    // The chunk table moves with its resource (a pmr vector keeps the allocator it
    // was built with, so assignment rebuilds it rather than mixing two resources).
    Arena(Arena&& o) noexcept
        : mode_(o.mode_),
          sealed_(o.sealed_.load(std::memory_order_relaxed)),
          res_(o.res_),
          chunks_(std::move(o.chunks_)) {}

    Arena& operator=(Arena&& o) noexcept {
        if (this == &o) return *this;
        mode_   = o.mode_;
        sealed_.store(o.sealed_.load(std::memory_order_relaxed),
                      std::memory_order_relaxed);
        res_ = o.res_;
        chunks_.~vector();
        new (&chunks_) std::pmr::vector<Chunk>(std::move(o.chunks_));
        return *this;
    }

    // The resource this arena takes its memory from.
    std::pmr::memory_resource* resource() const noexcept { return res_; }

    // Allocate space for a tagged object. The TypeTag is written before the
    // returned address. Returns a pointer to the object (not the tag).
    // Returns an error on OOM.
    //
    // Inline fast path: the tail chunk has room and the arena is open. Growth, a sealed
    // arena and a bad request (asserted) take allocate_slow.
    [[nodiscard]] logos::expected<void*>
    allocate(size_t size, size_t alignment, TypeTag tag) noexcept {
        if (void* p = try_bump(size, alignment, tag.byte_length())) [[likely]] {
            tag.write_before(static_cast<uint8_t*>(p));
            return p;
        }
        return allocate_slow(size, alignment, tag);
    }

    // Allocate raw memory without a type tag (for untagged structures like DocumentHeader).
    // Returns an error on OOM.
    [[nodiscard]] logos::expected<void*>
    allocate_raw(size_t size, size_t alignment) noexcept {
        if (void* p = try_bump(size, alignment, 0)) [[likely]] return p;
        return allocate_raw_slow(size, alignment);
    }

    // The same, the object's bytes NOT zeroed (W2, Memoria): only the alignment
    // padding and the tag gap in front of it are. For a region the caller overwrites WHOLE
    // before anything reads the arena (a copied element buffer, a string's bytes): the
    // image stays a function of the value — every byte in [0, used) is written exactly once,
    // and none holds stale memory — as long as the caller keeps that contract.
    [[nodiscard]] logos::expected<void*>
    allocate_uninit(size_t size, size_t alignment, TypeTag tag) noexcept {
        if (void* p = try_bump(size, alignment, tag.byte_length(), false)) [[likely]] {
            tag.write_before(static_cast<uint8_t*>(p));
            return p;
        }
        return allocate_slow(size, alignment, tag, false);
    }
    [[nodiscard]] logos::expected<void*>
    allocate_raw_uninit(size_t size, size_t alignment) noexcept {
        if (void* p = try_bump(size, alignment, 0, false)) [[likely]] return p;
        return allocate_raw_slow(size, alignment, false);
    }

    // --- Seal (immutable sharing) ---

    // Seal the arena: forbid further allocations.  After sealing, the arena
    // content is immutable and may be read concurrently from multiple threads
    // (reactors) via shared Own<View> references.
    //
    // Issues a release fence so that all prior writes are visible to any
    // thread that observes is_sealed() == true (acquire load).
    void seal() noexcept;

    // Reopen a sealed arena for further allocation. Used when seal() was issued
    // only to snapshot the arena (e.g. publish a LirArenaRoot + compactify a
    // copy for the .writ0 blob) but the SAME live arena must keep growing for
    // downstream codegen. Safe single-threaded; do NOT call while other threads
    // hold the sealed arena as shared-immutable.
    void unseal() noexcept { sealed_.store(false, std::memory_order_release); }

    // True after seal() has been called.  Acquire ordering ensures all arena
    // content written before seal() is visible to the caller.
    bool is_sealed() const noexcept {
        return sealed_.load(std::memory_order_acquire);
    }

    // --- Checkpoint / rollback (GrowableSingleChunk only) ---
    //
    // Save the current allocation watermark.  Passing the saved value to
    // rollback() reclaims all memory allocated since the checkpoint, zeroing
    // the freed region so future allocations receive zeroed memory.
    //
    // Used by generated PEG parsers to discard arena allocations made during
    // a failed parse alternative (backtracking).
    size_t checkpoint() const noexcept { return head().used; }

    // Restore the arena to a previously saved checkpoint.
    // Asserts GrowableSingleChunk mode and pos <= current used.
    void rollback(size_t pos) noexcept;
    // Zero-pad the head chunk's used bytes to a whole number of words: a document
    // image is whole words (ADR 0062 U6), and a string may end it at any byte.
    [[nodiscard]] logos::expected<void> pad_to_word() noexcept;

    // --- Accessors ---

    ArenaMode mode() const noexcept { return mode_; }

    // The first chunk (contains document header at offset 0).
    Chunk&       head()       noexcept { return chunks_.front(); }
    const Chunk& head() const noexcept { return chunks_.front(); }

    // The current allocation target (last chunk).
    Chunk&       tail()       noexcept { return chunks_.back(); }
    const Chunk& tail() const noexcept { return chunks_.back(); }

    size_t chunk_count() const noexcept { return chunks_.size(); }

    // True when `p` lies in one of the arena's chunks.
    bool contains(const void* p) const noexcept {
        auto* b = static_cast<const uint8_t*>(p);
        for (const auto& c : chunks_)
            if (b >= c.data() && b < c.data() + c.capacity) return true;
        return false;
    }
    // True when `p` lies in a BORROWED chunk (over_bytes: `keep` holds bytes another owner
    // keeps alive, a store block or a received buffer). Only the head can be one, and growth
    // copies it away (GrowableSingleChunk) or appends past it (MultiChunk). Every in-place
    // mutator asks this of its own object: one compare when nothing is borrowed.
    bool is_borrowed(const void* p) const noexcept {
        if (chunks_.empty()) return false;
        const Chunk& h = chunks_.front();
        auto* b = static_cast<const uint8_t*>(p);
        return h.borrowed && b >= h.data() && b < h.data() + h.capacity;
    }
    size_t total_used()  const noexcept;
    // Bytes the arena holds from its resource: every chunk's capacity and front
    // (Hermes memory_size()).
    size_t memory_size() const noexcept { size_t n = 0; for (const auto& c : chunks_) n += c.capacity + c.front; return n; }

    // Ensure the (GrowableSingleChunk) head chunk has at least `free_bytes`
    // of unused capacity, growing it now if needed. Lets a caller front-load
    // a single realloc BEFORE taking raw pointers into the chunk, so later
    // allocations never realloc/free it out from under those pointers
    // (deep_copy_object / metaprog substitution rely on a stable chunk).
    logos::expected<void> reserve(size_t free_bytes) noexcept;

private:
    // An arena with no chunk yet over `res` (from_bytes / over_bytes add the one).
    Arena(ArenaMode mode, std::pmr::memory_resource* res) noexcept
        : mode_(mode), res_(res), chunks_(res) {}

    ArenaMode                   mode_ = ArenaMode::MultiChunk;
    std::atomic<bool>           sealed_{false};
    std::pmr::memory_resource*  res_ = default_memory_resource();
    std::pmr::vector<Chunk>     chunks_{res_};

    [[nodiscard]] logos::expected<void*> allocate_slow(size_t size, size_t alignment, TypeTag tag, bool zero = true) noexcept;
    [[nodiscard]] logos::expected<void*> allocate_raw_slow(size_t size, size_t alignment, bool zero = true) noexcept;

    // The fast path of allocate / allocate_raw: `size` bytes at `alignment` with `tag_bytes`
    // before them, in the tail chunk, zeroed (the region from the old end: padding, the tag
    // gap and, unless `zero` is false, the object). nullptr when it does not fit, or the
    // request is one the slow path must see (sealed arena, alignment < 2, size 0, no chunk).
    void* try_bump(size_t size, size_t alignment, size_t tag_bytes, bool zero = true) noexcept {
        if (chunks_.empty() || size == 0 || alignment < 2 || sealed_.load(std::memory_order_relaxed)) [[unlikely]]
            return nullptr;
        Chunk& c = chunks_.back();
        const size_t pos = c.used;
        const size_t aligned = (pos + tag_bytes + alignment - 1) & ~(alignment - 1);
        if (aligned + size > c.capacity) return nullptr;
        uint8_t* base = c.data();
        std::memset(base + pos, 0, (zero ? aligned + size : aligned) - pos);
        c.used = aligned + size;
        return base + aligned;
    }

    // Find space in the current chunk for the given allocation.
    // Returns the aligned address, or nullptr if the chunk is full.
    uint8_t* try_allocate_in_tail(size_t size, size_t alignment,
                                  size_t tag_bytes) noexcept;

    // Grow the arena to fit `needed` bytes.
    // Returns an error on OOM.
    logos::expected<void> grow(size_t needed) noexcept;
};

} // namespace logos::writ
