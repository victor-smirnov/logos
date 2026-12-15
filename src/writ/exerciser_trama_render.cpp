// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R10b: Writ/C++ Trama render. Cuts the `trama!` template bodies out of
// the Writ/Logos fixture writ_r10_trama_render (each `resource NAME = trama!(…){`…`}`),
// renders them with the interpreter over the same data (the fixture's .sdn), and
// prints what the fixture prints; the output must equal the fixture's .expected.
// argv = the fixture's .logos, its .sdn, its .expected.
#include <logos/writ/text_parser.hpp>
#include <logos/writ/trama.hpp>

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

using namespace logos::writ;

static std::string slurp(const char* path) { std::ifstream f(path, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }

// NAME -> body of every backtick-bodied `trama!` resource; an escape (`\{ \} \` \\`)
// is one char of the body, as the Logos raw-body capture reads it.
static std::map<std::string, std::string> bodies(const std::string& src) {
    std::map<std::string, std::string> out;
    for (size_t p = src.find("\nresource "); p != std::string::npos; p = src.find("\nresource ", p + 1)) {
        size_t n0 = p + 10, n1 = src.find_first_of(" =", n0);
        size_t open = src.find("){`", n1);
        if (open == std::string::npos) continue;
        size_t b = open + 3, e = b;
        while (e < src.size() && src[e] != '`') {
            if (src[e] == '\\' && e + 1 < src.size() && std::string_view("{}`\\").find(src[e + 1]) != std::string_view::npos) ++e;
            ++e;
        }
        out[src.substr(n0, n1 - n0)] = src.substr(b, e - b);
    }
    return out;
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const auto tpl = bodies(slurp(argv[1]));
    auto data = text_parse(slurp(argv[2]));
    if (!data) return 3;
    const Object root = data->root_object();
    const Object orders = *root.get("orders");

    // The fixture's one module function a template calls.
    trama::Udfs udfs;
    udfs["n_of"] = [](std::span<const trama::Value> a) -> std::expected<trama::Value, trama::Error> {
        if (a.size() != 1 || !std::holds_alternative<std::string>(a[0].v)) return std::unexpected(trama::Error{"n_of", 0});
        return trama::Value{int64_t(std::get<std::string>(a[0].v).size())};
    };

    // label, resource, context: an order (by its key under `orders`) or the root (`n`, `w`).
    struct Case { const char* label; const char* res; const char* order; };
    const Case cases[] = {
        {"receipt1", "receipt", "receipt1"}, {"receipt2", "receipt", "receipt2"}, {"arith", "arith", nullptr},
        {"words", "words", nullptr}, {"scopes", "scopes", nullptr}, {"texts", "texts", nullptr},
        {"indexed", "indexed", "receipt1"}, {"ixnums", "ixnums", nullptr}, {"ixpast", "ixpast", "receipt1"}, {"ixneg", "ixneg", nullptr},
        {"overflow", "overflow", nullptr}, {"divzero", "divzero", nullptr}, {"remzero", "remzero", nullptr}, {"negmin", "negmin", nullptr},
        {"badnum", "badnum", nullptr}, {"bigpow", "bigpow", nullptr}, {"shift", "shift", nullptr}};
    std::string out;
    for (const auto& c : cases) {
        auto it = tpl.find(c.res);
        if (it == tpl.end()) { std::printf("writ_exerciser_trama_render: no resource `%s` in the fixture\n", c.res); return 1; }
        const Object ctx = c.order ? *orders.get(c.order) : root;
        auto r = trama::render(it->second, ctx, &udfs);
        out += "[" + std::string(c.label) + "] " + (r ? *r : "error: " + r.error().what) + "\n";
    }
    // An EL string literal's escape outside Rust's set is refused, as trama! refuses
    // it at compile time (tests/logos/fail/trama_str_lit_unknown_escape_fail); a
    // Rust escape renders.
    {
        auto bad = trama::render("{{ \"a\\qb\" }}", root, &udfs);
        if (bad || bad.error().what.find("an escape outside Rust's set") == std::string::npos) {
            std::printf("writ_exerciser_trama_render: `\\q` in a string literal was not refused (%s)\n",
                        bad ? bad->c_str() : bad.error().what.c_str());
            return 1;
        }
        auto good = trama::render("{{ \"a\\tb\" }}", root, &udfs);
        if (!good || *good != "a\tb") {
            std::printf("writ_exerciser_trama_render: `\\t` in a string literal did not render a tab\n");
            return 1;
        }
    }
    const std::string expected = slurp(argv[3]);
    const std::string head = "exit: 0\nstdout:\n";
    if (expected.rfind(head, 0) != 0 || expected.substr(head.size()) != out) {
        std::printf("writ_exerciser_trama_render: differs from Writ/Logos\n--- C++:\n%s--- Logos:\n%s", out.c_str(), expected.c_str());
        return 1;
    }
    std::printf("writ_exerciser_trama_render: %zu templates render as Writ/Logos renders them\n", std::size(cases));
    return 0;
}
