// Logos project — https://github.com/victor-smirnov/logos

#include <logos/writ/user_datatype.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/type_tag.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/ordered_map.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/typed_array.hpp>
#include <logos/writ/map.hpp>
#include <logos/writ/compound_types.hpp>
#include <logos/writ/row.hpp>

#include <cstring>
#include <vector>

namespace logos::writ {

// Clone a typed primitive array (plain elements — no Ref recursion).
template <typename T>
static void* clone_typed_array(const uint8_t* src_obj, DeepCopyState& dedup) noexcept {
    auto* s = reinterpret_cast<const TypedArray<T>*>(src_obj);
    uint64_t n = s->size();
    // One allocation of exactly n, one memcpy, nothing zeroed first (W1, W2).
    auto r = TypedArray<T>::create_from(dedup.arena(), s->data(), n);
    if (!r) return nullptr;
    TypedArray<T>* d = *r;
    dedup.map(src_obj, d);
    return d;
}

// Clone a dense int-keyed map (plain keys, Ref-recursed values).
template <typename K>
static void* clone_typed_map(const uint8_t* src_obj, DeepCopyState& dedup) noexcept {
    auto* s = reinterpret_cast<const TypedMap<K>*>(src_obj);
    auto r = TypedMap<K>::create(dedup.arena(), s->capacity() ? s->capacity() : 1);
    if (!r) return nullptr;
    TypedMap<K>* d = *r;
    dedup.map(src_obj, d);
    s->for_each([&](K key, AnyVal val) { d->put(key, deep_copy_anyval(val, dedup)); });
    return d;
}

AnyVal deep_copy_anyval(AnyVal src_av, DeepCopyState& dedup) noexcept {
    if (src_av.is_null()) return AnyVal::null();
    if (src_av.is_pod())  return src_av;                   // Pod: position-independent
    void* dst = deep_copy_object(src_av.resolve(), dedup); // Ref: recurse the pointee
    if (!dst) { dedup.failed = true; return AnyVal::null(); }
    AnyVal r; r.set_ref(dst); return r;
}

namespace {
void* copy_object(const uint8_t* src_obj, DeepCopyState& dedup) noexcept;
}

void* deep_copy_object(const uint8_t* src_obj, DeepCopyState& dedup) noexcept {
    if (void* d = dedup.resolve(src_obj)) return d;        // already copied (cycle/shared)
    if (dedup.depth >= DeepCopyState::kCopyMaxDepth) { dedup.failed = true; return nullptr; }
    ++dedup.depth;
    void* d = copy_object(src_obj, dedup);
    --dedup.depth;
    if (!d) dedup.failed = true;
    return d;
}

namespace {
void* copy_object(const uint8_t* src_obj, DeepCopyState& dedup) noexcept {
    if (dedup.pre)
        if (void* d = dedup.pre(dedup.pre_ctx, src_obj, dedup)) { dedup.map(src_obj, d); return d; }

    Arena&   dst  = dedup.arena();
    uint64_t code = TypeTag::read_before(src_obj).type_code();

    switch (code) {
    case tc::STRING: {
        auto* s = reinterpret_cast<const ArenaString*>(src_obj);
        auto r = ArenaString::create(dst, s->view());
        if (!r) return nullptr;
        dedup.map(src_obj, *r);
        return *r;
    }
    case tc::ARRAY: {
        auto* s = reinterpret_cast<const ObjectArray*>(src_obj);
        uint64_t n = s->size();
        auto r = ObjectArray::create(dst, n ? n : 1);
        if (!r) return nullptr;
        ObjectArray* d = *r;
        dedup.map(src_obj, d);                             // map BEFORE recursing (cycles)
        for (uint64_t i = 0; i < n; ++i)
            (void)d->push_back(deep_copy_anyval(s->get(i), dedup), dst);
        return d;
    }
    case tc::MAP: {
        auto* s = reinterpret_cast<const ObjectMap*>(src_obj);
        auto r = ObjectMap::create(dst, s->size() ? s->size() * 2 : 8);
        if (!r) return nullptr;
        ObjectMap* d = *r;
        dedup.map(src_obj, d);
        s->for_each([&](std::string_view key, AnyVal val) {
            (void)d->put(key, deep_copy_anyval(val, dedup), dst);
        });
        return d;
    }
    case tc::ORDMAP: {   // stored order and flags kept: entries copied in order, no re-sort
        auto* s = reinterpret_cast<const OrderedMap*>(src_obj);
        auto r = OrderedMap::create(dst, s->size() ? s->size() : 1, s->flags());
        if (!r) return nullptr;
        OrderedMap* d = *r;
        dedup.map(src_obj, d);
        s->for_each([&](std::string_view key, AnyVal val) {
            (void)d->put(key, deep_copy_anyval(val, dedup), dst);
        });
        return d;
    }
    case tc::TINYMAP: {
        auto* s = reinterpret_cast<const TinyObjectMap*>(src_obj);
        auto r = TinyObjectMap::create(dst, s->capacity());
        if (!r) return nullptr;
        TinyObjectMap* d = *r;
        d->set_schema_type_code(s->schema_type_code());   // carry node-class discriminator
        dedup.map(src_obj, d);
        for (uint8_t k = 0; k < TinyObjectMap::MAX_KEYS; ++k)
            if (s->has_key(k))
                (void)d->put(k, deep_copy_anyval(s->get(k), dedup), dst);
        return d;
    }
    // Boxed wide scalars — 8-byte leaf objects, no internal Refs → verbatim copy.
    case tc::I64: case tc::U64: case tc::F32: case tc::F64: {
        auto a = dst.allocate_uninit(8, 8, TypeTag{code});   // memcpy'd whole below (W2)
        if (!a) return nullptr;
        std::memcpy(*a, src_obj, 8);
        dedup.map(src_obj, *a);
        return *a;
    }
    // Decimal — fixed POD leaf, no Refs → verbatim copy.
    case tc::DECIMAL: {
        auto a = dst.allocate_uninit(sizeof(Decimal), alignof(Decimal), TypeTag{code});   // memcpy'd whole below (W2)
        if (!a) return nullptr;
        std::memcpy(*a, src_obj, sizeof(Decimal));
        dedup.map(src_obj, *a);
        return *a;
    }
    // TypedValue / Parameter — fixed objects of at-rest AnyVal words → recurse each.
    case tc::TYPEDVALUE: {
        auto* s = reinterpret_cast<const TypedValue*>(src_obj);
        AnyVal tn = s->type_name, pa = s->params, in = s->init;   // by-value re-anchor
        auto r = TypedValue::create(dst, AnyVal::null(), AnyVal::null(), AnyVal::null());
        if (!r) return nullptr;
        TypedValue* d = *r;
        dedup.map(src_obj, d);
        d->type_name = deep_copy_anyval(tn, dedup);
        d->params    = deep_copy_anyval(pa, dedup);
        d->init      = deep_copy_anyval(in, dedup);
        return d;
    }
    case tc::ROW: {
        // The presence atoms are plain bits; every value slot is re-anchored.
        auto* s = reinterpret_cast<const Row*>(src_obj);
        const int64_t m = s->atoms(), n = s->count();
        std::vector<uint64_t> atoms(s->atom_words(), s->atom_words() + m);
        std::vector<AnyVal> vals(s->slots(), s->slots() + n);    // by-value re-anchor
        auto r = Row::create(dst, atoms.data(), m);
        if (!r) return nullptr;
        Row* d = *r;
        dedup.map(src_obj, d);
        for (int64_t i = 0; i < n; ++i) d->slots()[i] = deep_copy_anyval(vals[i], dedup);
        return d;
    }
    case tc::PARAMETER: {
        auto* s = reinterpret_cast<const Parameter*>(src_obj);
        AnyVal nm = s->name, vl = s->value;
        auto r = Parameter::create(dst, AnyVal::null(), AnyVal::null());
        if (!r) return nullptr;
        Parameter* d = *r;
        dedup.map(src_obj, d);
        d->name  = deep_copy_anyval(nm, dedup);
        d->value = deep_copy_anyval(vl, dedup);
        return d;
    }
    // Typed primitive arrays (ArrayU8..ArrayF64) — plain elements.
    case tc::ARRAY_U8:  return clone_typed_array<uint8_t>(src_obj, dedup);
    case tc::ARRAY_U16: return clone_typed_array<uint16_t>(src_obj, dedup);
    case tc::ARRAY_U32: return clone_typed_array<uint32_t>(src_obj, dedup);
    case tc::ARRAY_U64: return clone_typed_array<uint64_t>(src_obj, dedup);
    case tc::ARRAY_I8:  return clone_typed_array<int8_t>(src_obj, dedup);
    case tc::ARRAY_I16: return clone_typed_array<int16_t>(src_obj, dedup);
    case tc::ARRAY_I32: return clone_typed_array<int32_t>(src_obj, dedup);
    case tc::ARRAY_I64: return clone_typed_array<int64_t>(src_obj, dedup);
    case tc::ARRAY_F32: return clone_typed_array<float>(src_obj, dedup);
    case tc::ARRAY_F64: return clone_typed_array<double>(src_obj, dedup);
    // Dense int-keyed maps (MapI32..MapU64).
    case tc::MAP_I32: return clone_typed_map<int32_t>(src_obj, dedup);
    case tc::MAP_U32: return clone_typed_map<uint32_t>(src_obj, dedup);
    case tc::MAP_I64: return clone_typed_map<int64_t>(src_obj, dedup);
    case tc::MAP_U64: return clone_typed_map<uint64_t>(src_obj, dedup);
    default:
        // A registered user datatype: its bytes (ADR 0062 R11g).
        if (const UserDatatype* dt = find_user_datatype(code)) {
            const size_t sz = user_object_size(*dt, src_obj);
            auto a = dst.allocate_uninit(sz, 8, TypeTag{code});   // memcpy'd whole below (W2)
            if (!a) return nullptr;
            std::memcpy(*a, src_obj, sz);
            dedup.map(src_obj, *a);
            return *a;
        }
        return nullptr;   // unknown tag — caller treats a null dst as a copy failure
    }
}
} // namespace

logos::expected<ClonedDoc> clone(AnyVal root) noexcept {
    LOGOS_TRY(auto* holder, MemHolder::make());
    DeepCopyState dedup(holder);
    AnyVal new_root = deep_copy_anyval(root, dedup);
    if (dedup.failed) { holder->unref(); return std::unexpected(logos::err(ErrCode::too_deep)); }
    return ClonedDoc{holder, new_root};
}

logos::expected<WritCtr> compactify_root(AnyVal root) noexcept {
    // No source container to size from (the root may live in any arena —
    // e.g. a metacall JIT's Rc<Writ>), so clone once to measure the live
    // set, then compact into a right-sized single chunk.
    LOGOS_TRY(auto first, clone(root));
    size_t live = first.holder->arena().total_used();
    first.holder->unref();
    LOGOS_TRY(auto dst, WritCtr::make(live * 2 + 4096, ArenaMode::GrowableSingleChunk));
    DeepCopyState dedup(dst.holder());
    AnyVal new_root = deep_copy_anyval(root, dedup);
    dst.set_root(new_root);
    if (dedup.failed) return std::unexpected(logos::err(ErrCode::too_deep));
    if (auto pr = dst.arena().pad_to_word(); !pr) return std::unexpected(std::move(pr.error()));                  // an image is whole words (U6)
    if (dst.arena().chunk_count() != 1) [[unlikely]]
        return std::unexpected(logos::err(ErrCode::out_of_memory));
    return dst;
}

logos::expected<WritCtr> compactify(const WritCtr& src, const CompactifyOpts& opts) noexcept {
    const size_t estimate = src.arena().total_used() * 2 + 4096;
    LOGOS_TRY(auto dst, WritCtr::make(estimate, opts.growable ? ArenaMode::MultiChunk : ArenaMode::GrowableSingleChunk,
                                      opts.res, opts.growable ? 0 : opts.front));
    DeepCopyState dedup(dst.holder());
    dst.set_root(deep_copy_anyval(src.root(), dedup));
    if (dedup.failed) return std::unexpected(logos::err(ErrCode::too_deep));
    if (!opts.growable) {
        if (auto pr = dst.arena().pad_to_word(); !pr) return std::unexpected(std::move(pr.error()));              // an image is whole words (U6)
        if (dst.arena().chunk_count() != 1) [[unlikely]]
            return std::unexpected(logos::err(ErrCode::out_of_memory));
    }
    return dst;
}

logos::expected<WritCtr> compactify(const WritCtr& src, DeepCopyState::Pre pre, void* pre_ctx) noexcept {
    // Upper bound: the compact result (live objects, tight buffers) is ≤ the source's
    // used bytes; 2× + slack is a safe over-estimate, so the single chunk never reallocs.
    size_t estimate = src.arena().total_used() * 2 + 4096;
    LOGOS_TRY(auto dst, WritCtr::make(estimate, ArenaMode::GrowableSingleChunk));

    DeepCopyState dedup(dst.holder());
    dedup.pre = pre;
    dedup.pre_ctx = pre_ctx;
    AnyVal new_root = deep_copy_anyval(src.root(), dedup);
    dst.set_root(new_root);
    if (dedup.failed) return std::unexpected(logos::err(ErrCode::too_deep));

    // The pre-size must have prevented every realloc (a realloc would have dangled
    // the dst container pointers held across recursion). One chunk == no realloc.
    if (auto pr = dst.arena().pad_to_word(); !pr) return std::unexpected(std::move(pr.error()));                  // an image is whole words (U6)
    if (dst.arena().chunk_count() != 1) [[unlikely]]
        return std::unexpected(logos::err(ErrCode::out_of_memory));
    return dst;
}

} // namespace logos::writ
