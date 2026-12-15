# ADR 0029. A closure is a type: per-literal identity, captures in the type, and the body as an L-IR function

Status: IMPLEMENTED (checked). Accepted as direction
(User,: «делаем как в Rust. Заодно добавим замыкания в L-IR»).
Landed: S0 (82ebecfc9), S1 (e1bb1eb23), S2 (edfede5e4), S5a (decc456cf), S5b
(6102130f6), S3 (staged, User: S3.1 5d36ceb19 + 0c7e98c8b; S3.2
layout 57ec5b1ae + a47494cd0, rewrite R0 6e950c9af, R1+R2 0a427edc0 +
c423d11de, R3 f7ac9fe4b — D4 as written) and S4's substance (codegen emits
the body from its function, in its own function context, the env laid out
from the literal's record) and S6 (closure_kind_ and closure_kind_by_id_
deleted, #90 closed; D5 decided by User: an explicit bare
`|T| -> R` type argument takes its argument closure's type, an erased slot
meets any Fn-family bound). Scope: the closure model, from sema's type
minting to the L-IR's function list; the borrow checker and codegen are
consumers, not subjects. Slices S0-S6 below.

Superseded in part by ADR 0053: the `{fn_ptr, env_ptr}` pair and the env cell this ADR kept as the representation are gone (a closure is the struct of its captures), and D6 is reversed (one instance per closure type).

## Problem

**A closure's type in Logos is its REPRESENTATION, not its identity.**
`SemaChecker::make_closure_type(params, ret)` interns by SIGNATURE, so every
closure literal with the same params and return is literally the same type. That
is deliberate: `dyn Fn*` resolves to `Kind::Closure` too, because (sema.cpp, the
`DYN_TYPE` arm) "the trait-object layout for these matches the existing Closure
type exactly: `{fn_ptr, env_ptr}` for both". Logos therefore has ONE callable
type and it is the ERASED one — every closure is `dyn`-like at the type level.

In Rust a closure literal gets an anonymous NOMINAL type: a compiler-generated
struct whose fields are the captures. The Fn-family is which of Fn/FnMut/FnOnce
that type implements. `dyn Fn` is a separate erased form the author opts into.

Because the type carries no identity, facts that belong to a LITERAL live in
side tables keyed by `type_str`, i.e. by the signature:

| table | what it holds | how it is keyed |
|---|---|---|
| `closure_capture_env_` | capture types, for Send/Sync | UNION over same-signature literals |
| `closure_kind_` | the Fn-family | MAX over same-signature literals |
| `closure_kind_by_id_` | the Fn-family, per literal | a STRING closure id |

### What that has cost, measured

- **One literal's verdict answered for another.** `apply_val<F: Fn()->i64>(k)`
  was refused — "its body mutates a captured variable" — because an unrelated
  sibling `h` of the same signature mutates one. Deleting `h` admitted the same
  program. The imported witness
  (`unboxed-closures/call-through-ref-to-fn-bound-b158`) had been DISABLED in
  `tests/logos/CMakeLists.txt` with this as its ground, task #111.
- **#440, a live double free.** An `FnOnce` closure in a struct FIELD called
  twice frees its capture twice (`free(): double free detected`, exit 134). It
  reproduces on three carriers, including `f: dyn FnOnce() -> String` and
  `struct H<F> where F: FnOnce()` — Rust's own shape — so the family in the type
  is necessary and not sufficient.
- **#442 / #105**, both closed by S0: a closure in a generic function
  instantiated twice did not compile (`redefinition of symbol '__closure_0'`).
- **The Send/Sync answer came from a SIGNATURE, and it was wrong in BOTH
  directions** (measured 2026-09-20 against the committed binary, and the note
  in `sema_auto_trait.cpp` had claimed a union "cannot admit an unsound answer
  — only a stricter one"). Over-refusal: a `Send` literal beside a
  `*mut`-capturing sibling of the identical signature was refused, and deleting
  the sibling admitted the same program. Unsound admit: `fn take(b: Box<dyn
  Fn() -> i32>) { need_send(b) }` — a box that may hold a closure built in
  another package around a raw pointer — compiled when a trivial `move || x`
  appeared EARLIER in the same file and was refused when it did not, or when
  `take` was merely moved above it. A thread-safety verdict that turns on
  declaration order is not a stricter answer. Both are `tests/logos/{pass,fail}/
  closure_{send_not_from_sibling,dyn_send_needs_own_env}`.
- **The new borrow checker cannot see captures.** `borrow_bir.inc`: "Captures
  are not visible in the type: one origin stands for whatever the closure may
  hold." Every capture loan is indistinguishable once the closure value is
  copied, returned or passed.
- ⚠ **BUT NOT "MOST OF THE old_only DISAGREEMENTS", WHICH WAS WRONG.** The
  sentence below said so; a whole-corpus shadow census at `339b28757`
  (29 814 090 comparisons, 105 `old_only`, 123 `new_only`, 13 skips) refutes it:
  of the 104 distinct inputs carrying an `old_only`, **25 even CONTAIN a closure
  literal**, and containing one over-counts — the disagreeing function need not
  be the one with the closure. Only 5 carry a closure-explicit message (E0521,
  "borrowed data escapes the closure"). The three largest `old_only` classes are
  a dangling return-reference (21), `cannot borrow as mutable: has shared
  borrows` (14) and E0597 (14), none of them closure-shaped. So the lift is NOT
  the critical path to switching the verdict; it is worth doing for the reasons
  above, and it is worth doing AFTER the classes that are.
- **The body is not a function.** It is an OPEN TERM: it names the enclosing
  scope's variables, and nothing between sema and codegen binds them. Codegen
  closes it at MLIR time by GEP-ing each capture out of the env and writing the
  capture's NAME into its own scope map — and, for a narrow RFC-2229 capture,
  by materialising a fake root struct so the body's `root.field` chain works.
  Most of the new checker's `old_only` disagreements are closure-body
  diagnostics it therefore cannot produce.

## Decisions

D1. **A closure literal's type is its own type.** The identity rides
`const_val` (bits 21.. are free; 0-7 owning kind, 16 RAW_FAT, 18 DYN_MUT_BORROW,
19-20 FnFamily are taken) and enters `compute_type_uid`'s `case K::Closure:`,
which today hashes params and ret alone. `builder_equals_typeref` already
compares `const_val`, so the pool entries exist; only the UID collapses them.

D2. **The erased form stays, and becomes a COERCION.** `dyn Fn*` and a written
`|T| -> R` keep minting the identity-less type. A literal reaching such a slot
is an unsize-style coercion, which `types_compatible` must gain: it has NO
Closure→Closure arm today, and the 216 written closure-type surfaces in the
corpus meet literals only because the UID collapses them.

D3. **The type carries the captures.** This is what "as in Rust" means: the
closure type IS the env struct. It is what buys per-capture origins in BIR,
exact Send/Sync (the union degenerates to a singleton), and #440's remaining
carriers.

D4. **The body becomes an L-IR function**, with the env as its first parameter
and the free names rewritten to projections of it — the step codegen performs
today by name. Both checkers then see closure bodies for free.

D7. **The erased `dyn Fn*` STATES ITS FAMILY IN THE TYPE too** (2026-09-21).
D1 put a literal's family in `const_val`; a `dyn Fn*` kept stating it only as
the string in `trait_name`, so every reader that wanted the family compared a
bare entity name. Five such ladders entered the compiler during this arc and one
went stale, which is how #440's Rust-shaped carrier was called twice. There is
ONE spelling-to-family step now, at the `DYN_TYPE` mint where the spelling is
read off the syntax, and `closure_fn_family()` is the only reader. ⚠ It makes D2's
coercion arm LIVE for `dyn`: a slot that STATES a family takes only a literal
that fits it, so an `FnMut` literal into `dyn Fn` is refused, as in Rust. The
BOUND population is NOT consolidated by this — a bound's family is still its
trait NAME, in four hand copies, and #438's per-bound `trait_def` DefId is the
repair when someone takes it.

D5. **DECIDED (User, at S6): an explicit bare `|T| -> R` type
argument is a hint, replaced by the type of the closure it binds; any other
bare closure type is an erased slot that meets every Fn-family bound.** The
text below is the record of why it was open. A bare `|T| -> R` DECLARATION is NOT decided here. Reading it as `Fn`
was implemented and REFUTED: it refuses a legal program through an explicit type
ARGUMENT (`apply_n::<|| -> i64>(bump, 5)`), where the family cannot be spelled
at all. Naming a family in a type-argument position is a grammar question and is
out of this ADR's scope.

## Slices

| id | content | gate |
|---|---|---|
| S0 | a closure id per INSTANTIATION (mono) | LANDED `82ebecfc9`; closes #442, #105 |
| S1 | per-literal type identity: the UID arm, the `types_compatible` erasure arm, the mangler case, `type_str` as `[closure@file:line]` | LANDED `e1bb1eb23`; gate: whole corpus; symbol count on a two-literal program; the 216 written surfaces |
| S2 | the captures in the type | LANDED; two measured Send defects, both directions, now fixtures |
| S3 | the body as an L-IR function (env parameter, names rewritten) | LANDED (staged, see "S3 plan"): f7ac9fe4b closes it; gate: the lifted function is checked like any other |
| S4 | codegen reads the lifted function; `gen_closure`'s re-derivation goes | LANDED with S3: 0c7e98c8b (the function path) + a47494cd0 (layout from the record); codegen binds captures under capture keys, never names; gate: L1 + the IR snapshots |
| S5a | BIR: one origin per CAPTURE, minted from the capture types S2 put in the type | LANDED `decc456cf`; gate: the shadow census + a fixture where a capture loan survives a copy |
| S5b | BIR: the lifted function gets a `bir::Body` like any other | LANDED `6102130f6`; gate: the `old_only` closure class falls |
| S6 | delete `closure_kind_`, `closure_capture_env_` and the name-keyed workarounds | LANDED (this commit: closure_kind_ / closure_kind_by_id_ gone, #90); gate: each deletion with its diff |

## Price, measured 2026-09-21

A four-way map of every consumer of the inline body priced the lift at **~3380
lines, of which ~1100 are ONE un-bisectable commit** — the flip, where the free
names become env projections. It is un-bisectable for S1's exact reason: the
body is ONE arena object (a lifted function's `BODY` can alias the ClosureBox's
`BLOCK`, so S3's scaffolding costs no second copy), and the instant that object
says `env.s.a` instead of `s`, NEITHER `gen_closure`'s name-keyed scope binding
and fake-root materialisation NOR the old checker's `walk_closure_body` can read
it. Roughly 60% of the flip is deletion.

**S5a does not depend on S3/S4 at all** — S2 already put the captures in the
type, so `borrow_bir.inc`'s `case Kind::Closure:` can mint one origin per capture
through the existing struct path instead of a blanket `fresh_origin()`. ~90
lines, independent, and it lands first.

**S5b must NOT be faked by walking the inline body** in the creator's
`bir::Body`. Three reasons, each already recorded in this tree: (1) the capture
loan is issued AT THE CONSTRUCTION POINT, so a body lowered after it conflicts
with its own capture — the old checker met exactly this and paid with an
ordering hack whose price is written at `borrow_check.cpp`'s walk (four imported
pins re-pinned, E0506 where upstream says E0499); (2) a closure may never run,
run twice, or escape, which the creator's CFG cannot express, and unlike the old
checker an inline lowering has no under-refusing direction available; (3)
`bir::Body` is built from a `FunctionView` — after the flip the lifted function
is simply picked up by the existing per-function driver, ~150 lines. Faking it
costs more than doing it and would be deleted again.

⚠ S1 CANNOT BE BISECTED: the UID change and the coercion arm must land in one
commit, or every literal meeting a written closure type stops type-checking.

## S3 plan, re-priced

A consumer map at d5c221b9b (after ADR 0028 S7 deleted the old checker and its
`walk_closure_body`) prices S3 plus the S4 part the flip needs at ~1100-1900
lines touched. No consumer reads a capture by index; every one binds or
resolves it by NAME. Three things no consumer can absorb today: the env layout
lives only in codegen; seven L-IR forms root a place by a variable name
(`SAssign`, `SFieldWrite`, `SChainFieldWrite`, `SFieldIndexWrite`,
`SDerefFieldWrite`, `STupleWrite`, `SIndexWrite`, and `EAddrOf::var_name`);
captures are known only after the body is lowered.

**MEASURED: codegen's env layout encodes its STORAGE, not the capture's
meaning.** A census of every capture codegen lays out (514 over the 888 pass
fixtures with a closure, probe `LOGOS_CLOSURE_REPR_LOG`, patch kept outside the
tree): Value 240, Ptr 113, MutRef 66, Inline 42, InlineNarrow 27, Fat 15,
EnvMut 11. The category follows codegen's shape maps of the creating scope, so
a `&i64` PARAMETER captured by reference is a pointer field while the same type
from a `let` is a value field, and a raw `*mut i64` parameter is laid out as an
array base. Moving that decision into sema as it stands would write codegen's
storage quirks into the L-IR.

**DECISION (User): S3 is STAGED.**

- **S3.1 — the body is an L-IR function; captures are named leading
  parameters.** A lifted `FunctionView` per closure literal (its symbol the
  closure id, the captures first as parameters by name with their types and
  modes, then the literal's parameters, the body the same block), marked as a
  closure body with its capture count, `ret_tied` and its parent. BIR builds
  it from the `FunctionView` (as `build_closure` already treats captures as
  undeclared parameters); codegen emits it through the function path at the
  creation site, binding captures from the env by name as it does today (S4's
  half; the closure body stops reading the PARENT's return type and name);
  unit attribution, lazy reach and the flow summaries see it as a function.
  The env layout stays codegen's.
- **S3.2 — the env layout from the capture's MODE and TYPE.** Re-read
  against the census (after S3.1 landed in 5d36ceb19 and
  0c7e98c8b): every category codegen derives is ALREADY a function of the
  capture's mode and type, once a reference-typed capture is seen as the copy
  of its reference value it is:
  - mode 2 (ByValue): the field holds `T` — Inline, InlineNarrow (the field's
    type), Value, EnvMut, Fat differ only in how the body binds it;
  - mode 1 (MutBorrow): the field holds `&mut T` — MutRef, and Ptr over an
    aggregate;
  - mode 0 (ImmBorrow): a Copy scalar (integers, floats, bool, char, a
    reference, a raw pointer, a slice handle) is held by value, anything
    else as `&T` — Value, and Ptr over an aggregate; a Ptr over a
    reference-typed capture holds the same bits as the copy of the reference.
  One measured exception is to be settled by the oracle run: a closure VALUE
  captured by mode 0 is a copied pair when it is a parameter and a pointer
  when it is a `let`. Sema records the field type per capture
  (`CAPTURE_FIELD_REPR`); for one gate run codegen compares it with its own
  derivation and aborts on a mismatch; then codegen lays the env out and binds
  the body from it, and the storage-keyed derivation (`var_struct_` /
  `let_vars_` / `ref_param_names_` lookups by capture name) goes.
  **AND THE BODY IS REWRITTEN TO ENV PROJECTIONS — D4 in full (User,
, asked whether S3.1's named capture parameters plus the layout
  were enough: «Full rewrite into projections»).** Every free name in the
  body becomes a projection of the env parameter (a by-value capture is
  `env.i`, a by-reference one `*env.i`), the body function's first parameter
  is the env (its type the closure type, whose captures S2 put there), and
  the seven string-rooted forms get place-rooted spellings inside closure
  bodies. The layout step lands first (it is checked by the codegen oracle
  and needs no rewrite); the rewrite follows on top of it.

  Layout step LANDED: 57ec5b1ae (the record, one rule
  `lir_view::closure_capture_field_repr`, codegen oracle: 31 intended
  differences of 514) and a47494cd0 (codegen lays the env out from it). The
  rewrite, in bisectable steps:
  - **R0 — a capture's SOURCE is a place expression.** Each capture of a
    literal carries the place it is taken from (a `VarRef` today); the
    construction site — codegen's env fill, BIR's ClosureBox arm, the flow
    summary's taint — evaluates that place instead of resolving the name in
    the creating scope. A nested literal's sources can then be env
    projections of the enclosing body.
  - **R1 — `EnvField{i}`, a place root.** A new L-IR expression: field `i` of
    the closure body's env. Every consumer learns it (codegen: a GEP of the
    env argument; BIR: the capture's local; mono, the place predicates, the
    flow summary). Nothing produces it yet.
  - **R2 — sema rewrites the body.** After the capture analysis, every read of
    capture `i` becomes `EnvField{i}` (held by value) or `*EnvField{i}` (held
    by reference); `&x` of a capture becomes a borrow of that place; the seven
    string-rooted writes to a capture become place-rooted writes (`*env.i = v`
    is a `DerefWrite`). R0's sources of nested literals become projections.
  - **R3 — the env is the body function's first parameter**; the capture
    parameters go, BIR builds the capture locals from the closure type's
    captures, codegen binds only the env, and no closure body is resolved by
    name any more.

## Open

O1. **ANSWERED, 2026-09-20, and the answer changes S1.** The worry was that
per-literal types multiply generic instances, because a closure's `type_str` is
literally inside the link symbol (`@"mg$apply_val__g__F__|| -> i64"`). Measured
with `--emit-llvm` before touching anything:

- the LARGEST real programs contain NO closures at all: `deem_memoria_showcase`
  1115 defines, 0 closure bodies, 0 closure-typed instances; `writ_showcase` 0;
- `stdlib` holds exactly ONE closure literal (`lang/cmp/ord.logos`) against 40
  Fn-family BOUNDS, so the adapters are declared there and instantiated by user
  code;
- over 60 closure-heavy fixtures: 68 closure bodies against 32 closure-typed
  instances, and the worst per-file sharing is 2 bodies to 1 instance;
- ⚠ AND WHERE CLOSURES MEET THE STDLIB ADAPTERS THE CLOSURE IS NOT IN THE KEY AT
  ALL. `test_harness_coretest_iter_filter`: 6 closure bodies, ONE closure-typed
  instance. The instantiated symbols read
  `FilterIter$G2$CopiedIter$G2$SliceIter$G1$i32$i32$i32__next__g__…` — keyed by
  the ITERATOR and ELEMENT types; the closure is erased out of them.

So the multiplication is bounded by a handful of fixtures at ×2, and it is not
a reason to avoid per-literal types.

**DECISION TAKEN FROM THE MEASUREMENT (D6): the MANGLER IS NOT CHANGED.** The
identity exists for TYPE CHECKING; the SYMBOL stays keyed by the representation
(the signature), exactly as today. That is sound here and not in Rust for a
reason that is specific to Logos: a closure value is already a fat pair
`{fn_ptr, env_ptr}` whose LAYOUT does not depend on its captures, so a generic
instance shared by two same-signature literals is still correct — the call goes
through the pointer. Rust monomorphises per closure type because its closure IS
the env struct, by value. Keeping the mangler unchanged removes O1 entirely and
takes symbol churn out of S1.

**D6 is reversed by ADR 0053 D3 (R4):** its premise, a layout independent of the captures, no longer holds; a closure type mangles with its literal's def-path, one generic instance per closure type, as in Rust.

O2. **How much precision S5 actually buys.** Two attempts to construct a
program where the one-origin stand-in over-refuses both FAILED — the closure
call's `sig_to_result = ~1` means the call's result inherits no capture loans at
all. The imprecision may be largely dormant. ⚠ The converse is the live
question: the OLD checker tracks captures precisely (its RFC-2229 arm) and S7 of
ADR 0028 deletes it, so measure what is LOST at that point, not what is gained
here.

O3. **Closure `DefId`s.** `def_table.hpp`'s `DefKind` has no anonymous kind and
`intern` needs a name. Rust's scheme is a `{closure#N}` child path under the
enclosing item. Whether S1's identity is a DefId or a dense index is decided by
what S3 needs for the lifted function's name.
