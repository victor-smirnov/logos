// The demo client: a C++ program that talks to the Logos bank in another process.
// It never sees Logos code: it includes bank.hpp, which `logos-idl --cxx`
// generated from bank.logos, and calls the classes there. Each call builds a
// command document, sends it over HRPC (transport.hpp) and reads the reply.
//
//   client PORT
#include "bank.hpp"
#include "transport.hpp"

#include <logos/reactor/reactor.hpp>
#include <logos/reactor/scheduler.hpp>

#include <cstdio>
#include <cstdlib>
#include <print>

using namespace logos::hrpc;
using namespace demo_hrpc;
using logos::idl::Ref;

namespace {

const char* err_name(const logos::Err& e) {
    return error_name(logos::idl::ErrCode(e.code())).data();
}

int run(Session& session) {
    HrpcChannel ch(session);

    // Bootstrap: the one id a client is given; every other object comes from it.
    auto boot = session.call(kBootstrap, Request::make().value());
    if (!boot || !boot->is_ok()) { std::println("bootstrap failed"); return 1; }
    demo::Bank bank(ch, id_of(Bytes::read(boot->result(), boot->doc.holder())));
    std::println("bank            object {}", bank.id()[0]);

    // Each open() exports a new Account on the server and answers a Ref to it.
    demo::Account alice(ch, **bank.open(100));
    demo::Account bob(ch, **bank.open(20));
    std::println("open            alice = object {}, bob = object {}", alice.id()[0], bob.id()[0]);
    std::println("alice.deposit   {}", **alice.deposit(50));                       // 100 + 50

    // Refs go back to the server as arguments: it resolves them to its objects.
    const Ref<demo::Account> a{alice.id()}, b{bob.id()};
    std::println("transfer 70     {}", **bank.transfer(a, b, 70) ? "done" : "refused");      // alice 80, bob 90
    std::println("transfer 1000   {}", **bank.transfer(b, a, 1000) ? "done" : "refused");    // bob holds 90
    std::println("balances        alice {} bob {}", **alice.balance(), **bob.balance());
    std::println("bank.total      {}", **bank.total());                             // 80 + 90

    // A pipeline: three commands, one round trip. The second step's target and
    // the third step's argument are the first step's result, a Ref the client
    // never receives.
    //     c = bank.open(5); c.deposit(10); bank.transfer(c, alice, 15)
    const uint64_t before = ch.round_trips();
    auto pl = logos::idl::Pipeline::make().value();
    auto c = demo::Bank::Pipe(pl, bank.id()).open(5).value();
    (void)demo::Account::Pipe(pl, c).deposit(10).value();
    auto moved = demo::Bank::Pipe(pl, bank.id()).transfer(c, a, 15).value();
    auto pr = pl.run(ch, moved);
    std::println("pipeline        {} steps, {} round trip, transfer {}", pl.size(), ch.round_trips() - before,
                 pr && **pr ? "done" : "refused");
    std::println("alice.balance   {}", **alice.balance());                          // 80 + 15
    std::println("bank.total      {}", **bank.total());                             // 170 + 5 + 10

    // Releasing the last reference drops the account; its money leaves the bank.
    (void)logos::idl::release(ch, bob.id());
    std::println("release bob     bank.total {}", **bank.total());                  // 185 - 90
    auto gone = bob.balance();
    std::println("bob.balance     {}", gone ? "answered" : err_name(gone.error()));
    std::println("round trips     {}", ch.round_trips());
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
        if (!sock) { std::println("client: cannot connect to {}", port); return; }
        Session session(std::move(*sock), SessionSide::Client);
        logos::reactor::Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        if (!session.start()) { std::println("client: session refused"); return; }
        rc = run(session);
        session.close();
    }, "client");
    reactor.run();
    return rc;
}
