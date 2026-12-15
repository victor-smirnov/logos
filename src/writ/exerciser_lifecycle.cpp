// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R7d (D4, U11): container lifecycle in place of Hermes, the way Memoria's
// hrpc frames a message (hrpc_impl_session_base.hpp send_message / extract_ctr):
// compactify with `front` bytes reserved before the image, the header written there
// through framed_span(), the whole block sent; the receiver owns the buffer and
// reads the document in place from header_size (from_buffer). Plus memory_size,
// minimum_ctr_size and the growable (mutable) compactify.

#include <logos/writ/clone.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/stringify.hpp>
#include <logos/writ/text_parser.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

using namespace logos::writ;

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

namespace {
struct MessageHeader { uint64_t magic; uint64_t size; uint64_t session; };   // the shape of hrpc's framing header
struct FreeDeleter { void operator()(uint8_t* p) const noexcept { std::free(p); } };
}

int main() {
    const std::string text = R"({"op": "get", "args": [1, "two", {"k": 3.5}]})";
    auto src = text_parse(text);
    CHECK(src.has_value(), 1);
    const std::string canon = stringify(*src);                     // map keys in byte order (U1)

    // Sender: compactify(true, header_size) + span(): one block, header then image.
    const size_t hs = sizeof(MessageHeader);
    auto imm = compactify(*src, CompactifyOpts{.front = hs});
    CHECK(imm.has_value(), 2);
    auto span = imm->framed_span();
    CHECK(span.has_value() && span->size() > hs, 3);
    for (size_t i = 0; i < hs; ++i) CHECK((*span)[i] == 0, 4);                       // the front starts zeroed
    auto* mh = new (span->data()) MessageHeader{0x48524543u, span->size(), 7};        // written in place
    CHECK(stringify(*imm) == canon, 5);                                                // the image is untouched by it

    // The block on the wire: a malloc'd buffer the receiver owns.
    auto* raw = static_cast<uint8_t*>(std::malloc(span->size()));
    std::memcpy(raw, span->data(), span->size());
    const size_t msg_size = mh->size;

    // Receiver: from_buffer(std::move(buffer), message_size, header_size).
    auto rx = WritCtr::from_buffer(std::unique_ptr<uint8_t[], FreeDeleter>(raw), msg_size, hs);
    CHECK(rx.has_value(), 6);
    CHECK(stringify(*rx) == canon, 7);
    CHECK(reinterpret_cast<const MessageHeader*>(rx->blob_data() - hs)->session == 7, 8);   // read in place, no copy
    CHECK(rx->maybe_root()->get("args")->at(2)->get("k")->as_f64() == 3.5, 9);

    // A message shorter than header + minimum_ctr_size, or an unaligned image, is refused.
    CHECK(WritCtr::minimum_ctr_size() == 8, 10);
    auto* tiny = static_cast<uint8_t*>(std::malloc(hs + 4));
    CHECK(!WritCtr::from_buffer(std::unique_ptr<uint8_t[], FreeDeleter>(tiny), hs + 4, hs).has_value(), 11);
    auto* odd = static_cast<uint8_t*>(std::malloc(64));
    CHECK(!WritCtr::from_buffer(std::unique_ptr<uint8_t[], FreeDeleter>(odd), 64, 3).has_value(), 12);

    // A document in more than one chunk has no single framed block.
    auto multi = WritCtr::make(64);
    CHECK(multi.has_value(), 13);
    for (int i = 0; i < 64; ++i) CHECK(multi->make_string("a string long enough to need a second chunk").has_value(), 14);
    CHECK(multi->arena().chunk_count() > 1 && !multi->framed_span().has_value(), 15);

    // memory_size: bytes held, front included; at least what is used.
    CHECK(imm->memory_size() >= span->size() && multi->memory_size() >= multi->arena_checkpoint(), 16);

    // compactify(false): a never-move multi-chunk copy that keeps growing under live views.
    auto mut = compactify(*src, CompactifyOpts{.growable = true});
    CHECK(mut.has_value() && stringify(*mut) == canon, 17);
    MaybeObject args = mut->maybe_root()->get("args");
    for (int i = 0; i < 200; ++i) CHECK(mut->make_string("grow past the first chunk").has_value(), 18);
    CHECK(args->at(1)->as_str() == std::string_view("two"), 19);

    std::printf("writ_exerciser_lifecycle: ok\n");
    return 0;
}
