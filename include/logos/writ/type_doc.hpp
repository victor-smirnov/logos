// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>
#include <utility>

#include <logos/writ/any_val.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/type_tag.hpp>

namespace logos::writ {

// A view of one type document — the value `<type:T>` lowers to (ADR 0060 D1): a
// schema-107 tiny map. The accessors of Writ/Logos lang.writ.type_doc TypeDoc, key
// for key (ADR 0062 R5):
//   0 kind, 1 uid low 64 / 10 uid high 64, 2 name, 3 size, 4 align (a sized type),
//   5 elems, 6 args (documents), 7 len, 8 fields (each {0 name, 1/2 the type uid}),
//   9 annotations (string-keyed maps), 11 schema (ADR 0065 W6: {0 code, 1 fields}, each field
//   {0 name, 1 key, 2 presence, 3 type name, 4/5 the type uid}).
class TypeDoc {
public:
    static constexpr uint64_t SCHEMA = 107;

    // The document `v` holds, or an empty view (valid() false) for anything else.
    static TypeDoc of(AnyVal v) noexcept {
        if (!v.is_ref() || TypeTag::read_before(v.resolve()).type_code() != tc::TINYMAP) return {};
        auto* m = v.as_ptr<TinyObjectMap>();
        if (m->schema_type_code() != SCHEMA) return {};
        TypeDoc d; d.m_ = m; return d;
    }
    bool valid() const noexcept { return m_ != nullptr; }

    uint32_t kind() const noexcept { return static_cast<uint32_t>(u64(at(0))); }
    // The 128-bit TypeId uid as (low, high).
    std::pair<uint64_t, uint64_t> uid() const noexcept { return {u64(at(1)), u64(at(10))}; }
    std::string_view name() const noexcept { return str(at(2)); }
    bool is_sized() const noexcept { return m_->has_key(3); }
    uint64_t size()  const noexcept { return u64(at(3)); }
    uint64_t align() const noexcept { return u64(at(4)); }
    uint64_t elem_count() const noexcept { return count(5); }
    TypeDoc  elem(uint64_t i) const noexcept { return of(item(5, i)); }
    uint64_t arg_count() const noexcept { return count(6); }
    TypeDoc  arg(uint64_t i) const noexcept { return of(item(6, i)); }
    uint64_t len() const noexcept { return u64(at(7)); }
    bool has_len() const noexcept { return m_->has_key(7); }
    uint64_t field_count() const noexcept { return count(8); }
    std::string_view field_name(uint64_t i) const noexcept { return str(field(i, 0)); }
    std::pair<uint64_t, uint64_t> field_type_uid(uint64_t i) const noexcept { return {u64(field(i, 1)), u64(field(i, 2))}; }
    uint64_t annotation_count() const noexcept { return count(9); }
    AnyVal   annotation(uint64_t i) const noexcept { return item(9, i); }
    // ADR 0065 W6: a schema's declaration (key 11). Presence: 0 required, 1 optional,
    // 2 defaulted, 3 dynamic, 4 retired (Logos SCHEMA_*).
    bool     is_schema() const noexcept { return m_->has_key(11); }
    uint64_t schema_code() const noexcept { return u64(sch(0)); }
    uint64_t schema_field_count() const noexcept {
        AnyVal a = sch(1);
        return tag_of(a) == tc::ARRAY ? a.as_ptr<ObjectArray>()->size() : 0;
    }
    std::string_view schema_field_name(uint64_t i) const noexcept { return str(sfield(i, 0)); }
    uint8_t  schema_field_key(uint64_t i) const noexcept { return static_cast<uint8_t>(u64(sfield(i, 1))); }
    uint32_t schema_field_presence(uint64_t i) const noexcept { return static_cast<uint32_t>(u64(sfield(i, 2))); }
    std::string_view schema_field_type_name(uint64_t i) const noexcept { return str(sfield(i, 3)); }
    std::pair<uint64_t, uint64_t> schema_field_type_uid(uint64_t i) const noexcept { return {u64(sfield(i, 4)), u64(sfield(i, 5))}; }

private:
    const TinyObjectMap* m_ = nullptr;

    AnyVal at(uint8_t k) const noexcept { return m_->has_key(k) ? m_->get(k) : AnyVal::null(); }
    static uint64_t tag_of(AnyVal v) noexcept { return v.is_ref() ? TypeTag::read_before(v.resolve()).type_code() : 0; }
    // An integer as its u64 bits: inline, or a boxed i64/u64.
    static uint64_t u64(AnyVal v) noexcept {
        if (v.is_pod()) return static_cast<uint64_t>(v.as_i56());
        const uint64_t t = tag_of(v);
        if (t == tc::I64 || t == tc::U64) { uint64_t w; std::memcpy(&w, v.resolve(), 8); return w; }
        return 0;
    }
    static std::string_view str(AnyVal v) noexcept {
        return tag_of(v) == tc::STRING ? v.as_ptr<ArenaString>()->view() : std::string_view{};
    }
    uint64_t count(uint8_t k) const noexcept {
        AnyVal a = at(k);
        return tag_of(a) == tc::ARRAY ? a.as_ptr<ObjectArray>()->size() : 0;
    }
    AnyVal item(uint8_t k, uint64_t i) const noexcept {
        AnyVal a = at(k);
        if (tag_of(a) != tc::ARRAY || i >= a.as_ptr<ObjectArray>()->size()) return AnyVal::null();
        return a.as_ptr<ObjectArray>()->get(i);
    }
    AnyVal sch(uint8_t k) const noexcept {
        AnyVal s = at(11);
        if (tag_of(s) != tc::TINYMAP) return AnyVal::null();
        auto* m = s.as_ptr<TinyObjectMap>();
        return m->has_key(k) ? m->get(k) : AnyVal::null();
    }
    AnyVal sfield(uint64_t i, uint8_t k) const noexcept {
        AnyVal a = sch(1);
        if (tag_of(a) != tc::ARRAY || i >= a.as_ptr<ObjectArray>()->size()) return AnyVal::null();
        AnyVal f = a.as_ptr<ObjectArray>()->get(i);
        if (tag_of(f) != tc::TINYMAP) return AnyVal::null();
        auto* m = f.as_ptr<TinyObjectMap>();
        return m->has_key(k) ? m->get(k) : AnyVal::null();
    }
    AnyVal field(uint64_t i, uint8_t k) const noexcept {
        AnyVal f = item(8, i);
        if (tag_of(f) != tc::TINYMAP) return AnyVal::null();
        auto* m = f.as_ptr<TinyObjectMap>();
        return m->has_key(k) ? m->get(k) : AnyVal::null();
    }
};

// A compile-time `@`-literal blob (Writ/Logos lang.writ.wstatic WritStatic): rodata laid
// out as [u64 size][document image]; `ptr` points past the size prefix. Read in place,
// no copy: the blob outlives the program, so nothing keeps it alive.
[[nodiscard]] inline logos::expected<WritCtr> writ_static_view(const uint8_t* ptr) noexcept {
    uint64_t size; std::memcpy(&size, ptr - 8, 8);
    return WritCtr::over_bytes(ptr, size, nullptr, ArenaMode::GrowableSingleChunk);
}

} // namespace logos::writ
