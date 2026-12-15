// Logos project — https://github.com/victor-smirnov/logos
//
// HRPC Layer 0 exerciser — basic request-response RPC.

#include <logos/hrpc/hrpc.hpp>
#include <logos/reactor/reactor.hpp>
#include <logos/reactor/scheduler.hpp>
#include <logos/verification/assert.hpp>

#include <logos/writ/type_doc.hpp>

#include <fstream>
#include <map>
#include <print>
#include <string>
#include <vector>

using namespace logos::hrpc;
using namespace logos::reactor;

static constexpr uint16_t kBasePort = 57000;

static const EndpointID kEchoEndpoint = [] {
    EndpointID id{};
    id[0] = 0xEC; id[1] = 0x40;
    return id;
}();

static const EndpointID kPingEndpoint = [] {
    EndpointID id{};
    id[0] = 0xB1; id[1] = 0xD1;
    return id;
}();

// ---------------------------------------------------------------------------
// test_echo_rq — single call, response value matches request value
// ---------------------------------------------------------------------------
static void test_echo_rq() {
    const uint16_t port = kBasePort;
    int32_t result_value = 0;
    Reactor reactor;

    reactor.spawn([&]() {
        auto listener = TcpSocket::listen_on("127.0.0.1", port).get();
        auto conn     = listener.accept().get();

        Session session(std::move(conn), SessionSide::Server);
        session.endpoints().add(kEchoEndpoint,
            [](Context& ctx) noexcept -> Response {
                AnyVal param = ctx.request().get_param(keys::PARAMETERS);
                return Response::ok(param).get();
            }).get();
        session.start().get();
        session.run();
    }, "server");

    reactor.spawn([&]() {
        Session session(TcpSocket::connect_to("127.0.0.1", port).get(), SessionSide::Client);
        Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        session.start().get();

        Request rq = Request::make().get();
        rq.set_param(keys::PARAMETERS, AnyVal::from_value(int32_t(42))).get();
        Response rs = session.call(kEchoEndpoint, std::move(rq)).get();

        LOGOS_ASSERT(rs.is_ok(), "HRPC-SESSION-T01a",
                     "Expected ok response, got error: {}", rs.error_description());
        result_value = rs.result().as_value<int32_t>();
        session.close();
    }, "client");

    reactor.run();

    LOGOS_ASSERT(result_value == 42, "HRPC-SESSION-T01b",
                 "Echo value mismatch: got {}, expected 42", result_value);
    std::println("  [ok] test_echo_rq");
}

// ---------------------------------------------------------------------------
// test_multi_rq — 5 sequential calls on same session
// ---------------------------------------------------------------------------
static void test_multi_rq() {
    const uint16_t port = kBasePort + 1;
    constexpr int N = 5;
    int results[N] = {};
    Reactor reactor;

    reactor.spawn([&]() {
        auto listener = TcpSocket::listen_on("127.0.0.1", port).get();
        auto conn     = listener.accept().get();

        Session session(std::move(conn), SessionSide::Server);
        session.endpoints().add(kEchoEndpoint,
            [](Context& ctx) noexcept -> Response {
                return Response::ok(ctx.request().get_param(keys::PARAMETERS)).get();
            }).get();
        session.start().get();
        session.run();
    }, "server");

    reactor.spawn([&]() {
        Session session(TcpSocket::connect_to("127.0.0.1", port).get(), SessionSide::Client);
        Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        session.start().get();

        for (int i = 0; i < N; ++i) {
            Request rq = Request::make().get();
            rq.set_param(keys::PARAMETERS, AnyVal::from_value(int32_t(i * 10))).get();
            Response rs = session.call(kEchoEndpoint, std::move(rq)).get();

            LOGOS_ASSERT(rs.is_ok(), "HRPC-SESSION-T02a",
                         "Call {} failed: {}", i, rs.error_description());
            results[i] = rs.result().as_value<int32_t>();
        }
        session.close();
    }, "client");

    reactor.run();

    for (int i = 0; i < N; ++i) {
        LOGOS_ASSERT(results[i] == i * 10, "HRPC-SESSION-T02b",
                     "Multi call {}: got {}, expected {}", i, results[i], i * 10);
    }
    std::println("  [ok] test_multi_rq ({} calls)", N);
}

// ---------------------------------------------------------------------------
// test_bidirectional — both sides register endpoints and call each other.
// ---------------------------------------------------------------------------
static void test_bidirectional() {
    const uint16_t port = kBasePort + 2;
    int32_t client_got  = 0;
    int32_t server_called_client_with = 0;
    Reactor reactor;

    reactor.spawn([&]() {
        auto listener = TcpSocket::listen_on("127.0.0.1", port).get();
        auto conn     = listener.accept().get();

        Session session(std::move(conn), SessionSide::Server);

        // Handler calls session.call() → must be green.
        session.endpoints().add(kEchoEndpoint,
            [&server_called_client_with, &session](Context& ctx) noexcept -> Response {
                int32_t client_val =
                    ctx.request().get_param(keys::PARAMETERS).as_value<int32_t>();

                Request ping_rq = Request::make().get();
                ping_rq.set_param(keys::PARAMETERS,
                                  AnyVal::from_value(int32_t(client_val + 1))).get();
                Response ping_rs = session.call(kPingEndpoint, std::move(ping_rq)).get();

                server_called_client_with = client_val + 1;

                if (!ping_rs.is_ok()) return Response::error("ping failed").get();
                return Response::ok(AnyVal::from_value(int32_t(200))).get();
            }).get();

        session.start().get();
        session.run();
    }, "server");

    reactor.spawn([&]() {
        Session session(TcpSocket::connect_to("127.0.0.1", port).get(), SessionSide::Client);

        session.endpoints().add(kPingEndpoint,
            [](Context& ctx) noexcept -> Response {
                return Response::ok(ctx.request().get_param(keys::PARAMETERS)).get();
            }).get();

        Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        session.start().get();

        Request rq = Request::make().get();
        rq.set_param(keys::PARAMETERS, AnyVal::from_value(int32_t(77))).get();
        Response rs = session.call(kEchoEndpoint, std::move(rq)).get();

        LOGOS_ASSERT(rs.is_ok(), "HRPC-SESSION-T03b",
                     "Client->server call failed: {}", rs.error_description());
        client_got = rs.result().as_value<int32_t>();
        session.close();
    }, "client");

    reactor.run();

    LOGOS_ASSERT(server_called_client_with == 78, "HRPC-SESSION-T03c",
                 "server_called_client_with={}, expected 78", server_called_client_with);
    LOGOS_ASSERT(client_got == 200, "HRPC-SESSION-T03d",
                 "client_got={}, expected 200", client_got);
    std::println("  [ok] test_bidirectional");
}

// ---------------------------------------------------------------------------
// test_unknown_endpoint — call to non-registered endpoint returns error
// ---------------------------------------------------------------------------
static void test_unknown_endpoint() {
    const uint16_t port = kBasePort + 3;
    bool got_error = false;
    Reactor reactor;

    reactor.spawn([&]() {
        auto listener = TcpSocket::listen_on("127.0.0.1", port).get();
        auto conn     = listener.accept().get();

        Session session(std::move(conn), SessionSide::Server);
        session.start().get();
        session.run();
    }, "server");

    reactor.spawn([&]() {
        Session session(TcpSocket::connect_to("127.0.0.1", port).get(), SessionSide::Client);
        Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        session.start().get();

        EndpointID unknown = make_random_endpoint_id().get();
        Request rq = Request::make().get();
        Response rs = session.call(unknown, std::move(rq)).get();

        got_error = !rs.is_ok();
        LOGOS_ASSERT(got_error, "HRPC-SESSION-T04a",
                     "Expected error for unknown endpoint, got ok");
        session.close();
    }, "client");

    reactor.run();

    LOGOS_ASSERT(got_error, "HRPC-SESSION-T04b",
                 "test_unknown_endpoint: error flag not set");
    std::println("  [ok] test_unknown_endpoint");
}

// ---------------------------------------------------------------------------
// ADR 0065 W6: SESSION_START schema exchange. The schema type documents are the
// writ_xparity corpus's (tests/writ_xparity/cxx_images.hex, `<id>\t<hex>`): SchV0
// and its versions, one schema code. The server holds schema_v0.
//   schema_v1  (adds an Option field)            → the session starts, calls work;
//   schema_req (makes `n` required, adds `k`)     → the server refuses, with both reasons;
//   schema_retype (code 0 is u64, not i64)        → refused, the reused code named.
// ---------------------------------------------------------------------------
static std::map<std::string, std::vector<uint64_t>> g_images;

static logos::writ::WritCtr image_doc(const std::string& id) {
    auto it = g_images.find(id);
    LOGOS_ASSERT(it != g_images.end(), "HRPC-SESSION-T05img", "no image for the schema document");
    auto sd = logos::writ::writ_static_view(reinterpret_cast<const uint8_t*>(it->second.data() + 1));
    LOGOS_ASSERT(sd.has_value(), "HRPC-SESSION-T05img", "the schema image does not read");
    return std::move(*sd);
}

static void load_images(const char* path) {
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        auto t = line.find('\t');
        if (t == std::string::npos) continue;
        std::string hex = line.substr(t + 1);
        std::vector<uint64_t> blob(2 + hex.size() / 16);
        blob[0] = hex.size() / 2;
        auto* b = reinterpret_cast<uint8_t*>(blob.data() + 1);
        for (size_t i = 0; i + 1 < hex.size(); i += 2) b[i / 2] = uint8_t(std::stoul(hex.substr(i, 2), nullptr, 16));
        g_images[line.substr(0, t)] = std::move(blob);
    }
}

// Returns the client's refusal (empty: the session started and an echo call worked).
static std::string schema_session(uint16_t port, const std::string& client_schema, std::string* server_refusal) {
    std::string refusal;
    bool called = false;
    Reactor reactor;
    auto server_doc = image_doc("schema_v0");
    auto client_doc = image_doc(client_schema);

    reactor.spawn([&]() {
        auto listener = TcpSocket::listen_on("127.0.0.1", port).get();
        auto conn     = listener.accept().get();
        Session session(std::move(conn), SessionSide::Server);
        session.add_schema(logos::writ::TypeDoc::of(server_doc.root()), server_doc.root()).get();
        session.endpoints().add(kEchoEndpoint,
            [](Context& ctx) noexcept -> Response {
                return Response::ok(ctx.request().get_param(keys::PARAMETERS)).get();
            }).get();
        session.start().get();
        session.run();
        *server_refusal = session.refusal();
    }, "server");

    reactor.spawn([&]() {
        Session session(TcpSocket::connect_to("127.0.0.1", port).get(), SessionSide::Client);
        session.add_schema(logos::writ::TypeDoc::of(client_doc.root()), client_doc.root()).get();
        Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        auto st = session.start();
        refusal = session.refusal();
        LOGOS_ASSERT(st.has_value() == refusal.empty(), "HRPC-SESSION-T05a",
                     "start() and refusal() disagree");
        if (!st) return;
        Request rq = Request::make().get();
        rq.set_param(keys::PARAMETERS, AnyVal::from_value(int32_t(7))).get();
        Response rs = session.call(kEchoEndpoint, std::move(rq)).get();
        called = rs.is_ok();
        session.close();
    }, "client");

    reactor.run();
    LOGOS_ASSERT(!refusal.empty() || called, "HRPC-SESSION-T05b", "an accepted session's call failed");
    return refusal;
}

static void test_schema_exchange() {
    std::string srv;
    std::string r = schema_session(kBasePort + 4, "schema_v1", &srv);
    LOGOS_ASSERT(r.empty() && srv.empty(), "HRPC-SESSION-T05c", "a compatible client schema was refused");

    r = schema_session(kBasePort + 5, "schema_req", &srv);
    const std::string want_req =
        "schema 1407374883553280: code 2: `n` is required by one side, and the other may not write it\n"
        "schema 1407374883553280: code 4: `k` is required by one side, and the other may not write it\n";
    if (r != want_req || srv != want_req) std::println("  refusal: [{}] server: [{}]", r, srv);
    LOGOS_ASSERT(r == want_req && srv == want_req, "HRPC-SESSION-T05d", "schema_req: not refused with its reasons");

    r = schema_session(kBasePort + 6, "schema_retype", &srv);
    const std::string want_retype = "schema 1407374883553280: code 0: `id` is i64, `id` is u64\n";
    if (r != want_retype) std::println("  refusal: [{}]", r);
    LOGOS_ASSERT(r == want_retype, "HRPC-SESSION-T05e", "schema_retype: not refused with its reason");
    std::println("  [ok] test_schema_exchange");
}

int main(int argc, char** argv) {
    std::println("=== HRPC exerciser (Layer 0 — basic request-response) ===");
    test_echo_rq();
    test_multi_rq();
    test_bidirectional();
    test_unknown_endpoint();
    if (argc > 1) { load_images(argv[1]); test_schema_exchange(); }
    std::println("=== all tests passed ===");
    return 0;
}
