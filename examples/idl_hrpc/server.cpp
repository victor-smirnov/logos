// The demo server: the Logos bank (bank.logos, compiled to bank.o) behind an HRPC
// session over TCP. This file is only the host: it accepts a connection, runs
// one HRPC session on it, and hands every command document to the Logos side's
// `demo_serve`, which dispatches it to the object it names (logos.mem.idl `call`).
//
//   server PORT [SESSIONS] [DELAY_US]
//       serve SESSIONS clients one after another (0: forever); DELAY_US, when
//       given, is added to every command's round trip: a network's latency on
//       the loopback (../idl_pipeline uses it to show what a pipeline saves)
#include "transport.hpp"

#include <logos/reactor/reactor.hpp>

#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <print>
#include <thread>

extern "C" void demo_bootstrap(uint64_t* out);
extern "C" int64_t demo_serve(const uint64_t* obj, const uint8_t* cmd, size_t len, uint8_t* out, size_t cap);
extern "C" uint64_t demo_objects();
extern "C" void demo_end_session();

using namespace logos::hrpc;
using namespace demo_hrpc;

namespace {

Response fail(std::string_view why) noexcept { return Response::error(why).value(); }

int g_delay_us = 0;

// One IDL command: the request's image to the object its OBJECT names.
Response serve(Context& ctx) noexcept {
    if (g_delay_us > 0) std::this_thread::sleep_for(std::chrono::microseconds(g_delay_us));
    const Request& rq = ctx.request();
    const auto obj = Bytes::read(rq.get_param(OBJECT), rq.doc.holder());
    const auto cmd = words_of(Bytes::read(rq.get_param(keys::PARAMETERS), rq.doc.holder()));
    if (obj.size() != 32) return fail("transport");
    const logos::idl::ObjectId id = id_of(obj);
    std::vector<uint64_t> out(16384);
    const int64_t n = demo_serve(id.data(), reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size() * 8,
                                 reinterpret_cast<uint8_t*>(out.data()), out.size() * 8);
    switch (n) {
        case -1: return fail(error_name(logos::idl::ErrCode::no_command));
        case -2: return fail(error_name(logos::idl::ErrCode::no_object));
        case -5: return fail(error_name(logos::idl::ErrCode::bad_pipeline));
        default: if (n < 0) return fail("transport");
    }
    auto rs = Response::ok().value();
    auto img = Bytes::make(rs.doc.holder(), std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(out.data()), size_t(n)));
    if (!img || !rs.map.put(keys::RESULT, *img)) return fail("transport");
    return rs;
}

Response bootstrap(Context&) noexcept {
    logos::idl::ObjectId id{};
    demo_bootstrap(id.data());
    auto rs = Response::ok().value();
    const auto b = id_bytes(id);
    auto v = Bytes::make(rs.doc.holder(), b);
    if (!v || !rs.map.put(keys::RESULT, *v)) return fail("transport");
    return rs;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s PORT [SESSIONS] [DELAY_US]\n", argv[0]); return 2; }
    const uint16_t port = uint16_t(std::atoi(argv[1]));
    const int sessions = argc > 2 ? std::atoi(argv[2]) : 0;
    g_delay_us = argc > 3 ? std::atoi(argv[3]) : 0;
    int rc = 0;
    logos::reactor::Reactor reactor;
    reactor.spawn([&]() {
        auto listener = logos::reactor::TcpSocket::listen_on("127.0.0.1", port);
        if (!listener) { std::println(stderr, "server: cannot listen on {}", port); rc = 1; return; }
        std::println("server: listening on 127.0.0.1:{}", port);
        std::fflush(stdout);
        for (int k = 0; sessions == 0 || k < sessions; ++k) {
            auto conn = listener->accept();
            if (!conn) { rc = 1; return; }
            Session session(std::move(*conn), SessionSide::Server);
            (void)session.endpoints().add(kCall, serve);
            (void)session.endpoints().add(kBootstrap, bootstrap);
            if (!session.start()) { rc = 1; return; }
            std::println("server: session {} open", k + 1);
            std::fflush(stdout);
            session.run();
            std::println("server: session {} closed holding {} object(s); all released", k + 1, demo_objects());
            std::fflush(stdout);
            demo_end_session();
        }
    }, "server");
    reactor.run();
    return rc;
}
