// Logos project — https://github.com/victor-smirnov/logos
//
// Path search over a writ value tree (ADR 0062 R7e, Hermes Value::search). A
// path is an EL expression (R7e-2b), parsed by the parser generated from el.peg,
// over the path subset: a root name, `.key` steps, `[n]` integer indices
// (`a.b[2].c`). Same answers as Writ/Logos mem.writ.path search: a text the
// grammar rejects is the end of the furthest token parsed (0 when none); an EL
// expression outside the subset is its node's offset; a path that does not
// resolve is nullopt.
#pragma once

#include <logos/writ/view.hpp>

#include <cstddef>
#include <expected>
#include <string_view>

namespace logos::writ {

[[nodiscard]] std::expected<MaybeObject, size_t> search(const Object& v, std::string_view path) noexcept;

} // namespace logos::writ
