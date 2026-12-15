// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstdint>
#include <optional>

#include <logos/writ/any_val.hpp>

namespace logos::writ {

// The Writ value semantics (ADR 0062 D1): the same functions, with the same results,
// as the Writ/Logos reference — `mem.writ.equal`, `mem.writ.order`, `mem.writ.hashing`,
// `mem.writ.check`. The cross-implementation battery (writ_xparity_text) holds the two
// equal.

// Structural equality by value: an integer equals an integer of the same exact value
// whatever its width or form (inline or boxed), never a float; floats compare as IEEE
// (NaN is not equal to itself); maps by key set and values; decimals by value (1.0 ==
// 1.00). Nesting past 4096 levels compares not-equal.
bool writ_equal(AnyVal a, AnyVal b) noexcept;

// The order of two numbers (integers of any width, decimals, floats): -1, 0 or 1 by
// exact value; equal values of different classes order int < decimal < float.
int writ_num_order(AnyVal a, AnyVal b) noexcept;

// The Writ order of two values: null < bool < number < string < array < other, -1,
// 0 or 1. nullopt when it has to compare two values both of the other class (a map,
// a tiny map, …), where Writ/Logos panics: maps are never keys (ADR 0048 OQ15).
std::optional<int> writ_order(AnyVal a, AnyVal b) noexcept;

// A structural FNV-1a hash: writ_equal values hash equal (-0.0 as +0.0, every NaN
// as one), map entries independent of order.
uint64_t writ_hash(AnyVal v) noexcept;

// Structural validation: known Pod codes, known object tags, sane container sizes,
// recursively.
bool writ_check(AnyVal v) noexcept;

} // namespace logos::writ
