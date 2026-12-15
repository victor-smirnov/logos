// The schemas demo's OLD client: generated from library_v1.logos, run against
// the v2 server after the v2 client (the same catalog). Fields pair by key, so
// the version difference is harmless both ways:
//   - it writes `shelf` (key 5), which v2 retired: the server never reads it;
//   - it reads books that carry `subtitle` (key 6), which v1 does not know: the
//     key is on the wire, the v1 class simply has no accessor for it;
//   - its queries never give `title_has`, an Option in v2.
//
//   client_v1 PORT
#include "library_v1.hpp"
#include "show.hpp"
#include "transport.hpp"

#include <logos/reactor/reactor.hpp>
#include <logos/reactor/scheduler.hpp>

#include <cstdio>
#include <cstdlib>
#include <print>

using namespace logos::hrpc;
using namespace demo_hrpc;
using logos::idl::Seq;
using logos::writ::WritCtr;

namespace {

int run(Session& session) {
    HrpcChannel ch(session);
    auto boot = session.call(kBootstrap, Request::make().value());
    if (!boot || !boot->is_ok()) { std::println("v1: bootstrap failed"); return 1; }
    lib::Library lib(ch, id_of(Bytes::read(boot->result(), boot->doc.holder())));
    auto own = WritCtr::make(4096).value();

    // A v1 book, with the v1-only shelf: id 4 (the v2 client added 0..3).
    auto b = lib::Book::make(own).value();
    (void)b.set_title(std::string_view("Mort"));
    auto a = Seq<std::string_view>::make(own).value();
    (void)a.push_back(std::string_view("Terry Pratchett"));
    (void)b.set_authors(a);
    auto d = lib::Date::make(own).value();
    (void)d.set_year(1987);
    (void)d.set_month(11);
    (void)b.set_published(d);
    (void)b.set_shelf(int64_t(12));
    std::println("v1 add          id {}, sent keys {}", **lib.add(b), show::keys(b));   // 4; 0 1 2 5

    // Read back: v2 retired key 5, so the shelf was not kept.
    auto m = lib.get(4);
    std::println("v1 get 4        {} ({}-{:02}), shelf {}", (**m)->title(), (**m)->published().year(),
                 (**m)->published().month(), (**m)->shelf() ? std::to_string(*(**m)->shelf()) : "(none)");

    // A v2 book with a subtitle: key 6 is on the wire, v1 has no accessor for it.
    auto g = lib.get(1);
    std::println("v1 get 1        {}, keys {} (6 is v2's subtitle)", (**g)->title(), show::keys(***g));

    auto q = lib::Query::make(own).value();
    (void)q.set_author(std::string_view("Terry Pratchett"));
    std::println("v1 search       {}", show::titles(**lib.search(q)));             // Good Omens, Small Gods, Mort
    std::println("v1 stats        {} books", (**lib.stats()).books());              // 5
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s PORT\n", argv[0]); return 2; }
    const uint16_t port = uint16_t(std::atoi(argv[1]));
    int rc = 1;
    logos::reactor::Reactor reactor;
    reactor.spawn([&]() {
        auto sock = logos::reactor::TcpSocket::connect_to("127.0.0.1", port);
        if (!sock) { std::println("v1: cannot connect to {}", port); return; }
        Session session(std::move(*sock), SessionSide::Client);
        logos::reactor::Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        if (!session.start()) { std::println("v1: session refused"); return; }
        rc = run(session);
        session.close();
    }, "client");
    reactor.run();
    return rc;
}
