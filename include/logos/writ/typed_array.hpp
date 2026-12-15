// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>

#include <logos/writ/arena.hpp>
#include <logos/writ/relative_ptr.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/core/expected.hpp>

namespace logos::writ {

// TypedArray<T> — dense packed array of a trivially-copyable primitive T.
// BYTE-IDENTICAL to the Logos stdlib WArray<T> (stdlib/lang/writ/array.logos):
//   { size_/len : u64, capacity_/cap : u64, data_ : self-relative ptr to T[] }  (24B)
//
// Unlike ObjectArray, the elements are PLAIN values (position-independent), so
// growth is a straight memcpy — no per-element re-anchor (there are no self-
// relative Refs in the buffer). Ported from the legacy TypedArray onto the self-
// relative RelativePtr: no `base` threaded, header never moves (MultiChunk).
template <typename T>
class TypedArray {
    static_assert(std::is_trivially_copyable_v<T>,
                  "TypedArray<T> requires trivially-copyable T");

public:
    uint64_t size()     const noexcept { return size_; }
    uint64_t capacity() const noexcept { return capacity_; }
    bool     empty()    const noexcept { return size_ == 0; }

    T  get(uint64_t index) const noexcept { return elements()[index]; }
    T* slot(uint64_t index) noexcept { return index < size_ ? &elements()[index] : nullptr; }

    [[nodiscard]] logos::expected<void> push_back(T value, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));   // a borrowed chunk is never written
        if (size_ >= capacity_) {
            LOGOS_TRY_VOID(grow(arena, capacity_ == 0 ? 4 : capacity_ * 2));
        }
        elements()[size_] = value;
        ++size_;
        return {};
    }

    void set(uint64_t index, T value) noexcept {
        if (index < size_) elements()[index] = value;
    }

    // ── Bulk fill (W1, Memoria) ──────────────────────────────────────
    // The elements, contiguous: [data(), data() + size()). nullptr while capacity is 0.
    T*       data()       noexcept { return elements(); }
    const T* data() const noexcept { return elements(); }

    // Capacity at least `cap` (one allocation, exactly `cap` when it grows); the size stays.
    [[nodiscard]] logos::expected<void> reserve(uint64_t cap, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));   // a borrowed chunk is never written
        if (cap > capacity_) { LOGOS_TRY_VOID(grow(arena, cap, size_)); }
        return {};
    }

    // Appends `n` elements copied from `src` (one memcpy; grows once, to the larger of
    // twice the capacity and the new size). `src` must not point into this array.
    [[nodiscard]] logos::expected<void> append(const T* src, uint64_t n, Arena& arena) noexcept {
        LOGOS_TRY(T* dst, extend_uninit(n, arena));
        if (n) std::memcpy(dst, src, n * sizeof(T));
        return {};
    }

    // Grows the size by `n` and returns the first of the `n` new elements, NOT initialised:
    // the caller writes all `n` before anything reads the arena (the image check, a codec,
    // compactify, a reader), so the image stays a function of the value (W2). The spare
    // capacity past the new size is zeroed.
    [[nodiscard]] logos::expected<T*> extend_uninit(uint64_t n, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));   // a borrowed chunk is never written
        if (n > capacity_ - size_) {
            const uint64_t want = size_ + n;
            LOGOS_TRY_VOID(grow(arena, want > capacity_ * 2 ? want : capacity_ * 2, want));
        }
        T* p = elements() + size_;
        size_ += n;
        return p;
    }

    // An array of exactly `n` elements copied from `src`: capacity n (1 when n is 0, as
    // clone has it), one allocation, no zeroing.
    [[nodiscard]] static logos::expected<TypedArray*>
    create_from(Arena& arena, const T* src, uint64_t n) noexcept {
        LOGOS_TRY(auto* arr, create(arena, n ? 0 : 1));
        LOGOS_TRY_VOID(arr->append(src, n, arena));
        return arr;
    }

    // Concrete Writ wire code per T (ArrayU8..ArrayF64 = 2101..2110).
    static constexpr uint64_t type_code_for() noexcept {
        if constexpr (std::is_same_v<T, uint8_t>)  return tc::ARRAY_U8;
        if constexpr (std::is_same_v<T, uint16_t>) return tc::ARRAY_U16;
        if constexpr (std::is_same_v<T, uint32_t>) return tc::ARRAY_U32;
        if constexpr (std::is_same_v<T, uint64_t>) return tc::ARRAY_U64;
        if constexpr (std::is_same_v<T, int8_t>)   return tc::ARRAY_I8;
        if constexpr (std::is_same_v<T, int16_t>)  return tc::ARRAY_I16;
        if constexpr (std::is_same_v<T, int32_t>)  return tc::ARRAY_I32;
        if constexpr (std::is_same_v<T, int64_t>)  return tc::ARRAY_I64;
        if constexpr (std::is_same_v<T, float>)    return tc::ARRAY_F32;
        if constexpr (std::is_same_v<T, double>)   return tc::ARRAY_F64;
        return 0; // unregistered; caller supplies extrinsic code
    }

    [[nodiscard]] static logos::expected<TypedArray*>
    create(Arena& arena, uint64_t initial_capacity = 4) noexcept {
        TypeTag tag(type_code_for());
        LOGOS_TRY(auto* mem, arena.allocate(sizeof(TypedArray), alignof(TypedArray), tag));
        auto* arr = new (mem) TypedArray();
        if (initial_capacity > 0) {
            LOGOS_TRY_VOID(arr->grow(arena, initial_capacity));
        }
        return arr;
    }

private:
    uint64_t       size_     = 0;
    uint64_t       capacity_ = 0;
    RelativePtr<T> data_;

    T* elements() const noexcept { return data_.get(); }

    // A buffer of `new_cap`: the live elements copied, [size_, zero_from) left for the
    // caller (extend_uninit), [zero_from, new_cap) zeroed. Each byte is written once (W2:
    // the arena does not zero what this overwrites).
    logos::expected<void> grow(Arena& arena, uint64_t new_cap, uint64_t zero_from = 0) noexcept {
        LOGOS_TRY(auto* mem, arena.allocate_raw_uninit(new_cap * sizeof(T), alignof(T)));
        auto* new_elems = static_cast<T*>(mem);
        // Plain T elements are position-independent → straight memcpy is correct.
        if (size_ > 0 && data_.is_not_null())
            std::memcpy(new_elems, elements(), size_ * sizeof(T));
        const uint64_t z = zero_from > size_ ? zero_from : size_;
        if (new_cap > z) std::memset(new_elems + z, 0, (new_cap - z) * sizeof(T));
        data_ = new_elems;
        capacity_ = new_cap;
        return {};
    }
};

// size_(8) + capacity_(8) + data_(8, self-relative i64) = 24 (matches WArray<T>)
static_assert(sizeof(TypedArray<int8_t>)  == 24);
static_assert(sizeof(TypedArray<double>)  == 24);

using ArrayI8  = TypedArray<int8_t>;
using ArrayU8  = TypedArray<uint8_t>;
using ArrayI16 = TypedArray<int16_t>;
using ArrayU16 = TypedArray<uint16_t>;
using ArrayI32 = TypedArray<int32_t>;
using ArrayU32 = TypedArray<uint32_t>;
using ArrayI64 = TypedArray<int64_t>;
using ArrayU64 = TypedArray<uint64_t>;
using ArrayF32 = TypedArray<float>;
using ArrayF64 = TypedArray<double>;

} // namespace logos::writ
