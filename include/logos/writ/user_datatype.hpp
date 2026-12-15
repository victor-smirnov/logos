// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R11g: user datatypes — value types a client (Memoria/C++) defines and
// Writ/C++ does not lay out, e.g. Memoria's UID256 (fixed size) or PostgreSQL numeric
// (variable size). A client registers each at start-up; then the engine's operations
// run on it: stringify writes `@<name> = "<to_text>"`, clone/compactify and the binary
// codec copy its bytes, check_image checks its bounds then `check`, equal/hash/order
// use `compare` / `hash` or its bytes. A type nobody registered stays unknown:
// stringify refuses it (try_stringify's error; stringify stops) and compactify errors,
// as Writ/Logos does for every type it does not lay out.
//
// A FIXED type (size 1..4096): the object is the value's bytes. A VARIABLE type (size
// 0): the object is { len : u32, 0 : u32 } then len bytes — Writ keeps each value's
// length, so check_image bounds a value before any client code reads it. Every
// callback gets the value's bytes and their length.
#pragma once

#include <logos/writ/any_val.hpp>
#include <logos/writ/arena.hpp>
#include <logos/core/expected.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <expected>
#include <string>

namespace logos::writ {

// User datatype codes start here; every code below is Writ's own.
inline constexpr uint64_t USER_DATATYPE_CODE_BASE = uint64_t(1) << 32;
// Codes take at most 7 bytes in a type tag.
inline constexpr uint64_t USER_DATATYPE_CODE_LIMIT = uint64_t(1) << 56;

struct UserDatatype {
    uint64_t    code  = 0;
    const char* name  = nullptr;   // static storage; written after '@'
    uint32_t    size  = 0;         // a fixed type's bytes, 1..4096; 0 = variable size
    // The value's text, written as a string after `@<name> = `.
    void (*to_text)(const uint8_t* value, uint32_t len, std::string& out) = nullptr;
    // A reason to refuse the value's bytes, or nullptr to accept them. Optional.
    const char* (*check)(const uint8_t* value, uint32_t len) = nullptr;
    // <0, 0 or >0. Optional: without it values order by their bytes (then length).
    // Equality is compare == 0 when given (a value equality: 1.0 == 1.00), else bytes.
    int (*compare)(const uint8_t* a, uint32_t alen, const uint8_t* b, uint32_t blen) = nullptr;
    // Optional: without it a value hashes by its bytes. Give it with a `compare` whose
    // equal values differ in bytes: compare == 0 must imply the same hash.
    uint64_t (*hash)(const uint8_t* value, uint32_t len) = nullptr;
};

// A variable value's header (u32 length, u32 zero) in front of its bytes.
inline constexpr uint32_t USER_VALUE_HEADER = 8;
// The longest variable value.
inline constexpr uint32_t USER_VALUE_MAX = uint32_t(1) << 31;

// A registered type's value bytes in the object at `obj`.
struct UserValue { const uint8_t* data; uint32_t len; };
inline UserValue user_value_of(const UserDatatype& dt, const uint8_t* obj) noexcept {
    if (dt.size) return {obj, dt.size};
    uint32_t len; std::memcpy(&len, obj, 4);
    return {obj + USER_VALUE_HEADER, len};
}
// The object's byte length: the value, for a variable type its header too.
inline size_t user_object_size(const UserDatatype& dt, const uint8_t* obj) noexcept {
    return dt.size ? dt.size : USER_VALUE_HEADER + size_t(user_value_of(dt, obj).len);
}

// Refused: a code outside [USER_DATATYPE_CODE_BASE, USER_DATATYPE_CODE_LIMIT), a
// code registered before, no name or to_text, a size above 4096.
// Thread-safe; meant for start-up, before documents carry the type.
[[nodiscard]] std::expected<void, std::string> register_user_datatype(const UserDatatype& dt) noexcept;

// The registered type with `code`, or nullptr.
[[nodiscard]] const UserDatatype* find_user_datatype(uint64_t code) noexcept;

// A value of the registered type `code` in `arena`, its bytes copied from `bytes`
// (dt.size of them). ErrCode::unknown_type when `code` is not registered; a variable
// type needs the length (invalid_value).
[[nodiscard]] logos::expected<AnyVal> new_user_value(Arena& arena, uint64_t code, const void* bytes) noexcept;
// The same with the value's length: a variable type's any length up to USER_VALUE_MAX,
// a fixed type's exactly its size (else ErrCode::invalid_value).
[[nodiscard]] logos::expected<AnyVal> new_user_value(Arena& arena, uint64_t code, const void* bytes,
                                                     uint32_t len) noexcept;

// The value bytes of a registered user datatype's value; nullopt for anything else.
[[nodiscard]] std::optional<UserValue> user_value(AnyVal v) noexcept;

} // namespace logos::writ
