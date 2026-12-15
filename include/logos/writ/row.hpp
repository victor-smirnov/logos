// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

#include <logos/writ/arena.hpp>
#include <logos/writ/any_val.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/core/expected.hpp>

namespace logos::writ {

// Row — a fixed-schema table row (Writ/Logos WRow, code 97, ADR 0027 D3), the same
// bytes on both sides (ADR 0062 R5):
//   atom 0       : bits 0..47 presence of columns 0..47 | bits 48..63 the span
//   atoms 1..M-1 : presence of 64 columns each
//   AnyVal[]     : the present columns' values, compacted in column order
// The span is the highest present column + 1 (0 when empty); M derives from it.
// A present null is not an absent column. Column i's slot is the popcount of every
// presence bit below i.
struct Row {
    static constexpr int64_t ATOM0_BITS = 48;
    static constexpr int64_t MAX_SPAN   = 65535;

    static int64_t atoms_for_span(int64_t span) noexcept {
        return span <= ATOM0_BITS ? 1 : 1 + ((span - ATOM0_BITS) + 63) / 64;
    }
    static int64_t atom_of(int64_t col) noexcept { return col < ATOM0_BITS ? 0 : 1 + (col - ATOM0_BITS) / 64; }
    static uint64_t bit_of(int64_t col) noexcept {
        return uint64_t(1) << (col < ATOM0_BITS ? col : (col - ATOM0_BITS) % 64);
    }

    const uint64_t* atom_words() const noexcept { return reinterpret_cast<const uint64_t*>(this); }
    int64_t span()  const noexcept { return static_cast<int64_t>((atom_words()[0] >> 48) & 0xFFFF); }
    int64_t atoms() const noexcept { return atoms_for_span(span()); }
    uint64_t bits(int64_t k) const noexcept { return k == 0 ? atom_words()[0] & 0x0000FFFFFFFFFFFFull : atom_words()[k]; }
    int64_t count() const noexcept {
        int64_t n = 0;
        for (int64_t k = 0; k < atoms(); ++k) n += std::popcount(bits(k));
        return n;
    }
    bool contains(int64_t col) const noexcept {
        return col >= 0 && col < span() && (bits(atom_of(col)) & bit_of(col)) != 0;
    }
    int64_t slot_of(int64_t col) const noexcept {
        const int64_t a = atom_of(col);
        int64_t n = 0;
        for (int64_t k = 0; k < a; ++k) n += std::popcount(bits(k));
        return n + std::popcount(bits(a) & (bit_of(col) - 1));
    }
    AnyVal* slots() noexcept {
        return reinterpret_cast<AnyVal*>(const_cast<uint64_t*>(atom_words()) + atoms());
    }
    const AnyVal* slots() const noexcept { return reinterpret_cast<const AnyVal*>(atom_words() + atoms()); }
    // The value at `col`; null when absent.
    AnyVal get(int64_t col) const noexcept { return contains(col) ? slots()[slot_of(col)] : AnyVal::null(); }

    // A row with the presence atoms `atom_words` (m of them, atom 0 carrying the
    // span) and every value slot null; the caller fills slots()[0 .. count()).
    [[nodiscard]] static logos::expected<Row*>
    create(Arena& arena, const uint64_t* atom_words, int64_t m) noexcept {
        int64_t n = 0;
        for (int64_t k = 0; k < m; ++k)
            n += std::popcount(k == 0 ? atom_words[0] & 0x0000FFFFFFFFFFFFull : atom_words[k]);
        LOGOS_TRY(auto* mem, arena.allocate(static_cast<size_t>(8 * (m + n)), 8, TypeTag{tc::ROW}));
        std::memcpy(mem, atom_words, static_cast<size_t>(8 * m));
        return static_cast<Row*>(mem);   // value slots: zeroed by allocate = null
    }
};

} // namespace logos::writ
