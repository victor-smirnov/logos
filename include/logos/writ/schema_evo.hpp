// Logos project — https://github.com/victor-smirnov/logos

#pragma once

// Evolution of a schema (ADR 0065 W6), the Writ/C++ side of Writ/Logos
// logos.mem.writ.schema_evo, reason for reason (ADR 0062 parity; the
// writ_xparity battery compares the two).
//
// A schema's declaration is its type document's key 11 (TypeDoc::is_schema):
// the wire code and each field's code (TOM key), presence and type name.
// `SchemaShape` holds the same facts read from a type document or from an ABI
// spec record (`wschema`, logosc --emit-abi), so one comparison serves the
// HRPC SESSION_START check and the build baseline.
//
//   schema_compat(a, b)     peers holding a and b read each other's documents:
//                           same schema code; a code both sides declare (a
//                           retired field included) has one type; a field one
//                           side requires is required on the other side too.
//   schema_evolves(old, nw) schema_compat, plus every code `old` declares is
//                           still declared by `nw`, live or retired.

#include <logos/writ/type_doc.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace logos::writ {

// Presence codes (type document key 11; Logos SCHEMA_*).
inline constexpr uint32_t SCHEMA_REQUIRED = 0, SCHEMA_OPTIONAL = 1, SCHEMA_DEFAULT = 2,
                          SCHEMA_DYNAMIC = 3, SCHEMA_RETIRED = 4;

struct SchemaShapeField {
    std::string name;
    uint8_t     key = 0;
    uint32_t    presence = SCHEMA_REQUIRED;
    std::string type;
};

struct SchemaShape {
    bool        valid = false;   // a schema document (or record) was read
    uint64_t    code = 0;
    std::vector<SchemaShapeField> fields;
};

inline SchemaShape schema_shape(TypeDoc d) {
    SchemaShape s;
    if (!d.valid() || !d.is_schema()) return s;
    s.valid = true;
    s.code = d.schema_code();
    for (uint64_t i = 0; i < d.schema_field_count(); ++i)
        s.fields.push_back({std::string(d.schema_field_name(i)), d.schema_field_key(i),
                            d.schema_field_presence(i), std::string(d.schema_field_type_name(i))});
    return s;
}

namespace detail_schema_evo {
inline const SchemaShapeField* field_of(const SchemaShape& s, uint8_t key) {
    for (auto& f : s.fields) if (f.key == key) return &f;
    return nullptr;
}
inline bool required(const SchemaShapeField* f) { return f && f->presence == SCHEMA_REQUIRED; }
inline std::string code_prefix(uint8_t key) { return "code " + std::to_string(key) + ": `"; }
} // namespace detail_schema_evo

// The reasons peers holding `a` and `b` cannot read each other's documents; empty when they can.
inline std::vector<std::string> schema_compat(const SchemaShape& a, const SchemaShape& b) {
    using namespace detail_schema_evo;
    std::vector<std::string> out;
    if (!a.valid || !b.valid) { out.push_back("not a schema document"); return out; }
    if (a.code != b.code)
        out.push_back("schema code " + std::to_string(a.code) + " != " + std::to_string(b.code));
    for (uint8_t key = 0; key < 52; ++key) {
        const SchemaShapeField* fa = field_of(a, key);
        const SchemaShapeField* fb = field_of(b, key);
        if (fa && fb && fa->type != fb->type) {
            out.push_back(code_prefix(key) + fa->name + "` is " + fa->type + ", `" + fb->name + "` is " + fb->type);
        } else if (required(fa) != required(fb)) {
            out.push_back(code_prefix(key) + (required(fa) ? fa->name : fb->name) +
                          "` is required by one side, and the other may not write it");
        }
    }
    return out;
}

// The reasons `nw` is no compatible evolution of `old` (a build against its baseline); empty when it is.
inline std::vector<std::string> schema_evolves(const SchemaShape& old, const SchemaShape& nw) {
    using namespace detail_schema_evo;
    std::vector<std::string> out = schema_compat(old, nw);
    if (!old.valid || !nw.valid) return out;
    for (auto& f : old.fields)
        if (!field_of(nw, f.key))
            out.push_back(code_prefix(f.key) + f.name + "` was dropped; a removed field stays declared #[retired]");
    return out;
}

inline std::vector<std::string> schema_compat(TypeDoc a, TypeDoc b) { return schema_compat(schema_shape(a), schema_shape(b)); }
inline std::vector<std::string> schema_evolves(TypeDoc o, TypeDoc n) { return schema_evolves(schema_shape(o), schema_shape(n)); }

} // namespace logos::writ
