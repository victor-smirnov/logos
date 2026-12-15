// Logos project — https://github.com/victor-smirnov/logos
//
// Logos Typed IR (L-IR) — produced by the semantic analysis pass.
//
// L-IR is the compiler's first fully-typed intermediate representation.
// Every expression node carries a `TypeRef type`.  All name
// lookups, parentheses, and type aliases have been resolved.  The IR
// is suitable for monomorphisation (Batch D) without re-running sema.
//
// Ownership: all LogosType* pointers inside an LProgram are owned by
// LProgram::type_pool (a TypePool value).  Do not outlive LProgram.
//
// Node types use std::variant + std::unique_ptr for recursive sub-nodes.

#pragma once

#include <logos/compiler/sema.hpp>   // LogosType, TypePool, SemaResult
#include <logos/compiler/lir_view.hpp> // ExprRef/StmtRef/BlockRef (Stage D bridge)
#include <deque>
#include <logos/compiler/str_map.hpp>
#include <logos/writ/compat.hpp>    // arena_offset_t
#include <logos/writ/compat.hpp>  // ExternalRef, resolve_external_ref (cross-arena body refs)
#include <unordered_set>
#include <string>
#include <cctype>
#include <set>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace logos::compiler::lir {

// ── Forward declarations ──────────────────────────────────────────────────

// The husk LExpr skeleton struct is gone — expression handles are mirror VIEWS.
using LExprPtr     = lir_view::ExprRef;
// Stage D: blocks are eager-emitted mirror VIEWS. LBlockPtr is a BlockRef
// handle (each IS its mirror); complete a block via lir_mirror_block(prog, vec).
using LBlockPtr    = lir_view::BlockRef;
// Stage E (decl→Writ): LFunctionPtr is a FunctionView handle over the
// function's Writ decl mirror (each IS its mirror, like LBlockPtr). The
// `struct FunctionDraft` build buffer is GONE — fn decls are DIRECT-BUILT into
// the WritCtr (mono: DeclBuilder via clone_fn; sema: DeclBuilder via lower_fn).
// Stored collections (LProgram::functions/specializations, {Struct,Trait,Impl}
// Def::methods, SemaCache) hold Views — refcount-free, arena-stable.
using LFunctionPtr = lir_view::FunctionView;

// ── Patterns (for match arms) ─────────────────────────────────────────────
//
// B.6 Stage 3.5 step 7e/7f: leaf payload structs (PatInt/PatBool/PatVariant/
// PatWild/PatRange) were deleted — their data flows directly into the mirror
// via lir_mirror_emit_pat_*. Compound payload structs below are scratchpad
// types: sema_stmt fills their fields, then passes to lir_mirror_emit_pat_X.

// Pattern with payload bindings: Option::Some(x) => { use x }
struct PatVariantData {
    std::string enum_name;
    std::string variant;
    int64_t     disc;
    std::vector<std::string>        bindings;      // bound variable names
    std::vector<TypeRef>   binding_types;  // their types
};

// OR pattern: 1 | 2 | 3 — each alternative must be a non-OR pattern.
struct PatOr;
// Tuple pattern: (a, b, c) — matches a tuple, binding each element.
struct PatTuple;
// Struct pattern: Point { x: p, y } — binds/tests struct fields.
struct PatStruct;
// Slice pattern: [a, b] or [first, .., last].
struct PatSlice;
// @ binding: name @ sub_pat — binds scrutinee to name AND tests sub_pat.
struct PatAt;
// ref / ref mut binding — binds scrutinee by reference.
struct PatRefBind {
    std::string      name;
    bool             is_mut;
    TypeRef bind_type;  // &T or &mut T
};
// Reference pattern: &pat or &mut pat — strips one level of indirection.
struct PatRefPat;

// Forward declaration: Pattern is defined after all alternatives are complete
// (see end of pattern section). Sub-pattern containers (vector<Pattern>) work
// with the forward decl.
struct Pattern;

struct PatOr   { std::vector<Pattern> alts; };
struct PatTuple {
    std::vector<std::string>        bindings;      // bound variable names (or "_" to skip)
    std::vector<TypeRef>   binding_types; // their types (filled by sema)
    std::vector<Pattern>            subs;          // sub-pattern per element (parallel to bindings)
};
// PatFieldBinding: sub empty = shorthand binding, sub[0] = explicit sub-pattern.
struct PatFieldBinding {
    std::string          field_name;
    std::vector<Pattern> sub;   // 0 = shorthand, 1 = explicit
    uint32_t             slot = 0xFFFFFFFFu;  // Phase-1: shorthand binding's slot
    bool                 is_mut = false;      // shorthand written `mut x` (by value)
};
struct PatStruct {
    std::string                   struct_name;
    std::vector<PatFieldBinding>  fields;
    bool                          has_rest;
};
struct PatSlice {
    std::vector<Pattern>  prefix;   // elements before ..
    std::vector<Pattern>  rest;     // 0 = no rest, 1 = has rest (..)
    std::vector<Pattern>  suffix;   // elements after ..
};
struct PatAt {
    std::string          name;
    std::vector<Pattern> sub;   // exactly 1 element: the inner pattern
    TypeRef     type;
    bool        is_mut = false; // `mut n @ sub` — the by-value binding modifier
    uint8_t     ref_mode = 0;   // 1 `ref n @ sub`, 2 `ref mut n @ sub` (pat_keys::AT_REF_MODE)
};
struct PatRefPat {
    std::vector<Pattern> inner;  // exactly 1 element: the dereferenced pattern
    bool                 is_mut;
};

// B.6 Stage 3.5 step 7e: Pattern is a POD shell — payload lives in the LIR
// mirror; pattern variant kinds are transient parameter packs, not stored.
struct Pattern {
    mutable const uint8_t* mirror_ptr_ = nullptr;

    Pattern() = default;
    Pattern(const Pattern&) = default;
    Pattern(Pattern&&) noexcept = default;
    Pattern& operator=(const Pattern&) = default;
    Pattern& operator=(Pattern&&) noexcept = default;
};

// ── Writ SDN literal tree ───────────────────────────────────────────────

struct WritVal;
// ADR 0007 slice 1c: WritVal is pool-owned by LProgram::writ_val_pool_.
using WritValPtr = WritVal*;

struct WVNull  {};
struct WVBool  { bool value; };
struct WVInt   { int64_t value; };
struct WVFloat { double value; };
struct WVStr   { std::string value; };

struct WVMapEntry {
    std::variant<std::string, int64_t> key;
    WritValPtr val = nullptr;
};

struct WVMap   {
    std::vector<WVMapEntry> entries;
    std::string key_type;  // "" = ObjectMap (tc=101); "I32" = MapI32AnyVal (tc=105)
};
struct WVArray {
    std::vector<WritValPtr> elements;
    std::string elem_type;  // "" = AnyVal (ObjectArray tc=100); "I32" = ArrayI32 tc=104; "U64" = ArrayU64 tc=108
};

// Runtime capture placeholder: $x or ${expr} inside an @-literal.
// param_index: position of this PARAM slot in the template blob (0-based, unique per slot).
// value_index: deduplicated capture value (multiple slots can share one value_index if
//              they capture the same pure identifier — one coercion, multiple writes).
struct WVCapture {
    uint32_t param_index;   // slot position in template (unique)
    uint32_t value_index;   // which resolved value to use (deduplicated)
};

// Component-metaprog slice 1B: first-class Logos Type embedded in @-literal.
// Lowers to a TinyObjectMap with schema_type_code = type_hash::Type (107) at codegen.
struct WVType {
    uint32_t    kind;
    uint64_t    uid;   // first 8 bytes of full 32-byte type UID
    std::string name;
    TypeRef     type = nullptr;   // the resolved type (ADR 0060 D1); null when it did not resolve
};

struct WritVal {
    mutable const uint8_t* mirror_ptr_ = nullptr;  // Stage 3g.2 back-pointer

    WritVal() = default;
    WritVal(const WritVal&) = default;
    WritVal(WritVal&&) noexcept = default;
    WritVal& operator=(const WritVal&) = default;
    WritVal& operator=(WritVal&&) noexcept = default;
};

// A Writ SDN literal (@{...}, @[...], @scalar) lowered to a tree.
// If has_captures == false: pure compile-time blob (current ZoneBuilder path).
// If has_captures == true:  template blob + runtime substitution.
//   capture_exprs[v] = Logos expression for value_index v.
//   capture_types[v] = resolved LogosType* for value_index v (for coercion).
//   capture_param_count = total number of PARAM slots in template.
struct EWritLit {
    WritValPtr root = nullptr;
    bool has_captures = false;
    std::vector<LExprPtr>                    capture_exprs;   // one per unique value
    std::vector<TypeRef>                     capture_types;   // one per unique value
    uint32_t                                 capture_param_count = 0; // total slots
    // M.x: pre-serialised Writ blob (metacall WritStatic splice). When
    // non-empty, codegen emits these bytes directly into rodata as
    // [u64 size][bytes] and returns WritStatic{ptr=global+8}. `root` and
    // capture-related fields are ignored on this path.
    std::string                              static_blob;
    uint8_t                                  frag = 0;   // ADR 0059 D5: an ExprBlob's fragment kind, the top byte of the blob's size prefix
};

// ── Expression node payloads ──────────────────────────────────────────────

struct ELitInt    { int64_t value; };
struct ELitFloat  { double value; };
struct ELitBool   { bool value; };
struct ELitStr    { std::string value; };

struct EVarRef    { std::string name; };

struct EEnumLit   {
    std::string enum_name;
    std::string variant;
    int64_t     disc;           // discriminant value (fits backing type, default i32)
};

// Enum variant with payload: Option::Some(42)
struct EEnumLitData {
    std::string           enum_name;
    std::string           variant;
    int64_t               disc;
    std::vector<LExprPtr> payload;  // payload values
};

// ADR 0030 S8 row 6: a call of a trait item through a type (`T::m(..)`,
// `Trait::m(..)` with Self bound to `T`) — the trait (its qualified identity),
// the item, Self and the trait's arguments. mono answers it from the impl for
// Self once Self is concrete; the callee spelling is not the identity.
struct TraitItemRef {
    std::string          trait;
    std::string          method;
    TypeRef              self = nullptr;
    std::vector<TypeRef> trait_args;
};

struct ECall      {
    std::string                   callee;
    std::vector<TypeRef> type_args;  // empty for non-generic calls
    std::vector<LExprPtr>         args;
};

struct EMethodCall {
    LExprPtr                      receiver = {};
    std::string                   method;
    // Concrete function symbol selected by sema for direct calls.
    // Empty means "resolve by receiver type + method name" in later phases.
    std::string                   resolved_symbol{};
    std::vector<TypeRef> type_args;  // [NEW] for generic methods
    std::vector<LExprPtr>         args;
    int32_t                       vtable_index = -1;  // -1 = direct (struct), >=0 = virtual (class)
    std::string                   resolved_type{};    // class/struct where method is defined (for inherited methods)
    // Tag-dispatch info: set when receiver is &tagged<TS> Trait.
    // When non-empty, codegen reads type_code via TS and dispatches through
    // the @__logos_tag_dispatch_<tag_system>_<trait_name>_<method> table.
    std::string                   tag_system{};       // e.g. "DataTypeTagSystem" (empty = not tagged dispatch)
    std::string                   tag_trait{};        // e.g. "Stringify"
    // ADR 0030 S8 row 6: the qualified identity (`pkg::Trait`) of the trait
    // whose item a bound-dispatched call names (`x.m()` with `x: T`, `T: Tr`).
    std::string                   trait_identity{};
};

struct EBinOp {
    std::string op;             // "+", "-", "==", "&&", ...
    LExprPtr    lhs = {};
    LExprPtr    rhs = {};
};

struct EUnary {
    std::string op;             // "-" or "!"
    LExprPtr    operand = {};
};

// & address-of: returns alloca pointer for a variable (does not dereference)
struct EAddrOf {
    std::string var_name;
};

// Address of a temporary rvalue: &expr where expr is not a named variable.
// Codegen spills the inner expression to an anonymous alloca.
struct EAddrOfTemp {
    LExprPtr inner = {};
    bool     is_mut = false;  // true → &mut T, false → &T
};

struct EDeref {
    LExprPtr operand = {};
};

struct EFieldRead {
    LExprPtr    receiver = {};
    std::string field;
};

struct EIndexRead {
    LExprPtr receiver = {};
    LExprPtr index = {};
};

struct EStructLit {
    std::string name;
    std::vector<std::pair<std::string, LExprPtr>> fields;
};

struct EArrLit {
    std::vector<LExprPtr> elems;
    // element type is LExpr::type->elem
};

struct ECast {
    LExprPtr operand = {};
    // target type is LExpr::type.
    // For Writ typed container casts (e.g. &[i32] as <I32>[]):
    //   writ_build_fn names the stdlib builder (e.g. "writ_build_array_i32").
    //   source type is Slice; result type is Writ.
    std::string writ_build_fn = {};  // empty = ordinary numeric/pointer cast
};

// if cond { then_val } else { else_val }  — used when if is an expression.
// Both branches must yield the same type.
struct EIfExpr {
    LExprPtr cond = {};
    LExprPtr then_val = {};
    LExprPtr else_val = {};
};

// Match expression arm: pattern [guard] => expr
struct EMatchArm {
    Pattern                  pat;
    std::optional<LExprPtr>  guard;
    LExprPtr                 value = {};
    uint32_t                 line = 0;   // the arm's source line (0: none)
};

// Mirror-view form of an expression match arm: value/guard reference an
// already-emitted mirror (mono's subst_expr returns ExprRef, no husk). The
// pattern stays a real lir::Pattern (PatSubstWalker builds it).
struct EMatchArmView {
    Pattern           pat;
    lir_view::ExprRef guard{};
    lir_view::ExprRef value{};
    uint32_t          line = 0;
};

// match expr { pat => val, ... } — produces a value
struct EMatchExpr {
    LExprPtr               scrut = {};
    std::vector<EMatchArm> arms;
};

// Tuple literal: (a, b, c)
struct ETupleLit {
    std::vector<LExprPtr> elems;
};

// Tuple element access: t.0, t.1
struct ETupleIndex {
    LExprPtr  receiver = {};
    uint32_t  index;
};

// Closure: wrapper for the full EClosure (defined after LBlock).
// ADR 0007 slice 1c: EClosure is pool-owned by LProgram::closure_pool_.
struct EClosure;
struct EClosureBox {
    EClosure* inner = nullptr;
};

// Closure call: closure(args...)
struct EClosureCall {
    LExprPtr              callee = {};
    std::vector<LExprPtr> args;
};

// Call via fn(T) -> R bare function pointer (no env_ptr, no fat pointer).
struct EFnPtrCall {
    LExprPtr              callee = {};  // EVarRef to the fn-ptr variable
    std::vector<LExprPtr> args;
};

// Slice construction: &arr (whole array → slice) or &arr[lo..hi]
struct ESliceLit {
    LExprPtr base = {};    // pointer to first element
    LExprPtr len = {};     // length as i64
};

// Slice element access: s[i]
struct ESliceIndex {
    LExprPtr slice = {};
    LExprPtr index = {};
};

// Slice length: s.len()
struct ESliceLen {
    LExprPtr slice = {};
};

// Slice / str as_ptr: s.as_ptr() → *const u8
struct ESlicePtr {
    LExprPtr slice = {};
};

// format() compiler built-in: format("x={}, y={}", x, y)
// Returns *mut u8 (heap-allocated, caller frees via format_free).
// The compiler builds tags[] and data[] arrays and calls __format_impl.
struct EFormatCall {
    LExprPtr                    fmt = {};        // format string expr
    std::vector<LExprPtr>       args;       // arguments (without fmt)
    std::vector<TypeRef> arg_types; // parallel to args, resolved at sema
};

// Variadic pack expansion: args... in function body.
// Expanded by mono into individual EVarRef nodes.
struct EPackExpand {
    std::string var_name;  // the pack variable being expanded (e.g. "rest")
};

// sizeof::<T>() — size in bytes of type T, computed at compile time via GEP trick.
struct ESizeOf {
    TypeRef elem_type = nullptr;
};

// alignof::<T>() — alignment in bytes of type T, computed at compile time via GEP trick.
struct EAlignOf {
    TypeRef elem_type = nullptr;
};

// Generic-fn reference at expression position: `IDENT::<T1, T2, ...>` (no call).
// Carries the pre-mangle base name + type-args (which may contain TypeVars in
// generic-context uses). Mono's subst_expr substitutes the TypeVars under the
// current SubstMap, mangles the symbol via mangle(name, subst_args), enqueues
// the instantiation, and rewrites this node into a plain EVarRef whose name
// is the mangled symbol and whose type is FnPtr. Never reaches mlir-gen.
struct EGenericRef {
    std::string          name;       // pre-mangle base
    std::vector<TypeRef> type_args;  // may contain TypeVars at template-time
};

// Raw-pointer arithmetic intrinsic methods:
//   p.byte_add(n)         — byte_add: offset n bytes, result same pointer type
//   p.byte_sub(n)         — byte_sub: offset -n bytes
//   p.add(n) / p.sub(n)   — scale n by sizeof(pointee), then byte offset
//   p.byte_offset_from(q) — (p - q) in bytes, result i64
//   p.offset_from(q)      — (p - q) / sizeof(pointee), result i64
struct EPtrArith {
    enum Op { ByteAdd, ByteSub, Add, Sub };
    Op       op;
    LExprPtr ptr = {};
    LExprPtr offset = {};
};

struct EPtrDiff {
    bool     by_byte;   // true = byte distance, false = element distance
    LExprPtr lhs = {};
    LExprPtr rhs = {};
};

// type_code_of::<T>() — Writ wire-format type_code of T.  Deferred to mono
// so each instantiation of a generic function gets T's own type_code.
struct ETypeCodeOf {
    TypeRef elem_type = nullptr;
};

// Represents an inline block of statements returning a final value
struct EBlockExpr {
    LBlockPtr block = {};
    LExprPtr result = {}; // may be null if it evaluates to void
};


// reflect::<T>() — returns WritStatic view of T's TypeInfo rodata global.
struct EReflectOf { TypeRef type; };

// ── Expression node ───────────────────────────────────────────────────────

// ── Statement node payloads ───────────────────────────────────────────────

struct SLet {
    std::string      name;
    TypeRef type;         // concrete type (annotations resolved; IntLit → i32)
    bool             is_mut;
    // Stage D: scratchpad value as a mirror view (set from an ExprRef, or via the
    // transient LExpr*→ExprRef bridge from a builder()-returned LExprPtr). Only
    // ever read in make_stmt_emit → lir_mirror_emit_let(ExprRef).
    lir_view::ExprRef value;
    // #121-A — compiler-synthesised drop glue (see stmt_keys::COMPILER_GLUE).
    bool             compiler_glue = false;
    // The scrutinee temp of a destructuring `let` (see stmt_keys::DESTRUCTURE_TMP).
    bool             destructure_tmp = false;
    // The written annotation names a lifetime (see stmt_keys::ANNOT_LIFETIME).
    bool             annot_lifetime = false;
    // An exit's value bound ahead of the scope's drops (see stmt_keys::EXIT_VALUE).
    bool             exit_value = false;
};

struct SAssign    { std::string name; lir_view::ExprRef value; };

struct SReturn    { lir_view::ExprRef value; };   // value is null for void return

// else_: null → no else; block with single SIf → else-if chain
struct SIf {
    lir_view::ExprRef                  cond;
    LBlockPtr                 then_ = {};
    std::optional<LBlockPtr>  else_;
};

struct SLoop {
    LBlockPtr        body = {};
    TypeRef result_type = nullptr;  // non-null when loop yields a value
    std::string      break_slot;             // alloca name for the break value (non-empty ↔ result_type != null)
    std::string      label;                  // optional loop label, empty = unlabeled
};
struct SBreak     { lir_view::ExprRef value; std::string label; };  // label: target loop label (may be empty)
struct SContinue  { std::string label; };                   // label: target loop label (may be empty)
// Scoping block statement. `transparent` = sema-synthesized wrapper whose
// bindings LEAK into the enclosing scope (see stmt_keys::TRANSPARENT). A block
// the USER wrote is never transparent.
struct SBlock     { LBlockPtr body = {}; bool transparent = false; };

struct SFieldWrite {
    std::string receiver;
    std::string field;
    lir_view::ExprRef    value;
};

struct SIndexWrite {
    std::string arr;
    lir_view::ExprRef    index;
    lir_view::ExprRef    value;
};

// a.field[index] = value — field index write (e.g. self.ptr[i] = val)
struct SFieldIndexWrite {
    std::string receiver;   // struct/class variable
    std::string field;      // pointer-typed field name
    lir_view::ExprRef    index;
    lir_view::ExprRef    value;
};

// (*ptr_var).field = value  — field write through a named pointer variable
struct SDerefFieldWrite {
    std::string receiver;    // variable name (holds *mut ClassName)
    std::string type_name;   // class or struct name of the pointee
    std::string field;
    lir_view::ExprRef    value;
};

// a.b.c.…z = value  — chained field write (2+ levels deep, N-ary).
// Path order: receiver → mid_field → extras[0] → extras[1] → … → field.
// `extras` is empty for the legacy depth-2 form (a.b.c).
// Emitted as a chain of GEPs (auto-deref'ing pointer fields) terminating in a store.
struct SChainFieldWrite {
    std::string              receiver;    // outer variable name
    std::string              mid_field;   // first intermediate field
    std::vector<std::string> extras;      // additional intermediates between mid_field and field
    std::string              field;       // final field name (write target)
    lir_view::ExprRef                 value;
};

struct SExprStmt  { lir_view::ExprRef expr; };

// *ptr = value;  — write through a raw pointer
struct SDerefWrite { lir_view::ExprRef ptr; lir_view::ExprRef value; };

// var.N = value;  — tuple field write (N is a small integer index)
struct STupleWrite {
    std::string      receiver;      // local variable holding the tuple
    uint32_t         index;         // field index (0, 1, ...)
    lir_view::ExprRef         value;
    TypeRef recv_type = nullptr;  // LogosType of the tuple variable
};

// for item in array { body } — iterates over a fixed-size array

// let-else: let Pat = expr else { block (must diverge) };
// After this statement, the pattern's bindings are in scope.
struct SLetElse {
    Pattern               pat;        // the irrefutable-or-test pattern
    lir_view::ExprRef              scrut;      // scrutinee expression
    LBlockPtr             else_block = {}; // must-diverge block
};

// Auto-generated drop call: Type__drop(var) at scope exit
struct SDrop {
    std::string      var_name;
    std::string      drop_fn;          // user's explicit drop (may be empty)
    TypeRef type;
    bool             drop_fields = false;  // auto-drop droppable fields after drop_fn
    std::vector<std::string> moved_fields; // field names of `var_name` consumed by move; auto-drop must skip them
};

// ── Block ─────────────────────────────────────────────────────────────────
//
// Stage D: the husk `struct LBlock` is gone — block handles are eager-emitted
// mirror VIEWS (lir_view::BlockRef). Build a block at its completion point via
// lir_mirror_block(prog, vector<StmtRef>).

// ── Top-level declarations ────────────────────────────────────────────────

struct LParam {
    std::string      name;
    TypeRef type;
    bool             is_variadic = false;  // variadic pack parameter
    uint32_t         slot = 0xFFFFFFFFu;   // Phase-1: dense var slot (sema-assigned)
    TypeRef          decl_type;            // declared type before mono substitution (sparse)
    int              capture_mode = -1;    // ADR 0029 S3.1: a closure body's capture (0/1/2), else -1
    int              capture_repr = -1;    // ADR 0029 S3.2: what its env field holds (0/1/2), else -1
    bool             is_env = false;       // ADR 0029 S3.2 R3: a closure body's env parameter
};

// EClosure — defined after LParam and LBlock (both needed).
struct EClosure {
    std::string                     closure_id;
    std::vector<LParam>             params;
    TypeRef                ret_type = nullptr;
    lir_view::BlockRef              body;
    bool                            is_move = false;
    bool                            ret_tied = false;   // CL_RET_TIED
    uint8_t                         ret_tied_mask = 0;  // CL_RET_TIED_MASK: which params (bit i); 0 = all
    bool                            once_bound = false; // CL_ONCE_BOUND
    std::vector<std::string>        captures;
    std::vector<TypeRef>   capture_types;
    // C5-cl-08: per-capture flag — set when the closure body mutates the
    // captured outer variable (Assign / CompoundAssign / DerefWrite of an
    // address-of-capture). True entries are stored in the env struct as a
    // raw pointer to the outer alloca instead of a value copy, so mutations
    // round-trip back. Size matches `captures` once sema finishes the scan.
    std::vector<bool>               mut_captures;
    // RFC-2229 phase-1: the FIELD PATH that the closure body actually reads
    // (parallel to `captures`/`mut_captures`; one entry per capture). Examples:
    // `||p.x`     → captures=["p"], capture_paths=["p.x"];
    // `||p`       → captures=["p"], capture_paths=["p"];
    // `||p.x.y`   → captures=["p"], capture_paths=["p.x.y"].
    // Each captured place is its own entry (ADR 0053 R6b: rustc's min-captures,
    // no lowest-common-ancestor widening): the closure's field holds that place,
    // and borrow-check registers the borrow or move on it (RFC-2229 disjoint
    // siblings: `&mut p.y` beside a live `||p.x` is allowed).
    std::vector<std::string>        capture_paths;
    // RFC-2229 phase-2 (move-precision): for a narrow capture path (e.g. "p.x"),
    // the TYPE of the path itself (the field) — distinct from capture_types[i]
    // which is the ROOT type. When set, the closure's field for this capture is
    // the place's type, built from the place itself (move only `p.x`, leave
    // `p.y` intact), and the body reads it as that place (ADR 0053 R6b).
    // nullptr (default) = whole-root capture. Parallel to `captures`.
    std::vector<TypeRef>            capture_field_types;
    // ADR 0028: per-capture MODE (0 ImmBorrow, 1 MutBorrow, 2 ByValue) and the
    // bit saying the recorded path is an LCA widening. Parallel to `captures`.
    std::vector<uint8_t>            capture_modes;
    std::vector<uint8_t>            capture_widened;
    // ADR 0029 S3.2: per-capture env field representation (CAPTURE_FIELD_REPRS).
    std::vector<uint8_t>            capture_field_reprs;
    std::vector<uint8_t>            capture_binding_stored;   // CAPTURE_BINDING_STORED
    std::vector<lir_view::ExprRef>  capture_sources;          // CAPTURE_SOURCES (R0)
    // Per-parameter binding slot, parallel to `params` (CL_PARAM_SLOTS).
    std::vector<uint32_t>           param_slots;
    // When true: non-capturing closure coerced to fn ptr; emitted without env_ptr.
    bool                            as_fn_ptr = false;
    // The literal is `FnOnce` (its body moves a capture out) and, per capture,
    // whether the BODY moves it out. An FnOnce closure's call is Rust's
    // `call_once(self)`: the body drops the fields it did not move out
    // (mlir-gen's once-epilogue), so the consuming call drops nothing.
    bool                            fn_once = false;
    std::vector<uint8_t>            capture_body_moved;
};


struct LField {
    std::string      name;
    TypeRef type;
    bool             is_variadic = false;
    std::string      doc;     // Phase A.2: outer `///` doc-comment
    // ADR 0054 D2 visibility (ADR 0059 R1a reads it): restricted to `vis_scope`
    // ("" = the module root, `pub(crate)`) unless public.
    bool             vis_restricted = false;
    std::string      vis_scope;
};

// User annotation (Java-like). Values are literal-only (variant a of the plan):
// string, int, float, bool, enum variant, or homogeneous-literal array.
struct LAnnotationValue {
    enum class Kind { Int, Float, Bool, Str, Enum, Array };
    Kind                          kind = Kind::Int;
    int64_t                       i = 0;                 // Int, Bool (0/1)
    double                        f = 0.0;               // Float
    std::string                   s;                     // Str, Enum.enum_name, Enum.variant concat
    std::string                   enum_name;             // Enum
    std::string                   enum_variant;          // Enum
    std::vector<LAnnotationValue> arr;                   // Array
};

struct LAnnotationInstance {
    std::string                                  ann_name;     // annotation datatype name (e.g. "Deprecated")
    std::string                                  ann_pkg;      // package that declared it
    // Resolved fully-qualified name (pkg::Name); used for equality in has_annotation.
    std::string                                  ann_fqn;
    // Ordered list of (field_name, value) pairs as specified at the use site.
    // Positional args get resolved to field names during sema.
    std::vector<std::pair<std::string, LAnnotationValue>> kv;
};

// Stage E: `struct LStructDef` + `struct StructDraft` are DELETED. Structs live
// ONLY as Writ decl mirror nodes (lir_schema::decl::Code::Struct +
// field/annotation sub-maps), read via lir_view::StructView (the stored handle
// in LProgram::structs). The METHODS array is mutated in place
// (lir_mirror_struct_append_method) for the sema/mono passes that collect
// methods after the struct is stored. sema (lower_struct_def / lower_spec_struct)
// and mono (clone_struct_def) DIRECT-BUILD the mirror via DeclBuilder (no Draft)
// and return a builder/View the caller finalizes and pushes — same pattern as
// lower_enum_def / clone_enum_def.


// Stage E: structs LEnumDef / LVariant + EnumDraft / EnumVariantDraft /
// EnumTParamDraft DELETED — enums live ONLY as Writ mirror nodes
// (lir_schema::decl::Code::Enum + variant/typeparam sub-maps), read via
// lir_view::EnumView / EnumVariantView / EnumTParamView. lower_enum_def and
// Mono::clone_enum_def DIRECT-BUILD the mirror via DeclBuilder (no Draft) and
// return an EnumView; the caller just pushes it.

// ── Trait definition ──────────────────────────────────────────────────────
//
// Stage E: structs LTraitDef / LAssocTypeDef / LTraitMethodSig DELETED — traits
// live ONLY as Writ mirror nodes (lir_schema::decl::Code::Trait), built
// directly via DeclBuilder in lower_trait_def and read via lir_view::TraitView
// (with AssocTypeDefView / TraitMethodSigView sub-views). No C++ mirror struct.

// Stage E: struct LImplBlock DELETED — impl blocks live ONLY as Writ mirror
// nodes (lir_schema::decl::Code::Impl), built directly via DeclBuilder in
// lower_impl_block and read via lir_view::ImplView (with AssocEntryView /
// ExtraEqView sub-views). Only the live (read-post-store) fields are mirrored;
// the dead ones (is_unsafe, methods, doc, trait_lifetime_args) are gone.

// Stage E: struct LConst + ConstDraft deleted — consts/statics live ONLY as
// Writ mirror nodes (lir_schema::decl::Code::Const), read via lir_view::
// ConstView. lower_const_def DIRECT-BUILDS the mirror via DeclBuilder (no Draft)
// and returns the open builder + the value ExprRef; the push site adds VALUE/
// DOC/static-path flags and stores a ConstView.

// Stage E: struct LTypeAlias deleted — type aliases live ONLY as Writ mirror
// nodes (lir_schema::decl::Code::TypeAlias), read via lir_view::TypeAliasView.

// ── Program ───────────────────────────────────────────────────────────────
//
// Owns all LogosType* objects via type_pool.  All other pointers in this
// program graph point into type_pool or into the string arena — do not
// outlive LProgram.

// LInstAnnotation / LDispatchEntry: Stage E — migrated to Writ mirrors. See
// lir_view::InstAnnotView / DispatchEntryView (built via DeclBuilder). The C++
// structs are gone.

} // namespace logos::compiler::lir
namespace logos::compiler { struct LirMirrorTable; }
namespace logos::compiler::lir {

struct LProgram {
    SemaResult             diags;

    TypePool               type_pool;  // owns all LogosType*

    // Module system: package dotted-name → owning-module id (the mangle key).
    // Populated by sema during collection; read by mono so method-symbol
    // synthesis sites can module-qualify a callee built from a type's package
    // (`<module_id>.<pkg>.<Struct>__<method>`), matching function_symbol_name's
    // definition mangle. A package absent here (or mapped to "") is in the
    // global module → no module qualification (byte-identical legacy mangle).
    lir_view::ObjectMapRef pkg_module_ids;  // Stage E: heap-free working-state map
    // ADR 0030 L0: lang name → "pkg::Name" of the item `#[lang = "…"]` binds.
    // Filled by sema after collection; every later phase installs it
    // (LangItemsScope) and asks type_is_lang_item.
    lir_view::ObjectMapRef lang_items;


    // LOCAL TYPE INFERENCE (sema → mono, in-process): per function NAME, the
    // solutions of the inference variables (`?iN`) its body minted where a
    // generic call left a type argument unbound (`let v = Vec::new();`) and a
    // later use fixed it (`v.push(4u8)`). mono substitutes them like any type
    // argument when it clones the function, which rewrites every node's type.
    std::unordered_map<std::string, std::vector<std::pair<std::string, TypeRef>>> infer_substs;
    // ADR 0041 D4: opaque type key -> (the defining fn's type parameters, the hidden type over them).
    std::unordered_map<std::string, std::pair<std::vector<std::string>, TypeRef>> opaque_hidden;
    // ADR 0041 D6: a trait method's opaque key -> each impl's Self pattern and the impl
    // method's opaque key (its params: the impl's, then the method's).
    struct OpaqueImpl { TypeRef self; std::string impl_key; uint32_t impl_params = 0; uint32_t trait_params = 0; };
    std::unordered_map<std::string, std::vector<OpaqueImpl>> opaque_impls;

    // ADR 0030 S9 row 8 (mono → mlir, in-process): the vtable of every
    // (trait, Self) a dyn coercion names, by vtable_key: the function each
    // slot of the trait's vtable order calls (L-IR names; "" = no impl item
    // answers). mono fills it from the impl C-OBL selects; mlir lays it out.
    std::unordered_map<std::string, std::vector<std::string>> vtables;
    // ADR 0030 S9b row 3 (mono → mlir, in-process): every emitted struct's
    // destructor — the `Drop` lang item's `drop` mono selects by identity —
    // keyed `pkg \x1f emitted-name`; "" = no `Drop` impl.
    std::unordered_map<std::string, std::string> drop_symbols;
    // The same for every emitted `#[self_describing]` struct: the
    // `SelfDescribing` lang item's `dst_len` mono selects; "" = no impl.
    std::unordered_map<std::string, std::string> dst_len_symbols;

    // ADR 0007 slice 1c: pools for WritVal / EClosure. Append-only,
    // lifetime = LProgram. shared_ptr so multiple LPrograms can share the SAME
    // underlying deque (SemaCache holds a ref so cached raw handles survive past
    // mono's out_ destruction); deque never moves elements, so handles never
    // dangle. Mono moves these from in_ to out_ to keep raw handles valid.
    // (LBlock pool deleted in Stage D — blocks are eager-emitted mirror views.)
    std::shared_ptr<std::deque<WritVal>>  writ_val_pool_;
    std::shared_ptr<std::deque<EClosure>>   closure_pool_;

    // Phase 3b: Writ mirror back-references. Populated by lir_mirror_emit.
    // Held by unique_ptr to keep lir.hpp free of <unordered_map> for the
    // millions of TUs that include it just for the variant tree.
    std::unique_ptr<::logos::compiler::LirMirrorTable> mirror_table;

    std::vector<lir_view::StructView>      structs;
    std::vector<lir_view::StructView>      struct_specializations;  // struct specs (consumed by mono)
    std::vector<lir_view::EnumView> enums;               // Stage E: decl mirrors
    std::vector<LFunctionPtr>    functions;        // free functions and extern fn
    std::vector<LFunctionPtr>    specializations;  // fn specialisations (consumed by mono)
    std::vector<lir_view::ConstView> consts;            // Stage E: decl mirrors
    std::vector<lir_view::TypeAliasView> type_aliases;  // Stage E: decl mirrors
    std::vector<lir_view::TraitView> traits;
    // Post-mono: the body-less `$traitdecl$` method signatures (TRAITDECL_OF),
    // carried beside `functions` for the borrow checker — generic over `Self`,
    // they are no function codegen emits. Pre-mono they are in `functions`.
    std::vector<LFunctionPtr>    trait_decls;
    // Post-mono: the METHOD TEMPLATES of generic structs (their impl target
    // pattern free). The borrow checker reads a call's signature from one when
    // mono left the call's instance to codegen.
    std::vector<LFunctionPtr>    method_templates;
    // ADR 0029 S3.1: one function per closure literal (decl CLOSURE_OF), its
    // body the literal's block. Not in `functions`: a closure body is reached
    // through its literal, which is where codegen emits it and where the
    // borrow checker checks it with its parent.
    std::vector<LFunctionPtr>    closure_bodies;
    std::vector<lir_view::ImplView> impls;
    std::vector<lir_view::InstAnnotView> inst_annotations; // explicit instantiation declarations (Stage E: decl mirrors)
    std::vector<lir_view::DispatchEntryView> dispatch_entries; // tag-dispatch table entries (Stage E: decl mirrors)

    // Phase A.3: inner doc-comments (`//!`) collected from all source modules.
    // Each entry: { source_file, joined_doc_text }. Append-only; downstream
    // rustdoc-style tooling consumes this directly. (Stage E: decl mirrors)
    std::vector<lir_view::ModuleInnerDocView> module_inner_docs;

    // Phase 7 slice 12: trigger-name → handler-fn-name. Hook fns annotated
    // `#[metaprog_handler("trigger")]` register here; user items carrying
    // `#[trigger]` cause the handler to fire once per item with the item's
    // node pointer as argument. Vector (not map) so duplicate-trigger
    // collisions surface as sema errors with deterministic ordering.
    // (Stage E: decl mirrors — see lir_view::MetaprogHandlerView.)
    std::vector<lir_view::MetaprogHandlerView> metaprog_handlers;

    // Phase 7 slice 12: per-iter list of (ast_idx, item_offset, trigger_name)
    // for top-level items in the user sources whose annotations match a
    // registered handler trigger. The driver computes the absolute target
    // pointer at invoke time as `asts[ast_idx].holder()->base() + offset`
    // (offsets are stable; base may move on arena growth between iters).
    // (Stage E: decl mirrors — see lir_view::MetaprogTargetView.)
    std::vector<lir_view::MetaprogTargetView> metaprog_targets;
    // #723: (trait identity, type name) for every target of a handler that
    // declares the trait it implements (`#[metaprog_handler("derive_eq",
    // "logos.lang.cmp::Eq")]`) — the impl is being synthesized this round, so
    // a capability query must not read its absence. Host-side, not mirrored.
    std::vector<std::pair<std::string, std::string>> pending_trait_facts;

    // wstatic-as-const-generic: registry of WritStatic literals encountered
    // at type-arg position (`Foo::<@{...}>`), keyed by content-hash. Sema
    // populates at LIT_WSTATIC resolution time; mono looks up by the
    // WStaticLit's const_val (the same hash) to materialise the literal in
    // place of `__const_param:CFG` references inside generic bodies.
    // ExprRef = mirror view into type_pool arena; lifetimes match LProgram.
    // Stage E: heap-free ObjectMap (uint64 hash stringified as key → set_ref(expr)).
    lir_view::ObjectMapRef wstatic_registry_;

    // M.1: per-site record of `metacall <call_expr>` occurrences in the user
    // entry-file AST. Sema synthesises a no-arg thunk fn (`__metacall_thunk_<idx>`)
    // that wraps the literal-folded call; the driver looks up the thunk in the
    // metaprog JIT, invokes it, and splices the resulting literal back into the
    // AST node at `expr_offset` (overwriting CODE+VALUE in place via TOM::put).
    // (Stage E: decl mirrors — see lir_view::MetacallSiteView. The per-site
    // return-type discriminator RetTag was hoisted to namespace scope as
    // MetacallRetTag — see above.)
    std::vector<lir_view::MetacallSiteView> metacall_sites;

    // Sema could not finish something this pass because what it needs has not
    // been produced yet, and the producer runs LATER in the same fixpoint. The
    // dispatch driver must re-run a FULL sema next iteration (delta-sema skips
    // the deferring module, so the site would otherwise stay pending forever
    // and its consumers see "call to undefined function").
    //
    // This was one bool for every such reason, which meant the driver could
    // neither pick the producer that would close a demand nor say, when the
    // fixpoint stopped moving, what it never got. A deferral now says WHAT it
    // waits for and WHO owes it: an unsatisfied one is a diagnostic instead of
    // a silence followed by a cascade.
    struct Pending {
        std::string kind;   // producer tag, for grouping ("container-family", …)
        std::string what;   // the thing awaited, as a phrase
        std::string who;    // who was expected to produce it
        std::string where;  // the demanding site's context ("deem 'q'")
        std::string file; int line = 0;
    };
    std::vector<Pending> pending;
    bool has_pending() const { return !pending.empty(); }

    // (ADR 0020 wave-0's `pending_container_srcs` generic-container harvest
    // was RETIRED in ADR 0021 Phase 4b — superseded by the demand channel
    // below.)

    // ADR 0021 §3: metaclass factory demands. MONO fills one per factory-
    // backed marker instantiation (`CtrClass<CFG>`); SEMA (Phase 4a)
    // fills one per DEFERRED diagnostic against a factory-backed marker (an
    // unmet `C: CtrFamily` bound / an unresolved `C::Handle` projection at a
    // create_ctr-style use — the impl is generated by the drain, so the
    // round-0 error is suppressed and re-checked post-drain). Keyed by the
    // CFG document's raw content hash (mangled spellings diverge — hs_ vs
    // @hs_ — so the key is the u64 itself). The driver drains after the
    // terminal mono pass: invoke the metaclass factory with the CFG doc,
    // splice the emitted family, re-dispatch, re-run mono. Demand-driven from
    // mono (vs the retired sema-side generic-container harvest).
    struct FactoryDemand {
        std::string base;     // marker base name ("CtrClass")
        std::string pkg;      // marker's package
        uint64_t    cfg_hash; // WStaticLit content hash of type_args[0]
        std::string cname;    // qualified concrete name (diagnostics)
        // Phase 4a: true when sema deferred a diagnostic against this demand.
        // The factory MUST close it — a required demand still present after
        // the drain (sema re-deferred in the post-drain round) or with no
        // runnable factory is a hard error; a purely structural marker
        // instantiation is not.
        bool        required = false;
    };
    std::vector<FactoryDemand> factory_demands;

    // A `deem` whose source parameter binds a container CLASS rather than a
    // type — `pub deem q<K, V: Number>(map: Map<K, V>)`. `Map` is an instance
    // of the container metaclass, NOT a type: its handle type is generated,
    // hash-named, and downstream of the very declaration the query describes.
    // Such a deem is therefore not a function to emit here but a PLAN to
    // record: the bindings are generated where the class meets its type args,
    // beside the family itself, by Deem and Canon together (Canon already
    // publishes what a class can do — can_scan / can_seek(col) / col modes —
    // as relations; the plan is the join of those with the query's demands).
    struct DeemPlan {
        std::string name;        // query name (an unemitted fn's name)
        std::string package;     // declaring package
        std::string class_name;  // the container class the source binds
        std::string class_args;  // its type args as written ("K, V"; "" = none)
        std::string param_name;  // the source parameter's name
        std::string tparams;     // the item's own type-param list, verbatim
        std::vector<std::pair<std::string, std::string>> params;  // (name, type src), in order
        std::string query_text;  // the raw query body
        std::string class_path;  // the class declaration's path, `pkg::Name`:
                                 // its column types are handles (ADR 0060 R3)
        bool        is_pub = false;
        std::string file; int line = 0;   // the site, for diagnostics
    };
    std::vector<DeemPlan> deem_plans;

    // Which CLASS a config hash came from. The config document is
    // deliberately name-free (structurally identical declarations are ONE
    // family — twin dedup), so a family cannot be traced back to a class
    // through its config. `typeof(<container decl>)` knows both ends and
    // records the association here, which is what lets a plan over a class
    // find the families that class was instantiated into.
    struct CfgClass {
        std::string name;     // the container declaration's name
        std::string package;  // its declaring package
        std::string args;     // the concrete type args, as type_str ("u64, u64")
    };
    std::unordered_map<uint64_t, CfgClass> cfg_classes;

    // Where a plan MET its family. A container class is instantiated inside a
    // function body, and the call to the plan is right there beside it — so
    // the call site is where both halves are in hand: the plan by name, the
    // family as the argument's type. The driver instantiates from this.
    struct DeemPlanInst {
        std::string name;     // plan name
        std::string package;  // the plan's declaring package
        std::string family;   // the argument's struct name (`Hs<hex>`)
    };
    std::vector<DeemPlanInst> deem_plan_insts;
    // A plan was recorded this pass. Not a PENDING — a plan nobody calls
    // demands nothing — but the driver still re-runs a full sema, since the
    // instantiation it may owe is discovered in a body.
    bool deferred_plan_work = false;

    // ADR 0021 §3 / ADR 0030 R0 M6: WritStatic docs as AST, keyed by the same
    // content hash as wstatic_registry_. Each value is a compacted Writ doc whose
    // root is LIT_WSTATIC over the CANONICAL copy of the literal (type slots
    // resolved, see SemaChecker::wstatic_cfg_doc_). Sema fills at
    // resolve_wstatic_value; the factory reads it via logos_wstatic_cfg.
    std::unordered_map<uint64_t, std::string> wstatic_cfgs;

    // Function-style macro arg blobs (slice 1.3b of fn-macros).
    //
    // Keyed by site_id (== index into metacall_sites). Each entry is a
    // vector of per-arg blobs; each blob has the same `[u64 size][bytes]`
    // ABI as WritStatic so the JIT thunk can construct ExprBlob from
    // the bare pointer returned by the `logos_macro_arg` host shim.
    //
    // Populated by sema's `lower_fn_macro_call`; consumed by the driver
    // (main.cpp) immediately before each macro thunk is invoked: the
    // driver swaps the active map into a process-global registry that
    // `logos_macro_arg` reads, then clears the registry after invoke.
    //
    // Non-fn-macro sites keep their slot empty.
    // Stage E: heap-free — ObjectMap<to_string(site_id)> → ObjectArray of
    // [u64 size][bytes] Varchars. Built via lir_mirror_macro_arg_put; the
    // logos_macro_arg C shim reads via lir_mirror_macro_arg_get.
    lir_view::ObjectMapRef macro_arg_blobs;

    // Symbol names present in binary archives on the search path.
    // mlir_gen skips functions whose mangled name is in this set (they're
    // already compiled and will be found by the linker in the .a).
    SharedStrSet binary_symbols;
    // rustc `share_generics()`: true below the Speed objective (-O0). False: a generic
    // instance an archive defines is still cloned with its body and emitted
    // available_externally, as rustc instantiates it locally (ADR 0050 D9).
    bool share_generics = true;

    // Deferred-emission poison guard (transient, mono → mlir_gen): link names
    // of fns whose bodies reference types that are still UNRESOLVED (typically
    // a struct a metaprog derive emits later — dispatch iter 0). mlir_gen
    // defines each as a TRAP body: never called in that iter's JIT, loud if it
    // ever is, and — unlike a declaration — it can't be satisfied by a STALE
    // same-named symbol from a prior build's archive on the JIT search path.
    std::set<std::string> poisoned_fns;
    // A metaprog round's deferred "call to undefined function" diagnostics per
    // function (sema defers them: a later round may emit the callee). Sema keys
    // them by decl, the driver by link name (mono carries that map). mlir_gen
    // reports those of every body the round's JIT closure reaches: it runs this
    // round, so no later round can supply its callee.
    std::unordered_map<const uint8_t*, std::vector<Diag>> metaprog_deferred_by_decl;
    std::unordered_map<std::string, std::vector<Diag>> metaprog_deferred_diags;

    // ADR 0064 I3: the description of the program's `export I<A..>;`
    // instantiations, closed over every interface a `Ref<dyn J<..>>` in them
    // names, in the order sema reached them; every type concrete (D5). Read by
    // `logosc --emit-idl` before mono_pass (mono does not carry it).
    struct IdlMethod {
        std::string name;
        std::vector<std::pair<std::string, TypeRef>> params;          // after the receiver, the channels aside
        std::vector<std::pair<std::string, TypeRef>> inputs, outputs; // the channels `In<T>`/`Out<T>`: their T
        TypeRef ret = nullptr;                                        // unit when written without
        TypeRef command = nullptr;                                    // the command schema at the instance
        uint64_t command_code = 0;                                    // its wire code
        std::vector<std::pair<std::string, TypeRef>> command_fields;  // its fields' types at the instance
    };
    struct IdlInterface {
        std::string pkg, name;
        std::vector<TypeRef> args;
        std::vector<IdlMethod> methods;                               // in declaration order
    };
    std::vector<IdlInterface> idl_described;
    // A program object with no Logos entry (Rust `#![no_main]`): it owns its
    // statics and their initialization like an executable, though no `main`
    // calls the initializer (an ELF constructor does), unlike a library build
    // (`--emit-module`), whose statics the executable linking it owns.
    bool no_main = false;
    // ADR 0064 I4: every schema a command's field, a result or a channel names
    // (nested, through type arguments and fields), commands aside: its type at
    // the instance, the code it writes, its fields' types at the instance.
    struct IdlSchema {
        TypeRef type = nullptr;
        uint64_t code = 0;
        std::vector<std::pair<std::string, TypeRef>> fields;
    };
    std::vector<IdlSchema> idl_schemas;
    // ADR 0030 S8 row 6: trait items mono found no impl for (a `T::m(..)` at a
    // concrete Self). Left here — not reported — when the driver will run
    // another mono round (MonoOpts::defer_trait_item_misses); the driver reports
    // them when the round is the last.
    std::vector<std::string> trait_item_misses;

    bool ok()                         const noexcept { return diags.ok(); }
    void print_diags(std::FILE* fp = stderr) const noexcept { diags.print(fp); }

    LProgram();
    ~LProgram();
    LProgram(LProgram&&) noexcept;
    LProgram& operator=(LProgram&&) noexcept;
    LProgram(const LProgram&)            = delete;
    LProgram& operator=(const LProgram&) = delete;
};

// Slice 1c allocators (LBlock allocator deleted in Stage D).
template <class... Args>
inline WritVal* alloc_writ_val(LProgram& prog, Args&&... args) {
    if (!prog.writ_val_pool_) prog.writ_val_pool_ = std::make_shared<std::deque<WritVal>>();
    prog.writ_val_pool_->emplace_back(std::forward<Args>(args)...);
    return &prog.writ_val_pool_->back();
}
template <class... Args>
inline EClosure* alloc_closure(LProgram& prog, Args&&... args) {
    if (!prog.closure_pool_) prog.closure_pool_ = std::make_shared<std::deque<EClosure>>();
    prog.closure_pool_->emplace_back(std::forward<Args>(args)...);
    return &prog.closure_pool_->back();
}

} // namespace logos::compiler::lir

namespace logos::compiler {

// Strip `function_symbol_name` mangling layers
// (`pkg$base__f__sig` / `pkg$base__g__sig`) and return the bare base
// name. Used at sites that compare an AST-captured string (always
// bare, e.g. metaprog hook trigger) against an FunctionDraft `name` (may
// be mangled by the time mono / final-strip / dispatch runs).
//
// Pkg prefix vs struct-generic `$G\d+`: strip the first `$` unless it
// introduces the generic marker (`$G` followed by a digit). The pkg
// form is `<pkgname>$<base>` (pkgname may be `main` or a dotted path);
// the struct-generic form is `<Type>$G<n>$<arg1>$...` and must stay
// intact on method symbols (`Foo$G1$i32__get`).
inline std::string_view bare_fn_name(std::string_view nm) noexcept {
    if (auto p = nm.find("__f__"); p != std::string_view::npos) nm = nm.substr(0, p);
    else if (auto p = nm.find("__g__"); p != std::string_view::npos) nm = nm.substr(0, p);
    // Strip free-fn pkg prefix (`pkg$base`, pkg may have inner dots like
    // `logos.lang.cmp$error`). Guards:
    //   - `$Gn` generic-args marker (`Vec$G1$i64`) — not a pkg separator.
    //   - a `$` at position 0, OR immediately preceded by `.` (`fp.$fnptr$2`):
    //     that `$` STARTS a method's type name (`$fnptr$N`/`$tuple$N`/`$slice$…`)
    //     after the method-pkg dot — NOT a free-fn pkg-base separator. Without
    //     this guard the strip ate the leading `$` (G149-6 bug).
    if (auto d = nm.find('$'); d != std::string_view::npos && d > 0 && nm[d - 1] != '.') {
        bool is_generic_marker = (d + 2 < nm.size()
                                  && nm[d + 1] == 'G'
                                  && nm[d + 2] >= '0' && nm[d + 2] <= '9');
        if (!is_generic_marker) nm = nm.substr(d + 1);
    }
    // Strip method pkg prefix (`pkg.Concrete__method`). Pkg may have inner
    // dots; split at LAST dot. The bare side starts with the type name and
    // contains no dots.
    if (auto d = nm.rfind('.'); d != std::string_view::npos)
        nm = nm.substr(d + 1);
    return nm;
}

// Test whether `src` begins with / equals the concatenation of `parts...`
// WITHOUT materialising the concatenated string. Replaces the
// `src.rfind(a + b, 0) == 0` / `src == a + b` idioms, each of which
// heap-allocates `a + b` on every call — hot in the mono/codegen name scans
// that compare a candidate symbol against `<base> + "__" + <sig>` shaped keys.
// Each part may be string_view / std::string / const char*.
template <typename... Parts>
inline bool starts_with_parts(std::string_view src, Parts&&... parts) noexcept {
    std::string_view ps[] = { std::string_view(parts)... };
    std::size_t off = 0;
    for (std::string_view part : ps) {
        if (part.size() > src.size() - off) return false;   // off ≤ src.size() invariant
        if (std::char_traits<char>::compare(src.data() + off, part.data(), part.size()) != 0)
            return false;
        off += part.size();
    }
    return true;
}

template <typename... Parts>
inline bool equals_parts(std::string_view src, Parts&&... parts) noexcept {
    std::string_view ps[] = { std::string_view(parts)... };
    std::size_t total = 0;
    for (std::string_view p : ps) total += p.size();
    if (total != src.size()) return false;
    return starts_with_parts(src, std::forward<Parts>(parts)...);
}

// ── Module-qualified package encoding (docs/module-system/mangling.md) ──────
// Qualified package = `[<module_id>..]<pkg>`. The `..` sentinel separates the
// module-id from the package; packages have no empty segments, so `..` is
// unambiguous. Absent module → no prefix (back-compat with the pre-module
// mangle). Pure; the caller resolves module_id from LProgram::pkg_module_ids.
inline std::string qualify_pkg(std::string_view module_id, std::string_view pkg) {
    if (module_id.empty()) return std::string(pkg);
    std::string r(module_id);
    r += "..";
    r += pkg;
    return r;
}

// Inverse: split a qualified package into {module_id, pkg}. No `..` → module
// empty (global module / package-less). Used by the single demangle path.
inline std::pair<std::string_view, std::string_view>
split_qualified_pkg(std::string_view qp) noexcept {
    if (auto p = qp.find(".."); p != std::string_view::npos)
        return { qp.substr(0, p), qp.substr(p + 2) };
    return { std::string_view{}, qp };
}

// ── Canonical symbol-name mechanism (docs/module-system/symbol-mangle-rewrite.md)
// The SINGLE source of truth for LINK-symbol encoding: where the module / pkg /
// base / signature boundaries sit, and the module-qualification policy. Every
// link-name builder routes through sym::mangle; nobody hand-assembles the string.
namespace sym {

// Structured link-symbol identity. `base` is the free-fn name OR the combined
// `Owner__method` for a method (is_method then true); `sig` is the already-
// mangled signature suffix (the part after `base__`).
struct Sym {
    std::string module_id;   // owning module; "" = global module
    std::string package;     // dotted package; "" = package-less
    std::string base;        // free-fn name | "Owner__method"
    std::string sig;         // mangled signature fragment (params)
    bool is_generic = false; // __g__ vs __f__
    bool is_method  = false; // base contains a `__` owner/method join
    bool is_extern  = false; // C ABI: no pkg/module qualification
};

// The canonical symbol of a function. ADR 0044 D6: a LINK symbol is `[<module>..]<pkg>$<item>` — `..` ends the
// module (a package segment is never empty), `$` ends the package (a package segment has none); a method's item
// starts with a second `$`. A free fn's name
// already IS its link symbol. A method's NAME is `<pkg>.<item>` (sema and mono key methods on it) and link_symbol
// below turns it into the link form at the emission boundary. extern → the bare C name (plus __f__/sig as today).
inline std::string mangle(const Sym& s) {
    bool with_pkg = !s.package.empty() && !s.is_extern;
    bool with_mod = !s.module_id.empty() && !s.is_extern && !s.is_method;
    std::string out;
    if (with_pkg || with_mod) {
        if (with_mod) { out = s.module_id; if (with_pkg) out += ".."; }
        if (with_pkg) out += s.package;
        out += s.is_method ? '.' : '$';
    }
    out += s.base;
    out += s.is_generic ? "__g__" : "__f__";
    out += s.sig;
    return out;
}

// The qualified LINK symbol for an already-lowered function/method (emission
// boundary). Free fns are module-qualified by function_symbol_name; METHODS are
// emitted bare (`<pkg>.<Owner>__<m>…`) and gain the `<module>..` prefix here.
// Method shape = name starts with `<pkg>.`; free fns use a `$` boundary (or
// already carry the module) → unchanged. THE SINGLE definition used by both
// mlir-gen (FuncOp names / is_binary_skip) AND the metaprog-dispatch emitted-set
// tracking, so the two can never desync. `Fn` is FunctionDraft (has .package/.name).
// ADR 0044 D6: the link symbol of the fn `name` of package `pkg` in module `mid` (empty: none). A method name
// `<pkg>.<Owner>__<m>` becomes `[<mid>..]<pkg>$$<Owner>__<m>`: the second `$` marks a method, so `impl a { fn b }`
// never meets a free fn spelled `a__b` (an identifier never starts with `$`). Any other name is already its symbol.
inline std::string link_symbol(std::string_view name, std::string_view pkg, std::string_view mid) {
    if (pkg.empty() || name.size() <= pkg.size() || name.compare(0, pkg.size(), pkg) != 0 ||
        name[pkg.size()] != '.')
        return std::string(name);
    std::string r;
    if (!mid.empty()) { r = mid; r += ".."; }
    r += pkg;
    r += "$$";
    // An owner keyed by its display (`*mut T`, `$slice$&str`): a byte outside [A-Za-z0-9_$.] is `$_XX` (hex).
    static constexpr char hex[] = "0123456789abcdef";
    for (unsigned char ch : name.substr(pkg.size() + 1)) {
        if (std::isalnum(ch) || ch == '_' || ch == '$' || ch == '.') { r += char(ch); continue; }
        r += "$_"; r += hex[ch >> 4]; r += hex[ch & 15];
    }
    return r;
}

// The link symbol of the non-extern fn `name` of package `pkg`; `mid_of(p)` is p's module id (empty: none).
// - A blanket-impl instance is named under its TYPE's package (`<tpkg>.<T>__m`), not the template's `pkg`: its
//   package is the longest dotted prefix of the name's head (before the first `$` / `__`) with a module.
// - A mangled name whose head has no package at all (`u8__to_string__g__T`, `Chars$M…__max`: an instance on a
//   primitive or a package-less owner) takes `pkg`, the package that defines the item.
template <class MidOf>
inline std::string link_symbol_by(std::string_view name, std::string_view pkg, const MidOf& mid_of) {
    std::string r = link_symbol(name, pkg, mid_of(pkg));
    if (r != name || pkg.empty() || name.find("..") != std::string_view::npos) return r;
    if (name.size() > pkg.size() && name.compare(0, pkg.size(), pkg) == 0 && name[pkg.size()] == '$') return r;
    std::string_view head = name.substr(0, std::min(name.find('$'), name.find("__")));
    if (head.empty()) return r;
    if (head.find('.') == std::string_view::npos) {
        if (name.find("__") == std::string_view::npos && name.find('$') == std::string_view::npos) return r;
        std::string_view mid = mid_of(pkg);
        std::string q;
        if (!mid.empty()) { q = mid; q += ".."; }
        q += pkg;
        q += '$';
        q += name;
        return q;
    }
    for (size_t dot = head.rfind('.'); dot != std::string_view::npos && dot > 0; dot = head.rfind('.', dot - 1)) {
        std::string_view cand = head.substr(0, dot);
        if (std::string_view mid = mid_of(cand); !mid.empty()) return link_symbol(name, cand, mid);
    }
    // No module anywhere: a method's owner (`<pkg>.<Owner>__m`, `<Owner>$M…` / `$G…`) has no dot of its own.
    const std::string_view tail = name.substr(head.size());
    if (tail.starts_with("__") || tail.starts_with("$M") || tail.starts_with("$G"))
        return link_symbol(name, head.substr(0, head.rfind('.')), {});
    return r;
}
inline std::string link_symbol_of(std::string_view name, std::string_view pkg,
                                  const lir_view::ObjectMapRef& pkg_module_ids) {
    return link_symbol_by(name, pkg, [&](std::string_view p) { return pkg_module_ids.get_str(p); });
}

// A metacall thunk: compile-time scaffolding the metaprog JIT calls; no object
// file carries one (its body names JIT-only host shims).
inline bool is_metacall_thunk(std::string_view name) { return name.starts_with("__metacall_thunk_"); }

// FunctionView: the emission boundary's one name → link symbol (mlir_gen, mono, emit_module, unit_graph).
inline std::string link_name(lir_view::FunctionView fn,
                             const lir_view::ObjectMapRef& pkg_module_ids) {
    if (fn.is_extern()) return std::string(fn.name());
    return link_symbol_of(fn.name(), std::string(fn.package()), pkg_module_ids);
}

} // namespace sym

} // namespace logos::compiler

// B.6 Stage 3.5 step 7e: variant `kind` fields removed from
// LExpr/LStmt/Pattern/WritVal. Schema codes (lir_schema::expr/stmt/pat) are
// the sole source of truth; payload lives in the Writ mirror.

#include <logos/compiler/lir_schema.hpp>

// ── Entry point ───────────────────────────────────────────────────────────

#include <logos/writ/compat.hpp>

namespace logos::compiler {

// Phase 7 slice 17: metaprog-compile mode. When `metaprog_mode` is true,
// sema_lower compiles handlers + non-entry-file (stdlib) bodies fully, but
// skips lowering the bodies of non-handler fns in the entry ast. Errors
// inside skipped bodies are dropped. Used to JIT-compile metaprog handlers
// even when surrounding user code references not-yet-emitted impls. The
// final, full sema pass runs with `metaprog_mode = false` after expansion
// has converged.
// M5: opaque pointer to the sema cache shared across multiple sema_lower
// invocations in one compile session (defined in sema.hpp).
class SemaCache;
class SemaResolver;

struct SemaOptions {
    bool metaprog_mode = false;
    // The -O level: at 1+ a small leaf body of an archive fn is lowered in the consumer
    // and emitted available_externally, as rustc's `cross_crate_inlinable` (ADR 0044 D7).
    int opt_level = 0;
    // `--test`: the program is a test harness build (its `#[test]` fns are run).
    bool test_harness = false;
    size_t entry_ast_idx = static_cast<size_t>(-1);
    // MC1.2: in metaprog_mode, the bodies of non-handler entry-file fns are
    // normally skipped. Names listed here are treated like handlers for the
    // skip decision — their bodies ARE lowered. Driver populates this on the
    // second pass with callees of item-position metacall sites.
    std::vector<std::string> metaprog_keep_fns;
    // Phase 2-4: configuration flags from `--cfg` CLI args. Each entry is
    // either `feature=name` (adds name to the feature set) or a bare
    // `flag` (placeholder for future use). Populated by main.cpp from
    // argv and propagated into SemaChecker.cfg_features_ during sema_lower.
    std::vector<std::string> cfg_flags;
    // M5: optional cache for binary-module AST processing — sema_lower
    // skips re-walking ASTs whose snapshot is already in the cache.
    // Owned by the caller; outlives all sema_lower invocations that
    // share it. nullptr → no caching (fresh sema each call).
    SemaCache* cache = nullptr;
    // M6.1: incremental sema across calls. delta_start_idx > 0 tells
    // SemaChecker to skip collect()+lower for asts[0..delta_start_idx);
    // their symbol-table entries and LIR contributions are expected to be
    // in the cache (which must also have metaprog_delta=true so user
    // content is preserved across calls — see SemaCache::set_metaprog_delta).
    // Used by run_metaprog_dispatch to avoid re-processing ASTs that were
    // already lowered in a prior iter of the dispatch loop.
    size_t delta_start_idx = 0;
    // Skeleton-skip gate: the set of symbol names already compiled into a
    // linked archive's .o (collected via `nm --defined-only` over the
    // search-path / dependency archives). A from_binary fn whose name is in
    // here has its body in that .o, so sema skips lowering it and the linker
    // resolves the symbol — the same membership test mlir_gen's is_binary_skip
    // uses, so sema-skip and codegen-forward-declare stay in lockstep. Generic
    // template names and non-generic methods of generic structs are NOT
    // concrete .o symbols, so they're absent here and keep local bodies
    // (lowered for consumer-side instantiation).
    SharedStrSet binary_symbols;

    // Three-layer split Phase 3.4: dotted package name to inject as an
    // implicit wildcard import for every NON-binary AST in this run that
    // does not carry `#![no_implicit_prelude]`. Empty means "no implicit
    // prelude" (legacy). Sourced from emit_module's manifest.prelude.
    // Files loaded from binary archives skip injection (their producer
    // already applied its own prelude when the archive was built).
    std::string implicit_prelude;

    // §3 module system: maps a module's canonical NAME (the human handle written
    // in `use pkg from <name>`) to its mangle ID. Built once from the loaded
    // modules' @module descriptors. Lets sema resolve a `from <name>` clause to
    // the id `find_func_candidates` filters by. Empty → no module is known by
    // name, so a `from` clause cannot resolve (sema errors at the use site).
    std::unordered_map<std::string, std::string> module_name_to_id;
    // Module id -> the prelude its archived files were resolved in (the
    // archive's `@prelude`). Files compiled in this run use implicit_prelude.
    std::unordered_map<std::string, std::string> module_prelude;


    // UnitGraph §1.2: per-AST compile-unit key, parallel to asts/filenames.
    // Non-empty entries are DECLARED by the emitter that produced that AST (a
    // container family key, e.g. "ctr:Hs6b2e7f08e6a89698"); empty entries mean
    // "this AST is an ordinary source file, key on its path". A short vector is
    // padded conceptually — indices past the end read as empty. Every
    // sema-lowered function is stamped with the resulting key, so the partition
    // is CARRIED from the producer rather than recovered from mangled names.
    std::vector<std::string> ast_unit_key;
    // Per-AST, parallel to asts: for a doc a metaprog handler emitted for a
    // BLOCK-LOCAL target, that target as "<ast idx>:<item offset>" (its items
    // are items of that block); empty otherwise. Indices past the end read empty.
    std::vector<std::string> ast_home;
    // ADR 0059 R1c: when set, sema_lower keeps its checker there for the round's type queries.
    std::unique_ptr<SemaResolver>* resolver_out = nullptr;
};

// ADR 0059 R1c: a round's checker, kept after sema_lower for its metaprogram's type queries: a name
// resolves as written code at that point resolves it (Logos design, ADR 0059 D2; the precedent is
// C++26 P2996, whose `^^T` names T in the reflecting context). Queries run on the creating thread.
// ADR 0059 R3: one relation a source type offers (stdlib metaprog source_rels), its facts with the
// types resolved: column types and reporters' return types at the source
// type the question names. A null `ret` = the fn does not resolve.
struct SourceRelRec {
    struct Fn  { std::string fn; TypeRef ret = nullptr; bool iter = false, batch = false; };
    struct Col { std::string name; TypeRef ty = nullptr; };
    struct Op  { std::string col, cmp; bool exact = false; Fn f; };
    struct Rep { std::string col; Fn f; };
    std::string rel, trait, module, ord;
    Fn mat, size, est;
    bool ordered = false, bidir = false, randacc = false, rowmajor = false;
    std::vector<Col> cols;
    std::vector<Op> ops;
    std::vector<std::string> uniq, est_cols;
    std::vector<Rep> ndv, aggs;
};

// ADR 0059 R3: a fn's signature as sema checked it (stdlib metaprog fn_sig / method_sig).
struct FnSigRec {
    std::string pkg, name;                       // the fn's package and declared name
    bool is_method = false;
    std::vector<TypeRef> params;                 // a method's receiver first
    TypeRef ret = nullptr;
    std::vector<std::pair<std::string, std::vector<std::string>>> generics;   // name, bound trait identities
    std::vector<std::pair<TypeRef, std::string>> where;                       // a concrete subject's bound
};
struct ContainerDeclRec;
class SemaResolver {
public:
    struct Impl;
    explicit SemaResolver(std::unique_ptr<Impl> impl);
    ~SemaResolver();
    // A TYPE node's type as written in the file zone `file` (null: the root scope, pub items and no
    // imports), `tparams` in scope as type variables; sema's errors go to `errs`.
    TypeRef type_at(writ::TinyMapView node, const writ::MemHolder* file, const std::vector<std::string>& tparams,
                    const lir_view::ObjectMapRef* lang, std::vector<std::string>& errs);
    // The identity (`pkg::Name`) of the trait `path` (`Ord`, `pkg::Ord`, `pkg.Ord`) names there; "" after an error.
    // `arity`, when given, receives the trait's type-parameter count.
    std::string trait_at(std::string_view path, const writ::MemHolder* file, std::vector<std::string>& errs,
                         size_t* arity = nullptr);
    // The declaration (`pkg::Name`) the path `node` names there, an alias itself (not its target): a type,
    // trait or alias, or with `value` a const or static; "" after an error.
    std::string item_at(writ::TinyMapView node, const writ::MemHolder* file, bool value, std::vector<std::string>& errs);
    // The relations the source type `site` offers; empty when it implements no source trait.
    // `refused`: a declaration its types refuse (left out of the record, which stays sound).
    std::vector<SourceRelRec> source_rels(TypeRef site, std::vector<std::string>& errs, std::vector<std::string>& refused);
    // ADR 0060 Q4: the declaration record of the container `pkg::Name` an import declares (its columns resolved
    // in the declaring package); false after an error.
    bool container_decl(const std::string& key, ContainerDeclRec& out, std::vector<std::string>& errs);
    // ADR 0059 R3: the free fn `pkg::name` (`self` null), or the method `name` of the type `self`; false after an error.
    bool fn_sig(const std::string& path, TypeRef self, FnSigRec& out, std::vector<std::string>& errs);
private:
    std::unique_ptr<Impl> impl_;
};

// Run semantic analysis and produce L-IR from all parsed module ASTs.
// The ASTs must remain alive for the duration of this call (string_views).
// filenames[i] is the source path for asts[i] — used in diagnostics.
// from_binary: parallel to asts/filenames; true means the file came from a
// binary module archive and its non-generic symbols should not be re-emitted.
// is_lazy: parallel to asts/filenames; true means the file came from a
// `lowering lazy` archive. Lazy fns get FunctionDraft.from_lazy_module=true and
// participate in post-mono reach analysis (mlir-gen skips unreached lazy
// bodies). Default: empty → no lazy modules (back-compat).
lir::LProgram sema_lower(const std::vector<writ::Writ>& asts,
                          const std::vector<std::string>& filenames = {},
                          const std::vector<bool>& from_binary = {},
                          SemaOptions opts = {},
                          const std::vector<bool>& is_lazy = {},
                          const std::vector<std::string>& module_ids = {});

} // namespace logos::compiler
