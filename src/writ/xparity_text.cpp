// Logos project — https://github.com/victor-smirnov/logos
//
// writ_xparity_text (ADR 0062 R1/R2, D5): the C++ side of the Writ cross-implementation
// battery. The corpus is the stdout of tests/logos/pass/writ_xparity_corpus.logos:
// `<id>\t<kind>\t<text>\t<hex>` lines, the text rendered by Writ/Logos
// `mem.writ.stringify`, the bytes written by Writ/Logos `mem.writ.wbs`. For each value:
//   parse      — Writ/C++ `text_parse` accepts the Logos text;
//   kind       — the parsed root is the Logos value's kind (an int text is not a float);
//   text       — Writ/C++ `stringify` of the parsed document is the same text;
//   bin_decode — Writ/C++ `binary_decode` reads the Logos bytes;
//   bin_kind   — the decoded root is the Logos value's kind;
//   bin_encode — Writ/C++ `binary_encode` of the decoded value is the same bytes;
//   bin_text   — Writ/C++ `stringify` of the decoded value is the Logos text;
//   hash       — Writ/C++ `writ_hash` of the decoded value is the Logos `writ_hash`;
//   eq         — the first decoded value Writ/C++ `writ_equal` holds equal is the one
//                Logos names;
//   rank       — its rank under Writ/C++ `writ_order` among the values Logos ranks is
//                the Logos rank;
//   check      — Writ/C++ `writ_check` gives the Logos verdict.
// Every known difference is a row `<id> <column> <reason>` of the expected-red list.
// The gate passes iff the observed differences ARE that list: a new difference fails,
// and so does a listed one that no longer differs (the list must stay true).
// usage: writ_xparity_text <corpus.expected> <expected_red.txt>

#include <optional>
#include <logos/writ/schema_evo.hpp>
#include <logos/writ/binary_codec.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/image_check.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/semantics.hpp>
#include <logos/writ/stringify.hpp>
#include <logos/writ/text_parser.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/type_doc.hpp>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>

using namespace logos::writ;

static std::string to_hex(const std::vector<uint8_t>& b) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (uint8_t x : b) { s += d[x >> 4]; s += d[x & 15]; }
    return s;
}
static bool from_hex(const std::string& h, std::vector<uint8_t>& out) {
    if (h.size() % 2) return false;
    auto nib = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    for (size_t i = 0; i < h.size(); i += 2) {
        int a = nib(h[i]), b = nib(h[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(uint8_t(a * 16 + b));
    }
    return true;
}

// The kind of a value, named as the Logos corpus names it.
static std::string kind_of(AnyVal v) {
    if (v.is_null()) return "null";
    if (v.is_pod()) {                                     // an int is an int code, as semantics is_int
        const uint8_t c = v.pod_code();
        if (c == tc::WA_BOOL) return "bool";
        return c == tc::WA_I56 || (c >= tc::WT_I8 && c <= tc::WT_U24) ? "int" : "other";
    }
    switch (TypeTag::read_before(v.resolve()).type_code()) {
    case tc::I64: case tc::U64: return "int";
    case tc::F64: case tc::F32: return "float";
    case tc::STRING: return "string";
    case tc::ARRAY: return "array";
    case tc::MAP: return "map";
    default: return "other";
    }
}

// A type document's facts, in the spelling of writ_xparity_corpus's `typedoc`.
std::string hex16(uint64_t x) { char b[17]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)x); return b; }
std::string typedoc_facts(TypeDoc d) {
    std::string o = "kind=" + std::to_string(d.kind());
    o += " uid=" + hex16(d.uid().second) + ":" + hex16(d.uid().first);
    o += " name="; o += d.name();
    if (d.is_sized()) o += " size=" + std::to_string(d.size()) + " align=" + std::to_string(d.align());
    o += " elems=[";
    for (uint64_t i = 0; i < d.elem_count(); ++i) { if (i) o += ","; o += d.elem(i).name(); }
    o += "] args=[";
    for (uint64_t i = 0; i < d.arg_count(); ++i) { if (i) o += ","; o += d.arg(i).name(); }
    o += "]";
    if (d.has_len()) o += " len=" + std::to_string(d.len());
    o += " fields=[";
    for (uint64_t i = 0; i < d.field_count(); ++i) {
        if (i) o += ",";
        o += d.field_name(i); o += ":" + hex16(d.field_type_uid(i).second) + ":" + hex16(d.field_type_uid(i).first);
    }
    o += "] ann=" + std::to_string(d.annotation_count());
    if (d.is_schema()) {   // ADR 0065 W6: key 11
        o += " schema=" + std::to_string(d.schema_code()) + "[";
        for (uint64_t i = 0; i < d.schema_field_count(); ++i) {
            if (i) o += ",";
            o += d.schema_field_name(i);
            o += ":" + std::to_string(d.schema_field_key(i)) + ":" + std::to_string(d.schema_field_presence(i)) + ":";
            o += d.schema_field_type_name(i);
        }
        o += "]";
    }
    return o;
}

// ADR 0065 W6: schema_compat / schema_evolves reasons, spelled as writ_xparity_corpus's `reasons`.
static std::string evo_reasons(const std::vector<std::string>& v) {
    if (v.empty()) return "ok";
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) { if (i) s += " | "; s += v[i]; }
    return s;
}

int main(int argc, char** argv) {
    // argv[3]: the committed Writ/C++ images (tests/writ_xparity/cxx_images.hex), argv[4]: what Writ/Logos
    // reads from them (writ_xparity_cxx_images.expected); `--write-cxx-images` rewrites argv[3].
    const bool write_images = argc == 6 && std::string(argv[5]) == "--write-cxx-images";
    if (argc != 5 && !write_images) {
        std::fprintf(stderr, "usage: %s <corpus.expected> <expected_red.txt> <cxx_images.hex> <cxx_images.expected>"
                             " [--write-cxx-images]\n", argv[0]);
        return 2;
    }
    std::ifstream corpus(argv[1]);
    if (!corpus) { std::fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }

    std::set<std::pair<std::string, std::string>> seen;     // observed (id, column)
    std::string line;
    bool in_stdout = false;
    int values = 0, refusals = 0, parses = 0, typedocs = 0, prettys = 0, edges = 0, schemaevos = 0;
    std::map<std::string, std::string> mut_logos;      // R7f: `<id> <word> <way>` -> `<path>\t<what>`
    long mut_total_logos = -1;
    std::optional<WritCtr> ring_doc;                   // the first EDGE value's image, for `equal ring`
    std::map<std::string, std::vector<uint8_t>> images;   // id -> the Writ/Logos image
    struct Sem { std::string id, hash, eq, rank, check; std::optional<WritCtr> doc; };
    std::vector<std::pair<std::string, std::string>> cxx_images;   // (id, hex) of each value C++ holds
    std::vector<std::pair<std::string, std::string>> texts;        // (id, Writ/Logos text)
    std::vector<Sem> sems;
    while (std::getline(corpus, line)) {
        if (!in_stdout) { in_stdout = line == "stdout:"; continue; }
        std::vector<std::string> f;
        for (size_t at = 0;;) {
            const size_t t = line.find('\t', at);
            f.push_back(line.substr(at, t == std::string::npos ? std::string::npos : t - at));
            if (t == std::string::npos) break;
            at = t + 1;
        }
        if (f.size() == 3 && f[1] == "TYPEDOC") {           // the value's image as a WritStatic blob, through TypeDoc
            std::string got = "(no image)";
            if (auto it = images.find(f[0]); it != images.end()) {
                std::vector<uint64_t> blob(1 + it->second.size() / 8);
                blob[0] = it->second.size();
                std::memcpy(blob.data() + 1, it->second.data(), it->second.size());
                auto sd = writ_static_view(reinterpret_cast<const uint8_t*>(blob.data() + 1));
                got = !sd.has_value() ? "(refused)" : !TypeDoc::of(sd->root()).valid() ? "(not a type document)"
                                                    : typedoc_facts(TypeDoc::of(sd->root()));
            }
            if (got != f[2]) {
                seen.insert({f[0], "typedoc"});
                std::printf("  %-22s typedoc  logos: %s\n  %-22s          c++:   %s\n", f[0].c_str(), f[2].c_str(), "", got.c_str());
            }
            ++typedocs;
            continue;
        }
        if (f.size() == 5 && f[1] == "SCHEMAEVO") {         // ADR 0065 W6: two schema documents' images, compared
            auto doc_of = [&](const std::string& id) -> std::optional<WritCtr> {
                auto it = images.find(id);
                if (it == images.end()) return std::nullopt;
                std::vector<uint64_t> blob(1 + it->second.size() / 8);
                blob[0] = it->second.size();
                std::memcpy(blob.data() + 1, it->second.data(), it->second.size());
                // over_bytes reads in place: keep the bytes alive with the document.
                static std::vector<std::vector<uint64_t>> keep;
                keep.push_back(std::move(blob));
                auto sd = writ_static_view(reinterpret_cast<const uint8_t*>(keep.back().data() + 1));
                if (!sd.has_value()) return std::nullopt;
                return std::move(*sd);
            };
            auto da = doc_of(f[0]), db = doc_of(f[2]);
            std::string c = "(no image)", e = "(no image)";
            if (da && db) {
                TypeDoc ta = TypeDoc::of(da->root()), tb = TypeDoc::of(db->root());
                c = evo_reasons(schema_compat(ta, tb));
                e = evo_reasons(schema_evolves(ta, tb));
            }
            if (c != f[3] || e != f[4]) {
                seen.insert({f[0] + ">" + f[2], "schemaevo"});
                std::printf("  %s > %s schemaevo\n    logos: %s / %s\n    c++:   %s / %s\n", f[0].c_str(), f[2].c_str(),
                            f[3].c_str(), f[4].c_str(), c.c_str(), e.c_str());
            }
            ++schemaevos;
            continue;
        }
        if (f.size() == 6 && f[0] == "MUT") { mut_logos[f[1] + " " + f[2] + " " + f[3]] = f[4] + "\t" + f[5]; continue; }
        if (f.size() == 3 && f[0] == "MUTS") { mut_total_logos = std::stol(f[1]); continue; }
        if (f.size() == 11 && f[0] == "EDGE") {            // R7f: a cyclic or over-deep value, every walker bounded
            const std::string& id = f[1];
            std::optional<WritCtr> own;                        // the value's document: the Logos image, or built here
            if (f[10] == "refused") {
                // Writ/Logos refuses to image it (deeper than its copy bound); build the same chain here.
                if (id != "deep_5000") { seen.insert({id, "edge_image"}); continue; }
                auto d = WritCtr::make(1 << 20);
                AnyVal cur{};
                for (int k = 0; d && k < 5000; ++k) {
                    auto a = d->make_array(1);
                    if (!a || !a->push_back(k == 0 ? AnyVal::pod(1, tc::WA_I56) : cur)) break;
                    cur = a->to_anyval();
                }
                d->set_root(cur);
                own.emplace(std::move(*d));
                if (compactify_root(cur).has_value()) seen.insert({id, "edge_image"});   // Logos refused it: so must C++
            } else if (std::vector<uint8_t> img; !from_hex(f[10], img)) {
                seen.insert({id, "edge_image"}); continue;
            } else {
                auto d = WritCtr::from_bytes(img.data(), img.size());
                if (!d) { seen.insert({id, "edge_image"}); continue; }
                own.emplace(std::move(*d));
            }
            const AnyVal r = own->root();
            const std::string t = stringify_value(r);
            const size_t k = t.size() < 48 ? t.size() : 48;
            char h[17]; std::snprintf(h, sizeof h, "%016llx", (unsigned long long)writ_hash(r));
            auto cl = compactify_root(r);
            const std::string eq_clone = !cl ? "-" : writ_equal(r, cl->root()) ? "1" : "0";
            const AnyVal ring = ring_doc ? ring_doc->root() : r;
            const std::string got[] = {std::to_string(t.size()), t.substr(0, k), t.substr(t.size() - k), h,
                                       writ_check(r) ? "1" : "0", writ_equal(r, r) ? "1" : "0", eq_clone,
                                       writ_equal(r, ring) ? "1" : "0"};
            static const char* const col[] = {"edge_len", "edge_head", "edge_tail", "edge_hash", "edge_check",
                                              "edge_eq_self", "edge_eq_clone", "edge_eq_ring"};
            for (int c = 0; c < 8; ++c)
                if (got[c] != f[2 + c]) {
                    seen.insert({id, col[c]});
                    std::printf("  %-22s %s  logos: %s  c++: %s\n", id.c_str(), col[c], f[2 + c].c_str(), got[c].c_str());
                }
            if (!ring_doc) ring_doc.emplace(std::move(*own));
            ++edges;
            continue;
        }
        if (f.size() == 3 && f[1] == "PRETTY") {            // the pretty text of the value's C++ document
            std::vector<uint8_t> want; std::string got = "(no text)";
            for (auto& [tid, t] : texts)
                if (tid == f[0]) { auto pd = text_parse(t); got = pd.has_value() ? stringify(*pd, StringifyCfg::pretty()) : "(refused)"; }
            if (!from_hex(f[2], want) || got != std::string(want.begin(), want.end())) {
                seen.insert({f[0], "pretty"});
                std::printf("  %-22s pretty  logos:\n%s\n  c++:\n%s\n", f[0].c_str(), std::string(want.begin(), want.end()).c_str(), got.c_str());
            }
            ++prettys;
            continue;
        }
        if (f.size() == 5 && f[1] == "REFUSE") {           // a malformed text: refused at the same byte, same reason
            TextParseError e;
            auto d = text_parse(f[2], &e);
            const std::string pos = d.has_value() ? "-" : std::to_string(e.pos);
            const std::string msg = d.has_value() ? "accepted" : e.msg;
            if (pos != f[3] || msg != f[4]) {
                seen.insert({f[0], "refuse"});
                std::printf("  %-22s refuse  logos: %s %s  c++: %s %s\n", f[0].c_str(), f[3].c_str(), f[4].c_str(),
                            pos.c_str(), msg.c_str());
            }
            ++refusals;
            continue;
        }
        if (f.size() == 5 && f[1] == "PARSE") {            // a text by its bytes (hex): parsed to the same value or refused alike
            std::vector<uint8_t> src;
            if (!from_hex(f[2], src)) { std::fprintf(stderr, "malformed corpus line: %s\n", line.c_str()); return 2; }
            TextParseError e;
            auto d = text_parse(std::string_view(reinterpret_cast<const char*>(src.data()), src.size()), &e);
            const std::string pos = d.has_value() ? "-" : std::to_string(e.pos);
            std::string res;
            if (d.has_value()) {
                auto t = try_stringify(*d);
                res = t.has_value() ? *t : "no text: " + t.error();
            } else {
                res = e.msg;
            }
            if (pos != f[3] || res != f[4]) {
                seen.insert({f[0], "parse"});
                std::printf("  %-22s parse   logos: %s %s  c++: %s %s\n", f[0].c_str(), f[3].c_str(), f[4].c_str(),
                            pos.c_str(), res.c_str());
            }
            ++parses;
            continue;
        }
        if (f.size() != 9) { std::fprintf(stderr, "malformed corpus line: %s\n", line.c_str()); return 2; }
        const std::string &id = f[0], &kind = f[1], &text = f[2], &hex = f[3];
        texts.push_back({id, text});

        // The Writ/Logos document image, read in place by Writ/C++ (ADR 0062 R4c).
        if (std::vector<uint8_t> img; !from_hex(f[8], img)) {
            seen.insert({id, "img_decode"});
        } else {
            images[id] = img;
            auto idoc = WritCtr::from_bytes(img.data(), img.size());
            if (!idoc.has_value()) {
                seen.insert({id, "img_decode"});
            } else {
                const AnyVal r = idoc->root();
                if (const std::string t = stringify_value(r); t != text) {
                    seen.insert({id, "img_text"});
                    std::printf("  %-22s img_text  logos: %s\n  %-22s           c++:   %s\n", id.c_str(), text.c_str(), "", t.c_str());
                }
                if (char h[17]; std::snprintf(h, sizeof h, "%016llx", (unsigned long long)writ_hash(r)), f[4] != h)
                    seen.insert({id, "img_hash"});
                if ((writ_check(r) ? "1" : "0") != f[7]) seen.insert({id, "img_check"});
                if (auto fl = check_image(std::span<const uint8_t>(img)); fl) {      // R7f: a sound image passes
                    seen.insert({id, "img_struct"});
                    std::printf("  %-22s img_struct  %s: %s\n", id.c_str(), fl->path.c_str(), fl->what.c_str());
                }
            }
        }
        sems.push_back(Sem{id, f[4], f[5], f[6], f[7], std::nullopt});
        ++values;

        std::vector<uint8_t> bytes;
        if (!from_hex(hex, bytes)) { std::fprintf(stderr, "malformed hex: %s\n", id.c_str()); return 2; }
        auto bdoc = binary_decode(bytes.data(), bytes.size());
        if (!bdoc.has_value()) {
            seen.insert({id, "bin_decode"});
        } else {
            if (const std::string k = kind_of(bdoc->root()); k != kind) {
                seen.insert({id, "bin_kind"});
                std::printf("  %-22s bin_kind  logos: %s  c++: %s\n", id.c_str(), kind.c_str(), k.c_str());
            }
            if (char h[17]; std::snprintf(h, sizeof h, "%016llx", (unsigned long long)writ_hash(bdoc->root())), sems.back().hash != h) {
                seen.insert({id, "hash"});
                std::printf("  %-22s hash  logos: %s  c++: %s\n", id.c_str(), sems.back().hash.c_str(), h);
            }
            if ((writ_check(bdoc->root()) ? "1" : "0") != sems.back().check) seen.insert({id, "check"});
            if (const std::string t = stringify_value(bdoc->root()); t != text) {
                seen.insert({id, "bin_text"});
                std::printf("  %-22s bin_text  logos: %s\n  %-22s           c++:   %s\n", id.c_str(), text.c_str(), "", t.c_str());
            }
            auto again = binary_encode(*bdoc);
            if (!again.has_value() || to_hex(*again) != hex) {
                seen.insert({id, "bin_encode"});
                std::printf("  %-22s bin_encode  logos: %s\n  %-22s             c++:   %s\n", id.c_str(), hex.c_str(), "",
                            again.has_value() ? to_hex(*again).c_str() : "(refused)");
            }
            {   // the Writ/C++ image of the same document, for Writ/Logos to read
                const Arena& ar = bdoc->arena();
                std::vector<uint8_t> img(ar.head().data(), ar.head().data() + ar.head().used);
                img.resize((img.size() + 7) & ~size_t(7), 0);
                cxx_images.push_back({id, ar.chunk_count() == 1 ? to_hex(img) : std::string("multichunk")});
                if (ar.chunk_count() == 1)                       // R7f: Writ/C++'s own image passes its check
                    if (auto fl = check_image(std::span<const uint8_t>(img)); fl) {
                        seen.insert({id, "cxx_img_struct"});
                        std::printf("  %-22s cxx_img_struct  %s: %s\n", id.c_str(), fl->path.c_str(), fl->what.c_str());
                    }
            }
            sems.back().doc.emplace(std::move(*bdoc));
        }

        auto doc = text_parse(text);
        if (!doc.has_value()) { seen.insert({id, "parse"}); continue; }
        if (const std::string k = kind_of(doc->root()); k != kind) {
            seen.insert({id, "kind"});
            std::printf("  %-22s kind  logos: %s  c++: %s\n", id.c_str(), kind.c_str(), k.c_str());
        }
        const std::string back = stringify(*doc);
        if (back != text) {
            seen.insert({id, "text"});
            std::printf("  %-22s text  logos: %s\n  %-22s       c++:   %s\n", id.c_str(), text.c_str(), "", back.c_str());
        }
    }
    if (values == 0) { std::fprintf(stderr, "empty corpus %s\n", argv[1]); return 2; }

    // eq and rank are relations over the whole corpus: computed once every value is decoded.
    for (size_t i = 0; i < sems.size(); ++i) {
        if (!sems[i].doc) continue;
        const AnyVal v = sems[i].doc->root();
        size_t eq = i;
        for (size_t j = 0; j < i; ++j)
            if (sems[j].doc && writ_equal(sems[j].doc->root(), v)) { eq = j; break; }
        if (std::to_string(eq) != sems[i].eq) {
            seen.insert({sems[i].id, "eq"});
            std::printf("  %-22s eq  logos: %s  c++: %zu\n", sems[i].id.c_str(), sems[i].eq.c_str(), eq);
        }
        if (sems[i].rank == "-") continue;
        long rank = 0; bool refused = false;
        for (size_t k = 0; k < sems.size(); ++k) {
            if (sems[k].rank == "-" || !sems[k].doc) continue;
            auto r = writ_order(sems[k].doc->root(), v);
            if (!r) { refused = true; break; }
            if (*r < 0) ++rank;
        }
        if (refused || std::to_string(rank) != sems[i].rank) {
            seen.insert({sems[i].id, "rank"});
            std::printf("  %-22s rank  logos: %s  c++: %s\n", sems[i].id.c_str(), sems[i].rank.c_str(),
                        refused ? "(refused)" : std::to_string(rank).c_str());
        }
    }

    // Writ/C++ images: the committed file is what this build writes, and Writ/Logos reads each to the text.
    std::string want;
    for (const auto& [id, h] : cxx_images) want += id + "\t" + h + "\n";
    if (write_images) {
        std::ofstream out(argv[3]);
        out << want;
        std::printf("wrote %zu Writ/C++ images to %s\n", cxx_images.size(), argv[3]);
    }
    {
        std::ifstream in(argv[3]);
        std::string have((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (have != want) {
            seen.insert({"cxx_images", "stale"});
            std::printf("  %s is not what this build writes: rerun with --write-cxx-images\n", argv[3]);
        }
    }
    {
        std::ifstream in(argv[4]);
        if (!in) { std::fprintf(stderr, "cannot read %s\n", argv[4]); return 2; }
        std::set<std::string> read_ids;
        bool body = false;
        std::map<std::string, std::string> text_of(texts.begin(), texts.end());
        while (std::getline(in, line)) {
            if (!body) { body = line == "stdout:"; continue; }
            const auto t = line.find('\t');
            if (t == std::string::npos) continue;
            const std::string id = line.substr(0, t), got = line.substr(t + 1);
            read_ids.insert(id);
            if (got != text_of[id]) {
                seen.insert({id, "cxx_img_read"});
                std::printf("  %-22s cxx_img_read  c++ text: %s\n  %-22s               logos read: %s\n", id.c_str(),
                            text_of[id].c_str(), "", got.c_str());
            }
        }
        for (const auto& [id, h] : cxx_images)
            if (!read_ids.count(id)) seen.insert({id, "cxx_img_read"});
    }

    std::ifstream red(argv[2]);
    if (!red) { std::fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
    std::set<std::pair<std::string, std::string>> listed;
    while (std::getline(red, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto a = line.find(' '), b = line.find(' ', a + 1);
        if (a == std::string::npos) { std::fprintf(stderr, "malformed expected-red row: %s\n", line.c_str()); return 2; }
        listed.insert({line.substr(0, a), line.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1)});
    }

    // R7f: every corrupted image of every Logos image, checked by Writ/C++ check_image —
    // the same three corruptions per word, the same fault (or none) as Writ/Logos.
    long mut_total = 0, mut_faults = 0;
    for (const auto& [id, img0] : images) {
        std::vector<uint8_t> img = img0;
        for (size_t w = 0; w < img.size() / 8; ++w)
            for (int way = 0; way < 3; ++way) {
                uint64_t orig; std::memcpy(&orig, img.data() + w * 8, 8);
                const uint64_t m = way == 0 ? orig + 64 : way == 1 ? orig ^ (1ull << 40) : orig + 4;
                std::memcpy(img.data() + w * 8, &m, 8);
                const auto fl = check_image(std::span<const uint8_t>(img));
                std::memcpy(img.data() + w * 8, &orig, 8);
                ++mut_total;
                const std::string key = id + " " + std::to_string(w) + " " + std::to_string(way);
                const std::string got = fl ? fl->path + "\t" + fl->what : "";
                auto it = mut_logos.find(key);
                const std::string want = it == mut_logos.end() ? "" : it->second;
                if (fl) ++mut_faults;
                if (got != want) {
                    seen.insert({id, "mut_check"});
                    std::printf("  %-22s mut %zu/%d  logos: %s  c++: %s\n", id.c_str(), w, way,
                                want.empty() ? "sound" : want.c_str(), got.empty() ? "sound" : got.c_str());
                }
            }
    }
    if (mut_total != mut_total_logos) {
        seen.insert({"MUTS", "mut_total"});
        std::printf("  corrupted images: logos %ld, c++ %ld\n", mut_total_logos, mut_total);
    }
    int bad = 0;
    for (const auto& [id, col] : seen)
        if (!listed.count({id, col})) { std::printf("NEW RED   %s %s\n", id.c_str(), col.c_str()); ++bad; }
    for (const auto& [id, col] : listed)
        if (!seen.count({id, col})) { std::printf("NOW GREEN %s %s (drop the row)\n", id.c_str(), col.c_str()); ++bad; }
    std::printf("writ_xparity_text: %d values, %d refusals, %d parsed texts, %d type documents, %d schema verdicts, %d pretty texts, %d edge values, %ld corrupted images (%ld refused), %zu known differences, %d unexpected\n",
                values, refusals, parses, typedocs, schemaevos, prettys, edges, mut_total, mut_faults, listed.size(), bad);
    return bad ? 1 : 0;
}
