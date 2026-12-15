// Logos project — https://github.com/victor-smirnov/logos
//
// lexer_dfa.hpp: regex → NFA (Thompson) → DFA (subset construction) over byte classes.

#include "lexer_dfa.hpp"

#include <algorithm>
#include <bitset>
#include <format>
#include <map>
#include <memory>

namespace logos::peg_gen {

namespace {

using Set = std::bitset<256>;

// ── Regex syntax tree ───────────────────────────────────────────────────────
struct Node {
    enum Kind { Chars, Cat, Alt, Rep } kind = Chars;
    Set  set;                         // Chars
    std::vector<Node> kids;           // Cat / Alt; Rep: kids[0]
    int  min = 0, max = -1;           // Rep (max -1: unbounded)
    static Node of(Kind k) { Node n; n.kind = k; return n; }
};

struct RegexError { std::string msg; };

class RegexParser {
public:
    explicit RegexParser(std::string_view s) : s_(s) {}
    bool lazy = false;   // the pattern holds a lazy quantifier

    Node parse() {
        Node n = alt();
        if (i_ != s_.size()) fail(std::format("unexpected '{}' at {}", s_[i_], i_));
        return n;
    }

private:
    std::string_view s_;
    size_t i_ = 0;

    [[noreturn]] void fail(std::string m) { throw RegexError{std::move(m)}; }
    bool at(char c) const { return i_ < s_.size() && s_[i_] == c; }

    Node alt() {
        Node a = cat();
        if (!at('|')) return a;
        Node n = Node::of(Node::Alt);
        n.kids.push_back(std::move(a));
        while (at('|')) { ++i_; n.kids.push_back(cat()); }
        return n;
    }
    Node cat() {
        Node n = Node::of(Node::Cat);
        while (i_ < s_.size() && !at('|') && !at(')')) n.kids.push_back(repeat());
        return n;
    }
    Node repeat() {
        Node a = atom();
        for (;;) {
            int mn, mx;
            if (at('*'))      { mn = 0; mx = -1; ++i_; }
            else if (at('+')) { mn = 1; mx = -1; ++i_; }
            else if (at('?')) { mn = 0; mx = 1;  ++i_; }
            else if (at('{') && i_ + 1 < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_ + 1]))) {
                ++i_;
                mn = number(); mx = mn;
                if (at(',')) { ++i_; mx = at('}') ? -1 : number(); }
                if (!at('}')) fail("expected '}' in a {m,n} quantifier");
                ++i_;
                if (mx != -1 && mx < mn) fail("{m,n} with n < m");
            } else return a;
            if (at('?')) { ++i_; lazy = true; }
            Node r = Node::of(Node::Rep);
            r.min = mn; r.max = mx;
            r.kids.push_back(std::move(a));
            a = std::move(r);
        }
    }
    int number() {
        int v = 0;
        while (i_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_]))) v = v * 10 + (s_[i_++] - '0');
        return v;
    }
    static Node chars(Set s) { Node n = Node::of(Node::Chars); n.set = s; return n; }
    static Set one(unsigned char c) { Set s; s.set(c); return s; }
    static Set range(int a, int b) { Set s; for (int c = a; c <= b; ++c) s.set(size_t(c)); return s; }
    static Set word()  { return range('a', 'z') | range('A', 'Z') | range('0', '9') | one('_'); }
    static Set space() { return one(' ') | one('\t') | one('\n') | one('\r') | one('\f') | one('\v'); }

    Node atom() {
        if (i_ >= s_.size()) fail("unexpected end");
        char c = s_[i_++];
        switch (c) {
        case '(': {
            if (i_ + 1 < s_.size() && s_[i_] == '?' && s_[i_ + 1] == ':') i_ += 2;
            Node n = alt();
            if (!at(')')) fail("expected ')'");
            ++i_;
            return n;
        }
        case '[': return chars(cls());
        case '.': return chars(~one('\n'));
        case '\\': return chars(escape(false));
        case '^': case '$': fail("anchors are not supported");
        case '*': case '+': case '?': fail(std::format("'{}' has nothing to repeat", c));
        default: return chars(one(static_cast<unsigned char>(c)));
        }
    }
    // After a backslash. In a class, `\b` would be a backspace; outside, unsupported.
    Set escape(bool in_class) {
        if (i_ >= s_.size()) fail("a trailing backslash");
        char c = s_[i_++];
        switch (c) {
        case 'd': return range('0', '9');
        case 'D': return ~range('0', '9');
        case 'w': return word();
        case 'W': return ~word();
        case 's': return space();
        case 'S': return ~space();
        case 'n': return one('\n');
        case 'r': return one('\r');
        case 't': return one('\t');
        case 'f': return one('\f');
        case 'v': return one('\v');
        case '0': return one(0);
        case 'x': {
            auto hex = [&](char h) -> int {
                if (h >= '0' && h <= '9') return h - '0';
                if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                fail("bad \\x escape");
            };
            if (i_ + 2 > s_.size()) fail("short \\x escape");
            int v = hex(s_[i_]) * 16 + hex(s_[i_ + 1]);
            i_ += 2;
            return one(static_cast<unsigned char>(v));
        }
        case 'b': if (in_class) return one('\b'); fail("\\b is not supported");
        default:
            if (std::isalnum(static_cast<unsigned char>(c))) fail(std::format("unknown escape \\{}", c));
            return one(static_cast<unsigned char>(c));
        }
    }
    Set cls() {
        bool neg = false;
        if (at('^')) { neg = true; ++i_; }
        Set s;
        bool first = true;
        while (i_ < s_.size() && (first || !at(']'))) {
            first = false;
            Set lo;
            int lo_c = -1;
            if (at('\\')) { ++i_; lo = escape(true); if (lo.count() == 1) for (int k = 0; k < 256; ++k) if (lo.test(size_t(k))) lo_c = k; }
            else { lo_c = static_cast<unsigned char>(s_[i_++]); lo = one(static_cast<unsigned char>(lo_c)); }
            if (lo_c >= 0 && at('-') && i_ + 1 < s_.size() && s_[i_ + 1] != ']') {
                ++i_;
                int hi_c;
                if (at('\\')) { ++i_; Set h = escape(true); if (h.count() != 1) fail("a class range ends in a class"); hi_c = 0; while (!h.test(size_t(hi_c))) ++hi_c; }
                else hi_c = static_cast<unsigned char>(s_[i_++]);
                if (hi_c < lo_c) fail("a class range out of order");
                s |= range(lo_c, hi_c);
            } else s |= lo;
        }
        if (!at(']')) fail("expected ']'");
        ++i_;
        return neg ? ~s : s;
    }
};

// ── NFA ─────────────────────────────────────────────────────────────────────
struct Nfa {
    struct State { std::vector<std::pair<int, int>> on;   // (set id, target)
                   std::vector<int> eps;
                   int accept = -1; };                       // token index
    std::vector<State> st;
    std::vector<Set>   sets;
    std::map<std::string, int> set_ids;

    int state() { st.emplace_back(); return int(st.size()) - 1; }
    int set_id(const Set& s) {
        auto k = s.to_string();
        auto it = set_ids.find(k);
        if (it != set_ids.end()) return it->second;
        sets.push_back(s);
        return set_ids[k] = int(sets.size()) - 1;
    }
    // A fragment from `a` to `b` for the node.
    void build(const Node& n, int a, int b) {
        switch (n.kind) {
        case Node::Chars: st[size_t(a)].on.push_back({set_id(n.set), b}); return;
        case Node::Cat: {
            int cur = a;
            for (size_t i = 0; i < n.kids.size(); ++i) {
                int nx = i + 1 == n.kids.size() ? b : state();
                build(n.kids[i], cur, nx);
                cur = nx;
            }
            if (n.kids.empty()) st[size_t(a)].eps.push_back(b);
            return;
        }
        case Node::Alt:
            for (const auto& k : n.kids) {
                int s = state(), e = state();
                st[size_t(a)].eps.push_back(s);
                build(k, s, e);
                st[size_t(e)].eps.push_back(b);
            }
            return;
        case Node::Rep: {
            int cur = a;
            for (int i = 0; i < n.min; ++i) { int nx = state(); build(n.kids[0], cur, nx); cur = nx; }
            if (n.max == -1) {
                int s = state(), e = state();
                st[size_t(cur)].eps.push_back(s);
                build(n.kids[0], s, e);
                st[size_t(e)].eps.push_back(s);
                st[size_t(s)].eps.push_back(b);
                st[size_t(cur)].eps.push_back(b);
            } else {
                for (int i = n.min; i < n.max; ++i) {
                    int nx = state();
                    st[size_t(cur)].eps.push_back(b);
                    build(n.kids[0], cur, nx);
                    cur = nx;
                }
                st[size_t(cur)].eps.push_back(b);
            }
            return;
        }
        }
    }
};

void closure(const Nfa& nfa, std::vector<int>& set) {
    std::vector<int> stack(set);
    std::vector<uint8_t> in(nfa.st.size(), 0);
    for (int s : set) in[size_t(s)] = 1;
    while (!stack.empty()) {
        int s = stack.back(); stack.pop_back();
        for (int e : nfa.st[size_t(s)].eps)
            if (!in[size_t(e)]) { in[size_t(e)] = 1; set.push_back(e); stack.push_back(e); }
    }
    std::sort(set.begin(), set.end());
}

} // namespace

bool build_dfa(const std::vector<DfaToken>& tokens, Dfa& out, std::string& err) {
    Nfa nfa;
    const int start = nfa.state();
    std::vector<uint8_t> lazy(tokens.size(), 0), nl(tokens.size(), 0);
    for (size_t t = 0; t < tokens.size(); ++t) {
        Node n;
        if (tokens[t].literal) {
            if (tokens[t].pattern.empty()) { err = "an empty literal token"; return false; }
            n.kind = Node::Cat;
            for (unsigned char c : tokens[t].pattern) { Node k = Node::of(Node::Chars); k.set.set(c); n.kids.push_back(k); }
        } else {
            try {
                RegexParser p(tokens[t].pattern);
                n = p.parse();
                lazy[t] = p.lazy;
            } catch (const RegexError& e) {
                err = std::format("/{}/: {}", tokens[t].pattern, e.msg);
                return false;
            }
        }
        int s = nfa.state(), e = nfa.state();
        nfa.st[size_t(start)].eps.push_back(s);
        const size_t first_state = nfa.st.size();
        nfa.build(n, s, e);
        // Can the token hold a newline: a transition of its own fragment on '\n'.
        for (size_t k = first_state; k < nfa.st.size(); ++k)
            for (auto [sid, to] : nfa.st[k].on) if (nfa.sets[size_t(sid)].test('\n')) nl[t] = 1;
        for (auto [sid, to] : nfa.st[size_t(s)].on) if (nfa.sets[size_t(sid)].test('\n')) nl[t] = 1;
        nfa.st[size_t(e)].accept = int(t);
    }

    // Byte classes: bytes no set tells apart share a class.
    std::map<std::vector<bool>, int> sig_class;
    for (int b = 0; b < 256; ++b) {
        std::vector<bool> sig(nfa.sets.size());
        for (size_t k = 0; k < nfa.sets.size(); ++k) sig[k] = nfa.sets[k].test(size_t(b));
        auto [it, fresh] = sig_class.emplace(sig, int(sig_class.size()));
        out.cls[size_t(b)] = uint8_t(it->second);
        if (sig_class.size() > 256) { err = "too many byte classes"; return false; }
    }
    out.classes = int(sig_class.size());
    std::vector<int> rep(size_t(out.classes), -1);   // a byte of each class
    for (int b = 0; b < 256; ++b) if (rep[out.cls[size_t(b)]] < 0) rep[out.cls[size_t(b)]] = b;

    // Subset construction. State 0: dead; 1: start.
    std::map<std::vector<int>, uint32_t> ids;
    std::vector<std::vector<int>> sets{{}};
    out.next.assign(size_t(out.classes), 0);
    out.accept.assign(1, -1);
    out.stop.assign(1, 0);
    out.newline.assign(1, 0);
    auto add = [&](std::vector<int> s) -> uint32_t {
        auto it = ids.find(s);
        if (it != ids.end()) return it->second;
        const uint32_t id = uint32_t(sets.size());
        ids.emplace(s, id);
        // The accepted token: a literal beats a regex, then the earlier declaration.
        int best = -1;
        for (int x : s) {
            int t = nfa.st[size_t(x)].accept;
            if (t < 0) continue;
            if (best < 0 || (tokens[size_t(t)].literal && !tokens[size_t(best)].literal)
                         || (tokens[size_t(t)].literal == tokens[size_t(best)].literal && t < best))
                best = t;
        }
        out.accept.push_back(best < 0 ? -1 : tokens[size_t(best)].value);
        out.stop.push_back(best >= 0 && lazy[size_t(best)]);
        out.newline.push_back(best >= 0 && nl[size_t(best)]);
        out.next.resize(out.next.size() + size_t(out.classes), 0);
        sets.push_back(std::move(s));
        return id;
    };
    std::vector<int> s0{start};
    closure(nfa, s0);
    add(s0);
    for (size_t i = 1; i < sets.size(); ++i) {
        if (sets.size() > 65535) { err = "the automaton passes 65535 states"; return false; }
        for (int c = 0; c < out.classes; ++c) {
            std::vector<int> mv;
            const int b = rep[size_t(c)];
            for (int x : sets[i])
                for (auto [sid, to] : nfa.st[size_t(x)].on)
                    if (nfa.sets[size_t(sid)].test(size_t(b))) mv.push_back(to);
            if (mv.empty()) continue;
            std::sort(mv.begin(), mv.end());
            mv.erase(std::unique(mv.begin(), mv.end()), mv.end());
            closure(nfa, mv);
            const uint32_t to = add(std::move(mv));
            out.next[i * size_t(out.classes) + size_t(c)] = to;
        }
    }
    return true;
}

} // namespace logos::peg_gen
