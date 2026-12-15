// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R7f: Writ/C++ check_image over the cases of the Writ/Logos fixture
// writ_r7_image_check (a user datatype with and without a hook, images not whole
// words, chains of 4096..4098 arrays), built from the same bytes; its lines are
// compared with that fixture's .expected. Plus the WritCtr overload: a sound
// compactified document passes, a multi-chunk one is "not a single image".
#include <logos/writ/clone.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/image_check.hpp>
#include <logos/writ/text_parser.hpp>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace logos::writ;

namespace {
std::string out;
void put(std::vector<uint8_t>& b, size_t off, uint64_t w) { std::memcpy(b.data() + off, &w, 8); }
void show(const std::string& name, const std::optional<CheckFault>& f) {
    char line[256];
    if (!f) std::snprintf(line, sizeof line, "%s: sound\n", name.c_str());
    else if (f->path.size() > 40) std::snprintf(line, sizeof line, "%s: path of %zu bytes: %s\n", name.c_str(), f->path.size(), f->what.c_str());
    else std::snprintf(line, sizeof line, "%s: %s: %s\n", name.c_str(), f->path.c_str(), f->what.c_str());
    out += line;
}
const char* refuse_200(void*, uint64_t code, const uint8_t*, size_t avail) { return code == 200 && avail >= 8 ? "user datum refused" : nullptr; }
const char* accept_all(void*, uint64_t, const uint8_t*, size_t) { return nullptr; }
std::string slurp(const char* p) { std::ifstream f(p); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::vector<uint8_t> u(24, 0);
    put(u, 0, 16); u[15] = 200; put(u, 16, 42);
    show("user datum, no hook", check_image(u));
    show("user datum, refusing hook", check_image(u, ImageCheckOpts{refuse_200, nullptr}));
    show("user datum, accepting hook", check_image(u, ImageCheckOpts{accept_all, nullptr}));
    show("12 bytes", check_image(std::vector<uint8_t>(12, 0)));
    show("0 bytes", check_image(std::span<const uint8_t>()));
    for (size_t n = 4096; n <= 4098; ++n) {
        std::vector<uint8_t> c(8 + 40 * n, 0);
        put(c, 0, 16);
        for (size_t k = 0; k < n; ++k) {
            const size_t obj = 16 + 40 * k;
            c[obj - 1] = 100;
            put(c, obj, 1); put(c, obj + 8, 1); put(c, obj + 16, 8); put(c, obj + 24, k + 1 < n ? 16 : 259);
        }
        show("chain of " + std::to_string(n), check_image(c));
    }

    // C++-only: the WritCtr overload.
    auto src = text_parse(R"({"a": [1, "two", {"b": null}], "c": 2.5})");
    if (!src) return 3;
    auto imm = compactify(*src);
    if (!imm || check_image(*imm)) { std::printf("FAIL: a compactified document is not sound\n"); return 4; }
    auto multi = WritCtr::make(64);
    for (int i = 0; multi && i < 64; ++i) (void)multi->make_string("long enough to need a second chunk");
    auto mf = check_image(*multi);
    if (!mf || mf->what != "not a single image") { std::printf("FAIL: a multi-chunk document\n"); return 5; }

    const std::string expected = slurp(argv[1]), head = "exit: 0\nstdout:\n";
    if (expected.rfind(head, 0) != 0 || expected.substr(head.size()) != out) {
        std::printf("writ_exerciser_image_check: differs from Writ/Logos\n--- C++:\n%s--- Logos:\n%s", out.c_str(), expected.c_str());
        return 1;
    }
    std::printf("writ_exerciser_image_check: ok, %zu bytes alike\n", out.size());
    return 0;
}
