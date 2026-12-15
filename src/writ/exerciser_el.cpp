// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062: Writ/C++ EL. Parses the expression corpus of the Writ/Logos fixture writ_el_parse_diff (one expression per
// line) with the parser peg_gen_cpp generates from el.peg and prints each tree the way the fixture does; the output must
// equal the fixture's .expected, which the peg_gen_logos parser produced. argv = the corpus, the fixture's .expected.
#include <logos/writ/stringify.hpp>

#include "el_parser.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace logos::writ;

static std::string slurp(const char* path) { std::ifstream f(path, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::string all = slurp(argv[1]);
    std::string out;
    for (size_t p = 0; p < all.size();) {
        size_t q = all.find('\n', p);
        if (q == std::string::npos) q = all.size();
        auto doc = make_doc(1u << 16);
        el::ElParser ps(std::string_view(all).substr(p, q - p), doc.get());
        AnyVal root = ps.parse_expr();
        if (!root.is_null() && !ps.at_eof()) root = AnyVal();
        out += root.is_null() ? std::string("<parse-error>") : stringify_value(root);
        out += '\n';
        p = q + 1;
    }
    const std::string expected = slurp(argv[2]);
    const std::string head = "exit: 0\nstdout:\n";
    if (expected.rfind(head, 0) != 0 || expected.substr(head.size()) != out) {
        std::printf("writ_exerciser_el: differs from Writ/Logos\n--- C++:\n%s--- Logos:\n%s", out.c_str(), expected.c_str());
        return 1;
    }
    std::printf("writ_exerciser_el: %zu bytes of trees agree with Writ/Logos\n", out.size());
    return 0;
}
