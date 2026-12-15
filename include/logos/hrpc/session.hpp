// Logos project — https://github.com/victor-smirnov/logos
//
// HRPC Session — one TCP connection, full-duplex RPC + streaming.
//
// One Session wraps one TcpSocket. The session must be started (start()) and
// then run() must be called from a dedicated fiber to process incoming messages.

#pragma once

#include <logos/writ/schema_evo.hpp>
#include <logos/hrpc/common.hpp>
#include <mutex>
#include <logos/hrpc/schema.hpp>
#include <logos/hrpc/endpoint.hpp>
#include <logos/hrpc/context.hpp>
#include <logos/hrpc/call.hpp>
#include <logos/reactor/tcp_socket.hpp>
#include <logos/reactor/mutex.hpp>
#include <logos/reactor/condition_variable.hpp>

#include <memory>
#include <unordered_map>

namespace logos::hrpc {

// ---------------------------------------------------------------------------
// ActiveContext — server-side active call state (owned by Session).
//
// input_channels[i]:  client writes (CallChannelMessage) → server reads via
//                     Context::pop(). Session::handle_call_channel_msg() feeds
//                     these channels.
// No output_channels here: Context::push() sends directly over the wire.
// ---------------------------------------------------------------------------
struct ActiveContext {
    Context ctx;

    // raw_input_ptrs[i]: raw pointers into the channels owned by ctx.
    // Fed by Session::handle_call_channel_msg() when a CallChannelMessage arrives.
    // Context owns the underlying Channel objects (via unique_ptr).
    std::vector<logos::reactor::Channel<StreamMessage>*> raw_input_ptrs;
};

// ---------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------
class Session {
public:
    // Construct a session from a connected (or accepted) socket.
    Session(logos::reactor::TcpSocket sock, SessionSide side);

    ~Session();

    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&)                 = delete;
    Session& operator=(Session&&)      = delete;

    // --- Configuration ---

    EndpointRegistry& endpoints() noexcept { return endpoints_; }

    // A schema this side reads and writes (ADR 0065 W6): its type document
    // (`<type:S>`, key 11), which must outlive start(). The client sends its
    // schemas in SESSION_START; the server compares each with its own of the same
    // schema code (logos/writ/schema_evo.hpp schema_compat) and refuses the
    // session, with the reasons, if any pair is incompatible. A schema only one
    // side declares is not compared. Call before start() / run().
    logos::expected<void> add_schema(logos::writ::TypeDoc doc, AnyVal root) noexcept;

    // Why the server refused this session's schemas (client: its reasons; server:
    // what it sent); empty when it did not.
    const std::string& refusal() const noexcept { return refusal_; }

    // --- Session lifecycle ---

    // Start the session.  Client sends SESSION_START and waits for server ack.
    // Server waits for SESSION_START then sends its own.
    // Must be called from within a fiber.
    logos::expected<void> start() noexcept;

    // Run the inbound message loop.  Blocks the calling fiber until the session
    // is closed.  Should be called from a dedicated fiber.
    void run() noexcept;

    // Close the session (sends SESSION_CLOSE, marks closed).
    void close() noexcept;

    bool is_closed() const noexcept { return closed_; }

    // --- RPC: synchronous ---

    // Make a synchronous call.  Blocks the current fiber until the response
    // arrives.  Internally uses call_async() + wait().
    logos::expected<Response> call(const EndpointID& endpoint, Request request,
                                   uint16_t input_channels  = 0,
                                   uint16_t output_channels = 0) noexcept;

    // --- RPC: asynchronous ---

    // Submit a call and return immediately.  The caller must call call->wait()
    // to retrieve the response.
    logos::expected<std::shared_ptr<Call>> call_async(
        const EndpointID& endpoint, Request request,
        uint16_t input_channels  = 0,
        uint16_t output_channels = 0) noexcept;

    // --- Wire send helpers (used by Call::push and Context::push) ---

    // Send a channel message over the wire (acquires write_mutex_).
    logos::expected<void> send_channel_message(MessageType type, CallID call_id,
                                               ChannelCode code, StreamMessage msg) noexcept;

private:
    // --- Internal message sending ---

    logos::expected<void> send_raw(const std::vector<uint8_t>& buf) noexcept;

    logos::expected<void> send_message(MessageType type, CallID call_id,
                                       const EndpointID* endpoint = nullptr,
                                       ChannelCode ch_code        = 0,
                                       const Writ* payload   = nullptr) noexcept;

    logos::expected<void> send_return(CallID call_id, Response response) noexcept;

    // --- Inbound message handling ---

    logos::expected<void> handle_message(const MessageHeader& hdr,
                                         const uint8_t* buf,
                                         Writ payload) noexcept;

    logos::expected<void> handle_session_start(const MessageHeader& hdr, Writ payload) noexcept;
    void handle_session_close() noexcept;
    logos::expected<void> handle_call(const MessageHeader& hdr, const uint8_t* buf, Writ payload) noexcept;
    void handle_return(const MessageHeader& hdr, Writ payload) noexcept;
    void handle_call_channel_msg(const MessageHeader& hdr, Writ payload) noexcept;
    void handle_ctx_channel_msg(const MessageHeader& hdr, Writ payload) noexcept;
    void handle_call_close_output(const MessageHeader& hdr) noexcept;
    void handle_ctx_close_output(const MessageHeader& hdr) noexcept;
    void handle_cancel(const MessageHeader& hdr) noexcept;

    // --- State ---

    logos::reactor::TcpSocket sock_;
    SessionSide               side_;

    EndpointRegistry endpoints_;

    // Serializes all writes to sock_.
    std::mutex write_mutex_;

    // Pending client-side calls (keyed by call_id).
    std::unordered_map<CallID, std::shared_ptr<PendingCall>> pending_calls_;
    std::mutex pending_calls_mutex_;

    // Active server-side contexts (keyed by call_id).
    std::unordered_map<CallID, std::shared_ptr<ActiveContext>> contexts_;
    std::mutex contexts_mutex_;

    // SESSION_START negotiation.
    bool                              negotiated_ = false;
    logos::reactor::Mutex             ngt_mutex_;
    logos::reactor::ConditionVariable ngt_cv_;

    // Call ID counter. Client starts at 2 (even), server at 1 (odd).
    // Incremented by 2 per call to keep client/server IDs disjoint.
    CallID call_id_cnt_;

    bool closed_ = false;

    // ADR 0065 W6: this side's schema documents and their shapes.
    std::vector<AnyVal>                   schema_docs_;
    std::vector<logos::writ::SchemaShape> schema_shapes_;
    std::string                           refusal_;

    logos::expected<void> put_schemas(ConnectionMetadata& meta) noexcept;
};

} // namespace logos::hrpc
