// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstdint>
#include <functional>
#include <format> // NOLINT — needed for std::formatter specialization below

namespace logos::writ {

// ---------------------------------------------------------------------------
// Writ scalar error codes (range 0x0001'0000 … 0x0001'FFFF).
// ---------------------------------------------------------------------------
enum class ErrCode : uint64_t {
    parse_error    = 0x0001'0001,  // text parser or path parser failure
    template_error = 0x0001'0002,  // template parse / render failure
    out_of_memory  = 0x0001'0003,  // arena allocation failed (OOM)
    field_dropped  = 0x0001'0004,  // TinyObjectMap::put could not store the field
                                   // (key past the bitmap, or map at capacity).
                                   // Previously reported as SUCCESS.
    unencodable    = 0x0001'0005,  // binary_encode: a kind the binary format has no
                                   // body for, or nesting past the depth bound
    bad_image      = 0x0001'0006,  // a document image shorter than its header, or
                                   // not 8-aligned (WritCtr::from_buffer)
    too_deep       = 0x0001'0007,  // a copy nested past DeepCopyState::kCopyMaxDepth,
                                   // or an object it could not copy
    unknown_type   = 0x0001'0008,  // a user datatype code nobody registered
                                   // (user_datatype.hpp, ADR 0062 R11g)
    read_only      = 0x0001'0009,  // a write into a BORROWED chunk's object (Arena::over_bytes,
                                   // WritCtr::over_bytes / from_buffer): bytes another owner holds
    duplicate_key  = 0x0001'000A,  // OrderedMap::build(AS_GIVEN): a key twice
    invalid_value  = 0x0001'000B,  // new_user_value: a length its type does not take
};

// Feature probe: a mutator refuses to write an object in a borrowed chunk (ErrCode::read_only;
// a void mutator terminates), and Arena::is_borrowed(const void*) answers the question.
#define LOGOS_WRIT_BORROWED_READ_ONLY 1

// Feature probe: the ORDERED map kind (OrderedMap, tc::ORDMAP; ordered_map.hpp): stored order
// is the meaning (BSON field order, jsonb's canonical order under SORTED_PG).
#define LOGOS_WRIT_ORDERED_MAP 1

// Feature probe: user datatypes of VARIABLE size (UserDatatype::size 0; each value's length
// kept by Writ) and every callback taking the value's length; the optional `hash`; equality
// by `compare` when given (user_datatype.hpp).
#define LOGOS_WRIT_VARIABLE_USER_DATATYPES 1

// Strong offset type — kept for SERIALIZATION (a compacted single-segment blob is
// a rigid relocatable block addressed by within-blob offsets). The LIVE form of a
// reference is NOT this: it is a self-relative RelativePtr<T> (see relative_ptr.hpp),
// which needs no base. Default storage: uint32_t (max single-segment blob 4 GB).
class arena_offset_t {
public:
    using value_type = uint32_t;

    constexpr arena_offset_t() noexcept : value_(0) {}
    constexpr explicit arena_offset_t(value_type v) noexcept : value_(v) {}

    constexpr value_type value() const noexcept { return value_; }
    constexpr explicit operator value_type() const noexcept { return value_; }

    constexpr auto operator<=>(const arena_offset_t&) const noexcept = default;
    constexpr bool operator==(const arena_offset_t&) const noexcept = default;

private:
    value_type value_;
};

static_assert(sizeof(arena_offset_t) == sizeof(uint32_t));

// Sentinel for null offsets (offset 0 is never a user allocation in a segment).
inline constexpr arena_offset_t NULL_OFFSET{0};

} // namespace logos::writ

// Allow use as hash key.
template <>
struct std::hash<logos::writ::arena_offset_t> {
    size_t operator()(logos::writ::arena_offset_t o) const noexcept {
        return std::hash<uint32_t>{}(o.value());
    }
};

// Allow use with std::format / std::println.
template <>
struct std::formatter<logos::writ::arena_offset_t> : std::formatter<uint32_t> {
    auto format(logos::writ::arena_offset_t o, auto& ctx) const {
        return std::formatter<uint32_t>::format(o.value(), ctx);
    }
};
