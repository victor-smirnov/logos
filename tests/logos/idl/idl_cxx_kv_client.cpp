// ADR 0064 I4: a C++ client of the Logos server tests/logos/idl/idl_cxx_kv.logos,
// through the header `logos-idl --cxx` generates from that file. Every command
// is built by a generated view class, sent as a document image to the server's C
// entry (in this process), and its reply read back as the method's C++ result.
// Each line printed is checked against tests/logos/idl/idl_cxx_kv.expected; the
// values there are derived by hand from the server's methods (noted per line).
#include "idl_cxx_kv.hpp"

#include <cinttypes>
#include <cstdio>
#include <vector>

extern "C" int64_t idl_kv_serve(const uint64_t* obj, const uint8_t* cmd, size_t len, uint8_t* out, size_t cap);
extern "C" void idl_kv_bootstrap(uint64_t* out);
extern "C" int64_t idl_kv_resets();
extern "C" int64_t idl_kv_served();

namespace {

// The in-process channel: the object's id, all four words, addresses it in the
// server's export table (I6).
class Serve final : public logos::idl::Channel {
public:
    logos::expected<logos::writ::WritCtr> call(const logos::idl::ObjectId& object,
                                               std::span<const uint8_t> command) noexcept override {
        std::vector<uint64_t> out(8192);
        const int64_t n = idl_kv_serve(object.data(), command.data(), command.size(),
                                       reinterpret_cast<uint8_t*>(out.data()), out.size() * 8);
        if (n == -1) return std::unexpected(logos::err(logos::idl::ErrCode::no_command));
        if (n == -2) return std::unexpected(logos::err(logos::idl::ErrCode::no_object));
        if (n == -5) return std::unexpected(logos::err(logos::idl::ErrCode::bad_pipeline));
        if (n < 0) return std::unexpected(logos::err(logos::idl::ErrCode::transport));
        return logos::idl::document_of(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(out.data()), size_t(n)));
    }
};

const char* err_name(const logos::Err& e) {
    if (e.code() == uint64_t(logos::idl::ErrCode::no_command)) return "no_command";
    if (e.code() == uint64_t(logos::idl::ErrCode::no_object)) return "no_object";
    if (e.code() == uint64_t(logos::idl::ErrCode::transport)) return "transport";
    return "other";
}

}  // namespace

int main() {
    Serve ch;
    // The store: the server's bootstrap object, the export table's first.
    logos::idl::ObjectId store_id{};
    idl_kv_bootstrap(store_id.data());
    std::printf("store %" PRIu64 " %" PRIu64 " %" PRIu64 " %#" PRIx64 "\n", store_id[0], store_id[1], store_id[2], store_id[3]);
    idl_kv::Store store(ch, store_id);
    using Users = idl_kv::Container<idl_kv::UsersCfg>;

    // users(): the Ref the server exported, its id word for word (the table's
    // second object, under the same nonce).
    auto r = store.users();
    if (!r) { std::puts("users: failed"); return 1; }
    const auto& id = (*r)->id;
    std::printf("users %" PRIu64 " %" PRIu64 " %" PRIu64 " %#" PRIx64 "\n", id[0], id[1], id[2], id[3]);

    // The container behind the Ref: a generic interface's instance.
    Users users(ch, **r);
    auto show = [](const char* what, const auto& rep) {
        if (!rep) { std::printf("%s error %s\n", what, err_name(rep.error())); return; }
        if (**rep) std::printf("%s %.*s\n", what, int((**rep)->size()), (**rep)->data());
        else std::printf("%s none\n", what);
    };
    show("find 1", users.find(1));                          // "ada"
    show("find 2", users.find(2));                          // none: bob not yet there
    std::printf("upsert 2 %d\n", int(**users.upsert(2, "bob")));    // 1
    show("find 2", users.find(2));                          // "bob"
    std::printf("upsert 3 %d\n", int(**users.upsert(3, "x")));      // 0
    // scan: from*1000 + limit*10 + the output channel's number (0): 7030.
    std::printf("scan %" PRIu64 "\n", **users.scan(7, 3));

    // Every scalar width: 200 - 300 + 4e9 - 5 + 10 + 1.5 + 0.25, negated when t is false.
    std::printf("widths %.2f\n", **store.widths(200, -300, 4000000000u, -5, 10, 1.5f, 0.25, true));
    std::printf("widths %.2f\n", **store.widths(200, -300, 4000000000u, -5, 10, 1.5f, 0.25, false));
    // A string and bytes: h = len("hello") = 5, then h*31 + b for 1, 2, 3 = 149981.
    const uint8_t bytes[] = {1, 2, 3};
    std::printf("echo %" PRIu64 "\n", **store.echo("hello", std::span<const uint8_t>(bytes)));

    // A sequence the client builds in its own document (copied into the command's):
    // 2^60 + (7 - 2^60) + 35 = 42, the first two boxed i64.
    auto own = logos::writ::WritCtr::make(256).get();
    auto xs = logos::idl::Seq<int64_t>::make(own).get();
    (void)xs.push_back(int64_t(1) << 60);
    (void)xs.push_back(7 - (int64_t(1) << 60));
    (void)xs.push_back(35);
    std::printf("sum %" PRId64 "\n", **store.sum(xs));

    // A schema result the server built in its own document: (4, -4, "origin").
    auto o = store.origin(4);
    std::printf("origin %" PRId64 " %" PRId64 " %.*s\n", (*o)->x(), (*o)->y(),
                int((*o)->label()->size()), (*o)->label()->data());

    // A schema argument the client built: 3*3 + 4*4 = 25; without a label, Err.
    auto p = idl_kv::Point::make(own).get();
    (void)p.set_x(3); (void)p.set_y(4); (void)p.set_label(std::string_view("p"));
    auto n = store.norm(p);
    if (**n) std::printf("norm ok %" PRId64 "\n", ***n); else std::printf("norm err %.*s\n", int((*n)->error().size()), (*n)->error().data());
    (void)p.set_label(std::nullopt);
    n = store.norm(p);
    if (**n) std::printf("norm ok %" PRId64 "\n", ***n); else std::printf("norm err %.*s\n", int((*n)->error().size()), (*n)->error().data());

    // A method with no result, twice; the server counts.
    if (!store.reset() || !store.reset()) { std::puts("reset: failed"); return 1; }
    std::printf("resets %" PRId64 "\n", idl_kv_resets());

    // An owned string both ways (I5b): `String` maps to std::string_view.
    auto g = store.greet("ada");
    std::printf("greet %.*s\n", int((*g)->size()), (*g)->data());

    // I6: the container's Ref passed back as an argument (`count`: its upserts,
    // 1 for bob). A second `users` exports the same object: the same id, a
    // second reference. The client's import table releases both in one Release;
    // the container is then gone, and a second release sends nothing.
    logos::idl::Imports imports;
    imports.note(**r);
    auto r2 = store.users();
    imports.note(**r2);
    std::printf("count %" PRId64 "\n", **store.count(**r));                     // 1
    std::printf("same %d received %" PRIu64 "\n", int((**r2).id == id), imports.received(id));   // 1 2
    auto rel = imports.release(ch, id);
    std::printf("release %d\n", int(rel.has_value() && *rel));                  // 1
    std::printf("release again %d\n", int(*imports.release(ch, id)));          // 0: nothing sent
    show("released", users.find(1));                                           // no_object
    std::printf("count %" PRId64 "\n", **store.count(**r));                     // -1: no such object

    // I7: one round trip for `c = store.users(); c.upsert(2, "bob"); store.count(c)`.
    // users() exports the container again (a new id: the old one was released);
    // its upserts of bob go 1 -> 2. Then the same three as calls: 2 -> 3. A
    // pipeline run on a promise that is not its last step is refused locally.
    auto pl = logos::idl::Pipeline::make().value();
    auto pu = idl_kv::Store::Pipe(pl, store_id).users().value();
    (void)Users::Pipe(pl, pu).upsert(2, "bob").value();
    auto pc = idl_kv::Store::Pipe(pl, store_id).count(pu).value();
    auto pr = pl.run(ch, pc);
    std::printf("pipeline %" PRId64 " steps %" PRIu64 "\n", pr ? **pr : -99, pl.size());   // 2 3
    auto r3 = store.users();
    Users u3(ch, **r3);
    (void)u3.upsert(2, "bob");
    std::printf("sequential %" PRId64 " id %" PRIu64 "\n", **store.count(**r3), (**r3).id[0]);   // 3 3
    auto pl2 = logos::idl::Pipeline::make().value();
    auto early = idl_kv::Store::Pipe(pl2, store_id).users().value();
    (void)Users::Pipe(pl2, early).find(1).value();
    auto bad = pl2.run(ch, early);
    std::printf("pipeline early %s\n", bad ? "ran" : (bad.error().code() == uint64_t(logos::idl::ErrCode::bad_pipeline) ? "bad_pipeline" : "other"));

    // A command the object has none of (a container's, sent to the store), and an
    // object there is none of.
    Users wrong(ch, store_id);
    show("misrouted", wrong.find(1));                       // no_command
    Users absent(ch, logos::idl::ObjectId{9, 0, 0, 0});
    show("absent", absent.find(1));                          // no_object

    // The command view reads back what its builder wrote, and refuses another
    // schema's document (its code) and one missing a required field.
    auto doc = logos::writ::WritCtr::make(256).get();
    auto c = idl_kv::Store__echo::make(doc).get();
    std::printf("view partial %d\n", int(idl_kv::Store__echo::view(logos::writ::Object(c.idl_map_.to_anyval(), doc.holder())).has_value()));
    (void)c.set_s(std::string_view("k")); (void)c.set_b(std::span<const uint8_t>(bytes));
    auto v = idl_kv::Store__echo::view(logos::writ::Object(c.idl_map_.to_anyval(), doc.holder()));
    std::printf("view full %d %.*s %zu\n", int(v.has_value()), int(v->s().size()), v->s().data(), v->b().size());
    std::printf("view other %d\n", int(idl_kv::Store__sum::view(logos::writ::Object(c.idl_map_.to_anyval(), doc.holder())).has_value()));
    // ADR 0065 defaults: an `Opts` with nothing written reads every field as its
    // `#[default]` (-1, true, 0.5, `gu"est`), none of them on the wire (keys
    // none); one with every field written reads what was written.
    for (bool set : {false, true}) {
        auto o = store.opts(set);
        const auto& ov = **o;
        std::printf("opts %d: %" PRId64 " %d %g %.*s keys %" PRIx64 "\n", int(set), ov.depth(), int(ov.fast()), ov.ratio(),
                    int(ov.who().size()), ov.who().data(), ov.idl_map_.bitmap());
    }
    // The server's static counter: its initializer 1000 (run by the object's ELF
    // constructor) plus the 30 commands sent above, the absent object's, the
    // Release and the pipeline (one) included.
    std::printf("served %" PRId64 "\n", idl_kv_served());
    return 0;
}
