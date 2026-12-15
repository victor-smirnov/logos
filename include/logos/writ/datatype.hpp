// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R11f: a datatype declaration — the type a Memoria container or value is
// made from, e.g. `memoria::Map<memoria::BigInt, memoria::Varchar>`. Parsed by the
// parser peg_gen_cpp generates from stdlib/mem/core/writ/grammars/datatype.peg (the
// one logos.mem.writ.datatype uses), and spelled as Memoria's Hermes
// DatatypeView::to_string / to_cxx_string spell it: a type's hash is the hash of
// its to_cxx_string, so that spelling is byte-exact.

#pragma once

#include <logos/writ/document.hpp>

#include <cstddef>
#include <expected>
#include <memory>
#include <string>
#include <string_view>

namespace logos::writ::datatype {

class Datatype {
public:
    // Refused: a text outside the grammar, an integer outside its kind's range, a
    // signed integer not in decimal, a sign on an unsigned one.
    [[nodiscard]] static std::expected<Datatype, std::string> parse(std::string_view text);

    // Type parameters joined by ",", constructor arguments kept.
    std::string to_string() const;
    // Type parameters joined by ", ", constructor arguments dropped.
    std::string to_cxx_string() const;

    // The name: identifiers joined by "::", or a C++ fundamental type's canonical
    // spelling (`unsigned int` for `unsigned`).
    std::string name() const;

    size_t param_count() const;
    bool param_is_type(size_t i) const;
    // The i-th parameter when it is a type (param_is_type).
    Datatype param_type(size_t i) const;
    // The i-th parameter when it is a value, spelled: `true`, `5u`, `-3ll`.
    std::string param_value(size_t i) const;

    bool has_constructor() const;
    size_t constructor_size() const;
    std::string constructor_arg(size_t i) const;

    bool operator==(const Datatype& other) const { return to_string() == other.to_string(); }

private:
    Datatype(std::shared_ptr<const WritCtr> doc, Object node) noexcept : doc_(std::move(doc)), node_(node) {}

    std::shared_ptr<const WritCtr> doc_;
    Object node_;
};

} // namespace logos::writ::datatype
