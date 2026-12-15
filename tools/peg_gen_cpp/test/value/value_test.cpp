// Logos project — https://github.com/victor-smirnov/logos
//
// Value mode (`%meta mode: "value"`): parsers whose rules return typed C++ values.
//   ip4_value.peg   an IPv4 address to a uint32_t; an octet's action rejects > 255
//   calc_value.peg  every item kind, actions that fail an alternative, the caller's state
//   ip4_ast.peg     the same IPv4 grammar in the AST mode, the --bench twin
//   lex_ast_dfa.peg the AST mode on the DFA lexer (`%meta lexer: "dfa"`): SQL / Datalog token shapes
//
//   value_test            checks (the lt row)
//   value_test --bench    the same plus timings: value mode against AST + walk

#include "ip4_value_parser.hpp"
#include "calc_value_parser.hpp"
#include "ip4_ast_parser.hpp"
#include "lex_value_parser.hpp"
#include "lex_ast_dfa_parser.hpp"
#include <logos/writ/pooled.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory_resource>
#include <optional>
#include <random>
#include <regex>
#include <string>
#include <vector>

using namespace peg_value_test;

namespace {

int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

// The whole text, as Rust's Ipv4Addr::from_str.
std::optional<uint32_t> ip4(std::string_view s) {
    Ip4vParser p(s);
    auto r = p.parse_ipv4();
    if (!r || !p.at_eof()) return std::nullopt;
    return r;
}

std::optional<int64_t> calc(std::string_view s, CalcEnv& env) {
    CalcvParser p(s, env);
    auto r = p.parse_program();
    if (!r || !p.at_eof()) return std::nullopt;
    return r;
}
std::optional<int64_t> calc(std::string_view s) { CalcEnv env; return calc(s, env); }

// The AST twin, walked as Memoria's caller walks it (reactor's parse_ipv4_octets):
// four OCTET nodes, each a digit string.
std::optional<uint32_t> ip4_ast(std::string_view s) {
    Ip4aParser p(s);
    logos::writ::WritCtr doc = p.parse_ipv4();
    if (doc.is_null() || doc.root().is_null() || !p.at_eof()) return std::nullopt;
    auto items = doc.root_object().get(uint8_t(ip4a_ast::ITEMS.code));
    if (!items || !items->is_array() || items->size() != 4) return std::nullopt;
    uint32_t v = 0;
    for (uint64_t i = 0; i < 4; i++) {
        auto octet = items->at(i);
        auto value = octet ? octet->get(uint8_t(ip4a_ast::VALUE.code)) : std::nullopt;
        auto digits = value ? value->as_str() : std::nullopt;
        if (!digits || digits->empty() || digits->size() > 3) return std::nullopt;
        uint32_t o = 0;
        for (char c : *digits) o = o * 10 + uint32_t(c - '0');
        if (o > 255) return std::nullopt;
        v = (v << 8) | o;
    }
    return v;
}

// The lexer's oracle: std::regex, another engine, under the same policy. At each
// position every token is tried anchored; the longest match wins, a literal beats a
// regex at equal length, then the earlier declaration; the skips are tried as tokens.
// A lazy pattern (the block comment) takes the engine's own, shortest, match.
struct RefTok { const char* pat; bool literal; int kind; };   // kind -1: a skip
const RefTok kRef[] = {
    {"if", true, 0}, {"==", true, 1}, {"=", true, 2}, {"/", true, 3}, {"*", true, 4},
    {"0x[0-9a-fA-F]+", false, 5}, {"[0-9]+(\\.[0-9]+)?", false, 6},
    {"[a-zA-Z_][a-zA-Z0-9_]*", false, 7}, {"\"([^\"\\\\]|\\\\.)*\"", false, 8},
    {"[ \\t\\n]+", false, -1}, {"/\\*[\\s\\S]*?\\*/", false, -1},
};
std::vector<std::pair<int, std::string>> ref_lex(const std::string& s, bool& whole) {
    static const std::vector<std::regex> re = [] {
        std::vector<std::regex> v;
        for (const auto& t : kRef) if (!t.literal) v.emplace_back(t.pat); else v.emplace_back();
        return v;
    }();
    std::vector<std::pair<int, std::string>> out;
    size_t pos = 0;
    while (pos < s.size()) {
        int best = -1; size_t len = 0;
        for (size_t i = 0; i < std::size(kRef); ++i) {
            size_t l = 0;
            if (kRef[i].literal) {
                std::string_view lit = kRef[i].pat;
                if (s.compare(pos, lit.size(), lit) == 0) l = lit.size();
            } else {
                std::smatch m;
                if (std::regex_search(s.cbegin() + long(pos), s.cend(), m, re[i], std::regex_constants::match_continuous))
                    l = size_t(m.length(0));
            }
            if (l == 0) continue;
            if (l > len || (l == len && kRef[i].literal && !kRef[size_t(best)].literal)) { best = int(i); len = l; }
        }
        if (best < 0) { whole = false; return out; }
        if (kRef[best].kind >= 0) out.push_back({kRef[best].kind, s.substr(pos, len)});
        pos += len;
    }
    whole = true;
    return out;
}
bool lex_agrees(const std::string& s) {
    bool whole = false;
    auto want = ref_lex(s, whole);
    LexvParser p(s);
    auto got = p.parse_toks();
    if (!got || got->size() != want.size() || p.at_eof() != whole) return false;
    for (size_t i = 0; i < want.size(); ++i)
        if ((*got)[i].first != want[i].first || (*got)[i].second != want[i].second) return false;
    return true;
}

// The AST mode's DFA lexer (lex_ast_dfa.peg) against the same kind of oracle: the
// policy is the same (longest; a literal beats a regex at equal length; then the
// earlier declaration), the engine is std::regex, the tokens are Memoria's SQL /
// Datalog shapes: case-insensitive keywords before IDENT, '' and "" escapes, E'…',
// $N, -- and /* */ comments, multi-byte operators, a literal keyword (`lor`) beside
// IDENT. The parse result is walked as a Writ document: TOK nodes, KIND + VALUE.
const RefTok kRefSql[] = {
    {"[sS][eE][lL][eE][cC][tT]", false, 0}, {"[fF][rR][oO][mM]", false, 1}, {"lor", true, 2},
    {"!~*", true, 3}, {"~*", true, 4}, {"~", true, 5}, {"::", true, 6}, {":", true, 7},
    {"||", true, 8}, {"<>", true, 9}, {"!=", true, 10}, {"<", true, 11}, {"-", true, 12},
    {"*", true, 13}, {"/", true, 14},
    {"[eE]'([^'\\\\]|\\\\.|'')*'", false, 15}, {"'([^']|'')*'", false, 16},
    {"\"([^\"]|\"\")*\"", false, 17}, {"\\$[0-9]+", false, 18},
    {"[0-9]+\\.[0-9]*([eE][+-]?[0-9]+)?", false, 19}, {"[0-9]+", false, 20},
    {"[_a-zA-Z][_a-zA-Z0-9]*", false, 21},
    {"[ \\t\\r\\n]+", false, -1}, {"--[^\\n]*", false, -1}, {"/\\*[\\s\\S]*?\\*/", false, -1},
};
std::vector<std::pair<int, std::string>> ref_lex_sql(const std::string& s, bool& whole) {
    static const std::vector<std::regex> re = [] {
        std::vector<std::regex> v;
        for (const auto& t : kRefSql) if (!t.literal) v.emplace_back(t.pat); else v.emplace_back();
        return v;
    }();
    std::vector<std::pair<int, std::string>> out;
    size_t pos = 0;
    while (pos < s.size()) {
        int best = -1; size_t len = 0;
        for (size_t i = 0; i < std::size(kRefSql); ++i) {
            size_t l = 0;
            if (kRefSql[i].literal) {
                std::string_view lit = kRefSql[i].pat;
                if (s.compare(pos, lit.size(), lit) == 0) l = lit.size();
            } else {
                std::smatch m;
                if (std::regex_search(s.cbegin() + long(pos), s.cend(), m, re[i], std::regex_constants::match_continuous))
                    l = size_t(m.length(0));
            }
            if (l == 0) continue;
            if (l > len || (l == len && kRefSql[i].literal && !kRefSql[size_t(best)].literal)) { best = int(i); len = l; }
        }
        if (best < 0) { whole = false; return out; }
        if (kRefSql[best].kind >= 0) out.push_back({kRefSql[best].kind, s.substr(pos, len)});
        pos += len;
    }
    whole = true;
    return out;
}
bool lex_ast_agrees(const std::string& s) {
    bool whole = false;
    auto want = ref_lex_sql(s, whole);
    LexaParser p(s);
    logos::writ::WritCtr doc = p.parse_toks();
    if (doc.is_null() || doc.root().is_null()) return false;
    if (p.at_eof() != whole) return false;
    auto items = doc.root_object().get(uint8_t(lexa_ast::ITEMS.code));
    const uint64_t n = items && items->is_array() ? items->size() : 0;
    if (n != want.size()) return false;
    for (uint64_t i = 0; i < n; ++i) {
        auto tok = items->at(i);
        auto kind = tok ? tok->get(uint8_t(lexa_ast::KIND.code)) : std::nullopt;
        auto text = tok ? tok->get(uint8_t(lexa_ast::VALUE.code)) : std::nullopt;
        auto k = kind ? kind->as_i64() : std::nullopt;
        auto t = text ? text->as_str() : std::nullopt;
        if (!k || !t || *k != want[i].first || *t != want[i].second) return false;
    }
    return true;
}

struct Counting final : std::pmr::memory_resource {
    std::atomic<uint64_t> allocs{0};
    void* do_allocate(size_t b, size_t a) override { ++allocs; return std::pmr::new_delete_resource()->allocate(b, a); }
    void  do_deallocate(void* p, size_t b, size_t a) override { std::pmr::new_delete_resource()->deallocate(p, b, a); }
    bool  do_is_equal(const std::pmr::memory_resource& o) const noexcept override { return this == &o; }
};

template <typename F>
double ns_per(F f, int n) {
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) if (!f()) return -1;
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / n;
}

} // namespace

int main(int argc, char** argv) {
    // 1. IPv4: typed result; an action's std::nullopt fails the rule.
    CHECK(ip4("192.168.100.254") == 0xC0A864FEu);
    CHECK(ip4("0.0.0.0") == 0u);
    CHECK(ip4("255.255.255.255") == 0xFFFFFFFFu);
    CHECK(!ip4("256.1.1.1"));            // octet action: > 255
    CHECK(!ip4("1234.1.1.1"));           // octet action: 4 digits
    CHECK(!ip4("1.2.3"));
    CHECK(!ip4("1.2.3.4.5"));            // parses 1.2.3.4, not at the end
    CHECK(!ip4(""));
    CHECK(!ip4("a.b.c.d"));
    CHECK(ip4_ast("192.168.100.254") == 0xC0A864FEu);
    {   // the furthest token consumed, for an error message
        Ip4vParser p("10.20.x.4");
        CHECK(!p.parse_ipv4());
        CHECK(p.furthest_text() == ".");
    }

    // 2. calc: every item kind.
    CHECK(calc("1 + 2 * 3") == 7);                        // precedence, x*
    CHECK(calc("(1 + 2) * 3") == 9);                      // group by rule, parentheses
    CHECK(calc("10 - 4 - 3") == 3);                       // left fold over a vector
    CHECK(calc("-5 + 2") == -3);                          // recursion
    CHECK(calc("!!7") == 1 && calc("!!0") == 0);          // a fixed sequence
    CHECK(calc("sum[1, 2, 3]") == 6);                     // &x, x?, x*, std::optional / std::vector
    CHECK(calc("sum[1, 2, 3,]") == 6);                    // trailing COMMA?
    CHECK(calc("sum[]") == 0);                            // items? absent
    CHECK(calc("max[4, 9, 2]") == 9);                     // ( SUM / MAX ) typed group
    CHECK(calc("max(4, 9)") == 9);                        // &LBRACK fails: the next alternative
    CHECK(!calc("max[]"));                                // an action's nullopt
    CHECK(!calc("6 / 0"));                                // an action's nullopt deep in a fold
    CHECK(calc("6 / 2;") == 3);                           // SEMI?
    CHECK(!calc("x"));                                    // unbound and no constant
    CHECK(calc("ten + 1") == 11);                         // an action's nullopt: the NEXT alternative matches
    CHECK(calc("let ten = 3; ten") == 3);                 // ... and the first wins when it succeeds
    CHECK(!calc("1 +"));
    {   // a recognizer writes the caller's state
        CalcEnv env;
        CHECK(calc("let x = 3; let y = x * 2; y - -1", env) == 7);
        CHECK(env.vars.size() == 2 && env.vars["y"] == 6);
    }
    CHECK(!calc("let x = 1; x(2)"));                      // IDENT !LPAREN

    // 2b. The lexer means its regexes: DIGITS = /[0-9]+/ is digits, no sign, no `_`.
    CHECK(!ip4("-1.2.3.4"));
    CHECK(!ip4("1_0.0.0.1"));
    CHECK(lex_agrees("if iffy == = /* a * / b */ x/y 0x1F 0x 12.5 12. \"a\\\"b\" \"open"));
    {   // random texts over the tokens' alphabet, against std::regex
        std::mt19937 rng(20261127);
        const std::string alpha = "if=/*x0123456789.ABCdef_ \t\n\"\\#";
        int bad = 0;
        for (int i = 0; i < 20000 && bad < 3; ++i) {
            std::string t(rng() % 24, ' ');
            for (char& c : t) c = alpha[rng() % alpha.size()];
            if (!lex_agrees(t)) { std::printf("lexer disagrees with std::regex on [%s]\n", t.c_str()); ++bad; }
        }
        CHECK(bad == 0);
    }
    // 2c. The AST mode on the DFA lexer: Memoria's SQL / Datalog token shapes.
    CHECK(lex_ast_agrees("SELECT sel select1 SeLeCt from FROMx lor lorry"));
    CHECK(lex_ast_agrees("'it''s' E'a\\'b''c' e'x' \"q\"\"id\" $1 $ 12 1.5 1. 1.5e+3 2.e9 .5"));
    CHECK(lex_ast_agrees("a !~* b ~* c ~ d :: e : f || g <> h != i < j - k * l / m"));
    CHECK(lex_ast_agrees("x -- comment to the end\n y /* a\n * / */ z -- tail"));
    CHECK(lex_ast_agrees("'open"));
    CHECK(lex_ast_agrees(""));
    {   // the winners named: a keyword regex beats IDENT (earlier), `lor` beats IDENT (literal), longer wins
        LexaParser p("select lor lorry");
        logos::writ::WritCtr doc = p.parse_toks();
        auto items = doc.root_object().get(uint8_t(lexa_ast::ITEMS.code));
        CHECK(items && items->size() == 3);
        if (items && items->size() == 3) {
            CHECK(items->at(0)->get(uint8_t(lexa_ast::KIND.code))->as_i64() == 0);
            CHECK(items->at(1)->get(uint8_t(lexa_ast::KIND.code))->as_i64() == 2);
            CHECK(items->at(2)->get(uint8_t(lexa_ast::KIND.code))->as_i64() == 21);
        }
    }
    {   // random texts over the tokens' alphabet, against std::regex
        std::mt19937 rng(20261205);
        const std::string alpha = "sSeElLcCtTfFrRoOmM_xy'\"$019.+-~*!:|<>=/ \n\\";
        int bad = 0;
        for (int i = 0; i < 20000 && bad < 3; ++i) {
            std::string t(rng() % 24, ' ');
            for (char& c : t) c = alpha[rng() % alpha.size()];
            if (!lex_ast_agrees(t)) { std::printf("AST-mode DFA lexer disagrees with std::regex on [%s]\n", t.c_str()); ++bad; }
        }
        CHECK(bad == 0);
    }

    // 3. No document: once warm, a parse takes nothing from the pool's upstream (the
    //    token cache is the only buffer, and it comes from the thread's pool).
    {
        Counting up;
        logos::writ::ThreadCachedPool pool(&up);
        logos::writ::set_document_pool(&pool);
        for (int i = 0; i < 64; ++i) CHECK(ip4("10.0.0.1"));
        const uint64_t a0 = up.allocs;
        for (int i = 0; i < 20000; ++i) if (!ip4("10.0.0.1")) { CHECK(false); break; }
        CHECK(up.allocs == a0);
        logos::writ::set_document_pool(nullptr);
        pool.trim_thread_cache();
    }

    if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) {
        const int n = 2000000;
        std::printf("IPv4 value mode:        %.0f ns\n", ns_per([] { return ip4("192.168.100.254").has_value(); }, n));
        std::printf("IPv4 AST mode + walk:   %.0f ns\n", ns_per([] { return ip4_ast("192.168.100.254").has_value(); }, n / 4));
        std::printf("calc `1 + 2 * (3 - 4)`: %.0f ns\n", ns_per([] { return calc("1 + 2 * (3 - 4)").has_value(); }, n));
    }
    if (failures) { std::printf("value: %d FAILED\n", failures); return 1; }
    std::printf("value: OK\n");
    return 0;
}
