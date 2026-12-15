// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#include <logos/writ/mem_holder.hpp>
#include <logos/writ/any_val.hpp>
#include <logos/writ/document.hpp>
#include <logos/core/expected.hpp>

namespace logos::writ {

// DeepCopyState — the src→dst dedup map driving clone/compaction (Memoria's
// DeepCopyState). Keyed by the SRC object pointer (src is immutable, never moves);
// the value is the DST object pointer. Breaks cycles + shared subgraphs: an object
// is copied ONCE; later references resolve to the existing dst copy.
//
// This first implementation copies into a NEVER-MOVE (MultiChunk) dst arena, so the
// dst pointers are stable (no realloc) and the map stores them directly — no
// AddrResolver needed. (The single-segment-immutable variant that reallocs the dst
// will swap this map's value for an AddrResolver<void>, re-resolved after each
// alloc; see project_writ_cpp_migration.)
class DeepCopyState {
public:
    explicit DeepCopyState(MemHolder* dst) noexcept : dst_(dst) {}
    // Called before an unmapped object is copied: a non-null result is used
    // (and mapped) in place of a copy.
    using Pre = void* (*)(void* ctx, const uint8_t* src, DeepCopyState& st);
    Pre pre = nullptr;
    void* pre_ctx = nullptr;
    // Nesting of the copy in progress; past kCopyMaxDepth an object is not copied
    // (deep_copy_object returns nullptr, as Writ/Logos compactify refuses past
    // COMPACTIFY_MAX_DEPTH) and `failed` is set: a chain that deep would exhaust the
    // native stack. clone / compactify report `failed` as ErrCode::too_deep.
    static constexpr int kCopyMaxDepth = 4096;
    int  depth  = 0;
    bool failed = false;

    Arena&     arena()  noexcept { return dst_->arena(); }
    MemHolder* holder() noexcept { return dst_; }

    void* resolve(const void* src) const noexcept {
        if (slots_.empty()) return nullptr;
        for (size_t m = slots_.size() - 1, i = hash(src) & m;; i = (i + 1) & m) {
            if (slots_[i].first == src) return slots_[i].second;
            if (!slots_[i].first) return nullptr;
        }
    }
    void map(const void* src, void* dst) {
        if (2 * (n_ + 1) > slots_.size()) grow();
        for (size_t m = slots_.size() - 1, i = hash(src) & m;; i = (i + 1) & m) {
            if (slots_[i].first == src) { slots_[i].second = dst; return; }
            if (!slots_[i].first) { slots_[i] = {src, dst}; ++n_; return; }
        }
    }

private:
    // Open addressing, linear probing; a copy maps one entry per object.
    static size_t hash(const void* p) noexcept {
        uint64_t x = reinterpret_cast<uintptr_t>(p);
        x ^= x >> 33; x *= 0xff51afd7ed558ccdull; x ^= x >> 33;
        return size_t(x);
    }
    void grow() {
        std::vector<std::pair<const void*, void*>> old(slots_.empty() ? 256 : 2 * slots_.size());
        old.swap(slots_);
        n_ = 0;
        for (auto& [s, d] : old)
            if (s) map(s, d);
    }
    MemHolder* dst_;
    std::vector<std::pair<const void*, void*>> slots_;
    size_t n_ = 0;
};

// Deep-copy a tagged object (absolute src ptr) into dedup's arena; returns the dst
// object pointer (nullptr on OOM). Recurses through Ref children with cycle/shared
// dedup. Dispatches per-type on the in-band TypeTag.
void* deep_copy_object(const uint8_t* src_obj, DeepCopyState& dedup) noexcept;

// Deep-copy a value-form AnyVal: null → null, Pod → verbatim, Ref → recurse the
// pointee and return a value-form Ref to the dst copy.
AnyVal deep_copy_anyval(AnyVal src_av, DeepCopyState& dedup) noexcept;

struct ClonedDoc {
    MemHolder* holder;   // a fresh holder (refcount 1 — caller owns + must unref)
    AnyVal     root;     // value-form Ref to the cloned root inside `holder`
};

// clone / compactify — ONE operation: deep-copy the tree reachable from `root` into
// a fresh never-move holder. Only live, reachable objects are copied, so dead space
// in the source is dropped (the compaction effect). `root` must be a value-form
// AnyVal the caller keeps alive (its source holder outlives this call).
[[nodiscard]] logos::expected<ClonedDoc> clone(AnyVal root) noexcept;

// Compactify a whole document into a fresh SINGLE-SEGMENT holder — a rigid,
// relocatable blob. The dst arena is a GROWABLE_SINGLE_CHUNK pre-sized to a safe
// upper bound (2× the source's used bytes + slack) so NO realloc happens during the
// copy (which would dangle the never-move container pointers). The result's
// blob_data()/blob_size() can be dumped and reloaded with WritCtr::from_bytes.
[[nodiscard]] logos::expected<WritCtr> compactify(const WritCtr& src, DeepCopyState::Pre pre = nullptr,
                                                 void* pre_ctx = nullptr) noexcept;

// Compactify the tree reachable from a bare value-form root (no source container
// needed — the root may live in any arena, e.g. a metacall JIT's Rc<Writ>).
// Clone once to measure the live set, then copy right-sized.
[[nodiscard]] logos::expected<WritCtr> compactify_root(AnyVal root) noexcept;

// Hermes compactify(make_immutable, header_size) (ADR 0062 R7d). `front` bytes are
// reserved before the image in its single chunk, for a message header the caller
// writes through framed_span(); `growable` copies into a never-move multi-chunk
// document instead (the mutable variant: live views survive later growth). `res`: the
// resource the result is made with (nullptr = the default; pooled.hpp's compact_small
// passes the document pool's).
struct CompactifyOpts { size_t front = 0; bool growable = false; std::pmr::memory_resource* res = nullptr; };
[[nodiscard]] logos::expected<WritCtr> compactify(const WritCtr& src, const CompactifyOpts& opts) noexcept;

} // namespace logos::writ
