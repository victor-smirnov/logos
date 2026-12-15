// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <expected>
#include <string>

#include <logos/writ/document.hpp>
#include <logos/writ/any_val.hpp>

namespace logos::writ {

// Render a Writ document (or a single value) in the SDN text form Writ/Logos
// `mem.writ.stringify` writes (ADR 0062 D1, U5): JSON's null / true / false /
// integers / "strings" / [arrays] / {"maps"} with keys in byte order, floats as
// Rust's `{:?}` (a boxed f32 with suffix f32), and the Writ kinds past JSON:
// `1.50m` decimal, `$p = v` parameter, `@Name(p, q) = init` typed value,
// `<I32> [..]` typed array, `<I64, AnyVal> {..}` typed map (keys ascending),
// `<Tiny 7> {0: v, ..}` tiny map.
// A registered user datatype (user_datatype.hpp) is written `@<name> = "<text>"`.
// A value of a type with no text (no Writ kind, no registered user datatype) is
// refused (ADR 0062 R11g): try_stringify returns why; stringify stops the process
// with that message, as Rust's ToString panics on a Display error.
std::string stringify(const WritCtr& doc);
std::string stringify_value(AnyVal value);
[[nodiscard]] std::expected<std::string, std::string> try_stringify(const WritCtr& doc);
[[nodiscard]] std::expected<std::string, std::string> try_stringify_value(AnyVal value);

// Hermes StringifyCfg (ADR 0062 R7c): `indent` 0 is the compact text; above 0, one
// element per line, `indent` spaces a level — the layout of Writ/Logos
// mem.writ.stringify stringify_pretty, byte for byte.
struct StringifyCfg {
    size_t indent = 0;
    static StringifyCfg compact() noexcept { return {}; }
    static StringifyCfg pretty(size_t indent = 2) noexcept { StringifyCfg c; c.indent = indent; return c; }
};
std::string stringify_value(AnyVal value, const StringifyCfg& cfg);
std::string stringify(const WritCtr& doc, const StringifyCfg& cfg);
// The compact text re-indented: the pretty layout of any compact SDN text.
std::string reindent(std::string_view compact, size_t indent);

} // namespace logos::writ
