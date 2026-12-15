// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <logos/writ/arena.hpp>
#include <logos/writ/config.hpp>

namespace logos::writ {

// MemHolder — reference-counted owner of a Writ container's segment set (the
// `Rc<dyn Resident>` residency root of the design: while a holder lives, its
// version's immutable data is alive and its resolved views are valid). When the
// refcount hits zero the holder and its arena (all segments) are freed.
//
// Unlike legacy, Writ VIEWS ARE OWNING (they carry a holder ref — see view.hpp),
// because without a borrow checker C++ cannot otherwise prove the holder outlives a
// view. So there is no separate non-owning view / Own<View> split: a view holds +1.
// A document's node identities: ResourceID <-> node, 56 bits, from a counter.
// Survives compactify and serialization through the document's own
// `Map<ResourceID, node>` (seeded from it on load); never an offset.
class MemHolder;
struct ResourceIds {
    // The document's process-wide name (sema node keys); dies with the holder,
    // so a reused holder address never inherits it. `named()` maps it back.
    std::string unit;
    const MemHolder* owner = nullptr;
    static std::unordered_map<std::string, ResourceIds*>& named() {
        static auto* m = new std::unordered_map<std::string, ResourceIds*>;
        return *m;
    }
    void name(std::string u) {
        if (!unit.empty()) named().erase(unit);
        unit = std::move(u);
        named()[unit] = this;
    }
    ResourceIds() = default;
    ResourceIds(const ResourceIds&) = delete;
    ResourceIds& operator=(const ResourceIds&) = delete;
    ~ResourceIds() { if (!unit.empty()) named().erase(unit); }
    std::unordered_map<const void*, uint64_t> of;
    std::unordered_map<uint64_t, const uint8_t*> at;
    uint64_t next = 0;
    uint64_t seeded = 0;   // ids <= seeded came from the document's map
    uint64_t id_of(const void* node) {
        auto [it, fresh] = of.try_emplace(node, 0);
        if (fresh) { it->second = ++next; at.emplace(next, static_cast<const uint8_t*>(node)); }
        return it->second;
    }
    const uint8_t* node(uint64_t id) const {
        auto it = at.find(id);
        return it == at.end() ? nullptr : it->second;
    }
    void seed(uint64_t id, const void* node) {
        of[node] = id;
        at[id] = static_cast<const uint8_t*>(node);
        if (id > next) next = id;
        if (id > seeded) seeded = id;
    }
};

class MemHolder {
public:
    // Create a holder owning a fresh arena. Returns it with refcount 1 (the caller
    // owns that initial ref and must release it via unref()). Defaults to the
    // never-move MultiChunk arena.
    [[nodiscard]] static logos::expected<MemHolder*>
    make(size_t arena_capacity = 4096, ArenaMode mode = ArenaMode::MultiChunk,
         std::pmr::memory_resource* res = nullptr, size_t front = 0) noexcept {
        LOGOS_TRY(auto arena, Arena::make(mode, arena_capacity, res, front));
        return adopt(std::move(arena));
    }

    // Wrap a rigid single-segment blob (a compactify() dump) as a fresh holder
    // (refcount 1). Self-relative pointers in the blob resolve in place.
    [[nodiscard]] static logos::expected<MemHolder*>
    from_bytes(const void* data, size_t size, ArenaMode mode = ArenaMode::GrowableSingleChunk,
               std::pmr::memory_resource* res = nullptr) noexcept {
        LOGOS_TRY(auto arena, Arena::from_bytes(data, size, mode, res));
        return adopt(std::move(arena));
    }

    // The same over borrowed read-only bytes (Arena::over_bytes), no copy.
    [[nodiscard]] static logos::expected<MemHolder*>
    over_bytes(const void* data, size_t size, std::shared_ptr<const void> keep, ArenaMode mode,
               std::pmr::memory_resource* res = nullptr) noexcept {
        LOGOS_TRY(auto arena, Arena::over_bytes(data, size, std::move(keep), mode, res));
        return adopt(std::move(arena));
    }

    // A holder for `arena`, itself allocated from the arena's resource (refcount 1).
    [[nodiscard]] static logos::expected<MemHolder*> adopt(Arena&& arena) noexcept {
        std::pmr::memory_resource* r = arena.resource();
        void* m = resource_allocate(r, sizeof(MemHolder), alignof(MemHolder));
        if (!m) [[unlikely]] return std::unexpected(logos::err(ErrCode::out_of_memory));
        auto* h = new (m) MemHolder(std::move(arena));
        h->ref_count_.store(1, std::memory_order_relaxed);
        return h;
    }

    void ref() noexcept { ref_count_.fetch_add(1, std::memory_order_relaxed); }
    void unref() noexcept {
        if (ref_count_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            std::pmr::memory_resource* r = arena_.resource();   // read before the arena dies
            this->~MemHolder();
            r->deallocate(this, sizeof(MemHolder), alignof(MemHolder));
        }
    }
    int32_t use_count() const noexcept { return ref_count_.load(std::memory_order_relaxed); }

    Arena&       arena()       noexcept { return arena_; }
    const Arena& arena() const noexcept { return arena_; }

    ResourceIds& resource_ids() {
        if (!rids_) { rids_ = std::make_unique<ResourceIds>(); rids_->owner = this; }
        return *rids_;
    }
    const ResourceIds* resource_ids_if() const noexcept { return rids_.get(); }

    // The single-segment base (head chunk start) — legacy spelling kept for the
    // mirror/TypePool handles, which address their GrowableSingleChunk by offset.
    uint8_t* base() const noexcept {
        return const_cast<uint8_t*>(arena_.head().data());
    }

private:
    std::atomic<int32_t> ref_count_{0};
    Arena                arena_;
    std::unique_ptr<ResourceIds> rids_;

    explicit MemHolder(Arena&& arena) noexcept : arena_(std::move(arena)) {}
    ~MemHolder() = default;   // only via unref()
};

} // namespace logos::writ
