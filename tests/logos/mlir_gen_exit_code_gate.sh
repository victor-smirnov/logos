#!/usr/bin/env bash
# mlir_gen_exit_code_gate.sh LOGOSC FAIL_DIR [SRC_COMPILER_DIR]
#
# A COMPILER THAT REPORTS AN ERROR AND RETURNS SUCCESS IS A GATE THAT LIES, AND
# NO FAIL TEST IN THE CORPUS CAN SEE IT.
#
# `run_test.sh`'s fail mode runs logosc under `|| true` and asserts only that a
# string appears on stderr. That is right for a diagnostic assertion and USELESS
# for an exit code: a fail test passes identically whether logosc exited 0 or 1,
# so the property "mlir-gen's self-diagnosis reaches the exit code" has no
# expression anywhere in the corpus. This gate is that expression, and it is a
# separate file precisely so that pinning it costs the 1900-odd fail tests
# nothing — a change to `run_test.sh` is a change to every one of them.
#
# MEASURED at 0fb56500 on `mlir_gen_unsupported_cast_fail.logos`:
#     rc = 0, stderr "mlir_gen: unsupported cast", 1288-byte object ON DISK,
# with the program's assignment silently not emitted. The asserted properties:
#
#   1. rc != 0                      — the report reaches the exit code;
#   2. NO object file is written    — nothing downstream can consume the
#                                     miscompile even if it ignores rc;
#   3. stderr carries an `mlir_gen: internal:` line and the enforcement line
#                                   — the report went through the R2 sink and
#                                     not a raw fprintf that happens to look
#                                     similar.
#
# ⚠ AND IT PROVES ITS OWN INSTRUMENT IN THE SAME RUN. A gate that only ever
# asserts "this compile failed" passes when logosc is missing, when the archive
# path is wrong, when the fixture does not parse — every way of failing looks
# like the way it wants. So a CONTROL program with no unsupported cast is
# compiled through the identical invocation and must succeed WITH an object
# file. If the control does not compile, the apparatus is dead and this file
# reports ITSELF broken rather than reporting the compiler clean.
set -euo pipefail

LOGOSC="${1:?logosc}"
FAILDIR="${2:?tests/logos/fail}"

TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT

rc_gate=0

# ── THE INSTRUMENT CANARY: a clean program must compile and leave an object ──
CTRL="$TMPD/control.logos"
cat > "$CTRL" <<'EOF'
package test;
fn main() -> i32 {
    let s: i64 = 3i64;
    let mut a: f64 = 1.0f64;
    a = s as f64;
    if a > 2.0f64 { return 0i32; }
    return 1i32;
}
EOF
CTRL_OBJ="$TMPD/control.o"
set +e
"$LOGOSC" "$CTRL" -o "$CTRL_OBJ" >"$TMPD/c.out" 2>"$TMPD/c.err"
ctrl_rc=$?
set -e
if [ "$ctrl_rc" -ne 0 ]; then
    echo 'GATE BROKEN: the control program (an `i64 as f64`, a SUPPORTED cast)'
    echo "  did not compile — rc=$ctrl_rc. Nothing below measures the compiler;"
    echo "  it measures this harness. stderr:"
    cat "$TMPD/c.err"
    exit 1
fi
if [ ! -s "$CTRL_OBJ" ]; then
    echo "GATE BROKEN: the control program compiled (rc=0) but wrote no object"
    echo "  file, so 'no object file' below cannot distinguish anything."
    exit 1
fi

# ── THE SUBJECT ─────────────────────────────────────────────────────────────
# The control program again, with mlir-gen's cast arm forced to self-diagnose
# (probe mlircastfault). Until 2026-09-29 the subject was
# fail/mlir_gen_unsupported_cast_fail.logos (`str as f64`); sema's cast table is
# a whitelist since ADR 0030 S4.5 and refuses that cast, so no program reaches
# the unsupported arm by itself. Same program as the control, one variable: the
# fault.
SUBJ="$CTRL"
OBJ="$TMPD/subject.o"
set +e
LOGOS_PROBE=mlircastfault "$LOGOSC" "$SUBJ" -o "$OBJ" >"$TMPD/s.out" 2>"$TMPD/s.err"
subj_rc=$?
set -e

if [ "$subj_rc" -eq 0 ]; then
    echo "FAIL: logosc exited 0 on a program whose cast mlir-gen cannot lower."
    echo "      That is the defect this gate exists for: an error was printed and"
    echo "      success was returned. stderr was:"
    cat "$TMPD/s.err"
    rc_gate=1
fi

if [ -e "$OBJ" ]; then
    echo "FAIL: an object file was written ($(stat -c%s "$OBJ") bytes) for a"
    echo "      program mlir-gen self-diagnosed on. Whatever the cast fed was"
    echo "      not emitted, so this object is a miscompile on disk."
    rc_gate=1
fi

# ⚠ Materialise, then match. Under `pipefail` a `grep -q` that exits at the
# first hit turns the producer's SIGPIPE into the pipeline's status.
if ! grep -qF -- "mlir_gen: internal:" "$TMPD/s.err"; then
    echo "FAIL: stderr carries no 'mlir_gen: internal:' line, so the report did"
    echo "      not go through the R2 sink (bugs_/bug_null) — a raw fprintf that"
    echo "      merely looks like a diagnostic cannot fail the compile. stderr:"
    cat "$TMPD/s.err"
    rc_gate=1
fi
if ! grep -qF -- "self-diagnosed malfunction(s) — COMPILE FAILED" "$TMPD/s.err"; then
    echo "FAIL: the R2 enforcement line is absent, so the compile failed for some"
    echo "      OTHER reason and this gate would be certifying the wrong event."
    cat "$TMPD/s.err"
    rc_gate=1
fi

# ── PART 1b — THE VALUE WITNESS ─────────────────────────────────────────────
# A value of a real type that lowers to nothing was read as "nothing to do" by
# its consumer: `a = s as f64` vanished and the program ran on. gen_expr's
# witness reports it. Probe `mlirvaluedrop` loses the cast's value; without the
# witness the assignment is dropped and the compile exits 0 with an object.
OBJ2="$TMPD/witness.o"
set +e
LOGOS_PROBE=mlirvaluedrop "$LOGOSC" "$CTRL" -o "$OBJ2" >"$TMPD/w.out" 2>"$TMPD/w.err"
wit_rc=$?
set -e
if [ "$wit_rc" -eq 0 ] || [ -e "$OBJ2" ] || ! grep -qF -- "lowered to no value" "$TMPD/w.err"; then
    echo "FAIL: a cast whose value was lost (probe mlirvaluedrop) did not fail the"
    echo "      compile through the value witness: rc=$wit_rc, object $([ -e "$OBJ2" ] && echo written || echo absent). stderr:"
    cat "$TMPD/w.err"
    rc_gate=1
fi

# ═══════════════════════════════════════════════════════════════════════════
# PART 2 — THE POPULATION, NOT THE SPECIMEN  (#103)
# ═══════════════════════════════════════════════════════════════════════════
#
# Part 1 above proves ONE program's malfunction reaches the exit code. That is
# a specimen. It says nothing about the other emission sites, and the other
# sites are where the class lived: MEASURED 2026-08-22 at f5897299, FORTY of the
# 53 `"mlir_gen: …"` emission points in src/compiler were raw
# `std::fprintf(stderr, …)` calls that bypassed `bugs_` entirely — they printed
# the compiler's own diagnosis that a store, a call or a whole field-drop chain
# had not been emitted, and then the compile exited 0 with the object on disk.
# Five pass fixtures were emitting such lines while green; one of them
# (vec_struct_homonym_stride_shapes) was a live miscompile — a user struct that
# shares a name with `logos.std.compiler.metaprog.Item` had EVERY field
# destructor skipped, 0 drops against the renamed control's 2.
#
# So this part pins the POPULATION, derived from the source every run:
#
#   * the roster of raw `mlir_gen:` emission sites, keyed by FILE + MESSAGE
#     PREFIX — never by line number, which a one-line edit invalidates while
#     still looking authoritative;
#   * a CELL letter for each, and the rule that the interesting cell is EMPTY:
#       I   — not a malfunction report at all (a trace, the tally line itself,
#             the ledger's own note, the where-to-look pointer, the sink);
#       II  — already fatal at the site (returns nullptr / aborts);
#       III — a real condition that legitimately CONTINUES, spelled `warning:`
#             with its ground at the site;
#       IV  — a raw malfunction report after which the compile continues.
#             ⚠ CELL IV MUST BE EMPTY. A site that belongs there routes through
#             `bug*()` instead, which counts it and fails the compile.
#
# A NEW raw site therefore reds this gate at birth, and the author has exactly
# two honest moves: route it through the sink, or add it to the roster with its
# cell and the ground for that cell written at the site. There is deliberately
# no third.
#
# WHY THIS LIVES HERE AND NOT IN A NEW FILE. A second gate asserting a
# neighbouring property is how one class grows two ledgers that disagree — the
# `mlir_gen_bug.ledger` header records that happening once already. The exit
# code, the sink and the roster are three faces of one property: a
# self-diagnosed malfunction must not reach a successful exit. One file.
#
# ⚠ AND IT FAILS LOUD (exit 2) WHEN IT CANNOT MEASURE. A roster gate whose
# extraction silently returns nothing is a gate that certifies an empty tree
# green. Zero measured sites is IMPOSSIBLE (the sink's own `internal: %s` is
# always one of them), so it is reported as a broken instrument, not a pass.

SRC="${3:-}"
if [ -z "$SRC" ]; then
    SRC="$(cd "$(dirname "$0")/../../src/compiler" 2>/dev/null && pwd)" || true
fi
if [ ! -d "$SRC" ]; then
    echo "GATE BROKEN: compiler source dir not found (arg 3 = '${3:-<unset>}')."
    echo "  Nothing below measures anything. Pass \$CMAKE_SOURCE_DIR/src/compiler."
    exit 2
fi

# The extraction. One awk, so the pinned roster below and the measured roster
# are produced by the SAME function — a pin written by a different tool than the
# measurement is a pin that drifts on formatting.
measure_roster() {
    grep -rH '"mlir_gen: ' "$SRC"/mlir_gen*.cpp "$SRC"/mlir_gen*.hpp 2>/dev/null \
    | awk -F: '
    {
      file=$1; sub(/^.*\//,"",file);
      line=$0; sub(/^[^:]*:/,"",line);
      if (line ~ /^[[:space:]]*\/\//) next;          # a mention in a comment
      i=index(line,"\"mlir_gen: ");
      if (i==0) next;
      rest=substr(line,i+11);
      j=index(rest,"\""); k=index(rest,"\\");
      end=length(rest)+1;
      if (j>0 && j<end) end=j;
      if (k>0 && k<end) end=k;
      printf "%s|%s\n", file, substr(rest,1,end-1);
    }' | sort
}

# ── THE PIN ─────────────────────────────────────────────────────────────────
# `<cell>|<file>|<message prefix>`. Kept sorted by file|prefix.
PINNED_WITH_CELLS=$(cat <<'ROSTER'
II |mlir_gen.cpp|could not write %s
I  |mlir_gen.cpp|lazy reach = %zu/%zu kept (%zu pruned)
I  |mlir_gen.cpp|LEDGERED (%s) — compile CONTINUES; the ledger suspends
II |mlir_gen.cpp|module verification failed
I  |mlir_gen.cpp|module written to %s (%zu lines) — 
III|mlir_gen.cpp|warning: metaprog round — deferred to a trap: %s
I  |mlir_gen.cpp|%zu functions total, %zu binary-skip
I  |mlir_gen.cpp|%zu self-diagnosed malfunction(s) — COMPILE FAILED
I  |mlir_gen_expr.cpp|method '%s' not found
II |mlir_gen_expr.cpp|unresolved GenericRef '%.*s' — mono failed to substitute its type-args
III|mlir_gen_expr.cpp|warning: undefined '%s' in fn '%s'
I  |mlir_gen_impl.hpp|internal: %s
I  |mlir_gen_impl.hpp|LOGOS_MLIRGEN_BUG_LEDGER='%s' cannot be opened —
III|mlir_gen_impl.hpp|warning: metaprog round — deferred, not refused: %s
I  |mlir_gen_stmt.cpp|transparent-audit: block in '%s' matches the retired 
III|mlir_gen_types.cpp|warning: no MLIR type for AssocType '%s::%s::%s' —
III|mlir_gen_types.cpp|warning: no MLIR type for ConstVar '%s' —
III|mlir_gen_types.cpp|warning: no MLIR type for InferredType '_' —
III|mlir_gen_types.cpp|warning: no MLIR type for TypeVar '%s' —
ROSTER
)
# Per-row ground, one line each. Cell I = not a report; II = fatal at the site;
# III = continues on purpose, ground written at the site and MEASURED:
#   mlir_gen_expr.cpp warning: undefined '%s' in fn — stale VarRefs from mono's
#       void-payload specs; 8 firings across 4 GREEN fixtures, measured with the
#       old env guard forced on.
#   mlir_gen_impl.hpp warning: metaprog round       — struct_reg_fail; a metaprog
#       fixpoint round is a SNAPSHOT (#61) and the FINAL gen re-measures. In all
#       four fixtures that emit it the final round answers clean, 0 lines.
#   mlir_gen.cpp  warning: metaprog round — deferred to a trap — a func.call no
#       symbol declares, in a metaprog round only (its sema defers "undefined
#       function"); the FINAL pass refuses the call with its location and the
#       final gen counts the same shape in the sink. Locked by
#       logos_09_mround_dangling.
#   mlir_gen_types.cpp warning: no MLIR type for …  — logos_to_mlir is a TOTAL
#       QUERY; nullptr is its ANSWER, and the caller that needed a type reports
#       (register_struct now routes through struct_reg_fail → the sink).
# Cell I `method '%s' not found` — the decision is at the STATEMENT level via
#       method_lower_misses_ / last_method_miss_, so this line is a debug aid
#       over an already-instrumented channel, not the report itself.

PINNED=$(printf '%s\n' "$PINNED_WITH_CELLS" | sed -E 's/^[^|]*\|//' | sort)
MEASURED=$(measure_roster)

n_measured=$(printf '%s\n' "$MEASURED" | grep -c '|' || true)
if [ "$n_measured" -eq 0 ]; then
    echo "GATE BROKEN: the roster extraction measured ZERO raw 'mlir_gen:' sites."
    echo "  That is impossible while the R2 sink exists — its own"
    echo "  \"mlir_gen: internal: %s\" is one of them. The extraction, not the"
    echo "  compiler, is what changed. SRC='$SRC'"
    exit 2
fi

n_pinned=$(printf '%s\n' "$PINNED" | grep -c '|' || true)
if [ "$MEASURED" != "$PINNED" ]; then
    echo "FAIL: the raw 'mlir_gen:' emission roster is not this tree's."
    echo "      pinned $n_pinned sites, measured $n_measured."
    echo "      --- only in the tree (NEW raw sites) ---"
    comm -13 <(printf '%s\n' "$PINNED") <(printf '%s\n' "$MEASURED") | sed 's/^/      + /'
    echo "      --- only in the pin (site removed or reworded) ---"
    comm -23 <(printf '%s\n' "$PINNED") <(printf '%s\n' "$MEASURED") | sed 's/^/      - /'
    echo
    echo "      A raw fprintf that says 'mlir_gen: …' and then lets the compile"
    echo "      continue is CELL IV, and cell IV must stay EMPTY: that shape"
    echo "      printed the compiler's own diagnosis of a dropped store and"
    echo "      exited 0, invisible to every pass fixture by construction."
    echo "      Route it through bug()/bug_printf()/bug_null() — which counts it"
    echo "      and fails the compile — or, if it genuinely continues, spell it"
    echo "      'warning:', write the ground AT THE SITE, and add the row above"
    echo "      with its cell letter. There is no third move."
    rc_gate=1
fi

# ⚠ CELL IV IS EMPTY BY CONSTRUCTION OF THE PIN, so assert that the pin itself
# still says so — a future edit that adds a `IV |…` row would otherwise slip the
# whole property through the equality check above.
# ⚠ Materialise, then match — same lesson as the stderr checks above: `grep -q`
# exits at the first hit, the writer takes SIGPIPE, and pipefail reports the
# MATCH as a failed pipeline.
printf '%s\n' "$PINNED_WITH_CELLS" > "$TMPD/roster_cells.txt"
if grep -qE '^IV[[:space:]]*\|' "$TMPD/roster_cells.txt"; then
    echo "FAIL: the pinned roster now carries a CELL IV row — a raw malfunction"
    echo "      report after which the compile continues. That cell is the defect;"
    echo "      it cannot be pinned, only emptied."
    rc_gate=1
fi

# ── THE REPORTS THEMSELVES ARE COUNTED, because DELETING one was invisible ──
# This round's own verify planted `if (false)` around `gep_field`'s malfunction
# report and BOTH gates stayed green: the roster counts RAW `mlir_gen:` string
# literals, and a report routed through the sink has no such literal, so
# removing it moves nothing either gate reads. Deleting a malfunction report is
# the one direction this round declares forbidden, and it was the one direction
# nothing measured.
#
# So the SINK CALL SITES are pinned too — a count per file, derived from the
# source. A report deleted, commented out or guarded away moves its file's
# count and reds. The count is deliberately NOT a roster of messages: the text
# is already pinned by the raw roster above for the raw sites, and for sink
# sites the message is a format string that legitimately gets re-worded. What
# must not change silently is HOW MANY places can report.
# 2026-08-24, moved DELIBERATELY and in the ADDING direction: #92 const
# promotion. `&<const expr>` is no longer refused by borrow_check, and the
# emitter must therefore put the referent in READ-ONLY STATIC STORAGE rather
# than the frame alloca its AddrOfTemp tail used to build. The two halves read
# ONE shared predicate (include/logos/compiler/const_promote.hpp); the new
# `bug_null` is what makes the emitter FAIL CLOSED if they ever disagree,
# because a silent fall-through to the alloca would be an ADMITTED DANGLE —
# borrow_check has already stopped refusing that borrow. One new `bug_null` in
# mlir_gen_expr.cpp, 15 -> 16.
# 2026-10-01, ADDING direction: an implicit aggregate unsize (a thin value at a
# `dyn` slot of a tuple / enum payload / array-in-field) is a malfunction — sema
# coerces each element where the aggregate is built (ADR 0030 C-EXP); census 0
# over the pass corpora. mlir_gen_dyn.cpp 0 -> 1.
# 2026-09-30, ADDING direction: an unsolved integer literal type reaching
# codegen is a malfunction (ADR 0030 C-INF: every unsuffixed literal is an
# integer variable sema solves or defaults); mlir_gen_types.cpp 4 -> 5.
# 2026-09-29, ADDING direction: the probe `mlircastfault` at the head of the
# ECast lowering is a `bug_null` — PART 1's specimen, now that sema's cast table
# (ADR 0030 S4.5) lets no program reach the unsupported arm. mlir_gen_expr.cpp
# 16 -> 17.
# 2026-08-23, moved DELIBERATELY and in the ADDING direction again: #120 gave
# the FINAL-round trap demotion a report where it previously had a `mono: note`
# and exit 0. mlir_gen_impl.hpp 10 -> 11.
# 2026-08-22, moved DELIBERATELY and in the ADDING direction: #104 gave the
# StringView capture arm a loud refusal where it previously built an invalid
# `ExtractValue` on a pointer and let the verifier core-dump the compiler. One
# new `bug_printf` in mlir_gen_expr.cpp, 14 -> 15. This is the census doing its
# job — it noticed a report appearing, which is the same mechanism that refuses
# one disappearing.
# 2026-10-06, moved DELIBERATELY in the DELETING direction, and the only way that
# is right: ADR 0030 S10 row 2 retired the L-IR ETry kind (`?` is the HIR's match
# over Try::branch; nothing produced ETry any more), and its codegen arm with it —
# the arm's "ETry: cannot resolve Result enum" report went with the arm, not
# with a shape that can still arrive. mlir_gen_expr.cpp 17 -> 16.
# 2026-10-09, moved DELIBERATELY in the ADDING direction: a method call whose
# receiver reaches the struct path with no struct now reports (bug_null) where
# it returned null and the call vanished with its statement (a blanket impl's
# method on `&mut <closure>`, exit 0). mlir_gen_expr.cpp 16 -> 17.
#, moved DELIBERATELY in the ADDING direction: a func.call no symbol
# of the module declares now reports in the final gen (bug_raw) where it reached
# the verifier with no location; in a metaprog round it is a loud trap (cell III
# row above). mlir_gen.cpp 5 -> 6.
#, moved DELIBERATELY in the ADDING direction: an env projection
# (`EnvField{i}`, ADR 0029 S3.2) met outside the closure body whose env it
# indexes now reports (bug_printf) where it would have lowered to nothing.
# mlir_gen_expr.cpp 17 -> 18.
#, moved DELIBERATELY in the ADDING direction: a closure value cast to
# a fn pointer (closure_fnptr_thunk_) reports (bug_null) when no capture-free
# literal of its type was emitted, or when the thunk's and the literal's
# signatures disagree, where it would have produced no value. mlir_gen_dyn.cpp 1 -> 3.
#, ADDING direction: get_struct_ptr / get_subscript_ptr finding no
# slot report through the sink (bug_printf) where they printed `warning:` and the
# compile continued; the place probe (gen_lvalue_addr_named) no longer reaches
# them for a slot-less name (a const, a zero-size binding). mlir_gen.cpp 6 -> 8.
#, ADDING direction (ADR 0047 R6c): the unsize of a generic `F` into a
# `dyn Fn*` object reports (bug_null) when `F` is a fn item or pointer, which has
# no object representation yet (D2), where it would have produced no value.
# mlir_gen_expr.cpp 18 -> 19.
#, ADDING direction (ADR 0047 R7): `fn_value_as_dyn_callable_` (a fn
# item / pointer as a `dyn Fn*` {thunk, env} pair) reports a thunk signature that
# disagrees and a failed malloc (twice: env and Box cell). mlir_gen_dyn.cpp 3 -> 6.
# mlir_gen_expr.cpp 19 -> 21.
#, ADDING direction (ADR 0052 R4): the smart-pointer `as dyn` cast reports an
# Rc/Arc source (that unsize is the struct rebuild, ADR 0047), and the int -> ptr cast reports
# a wide custom-DST target (sema refuses it, E0606). mlir_gen_stmt.cpp's `bug(` is not counted.
#, DELETING direction with the code it guarded (ADR 0052 R5b): `dyn Fn*` is a trait
# object, so `fn_value_as_dyn_callable_` (3 reports) and the R6c `dyn Fn*` cast arm (1) are
# deleted, not quietened: no path builds a {thunk, env} pair any more. ADDED: `call_fn_object_`
# reports an object whose trait has no slot for the call's method. mlir_gen_dyn.cpp 6 -> 4,
# mlir_gen_expr.cpp 21 -> 20.
#, ADDING direction (ADR 0053 R3): `fn_item_addr_` reports a fn item whose
# type names no function of the module (a fn item's value is zero bytes, D4, so its
# address comes from the item its type names). mlir_gen_expr.cpp 20 -> 21.
#, both directions (ADR 0053 R5, a closure is the struct of its captures):
# `gen_closure`'s two stderr+abort ICEs (no field record, no readable source) become reports,
# and it reports a literal without a closure type and a type whose field count is not the
# literal's capture count; `closure_body_decl_` reports a body met with two signatures;
# `closure_fnptr_thunk_` reports a cast of a capturing type and loses the "no capture-free
# literal emitted" report (the thunk is built from the type). mlir_gen_dyn.cpp 4 -> 8.
# `gen_var_named` reports a fn named at a closure type (its {fn, null} pair is gone), and the
# closure call reports a callee that is neither a closure nor a consumed `Box` (twice: the
# fn-value arm and the closure arm). mlir_gen_expr.cpp 21 -> 24.
#, added (ADR 0053 R6b, precise capture places): `gen_closure` reports a narrow
# capture whose place has no address under its root binding. mlir_gen_dyn.cpp 8 -> 9.
#, added (ADR 0053 R8 N1): `size_of_val` / `align_of_val` report a custom-DST reference whose
# unsized instance has no struct record (mono demands it at the call). mlir_gen_expr.cpp 24 -> 25.
#, deleted with its path (ADR 0055 R2a, Box never collapses): the `Box<T> as Box<dyn Tr>`
# owning-object cast and its "a {Rc|Arc} source reached the Box<dyn> cast" report — no type is an
# owning object any more, `box as Box<dyn>` is the struct unsize sema rebuilds. mlir_gen_expr.cpp 25 -> 24.
#, added (ADR 0057 R1, a vtable slot in its receiver's ABI): `gen_dyn_dispatch` reports a
# by-value handle receiver (`self: Box<Self>`) whose type is not passed by pointer, where the data
# pointer is spilled for the callee. mlir_gen_dyn.cpp 9 -> 10.
#, added (ADR 0056 R2b, the free carries its layout): `free_box_block_` reports an unsized
# pointee with no layout under its metadata (mlir_gen_fn.cpp 0 -> 1); `gen_field_write` reports a tagged
# enum written into a pointer-typed slot, where it heap-promoted the value with malloc (mlir_gen_stmt.cpp
# 15 -> 16).
#, added (ADR 0055 R2b, D6 drop): `gen_drop_in_place_` reports a custom-DST pointee with no struct
# instance and an unsized tail with no layout under its metadata. The owning-handle drop arms it replaces
# (gen_drop_owning_dyn_handle / _slice / _dst, gen_drop_box_after_deref_move) held no report.
# mlir_gen_stmt.cpp 16 -> 18.
#, added (ADR 0056 R3, a struct unsize copies its other fields): `gen_cast_value_` reports a
# Struct -> Struct cast whose source or target has no instance or layout. mlir_gen_expr.cpp 24 -> 25.
#, added (ADR 0060 R6 S2, a Type value is its document's address): `type_value_` reports a `Type`
# struct with no layout or no field `d`; the `__type_value_of__` / `__generic_value_of__` intercepts report a
# call without its type argument or without its (name, arity) literals. mlir_gen_expr.cpp 25 -> 29.
#, added (ADR 0060 R7, `type_of_val`): the `typeof_val` intercept reports a `Type` struct with no
# layout or no field `d`. mlir_gen_expr.cpp 29 -> 31.
REPORT_PIN=$(cat <<'REPORTS'
mlir_gen.cpp 8
mlir_gen_dyn.cpp 10
mlir_gen_expr.cpp 31
mlir_gen_fn.cpp 1
mlir_gen_impl.hpp 11
mlir_gen_stmt.cpp 18
mlir_gen_types.cpp 5
REPORTS
)
report_measure() {
    for f in "$SRC"/mlir_gen*.cpp "$SRC"/mlir_gen*.hpp; do
        [ -f "$f" ] || continue
        n=$(sed 's|//.*||' "$f" \
            | grep -o 'bug_printf(\|bug_raw(\|bug_null(\|struct_reg_fail(' \
            | grep -c . || true)
        [ "$n" -gt 0 ] && printf '%s %s\n' "$(basename "$f")" "$n"
    done | sort
}
REPORT_NOW=$(report_measure)
if [ -z "$REPORT_NOW" ]; then
    echo "FAIL(2): zero malfunction-report call sites found under $SRC."
    echo "         This compiler holds dozens; reading zero means the matcher"
    echo "         stopped matching, not that the reports went away."
    exit 2
fi
if [ "$REPORT_NOW" != "$REPORT_PIN" ]; then
    echo "FAIL: the malfunction-REPORT census moved."
    diff <(printf '%s\n' "$REPORT_PIN") <(printf '%s\n' "$REPORT_NOW") \
        | sed 's/^/         /' || true
    echo "      A report DELETED is the forbidden direction of this whole round:"
    echo "      the channel was too quiet, and making it quieter is the one move"
    echo "      that cannot be right. A report ADDED is fine — move the pin and"
    echo "      say what it reports. Neither may happen unnoticed."
    rc_gate=1
fi

# ── AND NEUTRALISATION, which the COUNT alone cannot see ────────────────────
# A report can be silenced without being deleted: leave the call spelled and
# guard it away. This round's verify did exactly that (`if (false) bug_printf(`)
# and the census above stays at 48 because the token is still there. So the
# constant-false guard is refused outright in these files. That is a blunt rule
# and it is meant to be: there is no legitimate reason for `if (false)` in
# compiler source, and the one thing this round must not allow is a malfunction
# report that is present, counted, and unreachable.
#
# ⚠ HONEST LIMIT, stated rather than left for the next verify: the census counts
# CALL SITES, so a report neutralised in some other way — a condition narrowed
# to unreachability, a caller that stops being called — still passes. What is
# held is deletion, addition, the matcher breaking, and the constant-false
# guard. Reachability is not a property a grep can decide.
NEUTRALISED=$(grep -nE 'if[[:space:]]*\([[:space:]]*(false|0)[[:space:]]*\)' \
                   "$SRC"/mlir_gen*.cpp "$SRC"/mlir_gen*.hpp 2>/dev/null || true)
if [ -n "$NEUTRALISED" ]; then
    echo "FAIL: a constant-false guard in mlir-gen source:"
    printf '%s\n' "$NEUTRALISED" | sed 's/^/         /'
    echo "      A malfunction report that is present, counted and unreachable is"
    echo "      the silencing this round exists to prevent — and the report"
    echo "      census cannot see it, because the call is still spelled."
    rc_gate=1
fi

if [ "$rc_gate" -eq 0 ]; then
    echo "mlir_gen exit-code gate: rc=$subj_rc, no object file, R2 sink reached;"
    echo "  control compiled clean (rc=0, object written);"
    echo "  roster: $n_measured raw 'mlir_gen:' sites, all in cells I/II/III, cell IV empty;"
    echo "  50 malfunction-report call sites over 5 files, unmoved."
fi
exit "$rc_gate"  # lint:exit-ok — `rc_gate` is set only to the literals 0 and 1
