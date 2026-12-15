#!/usr/bin/env bash
# ADR 0033 I2 — the incremental circuit of each query of deem_circuit_matrix,
# as LOGOS_DEEM_DUMP=circuit prints it, against circuit_shape.expected (written
# by hand from the operators' Δ-rules, not from a run). A node, an input edge,
# an envelope flag or a rule gap that moves fails the gate.
set -u
LOGOSC="$1"; SRC="$2"; WANT="$3"
TMPD=$(mktemp -d); trap 'rm -rf "$TMPD"' EXIT
if ! LOGOS_DEEM_DUMP=circuit "$LOGOSC" "$SRC" -o "$TMPD/t.o" > "$TMPD/out" 2>&1; then
    echo "FAIL: logosc failed on $SRC:"; grep -v '^\[circuit\]' "$TMPD/out" | head -10; exit 1
fi
grep '^\[circuit\]' "$TMPD/out" > "$TMPD/got"
if [ ! -s "$TMPD/got" ]; then echo "FAIL: no [circuit] lines (the dump switch or the hook is gone)"; exit 1; fi
if ! diff -u "$WANT" "$TMPD/got"; then echo "FAIL: the circuits moved (re-derive the expectation by hand, never copy the run)"; exit 1; fi
echo "PASS: $(grep -c ' out n' "$TMPD/got") circuits translated, $(grep -c ' gap ' "$TMPD/got") rule gaps, as expected"
