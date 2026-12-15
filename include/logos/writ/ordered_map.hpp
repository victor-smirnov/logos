// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <logos/writ/arena.hpp>
#include <logos/writ/relative_ptr.hpp>
#include <logos/writ/any_val.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/object_map.hpp>   // MapEntry
#include <logos/writ/type_codes.hpp>
#include <logos/core/expected.hpp>

namespace logos::writ {

// OrderedMap — string keys → AnyVal values whose STORED ORDER is the meaning (a BSON
// document's field order; a PostgreSQL jsonb object's canonical order). BYTE-IDENTICAL
// to the Logos WOrdMap (stdlib/lang/writ/ordmap.logos):
//   { count : i64, cap : i64, data : self-relative ptr to MapEntry[], flags : u64 }   (32 bytes)
// The entries are [0, count) in stored order, no holes; keys are interned ArenaStrings.
//
// SORTED_PG: keys strictly increasing by (byte length, then bytes) — jsonb's order.
// Lookup is a binary search then, a linear scan otherwise. The flag survives put and
// remove (a new key goes to its sorted position).
//
// Laws: iteration order is stored order; put of an existing key replaces the value in
// place; remove keeps the others' order; absent is not a present null (has / find).
class OrderedMap {
public:
    static constexpr uint64_t SORTED_PG = 1;

    enum class Build : uint8_t {
        AS_GIVEN,       // the given order; a key twice is ErrCode::duplicate_key
        PG_CANONICAL,   // sorted by (length, bytes); a key twice: the last wins; SORTED_PG
    };

    uint64_t size()     const noexcept { return static_cast<uint64_t>(count_); }
    uint64_t capacity() const noexcept { return static_cast<uint64_t>(cap_); }
    bool     empty()    const noexcept { return count_ == 0; }
    uint64_t flags()    const noexcept { return flags_; }
    bool     sorted_pg() const noexcept { return (flags_ & SORTED_PG) != 0; }

    // jsonb's key order: the shorter key first, then bytewise.
    static bool pg_less(std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) return a.size() < b.size();
        return std::memcmp(a.data(), b.data(), a.size()) < 0;
    }

    // The entry's position, or size() when absent.
    uint64_t find(std::string_view key) const noexcept {
        const MapEntry* e = entries();
        if (sorted_pg()) {
            uint64_t lo = 0, hi = size();
            while (lo < hi) {
                const uint64_t mid = lo + (hi - lo) / 2;
                const std::string_view k = key_view(e[mid].key);
                if (k == key) return mid;
                if (pg_less(k, key)) lo = mid + 1; else hi = mid;
            }
            return size();
        }
        for (uint64_t i = 0; i < size(); ++i) if (key_view(e[i].key) == key) return i;
        return size();
    }
    bool has(std::string_view key) const noexcept { return find(key) < size(); }
    // The value, or null when absent (a present null reads null too: ask has()).
    AnyVal get(std::string_view key) const noexcept {
        const uint64_t i = find(key);
        return i < size() ? entries()[i].val : AnyVal{};
    }

    std::string_view key_at(uint64_t i) const noexcept { return key_view(entries()[i].key); }
    AnyVal           val_at(uint64_t i) const noexcept { return entries()[i].val; }

    // Every entry as fn(std::string_view key, AnyVal val), in stored order.
    template <typename F>
    void for_each(F&& fn) const {
        const MapEntry* e = entries();
        for (int64_t i = 0; i < count_; ++i) fn(key_view(e[i].key), e[i].val);
    }

    // Insert or update: an existing key's value is replaced in place; a new key is
    // appended, or inserted at its sorted position under SORTED_PG.
    [[nodiscard]] logos::expected<void> put(std::string_view key, AnyVal value, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));
        uint64_t pos = size();
        if (sorted_pg()) {
            uint64_t lo = 0, hi = size();
            while (lo < hi) {
                const uint64_t mid = lo + (hi - lo) / 2;
                const std::string_view k = key_view(entries()[mid].key);
                if (k == key) { entries()[mid].val = value; return {}; }
                if (pg_less(k, key)) lo = mid + 1; else hi = mid;
            }
            pos = lo;
        } else if (const uint64_t i = find(key); i < size()) {
            entries()[i].val = value;
            return {};
        }
        if (count_ == cap_) { LOGOS_TRY_VOID(grow(arena, cap_ == 0 ? 4 : uint64_t(cap_) * 2)); }
        LOGOS_TRY(auto* ks, ArenaString::create(arena, key));
        MapEntry* e = entries();
        for (uint64_t i = size(); i > pos; --i) e[i] = e[i - 1];   // shift (assignment re-anchors)
        e[pos].key.set_ref(ks);
        e[pos].val = value;
        ++count_;
        return {};
    }

    // Removes `key`, keeping the others' order: true when it was present.
    [[nodiscard]] logos::expected<bool> remove(std::string_view key, Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));
        const uint64_t pos = find(key);
        if (pos >= size()) return false;
        MapEntry* e = entries();
        for (uint64_t i = pos; i + 1 < size(); ++i) e[i] = e[i + 1];   // shift left (re-anchors)
        e[size() - 1].key.set_null();
        e[size() - 1].val.set_null();
        --count_;
        return true;
    }

    // Sets SORTED_PG when the stored keys are already in jsonb's order: false (and no flag)
    // otherwise. The order itself is never changed.
    [[nodiscard]] logos::expected<bool> adopt_sorted_pg(Arena& arena) noexcept {
        if (arena.is_borrowed(this)) [[unlikely]] return std::unexpected(logos::err(ErrCode::read_only));
        for (uint64_t i = 1; i < size(); ++i) if (!pg_less(key_at(i - 1), key_at(i))) return false;
        flags_ |= SORTED_PG;
        return true;
    }

    [[nodiscard]] static logos::expected<OrderedMap*>
    create(Arena& arena, uint64_t initial_capacity = 4, uint64_t flags = 0) noexcept {
        LOGOS_TRY(auto* mem, arena.allocate(sizeof(OrderedMap), alignof(OrderedMap), TypeTag(tc::ORDMAP)));
        auto* m = new (mem) OrderedMap();
        m->flags_ = flags & SORTED_PG;
        if (initial_capacity > 0) { LOGOS_TRY_VOID(m->grow(arena, initial_capacity)); }
        return m;
    }

    // A map built from (key, value) pairs (see Build). PG_CANONICAL is idempotent and
    // insensitive to the input's order: the same pairs, last duplicates winning, give a
    // byte-identical map.
    [[nodiscard]] static logos::expected<OrderedMap*>
    build(Arena& arena, std::span<const std::pair<std::string_view, AnyVal>> pairs, Build mode) noexcept {
        std::vector<uint64_t> order(pairs.size());
        for (uint64_t i = 0; i < order.size(); ++i) order[i] = i;
        if (mode == Build::PG_CANONICAL) {
            // Stable by key: equal keys stay in input order, so the LAST of a run wins.
            std::stable_sort(order.begin(), order.end(), [&](uint64_t x, uint64_t y) {
                return pg_less(pairs[x].first, pairs[y].first);
            });
            std::vector<uint64_t> kept;
            kept.reserve(order.size());
            for (uint64_t i = 0; i < order.size(); ++i)
                if (i + 1 == order.size() || pairs[order[i]].first != pairs[order[i + 1]].first) kept.push_back(order[i]);
            order = std::move(kept);
        } else {
            std::vector<std::string_view> ks;
            ks.reserve(pairs.size());
            for (const auto& p : pairs) ks.push_back(p.first);
            std::sort(ks.begin(), ks.end());
            if (std::adjacent_find(ks.begin(), ks.end()) != ks.end())
                return std::unexpected(logos::err(ErrCode::duplicate_key));
        }
        LOGOS_TRY(auto* m, create(arena, order.empty() ? 1 : order.size(),
                                  mode == Build::PG_CANONICAL ? SORTED_PG : 0));
        for (uint64_t i : order) {
            LOGOS_TRY(auto* ks, ArenaString::create(arena, pairs[i].first));
            MapEntry& e = m->entries()[m->count_++];
            e.key.set_ref(ks);
            e.val = pairs[i].second;
        }
        return m;
    }

private:
    int64_t               count_ = 0;
    int64_t               cap_   = 0;
    RelativePtr<MapEntry> data_;
    uint64_t              flags_ = 0;

    MapEntry* entries() const noexcept { return data_.get(); }

    static std::string_view key_view(const AnyVal& k) noexcept {
        return reinterpret_cast<const ArenaString*>(k.resolve())->view();
    }

    logos::expected<void> grow(Arena& arena, uint64_t new_cap) noexcept {
        LOGOS_TRY(auto* mem, arena.allocate_raw(new_cap * sizeof(MapEntry), alignof(MapEntry)));
        auto* nbuf = static_cast<MapEntry*>(mem);
        for (uint64_t i = 0; i < new_cap; ++i) new (&nbuf[i]) MapEntry();
        MapEntry* obuf = entries();
        for (int64_t i = 0; i < count_; ++i) { nbuf[i].key = obuf[i].key; nbuf[i].val = obuf[i].val; }   // re-anchor
        data_ = nbuf;
        cap_  = static_cast<int64_t>(new_cap);
        return {};
    }
};

// count_(8) + cap_(8) + data_(8, self-relative i64) + flags_(8) = 32 (matches WOrdMap)
static_assert(sizeof(OrderedMap) == 32);

} // namespace logos::writ
