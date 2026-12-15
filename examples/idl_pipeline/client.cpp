// The pipelining demo's client: walks a social graph held by a Logos server in
// another process, first call by call, then as pipelines (ADR 0064 D7).
//
// Each call that answers a Person answers a Ref to it, so a walk is a chain:
// every call's target is the previous call's result. Call by call, every link is
// a round trip, and every intermediate Ref travels to the client and back. As a
// pipeline, the whole chain is one document and one round trip: a step's target
// (or argument) is a Promise, the index of an earlier step, which the server
// resolves.
//
//   client PORT [--time]     --time: print each walk's wall-clock time too
#include "graph.hpp"
#include "transport.hpp"

#include <logos/reactor/reactor.hpp>
#include <logos/reactor/scheduler.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <print>
#include <string>

using namespace logos::hrpc;
using namespace demo_hrpc;
using logos::idl::Pipeline;
using logos::idl::Promise;
using logos::idl::Ref;
using social::Graph;
using social::Person;

namespace {

bool g_time = false;

const char* err_name(const logos::Err& e) { return error_name(logos::idl::ErrCode(e.code())).data(); }

// Round trips and time of one piece of work.
struct Meter {
    HrpcChannel& ch;
    uint64_t trips0 = ch.round_trips();
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    std::string done() const {
        const uint64_t n = ch.round_trips() - trips0;
        std::string s = std::format("{} round trip{}", n, n == 1 ? "" : "s");
        if (g_time) {
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
            s += std::format(", {:.1f} ms", us / 1000.0);
        }
        return s;
    }
};

// The graph, built in one pipeline: six `add`s, each answering a Promise of a
// Person, then eight `befriend`s whose target and argument are those Promises.
//
//     alice -> bob, carol        bob   -> carol, dave       carol -> erin
//     dave  -> erin, frank       erin  -> alice             frank -> (none)
//
// (Friends are kept in the order they were made: alice.friend(0) is bob.)
void build(HrpcChannel& ch, Graph& g) {
    Meter m{ch};
    auto pl = Pipeline::make().value();
    Graph::Pipe gp(pl, g.id());
    auto alice = gp.add("alice", 31).value();
    auto bob = gp.add("bob", 27).value();
    auto carol = gp.add("carol", 35).value();
    auto dave = gp.add("dave", 42).value();
    auto erin = gp.add("erin", 29).value();
    auto frank = gp.add("frank", 23).value();
    const std::pair<Promise<Ref<Person>>, Promise<Ref<Person>>> edges[] = {
        {alice, bob}, {alice, carol}, {bob, carol}, {bob, dave},
        {carol, erin}, {dave, erin}, {dave, frank}, {erin, alice},
    };
    for (auto& [from, to] : edges) (void)Person::Pipe(pl, from).befriend(to).value();
    auto size = gp.size().value();
    auto r = pl.run(ch, size);
    std::println("build           {} people, 8 friendships: {} steps, {}", r ? **r : -1, pl.size(), m.done());
}

// alice.friend(0).friend(1).friend(0).name(): alice -> bob -> dave -> erin.
void walk_short(HrpcChannel& ch, Graph& g) {
    {
        Meter m{ch};
        Person p(ch, **g.person("alice"));
        p = Person(ch, **p.friend_(0));
        p = Person(ch, **p.friend_(1));
        p = Person(ch, **p.friend_(0));
        auto n = p.name();
        std::println("calls           alice.friend(0).friend(1).friend(0).name() = {}: {}", **n, m.done());
    }
    {
        Meter m{ch};
        auto pl = Pipeline::make().value();
        auto p = Graph::Pipe(pl, g.id()).person("alice").value();
        p = Person::Pipe(pl, p).friend_(0).value();
        p = Person::Pipe(pl, p).friend_(1).value();
        p = Person::Pipe(pl, p).friend_(0).value();
        auto n = Person::Pipe(pl, p).name().value();
        auto r = pl.run(ch, n);
        std::println("pipeline        alice.friend(0).friend(1).friend(0).name() = {}: {}", r ? std::string(**r) : "?", m.done());
    }
}

// Seven hops around the cycle, then an age:
// alice -1-> carol -0-> erin -0-> alice -0-> bob -1-> dave -1-> frank: 23.
void walk_long(HrpcChannel& ch, Graph& g) {
    const int64_t hops[] = {1, 0, 0, 0, 1, 1};
    {
        Meter m{ch};
        Person p(ch, **g.person("alice"));
        for (int64_t i : hops) p = Person(ch, **p.friend_(i));
        std::println("calls           6 hops from alice, age = {}: {}", **p.age(), m.done());
    }
    {
        Meter m{ch};
        auto pl = Pipeline::make().value();
        auto p = Graph::Pipe(pl, g.id()).person("alice").value();
        for (int64_t i : hops) p = Person::Pipe(pl, p).friend_(i).value();
        auto a = Person::Pipe(pl, p).age().value();
        auto r = pl.run(ch, a);
        std::println("pipeline        6 hops from alice, age = {}: {}", r ? **r : -1, m.done());
    }
}

// The first failing step ends the run; the steps before it keep their effects
// (no transaction, as in Cap'n Proto). Here step 1 adds gina, step 2 finds no
// "nobody" (a Ref that names nothing), step 3 calls it: no_object.
void failure(HrpcChannel& ch, Graph& g) {
    auto pl = Pipeline::make().value();
    Graph::Pipe gp(pl, g.id());
    (void)gp.add("gina", 30).value();
    auto nobody = gp.person("nobody").value();
    auto n = Person::Pipe(pl, nobody).friends().value();
    auto r = pl.run(ch, n);
    std::println("failing step    {}; the graph keeps gina: {} people", r ? "ran" : err_name(r.error()), **g.size());

    // A pipeline is run for its LAST step's value: asking for another is refused
    // before anything is sent.
    const uint64_t before = ch.round_trips();
    auto pl2 = Pipeline::make().value();
    auto early = Graph::Pipe(pl2, g.id()).person("alice").value();
    (void)Person::Pipe(pl2, early).name().value();
    auto bad = pl2.run(ch, early);
    std::println("not the last    {}, {} round trips", bad ? "ran" : err_name(bad.error()), ch.round_trips() - before);
}

int run(Session& session) {
    HrpcChannel ch(session);
    auto boot = session.call(kBootstrap, Request::make().value());
    if (!boot || !boot->is_ok()) { std::println("bootstrap failed"); return 1; }
    Graph g(ch, id_of(Bytes::read(boot->result(), boot->doc.holder())));
    std::println("graph           object {}", g.id()[0]);
    build(ch, g);
    walk_short(ch, g);
    walk_long(ch, g);
    failure(ch, g);
    std::println("round trips     {}", ch.round_trips());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s PORT [--time]\n", argv[0]); return 2; }
    const uint16_t port = uint16_t(std::atoi(argv[1]));
    g_time = argc > 2 && std::strcmp(argv[2], "--time") == 0;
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
