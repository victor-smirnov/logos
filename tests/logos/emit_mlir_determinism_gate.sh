#!/usr/bin/env bash
# emit_mlir_determinism_gate.sh LOGOSC STDLIB_BIN_DIR PROGRAM WORK_DIR N [RUN]
#   with RUN (1..N): one run, its dump kept in WORK_DIR (a fixture-setup test);
#   without: the fold — every run present, from THIS binary and program, and equal.
#
# ONE BINARY, ONE PROGRAM, N RUNS: `--emit-mlir` IS BYTE-IDENTICAL.
#
# MEASURED on wql_incr_eligibility_matrix: five runs gave five
# different first lines. mlir::translateDataLayout gathers the `dlti.dl_spec`
# entries from DenseMaps keyed by uniqued attribute pointers, so their order
# followed ASLR. Every other byte of the 19 MB dump was equal. The order does
# not reach the object (compile_pipeline sets the target machine's layout on
# the LLVM module), so no object-level gate could see it; only the text can.
#
# CONTROL: with the sort in MLIRGenImpl::attach_target_data_layout removed,
# this gate is red on the first pair of runs.
#
# The dump goes to stderr (ModuleOp::dump). Each run's stderr is compared
# whole; a run that fails, prints nothing, or prints no dl_spec is a FAIL —
# a gate comparing empty files is about nothing.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
PROG="${3:?program}"
WORK="${4:?work dir}"
N="${5:?N}"
fail() { echo "FAIL: $*"; exit 1; }
RUN="${6:-}"
# The stamp ties a kept dump to the binary and program that made it, written LAST:
# a dump left by an older build or an interrupted run reads as missing.
stamp() { stat -c '%s %Y' "$LOGOSC" "$PROG"; }

if [ -n "$RUN" ]; then
    mkdir -p "$WORK" || fail "cannot make $WORK"
    rm -f "$WORK/out.$RUN" "$WORK/mlir.$RUN" "$WORK/stamp.$RUN"
    "$LOGOSC" --emit-mlir "$PROG" -L "$LIBDIR" > "$WORK/out.$RUN" 2> "$WORK/mlir.$RUN" \
        || { tail -5 "$WORK/mlir.$RUN"; fail "run $RUN: logosc exited non-zero"; }
    stamp > "$WORK/stamp.$RUN"
    echo "ok: run $RUN kept ($(wc -c < "$WORK/mlir.$RUN") bytes)"
    exit 0
fi

for i in $(seq 1 "$N"); do
    [ -f "$WORK/stamp.$i" ] || fail "run $i: no dump in $WORK (its setup test did not run or failed)"
    [ "$(cat "$WORK/stamp.$i")" = "$(stamp)" ] || fail "run $i: its dump is from another binary or program"
    first=$(head -1 "$WORK/mlir.$i")
    grep -q 'dlti\.dl_spec = #dlti\.dl_spec<.*, .*>' <<< "$first" \
        || fail "run $i: first line carries no multi-entry dlti.dl_spec — the gate would compare nothing"
    if [ "$i" -gt 1 ]; then
        cmp -s "$WORK/mlir.1" "$WORK/mlir.$i" || {
            cmp "$WORK/mlir.1" "$WORK/mlir.$i" | head -1
            diff <(head -1 "$WORK/mlir.1" | cut -c1-300) <(head -1 "$WORK/mlir.$i" | cut -c1-300)
            fail "run $i's --emit-mlir differs from run 1's"
        }
    fi
done
echo "ok: $N runs of --emit-mlir on $(basename "$PROG") are byte-identical ($(wc -c < "$WORK/mlir.1") bytes)"
