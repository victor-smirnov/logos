#pragma once

// Writ schema for L-IR (LExpr / LStmt / Pattern).
//
// Phase 3a of the compiler-on-Writ migration (see plans/snappy-knitting-kay.md).
// Registers schema_type_code variants and sparse keys for the on-zone TinyObjectMap
// representation of L-IR nodes. Currently codes-only — no mirror writers, no
// readers. Phase 3b/3c/3d will populate and consume the mirrors.
//
// Variant codes intentionally match the declaration order of the std::variant
// alternatives in lir.hpp; static_asserts in lir.cpp keep them in sync.

#include <cstdint>
#include <logos/core/named_code.hpp>

namespace logos::compiler::lir_schema {

using Key = logos::NamedCode<uint8_t>;

// ── LExpr variant codes ───────────────────────────────────────────────────
//
// Stored in the TinyObjectMap header via schema::lir_expr(int32_t(code)).
// Order MUST match LExpr::kind variant declaration in lir.hpp.

namespace expr {
// Why sema built an AddrOf / AddrOfTemp (ADR 0028). The borrow checker reads
// it instead of guessing from the node's shape. rustc's two-phase borrows
// (AllowTwoPhase::Yes) are Autoref, Reborrow and CompoundAssign.
enum class BorrowOrigin : uint8_t {
    Unknown         = 0,   // absent: a producer that has not said
    Explicit        = 1,   // source `&e` / `&mut e` / `ref x`
    Autoref         = 2,   // method-receiver autoref (`v.push(..)` borrows v)
    Reborrow        = 3,   // implicit reborrow at a coercion site (`&mut *r`)
    CompoundAssign  = 4,   // overloaded `x op= y` borrows x
    OperatorAutoref = 5,   // operand of an overloaded binary operator, index base
    Desugar         = 6,   // a borrow the compiler's own lowering introduces
};
// How a ClosureCall reaches its callable (ADR 0028, #434): rustc lowers
// `f(args)` to `Fn::call(&f, ..)`, `FnMut::call_mut(&mut f, ..)` or
// `FnOnce::call_once(f, ..)`, and which one is a fact about the callable's
// BOUNDS that sema has in hand at the call. The borrow checker reads it; it
// does not re-derive it from type-parameter names.
enum class CallMode : uint8_t {
    Unknown = 0,   // absent: the producer does not know (a concrete closure value)
    Shared  = 1,   // `Fn`     — called through `&f`
    Mut     = 2,   // `FnMut`  — called through `&mut f` (a two-phase autoref)
    Once    = 3,   // `FnOnce` — the call consumes `f`
};
enum class Code : int32_t {
    LitInt        = 0,
    LitFloat      = 1,
    LitBool       = 2,
    LitStr        = 3,
    VarRef        = 4,
    EnumLit       = 5,
    EnumLitData   = 6,
    Call          = 7,
    MethodCall    = 8,
    BinOp         = 9,
    Unary         = 10,
    AddrOf        = 11,
    AddrOfTemp    = 12,
    Deref         = 13,
    FieldRead     = 14,
    IndexRead     = 15,
    StructLit     = 16,
    ArrLit        = 17,
    Cast          = 18,
    // 19 retired: C++-style `new` heap-alloc expr (removed; no Rust equivalent)
    IfExpr        = 20,
    TupleLit      = 21,
    TupleIndex    = 22,
    SliceLit      = 23,
    SliceIndex    = 24,
    SliceLen      = 25,
    SlicePtr      = 26,
    ClosureBox    = 27,
    ClosureCall   = 28,
    FnPtrCall     = 29,
    FormatCall    = 30,
    PackExpand    = 31,
    // 32 retired: ETry (ADR 0030 S10 — `?` is a HIR match over Try::branch)
    MatchExpr     = 33,
    SizeOf        = 34,
    TypeCodeOf    = 35,
    BlockExpr     = 36,
    WritLit     = 37,
    PtrArith      = 38,
    PtrDiff       = 39,
    ReflectOf     = 40,
    AlignOf       = 41,
    GenericRef    = 42,
    // ADR 0029 S3.2: field i of a closure body's env (TUPLE_INDEX_VAL) — a
    // place ROOT, as VarRef is; its type is what the field holds
    // (CAPTURE_FIELD_REPRS: the capture's value, or a reference to it).
    EnvField      = 43,
};
inline constexpr int32_t Count = 43;
} // namespace expr

// ── LStmt variant codes ───────────────────────────────────────────────────

namespace stmt {
enum class Code : int32_t {
    Let             = 0,
    Assign          = 1,
    Return          = 2,
    If              = 3,
    // 4, 5 retired: while / integer-range for (ADR 0030 S10 — HIR loops over `loop` + `match`)
    Loop            = 6,
    Break           = 7,
    Continue        = 8,
    Block           = 9,
    FieldWrite      = 10,
    IndexWrite      = 11,
    FieldIndexWrite = 12,
    ExprStmt        = 13,
    // 14 retired: the statement match (ADR 0030 S3.4c — an expression statement of a match)
    // 15 retired: C++-style `delete` stmt (removed; no Rust equivalent)
    // 16 retired: ForEach (ADR 0030 S10 — `for` and comprehensions are HIR loops)
    DerefWrite      = 17,
    Drop            = 18,
    DerefFieldWrite = 19,
    TupleWrite      = 20,
    LetElse         = 21,
    ChainFieldWrite = 22,
};
inline constexpr int32_t Count = 23;
} // namespace stmt

// ── WritVal variant codes ───────────────────────────────────────────────
//
// Synthetic category — WritVal lives outside the LExpr/LStmt/Pattern enums
// but reuses the lir_expr() encoder with WV_BASE offset. See lir_mirror.cpp
// (LirMirrorEmitter::emit_hv) for the writer side.

namespace writ_val {
inline constexpr int32_t WV_BASE = 200;
enum class Code : int32_t {
    Null    = WV_BASE + 0,
    Bool    = WV_BASE + 1,
    Int     = WV_BASE + 2,
    Float   = WV_BASE + 3,
    Str     = WV_BASE + 4,
    Map     = WV_BASE + 5,
    Array   = WV_BASE + 6,
    Capture = WV_BASE + 7,
    Type    = WV_BASE + 8,
};
} // namespace writ_val

// ── Pattern variant codes ─────────────────────────────────────────────────

namespace pat {
enum class Code : int32_t {
    Variant     = 0,
    Int         = 1,
    Bool        = 2,
    Wild        = 3,
    VariantData = 4,
    Or          = 5,
    Tuple       = 6,
    Range       = 7,
    Struct      = 8,
    Slice       = 9,
    At          = 10,
    RefBind     = 11,
    RefPat      = 12,
    Str         = 13,   // a string literal (ADR 0030 S3): tested by content
    FloatRange  = 14,   // a float literal / range (rustc): [LO, HI] as f64 bits, HI_EXCL
};
inline constexpr int32_t Count = 15;
} // namespace pat

// ── Sparse keys ───────────────────────────────────────────────────────────
//
// One namespace per node category. Field keys are unique within a node; the
// numeric ids are stable and shared across variants of the same category to
// keep the TinyObjectMap key dictionary small.

// Keys common to every LExpr node.
namespace expr_common {
inline constexpr Key TYPE              {"TYPE",             0};   // RelPtr<LogosType> (TypeRef offset)
}

namespace expr_keys {
// Literals
inline constexpr Key LIT_I64           {"LIT_I64",          1};   // i64 (low half of the value)
inline constexpr Key LIT_I64_HI        {"LIT_I64_HI",       8};   // i64: HIGH half of a 128-bit LitInt
                                                                  // (i128/u128 literals). Absent ⇒ 0.
                                                                  // Reuses DISC slot — a LitInt never
                                                                  // carries an enum discriminant.
inline constexpr Key LIT_F64           {"LIT_F64",          2};   // f64
inline constexpr Key LIT_BOOL          {"LIT_BOOL",         3};   // u8
inline constexpr Key LIT_STR           {"LIT_STR",          4};   // Varchar

// Names / identifiers
inline constexpr Key NAME              {"NAME",             5};   // Varchar (var, field, method, callee, ...)
inline constexpr Key ENUM_NAME         {"ENUM_NAME",        6};   // Varchar
inline constexpr Key VARIANT           {"VARIANT",          7};   // Varchar
inline constexpr Key DISC              {"DISC",             8};   // i64 (discriminant)
inline constexpr Key STRUCT_NAME       {"STRUCT_NAME",      9};   // Varchar
// 10 reused: VAR_SLOT (was CLASS_NAME). Per-function dense variable slot index
// assigned by sema (shadowing/scope-aware), so borrow-check / mlir-gen can key
// var state on an integer instead of the variable NAME string. Absent (key not
// present) ⇒ -1 / unresolved (synthesized refs without a slot).
inline constexpr Key VAR_SLOT          {"VAR_SLOT",        10};   // Int

// Operators
inline constexpr Key OP                {"OP",              11};   // Varchar (binop, unary)
inline constexpr Key PTR_ARITH_OP      {"PTR_ARITH_OP",    12};   // u8 (EPtrArith::Op)

// Operands / sub-expressions (all RelPtr<LExpr>)
inline constexpr Key LHS               {"LHS",             13};
inline constexpr Key RHS               {"RHS",             14};
inline constexpr Key OPERAND           {"OPERAND",         15};
inline constexpr Key RECEIVER          {"RECEIVER",        16};
inline constexpr Key INDEX             {"INDEX",           17};
inline constexpr Key COND              {"COND",            18};
inline constexpr Key THEN_VAL          {"THEN_VAL",        19};
inline constexpr Key ELSE_VAL          {"ELSE_VAL",        20};
inline constexpr Key SCRUT             {"SCRUT",           21};
inline constexpr Key INNER             {"INNER",           22};
inline constexpr Key CALLEE            {"CALLEE",          23};
inline constexpr Key BASE_PTR          {"BASE_PTR",        24};
inline constexpr Key SLICE             {"SLICE",           25};
inline constexpr Key LEN               {"LEN",             26};
inline constexpr Key OFFSET            {"OFFSET",          27};
inline constexpr Key FMT               {"FMT",             28};
inline constexpr Key RESULT            {"RESULT",          29};

// Sequences (Writ Array of RelPtr<LExpr>)
inline constexpr Key ARGS              {"ARGS",            30};
inline constexpr Key ELEMS             {"ELEMS",           31};
inline constexpr Key PAYLOAD           {"PAYLOAD",         32};
inline constexpr Key TYPE_ARGS         {"TYPE_ARGS",       33};   // Array<RelPtr<LogosType>>
inline constexpr Key ARG_TYPES         {"ARG_TYPES",       34};   // Array<RelPtr<LogosType>>
inline constexpr Key FIELD_NAMES       {"FIELD_NAMES",     35};   // Array<Varchar> (parallel to FIELD_VALUES)
inline constexpr Key FIELD_VALUES      {"FIELD_VALUES",    36};   // Array<RelPtr<LExpr>>
inline constexpr Key ARMS              {"ARMS",            37};   // Array<RelPtr<EMatchArm-mirror>>

// Method-call dispatch metadata
inline constexpr Key METHOD            {"METHOD",          38};   // Varchar
inline constexpr Key RESOLVED_SYMBOL   {"RESOLVED_SYMBOL", 39};   // Varchar
inline constexpr Key VTABLE_INDEX      {"VTABLE_INDEX",    40};   // i32
inline constexpr Key RESOLVED_TYPE     {"RESOLVED_TYPE",   41};   // Varchar
inline constexpr Key TAG_SYSTEM        {"TAG_SYSTEM",      42};   // Varchar
inline constexpr Key TAG_TRAIT         {"TAG_TRAIT",       43};   // Varchar

// Modifiers / flags
inline constexpr Key IS_MUT            {"IS_MUT",          44};   // u8 (EAddrOfTemp)
inline constexpr Key TUPLE_INDEX_VAL   {"TUPLE_INDEX_VAL", 45};   // u32
// Reuses slot 45 inside AddrOf / AddrOfTemp maps only (a borrow never carries a tuple
// index): the BorrowOrigin of the `&`/`&mut` sema built (ADR 0028).
inline constexpr Key BORROW_ORIGIN     {"BORROW_ORIGIN",   45};   // u8 (BorrowOrigin)
// Reuses slot 45 inside ClosureCall maps only (a call carries neither): how the
// callable is reached (#434).
inline constexpr Key CALL_MODE         {"CALL_MODE",       45};   // u8 (CallMode)

// Reuse inside Call maps only (a call carries no method-call metadata, no
// element type, no argument-type list): the trait item a `T::m(..)` names
// (lir::TraitItemRef, ADR 0030 S8 row 6).
inline constexpr Key TRAIT_ITEM_TRAIT  {"TRAIT_ITEM_TRAIT",  43};   // Varchar (qualified trait identity)
inline constexpr Key TRAIT_ITEM_METHOD {"TRAIT_ITEM_METHOD", 38};   // Varchar
inline constexpr Key TRAIT_ITEM_SELF   {"TRAIT_ITEM_SELF",   49};   // RelPtr<LogosType>
inline constexpr Key TRAIT_ITEM_ARGS   {"TRAIT_ITEM_ARGS",   34};   // Array<RelPtr<LogosType>>

// Reuse inside MethodCall maps only (a method call carries no callee name):
// the trait identity of a bound-dispatched call (lir::EMethodCall::trait_identity).
inline constexpr Key MC_TRAIT_IDENTITY {"MC_TRAIT_IDENTITY", 23};   // Varchar

// Reuses slot 5 inside Deref / SliceLit maps only (neither carries a name): the
// custom-DST field the node projects off a fat pointer — a sized prefix field
// (Deref) or the unsized tail (SliceLit) — so the borrow checker sees the place.
inline constexpr Key DST_FIELD         {"DST_FIELD",        5};   // Varchar (sparse)

// ECast
inline constexpr Key WRIT_BUILD_FN   {"WRIT_BUILD_FN", 46};   // Varchar (empty for plain cast)

// EBlockExpr / EClosureBox
inline constexpr Key BLOCK             {"BLOCK",           47};   // RelPtr<LBlock-mirror>
inline constexpr Key CLOSURE           {"CLOSURE",         48};   // RelPtr<EClosure-mirror>

// ESizeOf / ETypeCodeOf / EReflectOf
inline constexpr Key ELEM_TYPE         {"ELEM_TYPE",       49};   // RelPtr<LogosType>

// 50, 51 retired with ETry (OK_DISC, ERR_DISC)

} // namespace expr_keys

// ── Per-variant / per-mirror-map sub-namespaces ───────────────────────────
//
// TinyObjectMap caps unique key ids per map at MAX_KEYS=52 (52-bit bitmap in
// the 64-bit header). Variant-specific or mirror-specific keys live here so
// the global expr_keys numbering stays under 52. Each namespace's ids are
// only valid in maps of the corresponding category — they freely overlap with
// expr_keys numerically because they're never present in the same map.

// Keys for EMatchArm mirror maps (separate map category).
namespace arm_keys {
inline constexpr Key PAT               {"ARM_PAT",          0};   // RelPtr<Pattern-mirror>
inline constexpr Key GUARD             {"ARM_GUARD",        1};   // RelPtr<LExpr> (optional)
inline constexpr Key VALUE             {"ARM_VALUE",        2};   // RelPtr<LExpr> (EMatchArm)
inline constexpr Key LINE              {"ARM_LINE",         3};   // u32 (sparse): the arm's source line
} // namespace arm_keys

// Keys for the EWritLit LExpr variant map. expr_common::TYPE at 0 still
// applies; these start at 1.
namespace writ_lit_keys {
inline constexpr Key ROOT                {"ROOT",                1};   // RelPtr<WritVal-mirror>
inline constexpr Key HAS_CAPTURES        {"HAS_CAPTURES",        2};   // u8
inline constexpr Key CAPTURE_EXPRS       {"CAPTURE_EXPRS",       3};   // Array<RelPtr<LExpr>>
inline constexpr Key CAPTURE_TYPES       {"CAPTURE_TYPES",       4};   // Array<RelPtr<LogosType>>
inline constexpr Key CAPTURE_PARAM_COUNT {"CAPTURE_PARAM_COUNT", 5};   // u32
inline constexpr Key STATIC_BLOB         {"STATIC_BLOB",         6};   // Varchar — pre-serialised Writ blob (metacall WritStatic splice). When non-empty: root/has_captures/etc are unused; codegen emits blob bytes directly into rodata with [u64 size][bytes] layout.
inline constexpr Key FRAG                {"FRAG",                7};   // u32 (sparse) — ADR 0059 D5: a quote's fragment kind, the top byte of that size prefix
} // namespace writ_lit_keys

// Keys for WritVal mirror maps (WVNull / WVBool / WVInt / WVFloat / WVStr /
// WVMap / WVArray / WVCapture). WritVal lives outside the LExpr variant
// space (synthetic WV_BASE category), so no expr_common::TYPE is reserved.
namespace hv_keys {
inline constexpr Key BOOL_VALUE        {"WV_BOOL",          0};   // u8
inline constexpr Key INT_VALUE         {"WV_I64",           1};   // i64
inline constexpr Key FLOAT_VALUE       {"WV_F64",           2};   // f64
inline constexpr Key STR_VALUE         {"WV_STR",           3};   // Varchar
inline constexpr Key MAP_KEYS          {"WV_MAP_KEYS",      4};   // Array<Varchar | i64>
inline constexpr Key MAP_VALUES        {"WV_MAP_VALUES",    5};   // Array<RelPtr<WritVal-mirror>>
inline constexpr Key TYPE_NAME         {"WV_TYPE_NAME",     6};   // Varchar (WVMap key_type / WVArray elem_type)
inline constexpr Key ELEMS             {"WV_ELEMS",         7};   // Array<RelPtr<WritVal-mirror>>
inline constexpr Key PARAM_INDEX       {"WV_PARAM_INDEX",   8};   // u32 (WVCapture)
inline constexpr Key VALUE_INDEX       {"WV_VALUE_INDEX",   9};   // u32 (WVCapture)
inline constexpr Key TYPE_KIND         {"WV_TYPE_KIND",    10};   // u32 (WVType.kind)
inline constexpr Key TYPE_UID          {"WV_TYPE_UID",     11};   // u64 (WVType.uid — first 8 bytes of full UID)
inline constexpr Key TYPE_REF          {"WV_TYPE_REF",     12};   // RelPtr<LogosType> (WVType.type, ADR 0060 D1)
} // namespace hv_keys

// Keys for the EClosure synthetic mirror map.
namespace closure_keys {
inline constexpr Key BLOCK             {"CL_BLOCK",         0};   // RelPtr<LBlock>
inline constexpr Key NAME              {"CL_NAME",          1};   // Varchar (closure_id)
inline constexpr Key CAPTURE_TYPES     {"CL_CAPTURE_TYPES", 2};   // Array<RelPtr<LogosType>>
inline constexpr Key CAPTURE_NAMES     {"CL_CAPTURE_NAMES", 3};   // Array<Varchar>
inline constexpr Key RET_TYPE          {"CL_RET_TYPE",      4};   // RelPtr<LogosType>
inline constexpr Key IS_MOVE           {"CL_IS_MOVE",       5};   // u8
inline constexpr Key AS_FN_PTR         {"CL_AS_FN_PTR",     6};   // u8
inline constexpr Key PARAM_NAMES       {"CL_PARAM_NAMES",   7};   // Array<Varchar>
inline constexpr Key PARAM_TYPES       {"CL_PARAM_TYPES",   8};   // Array<RelPtr<LogosType>>
inline constexpr Key MUT_CAPTURES      {"CL_MUT_CAPTURES",  9};   // Array<u8> (per-capture: 1 if mutated in body)
inline constexpr Key CAPTURE_PATHS     {"CL_CAPTURE_PATHS", 11}; // RFC-2229: per-capture dotted field path (`p.x`); parallel to PARAM_NAMES.
inline constexpr Key CAPTURE_FIELD_TYPES {"CL_CAPTURE_FIELD_TYPES", 12}; // RFC-2229 phase-2: per-capture FIELD type (null = whole-root); parallel.
// ADR 0028: the per-capture MODE, as rustc's upvar capture kinds. Parallel to
// CAPTURE_NAMES. 0 = ImmBorrow, 1 = MutBorrow, 2 = ByValue. MUT_CAPTURES above
// answers a narrower question ("does the body mutate it") AND folds a widening
// POLICY into that answer, so it cannot say whether the closure takes the
// capture by value.
inline constexpr Key CAPTURE_MODES     {"CL_CAPTURE_MODES", 13};  // Array<u8>
// 1 where CAPTURE_PATHS[i] is an LCA WIDENING of the paths the body touches.
// The mode above states the FACT; this states where the fact is known only for
// a wider place than the one accessed, which is what licenses reading a
// MutBorrow as a shared loan. Keeping them apart is the point: MUT_CAPTURES
// merges them and loses the mutation.
inline constexpr Key CAPTURE_WIDENED   {"CL_CAPTURE_WIDENED", 14}; // Array<u8>
// An `Fn*` bound the closure was checked against TIED its return region to a
// parameter's (sema's (H)/(C) arms). Without it a closure signature is not
// elided: returning a parameter's data is "lifetime may not live long enough".
inline constexpr Key RET_TIED          {"CL_RET_TIED",      15}; // u8
// …and WHICH parameters the bound tied it to, bit i for parameter i (sparse;
// absent = all of them): `for<'a> Fn(&'a T, &U) -> &'a T` ties parameter 0 only.
inline constexpr Key RET_TIED_MASK     {"CL_RET_TIED_MASK", 22}; // u8
// The literal was checked against an `FnOnce` bound (rustc deduces its kind from
// that expectation): it owns its environment for the call although its body
// alone would make it `FnMut` or `Fn` (sparse).
inline constexpr Key ONCE_BOUND        {"CL_ONCE_BOUND",    23}; // u8
// Each parameter's binding SLOT (parallel to PARAM_NAMES): an SDrop resolves its
// binding by slot, and a local shadowing a parameter must not answer for it.
inline constexpr Key PARAM_SLOTS       {"CL_PARAM_SLOTS",   16}; // Array<u32>
// The literal is FnOnce; per capture, 1 when the BODY moves it out (EClosure).
inline constexpr Key FN_ONCE           {"CL_FN_ONCE",       17}; // u8
inline constexpr Key BODY_MOVES        {"CL_BODY_MOVES",    18}; // Array<u8>
// ADR 0029 S3.2: what each env field HOLDS — 0 the capture's value, 1 a
// shared reference to it, 2 a mutable one. Parallel to CAPTURE_NAMES.
inline constexpr Key CAPTURE_FIELD_REPRS {"CL_CAPTURE_FIELD_REPRS", 19}; // Array<u8>
// 1 where the body writes or `&mut`-borrows the captured BINDING itself, not
// only through it (a reference capture then needs the binding's storage).
inline constexpr Key CAPTURE_BINDING_STORED {"CL_CAPTURE_BINDING_STORED", 20}; // Array<u8>
// ADR 0029 S3.2 R0: the PLACE each capture is taken from, in the creating
// body (a VarRef, or an env projection inside an enclosing closure body).
inline constexpr Key CAPTURE_SOURCES   {"CL_CAPTURE_SOURCES", 21}; // Array<RelPtr<LExpr>>
} // namespace closure_keys

// Keys for the EPtrDiff LExpr variant map (in addition to expr_common::TYPE,
// expr_keys::LHS, expr_keys::RHS).
namespace ptrdiff_keys {
inline constexpr Key BY_BYTE           {"BY_BYTE",          1};   // u8
} // namespace ptrdiff_keys

// ── LStmt sparse keys ─────────────────────────────────────────────────────

namespace stmt_common {
inline constexpr Key LINE              {"LINE",             0};   // u32 (source line)
}

namespace stmt_keys {
// Names / labels
inline constexpr Key NAME              {"NAME",             1};   // Varchar (let/assign var, etc.)
inline constexpr Key LABEL             {"LABEL",            2};   // Varchar (loop label)
inline constexpr Key VAR               {"VAR",              3};   // Varchar (loop var)
inline constexpr Key RECEIVER          {"RECEIVER",         4};   // Varchar
inline constexpr Key FIELD             {"FIELD",            5};   // Varchar
inline constexpr Key MID_FIELD         {"MID_FIELD",        6};   // Varchar
inline constexpr Key TYPE_NAME         {"TYPE_NAME",        7};   // Varchar (SDerefFieldWrite class)
inline constexpr Key DROP_FN           {"DROP_FN",          8};   // Varchar
inline constexpr Key BREAK_SLOT        {"BREAK_SLOT",       9};   // Varchar

// Sub-nodes (RelPtr<LExpr> / RelPtr<LBlock>)
inline constexpr Key VALUE             {"VALUE",           10};
inline constexpr Key COND              {"COND",            11};
inline constexpr Key THEN_BLOCK        {"THEN_BLOCK",      12};
inline constexpr Key ELSE_BLOCK        {"ELSE_BLOCK",      13};
inline constexpr Key BODY              {"BODY",            14};
inline constexpr Key LO                {"LO",              15};
inline constexpr Key HI                {"HI",              16};
inline constexpr Key INDEX             {"INDEX",           17};
inline constexpr Key PTR               {"PTR",             18};
inline constexpr Key SCRUT             {"SCRUT",           19};
inline constexpr Key ELSE_DIVERGE      {"ELSE_DIVERGE",    20};   // RelPtr<LBlock> (SLetElse)
inline constexpr Key ITER              {"ITER",            21};
inline constexpr Key EXPR              {"EXPR",            22};   // SExprStmt

// Sub-pattern (SLetElse)
inline constexpr Key PAT               {"PAT",             23};   // RelPtr<Pattern>

// Match arms
inline constexpr Key ARMS              {"ARMS",            24};   // Array<RelPtr<LStmt>> (a block's statements)

// Tuple write
inline constexpr Key TUPLE_INDEX_VAL   {"TUPLE_INDEX_VAL", 25};   // u32

// Type fields
inline constexpr Key TYPE              {"TYPE",            26};   // RelPtr<LogosType>
inline constexpr Key RECV_TYPE         {"RECV_TYPE",       27};   // RelPtr<LogosType>
inline constexpr Key ELEM_TYPE         {"ELEM_TYPE",       28};   // RelPtr<LogosType>
inline constexpr Key RESULT_TYPE       {"RESULT_TYPE",     29};   // RelPtr<LogosType> (SLoop)

// Flags
inline constexpr Key IS_MUT            {"IS_MUT",          30};   // u8
inline constexpr Key INCLUSIVE         {"INCLUSIVE",       31};   // u8
inline constexpr Key IS_SLICE          {"IS_SLICE",        32};   // u8
inline constexpr Key DROP_FIELDS       {"DROP_FIELDS",     33};   // u8
inline constexpr Key ARR_SIZE          {"ARR_SIZE",        34};   // i64
inline constexpr Key EXTRA_MIDS        {"EXTRA_MIDS",      35};   // Array<Varchar> — middle segments (between MID_FIELD and FIELD) in N-deep ChainFieldWrite
inline constexpr Key MOVED_FIELDS      {"MOVED_FIELDS",    36};   // Array<Varchar> — SDrop: field names of `var_name` that were moved out and must not be auto-dropped
inline constexpr Key DROP_OLD          {"DROP_OLD",        39};   // u8 — SAssign: drop the LHS's old value before storing (B8 drop-before-replace)
inline constexpr Key VAR_SLOT          {"VAR_SLOT",        40};   // Int — SLet binding's dense var slot (see expr_keys::VAR_SLOT). Absent ⇒ no slot.
// SBlock: this block is SEMA-SYNTHESIZED and TRANSPARENT — its bindings must
// leak into the enclosing scope (destructure spill, statement temp-hoist,
// temporary lifetime extension). It is a fact about the PRODUCER, so the
// producer states it. It used to be re-derived in mlir-gen by testing whether
// the first `let`'s NAME started with `__`, which made a user-written
// `let __x` as a block's first statement disable scope restore — measured: an
// inner shadowing binding leaked out and the outer variable read the inner
// value, silently, at exit 0.
inline constexpr Key TRANSPARENT       {"TRANSPARENT",     41};   // u8 — SBlock

// Multi-arena IR: dedicated per-element export ID. Stamped onto the
// TinyObjectMap of every externally-referenceable element (the published
// fn / method / template body block) at emit time, from a linear compile-time
// counter (== the element's directory obj_id). u32, stored as a U24 AnyVal
// (16M items/arena). Absent = not exported. This is the stable per-element
// handle a cross-arena ExternalRef will carry instead of a name lookup.
inline constexpr Key EXPORT_ID         {"EXPORT_ID",       37};   // u32 (U24 AnyVal)
// Key 38 (LET_ELSE_GUARDS) is retired: a let-else is tested by its pattern alone.
// #121-A — THE BINDING WAS SYNTHESISED BY THE COMPILER, not written by a user.
// Set only by `emit_cond_move_field_drops` on its `__cmfd_N` move-and-drop
// temp. The borrow checker exempts that binding from both `Code::Let` walkers
// (it reads a place the static analysis has already recorded as moved — that is
// the point of the flag guarding it), and the exemption used to key on the NAME
// PREFIX, which any user can write: `let __cmfd_0: &i64 = &t; return __cmfd_0;`
// compiled at rc 0 and returned a dangling reference, and — after that half was
// closed with a structural test on the RHS — `let __cmfd_9: Pay = h.p; eatH(h);`
// still compiled, because a field-read chain is exactly what a real partial
// move looks like. MEASURED both times against the same program with the
// binding renamed `zz_0`/`zz_9`, which was correctly refused. Provenance is not
// derivable from the text, so the producer states it.
inline constexpr Key COMPILER_GLUE     {"COMPILER_GLUE",   42};   // bool (sparse) — SLet
// The temp sema materialises a destructured scrutinee into (`let P = rhs;`
// lowers to `let __dst_N = rhs;` plus field reads). In Rust the pattern binds
// straight off the place and the scrutinee is NOT moved, so a checker must not
// read this `let` as a move of `rhs`. Same reason as COMPILER_GLUE for stating
// it here: the name prefix is text any user can write.
inline constexpr Key DESTRUCTURE_TMP   {"DESTRUCTURE_TMP", 43};   // bool (sparse) — SLet
// The `let`'s WRITTEN annotation names a lifetime (`let x: &'a i64 = ..`). The
// binding's TYPE cannot say so: sema infers `&'a mut i32` for `let m: &mut i32
// = v;` from the initialiser, and a rule keyed on the type would treat that
// inferred region as one the program demanded.
inline constexpr Key ANNOT_LIFETIME    {"ANNOT_LIFETIME",  44};   // bool (sparse) — SLet
// A published generic template's BODY block refers to its function's
// INFER_SUBSTS array (decl_keys::INFER_SUBSTS): the body is what a consumer
// reads cross-arena, the declaration is not.
inline constexpr Key INFER_SUBSTS      {"INFER_SUBSTS",    45};   // RelPtr<Array<param sub-map>> (sparse) — SBlock
// ADR 0029 S3.2: the SLOT of the binding a string-rooted write names
// (Assign's NAME, a field / index / tuple write's RECEIVER or ARR), as a
// VarRef carries VAR_SLOT: a closure body's rewrite finds a capture by it.
inline constexpr Key ROOT_SLOT         {"ROOT_SLOT",       46};   // i64 (sparse)
// An exit's value bound ahead of the scope's drops (`let t = v; <drops>;
// return t`, also `break` / a match arm / a block tail). In Rust the value goes
// straight into the exit's destination and is no scope local, so no
// destructor of the scope is ordered against it.
inline constexpr Key EXIT_VALUE        {"EXIT_VALUE",      47};   // bool (sparse) — SLet
} // namespace stmt_keys

// ── Declaration variant codes (Stage E: LProgram decl layer → Writ mirror) ─
//
// Coarse top-level declarations (LFunction/LStructDef/LEnumDef/LConst/LTraitDef/
// LImplBlock/LTypeAlias). Encoded via the lir_stmt category with a DECL_BASE
// offset (out-of-band of real stmt codes 0..22 and the block Count=23), the same
// trick writ_val uses (WV_BASE=200). Schema grows as each kind migrates.
namespace decl {
inline constexpr int32_t DECL_BASE = 300;
enum class Code : int32_t {
    TypeAlias = DECL_BASE + 0,
    Const     = DECL_BASE + 1,
    Func      = DECL_BASE + 2,
    Struct    = DECL_BASE + 3,
    Enum      = DECL_BASE + 4,
    Trait     = DECL_BASE + 5,
    Impl      = DECL_BASE + 6,
    InstAnnot     = DECL_BASE + 7,
    DispatchEntry = DECL_BASE + 8,
    // DECL_BASE + 9 was ReflectGlobal (reflect::<T>()'s TypeInfo blob; ADR 0060 R6 S3: the type document).
    MetaprogHandler = DECL_BASE + 10,
    MetaprogTarget  = DECL_BASE + 11,
    MetacallSite    = DECL_BASE + 12,
    ModuleInnerDoc  = DECL_BASE + 13,
};
} // namespace decl

// ── MetaprogHandler (Code::MetaprogHandler) decl keys — OWN key space ────────
namespace mp_handler_keys {
inline constexpr Key TRIGGER {"TRIGGER", 1};  // Varchar
inline constexpr Key HOOK_FN {"HOOK_FN", 2};  // Varchar
// UnitGraph §1.4: WHERE the hook is DEFINED. Both facts are in hand at the
// collect site (cur_ast_idx_ / file_) and were being discarded; the provider
// side of a Trigger edge cannot be resolved without them.
inline constexpr Key DEF_AST_IDX     {"DEF_AST_IDX",     3};  // i64 (sparse: -1 = unknown)
inline constexpr Key DEF_SOURCE_FILE {"DEF_SOURCE_FILE", 4};  // Varchar
} // namespace mp_handler_keys

// ── MetaprogTarget (Code::MetaprogTarget) decl keys — OWN key space ──────────
namespace mp_target_keys {
inline constexpr Key AST_IDX     {"AST_IDX",     1};  // i64
inline constexpr Key ITEM_OFFSET {"ITEM_OFFSET", 2};  // i64
inline constexpr Key TRIGGER     {"TRIGGER",     3};  // Varchar
inline constexpr Key HOME        {"HOME",        4};  // Varchar: block-local target "<ast>:<offset>"
} // namespace mp_target_keys

// ── MetacallSite (Code::MetacallSite) decl keys — OWN key space ──────────────
namespace metacall_keys {
inline constexpr Key AST_IDX      {"AST_IDX",      1};  // i64
inline constexpr Key EXPR_OFFSET  {"EXPR_OFFSET",  2};  // i64
inline constexpr Key THUNK_NAME   {"THUNK_NAME",   3};  // Varchar
inline constexpr Key THUNK_SOURCE {"THUNK_SOURCE", 4};  // Varchar
inline constexpr Key RET_TAG      {"RET_TAG",      5};  // i64
inline constexpr Key CALLEE_NAME  {"CALLEE_NAME",  6};  // Varchar
// UnitGraph §1.4: WHERE the callee is DEFINED. The resolution site holds the
// callee's SemaFuncInfo and read only `.base_name` off it; `.source_file` was
// right there. Without it the provider side of a Metacall edge is unknown.
inline constexpr Key DEF_AST_IDX     {"DEF_AST_IDX",     7};  // i64 (sparse: -1 = unknown)
inline constexpr Key DEF_SOURCE_FILE {"DEF_SOURCE_FILE", 8};  // Varchar
// The thunk as a compacted module AST (bytes), when it carries the site's own
// block / expression subtree instead of source text (R0 M2).
inline constexpr Key THUNK_BLOB      {"THUNK_BLOB",      9};  // Varchar (bytes)
} // namespace metacall_keys

// ── ModuleInnerDoc (Code::ModuleInnerDoc) decl keys — OWN key space ──────────
namespace module_doc_keys {
inline constexpr Key MODULE {"MODULE", 1};  // Varchar
inline constexpr Key DOC    {"DOC",    2};  // Varchar
} // namespace module_doc_keys

// ── LInstAnnotation (Code::InstAnnot) decl keys — OWN key space ──────────────
namespace inst_annot_keys {
inline constexpr Key CANONICAL_NAME  {"CANONICAL_NAME",  1};  // Varchar
inline constexpr Key MANGLED_NAME    {"MANGLED_NAME",    2};  // Varchar
inline constexpr Key TYPE_CODE       {"TYPE_CODE",       3};  // u64
inline constexpr Key STRUCT_TYPE     {"STRUCT_TYPE",     4};  // RelPtr<LogosType>
inline constexpr Key IS_ROOT_PIN     {"IS_ROOT_PIN",     5};  // bool (sparse)
inline constexpr Key IS_PUB_REEXPORT {"IS_PUB_REEXPORT", 6};  // bool (sparse)
} // namespace inst_annot_keys

// ── LDispatchEntry (Code::DispatchEntry) decl keys — OWN key space ───────────
namespace dispatch_keys {
inline constexpr Key TAG_SYSTEM     {"TAG_SYSTEM",     1};  // Varchar
inline constexpr Key TRAIT_NAME     {"TRAIT_NAME",     2};  // Varchar
inline constexpr Key METHOD_NAME    {"METHOD_NAME",    3};  // Varchar
inline constexpr Key FN_SYMBOL      {"FN_SYMBOL",      4};  // Varchar
inline constexpr Key IMPL_TYPE_NAME {"IMPL_TYPE_NAME", 5};  // Varchar
inline constexpr Key TYPE_CODE      {"TYPE_CODE",      6};  // u64
} // namespace dispatch_keys

// ── Declaration sparse keys (shared across decl kinds; grows per kind) ───────
namespace decl_keys {
inline constexpr Key NAME     {"NAME",     1};   // Varchar
inline constexpr Key TYPE_REF {"TYPE_REF", 2};   // RelPtr<LogosType>  (alias/const/param type, ret type)
inline constexpr Key DOC      {"DOC",      3};   // Varchar (outer doc-comment)
inline constexpr Key VALUE     {"VALUE",     4};  // RelPtr<LExpr>  (const/static initializer)
inline constexpr Key IS_STATIC {"IS_STATIC", 5};  // bool (sparse: present only when true)
inline constexpr Key IS_MUT    {"IS_MUT",    6};  // bool (sparse) — `static mut`
inline constexpr Key IS_EXTERN {"IS_EXTERN", 7};  // bool (sparse) — extern-block decl
inline constexpr Key SYM       {"SYM",       8};  // Varchar — link symbol
// ── Enum (Code::Enum) decl keys ──────────────────────────────────────────
inline constexpr Key PKG             {"PKG",             9};  // Varchar — declaring package
inline constexpr Key ZONED2          {"ZONED2",          10}; // bool (sparse) — niche enum, Ref arm self-relative at-rest
inline constexpr Key BORROW_CARRYING {"BORROW_CARRYING", 11}; // bool (sparse) — WAny escape-tracked value
inline constexpr Key VARIANTS        {"VARIANTS",        12}; // Array<RelPtr<variant sub-map>>
inline constexpr Key TYPE_PARAMS     {"TYPE_PARAMS",     13}; // Array<RelPtr<typeparam sub-map>>
inline constexpr Key BACKING_TYPE    {"BACKING_TYPE",    14}; // RelPtr<LogosType> — C-style enum disc type (null=i32)
// ── Function (Code::Func) decl keys ──────────────────────────────────────
// Func reuses NAME=1, DOC=3, PKG=9, IS_EXTERN=7, TYPE_PARAMS=13 (array of
// fn_tparam sub-maps — richer element schema than the enum tparam array).
inline constexpr Key METHOD_BASE        {"METHOD_BASE",        15}; // Varchar — unmangled source method name
inline constexpr Key LIFETIME_PARAMS    {"LIFETIME_PARAMS",    16}; // Array<Varchar>
inline constexpr Key LIFETIME_OUTLIVES  {"LIFETIME_OUTLIVES",  17}; // Array<Varchar> flat pairs (2i=long, 2i+1=short)
inline constexpr Key PARAMS             {"PARAMS",             18}; // Array<RelPtr<param sub-map>>
inline constexpr Key RET_TYPE           {"RET_TYPE",           19}; // RelPtr<LogosType>
inline constexpr Key BODY               {"BODY",               20}; // RelPtr<block mirror>
inline constexpr Key LOCAL_COUNT        {"LOCAL_COUNT",        21}; // i64 (sparse: omit when 0)
inline constexpr Key IS_VARARG          {"IS_VARARG",          22}; // bool (sparse)
inline constexpr Key IS_PUB             {"IS_PUB",             23}; // bool (sparse)
inline constexpr Key IS_METAPROG_STUB   {"IS_METAPROG_STUB",   24}; // bool (sparse)
inline constexpr Key IS_SPECIALIZATION  {"IS_SPECIALIZATION",  25}; // bool (sparse)
inline constexpr Key SPEC_PATTERNS      {"SPEC_PATTERNS",      26}; // Array<RelPtr<LogosType>>
inline constexpr Key FROM_BINARY_MODULE {"FROM_BINARY_MODULE", 27}; // bool (sparse)
inline constexpr Key FROM_LAZY_MODULE   {"FROM_LAZY_MODULE",   28}; // bool (sparse)
inline constexpr Key SOURCE_FILE        {"SOURCE_FILE",        29}; // Varchar
inline constexpr Key IMPL_TYPE_PARAMS   {"IMPL_TYPE_PARAMS",   30}; // Array<RelPtr<fn_tparam sub-map>>
inline constexpr Key IMPL_TARGET_PATTERN{"IMPL_TARGET_PATTERN",31}; // RelPtr<LogosType>
inline constexpr Key WHERE_TYPE_BOUNDS  {"WHERE_TYPE_BOUNDS",  32}; // Array<RelPtr<wherebound sub-map>>
inline constexpr Key IS_TEST            {"IS_TEST",            33}; // bool (sparse)
inline constexpr Key SHOULD_PANIC       {"SHOULD_PANIC",       34}; // bool (sparse)
inline constexpr Key IGNORED            {"IGNORED",            35}; // bool (sparse)
inline constexpr Key SHOULD_PANIC_MSG   {"SHOULD_PANIC_MSG",   36}; // Varchar
inline constexpr Key BODY_EXTERNAL_REF  {"BODY_EXTERNAL_REF",  37}; // ExternalRef Pod niche (sparse: omit when invalid)
inline constexpr Key IS_MACRO_HOOK      {"IS_MACRO_HOOK",      38}; // bool (sparse) — #[fn_macro]/#[token_macro] compiler-invoked hook; excluded from ABI-pub surface
// UnitGraph §1.2: the compile UNIT this function was DECLARED into, carried
// from the emitter (or, for an ordinary source fn, from its file). Sparse and
// DELIBERATELY NOT COPIED BY MONO: presence == "an emitter/source declared this
// function's owner", absence == "a mono clone, whose owner is DERIVED from its
// referrers" (§1.3). That absence is the mechanism, not an omission — it is how
// a declared function is told apart from a synthesized instance without parsing
// a mangled name. See unit_graph.hpp.
inline constexpr Key UNIT_KEY           {"UNIT_KEY",           39}; // Varchar (sparse)
// ADR 0028 (#423): the DECLARED return type of a monomorphised function, before
// type-parameter substitution. The borrow checker relates a call's result to
// its arguments by the signature as written (Rust's elision applies to the
// lifetimes written in the signature, never to ones a type argument brings).
// Absent on functions that were never generic.
inline constexpr Key DECL_RET_TYPE      {"DECL_RET_TYPE",      40}; // RelPtr<LogosType> (sparse)
// A body-less `$traitdecl$` signature: the trait method it declares,
// `<trait identity>::<method>` (the identity as a bound's TB_IDENTITY spells
// it). The borrow checker finds a type parameter's method by it, not by
// recomposing the declaration's name.
inline constexpr Key TRAITDECL_OF       {"TRAITDECL_OF",       41}; // Varchar (sparse)
// A mono INSTANCE of a generic template loaded from a precompiled binary
// module: the template was borrow-checked generically when its library was
// built (the pre-mono pass), as rustc checks a generic once. Not set for a
// variadic instance (a pack is checkable only once expanded).
inline constexpr Key INSTANCE_OF_BINARY {"INSTANCE_OF_BINARY", 42}; // bool (sparse)
// A method's own `where P: Trait` bounds, per subject parameter — the subject
// may be an IMPL-level parameter, which TYPE_PARAMS / IMPL_TYPE_PARAMS do not
// carry the method's bounds for. Read by the borrow checker's template pass
// (what a call on `P` resolves to); mono does not gate on it.
inline constexpr Key WHERE_PARAM_BOUNDS {"WHERE_PARAM_BOUNDS", 43}; // Array<RelPtr<fn_tparam sub-map>> (sparse)
// The function's solved inference variables (`?iN`, `?lK`) as (name, type)
// param sub-maps: the solutions ride WITH the body, so a template loaded from a
// precompiled module is instantiated with them (LProgram::infer_substs does not
// cross a module boundary).
inline constexpr Key INFER_SUBSTS       {"INFER_SUBSTS",       44}; // Array<RelPtr<param sub-map>> (sparse)
// A mono instance's template: the L-IR name of the function it was cloned
// from (the first template, for a clone of a clone). An impl's METHOD_SYMBOLS
// name templates; this is how an instance is found by the impl item it is.
inline constexpr Key ORIGIN             {"ORIGIN",             45}; // Varchar (sparse)
// ADR 0029 S3.1: a closure literal's body as a function. CLOSURE_OF names the
// function the literal sits in; its parameters lead with the captures
// (P_CAPTURE_MODE set), then the literal's own.
inline constexpr Key CLOSURE_OF         {"CLOSURE_OF",         46}; // Varchar (sparse)
inline constexpr Key CLOSURE_RET_TIED   {"CLOSURE_RET_TIED",   47}; // bool (sparse)
inline constexpr Key CLOSURE_RET_TIED_MASK {"CLOSURE_RET_TIED_MASK", 51}; // i64 (sparse): CL_RET_TIED_MASK
// ADR 0029 S3.2 R3: the literal's captures (param sub-maps: name — for
// diagnostics only, type, P_CAPTURE_MODE, P_CAPTURE_REPR), in env field order.
// The body reaches them through its env parameter, never by name.
inline constexpr Key CLOSURE_CAPTURES   {"CLOSURE_CAPTURES",   48}; // Array<param sub-map> (sparse)
// The variance sema's fixpoint gives each parameter (an enum's): one char per
// type parameter, then '|', then one per lifetime parameter — 'b' bivariant,
// 'c' co-, 'x' contra-, 'i' invariant. The borrow checker reads it rather than
// re-deriving it.
inline constexpr Key VARIANCES {"VARIANCES", 49};  // Varchar (sparse)
// A method's impl header lifetimes as its `Self` spells them (`['q]` for a
// method of `impl<'q> E<'q>`): a literal or binding written `Self` carries
// them, and they are free regions of the body.
inline constexpr Key IMPL_LIFETIMES {"IMPL_LIFETIMES", 50};  // Array<Varchar> (sparse) — Func
// ADR 0041: a local's type names an opaque return type, so the body is also
// borrow-checked before mono, where the opaque type is not revealed.
// A mono instance's `F: Fn*(..) -> R` bounds, which it loses with its type parameters: param
// sub-maps, name `F` (then `:b` per `for<'b>` binder), type the bound's signature as written, `fn(A, B) -> R`. Also, with no type,
// `!T`: a type parameter no bound relates (lir_view::bounds_relate_type_param). The slot
// VARIANTS has on an Enum.
inline constexpr Key FN_BOUND_RETS {"FN_BOUND_RETS", 12};  // Array<param sub-map> (sparse) — Func
inline constexpr Key MENTIONS_OPAQUE {"MENTIONS_OPAQUE", 10};  // bool (sparse) — Func; the slot ZONED2 has on an Enum (the key space is full)
// ADR 0044 D1: the code-generation hints, a bitset (FnHint); the slot BACKING_TYPE has on an Enum.
inline constexpr Key FN_HINTS {"FN_HINTS", 14};  // i64 (sparse) — Func
enum FnHint : int64_t { HintInline = 1, HintAlways = 2, HintNever = 4, HintCold = 8, HintMustUse = 16,
                        HintNoImplicitAutorefs = 32,     // `#[rustc_no_implicit_autorefs]`
                        HintWeak = 64,                   // `#[linkage = "weak"]`: a weak definition
                        HintOverWeak = 128,              // defines a bare symbol an archive defines weakly: emitted
                        HintIntrinsic = 256,             // `#[rustc_intrinsic]`: codegen expands the call (no call)
                        HintCrossCrate = 512 };          // ADR 0044 D7: body published as `#[inline]`'s, no inlinehint
} // namespace decl_keys

// Function PARAM sub-map keys (own small key space — distinct map schema).
namespace param_keys {
inline constexpr Key P_NAME          {"P_NAME",          1};  // Varchar
inline constexpr Key P_TYPE          {"P_TYPE",          2};  // RelPtr<LogosType>
inline constexpr Key P_IS_VARIADIC   {"P_IS_VARIADIC",   3};  // bool (sparse)
inline constexpr Key P_SLOT          {"P_SLOT",          5};  // i64 (sparse: omit when 0xFFFFFFFF)
inline constexpr Key P_DECL_TYPE     {"P_DECL_TYPE",     6};  // RelPtr<LogosType> (sparse) — see DECL_RET_TYPE
inline constexpr Key P_CAPTURE_MODE  {"P_CAPTURE_MODE",  7};  // i64 (sparse): a closure body's capture, its CAPTURE_MODES value
inline constexpr Key P_CAPTURE_REPR  {"P_CAPTURE_REPR",  8};  // i64 (sparse): its CAPTURE_FIELD_REPRS value
inline constexpr Key P_IS_ENV        {"P_IS_ENV",        9};  // bool (sparse): a closure body's env parameter
} // namespace param_keys

// Function TYPE_PARAM sub-map keys (own space; richer than enum's — carries
// bounds + const + default, all read by mono/sema bound-checking).
namespace fn_tparam_keys {
inline constexpr Key FTP_NAME              {"FTP_NAME",              1};  // Varchar
inline constexpr Key FTP_IS_VARIADIC       {"FTP_IS_VARIADIC",       2};  // bool (sparse)
inline constexpr Key FTP_IS_CONST          {"FTP_IS_CONST",          3};  // bool (sparse)
inline constexpr Key FTP_CONST_TYPE        {"FTP_CONST_TYPE",        4};  // RelPtr<LogosType>
inline constexpr Key FTP_DEFAULT_TYPE      {"FTP_DEFAULT_TYPE",      5};  // RelPtr<LogosType>
inline constexpr Key FTP_BOUNDS            {"FTP_BOUNDS",            6};  // Array<RelPtr<tbound sub-map>>
inline constexpr Key FTP_LIFETIME_OUTLIVES {"FTP_LIFETIME_OUTLIVES", 7};  // Array<Varchar>
} // namespace fn_tparam_keys

// TraitBound sub-map keys (own space) — element schema of FTP_BOUNDS.
namespace fn_tbound_keys {
inline constexpr Key TB_TRAIT_NAME   {"TB_TRAIT_NAME",   1};  // Varchar
inline constexpr Key TB_TYPE_ARGS    {"TB_TYPE_ARGS",    2};  // Array<RelPtr<LogosType>>
inline constexpr Key TB_HRTB_BINDERS {"TB_HRTB_BINDERS", 3};  // Array<Varchar> — for<'a> binders
// The bound's trait IDENTITY (`pkg::Trait`, always qualified), captured in the
// scope the bound was WRITTEN. Sparse; readers fall back to TB_TRAIT_NAME.
inline constexpr Key TB_IDENTITY     {"TB_IDENTITY",     4};  // Varchar (sparse)
// `Tr<Name = X>`: the associated-type equalities, names and types in step.
inline constexpr Key TB_ASSOC_NAMES  {"TB_ASSOC_NAMES",  5};  // Array<Varchar> (sparse)
inline constexpr Key TB_ASSOC_TYPES  {"TB_ASSOC_TYPES",  6};  // Array<RelPtr<LogosType>> (sparse)
// `Fn*(..) -> R`: R as written (the borrow checker reads its named lifetimes).
inline constexpr Key TB_FN_RET       {"TB_FN_RET",       7};  // RelPtr<LogosType> (sparse)
// `Fn*(A, B) -> R`: A, B as written (the borrow checker relates a call's arguments
// to its result by the regions they share with R).
inline constexpr Key TB_FN_PARAMS    {"TB_FN_PARAMS",    8};  // Array<RelPtr<LogosType>> (sparse)
// `Tr<'x, ..>`: the bound's lifetime arguments as written (`x`, no quote) — the borrow checker binds a
// trait method's lifetimes through them, and a caller's argument at the bounded parameter to them.
inline constexpr Key TB_LIFETIME_ARGS {"TB_LIFETIME_ARGS", 9}; // Array<Varchar> (sparse)
} // namespace fn_tbound_keys

// where_type_bounds sub-map keys (own space) — pair (subject type, trait name).
namespace fn_wherebound_keys {
inline constexpr Key WB_TYPE  {"WB_TYPE",  1};  // RelPtr<LogosType>
inline constexpr Key WB_TRAIT {"WB_TRAIT", 2};  // Varchar
} // namespace fn_wherebound_keys

// Enum VARIANT sub-map keys (own small key space — distinct map schema).
namespace variant_keys {
inline constexpr Key V_NAME         {"V_NAME",         1};  // Varchar
inline constexpr Key V_DISC         {"V_DISC",         2};  // i64
inline constexpr Key V_PAYLOAD_TYPES{"V_PAYLOAD_TYPES",3};  // Array<RelPtr<LogosType>>
inline constexpr Key V_IS_VARIADIC  {"V_IS_VARIADIC",  4};  // bool (sparse)
inline constexpr Key V_FIELD_NAMES  {"V_FIELD_NAMES",  5};  // Array<Varchar> (sparse): a struct-shape variant's field names
} // namespace variant_keys

// Enum TYPE_PARAM sub-map keys (own small key space). Only the fields READ
// post-construction off an enum template are stored (name + is_variadic);
// bounds/is_const/const_type/default_type are NOT read for enums (verified).
namespace enum_tparam_keys {
inline constexpr Key TP_NAME        {"TP_NAME",        1};  // Varchar
inline constexpr Key TP_IS_VARIADIC {"TP_IS_VARIADIC", 2};  // bool (sparse)
inline constexpr Key TP_BOUNDS      {"TP_BOUNDS",      3};  // Array<RelPtr<tbound sub-map>> (sparse; ADR 0059 R1a)
} // namespace enum_tparam_keys

// ── LStructDef (Code::Struct) decl keys — OWN key space ─────────────────────
// Struct is a distinct map schema; decl_keys already reaches 37 and a
// TinyObjectMap presence bitmap only holds key codes 0..51, so struct gets its
// own namespace restarting at 1 (codes never collide across distinct schemas).
namespace struct_keys {
inline constexpr Key NAME              {"NAME",              1};  // Varchar
inline constexpr Key PKG               {"PKG",               2};  // Varchar — declaring package
inline constexpr Key DOC               {"DOC",               3};  // Varchar — outer doc-comment
inline constexpr Key TYPE_PARAMS       {"TYPE_PARAMS",       4};  // Array<RelPtr<fn_tparam sub-map>> (REUSE fn_tparam schema)
inline constexpr Key LIFETIME_PARAMS   {"LIFETIME_PARAMS",   5};  // Array<Varchar>
inline constexpr Key LIFETIME_OUTLIVES {"LIFETIME_OUTLIVES", 6};  // Array<Varchar> flat pairs (2i=long, 2i+1=short)
inline constexpr Key FIELDS            {"FIELDS",            7};  // Array<RelPtr<field sub-map>>
inline constexpr Key METHODS           {"METHODS",           8};  // Array<RelPtr<func decl map>> (each = a FunctionView.addr())
inline constexpr Key TYPE_CODE         {"TYPE_CODE",         9};  // i64 (sparse: omit when 0)
inline constexpr Key TYPE_HASH         {"TYPE_HASH",         10}; // Varchar (23 raw bytes; omit when all-zero)
inline constexpr Key IS_PUB            {"IS_PUB",            11}; // bool (sparse)
inline constexpr Key IS_ZONED          {"IS_ZONED",          12}; // bool (sparse)
inline constexpr Key IS_DATA_PLAIN     {"IS_DATA_PLAIN",     13}; // bool (ALWAYS emitted — defaults true)
inline constexpr Key FROM_BINARY_MODULE{"FROM_BINARY_MODULE",14}; // bool (sparse)
inline constexpr Key IS_DST            {"IS_DST",            15}; // bool (sparse)
inline constexpr Key SELF_DESCRIBING   {"SELF_DESCRIBING",   16}; // bool (sparse)
inline constexpr Key REL_PTR           {"REL_PTR",           17}; // bool (sparse)
inline constexpr Key BORROW_CARRYING   {"BORROW_CARRYING",   18}; // bool (sparse)
inline constexpr Key NON_NULL          {"NON_NULL",          19}; // bool (sparse)
inline constexpr Key ZONE_MUT          {"ZONE_MUT",          20}; // bool (sparse)
inline constexpr Key ZONED2            {"ZONED2",            21}; // bool (sparse)
inline constexpr Key IS_UNION          {"IS_UNION",          22}; // bool (sparse)
inline constexpr Key REPR_TRANSPARENT  {"REPR_TRANSPARENT",  23}; // bool (sparse)
inline constexpr Key IS_ANNOTATION_TYPE{"IS_ANNOTATION_TYPE",24}; // bool (sparse)
inline constexpr Key ANNOTATIONS       {"ANNOTATIONS",       25}; // Array<RelPtr<annot sub-map>>
inline constexpr Key IS_SPECIALIZATION {"IS_SPECIALIZATION", 26}; // bool (sparse)
inline constexpr Key SPEC_PATTERNS     {"SPEC_PATTERNS",     27}; // Array<RelPtr<LogosType>>
// #123 — `#[no_auto_drop]`. Sema honoured it in `has_droppable_fields` only,
// which answers whether the CONTAINER drops at all; the flag never reached LIR,
// so mlir-gen's recursive field walk had no way to ask and dropped a suppressed
// field whenever ANY sibling made the container droppable.
inline constexpr Key NO_AUTO_DROP      {"NO_AUTO_DROP",      28}; // bool (sparse)
// A struct's parameter variances, as decl_keys::VARIANCES.
inline constexpr Key VARIANCES {"VARIANCES", 29};  // Varchar (sparse)
// ADR 0065 W6: a schema's declaration, for its type document's key 11 (and the
// ABI spec's `wschema` record). SCHEMA_CODE is the instance's wire code (mono
// folds a generic instance's arguments in); SCHEMA_FIELDS the declared fields.
inline constexpr Key IS_SCHEMA     {"IS_SCHEMA",     30};  // bool (sparse)
inline constexpr Key SCHEMA_CODE   {"SCHEMA_CODE",   31};  // i64 (sparse)
inline constexpr Key SCHEMA_FIELDS {"SCHEMA_FIELDS", 32};  // Array<RelPtr<schema_field sub-map>>
} // namespace struct_keys

// SCHEMA_FIELDS element keys (own space). Schema code Count+18. ADR 0065 W6.
namespace schema_field_keys {
inline constexpr Key SF_NAME     {"SF_NAME",     1};  // Varchar
inline constexpr Key SF_KEY      {"SF_KEY",      2};  // i64 — the TOM key (wire code) 0..51
inline constexpr Key SF_TYPE     {"SF_TYPE",     3};  // RelPtr<LogosType>
inline constexpr Key SF_DECLARED {"SF_DECLARED", 4};  // i64 (sparse): 1 = `#[default]`, 2 = `#[retired]`
inline constexpr Key SF_DEFAULT  {"SF_DEFAULT",  5};  // Varchar (sparse): a `#[default]`'s value, encoded `i:`/`f:`/`b:`/`s:` (encode_schema_default)
} // namespace schema_field_keys
inline constexpr uint64_t SCHEMA_FIELD_SUBMAP = 18;   // stmt::Count + 18

// LStructDef FIELD sub-map keys (own space — element schema of FIELDS).
namespace field_keys {
inline constexpr Key F_NAME        {"F_NAME",        1};  // Varchar
inline constexpr Key F_TYPE        {"F_TYPE",        2};  // RelPtr<LogosType>
inline constexpr Key F_IS_VARIADIC {"F_IS_VARIADIC", 3};  // bool (sparse)
inline constexpr Key F_DOC         {"F_DOC",         4};  // Varchar (sparse)
inline constexpr Key F_VIS_RESTRICTED {"F_VIS_RESTRICTED", 5};  // bool (sparse): not `pub`
inline constexpr Key F_VIS_SCOPE   {"F_VIS_SCOPE",   6};  // Varchar (sparse): the restricted scope
} // namespace field_keys

// LAnnotationInstance sub-map keys (own space — element schema of ANNOTATIONS).
namespace annot_keys {
inline constexpr Key A_NAME {"A_NAME", 1};  // Varchar — annotation datatype name
inline constexpr Key A_PKG  {"A_PKG",  2};  // Varchar — declaring package
inline constexpr Key A_FQN  {"A_FQN",  3};  // Varchar — resolved fully-qualified name
inline constexpr Key A_KV   {"A_KV",   4};  // Array<RelPtr<annkv sub-map>>
} // namespace annot_keys

// LAnnotationInstance KV-pair sub-map keys (own space — element schema of A_KV).
namespace annkv_keys {
inline constexpr Key KV_NAME  {"KV_NAME",  1};  // Varchar — field name
inline constexpr Key KV_VALUE {"KV_VALUE", 2};  // RelPtr<annval sub-map>
} // namespace annkv_keys

// LAnnotationValue sub-map keys (own space; RECURSIVE via AV_ARR). Reader keys
// off AV_KIND to decide which value field(s) are populated.
namespace annval_keys {
inline constexpr Key AV_KIND         {"AV_KIND",         1};  // i64 — LAnnotationValue::Kind
inline constexpr Key AV_I            {"AV_I",            2};  // i64 (Int / Bool)
inline constexpr Key AV_F            {"AV_F",            3};  // f64 (Float)
inline constexpr Key AV_S            {"AV_S",            4};  // Varchar (Str)
inline constexpr Key AV_ENUM_NAME    {"AV_ENUM_NAME",    5};  // Varchar (Enum)
inline constexpr Key AV_ENUM_VARIANT {"AV_ENUM_VARIANT", 6};  // Varchar (Enum)
inline constexpr Key AV_ARR          {"AV_ARR",          7};  // Array<RelPtr<annval sub-map>> (Array — RECURSIVE)
} // namespace annval_keys

// ── LTraitDef (Code::Trait) decl keys — OWN key space ────────────────────────
namespace trait_keys {
inline constexpr Key NAME                {"NAME",                1};  // Varchar
inline constexpr Key PKG                 {"PKG",                 2};  // Varchar
inline constexpr Key DOC                 {"DOC",                 3};  // Varchar
inline constexpr Key TYPE_PARAMS         {"TYPE_PARAMS",         4};  // Array<Varchar> — PLAIN names (not fn_tparam)
inline constexpr Key TAG_DISPATCH_SYSTEM {"TAG_DISPATCH_SYSTEM", 5};  // Varchar
inline constexpr Key TYPE_CODE           {"TYPE_CODE",           6};  // i64 (sparse: omit when 0)
inline constexpr Key IS_AUTO             {"IS_AUTO",             7};  // bool (sparse)
inline constexpr Key ASSOC_TYPES         {"ASSOC_TYPES",         8};  // Array<RelPtr<assoc_type sub-map>>
inline constexpr Key METHODS             {"METHODS",             9};  // Array<RelPtr<trait_method sub-map>>
inline constexpr Key SUPERTRAITS         {"SUPERTRAITS",         10}; // Array<Varchar>
inline constexpr Key VTABLE_METHOD_ORDER {"VTABLE_METHOD_ORDER", 11}; // Array<Varchar> flat pairs (2i=owner, 2i+1=method)
inline constexpr Key UPCAST_SUPERTRAITS  {"UPCAST_SUPERTRAITS",  12}; // Array<Varchar>
// ADR 0057 D4: per VTABLE_METHOD_ORDER slot, "v" when its receiver is a handle by value
// (`self: Box<Self>`: the call passes the handle), "r" when it is `&` / `&mut` / raw (the data pointer).
inline constexpr Key VTABLE_SLOT_RECV    {"VTABLE_SLOT_RECV",    13}; // Array<Varchar>
} // namespace trait_keys

// LAssocTypeDef sub-map keys (own space — element schema of ASSOC_TYPES).
namespace assoc_type_keys {
inline constexpr Key AT_NAME   {"AT_NAME",   1};  // Varchar
inline constexpr Key AT_BOUNDS {"AT_BOUNDS", 2};  // Array<RelPtr<tbound sub-map>> (REUSE fn_tbound)
inline constexpr Key AT_DOC    {"AT_DOC",    3};  // Varchar
} // namespace assoc_type_keys

// LTraitMethodSig sub-map keys (own space — element schema of trait METHODS).
// Params are intentionally NOT lowered for trait sigs (may contain Self).
namespace trait_method_keys {
inline constexpr Key TM_NAME     {"TM_NAME",     1};  // Varchar
inline constexpr Key TM_RET_TYPE {"TM_RET_TYPE", 2};  // RelPtr<LogosType>
inline constexpr Key TM_DOC      {"TM_DOC",      3};  // Varchar
} // namespace trait_method_keys

// ── LImplBlock (Code::Impl) decl keys — OWN key space ─────────────────────────
// Stage E: struct LImplBlock built directly via DeclBuilder; only the live
// (read-post-store) fields are schematized. The DEAD fields (is_unsafe, methods,
// doc, trait_lifetime_args) are NOT mirrored.
namespace impl_keys {
inline constexpr Key TRAIT_NAME           {"TRAIT_NAME",           1};  // Varchar
inline constexpr Key TARGET_TYPE          {"TARGET_TYPE",          2};  // Varchar
inline constexpr Key IS_BLANKET           {"IS_BLANKET",           3};  // bool (sparse)
inline constexpr Key IS_NEGATIVE          {"IS_NEGATIVE",          4};  // bool (sparse)
inline constexpr Key BOUND_TRAIT          {"BOUND_TRAIT",          5};  // Varchar
inline constexpr Key EXTRA_BOUNDS         {"EXTRA_BOUNDS",         6};  // Array<Varchar>
inline constexpr Key TARGET_TYPEREF       {"TARGET_TYPEREF",       7};  // RelPtr<LogosType>
inline constexpr Key TRAIT_TYPE_ARGS      {"TRAIT_TYPE_ARGS",      8};  // Array<RelPtr<LogosType>>
inline constexpr Key ASSOC_TYPES          {"ASSOC_TYPES",          9};  // Array<RelPtr<assoc_entry sub-map>>
inline constexpr Key PRIMARY_ASSOC_EQS    {"PRIMARY_ASSOC_EQS",    10}; // Array<RelPtr<assoc_entry sub-map>>
inline constexpr Key EXTRA_ASSOC_EQS      {"EXTRA_ASSOC_EQS",      11}; // Array<RelPtr<extra_eq sub-map>>
inline constexpr Key IMPL_TYPE_PARAMS     {"IMPL_TYPE_PARAMS",     12}; // Array<RelPtr<fn_tparam sub-map>>
inline constexpr Key IMPL_LIFETIME_PARAMS {"IMPL_LIFETIME_PARAMS", 13}; // Array<Varchar>
inline constexpr Key LIFETIME_OUTLIVES    {"LIFETIME_OUTLIVES",    14}; // Array<Varchar> flat pairs (2i=long, 2i+1=short)
// const-length-overhaul: this impl's ASSOC-CONST VALUES (name → ctfe'd i64),
// so mono can resolve a compile-time `C::CONST` projection in a length /
// const-arg once C binds to a concrete type. The value-position projection uses
// the `__kassoc_` accessor FUNCTION; a length needs the raw number, which mono
// has no other way to reach (module/assoc const values live only in sema).
inline constexpr Key ASSOC_CONSTS         {"ASSOC_CONSTS",         15}; // Array<RelPtr<assoc_const sub-map>>
// Trait IDENTITY (not spelling) for this impl: the sema traits_ registry key
// the impl's trait name resolved to in the impl's own scope — the bare name for
// a trait that owns the bare slot, or `pkg::Name` for a same-name trait that a
// B-mv-02 collision pushed under its package-qualified key. TRAIT_NAME above is
// the SPELLING at the impl site and stays bare; two traits spelled `Hash`
// collide there and are distinct here. Mono keys its fact table by this.
// Sparse: absent on impls emitted by older front-ends / when unresolved, in
// which case readers fall back to TRAIT_NAME (the pre-canonical behaviour).
inline constexpr Key CANONICAL_TRAIT      {"CANONICAL_TRAIT",      16}; // Varchar (sparse)
// The IMPL-REGISTRY IDENTITY of this impl's trait: `pkg::Trait`, ALWAYS
// package-qualified. ⚠ NOT the same thing as CANONICAL_TRAIT above, which is the
// sema traits_ REGISTRY key and is BARE for whichever homonym owns the bare
// slot — the same string every other homonym's impl carries as its raw alias.
// Mono keys its fact table by THIS one, so two `Hash` traits cannot answer for
// each other. Sparse: absent from archives emitted by older front-ends, in
// which case readers fall back to CANONICAL_TRAIT and then TRAIT_NAME, i.e. the
// pre-identity behaviour rather than a lost impl.
inline constexpr Key IDENTITY_TRAIT       {"IDENTITY_TRAIT",       17}; // Varchar (sparse)
// Identity twins of BOUND_TRAIT / EXTRA_BOUNDS for a BLANKET impl's own bounds
// (`impl<T: Hash> Marker for T`). Without these the bound reaches mono as raw
// text and mono admits whichever homonym's concretes are filed under it.
inline constexpr Key IDENTITY_BOUND_TRAIT {"IDENTITY_BOUND_TRAIT", 18}; // Varchar (sparse)
inline constexpr Key IDENTITY_EXTRA_BOUNDS{"IDENTITY_EXTRA_BOUNDS",19}; // Array<Varchar> (sparse)
// The impl's OWN package — the `package` of the source file the `impl` block was
// written in, not the trait's and not the target type's. Two packages of one
// module may each declare a same-named trait AND a same-named target, so
// `TRAIT_NAME + "::" + TARGET_TYPE` is not an identity; this is the fact that
// separates them. TARGET_TYPEREF above cannot serve: it is deliberately null for
// the concrete non-generic impls, which is exactly this case. Sparse: absent on
// package-less compiles and on older archives, where readers fall back to the
// bare-key behaviour rather than losing the impl.
inline constexpr Key IMPL_PKG             {"IMPL_PKG",             20}; // Varchar (sparse)
// The TARGET's identity, `pkg::Name`, for an impl of the `Drop` lang item on a
// nominal type: the borrow checker's "its owner implements Drop" asks it, and
// TARGET_TYPE is a spelling two same-named types share. Sparse.
inline constexpr Key IDENTITY_TARGET      {"IDENTITY_TARGET",      21}; // Varchar (sparse)
// ADR 0030 S8 row 6: the symbols of this impl's methods — the ones written in
// the block and the trait defaults materialized for it. A trait item is
// resolved as "the method of the impl of Trait for Self" by reading this list,
// never by composing `<Self>__<method>`. Sparse: absent on older archives.
inline constexpr Key METHOD_SYMBOLS       {"METHOD_SYMBOLS",       22}; // Array<Varchar> (sparse)
// ADR 0030 S9 row 3: the impl's Self as a type — a pattern over its generics,
// a bare generic for a blanket impl — for EVERY impl (TARGET_TYPEREF is null
// for a plain nominal target). Logos's `impl … for str` is `&[u8]`'s. Sparse:
// absent on older archives.
inline constexpr Key SELF_TYPE            {"SELF_TYPE",            23}; // RelPtr<LogosType> (sparse)
} // namespace impl_keys

// assoc_entry sub-map keys (own space — element of ASSOC_TYPES / PRIMARY_ASSOC_EQS
// / extra_eq's EE_EQS). Maps an assoc-type NAME → its TYPE. Schema code Count+15.
namespace assoc_entry_keys {
inline constexpr Key AE_NAME {"AE_NAME", 1};  // Varchar
inline constexpr Key AE_TYPE {"AE_TYPE", 2};  // RelPtr<LogosType>
// A generic associated type's own type parameters (`type Ptr<U> = HRel<U>`'s U),
// in declaration order. Sparse: absent for a non-generic item.
inline constexpr Key AE_PARAMS {"AE_PARAMS", 3};  // Array<Varchar> (sparse)
// ... and its own lifetime parameters (`type View<'s> = &'s str`'s 's), which
// a projection's lifetime arguments rename (`DT::View<'static>`). Sparse.
inline constexpr Key AE_LT_PARAMS {"AE_LT_PARAMS", 4};  // Array<Varchar> (sparse)
} // namespace assoc_entry_keys

// extra_eq sub-map keys (own space — element of EXTRA_ASSOC_EQS). Schema Count+16.
namespace extra_eq_keys {
inline constexpr Key EE_TRAIT {"EE_TRAIT", 1};  // Varchar
inline constexpr Key EE_EQS   {"EE_EQS",   2};  // Array<RelPtr<assoc_entry sub-map>>
} // namespace extra_eq_keys

// assoc_const sub-map keys (own space — element of impl_keys::ASSOC_CONSTS).
// Maps an assoc-const NAME → its ctfe'd i64 VALUE. Schema code Count+17.
namespace assoc_const_keys {
inline constexpr Key AC_NAME  {"AC_NAME",  1};  // Varchar
inline constexpr Key AC_VALUE {"AC_VALUE", 2};  // i64
} // namespace assoc_const_keys

// ── Pattern sparse keys ───────────────────────────────────────────────────

namespace pat_keys {
// Identifiers
inline constexpr Key NAME              {"NAME",             0};   // Varchar (PatWild, PatRefBind, PatAt)
inline constexpr Key ENUM_NAME         {"ENUM_NAME",        1};   // Varchar
inline constexpr Key VARIANT           {"VARIANT",          2};   // Varchar
inline constexpr Key STRUCT_NAME       {"STRUCT_NAME",      3};   // Varchar
inline constexpr Key FIELD_NAME        {"FIELD_NAME",       4};   // Varchar (PatFieldBinding mirror)

// Scalars
inline constexpr Key DISC              {"DISC",             5};   // i64
inline constexpr Key INT_VALUE         {"INT_VALUE",        6};   // i64 (PatInt)
inline constexpr Key BOOL_VALUE        {"BOOL_VALUE",       7};   // u8 (PatBool)
inline constexpr Key LO                {"LO",               8};   // i64 (PatRange)
inline constexpr Key HI                {"HI",               9};   // i64 (PatRange)

// Bindings (PatVariantData / PatTuple)
inline constexpr Key BINDINGS          {"BINDINGS",        10};   // Array<Varchar>
inline constexpr Key BINDING_TYPES     {"BINDING_TYPES",   11};   // Array<RelPtr<LogosType>>

// Sub-patterns
inline constexpr Key SUBS              {"SUBS",            12};   // Array<RelPtr<Pattern>> (PatTuple, PatOr alts)
inline constexpr Key SUB               {"SUB",             13};   // Array<RelPtr<Pattern>> (PatAt/PatRefPat 0..1, PatFieldBinding 0..1)
inline constexpr Key FIELDS            {"FIELDS",          14};   // Array<RelPtr<PatFieldBinding-mirror>>
inline constexpr Key PREFIX            {"PREFIX",          15};   // Array<RelPtr<Pattern>> (PatSlice)
inline constexpr Key REST              {"REST",            16};   // Array<RelPtr<Pattern>> (0|1, PatSlice)
inline constexpr Key SUFFIX            {"SUFFIX",          17};   // Array<RelPtr<Pattern>>
inline constexpr Key INNER             {"INNER",           18};   // Array<RelPtr<Pattern>> (PatRefPat, exactly 1)

// Flags
inline constexpr Key HAS_REST          {"HAS_REST",        19};   // u8 (PatStruct)
inline constexpr Key IS_MUT            {"IS_MUT",          20};   // u8 (PatRefBind, PatRefPat)

// Type fields
inline constexpr Key BIND_TYPE         {"BIND_TYPE",       21};   // RelPtr<LogosType> (PatRefBind)
inline constexpr Key TYPE              {"TYPE",            22};   // RelPtr<LogosType> (PatAt)
inline constexpr Key BIND_SLOTS        {"BIND_SLOTS",      23};   // Array<u32> — Phase-1 dense slots, parallel to BINDINGS (0xFFFFFFFF = none, e.g. `_`)
inline constexpr Key BIND_SLOT         {"BIND_SLOT",       24};   // u32 — Phase-1 dense slot for single-name patterns (Wild/At/RefBind)

// A RANGE BOUND IS AS WIDE AS THE SCRUTINEE. LO/HI hold the LOW 64 bits;
// these hold the HIGH 64. Absent ⇒ the bound is the sign-extension of LO/HI,
// which is what every sub-128-bit scrutinee produces — so the keys cost
// nothing outside i128/u128 and `PatRangeView` reconstructs the same value
// either way. Reading LO alone TRUNCATED an i128 bound and still compiled: the
// test then covered the wrong range and the answer was silently wrong.
inline constexpr Key LO_HI             {"LO_HI",           25};   // i64 (PatRange, high half)
inline constexpr Key HI_HI             {"HI_HI",           26};   // i64 (PatRange, high half)

// ── THE BINDING MODE IS A CARRIED FACT, NOT A TYPE-SHAPE GUESS ────────────
// Parallel to BINDINGS on PatVariantData:
//   0  by value
//   1  `ref`                     2  `ref mut`             (the keyword, written)
//   3  default-mode shared ref   4  default-mode mut ref  (RFC 2005 ergonomics)
// Sema is the only place that KNOWS this — `Opt::Some(ref r)` and `enum E {
// V(&i64) }` matched as `E::V(p)` produce the SAME binding type (`&i64` vs
// `&i64`), so the type cannot tell a by-reference binding from a by-value copy
// of a stored reference, and a borrow rule keyed on the type would refuse the
// second. Absent ⇒ every binding is by value, which is the pre-existing
// reading and the permissive one.
//
// ⚠ 1/2 AND 3/4 ARE NOT INTERCHANGEABLE, and they are kept apart HERE rather
// than collapsed, because the PLACE they name differs. A written `ref` names
// the scrutinee place exactly as spelled: over `a1: &i64`, `ref b0` binds
// `&&i64` — a borrow OF THE LOCAL `a1`. A default-mode binding exists only
// because the scrutinee was AUTO-DEREFERENCED, so it names a place under
// `*cur`, one deref beyond anything a place walk over the scrutinee
// expression can reach. Recording the second on the local is what refused
// `match cur { List::Cons(v, rest) => { cur = &**rest; } }` (tests/spec/pass/
// type_3, type_8) — a legal list walk, since assigning the LOCAL cannot
// invalidate a borrow of its POINTEE.
inline constexpr Key BINDING_REF_MODES {"BINDING_REF_MODES",27};   // Array<u32> parallel to BINDINGS
// PatAt's binding mode: absent / 0 by value, 1 `ref n @ sub`, 2 `ref mut n @ sub`
// (the name binds the ADDRESS of the matched place; TYPE is then `&T` / `&mut T`).
inline constexpr Key AT_REF_MODE       {"AT_REF_MODE",      28};   // i64 (PatAt)
// PatStr: the literal as written (escapes undecoded, as a LitStr's value).
inline constexpr Key STR_VALUE         {"STR_VALUE",        29};   // Varchar (PatStr)
// PatFloatRange: LO / HI hold the bounds' f64 bit patterns (an open side is -inf / +inf);
// HI_EXCL marks an exclusive upper bound (`a..b`, `..b`).
inline constexpr Key HI_EXCL           {"HI_EXCL",          30};   // u8 (PatFloatRange)
} // namespace pat_keys

} // namespace logos::compiler::lir_schema
