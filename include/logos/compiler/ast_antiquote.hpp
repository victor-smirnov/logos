#pragma once
// An antiquote's name (`#x` / `#(e)` in a quote body) is the AST key NAME_VAR,
// which shares its slot with INCLUSIVE (%fields has no free slot). A node holds
// NAME_VAR when the slot is set and its CODE is no INCLUSIVE carrier (the codes
// are generated from the grammar's actions, ast.hpp `carrier`); peg_gen refuses
// a grammar that writes two keys of one slot on one code. A CODE-less map (the
// `pub(#v)` visibility) carries only NAME_VAR there.

#include <stdint.h>

#include <logos/compiler/ast.hpp>

namespace logos::compiler::ast {

static_assert(NAME_VAR.code == INCLUSIVE.code,
              "NAME_VAR moved: has_name_var must exclude its new slot-mates' carriers");

template <class Map>
inline bool has_name_var(const Map& m) noexcept {
    if (!m.has_key(NAME_VAR.code)) return false;
    auto c = m.get(CODE.code);
    return c.is_null() || !carrier::INCLUSIVE(c.template as_value<int32_t>());
}

} // namespace logos::compiler::ast
