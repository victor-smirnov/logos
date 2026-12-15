// Logos project — https://github.com/victor-smirnov/logos
#include <logos/writ/user_datatype.hpp>
#include <logos/writ/image_check.hpp>

#include <logos/writ/document.hpp>
#include <logos/writ/semantics.hpp>
#include <logos/writ/type_codes.hpp>

#include <cstring>
#include <unordered_set>

namespace logos::writ {
namespace {

constexpr int kMaxDepth = 4096;

struct Ctx {
    const uint8_t* base;
    size_t         size;
    ImageCheckOpts opts;
    std::unordered_set<size_t> seen;
    std::string    path;
    std::optional<CheckFault> fault;

    bool fail(const char* what) { if (!fault) fault = CheckFault{path.empty() ? "$" : "$" + path, what}; return false; }
    // [off, off + n) inside the image.
    bool in(size_t off, size_t n) const noexcept { return off <= size && n <= size - off; }
    uint64_t u64(size_t off) const noexcept { uint64_t w; std::memcpy(&w, base + off, 8); return w; }
    int64_t  i64(size_t off) const noexcept { return static_cast<int64_t>(u64(off)); }

    // The target offset of a self-relative word at `slot` holding `rel`, or SIZE_MAX.
    size_t target(size_t slot, int64_t rel) const noexcept {
        const int64_t t = static_cast<int64_t>(slot) + rel;
        return (t < 0 || static_cast<uint64_t>(t) >= size) ? SIZE_MAX : static_cast<size_t>(t);
    }

    bool value(size_t slot, int depth);
    bool object(size_t obj, int depth);
    // An out-of-line buffer: the relative pointer at `field`, `n` bytes; its offset in *out.
    bool buffer(size_t field, uint64_t n, size_t* out) {
        if (n == 0) { *out = 0; return true; }
        const int64_t rel = i64(field);
        if (rel == 0) return fail("buffer out of bounds");
        const size_t t = target(field, rel);
        if (t == SIZE_MAX || !in(t, n)) return fail("buffer out of bounds");
        *out = t;
        return true;
    }
    bool child(size_t slot, int depth, const std::string& step) {
        const size_t keep = path.size();
        path += step;
        const bool ok = value(slot, depth + 1);
        path.resize(keep);
        return ok;
    }
};

bool Ctx::value(size_t slot, int depth) {
    const uint64_t w = u64(slot);
    if (w == 0) return true;                                    // null
    if (w & 1) {                                               // a Pod word
        AnyVal av; std::memcpy(&av, &w, 8);
        return writ_check(av) ? true : fail("unknown pod code");
    }
    const size_t t = target(slot, static_cast<int64_t>(w));
    if (t == SIZE_MAX) return fail("ref out of bounds");
    return object(t, depth);
}

bool Ctx::object(size_t obj, int depth) {
    if (depth > kMaxDepth) return fail("nesting deeper than 4096");
    if (obj < 9) return fail("tag out of bounds");             // the 8-byte header, then at least a tag byte
    const uint8_t b = base[obj - 1];
    uint64_t code = 0;
    if (b == 0 || b > 230) return fail("unknown type code");
    if (b <= 222) code = b;
    else {
        const size_t n = size_t(b) - 222;
        if (obj < 9 + n) return fail("tag out of bounds");
        for (size_t i = 0; i < n; ++i) code |= uint64_t(base[obj - 2 - i]) << (i * 8);
    }
    if (code != tc::STRING && obj % 8 != 0) return fail("misaligned ref");   // a string may sit at any byte
    if (!seen.insert(obj).second) return true;                 // shared or cyclic: checked once

    namespace c = tc;
    auto body = [&](size_t n) { return in(obj, n) ? true : fail("body out of bounds"); };
    if (code == c::STRING) {
        if (!in(obj, 1)) return fail("body out of bounds");
        const uint8_t first = base[obj];
        size_t vl = 1; uint64_t len = first;
        if (first >= 249) {
            vl = 1 + size_t(first - 248);
            if (vl > 9 || !in(obj, vl)) return fail("body out of bounds");
            len = 0;
            for (size_t i = 1; i < vl; ++i) len |= uint64_t(base[obj + i]) << ((i - 1) * 8);
        }
        return in(obj + vl, len) ? true : fail("body out of bounds");
    }
    if (code == c::I64 || code == c::U64 || code == c::F32 || code == c::F64) return body(8);
    if (code == c::DECIMAL) return body(16);
    if (code == c::ARRAY) {
        if (!body(24)) return false;
        const uint64_t n = u64(obj), cap = u64(obj + 8);
        if (n > cap) return fail("size past capacity");
        if (cap > size / 8) return fail("buffer out of bounds");
        size_t d; if (!buffer(obj + 16, cap * 8, &d)) return false;
        for (uint64_t i = 0; i < n; ++i)
            if (!child(d + i * 8, depth, "[" + std::to_string(i) + "]")) return false;
        return true;
    }
    if (code == c::MAP) {
        if (!body(24)) return false;
        const int64_t n = i64(obj), cap = i64(obj + 8);
        if (n < 0 || cap < 0 || n > cap) return fail("size past capacity");
        if (uint64_t(cap) > size / 16) return fail("buffer out of bounds");
        size_t d; if (!buffer(obj + 16, uint64_t(cap) * 16, &d)) return false;
        for (int64_t i = 0; i < cap; ++i) {
            const size_t ks = d + size_t(i) * 16;
            const uint64_t kw = u64(ks);
            if (kw == 0) continue;
            if (kw & 1) return fail("map key not a string");
            const size_t kt = target(ks, static_cast<int64_t>(kw));
            if (kt == SIZE_MAX || kt < 9 || base[kt - 1] != c::STRING) return fail("map key not a string");
            if (!object(kt, depth + 1)) return false;
            // the key text, bounds already checked by object()
            const uint8_t first = base[kt];
            size_t vl = 1; uint64_t len = first;
            if (first >= 249) { vl = 1 + size_t(first - 248); len = 0; for (size_t j = 1; j < vl; ++j) len |= uint64_t(base[kt + j]) << ((j - 1) * 8); }
            if (!child(ks + 8, depth, "." + std::string(reinterpret_cast<const char*>(base + kt + vl), len))) return false;
        }
        return true;
    }
    if (code == c::ORDMAP) {   // {count, cap, data, flags}: entries [0, count) all live, keys strings
        if (!body(32)) return false;
        const int64_t n = i64(obj), cap = i64(obj + 8);
        if (n < 0 || cap < 0 || n > cap) return fail("size past capacity");
        if (uint64_t(cap) > size / 16) return fail("buffer out of bounds");
        const uint64_t fl = u64(obj + 24);
        if (fl & ~uint64_t(1)) return fail("unknown ordered map flags");
        size_t d; if (!buffer(obj + 16, uint64_t(cap) * 16, &d)) return false;
        std::string_view prev;
        for (int64_t i = 0; i < n; ++i) {
            const size_t ks = d + size_t(i) * 16;
            const uint64_t kw = u64(ks);
            if (kw == 0 || (kw & 1)) return fail("map key not a string");
            const size_t kt = target(ks, static_cast<int64_t>(kw));
            if (kt == SIZE_MAX || kt < 9 || base[kt - 1] != c::STRING) return fail("map key not a string");
            if (!object(kt, depth + 1)) return false;
            const uint8_t first = base[kt];
            size_t vl = 1; uint64_t len = first;
            if (first >= 249) { vl = 1 + size_t(first - 248); len = 0; for (size_t j = 1; j < vl; ++j) len |= uint64_t(base[kt + j]) << ((j - 1) * 8); }
            const std::string_view k(reinterpret_cast<const char*>(base + kt + vl), len);
            if ((fl & 1) && i && (prev.size() > k.size() || (prev.size() == k.size() && prev >= k)))
                return fail("ordered map keys not in jsonb order");
            prev = k;
            if (!child(ks + 8, depth, "." + std::string(k))) return false;
        }
        return true;
    }
    if (code == c::TINYMAP) {
        if (!body(24)) return false;
        const uint64_t h = u64(obj);
        const uint64_t bm = h & ((1ull << 52) - 1), cap = (h >> 52) & 0x3F, n = (h >> 58) & 0x3F;
        if (n > cap || uint64_t(__builtin_popcountll(bm)) != n) return fail("size past capacity");
        size_t d; if (!buffer(obj + 16, cap * 8, &d)) return false;
        uint64_t pos = 0;
        for (uint64_t k = 0; k < 52; ++k)
            if (bm & (1ull << k)) { if (!child(d + pos * 8, depth, "<" + std::to_string(k) + ">")) return false; ++pos; }
        return true;
    }
    if (code >= c::ARRAY_U8 && code <= c::ARRAY_F64) {
        if (!body(24)) return false;
        const uint64_t n = u64(obj), cap = u64(obj + 8);
        if (n > cap) return fail("size past capacity");
        const uint64_t w = (code == c::ARRAY_U8 || code == c::ARRAY_I8) ? 1
                         : (code == c::ARRAY_U16 || code == c::ARRAY_I16) ? 2
                         : (code == c::ARRAY_U32 || code == c::ARRAY_I32 || code == c::ARRAY_F32) ? 4 : 8;
        if (cap > size / w) return fail("buffer out of bounds");
        size_t d; return buffer(obj + 16, cap * w, &d);
    }
    if (code >= c::MAP_I32 && code <= c::MAP_U64) {
        if (!body(32)) return false;
        const int64_t n = i64(obj), cap = i64(obj + 8);
        if (n < 0 || cap < 0 || n > cap) return fail("size past capacity");
        const uint64_t kw = (code == c::MAP_I32 || code == c::MAP_U32) ? 4 : 8;
        if (uint64_t(cap) > size / 8) return fail("buffer out of bounds");
        size_t dk, dv;
        if (!buffer(obj + 16, uint64_t(cap) * kw, &dk) || !buffer(obj + 24, uint64_t(cap) * 8, &dv)) return false;
        for (int64_t i = 0; i < n; ++i)
            if (!child(dv + size_t(i) * 8, depth, "{" + std::to_string(i) + "}")) return false;
        return true;
    }
    if (code == c::TYPEDVALUE) {
        if (!body(24)) return false;
        static const char* const f[] = {".type", ".params", ".init"};
        for (int i = 0; i < 3; ++i) if (!child(obj + size_t(i) * 8, depth, f[i])) return false;
        return true;
    }
    if (code == c::PARAMETER) {
        if (!body(16)) return false;
        const uint64_t nw = u64(obj);
        const size_t nt = (nw == 0 || (nw & 1)) ? SIZE_MAX : target(obj, static_cast<int64_t>(nw));
        if (nt == SIZE_MAX || nt < 9 || base[nt - 1] != c::STRING) {
            path += ".name"; fail("parameter name not a string"); return false;
        }
        return child(obj, depth, ".name") && child(obj + 8, depth, ".value");
    }
    if (code == c::ROW) {
        if (!body(8)) return false;
        const uint64_t a0 = u64(obj);
        const int64_t span = int64_t((a0 >> 48) & 0xFFFF);
        const int64_t atoms = span <= 48 ? 1 : 1 + ((span - 48) + 63) / 64;
        if (!body(size_t(atoms) * 8)) return false;
        int64_t count = __builtin_popcountll(a0 & 0x0000FFFFFFFFFFFFull);
        for (int64_t k = 1; k < atoms; ++k) count += __builtin_popcountll(u64(obj + size_t(k) * 8));
        if (!body(size_t(atoms + count) * 8)) return false;
        int64_t pos = 0;
        for (int64_t col = 0; col < span; ++col) {
            const int64_t k = col < 48 ? 0 : 1 + (col - 48) / 64;
            const uint64_t bit = 1ull << (col < 48 ? col : (col - 48) % 64);
            if (u64(obj + size_t(k) * 8) & bit) {
                if (!child(obj + size_t(atoms + pos) * 8, depth, "(" + std::to_string(col) + ")")) return false;
                ++pos;
            }
        }
        return true;
    }
    if (const UserDatatype* dt = find_user_datatype(code)) {   // registered (ADR 0062 R11g)
        uint32_t len = dt->size;
        size_t at = obj;
        if (dt->size == 0) {   // { len, 0 } then the bytes: bounded before `check` reads them
            if (!body(USER_VALUE_HEADER)) return false;
            uint32_t zero;
            std::memcpy(&len, base + obj, 4); std::memcpy(&zero, base + obj + 4, 4);
            if (zero != 0 || len > USER_VALUE_MAX) return fail("user value header");
            at = obj + USER_VALUE_HEADER;
        }
        if (!in(at, len)) return fail("body out of bounds");
        const char* why = dt->check ? dt->check(base + at, len) : nullptr;
        return why ? fail(why) : true;
    }
    if (code >= 129) {                                         // a user datatype: the hook, or opaque
        if (!opts.hook) return true;
        const char* why = opts.hook(opts.hook_ctx, code, base + obj, size - obj);
        return why ? fail(why) : true;
    }
    return fail("unknown type code");
}

} // namespace

std::optional<CheckFault> check_image(std::span<const uint8_t> image, const ImageCheckOpts& opts) noexcept {
    if (image.size() < 8 || image.size() % 8 != 0) return CheckFault{"$", "image not whole words"};
    Ctx c{image.data(), image.size(), opts, {}, {}, std::nullopt};
    c.value(0, 0);
    return c.fault;
}

std::optional<CheckFault> check_image(const WritCtr& doc, const ImageCheckOpts& opts) noexcept {
    if (doc.arena().chunk_count() != 1) return CheckFault{"$", "not a single image"};
    return check_image(std::span<const uint8_t>(doc.blob_data(), doc.blob_size()), opts);
}

} // namespace logos::writ
