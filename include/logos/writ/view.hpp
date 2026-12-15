// Logos project — https://github.com/victor-smirnov/logos

#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <format>

#include <logos/writ/mem_holder.hpp>
#include <logos/verification/assert.hpp>
#include <logos/writ/any_val.hpp>
#include <logos/writ/arena_string.hpp>
#include <logos/writ/object_array.hpp>
#include <logos/writ/tiny_object_map.hpp>
#include <logos/writ/object_map.hpp>
#include <logos/writ/ordered_map.hpp>
#include <logos/core/expected.hpp>
#include <logos/writ/compound_types.hpp>
#include <logos/writ/type_codes.hpp>
#include <logos/writ/type_tag.hpp>

namespace logos::writ {

// View<Obj> — an OWNING typed view over an arena object. It carries a +1 ref on the
// MemHolder (the residency root) plus the RESOLVED absolute pointer to the object —
// valid because nothing in a Writ segment ever moves while the holder lives.
//
// Owning (not the legacy non-owning view + Own<> split): without a borrow checker
// C++ cannot prove the holder outlives the view, so the view must keep it alive.
// Copy → +1 ref, move → transfer, destroy → -1 ref. Navigation (get a child) returns
// another owning view sharing the same holder.
template <typename Obj>
class View {
public:
    View() noexcept = default;

    View(Obj* obj, MemHolder* holder) noexcept : holder_(holder), obj_(obj) {
        if (holder_) holder_->ref();
    }

    // Construct from a within-arena offset + holder (the legacy `View(offset, holder)`).
    // Resolves obj against the holder's single-chunk base. NULL_OFFSET → null view.
    View(arena_offset_t off, MemHolder* holder) noexcept {
        if (off != NULL_OFFSET && holder) {
            obj_ = reinterpret_cast<Obj*>(holder->base() + off.value());
            holder_ = holder;
            holder_->ref();
        }
    }

    // Construct from a value-form Ref AnyVal (resolves self-relatively). null/Pod → a
    // null view. The cut-over uses this in place of the legacy `View(av.to_offset(), h)`.
    View(AnyVal av, MemHolder* holder) noexcept {
        if (av.is_ref()) {
            obj_ = reinterpret_cast<Obj*>(const_cast<uint8_t*>(av.resolve()));
            holder_ = holder;
            if (holder_) holder_->ref();
        }
    }

    View(const View& o) noexcept : holder_(o.holder_), obj_(o.obj_) {
        if (holder_) holder_->ref();
    }
    View(View&& o) noexcept : holder_(o.holder_), obj_(o.obj_) {
        o.holder_ = nullptr; o.obj_ = nullptr;
    }
    View& operator=(const View& o) noexcept {
        if (this != &o) {
            if (o.holder_) o.holder_->ref();
            if (holder_) holder_->unref();
            holder_ = o.holder_; obj_ = o.obj_;
        }
        return *this;
    }
    View& operator=(View&& o) noexcept {
        if (this != &o) {
            if (holder_) holder_->unref();
            holder_ = o.holder_; obj_ = o.obj_;
            o.holder_ = nullptr; o.obj_ = nullptr;
        }
        return *this;
    }
    ~View() noexcept { if (holder_) holder_->unref(); }

    bool       is_null() const noexcept { return obj_ == nullptr; }
    explicit operator bool() const noexcept { return obj_ != nullptr; }
    MemHolder* holder() const noexcept { return holder_; }
    Obj*       ptr()    const noexcept { return obj_; }
    // The object's within-arena offset (single-chunk base = holder's head). Only an
    // object in the head chunk has one: past it (a MultiChunk document that grew) the
    // difference is no offset, so asking is an error, not a garbage value.
    arena_offset_t offset() const noexcept {
        if (!obj_) return NULL_OFFSET;
        const auto* p = reinterpret_cast<const uint8_t*>(obj_);
        const Chunk& h = holder_->arena().head();
        LOGOS_ASSERT(p >= h.data() && p < h.data() + h.capacity, "WRIT-VIEW-001",
                     "View::offset: the object lies past the document's first chunk ({} bytes, {} chunks): "
                     "a flat offset needs it there (a parser's arena_initial)", h.capacity,
                     holder_->arena().chunk_count());
        return arena_offset_t(static_cast<uint32_t>(p - h.data()));
    }

    // The object as a value-form AnyVal Ref (an absolute pointer; re-lowers when
    // stored into a zoned slot).
    AnyVal to_anyval() const noexcept {
        AnyVal a; a.set_ref(obj_); return a;
    }

protected:
    Arena& arena() const noexcept { return holder_->arena(); }
    // A void mutator over an object in a BORROWED chunk (WritCtr::over_bytes / from_buffer)
    // is a programmer error: the bytes are another owner's (a store block, a received buffer).
    void writable_(const void* p, const char* what) const noexcept {
        LOGOS_ASSERT(!holder_ || !arena().is_borrowed(p), "WRIT-RO-001",
                     "{}: the object lies in a borrowed (read-only) chunk", what);
    }

    MemHolder* holder_ = nullptr;
    Obj*       obj_    = nullptr;
};

// ── Values made in an arena (the WritCtr make_* rules, for a view's put) ─────────
// An integer is an inline i56 Pod when it fits, else a boxed i64 (Logos make_int); a
// u64 is a boxed u64 and an f64 a boxed f64 (Logos box_u64 / box_f64).
template <typename T>
[[nodiscard]] inline logos::expected<AnyVal> box_in(Arena& a, T v, uint64_t code) noexcept {
    LOGOS_TRY(void* mem, a.allocate(sizeof(T), alignof(T) < 2 ? 2 : alignof(T), TypeTag(code)));
    std::memcpy(mem, &v, sizeof(T));
    AnyVal r; r.set_ref(mem); return r;
}
[[nodiscard]] inline logos::expected<AnyVal> make_i64_in(Arena& a, int64_t v) noexcept {
    if (AnyVal::fits_i56(v)) return AnyVal::pod(v, uint8_t(tc::WA_I56));
    return box_in<int64_t>(a, v, tc::I64);
}
[[nodiscard]] inline logos::expected<AnyVal> make_str_in(Arena& a, std::string_view s) noexcept {
    LOGOS_TRY(auto* p, ArenaString::create(a, s));
    AnyVal r; r.set_ref(p); return r;
}

// ── Typed views ────────────────────────────────────────────────────────────────

class StringView : public View<ArenaString> {
public:
    using View::View;
    std::string_view view() const noexcept { return obj_ ? obj_->view() : std::string_view{}; }
    size_t length() const noexcept { return obj_ ? obj_->length() : 0; }
    size_t size()   const noexcept { return length(); }
    bool   empty()  const noexcept { return length() == 0; }
    // Implicit string_view conversion so `std::string(sv)` and string_view APIs work
    // (the legacy readers rely on this).
    operator std::string_view() const noexcept { return view(); }
    std::string to_string() const { return std::string(view()); }
    bool operator==(std::string_view s) const noexcept { return view() == s; }
    bool operator!=(std::string_view s) const noexcept { return view() != s; }
    bool operator==(const StringView& o) const noexcept { return view() == o.view(); }
    bool operator!=(const StringView& o) const noexcept { return view() != o.view(); }
};

class ArrayView : public View<ObjectArray> {
public:
    using View::View;
    uint64_t size() const noexcept { return obj_ ? obj_->size() : 0; }
    bool empty() const noexcept { return size() == 0; }
    AnyVal get(uint64_t i) const noexcept { return obj_ ? obj_->get(i) : AnyVal{}; }
    [[nodiscard]] logos::expected<void> push_back(AnyVal v) noexcept { return obj_->push_back(v, arena()); }
    void set(uint64_t i, AnyVal v) noexcept { if (obj_) { writable_(obj_, "ArrayView::set"); obj_->set(i, v); } }
    void pop_back() noexcept { if (obj_) { writable_(obj_, "ArrayView::pop_back"); obj_->pop_back(); } }
    // A string made in this array's document, appended (Hermes `push_back_t<Varchar>`).
    [[nodiscard]] logos::expected<void> push_str(std::string_view v) noexcept { LOGOS_TRY(auto a, make_str_in(arena(), v)); return push_back(a); }
};

class TinyMapView : public View<TinyObjectMap> {
public:
    using View::View;
    uint64_t size() const noexcept { return obj_ ? obj_->size() : 0; }
    bool has_key(uint8_t key) const noexcept { return obj_ && obj_->has_key(key); }
    AnyVal get(uint8_t key) const noexcept { return obj_ ? obj_->get(key) : AnyVal{}; }
    [[nodiscard]] logos::expected<void> put(uint8_t key, AnyVal v) noexcept { return obj_->put(key, v, arena()); }
    uint64_t schema_type_code() const noexcept { return obj_ ? obj_->schema_type_code() : 0; }
    void set_schema_type_code(uint64_t c) noexcept {
        if (obj_) { writable_(obj_, "TinyMapView::set_schema_type_code"); obj_->set_schema_type_code(c); }
    }
    uint64_t bitmap() const noexcept { return obj_ ? obj_->bitmap() : 0; }
    uint64_t capacity() const noexcept { return obj_ ? obj_->capacity() : 0; }
    bool remove(uint8_t key) noexcept {
        if (!obj_) return false;
        writable_(obj_, "TinyMapView::remove");
        return obj_->remove(key);
    }

    // Typed puts (Hermes `put(code, value)` / `put_t<DT>`, ADR 0062 R7b): the value is
    // made in this map's document by the make_* rules. A `NamedCode<uint8_t>` key
    // converts to its code.
    [[nodiscard]] logos::expected<void> put_i64(uint8_t k, int64_t v) noexcept { LOGOS_TRY(auto a, make_i64_in(arena(), v)); return put(k, a); }
    [[nodiscard]] logos::expected<void> put_u64(uint8_t k, uint64_t v) noexcept { LOGOS_TRY(auto a, box_in<uint64_t>(arena(), v, tc::U64)); return put(k, a); }
    [[nodiscard]] logos::expected<void> put_f64(uint8_t k, double v) noexcept { LOGOS_TRY(auto a, box_in<double>(arena(), v, tc::F64)); return put(k, a); }
    [[nodiscard]] logos::expected<void> put_bool(uint8_t k, bool v) noexcept { return put(k, AnyVal::pod(v ? 1 : 0, uint8_t(tc::WA_BOOL))); }
    [[nodiscard]] logos::expected<void> put_str(uint8_t k, std::string_view v) noexcept { LOGOS_TRY(auto a, make_str_in(arena(), v)); return put(k, a); }
};

class MapView : public View<ObjectMap> {
public:
    using View::View;
    uint64_t size() const noexcept { return obj_ ? obj_->size() : 0; }
    bool has(std::string_view key) const noexcept { return obj_ && obj_->has(key); }
    AnyVal get(std::string_view key) const noexcept { return obj_ ? obj_->get(key) : AnyVal{}; }
    [[nodiscard]] logos::expected<void> put(std::string_view key, AnyVal v) noexcept { return obj_->put(key, v, arena()); }
    // A fresh array made in this map's document and put under `key` (Hermes
    // `map.ctr().make_object_array(cap)` + `put`).
    [[nodiscard]] logos::expected<ArrayView> put_array(std::string_view key, uint64_t cap = 4) noexcept {
        LOGOS_TRY(auto* a, ObjectArray::create(arena(), cap));
        AnyVal v; v.set_ref(a);
        LOGOS_TRY_VOID(put(key, v));
        return ArrayView(a, holder_);
    }
    // Every entry as fn(std::string_view key, AnyVal value), in the map's slot order
    // (Hermes `ObjectMap::for_each`); `Object(value, holder())` reads one.
    template <typename F>
    void for_each(F&& fn) const { if (obj_) obj_->for_each(fn); }
};

// An ordered map (OrderedMap): stored order is the meaning.
class OrdMapView : public View<OrderedMap> {
public:
    using View::View;
    uint64_t size() const noexcept { return obj_ ? obj_->size() : 0; }
    bool sorted_pg() const noexcept { return obj_ && obj_->sorted_pg(); }
    bool has(std::string_view key) const noexcept { return obj_ && obj_->has(key); }
    AnyVal get(std::string_view key) const noexcept { return obj_ ? obj_->get(key) : AnyVal{}; }
    std::string_view key_at(uint64_t i) const noexcept { return obj_->key_at(i); }
    AnyVal val_at(uint64_t i) const noexcept { return obj_->val_at(i); }
    [[nodiscard]] logos::expected<void> put(std::string_view key, AnyVal v) noexcept { return obj_->put(key, v, arena()); }
    [[nodiscard]] logos::expected<bool> remove(std::string_view key) noexcept { return obj_->remove(key, arena()); }
    // Every entry as fn(std::string_view key, AnyVal value), in stored order.
    template <typename F>
    void for_each(F&& fn) const { if (obj_) obj_->for_each(fn); }
};

// std::string / string_view on the LEFT vs a StringView on the right (the legacy
// readers compare both ways).
inline bool operator==(std::string_view a, const StringView& b) noexcept { return a == b.view(); }
inline bool operator!=(std::string_view a, const StringView& b) noexcept { return a != b.view(); }

// ── Navigation: wrap a value-form AnyVal Ref into an owning child view ──────────
// (Sharing the parent's holder — the child lives in the same segment set.)

// The in-band type code of a value: its Pod code, its object's tag, 0 for null.
inline uint64_t kind_code(AnyVal av) noexcept {
    if (av.is_null()) return 0;
    if (av.is_pod()) return av.pod_code();
    return TypeTag::read_before(av.resolve()).type_code();
}
inline bool is_ref_of(AnyVal av, uint64_t code) noexcept { return av.is_ref() && kind_code(av) == code; }

// The free as_* below are CHECKED: a value of another kind yields a null view, never
// its bytes reinterpreted as the asked kind.
inline StringView as_string(AnyVal av, MemHolder* h) noexcept {
    return is_ref_of(av, tc::STRING) ? StringView(reinterpret_cast<ArenaString*>(const_cast<uint8_t*>(av.resolve())), h) : StringView{};
}
inline ArrayView as_array(AnyVal av, MemHolder* h) noexcept {
    return is_ref_of(av, tc::ARRAY) ? ArrayView(reinterpret_cast<ObjectArray*>(const_cast<uint8_t*>(av.resolve())), h) : ArrayView{};
}
inline TinyMapView as_tinymap(AnyVal av, MemHolder* h) noexcept {
    return is_ref_of(av, tc::TINYMAP) ? TinyMapView(reinterpret_cast<TinyObjectMap*>(const_cast<uint8_t*>(av.resolve())), h) : TinyMapView{};
}
inline OrdMapView as_ordmap(AnyVal av, MemHolder* h) noexcept {
    return is_ref_of(av, tc::ORDMAP) ? OrdMapView(reinterpret_cast<OrderedMap*>(const_cast<uint8_t*>(av.resolve())), h) : OrdMapView{};
}
inline MapView as_map(AnyVal av, MemHolder* h) noexcept {
    return is_ref_of(av, tc::MAP) ? MapView(reinterpret_cast<ObjectMap*>(const_cast<uint8_t*>(av.resolve())), h) : MapView{};
}

// ── Object — the generic node handle, native {AnyVal, holder} ───────────────────
// A by-value AnyVal (the node's value-form Ref) + its holder. Returned by
// WritCtr::root_object().
//
// Accessors as serde_json::Value (ADR 0062 R7, U11): `is_*` answer the kind;
// `try_*` and the scalar `as_*` are checked and answer std::optional, nullopt for
// another kind (`.value()` is the throwing spelling Memoria's Hermes call sites use);
// `get` answers a MaybeObject, nullopt when the key or index is absent, which a
// present null is not. The view-returning `as_*` (as_tiny_map ..) answer a null view
// for another kind.
class Object;
using MaybeObject = std::optional<Object>;

class TypedValueView;

class Object {
public:
    Object() noexcept = default;
    Object(AnyVal av, MemHolder* h) noexcept : av_(av), holder_(h) {}

    bool       is_null()  const noexcept { return av_.is_null(); }
    AnyVal     tagged()   const noexcept { return av_; }
    MemHolder* holder()   const noexcept { return holder_; }
    uint64_t   kind_code() const noexcept { return logos::writ::kind_code(av_); }

    bool is_bool()   const noexcept { return av_.is_pod() && av_.pod_code() == tc::WA_BOOL; }
    // An integer: an inline int code (i56 or an exact width), or a boxed i64 / u64.
    bool is_int()    const noexcept {
        if (av_.is_pod()) { const uint64_t c = av_.pod_code(); return c == tc::WA_I56 || (c >= tc::WT_I8 && c <= tc::WT_U24); }
        return is_ref_of(av_, tc::I64) || is_ref_of(av_, tc::U64);
    }
    bool is_float()  const noexcept { return is_ref_of(av_, tc::F32) || is_ref_of(av_, tc::F64); }
    bool is_number() const noexcept { return is_int() || is_float(); }
    bool is_string() const noexcept { return is_ref_of(av_, tc::STRING); }
    bool is_array()  const noexcept { return is_ref_of(av_, tc::ARRAY); }
    bool is_map()    const noexcept { return is_ref_of(av_, tc::MAP); }
    bool is_tiny_map() const noexcept { return is_ref_of(av_, tc::TINYMAP); }
    bool is_ordmap() const noexcept { return is_ref_of(av_, tc::ORDMAP); }
    bool is_typed_value() const noexcept { return is_ref_of(av_, tc::TYPEDVALUE); }

    TinyMapView as_tiny_map() const noexcept { return as_tinymap(av_, holder_); }
    ArrayView   as_array()    const noexcept { return logos::writ::as_array(av_, holder_); }
    StringView  as_string()   const noexcept { return logos::writ::as_string(av_, holder_); }
    MapView     as_map()      const noexcept { return logos::writ::as_map(av_, holder_); }
    OrdMapView  as_ordmap()   const noexcept { return logos::writ::as_ordmap(av_, holder_); }

    std::optional<TinyMapView> try_tiny_map() const noexcept { if (!is_tiny_map()) return std::nullopt; return as_tiny_map(); }
    std::optional<ArrayView>   try_array()    const noexcept { if (!is_array()) return std::nullopt; return as_array(); }
    std::optional<StringView>  try_string()   const noexcept { if (!is_string()) return std::nullopt; return as_string(); }
    std::optional<MapView>     try_map()      const noexcept { if (!is_map()) return std::nullopt; return as_map(); }
    std::optional<OrdMapView>  try_ordmap()   const noexcept { if (!is_ordmap()) return std::nullopt; return as_ordmap(); }
    std::optional<TypedValueView> try_typed_value() const noexcept;

    std::optional<bool> as_bool() const noexcept { if (!is_bool()) return std::nullopt; return av_.as_bool(); }
    // serde_json as_i64 / as_u64: an integer that fits; nullopt for another kind or
    // a value out of range (a u64 above i64::MAX for as_i64, a negative for as_u64).
    std::optional<int64_t> as_i64() const noexcept {
        if (av_.is_pod()) { if (!is_int()) return std::nullopt; return av_.as_i56(); }
        uint64_t w; if (!is_int()) return std::nullopt;
        std::memcpy(&w, av_.resolve(), 8);
        if (kind_code() == tc::U64 && w > uint64_t(INT64_MAX)) return std::nullopt;
        return static_cast<int64_t>(w);
    }
    std::optional<uint64_t> as_u64() const noexcept {
        if (av_.is_pod()) { if (!is_int() || av_.as_i56() < 0) return std::nullopt; return uint64_t(av_.as_i56()); }
        uint64_t w; if (!is_int()) return std::nullopt;
        std::memcpy(&w, av_.resolve(), 8);
        if (kind_code() == tc::I64 && int64_t(w) < 0) return std::nullopt;
        return w;
    }
    // serde_json as_f64: any number as f64 (an integer converts; f32 widens).
    std::optional<double> as_f64() const noexcept {
        if (is_ref_of(av_, tc::F64)) { double d; std::memcpy(&d, av_.resolve(), 8); return d; }
        if (is_ref_of(av_, tc::F32)) { float f; std::memcpy(&f, av_.resolve(), 4); return double(f); }
        if (auto i = as_i64()) return double(*i);
        if (auto u = as_u64()) return double(*u);
        return std::nullopt;
    }
    std::optional<std::string_view> as_str() const noexcept {
        if (!is_string()) return std::nullopt;
        return reinterpret_cast<const ArenaString*>(av_.resolve())->view();
    }

    // A string-keyed map's value, a tiny map's value, an array's element.
    MaybeObject get(std::string_view key) const noexcept {
        if (is_ordmap()) {
            auto* o = reinterpret_cast<const OrderedMap*>(av_.resolve());
            const uint64_t i = o->find(key);
            if (i >= o->size()) return std::nullopt;
            return Object(o->val_at(i), holder_);
        }
        if (!is_map()) return std::nullopt;
        auto* m = reinterpret_cast<const ObjectMap*>(av_.resolve());
        if (!m->has(key)) return std::nullopt;
        return Object(m->get(key), holder_);
    }
    MaybeObject get(uint8_t key) const noexcept {
        if (!is_tiny_map()) return std::nullopt;
        auto* m = reinterpret_cast<const TinyObjectMap*>(av_.resolve());
        if (!m->has_key(key)) return std::nullopt;
        return Object(m->get(key), holder_);
    }
    MaybeObject at(uint64_t index) const noexcept {
        if (!is_array()) return std::nullopt;
        auto* a = reinterpret_cast<const ObjectArray*>(av_.resolve());
        if (index >= a->size()) return std::nullopt;
        return Object(a->get(index), holder_);
    }
    // The SDN text, compact and pretty (Hermes to_string / to_pretty_string; stringify.cpp).
    std::string to_string() const;
    std::string to_pretty_string() const;

    // The element count of an array, a map or a tiny map; 0 for another kind.
    uint64_t size() const noexcept {
        if (is_array()) return reinterpret_cast<const ObjectArray*>(av_.resolve())->size();
        if (is_map()) return reinterpret_cast<const ObjectMap*>(av_.resolve())->size();
        if (is_tiny_map()) return reinterpret_cast<const TinyObjectMap*>(av_.resolve())->size();
        if (is_ordmap()) return reinterpret_cast<const OrderedMap*>(av_.resolve())->size();
        return 0;
    }

private:
    AnyVal     av_{};
    MemHolder* holder_ = nullptr;
};

// `@T(params) = init` (TypedValue): the type name, the parameters, the init value
// (Hermes `TypedValue::datatype()` / `constructor()`).
class TypedValueView {
public:
    TypedValueView(const TypedValue* t, MemHolder* h) noexcept : t_(t), holder_(h) {}
    Object type_name()   const noexcept { return Object(t_->type_name, holder_); }
    Object params()      const noexcept { return Object(t_->params, holder_); }
    Object constructor() const noexcept { return Object(t_->init, holder_); }
private:
    const TypedValue* t_;
    MemHolder*        holder_;
};

inline std::optional<TypedValueView> Object::try_typed_value() const noexcept {
    if (!is_typed_value()) return std::nullopt;
    return TypedValueView(reinterpret_cast<const TypedValue*>(av_.resolve()), holder_);
}

// A view as the generic Object (Hermes `as_object()`).
template <typename V>
inline Object as_object(const V& v) noexcept {
    if (v.is_null()) return Object{};
    AnyVal a; a.set_ref(v.ptr()); return Object(a, v.holder());
}

// ── Tiny-map records (Hermes TinyObjectBase, ADR 0062 R7b) ─────────────────────────
// A record type is a class over a tiny map whose fields are NamedCode<uint8_t> keys;
// Memoria's hrpc/schema types derive from it. A record built from a document's tiny
// map views it; WritCtr::make_root_tiny_map makes its home the document's root (the
// Hermes `TinyObjectBase(HermesCtr&)` constructor, which cannot fail there and can here).
class TinyObjectBase {
protected:
    TinyMapView object_;
public:
    TinyObjectBase() noexcept = default;
    explicit TinyObjectBase(TinyMapView m) noexcept : object_(std::move(m)) {}
    explicit TinyObjectBase(const Object& o) noexcept : object_(o.as_tiny_map()) {}

    bool is_null() const noexcept { return object_.is_null(); }
    bool is_not_null() const noexcept { return !object_.is_null(); }
    const TinyMapView& object() const noexcept { return object_; }
    TinyMapView& object() noexcept { return object_; }
    Object as_object() const noexcept { return logos::writ::as_object(object_); }
    std::string to_string() const;
    std::string to_pretty_string() const;

    // The value of field `k`; nullopt when absent (Hermes `get(code)`; `expect(code)`
    // is `get(code).value()`).
    MaybeObject get(uint8_t k) const noexcept { return as_object().get(k); }
};

// ArrayOf<T> (Hermes ArrayOf): an object array viewed as records of type T, each
// built from its element's Object.
template <typename T>
class ArrayOf {
    ArrayView array_;
public:
    ArrayOf() noexcept = default;
    explicit ArrayOf(ArrayView a) noexcept : array_(std::move(a)) {}
    explicit ArrayOf(const Object& o) noexcept : array_(o.as_array()) {}
    uint64_t size() const noexcept { return array_.size(); }
    bool empty() const noexcept { return array_.empty(); }
    T get(uint64_t i) const noexcept { return T(Object(array_.get(i), array_.holder())); }
    // Appends a record's tiny map (it must live in this array's document).
    [[nodiscard]] logos::expected<void> push_back(const T& r) noexcept { return array_.push_back(as_object(r.object()).tagged()); }
    const ArrayView& array() const noexcept { return array_; }
};

} // namespace logos::writ

// Format a StringView like a std::string_view (the readers std::format/println them).
template <>
struct std::formatter<logos::writ::StringView> : std::formatter<std::string_view> {
    auto format(const logos::writ::StringView& s, auto& ctx) const {
        return std::formatter<std::string_view>::format(s.view(), ctx);
    }
};
