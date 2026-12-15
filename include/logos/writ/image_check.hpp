// Logos project — https://github.com/victor-smirnov/logos
//
// Structural check of a Writ document image (ADR 0062 R7f, Hermes
// HermesCtr::check / CheckStructureState): the bytes may come from anywhere (a
// received message, R7d from_buffer; a file), so every read is bounds-checked
// before it is made. Checked: the image is whole words; every Ref lands inside the
// image past its type tag, 8-aligned unless it is a string; each object's body and out-of-line buffer
// lie inside; size <= capacity; map keys are strings; parameter names are strings;
// Pod codes are known; nesting stays within 4096 (shared objects and cycles are
// legal and checked once). A type code no layout here knows (a user datatype) goes
// to the hook; with no hook it is opaque and legal, as writ_check has it.
// Writ/Logos mem.writ.image_check gives the same fault for the same bytes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace logos::writ {

class WritCtr;

// Where and why: `path` from the root `$` (`[i]` array element, `.key` map value,
// `<k>` tiny-map field, `(c)` row column, `{i}` typed-map value, `.type` / `.params`
// / `.init` typed-value fields, `.name` / `.value` parameter fields).
struct CheckFault {
    std::string path;
    std::string what;
    bool operator==(const CheckFault&) const = default;
};

// A user datatype's check: `obj` its first byte, `avail` the image bytes from
// `obj` on. Return a reason to refuse it, or nullptr to accept.
using TypeCheckHook = const char* (*)(void* ctx, uint64_t type_code, const uint8_t* obj, size_t avail);

struct ImageCheckOpts {
    TypeCheckHook hook = nullptr;
    void*         hook_ctx = nullptr;
};

[[nodiscard]] std::optional<CheckFault> check_image(std::span<const uint8_t> image,
                                                    const ImageCheckOpts& opts = {}) noexcept;

// A single-chunk document's image (from_bytes / over_bytes / from_buffer / compactify);
// a document in more than one chunk is refused as "not a single image".
[[nodiscard]] std::optional<CheckFault> check_image(const WritCtr& doc, const ImageCheckOpts& opts = {}) noexcept;

} // namespace logos::writ
