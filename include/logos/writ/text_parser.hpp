// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstddef>
#include <string_view>

#include <logos/writ/document.hpp>
#include <logos/core/expected.hpp>

namespace logos::writ {

// Parse SDN text into a fresh Writ document: the grammar of Writ/Logos
// mem.writ.parser, arm for arm (ADR 0062 D1, U3, U5), the inverse of stringify().
// Strict: a malformed text is parse_error, never a partial document.
//
//   value  := null | true | false | number | string | array | map | typed | tvalue | param
//   number := '-'? (digits ['.' digits] [exp] | NaN | inf) [suffix]
//             `m` → decimal (no exponent), `f32` → boxed f32; an integer is an i56 Pod
//             when it fits, else a boxed i64, else a boxed u64, else an f64 (serde_json)
//   string := JSON string (\" \\ \/ \n \t \r \b \f \uXXXX with surrogate pairs)
//   map    := '{' [key ':' value, ..] '}'   key := string | ident; a key twice is an error
//   typed  := '<' T '>' '[' numbers ']' | '<' K [', AnyVal'] '>' '{' int ':' value .. '}'
//           | '<Varchar[, AnyVal]>' map | '<Tiny' [schema] '>' '{' key<52 ':' value .. '}'
//           | '<Row>' {..} | '<ExtRef>' '[' arena ',' object ']'
//           | '<Ordered' ['pg'] '>' map   (an OrderedMap: the text's order, or jsonb's with pg)
//   tvalue := '@' name ['(' values ')'] '=' value | string '@' name ['(' values ')']
//   param  := '$' name ['=' value]
// Whitespace (where the grammar allows it) is space, tab, CR, LF, a `// ..` comment
// to the end of the line, a `/* .. */` comment (not nested; unterminated is an error
// at its `/*`). Nesting past 512 levels is an error.
struct TextParseError { size_t pos = 0; const char* msg = ""; };

[[nodiscard]] logos::expected<WritCtr> text_parse(std::string_view text) noexcept;
[[nodiscard]] logos::expected<WritCtr> text_parse(std::string_view text, TextParseError* err) noexcept;

// ordered_maps: a plain `{..}` builds an OrderedMap in the text's order (a key twice is an
// error), not an ObjectMap. `<Ordered> {..}` / `<Ordered pg> {..}` build one either way.
struct TextParseOptions { bool ordered_maps = false; };
[[nodiscard]] logos::expected<WritCtr> text_parse(std::string_view text, const TextParseOptions& opts,
                                                  TextParseError* err = nullptr) noexcept;

} // namespace logos::writ
