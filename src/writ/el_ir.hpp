// Logos project — https://github.com/victor-smirnov/logos
//
// The EL IR (stdlib/mem/core/writ/el_ir.logos, category 0x0010) as the Writ/C++
// readers of it see it: the node codes and where each node keeps its source
// offset. Internal to logos_writ_trama (trama.cpp, path.cpp).
#pragma once

#include <logos/writ/view.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace logos::writ::el_ir {

constexpr uint64_t kSLit = 0x0010'0000'0000'0000, kSParam = kSLit + 1, kSVar = kSLit + 2, kSField = kSLit + 3,
                   kSBin = kSLit + 4, kSUn = kSLit + 5, kSCall = kSLit + 6, kSCond = kSLit + 7,
                   kSComp = kSLit + 8, kSTuple = kSLit + 9, kSCast = kSLit + 0xB, kSIndex = kSLit + 0xC;

inline uint64_t code(const Object& n) { return n.is_tiny_map() ? n.as_tiny_map().schema_type_code() : 0; }

// The field number of a node's `soff` (its byte offset in the parsed text).
inline uint8_t soff_field(const Object& e) {
    switch (code(e)) {
    case kSLit: case kSParam: case kSVar: case kSTuple: return 1;
    case kSField: case kSUn: case kSCall: case kSCast: case kSIndex: return 2;
    default: return 3;   // SBin, SCond, SComp
    }
}


// An EL string literal's VALUE from its spelling (both generated parsers store the
// spelling), as logos.mem.writ.el_lit::el_str_unescape: Rust's `\n \r \t \\ \0 \' \"`,
// `\xHH` (<= 0x7F) and `\u{H…}`; another escape is kept as written and the answer
// is false (true iff every escape is in Rust's set).
inline bool el_str_unescape(std::string_view s, std::string& out) {
    bool ok = true;
    auto hex = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c != '\\') { out += c; ++i; continue; }
        if (i + 1 >= s.size()) { out += c; ok = false; ++i; continue; }
        const char e = s[i + 1];
        if (e == 'n') { out += '\n'; i += 2; continue; }
        if (e == 'r') { out += '\r'; i += 2; continue; }
        if (e == 't') { out += '\t'; i += 2; continue; }
        if (e == '0') { out += '\0'; i += 2; continue; }
        if (e == '\\' || e == '\'' || e == '"') { out += e; i += 2; continue; }
        if (e == 'x' && i + 3 < s.size()) {
            const int h1 = hex(s[i + 2]), h2 = hex(s[i + 3]);
            if (h1 >= 0 && h2 >= 0 && h1 * 16 + h2 <= 127) { out += char(h1 * 16 + h2); i += 4; continue; }
        }
        if (e == 'u' && i + 2 < s.size() && s[i + 2] == '{') {
            size_t j = i + 3; uint32_t cp = 0; int nd = 0;
            while (j < s.size() && hex(s[j]) >= 0 && nd < 6) { cp = cp * 16 + uint32_t(hex(s[j])); ++nd; ++j; }
            if (nd > 0 && j < s.size() && s[j] == '}' && cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF)) {
                if (cp < 0x80) out += char(cp);
                else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
                else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
                else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
                i = j + 1;
                continue;
            }
        }
        out += c; ok = false; ++i;   // an escape outside the set: kept as written
    }
    return ok;
}

} // namespace logos::writ::el_ir
