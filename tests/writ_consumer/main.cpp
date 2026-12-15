// ADR 0062 R8: an out-of-tree program on the installed Writ/C++ — a Memoria-style
// hrpc round trip: parse, frame with a reserved header (R7d), receive in place,
// check the received image (R7f), search a path (R7e), print compact and pretty,
// parse a Trama template (R10).
#include <logos/writ/clone.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/image_check.hpp>
#include <logos/writ/path.hpp>
#include <logos/writ/stringify.hpp>
#include <logos/writ/text_parser.hpp>
#include <logos/writ/trama.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

using namespace logos::writ;

namespace { struct FreeDeleter { void operator()(uint8_t* p) const noexcept { std::free(p); } }; }

int main() {
    auto src = text_parse(R"({"code": "ok", "args": [1, "two", {"k": 3.5}]})");
    if (!src) return 1;
    auto msg = compactify(*src, CompactifyOpts{.front = 16});
    if (!msg) return 2;
    auto span = msg->framed_span();
    if (!span) return 3;
    auto* raw = static_cast<uint8_t*>(std::malloc(span->size()));
    std::memcpy(raw, span->data(), span->size());
    auto rx = WritCtr::from_buffer(std::unique_ptr<uint8_t[], FreeDeleter>(raw), span->size(), 16);
    if (!rx) return 4;
    if (auto f = check_image(*rx)) { std::printf("refused: %s %s\n", f->path.c_str(), f->what.c_str()); return 5; }
    auto k = search(rx->root_object(), "args[2].k");
    if (!k || !*k || (*k)->as_f64() != 3.5) return 6;
    std::printf("%s\n%s\n", stringify(*rx).c_str(), stringify(*rx, StringifyCfg::pretty()).c_str());
    auto tdoc = make_doc(4096);
    if (trama::parse("{% for a in args %}{{ a }}{% endfor %}", tdoc.get()).is_null()) return 7;
    return 0;
}
