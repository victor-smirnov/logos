// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R7e: Writ/C++ path search. Prints the same lines for the same document
// and paths as the Writ/Logos fixture writ_r7_path_search, whose .expected this
// output is compared with (two sides, one answer per path): argv = the document,
// the Logos fixture's .expected.
#include <logos/writ/path.hpp>
#include <logos/writ/stringify.hpp>
#include <logos/writ/text_parser.hpp>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace logos::writ;

static std::string slurp(const char* path) { std::ifstream f(path); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    auto doc = text_parse(slurp(argv[1]));
    if (!doc) return 3;
    const Object root = doc->root_object();
    std::string out;
    char line[512];
    for (const char* p : {"code", "quiz.sport.q1.question", "quiz.sport.q1.options[2]", "list[0].k_2", "list[1]",
                          "missing", "code.deeper", "list[9]", "", ".code", "list[]", "list[0", "quiz..sport", "9lives",
                          "code + 1", "list[0 + 1]", "list[\"k\"]", "len(list)", "list[0u8].k_2", "list[-1]", "2f32", "1e5x", "9lives.x", "list[99999999999999999999]",
                          "quiz[\"odd key\"]", "quiz[\"sp\\x6Frt\"].q1.options[1]", "quiz[\"sport\"][\"q1\"].question", "code[\"x\"]", "list[0][\"k_2\"]", "quiz[\"a\\qb\"]"}) {
        auto r = search(root, p);
        if (!r) std::snprintf(line, sizeof line, "%s = error at %zu\n", p, r.error());
        else if (!*r) std::snprintf(line, sizeof line, "%s = none\n", p);
        else std::snprintf(line, sizeof line, "%s = %s\n", p, (*r)->to_string().c_str());
        out += line;
    }
    const std::string expected = slurp(argv[2]);
    const std::string head = "exit: 0\nstdout:\n";
    if (expected.rfind(head, 0) != 0 || expected.substr(head.size()) != out) {
        std::printf("writ_exerciser_path: differs from Writ/Logos\n--- C++:\n%s--- Logos:\n%s", out.c_str(), expected.c_str());
        return 1;
    }
    std::printf("writ_exerciser_path: ok, %zu bytes alike\n", out.size());
    return 0;
}
