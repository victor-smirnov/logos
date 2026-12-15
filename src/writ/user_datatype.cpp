// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R11g: the user-datatype registry (see logos/writ/user_datatype.hpp).
// Entries are written once under a lock and published by the count; lookups read
// without one.
#include <logos/writ/user_datatype.hpp>
#include <logos/writ/type_tag.hpp>

#include <atomic>
#include <cstring>
#include <mutex>

namespace logos::writ {

namespace {

constexpr size_t kMaxUserDatatypes = 256;

UserDatatype g_types[kMaxUserDatatypes];
std::atomic<size_t> g_count{0};
std::mutex g_lock;

} // namespace

std::expected<void, std::string> register_user_datatype(const UserDatatype& dt) noexcept {
    auto refuse = [&](const char* why) {
        return std::unexpected(std::string("register_user_datatype: ") + why + " (code " + std::to_string(dt.code) + ")");
    };
    if (dt.code < USER_DATATYPE_CODE_BASE || dt.code >= USER_DATATYPE_CODE_LIMIT) return refuse("a code outside the user range");
    if (!dt.name || !*dt.name) return refuse("no name");
    if (!dt.to_text) return refuse("no to_text");
    if (dt.size > 4096) return refuse("a size above 4096");

    std::lock_guard<std::mutex> lk(g_lock);
    size_t n = g_count.load(std::memory_order_relaxed);
    for (size_t i = 0; i < n; i++) {
        if (g_types[i].code == dt.code) return refuse("a code registered before");
    }
    if (n == kMaxUserDatatypes) return refuse("the registry is full");
    g_types[n] = dt;
    g_count.store(n + 1, std::memory_order_release);
    return {};
}

const UserDatatype* find_user_datatype(uint64_t code) noexcept {
    if (code < USER_DATATYPE_CODE_BASE) return nullptr;
    size_t n = g_count.load(std::memory_order_acquire);
    for (size_t i = 0; i < n; i++) {
        if (g_types[i].code == code) return &g_types[i];
    }
    return nullptr;
}

logos::expected<AnyVal> new_user_value(Arena& arena, uint64_t code, const void* bytes) noexcept {
    const UserDatatype* dt = find_user_datatype(code);
    if (!dt) return std::unexpected(logos::err(ErrCode::unknown_type));
    if (dt->size == 0) return std::unexpected(logos::err(ErrCode::invalid_value));
    return new_user_value(arena, code, bytes, dt->size);
}

logos::expected<AnyVal> new_user_value(Arena& arena, uint64_t code, const void* bytes, uint32_t len) noexcept {
    const UserDatatype* dt = find_user_datatype(code);
    if (!dt) return std::unexpected(logos::err(ErrCode::unknown_type));
    if (dt->size ? len != dt->size : len > USER_VALUE_MAX) return std::unexpected(logos::err(ErrCode::invalid_value));
    const size_t head = dt->size ? 0 : USER_VALUE_HEADER;
    LOGOS_TRY(auto* mem, arena.allocate(head + len, 8, TypeTag{code}));
    auto* p = static_cast<uint8_t*>(mem);
    if (head) { std::memcpy(p, &len, 4); std::memset(p + 4, 0, 4); }
    if (len) std::memcpy(p + head, bytes, len);
    AnyVal v;
    v.set_ref(mem);
    return v;
}

std::optional<UserValue> user_value(AnyVal v) noexcept {
    if (!v.is_ref()) return std::nullopt;
    const uint8_t* p = v.resolve();
    const UserDatatype* dt = find_user_datatype(TypeTag::read_before(p).type_code());
    if (!dt) return std::nullopt;
    return user_value_of(*dt, p);
}

} // namespace logos::writ
