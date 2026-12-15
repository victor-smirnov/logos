// Printing for the schemas demo, shared by both clients. Templates over the
// generated view classes, so the v1 and v2 headers (both `lib::Book`, from two
// versions of the IDL) can each use them.
#pragma once
#include <logos/idl/runtime.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace show {

// The keys present in a schema document: what is actually on the wire. A field
// left at its default, or an absent Option, is not there.
template <typename V>
std::string keys(const V& v) {
    std::string s;
    const uint64_t bits = v.idl_map_.bitmap();
    for (uint64_t k = 0; k < 52; ++k)
        if (bits >> k & 1) s += (s.empty() ? "" : " ") + std::to_string(k);
    return s;
}

inline std::string strs(const logos::idl::Seq<std::string_view>& xs) {
    std::string s;
    for (uint64_t i = 0; i < xs.size(); ++i) s += (i ? ", " : "") + std::string(xs[i]);
    return s;
}

inline std::string opt(const std::optional<std::string_view>& x) { return x ? std::string(*x) : "(none)"; }

template <typename Seq>
std::string titles(const Seq& books) {
    std::string s;
    for (uint64_t i = 0; i < books.size(); ++i) s += (i ? ", " : "") + std::string(books[i].title());
    return s.empty() ? "(none)" : s;
}

}  // namespace show
