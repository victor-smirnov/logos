// Logos project — https://github.com/victor-smirnov/logos

#pragma once

// ValueView — a Writ value given as "type code + raw body", with NO tag in front of
// the body (Memoria L2,; docs/sql-tables-design.md T4/T5 in Memoria).
//
// An arena object carries its type tag in the word before its body (TypeTag), and an
// AnyVal Ref reads the code from there. A dense table row does not: the column's code
// lives in the table's metadata, a primitive fills its whole 8-byte slot, and a
// variable-length value lies in the row's extension block as the BODY of its Writ type
// (an ArenaString, a TypedArray<T>). ValueView names such a value without copying it
// into an arena: the code comes from outside, the body is read in place. It is the
// C++ twin of Logos's `DView<'a>` {obj, len, tag, meta}.
//
// NON-OWNING: the body must stay valid while the view is read. ValueHold<H> is the
// owning form: the same view plus a holder H the caller supplies (a leaf pin, a
// MemHolder ref, a shared_ptr), moved in and destroyed with the hold.
//
// THE CODES ValueView READS, the body each expects, and META:
//   tc::I64 / tc::U64 / tc::F64   8 bytes, little-endian, unaligned     meta 0
//   tc::F32                       4 bytes                                meta 0
//   tc::WA_BOOL                   1 byte, 0 = false, else true           meta 0
//   tc::WT_I8 / WT_U8             1 byte                                 meta 0
//   tc::WT_I16 / WT_U16           2 bytes                                meta 0
//   tc::WT_I24 / WT_U24           3 bytes (sign-extended for I24)        meta 0
//   tc::WA_I56                    8 bytes, an int64 (the full slot)      meta 0
//   tc::STRING                    an ArenaString (varint length, bytes)  meta 0
//   tc::ARRAY_U8 .. ARRAY_F64     a TypedArray<T> header (24 bytes:
//                                 size, capacity, self-relative data)  meta 0
// META is the per-value parameter word a code may need beside its body (Logos
// DView's `meta`: e.g. a Decimal column's {precision, scale}); every code above takes
// 0, and a reader ignores it. A code outside this list reads as nothing (each checked
// accessor answers nullopt), never as its bytes reinterpreted.
//
// The readers mirror Object's (view.hpp): kind_code / is_ref_of free overloads, and
// is_* / as_* / try_* members answering std::optional, nullopt for another kind.

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include <logos/writ/any_val.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/type_tag.hpp>
#include <logos/writ/typed_array.hpp>

namespace logos::writ {

// The typed-array code of an element type (ARRAY_U8 .. ARRAY_F64), 0 for none.
template <typename T>
constexpr uint64_t typed_array_code() noexcept {
    if constexpr (std::is_same_v<T, uint8_t>)  return tc::ARRAY_U8;
    else if constexpr (std::is_same_v<T, uint16_t>) return tc::ARRAY_U16;
    else if constexpr (std::is_same_v<T, uint32_t>) return tc::ARRAY_U32;
    else if constexpr (std::is_same_v<T, uint64_t>) return tc::ARRAY_U64;
    else if constexpr (std::is_same_v<T, int8_t>)   return tc::ARRAY_I8;
    else if constexpr (std::is_same_v<T, int16_t>)  return tc::ARRAY_I16;
    else if constexpr (std::is_same_v<T, int32_t>)  return tc::ARRAY_I32;
    else if constexpr (std::is_same_v<T, int64_t>)  return tc::ARRAY_I64;
    else if constexpr (std::is_same_v<T, float>)    return tc::ARRAY_F32;
    else if constexpr (std::is_same_v<T, double>)   return tc::ARRAY_F64;
    else return 0;
}

class ValueView {
public:
    ValueView() noexcept = default;
    ValueView(uint64_t code, const void* body, uint64_t meta = 0) noexcept
        : code_(body ? code : 0), meta_(body ? meta : 0), body_(body) {}

    // A tagged arena object as a ValueView (its tag's code, its body): the same value
    // the AnyVal path reads, for a Ref. A Pod or null AnyVal has no body: a null view.
    static ValueView of_ref(AnyVal av) noexcept {
        if (!av.is_ref()) return {};
        const uint8_t* b = av.resolve();
        return ValueView(TypeTag::read_before(b).type_code(), b, 0);
    }

    bool        is_null() const noexcept { return body_ == nullptr; }
    uint64_t    code()    const noexcept { return code_; }
    uint64_t    meta()    const noexcept { return meta_; }
    const void* body()    const noexcept { return body_; }

    bool is_bool() const noexcept { return code_ == tc::WA_BOOL; }
    bool is_int() const noexcept {
        return code_ == tc::I64 || code_ == tc::U64 || code_ == tc::WA_I56 ||
               (code_ >= tc::WT_I8 && code_ <= tc::WT_U24);
    }
    bool is_float()  const noexcept { return code_ == tc::F32 || code_ == tc::F64; }
    bool is_number() const noexcept { return is_int() || is_float(); }
    bool is_string() const noexcept { return code_ == tc::STRING; }
    bool is_typed_array() const noexcept { return code_ >= tc::ARRAY_U8 && code_ <= tc::ARRAY_F64; }

    std::optional<bool> as_bool() const noexcept {
        if (!is_bool()) return std::nullopt;
        return bytes()[0] != 0;
    }
    // serde_json as_i64 / as_u64 (as Object's): an integer that fits; nullopt for another
    // kind or a value out of range.
    std::optional<int64_t> as_i64() const noexcept {
        if (!is_int()) return std::nullopt;
        if (code_ == tc::U64) { const uint64_t w = load(8); if (w > uint64_t(INT64_MAX)) return std::nullopt; return int64_t(w); }
        return signed_value();
    }
    std::optional<uint64_t> as_u64() const noexcept {
        if (!is_int()) return std::nullopt;
        if (code_ == tc::U64) return load(8);
        const int64_t v = signed_value();
        if (v < 0) return std::nullopt;
        return uint64_t(v);
    }
    // Any number as f64 (an integer converts; f32 widens).
    std::optional<double> as_f64() const noexcept {
        if (code_ == tc::F64) { double d; std::memcpy(&d, body_, 8); return d; }
        if (code_ == tc::F32) { float f; std::memcpy(&f, body_, 4); return double(f); }
        if (auto i = as_i64()) return double(*i);
        if (auto u = as_u64()) return double(*u);
        return std::nullopt;
    }
    std::optional<float> as_f32() const noexcept {
        if (code_ != tc::F32) return std::nullopt;
        float f; std::memcpy(&f, body_, 4); return f;
    }
    std::optional<std::string_view> as_str() const noexcept {
        if (!is_string()) return std::nullopt;
        return reinterpret_cast<const ArenaString*>(body_)->view();
    }
    // A typed array's elements, in place; nullopt unless the code is T's array code.
    template <typename T>
    std::optional<std::span<const T>> as_typed_array() const noexcept {
        if (typed_array_code<T>() == 0 || code_ != typed_array_code<T>()) return std::nullopt;
        const auto* a = reinterpret_cast<const TypedArray<T>*>(body_);
        if (a->size() == 0) return std::span<const T>{};
        return std::span<const T>(a->data(), a->size());
    }
    // The element count of a typed array, the byte length of a string; 0 otherwise.
    uint64_t size() const noexcept {
        if (is_string()) return reinterpret_cast<const ArenaString*>(body_)->length();
        if (is_typed_array()) return reinterpret_cast<const TypedArray<uint8_t>*>(body_)->size();   // header: size first
        return 0;
    }

private:
    const uint8_t* bytes() const noexcept { return static_cast<const uint8_t*>(body_); }
    // `n` little-endian bytes, unaligned.
    uint64_t load(unsigned n) const noexcept {
        uint64_t w = 0;
        for (unsigned i = 0; i < n; ++i) w |= uint64_t(bytes()[i]) << (8 * i);
        return w;
    }
    static int64_t sext(uint64_t w, unsigned bits) noexcept {
        const unsigned sh = 64 - bits;
        return int64_t(w << sh) >> sh;
    }
    // An integer code's value as int64 (U64 is handled by the callers).
    int64_t signed_value() const noexcept {
        switch (code_) {
            case tc::I64: case tc::WA_I56: return int64_t(load(8));
            case tc::WT_I8:  return sext(load(1), 8);
            case tc::WT_U8:  return int64_t(load(1));
            case tc::WT_I16: return sext(load(2), 16);
            case tc::WT_U16: return int64_t(load(2));
            case tc::WT_I24: return sext(load(3), 24);
            case tc::WT_U24: return int64_t(load(3));
            default:         return 0;
        }
    }

    uint64_t    code_ = 0;
    uint64_t    meta_ = 0;
    const void* body_ = nullptr;
};

// The free readers view.hpp has for AnyVal, for a ValueView: its code (0 for null), and
// whether it is a value of `code`.
inline uint64_t kind_code(const ValueView& v) noexcept { return v.code(); }
inline bool is_ref_of(const ValueView& v, uint64_t code) noexcept { return !v.is_null() && v.code() == code; }

// ValueHold<H> — a ValueView plus the holder that keeps its body alive. H is any movable
// type (Memoria's leaf pin, a MemHolder ref, a shared_ptr); it is moved in, owned by the
// hold, and destroyed with it. The readers are the view's.
template <typename H>
class ValueHold {
    static_assert(std::is_move_constructible_v<H>, "ValueHold<H>: H must be movable");
public:
    ValueHold(ValueView v, H holder) noexcept(std::is_nothrow_move_constructible_v<H>)
        : view_(v), holder_(std::move(holder)) {}

    const ValueView& view()   const noexcept { return view_; }
    const H&         holder() const noexcept { return holder_; }
    H&               holder()       noexcept { return holder_; }
    const ValueView* operator->() const noexcept { return &view_; }
    const ValueView& operator*()  const noexcept { return view_; }

private:
    ValueView view_;
    H         holder_;
};

template <typename H>
inline uint64_t kind_code(const ValueHold<H>& v) noexcept { return kind_code(v.view()); }
template <typename H>
inline bool is_ref_of(const ValueHold<H>& v, uint64_t code) noexcept { return is_ref_of(v.view(), code); }

} // namespace logos::writ
