// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0064 I4: the runtime of the C++ code `logos-idl --cxx` generates. A command
// is a Writ document of a schema; a call sends its image over a Channel and reads
// the reply document's root as the method's result.
//
// Wire<T> is the C++ face of Logos's WritField: how a value of the C++ type a
// Logos type maps to is read from and written into a document, with the same
// encoding the Logos side writes (stdlib/lang/writ/wmap.logos, lang/idl/idl.logos):
//
//   bool                 an inline bool
//   i8 i16 / u8 u16      an inline integer of its exact width
//   i32 i64 isize        an inline i56 when it fits, else a boxed i64
//   u32 u64 usize        a boxed u64
//   f32 / f64            a boxed f32 / f64
//   &str                 a string                       -> std::string_view
//   &[u8]                a u8 typed array               -> std::span<const uint8_t>
//   Option<T>            null for None                  -> std::optional<T>
//   Result<T, E>         a tiny map, key 0 Ok / 1 Err    -> std::expected<T, E>
//   Ref<dyn I>           its 32-byte id as bytes         -> logos::idl::Ref<I>
//   WSeq<T> / WDict<V>   an array / a string-keyed map   -> Seq<T> / Dict<V>
//   WAny                 any value                       -> logos::writ::Object
//   a schema             a tiny map with its code        -> its generated view
//
// A read of a value of another kind gives the type's empty value (ADR 0065 V2,
// Cap'n Proto's default on a kind mismatch). Values read from a document borrow
// it: a call's Reply<T> owns the reply document its value reads.
#pragma once

#include <logos/writ/clone.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/typed_array.hpp>
#include <logos/writ/view.hpp>

#include <array>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <expected>
#include <map>
#include <utility>
#include <variant>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace logos::idl {

using logos::writ::AnyVal;
using logos::writ::MemHolder;
using logos::writ::Object;
using logos::writ::TinyMapView;
using logos::writ::WritCtr;
namespace tc = logos::writ::tc;

enum class ErrCode : uint64_t {
    transport  = 0x0064'0001,   // the channel could not deliver the command or its reply
    no_command = 0x0064'0002,   // the object has no method whose command this is
    bad_image  = 0x0064'0003,   // a document image that is not one
    no_object  = 0x0064'0004,   // the session has no object of that id (never exported, or released)
    bad_pipeline = 0x0064'0005, // a pipeline that does not run (a promise of a step not yet run, a target that is no Ref)
};

// An object's id: a random 256-bit endpoint id (HRPC's EndpointID).
using ObjectId = std::array<uint64_t, 4>;

// A reference to an object implementing the interface I (Logos `Ref<dyn I>`).
template <typename I>
struct Ref {
    ObjectId id{};
    friend bool operator==(const Ref&, const Ref&) = default;
};

template <typename T> struct Wire;

// A generated schema view: a tiny map with the schema's code.
template <typename V>
concept SchemaView = requires(const V& v) {
    { V::idl_code } -> std::convertible_to<uint64_t>;
    { v.idl_map_ } -> std::convertible_to<TinyMapView>;
};

namespace detail {
inline logos::writ::Arena& arena(MemHolder* h) noexcept { return h->arena(); }
inline uint64_t kind(AnyVal v) noexcept { return logos::writ::kind_code(v); }
template <typename T> T boxed(AnyVal v) noexcept { T x; std::memcpy(&x, v.resolve(), sizeof(T)); return x; }
// A composite of the document `src` as a value of `dst`: itself, or its deep copy
// when it lives in another (Cap'n Proto's set from a reader of another message;
// the Logos side's `copy_to`).
inline logos::expected<AnyVal> into(AnyVal v, MemHolder* src, MemHolder* dst) noexcept {
    if (src == dst || !v.is_ref()) return v;
    logos::writ::DeepCopyState st(dst);
    AnyVal c = logos::writ::deep_copy_anyval(v, st);
    if (c.is_null()) return std::unexpected(logos::err(logos::writ::ErrCode::too_deep));
    return c;
}
}  // namespace detail

template <> struct Wire<bool> {
    static bool read(AnyVal v, MemHolder* h) noexcept { return Object(v, h).as_bool().value_or(false); }
    static logos::expected<AnyVal> make(MemHolder*, bool x) noexcept { return AnyVal::pod(x ? 1 : 0, uint8_t(tc::WA_BOOL)); }
};

template <typename T>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
struct Wire<T> {
    static T read(AnyVal v, MemHolder* h) noexcept {
        Object o(v, h);
        if constexpr (std::is_signed_v<T>) return static_cast<T>(o.as_i64().value_or(0));
        else return static_cast<T>(o.as_u64().value_or(0));
    }
    static logos::expected<AnyVal> make(MemHolder* h, T x) noexcept {
        if constexpr (sizeof(T) <= 2) {
            constexpr uint64_t code = std::is_signed_v<T> ? (sizeof(T) == 1 ? tc::WT_I8 : tc::WT_I16)
                                                          : (sizeof(T) == 1 ? tc::WT_U8 : tc::WT_U16);
            return AnyVal::pod(static_cast<int64_t>(x), uint8_t(code));
        } else if constexpr (std::is_signed_v<T>) {
            return logos::writ::make_i64_in(detail::arena(h), static_cast<int64_t>(x));
        } else {
            return logos::writ::box_in<uint64_t>(detail::arena(h), static_cast<uint64_t>(x), tc::U64);
        }
    }
};

template <typename T>
    requires std::is_floating_point_v<T>
struct Wire<T> {
    static T read(AnyVal v, MemHolder*) noexcept {
        if (!v.is_ref()) return T{};
        const uint64_t k = detail::kind(v);
        if (k == tc::F64) return static_cast<T>(detail::boxed<double>(v));
        if (k == tc::F32) return static_cast<T>(detail::boxed<float>(v));
        return T{};
    }
    static logos::expected<AnyVal> make(MemHolder* h, T x) noexcept {
        if constexpr (sizeof(T) == 4) return logos::writ::box_in<float>(detail::arena(h), x, tc::F32);
        else return logos::writ::box_in<double>(detail::arena(h), static_cast<double>(x), tc::F64);
    }
};

template <> struct Wire<std::string_view> {
    static std::string_view read(AnyVal v, MemHolder* h) noexcept { return logos::writ::as_string(v, h).view(); }
    static logos::expected<AnyVal> make(MemHolder* h, std::string_view x) noexcept {
        return logos::writ::make_str_in(detail::arena(h), x);
    }
};

template <> struct Wire<std::span<const uint8_t>> {
    static std::span<const uint8_t> read(AnyVal v, MemHolder*) noexcept {
        if (!v.is_ref() || detail::kind(v) != tc::ARRAY_U8) return {};
        auto* a = reinterpret_cast<logos::writ::ArrayU8*>(const_cast<uint8_t*>(v.resolve()));
        return a->size() == 0 ? std::span<const uint8_t>{} : std::span<const uint8_t>(a->slot(0), a->size());
    }
    static logos::expected<AnyVal> make(MemHolder* h, std::span<const uint8_t> x) noexcept {
        LOGOS_TRY(auto* a, logos::writ::ArrayU8::create(detail::arena(h), x.empty() ? 1 : x.size()));
        for (uint8_t b : x) { LOGOS_TRY_VOID(a->push_back(b, detail::arena(h))); }
        AnyVal r; r.set_ref(a); return r;
    }
};

template <typename T> struct Wire<std::optional<T>> {
    static std::optional<T> read(AnyVal v, MemHolder* h) noexcept {
        if (v.is_null()) return std::nullopt;
        return Wire<T>::read(v, h);
    }
    static logos::expected<AnyVal> make(MemHolder* h, const std::optional<T>& x) noexcept {
        if (!x) return AnyVal{};
        return Wire<T>::make(h, *x);
    }
};

template <typename T, typename E> struct Wire<std::expected<T, E>> {
    static std::expected<T, E> read(AnyVal v, MemHolder* h) noexcept {
        auto m = logos::writ::as_tinymap(v, h);
        if (m.has_key(1) && !m.has_key(0)) return std::unexpected(Wire<E>::read(m.get(1), h));
        return Wire<T>::read(m.get(0), h);
    }
    static logos::expected<AnyVal> make(MemHolder* h, const std::expected<T, E>& x) noexcept {
        LOGOS_TRY(auto* m, logos::writ::TinyObjectMap::create(detail::arena(h), 1));
        TinyMapView mv(m, h);
        if (x) { LOGOS_TRY(auto a, Wire<T>::make(h, *x)); LOGOS_TRY_VOID(mv.put(0, a)); }
        else   { LOGOS_TRY(auto a, Wire<E>::make(h, x.error())); LOGOS_TRY_VOID(mv.put(1, a)); }
        return mv.to_anyval();
    }
};

template <typename I> struct Wire<Ref<I>> {
    static Ref<I> read(AnyVal v, MemHolder* h) noexcept {
        auto b = Wire<std::span<const uint8_t>>::read(v, h);
        Ref<I> r;
        if (b.size() != 32) return r;
        for (size_t i = 0; i < 32; ++i) r.id[i / 8] |= uint64_t(b[i]) << ((i % 8) * 8);
        return r;
    }
    static logos::expected<AnyVal> make(MemHolder* h, const Ref<I>& x) noexcept {
        std::array<uint8_t, 32> b{};
        for (size_t i = 0; i < 32; ++i) b[i] = uint8_t(x.id[i / 8] >> ((i % 8) * 8));
        return Wire<std::span<const uint8_t>>::make(h, b);
    }
};

template <> struct Wire<Object> {
    static Object read(AnyVal v, MemHolder* h) noexcept { return Object(v, h); }
    static logos::expected<AnyVal> make(MemHolder* h, const Object& x) noexcept { return detail::into(x.tagged(), x.holder(), h); }
};

// A generated schema view (bound over a tiny map of its code; another value, or
// one of another code, reads as the empty view, every field absent).
template <SchemaView V> struct Wire<V> {
    static V read(AnyVal v, MemHolder* h) noexcept {
        auto m = logos::writ::as_tinymap(v, h);
        if (m.is_null() || m.schema_type_code() != V::idl_code) return V{};
        return V{std::move(m)};
    }
    static logos::expected<AnyVal> make(MemHolder* h, const V& x) noexcept {
        if (x.idl_map_.is_null()) return AnyVal{};
        return detail::into(x.idl_map_.to_anyval(), x.idl_map_.holder(), h);
    }
};

// A sequence field (Logos `WSeq<T>`): a view over a document's array.
template <typename T>
class Seq {
public:
    Seq() noexcept = default;
    explicit Seq(logos::writ::ArrayView a) noexcept : a_(std::move(a)) {}
    // A fresh array in `doc`, to set as a field of a document there.
    static logos::expected<Seq> make(WritCtr& doc, uint64_t cap = 4) noexcept {
        LOGOS_TRY(auto a, doc.make_array(cap));
        return Seq(std::move(a));
    }
    uint64_t size() const noexcept { return a_.size(); }
    T operator[](uint64_t i) const noexcept { return Wire<T>::read(a_.get(i), a_.holder()); }
    logos::expected<void> push_back(const T& x) noexcept {
        LOGOS_TRY(auto v, Wire<T>::make(a_.holder(), x));
        return a_.push_back(v);
    }
    const logos::writ::ArrayView& array() const noexcept { return a_; }
private:
    logos::writ::ArrayView a_;
};

template <typename T> struct Wire<Seq<T>> {
    static Seq<T> read(AnyVal v, MemHolder* h) noexcept { return Seq<T>(logos::writ::as_array(v, h)); }
    static logos::expected<AnyVal> make(MemHolder* h, const Seq<T>& x) noexcept {
        if (x.array().is_null()) return AnyVal{};
        return detail::into(x.array().to_anyval(), x.array().holder(), h);
    }
};

// A string-keyed map field (Logos `WDict<V>`): a view over a document's map.
template <typename V>
class Dict {
public:
    Dict() noexcept = default;
    explicit Dict(logos::writ::MapView m) noexcept : m_(std::move(m)) {}
    // A fresh map in `doc`, to set as a field of a document there.
    static logos::expected<Dict> make(WritCtr& doc, uint64_t cap = 8) noexcept {
        LOGOS_TRY(auto m, doc.make_object_map(cap));
        return Dict(std::move(m));
    }
    uint64_t size() const noexcept { return m_.size(); }
    std::optional<V> get(std::string_view k) const noexcept {
        if (!m_.has(k)) return std::nullopt;
        return Wire<V>::read(m_.get(k), m_.holder());
    }
    logos::expected<void> set(std::string_view k, const V& x) noexcept {
        LOGOS_TRY(auto v, Wire<V>::make(m_.holder(), x));
        return m_.put(k, v);
    }
    const logos::writ::MapView& map() const noexcept { return m_; }
private:
    logos::writ::MapView m_;
};

template <typename V> struct Wire<Dict<V>> {
    static Dict<V> read(AnyVal v, MemHolder* h) noexcept { return Dict<V>(logos::writ::as_map(v, h)); }
    static logos::expected<AnyVal> make(MemHolder* h, const Dict<V>& x) noexcept {
        if (x.map().is_null()) return AnyVal{};
        return detail::into(x.map().to_anyval(), x.map().holder(), h);
    }
};

// The result of a call: the reply document and the value its root reads as.
template <typename T>
class Reply {
public:
    Reply(WritCtr doc, T value) noexcept : doc_(std::move(doc)), value_(std::move(value)) {}
    const T& value() const& noexcept { return value_; }
    const T& operator*() const& noexcept { return value_; }
    const T* operator->() const noexcept { return &value_; }
    const WritCtr& document() const noexcept { return doc_; }
private:
    WritCtr doc_;   // first: the value reads it
    T value_;
};

template <>
class Reply<void> {
public:
    explicit Reply(WritCtr doc) noexcept : doc_(std::move(doc)) {}
    const WritCtr& document() const noexcept { return doc_; }
private:
    WritCtr doc_;
};

// What carries a command to an object and its reply back: the command's document
// image in, the reply's out (an HRPC session, or an in-process server).
class Channel {
public:
    virtual ~Channel() = default;
    virtual logos::expected<WritCtr> call(const ObjectId& object, std::span<const uint8_t> command) noexcept = 0;
};

// A document's image: one 8-aligned run whose length is a whole number of words
// (what Logos `writ_from_bytes` takes).
inline logos::expected<std::vector<uint64_t>> image_of(const WritCtr& doc) noexcept {
    LOGOS_TRY(auto packed, logos::writ::compactify(doc));
    const size_t n = packed.blob_size();
    std::vector<uint64_t> words((n + 7) / 8, 0);
    std::memcpy(words.data(), packed.blob_data(), n);
    return words;
}

// A reply image read back as a document (copied: the channel's buffer is its own).
inline logos::expected<WritCtr> document_of(std::span<const uint8_t> image) noexcept {
    if (image.size() < 8 || image.size() % 8 != 0) return std::unexpected(logos::err(ErrCode::bad_image));
    return WritCtr::from_bytes(image.data(), image.size());
}

// Sends the command document `cmd` to `object` and reads the reply as an R.
template <typename R>
logos::expected<Reply<R>> invoke(Channel& ch, const ObjectId& object, const WritCtr& cmd) noexcept {
    LOGOS_TRY(auto words, image_of(cmd));
    LOGOS_TRY(auto reply, ch.call(object, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(words.data()),
                                                                     words.size() * 8)));
    if constexpr (std::is_void_v<R>) {
        return Reply<void>(std::move(reply));
    } else {
        const AnyVal root = reply.root();
        MemHolder* h = reply.holder();
        R value = Wire<R>::read(root, h);
        return Reply<R>(std::move(reply), std::move(value));
    }
}

// ADR 0064 I6: the command that releases `count` references to the object it is
// sent to (logos.mem.idl `Release`: category COMMAND, variant 0; its field 0 is
// the count, 1 when absent).
inline constexpr uint64_t release_code = 0x0009'0000'0000'0000ull;

inline logos::expected<void> release(Channel& ch, const ObjectId& object, uint64_t count = 1) noexcept {
    LOGOS_TRY(auto doc, WritCtr::make(256));
    LOGOS_TRY(auto m, doc.make_tiny_map_view(1));
    m.set_schema_type_code(release_code);
    if (count != 1) {
        LOGOS_TRY(auto a, Wire<uint64_t>::make(m.holder(), count));
        LOGOS_TRY_VOID(m.put(0, a));
    }
    doc.set_root(m.to_anyval());
    LOGOS_TRY(auto r, invoke<void>(ch, object, doc));
    (void)r;
    return {};
}

// The references a client received, per object id (Cap'n Proto's import table).
// `note` each Ref a reply carries; `release` sends the one Release that returns
// them all, as Cap'n Proto's `Release { id, referenceCount }`.
class Imports {
public:
    void note(const ObjectId& id) { ++held_[id]; }
    template <typename I> void note(const Ref<I>& r) { note(r.id); }
    uint64_t received(const ObjectId& id) const {
        auto it = held_.find(id);
        return it == held_.end() ? 0 : it->second;
    }
    // Done with `id`: the entry leaves the table and its count is released on
    // `ch`. False when `id` was never received (nothing is sent).
    logos::expected<bool> release(Channel& ch, const ObjectId& id) noexcept {
        auto it = held_.find(id);
        if (it == held_.end()) return false;
        const uint64_t n = it->second;
        held_.erase(it);
        LOGOS_TRY_VOID(::logos::idl::release(ch, id, n));
        return true;
    }
    size_t size() const noexcept { return held_.size(); }
private:
    std::map<ObjectId, uint64_t> held_;
};

// ADR 0064 I7: a pipeline (logos.mem.idl `Pipeline`, `Step`): steps run in order
// in one round trip; a step's target, and any of its arguments, may be an
// earlier step's result. Each generated client class has a `Pipe` with the same
// methods, appending a step and answering its Promise.
inline constexpr uint64_t pipeline_code = 0x0009'0000'0000'0001ull;
inline constexpr uint64_t step_code     = 0x0009'0000'0000'0002ull;

// The result of a pipeline's step, as a target or an argument of a later step.
template <typename T>
struct Promise {
    uint64_t step = 0;
};

// An argument of a pipelined command: its value, or an earlier step's result.
template <typename T>
class Arg {
public:
    Arg(const T& v) noexcept : v_(v) {}
    template <typename U>
        requires(std::is_constructible_v<T, U&&> && !std::is_same_v<std::remove_cvref_t<U>, T> &&
                 !std::is_same_v<std::remove_cvref_t<U>, Promise<T>>)
    Arg(U&& u) noexcept : v_(T(std::forward<U>(u))) {}
    Arg(Promise<T> p) noexcept : step_(p.step) {}
    const std::optional<T>& value() const noexcept { return v_; }
    const std::optional<uint64_t>& step() const noexcept { return step_; }
private:
    std::optional<T> v_;
    std::optional<uint64_t> step_;
};

// A step's target: an object id, or a step whose result is a Ref.
using Target = std::variant<ObjectId, uint64_t>;

class Pipeline {
public:
    static logos::expected<Pipeline> make(uint64_t cap = 4096) noexcept {
        LOGOS_TRY(auto doc, WritCtr::make(cap));
        LOGOS_TRY(auto steps, doc.make_array(8));
        return Pipeline(std::move(doc), std::move(steps));
    }
    // The document a step's command is built in.
    WritCtr& doc() noexcept { return doc_; }
    uint64_t size() const noexcept { return n_; }
    // Appends a step: the command `cmd` (a tiny map in doc()) to `to`, its fields
    // `promised` (key, step) taken from those steps. Answers the step's index.
    logos::expected<uint64_t> add(const Target& to, const TinyMapView& cmd,
                                  const std::vector<std::pair<uint8_t, uint64_t>>& promised) noexcept {
        LOGOS_TRY(auto st, doc_.make_tiny_map_view(4));
        st.set_schema_type_code(step_code);
        LOGOS_TRY_VOID(st.put(0, cmd.to_anyval()));
        if (const uint64_t* on = std::get_if<uint64_t>(&to)) {
            if (*on >= n_) return std::unexpected(logos::err(ErrCode::bad_pipeline));
            LOGOS_TRY(auto a, Wire<int64_t>::make(doc_.holder(), int64_t(*on)));
            LOGOS_TRY_VOID(st.put(1, a));
        } else {
            LOGOS_TRY(auto a, Wire<Ref<void>>::make(doc_.holder(), Ref<void>{std::get<ObjectId>(to)}));
            LOGOS_TRY_VOID(st.put(2, a));
        }
        if (!promised.empty()) {
            LOGOS_TRY(auto ps, Seq<int64_t>::make(doc_, promised.size() * 2));
            for (auto& [k, at] : promised) {
                if (at >= n_) return std::unexpected(logos::err(ErrCode::bad_pipeline));
                LOGOS_TRY_VOID(ps.push_back(int64_t(k)));
                LOGOS_TRY_VOID(ps.push_back(int64_t(at)));
            }
            LOGOS_TRY_VOID(st.put(3, ps.array().to_anyval()));
        }
        LOGOS_TRY_VOID(steps_.push_back(st.to_anyval()));
        return n_++;
    }
    // Sends the pipeline (one round trip) and reads the last step's value; `last`
    // must be the last step's Promise.
    template <typename R>
    logos::expected<Reply<R>> run(Channel& ch, Promise<R> last) noexcept {
        if (n_ == 0 || last.step != n_ - 1) return std::unexpected(logos::err(ErrCode::bad_pipeline));
        LOGOS_TRY(auto p, doc_.make_tiny_map_view(1));
        p.set_schema_type_code(pipeline_code);
        LOGOS_TRY_VOID(p.put(0, steps_.to_anyval()));
        doc_.set_root(p.to_anyval());
        return invoke<R>(ch, ObjectId{}, doc_);
    }
private:
    Pipeline(WritCtr doc, logos::writ::ArrayView steps) noexcept : doc_(std::move(doc)), steps_(std::move(steps)) {}
    WritCtr doc_;
    logos::writ::ArrayView steps_;
    uint64_t n_ = 0;
};

}  // namespace logos::idl
