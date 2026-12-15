// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R11g: user datatypes — fixed-size, trivially copyable value types a
// client (Memoria/C++) defines and Writ/C++ does not lay out, e.g. Memoria's UID256.
// A client registers each at start-up; then the engine's operations run on it:
// stringify writes `@<name> = "<to_text>"`, clone/compactify and the binary codec
// copy its bytes, check_image checks its bounds then `check`, equal/hash/order use
// its bytes (or `compare`). A type nobody registered stays unknown: stringify
// refuses it (try_stringify's error; stringify stops) and compactify errors, as
// Writ/Logos does for every type it does not lay out.
#pragma once

#include <logos/writ/any_val.hpp>
#include <logos/writ/arena.hpp>
#include <logos/core/expected.hpp>

#include <cstddef>
#include <cstdint>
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
    uint32_t    size  = 0;         // the value's bytes, 1..4096; 8-aligned, as every
                                   // object a Ref reaches
    // The value's text, written as a string after `@<name> = `.
    void (*to_text)(const uint8_t* value, std::string& out) = nullptr;
    // A reason to refuse the value's bytes, or nullptr to accept them. Optional.
    const char* (*check)(const uint8_t* value) = nullptr;
    // <0, 0 or >0. Optional: without it values order by their bytes.
    int (*compare)(const uint8_t* a, const uint8_t* b) = nullptr;
};

// Refused: a code outside [USER_DATATYPE_CODE_BASE, USER_DATATYPE_CODE_LIMIT), a
// code registered before, no name or to_text, a size out of range.
// Thread-safe; meant for start-up, before documents carry the type.
[[nodiscard]] std::expected<void, std::string> register_user_datatype(const UserDatatype& dt) noexcept;

// The registered type with `code`, or nullptr.
[[nodiscard]] const UserDatatype* find_user_datatype(uint64_t code) noexcept;

// A value of the registered type `code` in `arena`, its bytes copied from `bytes`
// (dt.size of them). ErrCode::unknown_type when `code` is not registered.
[[nodiscard]] logos::expected<AnyVal> new_user_value(Arena& arena, uint64_t code, const void* bytes) noexcept;

} // namespace logos::writ
