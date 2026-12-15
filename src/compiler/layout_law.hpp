// Logos project — https://github.com/victor-smirnov/logos
//
// layout_law.hpp — THE aggregate layout law. One copy, asked by every engine.
//
// `LogosType::scalar_layout` / `int_layout` (sema.hpp) answer the LEAF
// question: how many bytes an integer, a float, a pointer, a fat pair occupy.
// That table was unified in `8ba3c764`, and it was necessary and NOT
// sufficient: the divergences that reached running programs were all in the
// COMPOSITION rule — how members accumulate into an aggregate, whether a union
// is a sum or a max, where an enum's payload starts and whether there is a
// discriminant word at all. Those rules were written out FOUR times (mlir-gen
// over TypeRef, mlir-gen over mlir::Type, sema over SemaStructInfo, mono over
// lir_view::StructView) plus four more times as bare offset walks, and two of
// the copies were missing whole branches:
//
//   * sema had no `is_union()` branch, so `union U { b: [u8;12], big: i64 }`
//     got the SUM (24) where its layout is the MAX (16) — and sema's number is
//     the byte offset at which a custom DST's `[T]` tail begins, so every write
//     through the tail landed 8 bytes past the allocation;
//   * sema had no niche branch and read variant payloads UNSUBSTITUTED, so
//     every `Option<T>` came out {16,8} whatever T was: `Option<i32>` (really
//     8) put the tail at 16, `Option<&i64>` (niche-packed, really 8) likewise;
//   * mono had no Enum case at all — every enum fell to the `default: {8,8}`.
//
// So the law lives HERE, as pure functions over {size, align}, and each engine
// supplies only the two things that are genuinely representation-specific: how
// to enumerate an aggregate's members, and what a member's own layout is.
//
// ⚠⚠ AND THAT WAS STILL NOT ENOUGH — WHY THIS HEADER DRIVES INSTEAD OF ANSWERS.
//
// One header, five askers, and mono was still missing a branch: `enum B : u64`
// is its DISCRIMINANT, eight bytes wide, and mono ran payload → `classify_niche`
// → `tagged_enum` unconditionally and answered {4,4}. Sema and mlir-gen had the
// branch. mono's number is the byte offset of a custom DST's PREFIX field at the
// DstRef re-lowering site, so with `struct I<T:?Sized>{h:B64,k:u8,val:T}` the
// generic `?Sized` method wrote `k` at offset 4 — INSIDE the discriminant —
// while the sized instantiation wrote it at 8. MEASURED, by scanning the
// allocation for the byte that changed, not by asking a compiler.
//
// The defect was invisible because mono's copy READ COMPLETE. `payload →
// classify → tagged` is a whole thought; nothing in it points at the question it
// never asked. That is the same shape as the 26 hand-written unsigned-ness lists
// and the 15 accumulation walks: a supplier that DRIVES the decision cannot see
// the branch it does not have.
//
// So the engines no longer drive. `aggregate_layout` and `enum_layout` below are
// the whole decision, and every input to it is a POSITIONAL, UNDEFAULTED
// parameter. An engine cannot reach `tagged_enum` without also having answered
// "and what is this enum's backing type?" — there is a parameter there and the
// compiler demands a value for it. A missing branch is now a missing ARGUMENT,
// which does not compile, instead of an absent thought, which does.
//
// And because the law takes the branch, the law can NAME it: both entry points
// return the `Shape` they applied, and that name is what goes into the ledger.
// `verify_layout_engines` therefore reports an ENGINE × SHAPE matrix — how many
// answers of each shape each engine had checked against `llvm::DataLayout`. A
// branch an engine does not have shows up as a cell at ZERO, before it shows up
// as a corrupted program. `enum_layout`'s own `EnumCLike` cell was empty for
// mono; that is the report this arc exists to make possible.
//
// NOTHING in this header may include a DataLayout — not `llvm::DataLayout`, not
// `mlir::DataLayout`. The law is the answer; a second oracle in scope is how a
// fourth engine gets written. `tests/logos/layout_engine_agreement_gate.sh`
// asserts that on the SOURCE, by include rather than by call spelling: a TU
// that cannot see the declaration cannot ask the question under any spelling.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <logos/compiler/sema.hpp>   // LogosType::Kind / scalar_layout / int_layout

namespace logos::compiler::layout {

// {size, align}: `size` is the ALLOC size — the stride the backend steps
// between two adjacent values — never the store size. `align` is never 0.
struct L {
    uint64_t size = 0;
    uint64_t align = 1;
    friend constexpr bool operator==(const L&, const L&) noexcept = default;
};

constexpr uint64_t align_up(uint64_t v, uint64_t a) noexcept {
    return a > 1 ? (v + a - 1) & ~(a - 1) : v;
}

// ── THE aggregate accumulation rule ─────────────────────────────────────────
// Members in declaration order, each at its own natural alignment; the total
// rounded to the aggregate's own alignment. Matches LLVM's non-packed C layout,
// which is what `llvm::StructLayout` — the layout the object file is emitted
// with — computes.
//
// `Agg` and `Uni` stay public for the walks whose shape is fixed by the
// LANGUAGE and cannot be anything else — a tuple is always a product, a
// variant's payload list is always a product. A walk over a DECLARATION, where
// `union` / `#[repr(transparent)]` are things the source can say, must go
// through `agg_shape` + `aggregate_layout` instead; the gate asserts that no
// engine reads `is_union()` or `repr_transparent` anywhere else.
//
// `place()` returns the member's BYTE OFFSET. That is the whole point of it
// being here: the four bare offset walks (a DST prefix in sema, the same in
// mono, `offset_of!`, the DWARF member list) used to re-derive the offsets with
// their own copy of the padding arithmetic, so a prefix walk could disagree
// with the size walk of the very same struct. They now ask this accumulator,
// so an offset and a size are two READS OF ONE WALK.
class Agg {
    uint64_t offset_ = 0;
    uint64_t align_  = 1;
public:
    // Append `f`; returns the offset it lands at.
    constexpr uint64_t place(L f) noexcept {
        offset_ = align_up(offset_, f.align);
        uint64_t at = offset_;
        offset_ += f.size;
        if (f.align > align_) align_ = f.align;
        return at;
    }
    constexpr void push(L f) noexcept { (void)place(f); }
    // Where a member of layout `f` WOULD land, without appending it. This is
    // how a custom DST's `[T]` tail offset is asked: the tail contributes no
    // bytes but does force alignment.
    constexpr uint64_t next_offset(L f) const noexcept {
        return align_up(offset_, f.align);
    }
    constexpr uint64_t align() const noexcept { return align_; }
    constexpr L finish() const noexcept { return { align_up(offset_, align_), align_ }; }
};

// ── THE union rule ──────────────────────────────────────────────────────────
// Rust reference `items.union.common-storage`: every field at offset 0, size =
// max(field sizes) rounded to align = max(field aligns). A union is where the
// accumulation rule inverts — sum becomes max — which is exactly the branch
// sema did not have.
class Uni {
    uint64_t size_  = 0;
    uint64_t align_ = 1;
public:
    constexpr void push(L f) noexcept {
        if (f.size  > size_)  size_  = f.size;
        if (f.align > align_) align_ = f.align;
    }
    constexpr L finish() const noexcept { return { align_up(size_, align_), align_ }; }
};

// ── THE SHAPES THE LAW CAN APPLY ────────────────────────────────────────────
// Six, and they are closed. Every `switch` over this enum in this header is
// written WITHOUT a `default:` on purpose: adding a shape is then a compile
// error at every place that decides, instead of a silent fall-through to
// somebody's idea of a reasonable default. That is the enforcement the engines
// no longer have to remember.
enum class Shape : uint8_t {
    Product,      // struct / tuple — members accumulate
    Union,        // members overlap at 0 — the rule INVERTS (sum → max)
    Transparent,  // `#[repr(transparent)]` single member — IS its member
    EnumCLike,    // no variant carries a payload — the value IS the discriminant
    EnumTagged,   // `{ i32 disc, payload }`, or the primitive repr's union
    EnumNiche,    // the disc lives in the payload's spare values — no disc word
};
inline constexpr size_t kShapeCount = 6;

constexpr std::string_view shape_name(Shape s) noexcept {
    switch (s) {
    case Shape::Product:     return "product";
    case Shape::Union:       return "union";
    case Shape::Transparent: return "transparent";
    case Shape::EnumCLike:   return "c-like";
    case Shape::EnumTagged:  return "tagged";
    case Shape::EnumNiche:   return "niche";
    }
    return "?";
}

// What the law answered AND which branch it took. The engine never names the
// branch — it could only name the branch it thought about — so the ledger's
// shape column is the branch that RAN.
struct Answer {
    L     layout{};
    Shape shape = Shape::Product;
};

// ── THE aggregate ENTRY POINT ───────────────────────────────────────────────
// The three-way decision (transparent / union / product) was written out once
// per engine — sema, mono, mlir-gen — as an if/else each of them owned. Here it
// is once, and `agg_shape` is the only way to obtain the discriminator, so an
// engine that forgets `is_union()` is an engine that did not pass its second
// argument.
constexpr Shape agg_shape(bool repr_transparent, bool is_union,
                          size_t n_members) noexcept {
    // The single-member invariant of `#[repr(transparent)]` is enforced at
    // collect time; a multi-field one is laid out as the product it is, rather
    // than silently taking its first field's layout.
    if (repr_transparent && n_members == 1) return Shape::Transparent;
    return is_union ? Shape::Union : Shape::Product;
}

// `offsets_out`, when non-empty, receives each member's BYTE OFFSET (it may be
// shorter than `members`; entries past its end are simply not written). A size
// and an offset are then two reads of ONE walk FOR EVERY SHAPE — including the
// union, whose members are all at 0 and which the bare accumulator would sum.
inline Answer aggregate_layout(Shape shape, std::span<const L> members,
                               std::span<uint64_t> offsets_out = {}) noexcept {
    auto put = [&](size_t i, uint64_t o) {
        if (i < offsets_out.size()) offsets_out[i] = o;
    };
    switch (shape) {
    case Shape::Transparent:
        put(0, 0);
        return { members.empty() ? L{0, 1} : members[0], shape };
    case Shape::Union: {
        Uni u;
        for (size_t i = 0; i < members.size(); ++i) { u.push(members[i]); put(i, 0); }
        return { u.finish(), shape };
    }
    case Shape::Product: {
        Agg a;
        for (size_t i = 0; i < members.size(); ++i) put(i, a.place(members[i]));
        return { a.finish(), shape };
    }
    // The enum shapes are not aggregate shapes; `enum_layout` owns them. Listed
    // so this switch stays exhaustive and a seventh shape breaks the build here.
    case Shape::EnumCLike:
    case Shape::EnumTagged:
    case Shape::EnumNiche:
        break;
    }
    return { L{0, 1}, shape };
}

// Where a member of layout `m` lands AFTER `members` — the custom-DST tail
// question, the one offset that is not a declared member's. It contributes no
// bytes but does force alignment. Same shape switch, so a union-shaped or
// transparent prefix answers 0 rather than a summed offset.
inline uint64_t member_offset_after(Shape shape, std::span<const L> members,
                                    L m) noexcept {
    if (shape != Shape::Product) return 0;
    Agg a;
    for (auto& x : members) a.push(x);
    return a.next_offset(m);
}

// ── THE tagged-enum rule ────────────────────────────────────────────────────
// Value repr is `{ i32 disc, <payload blob at its own alignment> }`. The
// payload does NOT start at 4: it starts at `align_up(4, payload_align)`, so an
// 8-aligned payload puts the disc word in its own padded slot.
inline constexpr uint64_t kDiscBytes = 4;
inline constexpr L        kDisc{ kDiscBytes, kDiscBytes };

constexpr uint64_t tagged_enum_payload_offset(uint64_t payload_align) noexcept {
    return align_up(kDiscBytes, payload_align);
}
constexpr L tagged_enum(L payload) noexcept {
    Agg a; a.push(kDisc); a.push(payload); return a.finish();
}
// ── THE PRIMITIVE-REPRESENTATION rule ───────────────────────────────────────
// A data enum with a declared integer discriminant — `#[repr(u8)]`, or the
// native `enum E : u8 { .. }` — is Rust's primitive representation
// (reference `type-layout.primitive-representation-of-enums-with-fields`): a
// union of one `#[repr(C)]` struct per variant, `{ tag, fields... }`. Each
// variant's fields follow ITS tag at their own alignment, so `enum D : u8 {
// A(u8), B(u8, u8) }` is 3 bytes, and there is no niche. Without a declared
// discriminant the layout is the tagged rule above: Rust leaves `repr(Rust)`
// unspecified, and Logos is free to choose it.
inline bool primitive_repr(bool has_payload, const std::optional<L>& backing) noexcept {
    return has_payload && backing.has_value();
}

// The per-variant accumulation both enum payload rules need, in one place:
// the tagged rule's blob (max over the variants' field aggregates) and the
// primitive rule's union of `{ tag, fields... }` structs. An engine walks the
// variants once — begin, push each field, end — and reads either answer.
class EnumPayload {
    L   tag_;
    L   blob_{ 0, 1 };
    Uni pre_;
    Agg cur_, cur_pre_;
public:
    explicit constexpr EnumPayload(const std::optional<L>& backing) noexcept
        : tag_(backing ? *backing : kDisc) {}
    constexpr void begin_variant() noexcept {
        cur_ = Agg{}; cur_pre_ = Agg{}; cur_pre_.push(tag_);
    }
    constexpr void push(L f) noexcept { cur_.push(f); cur_pre_.push(f); }
    constexpr void end_variant() noexcept {
        L v = cur_.finish();
        if (v.size  > blob_.size)  blob_.size  = v.size;
        if (v.align > blob_.align) blob_.align = v.align;
        pre_.push(cur_pre_.finish());
    }
    constexpr L payload()  const noexcept { return blob_; }
    constexpr L prefixed() const noexcept { return pre_.finish(); }
};

// A niche-packed enum carries its discriminant INSIDE the payload's spare
// values — a null pointer, a low bit — so it has no disc word and is exactly
// its payload. `Option<&T>` is 8 bytes, not 16.
constexpr L niche_enum(L payload) noexcept { return payload; }

// ── THE niche-eligibility rule ──────────────────────────────────────────────
// Whether an enum packs is part of its LAYOUT, so it is part of the law. It is
// stated over a description of the variants rather than over any engine's type
// representation, so sema, mono and mlir-gen classify identically.
enum class ArmKind : uint8_t {
    Other,          // anything that disqualifies
    Ref,            // `&T` / `&mut T` — never null
    RawPtr,         // `*T` — only trusted inside a `#[zoned2]` enum
    NonNullWrapper, // `#[non_null]` pointer struct (Box/Rc/Arc/Weak), a fat pointer (`nonnull_fat_word`)
    Int,            // integer / bool arm
};

struct ArmDesc {
    ArmKind  kind          = ArmKind::Other;
    uint64_t pointee_align = 0;      // Ref only — the low-bit niche needs ≥2
    uint32_t null_off      = 0;      // NonNullWrapper only — the never-null word's offset
    uint32_t int_bits      = 0;      // Int only
    bool     int_signed    = false;  // Int only
};

struct VariantDesc {
    int64_t  disc      = 0;
    unsigned n_payload = 0;   // non-`()` payload fields
    ArmDesc  arm{};           // one field: its arm; several: `nonnull_word_arm` of their word
};

enum class NicheKind : uint8_t { None, NullPtr, LowBit };

struct Niche {
    NicheKind kind   = NicheKind::None;
    bool      packed = false;
    int64_t   none_disc = 0, some_disc = 0;   // NullPtr
    uint32_t  null_off  = 0;                  // NullPtr: offset of the null word
    int64_t   ptr_disc  = 0, val_disc  = 0;   // LowBit
    uint32_t  val_bits  = 0;
    bool      val_signed = false;
    bool      val_raw    = false;             // 64-bit `#[zoned2]` arm: no `<<1`
};

// `zoned` = the enum carries `#[zoned2]` (Writ zone objects: the allocator
// guarantees ≥2 alignment, and a Pod arm bakes the low-bit tag in itself).
inline Niche classify_niche(bool zoned, std::span<const VariantDesc> vs) noexcept {
    Niche n;
    if (vs.size() != 2) return n;

    // (1) Null-pointer niche — `Option<&T>` shape: one fieldless variant and
    //     one single non-null-pointer payload. The disc is null vs non-null at
    //     offset 0, so there is no disc word.
    const VariantDesc* none_v = nullptr;
    const VariantDesc* some_v = nullptr;
    for (auto& v : vs) {
        if (v.n_payload == 0) none_v = &v;
        else                  some_v = &v;   // several fields: `arm` names their never-null word
    }
    if (none_v && some_v &&
        (some_v->arm.kind == ArmKind::Ref ||
         some_v->arm.kind == ArmKind::NonNullWrapper)) {
        n.kind = NicheKind::NullPtr;
        n.packed = true;
        n.none_disc = none_v->disc;
        n.some_disc = some_v->disc;
        n.null_off = some_v->arm.null_off;
        return n;
    }

    // (2) Low-bit niche — two single-field data arms: one pointer to an ≥2
    //     aligned pointee (low bit always 0), one ≤56-bit integer stored as
    //     `(v<<1)|1`. Packs into ONE word; the disc IS the low bit.
    const VariantDesc* ptr_arm = nullptr;
    const VariantDesc* val_arm = nullptr;
    uint32_t vbits = 0; bool vsigned = false;
    for (auto& v : vs) {
        if (v.n_payload != 1) return n;
        const ArmDesc& a = v.arm;
        bool is_ptr = (a.kind == ArmKind::Ref && a.pointee_align >= 2) ||
                      (zoned && (a.kind == ArmKind::Ref || a.kind == ArmKind::RawPtr));
        bool is_val = a.kind == ArmKind::Int &&
                      (a.int_bits <= 56 || (a.int_bits == 64 && zoned));
        if (is_ptr && !ptr_arm)      ptr_arm = &v;
        else if (is_val && !val_arm) { val_arm = &v; vbits = a.int_bits; vsigned = a.int_signed; }
        else return n;
    }
    if (ptr_arm && val_arm) {
        n.kind = NicheKind::LowBit;
        n.packed = true;
        n.ptr_disc = ptr_arm->disc;
        n.val_disc = val_arm->disc;
        n.val_bits = vbits;
        n.val_signed = vsigned;
        n.val_raw = (vbits == 64);
    }
    return n;
}

// Kind → (bit width, signedness) for a low-bit VALUE arm. Kept here rather
// than re-tabulated per engine: whether `u24` can be an arm is part of the
// layout, and three copies of a table is how the branches drifted apart.
// `usize`/`isize` are deliberately absent — they are 64-bit, and a 64-bit arm
// packs only in the `#[zoned2]` raw form, which names its widths explicitly.
inline bool int_arm_of_kind(LogosType::Kind k, uint32_t& bits, bool& sgn) noexcept {
    using K = LogosType::Kind;
    switch (k) {
    case K::Bool: bits = 1;  sgn = false; return true;
    case K::I8:   bits = 8;  sgn = true;  return true;
    case K::U8:   bits = 8;  sgn = false; return true;
    case K::I16:  bits = 16; sgn = true;  return true;
    case K::U16:  bits = 16; sgn = false; return true;
    case K::I24:  bits = 24; sgn = true;  return true;
    case K::U24:  bits = 24; sgn = false; return true;
    case K::I32:  bits = 32; sgn = true;  return true;
    case K::U32:  bits = 32; sgn = false; return true;
    case K::I56:  bits = 56; sgn = true;  return true;
    // 64-bit arms pack ONLY in a `#[zoned2]` raw niche (no shift — the producer
    // bakes the low-bit-1 tag in); `classify_niche` enforces that.
    case K::I64:  bits = 64; sgn = true;  return true;
    case K::U64:  bits = 64; sgn = false; return true;
    default: return false;
    }
}

// ADR 0055 D2: the metadata a pointer to `t` carries, as rustc's `ptr_metadata_ty` over `struct_tail`:
// none for a sized pointee, the length for `[T]` / `str`, the vtable for `dyn`, and a struct's tail's,
// recursively. `tail_of(s)`: the last field of the struct instance `s` after substitution (null: none);
// the engine's registry answers it, the law walks it. A type parameter is Thin: asked after substitution.
enum class Meta : uint8_t { Thin, Len, VTable };
template <class TailOf>
Meta pointee_meta(TypeRef t, TailOf&& tail_of) {
    using K = LogosType::Kind;
    for (int depth = 0; t && depth < 32; ++depth, t = tail_of(t)) {
        const K k = t.kind();
        if (k == K::UnsizedSlice || k == K::Str) return Meta::Len;
        if (k == K::UnsizedDyn) return Meta::VTable;
        if (k != K::Struct && k != K::ZonedStruct) return Meta::Thin;
    }
    return Meta::Thin;
}

// ADR 0052 D8: the word of a fat pointer that is never null by the handle's
// form, as rustc's niche: the data half (0) of `&`/`&mut`/Box/Rc/Arc of `dyn`,
// `[T]`, `str` or a custom DST; the vtable half (8) of a raw `*const/*mut dyn`
// and of a raw pointer to a custom DST whose tail is `dyn`. `dst`: the metadata
// of a pointer to a custom DST (ADR 0055 D1: `Ref`/`MutRef`/`Ptr` of the struct;
// Thin for any other pointer, the engine's registry answers it). -1: none (a raw
// slice or raw slice-tail DST pointer may be null in both halves).
inline int nonnull_fat_word(TypeRef t, Meta dst) noexcept {
    using K = LogosType::Kind;
    const K k = t ? t.kind() : K::Void;
    if (dst != Meta::Thin && (k == K::Ref || k == K::MutRef)) return 0;
    if (dst != Meta::Thin && k == K::Ptr) return dst == Meta::VTable ? 8 : -1;
    return -1;
}
// A `#[non_null]` struct's first word is a pointer that is never null: thin (8), fat (16, `Rc<dyn Tr>`), and
// followed by an allocator (`Box<[T], &A>`, 24; ADR 0056 D4: rustc's niche is the data pointer at any size).
constexpr bool nonnull_wrapper_size(uint64_t size) noexcept {
    return size >= 8;
}

// Build an `ArmDesc` for the payload types every engine can classify without
// consulting a struct registry. `nonnull_wrapper` is the one question that
// needs one (`#[non_null]` + `nonnull_wrapper_size` → Box/Rc/Arc/Weak); the
// caller answers it, the law decides what it means; so is `dst` (the metadata
// of a pointer to a custom DST, nonnull_fat_word).
inline ArmDesc arm_desc_of_kind(TypeRef t, uint64_t pointee_align,
                                bool nonnull_wrapper, Meta dst) noexcept {
    using K = LogosType::Kind;
    const K k = t.kind();
    ArmDesc a;
    if (int w = nonnull_fat_word(t, dst); w >= 0) {
        a.kind = ArmKind::NonNullWrapper;
        a.null_off = uint32_t(w);
        return a;
    }
    if (dst != Meta::Thin) return a;   // a raw pointer to a slice-tail DST: no niche, not a thin RawPtr
    if (k == K::Ref || k == K::MutRef || k == K::FnPtr) {   // never null: `Option<fn()>` is 8 (Rust)
        a.kind = ArmKind::Ref;
        a.pointee_align = k == K::FnPtr ? 1 : pointee_align;
        return a;
    }
    if (k == K::Ptr) { a.kind = ArmKind::RawPtr; return a; }
    if (nonnull_wrapper) { a.kind = ArmKind::NonNullWrapper; return a; }
    uint32_t bits = 0; bool sgn = false;
    if (int_arm_of_kind(k, bits, sgn)) {
        a.kind = ArmKind::Int; a.int_bits = bits; a.int_signed = sgn;
    }
    return a;
}

// ── rustc's null-pointer niche AT ANY DEPTH ─────────────────────────────────
// The offset of a word inside a value of type `t` that its type says is never null: a reference or fn
// pointer, a fat handle's never-null half, a `#[non_null]` wrapper's pointer, and in a struct, tuple,
// closure or array the first member's such word at that member's offset. rustc takes a niche from any
// field: `Option<(i64, &T)>` and `Option<{i64, &T}>` are 16 bytes. -1: none. A union has none (its
// bytes are any member's), and so has an enum (its payload words are another variant's in its
// sibling; its tag's spare values are not a niche here). The engine answers four questions:
//   e.layout(t) -> L                           its layout of `t`
//   e.members(t, std::vector<TypeRef>&, Shape&) -> bool   a struct's field types, substituted, and its
//                                              `agg_shape` (false: no such struct)
//   e.non_null(t) -> bool                      a `#[non_null]` struct
//   e.dst_meta(t) -> Meta                      a pointer to a custom DST: its metadata (Thin otherwise)
template <class E>
int nonnull_word(TypeRef t, E& e, int depth = 0) {
    using K = LogosType::Kind;
    if (!t || depth > 32) return -1;
    const K k = t.kind();
    if (int w = nonnull_fat_word(t, e.dst_meta(t)); w >= 0) return w;
    if (k == K::Ref || k == K::MutRef || k == K::FnPtr) return 0;
    auto product = [&](auto&& elems) {
        Agg a;
        for (TypeRef m : elems) {
            const uint64_t at = a.place(e.layout(m));
            if (int w = nonnull_word(m, e, depth + 1); w >= 0) return int(at) + w;
        }
        return -1;
    };
    switch (k) {
    case K::Tuple:   return product(t.tuple_elems());
    case K::Closure: return product(t.closure_captures());
    case K::Array:   return t.arr_size() > 0 ? nonnull_word(t.elem(), e, depth + 1) : -1;
    case K::Struct: case K::ZonedStruct: {
        if (e.non_null(t) && nonnull_wrapper_size(e.layout(t).size)) return 0;
        std::vector<TypeRef> ms;
        Shape shape = Shape::Product;
        if (!e.members(t, ms, shape) || shape == Shape::Union || ms.empty()) return -1;
        if (shape == Shape::Transparent) return nonnull_word(ms[0], e, depth + 1);
        return product(ms);
    }
    default: return -1;
    }
}

// A payload that is no pointer itself but holds a never-null word at `w` (`Some((i64, &T))`, or a
// variant of several fields) is a null-pointer arm whose null word is at `w`.
inline ArmDesc nonnull_word_arm(ArmDesc a, int w) noexcept {
    if (a.kind == ArmKind::Other && w >= 0) { a.kind = ArmKind::NonNullWrapper; a.null_off = uint32_t(w); }
    return a;
}

// The never-null word of a variant's payload fields, laid out as `EnumPayload` lays them: in order,
// each at its alignment. `words[i]`: `nonnull_word` of field i.
inline int payload_nonnull_word(std::span<const L> fields, std::span<const int> words) noexcept {
    Agg a;
    for (size_t i = 0; i < fields.size(); ++i) {
        const uint64_t at = a.place(fields[i]);
        if (i < words.size() && words[i] >= 0) return int(at) + words[i];
    }
    return -1;
}

// ── THE C-LIKE DISCRIMINANT'S LAYOUT, FROM ITS DECLARED BACKING KIND ────────
// `enum E : u24` weighs what a `u24` weighs — {4,4}, the INTEGER rule, not
// `(24+7)/8` = a 3-byte type whose size is not a multiple of its own alignment.
// One function so the three engines cannot reach that number by three routes:
// mlir-gen used to go the long way round (backing TypeRef → mlir::Type →
// getWidth → int_layout) and arrive at the same answer by luck of the table.
// An unmappable kind answers `nullopt`, which the law reads as "no backing
// declared" — the default `i32` discriminant.
inline std::optional<L> backing_layout(LogosType::Kind k) noexcept {
    auto sl = LogosType::scalar_layout(k);
    if (sl.align == 0) return std::nullopt;
    return L{ sl.size, sl.align };
}

// ── THE enum ENTRY POINT — THE WHOLE DECISION, IN ONE PLACE ─────────────────
// FIVE positional, undefaulted arguments. This signature is the point of the
// reshape: an engine that has never heard of a C-like enum's backing type
// cannot call this at all, because `backing` is a parameter and there is no
// default for it. The branch mono was missing is now a value mono must produce.
//
//   has_payload — does ANY variant carry a payload? If not, the enum HAS no
//                 payload and no disc word: the value IS the discriminant.
//   packed      — `classify_niche(...).packed`, the law's own classifier.
//   payload     — `EnumPayload::payload()`: the tagged rule's blob.
//   prefixed    — `EnumPayload::prefixed()`: the primitive rule's union.
//   backing     — `backing_layout(declared backing kind)`; `nullopt` ⇒ i32.
//
// `packed` and `payload` are ignored on the C-like and primitive paths and
// `prefixed` everywhere but the primitive one: that is deliberate. Every engine computes all four, so the CALL SITES
// stay identical and a reader comparing two engines is comparing four
// expressions, not two control-flow graphs.
inline Answer enum_layout(bool has_payload, bool packed, L payload, L prefixed,
                          std::optional<L> backing) noexcept {
    if (!has_payload)
        return { backing ? *backing : kDisc, Shape::EnumCLike };
    if (primitive_repr(has_payload, backing))
        return { prefixed, Shape::EnumTagged };
    return packed ? Answer{ niche_enum(payload),  Shape::EnumNiche }
                  : Answer{ tagged_enum(payload), Shape::EnumTagged };
}

// Does ANY variant carry a payload? The `has_payload` argument above, computed
// from the same `VariantDesc` list the niche classifier reads, so the two
// cannot disagree about which variants have fields.
inline bool any_payload(std::span<const VariantDesc> vs) noexcept {
    for (auto& v : vs) if (v.n_payload) return true;
    return false;
}

// ── THE cross-engine ledger ─────────────────────────────────────────────────
// `verify_layout_engines()` can compare the two mlir-gen engines with
// `llvm::DataLayout` because all three are reachable from one translation unit
// at one moment. Sema's and mono's answers are not: they are computed and
// consumed before mlir-gen exists. A comparison that cannot reach an engine
// reports "no disagreements" about an engine it never asked — which is the
// exact shape of the failure this whole arc is about.
//
// So the engines that run EARLY record what they answered, keyed by the type,
// and the verifier — which does have `llvm::DataLayout` — checks the record.
// The ledger is append-only within one compile and lives for the process.
// The ONE name for a type in the ledger: `<pkg>.<concrete name>`. Both sides
// of the check derive it from the same two pieces (mlir-gen's `qualify_pkg`
// forwards here), so a key cannot be spelled two ways and quietly not match.
inline std::string type_key(std::string_view pkg, std::string_view concrete_name) {
    if (pkg.empty()) return std::string(concrete_name);
    std::string r;
    r.reserve(pkg.size() + 1 + concrete_name.size());
    r.append(pkg); r.push_back('.'); r.append(concrete_name);
    return r;
}

struct LedgerEntry {
    const char* engine;   // "sema_abi_layout" / "mono_abi_layout" / "layout_of"
    std::string key;      // the type as that engine named it
    L           answer;
    // THE BRANCH THAT RAN, named by the law rather than by the engine — an
    // engine can only name a branch it thought of. This is the second axis of
    // the ENGINE × SHAPE matrix the verifier prints: a shape an engine never
    // reaches is a cell at zero, which is what mono's missing C-like branch
    // looked like for as long as nobody had a column for it.
    Shape       shape = Shape::Product;
    // #61: THE ROUND THAT ANSWERED. A metaprog compile re-runs sema, mono and a
    // JIT mlir-gen once per fixpoint iteration, and every one of them records.
    // The verifier deduped on (engine, key) FIRST-WINS, so round 0's answer
    // about a type the metaprog had not finished emitting BEAT the final
    // round's answer about the emitted one. MEASURED: `struct St { w:
    // <typeof(Bed) as CtrLeafFamily>::LeafWalk }` — mono and sema both recorded
    // 8 in round 0 (the {8,8} guess over the still-unresolved projection) and
    // 72 in the final round; the verifier read the 8 and called the correct
    // object a disagreement. The LATEST round's answer supersedes: it is the
    // one about the program being emitted. Within a round, first-wins is
    // unchanged.
    unsigned    round = 0;
};

// The floor the gate asserts on the recorded count is what makes an empty
// ledger red. Written by one thread at a time: the codegen units (ADR 0049)
// record into their own `UnitRecords` (below).
std::vector<LedgerEntry>& ledger() noexcept;
// The `Answer` — layout AND shape — goes in as one value, straight from the
// law's own return. There is no overload that takes a bare `L`: a caller cannot
// record an answer while inventing its own name for the branch.
void record(const char* engine, std::string key, Answer answer) noexcept;
bool recording_enabled() noexcept;

// ── A DECLINE IS AN ANSWER, AND IT MUST BE A RECORDED ONE ───────────────────
//
// The ledger above holds what an engine ANSWERED. It has nothing to say about
// the case an engine could not answer, and every one of the three engines has
// that case: a struct whose definition is not in its registry, a kind its
// switch does not name. Each of them met it with `return {8,8}` — a plausible
// number, silently, recording nothing.
//
// That default is not a wrong answer among right ones; it is the reason a wrong
// answer cannot be SEEN. `verify_layout_engines` compares recorded answers
// against `llvm::DataLayout`; a type nothing recorded has no row, so the matrix
// "cannot have a cell for it, by construction". MEASURED: `sizeof::<W<i128>>()`
// answered 8 for a 32-byte type — mono never instantiated `W<i128>` because a
// type mentioned only in `sizeof` was not treated as an instantiation demand,
// `layout_of` found no definition, took the `{8,8}` default WITHOUT calling
// `struct_def_layout`, and so recorded nothing at all. The gate reported 0
// disagreements, truthfully, about a comparison it was never given the chance
// to make. `malloc(sizeof::<W<i128>>())` asked for 8 bytes.
//
// So an engine that cannot answer says so HERE. A decline carries the engine,
// the type as that engine could name it, and WHY — and the verifier reports the
// count on the census line the gate floors. The engine that is asked at CODEGEN
// (`layout_of`, whose number reaches `malloc`) additionally dies on the spot:
// there is no phase after it in which a missing definition could arrive.
struct Decline {
    const char* engine;
    std::string key;   // the type as that engine could name it (may be a kind)
    std::string why;
    unsigned    round;  // #61: which gen ROUND recorded it (see gen_round())
};

// ⚠ A DECLINE IS A FACT ABOUT ONE ROUND, NOT ABOUT THE PROGRAM.
//
// A compile with metaprogramming runs the WHOLE front end many times: every
// metaprog fixpoint iteration and every metacall re-runs sema, mono and a JIT
// `mlir_gen` over a SNAPSHOT of a program the metaprog has not finished
// emitting into. A type that does not exist yet in round 0 — a struct field
// spelled `<typeof(C) as CtrLeafFamily>::LeafWalk` before the container item's
// handler has produced `<C>Cfg` — is legitimately unsizeable THERE, and every
// engine says so.
//
// `verify_layout_engines()` compares against `llvm::DataLayout`, i.e. against
// the layout THE OBJECT FILE IS EMITTED WITH. That is the last round and only
// the last round. Judging round 0's declines at the end therefore reports a
// disagreement about a type the artifact does not contain — measured on
// `pub struct St { w: <typeof(Bed) as CtrLeafFamily>::LeafWalk }`, which emits
// a correct object and still aborted with `[declined] <kind 32>` from three
// engines, all of them recorded before the family existed.
//
// So declines are STAMPED with the round that recorded them and the verifier
// judges the CURRENT round. Nothing is dropped: the final round's engines
// re-ask every question over the final program, so a type that is still
// unsizeable when the object is written declines again, in the round that is
// judged. `end_gen_round()` is called by `mlir_gen` after the verifier has run,
// so the round number advances exactly once per gen.
unsigned gen_round() noexcept;
void end_gen_round() noexcept;

// ADR 0049: the N codegen units of one module lower ONE program snapshot, so
// they are one round, bumped once after the pool (lower_codegen_units). A unit
// records into its own buffer, and its verifier reads the ledger as it was
// before the pool plus that buffer, never another unit's: what it judges does
// not depend on the schedule. The buffers join the ledger after the pool, and
// the verifier's report (`out`, and `fatal` for a disagreement) is printed
// then, in unit order.
struct UnitRecords {
    std::vector<LedgerEntry> ledger;
    std::vector<Decline>     declines;
    std::string              out, fatal;
};
void set_unit_records(UnitRecords* u) noexcept;   // this thread's buffer, or none
UnitRecords* unit_records() noexcept;

// Declines are recorded whenever the ledger is recording, and are ALWAYS
// counted — `n_declined` is a floor-zero field of the census line, so a decline
// that reaches the verifier is a red gate rather than a footnote.
std::vector<Decline>& declines() noexcept;
void record_declined(const char* engine, std::string key, std::string why) noexcept;

// Name a `LogosType::Kind` for a decline whose subject has no type name at all
// (the `default:` arm of a layout switch). One spelling, so two engines
// declining over the same kind produce the same key.
std::string kind_key(LogosType::Kind k) noexcept;

// ⚠ THE CANARY — FAULT INJECTION SO A GATE CAN PROVE ITS INSTRUMENT IS LIVE.
//
// `verify_layout_engines()` reports "0 disagreements" both when every engine
// agrees and when it never managed to ask one. Those are the same string, the
// same exit code, and the same green gate — which is the failure this whole arc
// is about, one level up. The previous answer was to ENUMERATE the ways the
// check could go blind (an engine stops recording, the census line disappears,
// the lattice does not reach the registry) and floor each one. That list is
// written by the same mind that wrote the check, so it is exactly as incomplete.
//
// `LOGOS_LAYOUT_CANARY=<engine>` makes the compiler lie about that engine's
// layout by one byte. The gate compiles the SAME program a second time with it
// set and demands the census come back with a NONZERO disagreement count naming
// that engine. If it does not, the gate reports ITSELF broken. No one has to
// think of the blinding mode: whatever kills the comparison also kills the
// canary, because the canary is judged by the same `bad.size()` field of the
// same census line as the real run.
//
// The named engine is one of: `sema_abi_layout`, `mono_abi_layout` (perturbed
// HERE, on the way into the ledger — so the recording door, the dedup, the
// key→truth lookup, the per-engine count and the comparison are all ridden),
// `layout_of`, `mlir_abi_size` (perturbed at the comparison site in
// `verify_layout_engines`, which is where those two are asked).
//
// Off unless the variable is set, read once; a normal compile pays one
// already-initialised static read per `record` call.
const char* canary_engine() noexcept;

}  // namespace logos::compiler::layout
