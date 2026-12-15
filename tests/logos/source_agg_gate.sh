#!/usr/bin/env bash
# source_agg_gate.sh LOGOSC AGG_LOGOS AGG_SIZED_LOGOS PAIR_LOGOS AGG_KEYLESS_LOGOS ESTIMATE_LOGOS COMPONENT_LOGOS PAIR_COMPONENT_LOGOS BETWEEN_LOGOS
#
# ADR 0048 R9.3, compiler side: a source's `agg <rel>.<col> count = <fn>;` and
# `op <rel>.(<c1>, <c2>) eq = <fn>;` reach the source_rels record (ADR 0059 D3),
# the only channel by which a source's declarations reach the wql planner. The
# record is consumed at metaprog time and never appears in an artifact, so it is
# read from LOGOS_TRACE_SOURCE_RELS (one line per rel, every reporter with the
# return type the record carries).
#
#   A: an agg is `agg <col> <fn>:<ret-ty>`; A': a keyless agg (R9.3b) is column `*`.
#   E: an `estimate <rel>(c1, …) = <fn>;` (R11.3) is `estimate c1,… <fn>:<ret-ty>`,
#      beside the unique and the agg; all three register.
#   O: an op on component N of tuple column `c` (R19) is column `c.N`.
#   B: a pair op's column is `c1+c2`. The run of PAIR_LOGOS (a pass fixture) is its
#      oracle.
#   P: a pair over components (R20) is `c.N+c.N` (or `c.N+c`), its `ge`/`le` beside `eq`.
#   R: `between` (R21) on a column, a component and a pair is the cmp `between`.
#
# The reader (stdlib/mem/wql/natsrc.logos) registers each, the plan tracing it as
# `[plan] <src> -> count reporter on <col>   (<fn>)`. AGG_SIZED_LOGOS is the case
# where a size beside the agg once swallowed it (silently: it compiled, the agg
# never registered). The planner's use of the reporter is gated end to end by
# pass/memoria_deem_sequence_rank and logos_09_seq_access_path.
set -euo pipefail
LOGOSC="$1"
AGG="$2"
AGG_SIZED="$3"
PAIR="$4"
KEYLESS="$5"
ESTIMATE="$6"
COMPONENT="$7"
PAIR_COMPONENT="$8"
BETWEEN="$9"
TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT

want_line() {   # FILE EXPECTED-RECORD
    if ! grep -qxF -- "source_rels[Steps] entry = $2" "$1"; then
        echo "FAIL: source_rels line missing: $2"
        grep '^source_rels\[' "$1" | head -5
        exit 1
    fi
}

# A — agg.
if ! LOGOS_TRACE_SOURCE_RELS=1 LOGOS_TRACE_PLAN=1 "$LOGOSC" "$AGG" -o "$TMPD/agg.o" >"$TMPD/agg.err" 2>&1; then
    echo "FAIL: the agg fixture does not compile:"; head -20 "$TMPD/agg.err"; exit 1
fi
want_line "$TMPD/agg.err" 'steps_rows:Vec<(i64, i64)>(key i64,ts i64) agg key steps_count:u64'
if ! grep -q '^\[plan\] c -> count reporter on key  *(steps_count)' "$TMPD/agg.err"; then
    echo "FAIL: the agg section did not register (no count-reporter plan line)"
    grep '^\[plan\] c -> ' "$TMPD/agg.err" | head -5; exit 1
fi

# A, with `size`: the agg registers beside the size.
if ! LOGOS_TRACE_SOURCE_RELS=1 LOGOS_TRACE_PLAN=1 "$LOGOSC" "$AGG_SIZED" -o "$TMPD/aggs.o" >"$TMPD/aggs.err" 2>&1; then
    echo "FAIL: the sized agg fixture no longer compiles:"; head -20 "$TMPD/aggs.err"; exit 1
fi
want_line "$TMPD/aggs.err" 'steps_rows:Vec<(i64, i64)>(key i64,ts i64) size steps_len:u64 agg key steps_count:u64'
if ! grep -q '^\[plan\] c -> size on steps_len ' "$TMPD/aggs.err"; then
    echo "FAIL: no plan line for the size: the known state is not the one pinned"; exit 1
fi
if ! grep -q '^\[plan\] c -> count reporter on key  *(steps_count)' "$TMPD/aggs.err"; then
    echo "FAIL: after a size, the agg did not register"
    grep '^\[plan\] c -> ' "$TMPD/aggs.err" | head -5; exit 1
fi

# B — column pair.
if ! LOGOS_TRACE_SOURCE_RELS=1 "$LOGOSC" "$PAIR" -o "$TMPD/pair.o" >"$TMPD/pair.err" 2>&1; then
    echo "FAIL: logosc failed on the pair fixture:"; head -20 "$TMPD/pair.err"; exit 1
fi
want_line "$TMPD/pair.err" 'steps_rows:Vec<(i64, i64)>(key i64,ts i64) op key+ts eq steps_at e'
# A' — keyless agg beside a keyed one (ADR 0048 R9.3b): both sections register.
if ! LOGOS_TRACE_SOURCE_RELS=1 LOGOS_TRACE_PLAN=1 "$LOGOSC" "$KEYLESS" -o "$TMPD/kl.o" >"$TMPD/kl.err" 2>&1; then
    echo "FAIL: the keyless agg fixture does not compile:"; head -20 "$TMPD/kl.err"; exit 1
fi
want_line "$TMPD/kl.err" 'steps_rows:Vec<(i64, i64)>(key i64,ts i64) agg key steps_count:u64 agg * steps_all:u64'
for want in 'key  *(steps_count)' '[*]  *(steps_all)'; do
    if ! grep -q "^\[plan\] c -> count reporter on $want" "$TMPD/kl.err"; then
        echo "FAIL: an agg section beside another did not register: $want"
        grep '^\[plan\] c -> ' "$TMPD/kl.err" | head -5; exit 1
    fi
done
# E — box estimate beside a unique and an agg: each registers.
if ! LOGOS_TRACE_SOURCE_RELS=1 LOGOS_TRACE_PLAN=1 "$LOGOSC" "$ESTIMATE" -o "$TMPD/est.o" >"$TMPD/est.err" 2>&1; then
    echo "FAIL: the estimate fixture does not compile:"; head -20 "$TMPD/est.err"; exit 1
fi
want_line "$TMPD/est.err" 'steps_rows:Vec<(i64, i64)>(key i64,ts i64) unique ts agg key steps_count:u64 estimate key,ts steps_box:(u64, u64, u64)'
for want in 'unique key on ts  *(declared' 'count reporter on key  *(steps_count)' 'box estimate on key,ts  *(steps_box)'; do
    if ! grep -q "^\[plan\] c -> $want" "$TMPD/est.err"; then
        echo "FAIL: a section before or at the estimate did not register: $want"
        grep '^\[plan\] c -> ' "$TMPD/est.err" | head -8; exit 1
    fi
done
# O — an op on a tuple column's component (R19): its column is `c.N`.
if ! LOGOS_TRACE_SOURCE_RELS=1 "$LOGOSC" "$COMPONENT" -o "$TMPD/comp.o" >"$TMPD/comp.err" 2>&1; then
    echo "FAIL: logosc failed on the component-op fixture:"; head -20 "$TMPD/comp.err"; exit 1
fi
want_line "$TMPD/comp.err" 'steps_rows:Vec<((i64, i64), i64)>(key (i64, i64),ts i64) op key.0 eq steps_at e op key.0 ge steps_from s op key.0 le steps_upto s'
# P — a pair over components (R20): each column is `c.N` or `c`, joined by `+`.
if ! LOGOS_TRACE_SOURCE_RELS=1 "$LOGOSC" "$PAIR_COMPONENT" -o "$TMPD/pc.o" >"$TMPD/pc.err" 2>&1; then
    echo "FAIL: logosc failed on the pair-component fixture:"; head -20 "$TMPD/pc.err"; exit 1
fi
want_line "$TMPD/pc.err" 'steps_rows:Vec<((i64, i64), i64)>(key (i64, i64),ts i64) op key.0+key.1 eq steps_eq e op key.0+key.1 ge steps_ge e op key.0+key.1 le steps_le e op key.0+ts ge steps_ts_ge s'
# R — `between` (R21): the cmp `between` on `c`, `c.N`, `c.N+c.N` and `c.N+c`.
if ! LOGOS_TRACE_SOURCE_RELS=1 "$LOGOSC" "$BETWEEN" -o "$TMPD/bw.o" >"$TMPD/bw.err" 2>&1; then
    echo "FAIL: logosc failed on the between fixture:"; head -20 "$TMPD/bw.err"; exit 1
fi
want_line "$TMPD/bw.err" 'steps_rows:Vec<((i64, i64), i64)>(key (i64, i64),ts i64) op ts between steps_ts_between e op key.0 between steps_k0_between s op key.0+key.1 between steps_k01_between e op key.0+ts between steps_k0ts_between s'
echo "PASS: agg, keyless agg, pair-op, estimate, component-op, component-pair and between declarations reach the source_rels record and the reader registers each"
