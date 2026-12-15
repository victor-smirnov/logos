// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R11f: Writ/C++ datatype declarations against two references.
//   argv[1] the corpus of the Writ/Logos fixture writ_datatype_parse_diff (one
//           declaration per line);
//   argv[2] that fixture's .expected (the peg_gen_logos parser and
//           logos.mem.writ.datatype): each line printed the same way must match;
//   argv[3] Memoria's Hermes on the same corpus (tests/logos/pass/
//           writ_datatype_hermes.tsv: input, to_string, to_cxx_string, or input,
//           ERROR/CRASH, message), with a fourth column where Writ differs on
//           purpose: `refused` or `<to_string> <to_cxx_string>` tab-separated.
#include <logos/writ/datatype.hpp>
#include <logos/writ/stringify.hpp>

#include "datatype_parser.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace logos::writ;

static std::string slurp(const char* path) { std::ifstream f(path, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }

static std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t p = 0;
    while (true) {
        size_t q = s.find(sep, p);
        out.push_back(s.substr(p, q == std::string::npos ? std::string::npos : q - p));
        if (q == std::string::npos) break;
        p = q + 1;
    }
    return out;
}

// One corpus line as both sides print it: the tree, then the two spellings.
static std::string render(const std::string& line) {
    datatype::DatatypeParser ps(line);
    auto doc = ps.parse_datatype();
    if (doc.is_null() || doc.root().is_null() || !ps.at_eof()) return "<parse-error>";
    std::string out = stringify_value(doc.root());
    auto dt = datatype::Datatype::parse(line);
    if (!dt) return out + "\n  <refused>";
    return out + "\n  " + dt->to_string() + "\n  " + dt->to_cxx_string();
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    int fails = 0;

    // Against Hermes.
    size_t agreed = 0, diverged = 0;
    for (const std::string& row: split(slurp(argv[3]), '\n')) {
        if (row.empty()) continue;
        auto col = split(row, '\t');
        if (col.size() < 3) { std::printf("bad Hermes row: %s\n", row.c_str()); return 2; }
        auto dt = datatype::Datatype::parse(col[0]);
        std::string got = dt ? dt->to_string() + "\t" + dt->to_cxx_string() : "refused";
        std::string want;
        if (col.size() >= 4) { want = col[3]; for (size_t i = 4; i < col.size(); i++) want += "\t" + col[i]; diverged++; }
        else if (col[1] == "ERROR" || col[1] == "CRASH") { want = "refused"; agreed++; }
        else { want = col[1] + "\t" + col[2]; agreed++; }
        if (got != want) {
            std::printf("Hermes row differs: %s\n  Writ:  %s\n  want:  %s\n", col[0].c_str(), got.c_str(), want.c_str());
            fails++;
        }
    }

    // Against Writ/Logos.
    const std::string corpus = slurp(argv[1]);
    std::string out;
    for (const std::string& line: split(corpus, '\n')) {
        if (line.empty()) continue;
        out += render(line) + "\n";
    }
    const std::string expected = slurp(argv[2]);
    const std::string head = "exit: 0\nstdout:\n";
    if (expected.rfind(head, 0) != 0 || expected.substr(head.size()) != out) {
        std::printf("writ_exerciser_datatype: differs from Writ/Logos\n--- C++:\n%s--- Logos:\n%s", out.c_str(), expected.c_str());
        fails++;
    }

    if (fails) return 1;
    std::printf("writ_exerciser_datatype: %zu Hermes rows agree (%zu differ on purpose); %zu bytes agree with Writ/Logos\n",
                agreed, diverged, out.size());
    return 0;
}
