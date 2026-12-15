// Logos project — https://github.com/victor-smirnov/logos
//
// A grammar's %tokens as ONE deterministic automaton over bytes (value mode's lexer).
//
// Each regex token is compiled by its meaning (a Thompson NFA, then the subset
// construction), not recognised by its spelling, and every token — literals, regexes,
// skips — runs in one scan: the longest match wins; at equal length a literal beats a
// regex, then the earlier declaration wins. A token whose pattern holds a lazy
// quantifier (`*?`, `+?`, `??`) takes its SHORTEST match (`/\*.*?\*\//` stops at the
// first `*/`). A match is never empty.
//
// The regex dialect is what the grammars use: concatenation, `|`, groups `( )` and
// `(?: )`, `? * +` and `{m}` `{m,}` `{m,n}` (each optionally lazy), `.` (any byte but
// '\n'), classes `[a-z]` `[^…]`, escapes `\d \D \w \W \s \S \n \r \t \f \v \0 \xHH`
// and any escaped punctuation. Bytes, not code points: a UTF-8 character is its bytes.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace logos::peg_gen {

struct DfaToken {
    std::string pattern;     // a literal's text, or a regex without its slashes
    bool        literal = false;
    int         value   = 0; // what an accepting state reports: the TK value, or -2 for a skip
};

struct Dfa {
    // State 0 is dead, state 1 the start. next[s * classes + cls[byte]].
    std::array<uint8_t, 256> cls{};
    int                      classes = 0;
    std::vector<uint32_t>    next;
    std::vector<int>         accept;   // per state: the token's value, or -1
    std::vector<uint8_t>     stop;     // per state: the accepted token is lazy, stop here
    std::vector<uint8_t>     newline;  // per state: the accepted token can hold a '\n' (count lines)
    size_t states() const { return accept.size(); }
};

// Builds the automaton, or returns false with `err` naming the token and the problem.
bool build_dfa(const std::vector<DfaToken>& tokens, Dfa& out, std::string& err);

} // namespace logos::peg_gen
