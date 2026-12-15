// The demo's transport: IDL commands over an HRPC session (ADR 0064 over 0065).
//
// HRPC moves Writ documents between two processes; an IDL command is a Writ
// document too, so the mapping is one HRPC endpoint:
//   kCall       request  PARAMETERS = the command's image (bytes),
//                        OBJECT     = the target's id (32 bytes)
//               response RESULT     = the reply's image (bytes), or an error
//                        whose description names the IDL error
//   kBootstrap  response RESULT     = the bootstrap object's id (32 bytes): where a client starts
#pragma once
#include <logos/hrpc/hrpc.hpp>
#include <logos/idl/runtime.hpp>

#include <cstring>
#include <string_view>
#include <vector>

namespace demo_hrpc {

using logos::hrpc::EndpointID;
using Bytes = logos::idl::Wire<std::span<const uint8_t>>;

inline const EndpointID kCall = [] { EndpointID id{}; id[0] = 0x1d; id[1] = 0x1c; return id; }();
inline const EndpointID kBootstrap = [] { EndpointID id{}; id[0] = 0x1d; id[1] = 0xb0; return id; }();
inline constexpr logos::NamedCode<uint8_t> OBJECT{"OBJECT", 4};

inline std::array<uint8_t, 32> id_bytes(const logos::idl::ObjectId& id) noexcept {
    std::array<uint8_t, 32> b{};
    for (size_t i = 0; i < 32; ++i) b[i] = uint8_t(id[i / 8] >> ((i % 8) * 8));
    return b;
}

inline logos::idl::ObjectId id_of(std::span<const uint8_t> b) noexcept {
    logos::idl::ObjectId id{};
    if (b.size() != 32) return id;
    for (size_t i = 0; i < 32; ++i) id[i / 8] |= uint64_t(b[i]) << ((i % 8) * 8);
    return id;
}

// An image copied to whole, aligned words (what a Writ reader takes).
inline std::vector<uint64_t> words_of(std::span<const uint8_t> b) {
    std::vector<uint64_t> w((b.size() + 7) / 8, 0);
    if (!b.empty()) std::memcpy(w.data(), b.data(), b.size());
    return w;
}

// The IDL errors, as the HRPC error description carries them.
inline std::string_view error_name(logos::idl::ErrCode c) noexcept {
    switch (c) {
        case logos::idl::ErrCode::no_command:   return "no_command";
        case logos::idl::ErrCode::no_object:    return "no_object";
        case logos::idl::ErrCode::bad_pipeline: return "bad_pipeline";
        default:                                return "transport";
    }
}

inline logos::idl::ErrCode error_code(std::string_view s) noexcept {
    if (s == "no_command") return logos::idl::ErrCode::no_command;
    if (s == "no_object") return logos::idl::ErrCode::no_object;
    if (s == "bad_pipeline") return logos::idl::ErrCode::bad_pipeline;
    return logos::idl::ErrCode::transport;
}

// The IDL channel over an HRPC session: one round trip per command (or pipeline).
// The IDL channel over an HRPC session: one round trip per command (or per
// pipeline), counted.
class HrpcChannel final : public logos::idl::Channel {
public:
    explicit HrpcChannel(logos::hrpc::Session& s) noexcept : s_(&s) {}
    uint64_t round_trips() const noexcept { return trips_; }

    logos::expected<logos::writ::WritCtr> call(const logos::idl::ObjectId& object,
                                               std::span<const uint8_t> command) noexcept override {
        ++trips_;
        LOGOS_TRY(auto rq, logos::hrpc::Request::make());
        LOGOS_TRY(auto cmd, Bytes::make(rq.doc.holder(), command));
        LOGOS_TRY(auto obj, Bytes::make(rq.doc.holder(), id_bytes(object)));
        LOGOS_TRY_VOID(rq.set_param(logos::hrpc::keys::PARAMETERS, cmd));
        LOGOS_TRY_VOID(rq.set_param(OBJECT, obj));
        LOGOS_TRY(auto rs, s_->call(kCall, std::move(rq)));
        if (!rs.is_ok()) return std::unexpected(logos::err(error_code(rs.error_description())));
        const auto img = words_of(Bytes::read(rs.result(), rs.doc.holder()));
        return logos::idl::document_of(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(img.data()), img.size() * 8));
    }

private:
    logos::hrpc::Session* s_;
    uint64_t trips_ = 0;
};

}  // namespace demo_hrpc
