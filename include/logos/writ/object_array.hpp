// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstdint>
#include <cstring>
#include <new>

#include <logos/writ/arena.hpp>
#include <logos/writ/relative_ptr.hpp>
#include <logos/writ/any_val.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/core/expected.hpp>

namespace logos::writ {

// ObjectArray — dynamic array of heterogeneous AnyVal elements. BYTE-IDENTICAL to
// the Logos stdlib WArray<WAny> (stdlib/lang/writ/array.logos):
//   { size_/len : u64, capacity_/cap : u64, data_ : self-relative ptr to AnyVal[] }
// 24 bytes. The element buffer holds AT-REST AnyVals (self-relative Ref arm).
//
// Ported from the legacy ObjectArray, reseated onto the self-relative RelativePtr +
// 8-byte AnyVal: NO `base` is threaded (self-relative resolves in place), and the
// header NEVER MOVES (MultiChunk arena), so the old offset-recompute dance around
// realloc is gone. Growth copies elements ONE BY ONE so each AnyVal Ref RE-ANCHORS
// to its new slot — a raw memcpy would leave every Ref pointing at the old buffer.
class ObjectArray {
public:
    uint64_t size() const noexcept     { return size_; }
    uint64_t capacity() const noexcept { return capacity_; }
    bool empty() const noexcept        { return size_ == 0; }

    // Returns the element by value; the copy re-anchors its Ref to the result.
    AnyVal get(uint64_t index) const noexcept {
        if (index >= size_) return AnyVal{};
        return elements()[index];
    }
    // CUT-OVER VESTIGIAL (base ignored) — lets logosc base-threading sites compile.
    AnyVal get(uint64_t index, const void*) const noexcept { return get(index); }

    AnyVal* slot(uint64_t index) noexcept {
        return index < size_ ? &elements()[index] : nullptr;
    }

    [[nodiscard]] logos::expected<void> push_back(AnyVal value, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));   // a borrowed chunk is never written
        if (size_ >= capacity_) {
            LOGOS_TRY_VOID(grow(arena, capacity_ == 0 ? 4 : capacity_ * 2));
        }
        elements()[size_] = value;   // assignment lowers (re-anchors) the Ref to the slot
        ++size_;
        return {};
    }

    void set(uint64_t index, AnyVal value) noexcept {
        if (index < size_) elements()[index] = value;
    }

    // ── Bulk fill (W1, Memoria) ──────────────────────────────────────
    // Capacity at least `cap` (one allocation, exactly `cap` when it grows); the size stays.
    [[nodiscard]] logos::expected<void> reserve(uint64_t cap, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));   // a borrowed chunk is never written
        if (cap > capacity_) { LOGOS_TRY_VOID(grow(arena, cap)); }
        return {};
    }

    // Appends `n` values from `src` (one growth at most), each Ref re-anchored to its slot.
    // `src` may be anywhere a resolved AnyVal can be (another array, a std::vector).
    [[nodiscard]] logos::expected<void> append(const AnyVal* src, uint64_t n, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));   // a borrowed chunk is never written
        if (n > capacity_ - size_) {
            const uint64_t want = size_ + n;
            LOGOS_TRY_VOID(grow(arena, want > capacity_ * 2 ? want : capacity_ * 2));
        }
        AnyVal* e = elements();
        for (uint64_t i = 0; i < n; ++i) e[size_ + i] = src[i];   // assignment re-anchors
        size_ += n;
        return {};
    }

    void pop_back() noexcept {
        if (size_ > 0) { --size_; elements()[size_].set_null(); }
    }

    [[nodiscard]] static logos::expected<ObjectArray*>
    create(Arena& arena, uint64_t initial_capacity = 4) noexcept {
        TypeTag tag(tc::ARRAY);
        LOGOS_TRY(auto* mem, arena.allocate(sizeof(ObjectArray), alignof(ObjectArray), tag));
        auto* arr = new (mem) ObjectArray();
        if (initial_capacity > 0) {
            LOGOS_TRY_VOID(arr->grow(arena, initial_capacity));
        }
        return arr;
    }

private:
    uint64_t            size_ = 0;
    uint64_t            capacity_ = 0;
    RelativePtr<AnyVal> data_;

    AnyVal* elements() const noexcept { return data_.get(); }

    logos::expected<void> grow(Arena& arena, uint64_t new_cap) noexcept {
        // The header never moves (MultiChunk); only `data_` is re-pointed.
        // Each slot written once (W2): the live ones by a re-anchoring copy (NOT memcpy:
        // each Ref re-lowers to its new slot), the spare ones null (the zero word).
        LOGOS_TRY(auto* mem, arena.allocate_raw_uninit(new_cap * sizeof(AnyVal), alignof(AnyVal)));
        auto* new_elems = static_cast<AnyVal*>(mem);
        uint64_t live = 0;
        if (size_ > 0 && data_.is_not_null()) {
            AnyVal* old = elements();
            for (; live < size_; ++live) new (&new_elems[live]) AnyVal(old[live]);
        }
        if (new_cap > live) std::memset(static_cast<void*>(new_elems + live), 0, (new_cap - live) * sizeof(AnyVal));
        data_ = new_elems;           // RelativePtr::operator=(T*) lowers self-relative
        capacity_ = new_cap;
        return {};
    }
};

// size_(8) + capacity_(8) + data_(8, self-relative i64) = 24 (matches WArray<WAny>)
static_assert(sizeof(ObjectArray) == 24);

} // namespace logos::writ
