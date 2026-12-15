#!/usr/bin/env bash
# seq_access_path_gate.sh LOGOSC FIXTURE RANK_FIXTURE KEYLESS_FIXTURE MAP_FIXTURE MM_FIXTURE MM_JOIN_FIXTURE NOORD_FIXTURE — ADR 0048 R9.2: which producer each
# query over a sequence family was planned onto. The fixture's answers are the
# same under a full scan, so they cannot show a pushdown that degraded to one;
# the plan trace can. Counts are over memoria_deem_sequence's 34 queries:
# 4 full scans, `pos ==` 4, `pos >=`/`pos >` 8 (`>` keeps its filter), `pos <=` 4,
# and `sym ==` 14 (4 of them with a `pos >=` conjunct left as a filter).
# R9.3, over memoria_deem_sequence_rank's 14 queries: `count()` under `sym ==`
# (alone, with `pos <`, with a `pos` range) 6 times by the count reporter, no
# rows read (7 with `pos >`); `sym == && rk ==` 2 times as one select; `sym ==` 2 and `pos >=` 2.
# R9.3b, over memoria_deem_count_keyless: the vector's keyless reporter 4 times
# (no where, a pos range, `>`, `<`), the sequence's keyless one 2 and its keyed
# one 1; the count over `val >` has no reporter and is folded over a scan.
# R13, over memoria_map_key_count: all 17 key-filtered counts of the i64 and
# the u64 map by the map's keyless reporter (a negated literal bound included).
# R14, over memoria_multimap_key_count: all 8 counts of the multimap by its
# key-range reporter, none folded over a range walk; over
# memoria_multimap_merge_dup: the multimap pair joined by merge on `key`,
# and `order by key` over one multimap elided.
# R15, over deem_source_count_no_order: a keyless `agg count` with no `order`
# is offered no reporter call; both counts fold over the scan.
set -euo pipefail
LOGOSC="$1"
SRC="$2"
RANK="$3"
KEYLESS="$4"
MAPKC="$5"
MMKC="$6"
MMMJ="$7"
NOORD="$8"
TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT
if ! LOGOS_TRACE_PLAN=1 "$LOGOSC" "$SRC" -o "$TMPD/test.o" 2>"$TMPD/err"; then
    echo "FAIL: logosc failed:"; cat "$TMPD/err"; exit 1
fi
fail=0
want() {
    local n
    n=$(grep -Ec "$1" "$TMPD/err" || true)
    if [ "$n" -ne "$2" ]; then echo "FAIL: $3: '$1' occurs $n times (want $2)"; fail=1; fi
}
want '^\[plan\] s -> scan \[every row\]' 4 "full scans"
want '^\[plan\] s -> __seq_at_[A-Za-z0-9]+ \[one key\] on pos   \(an operation EXACT' 4 "pos == as a point"
want '^\[plan\] s -> __seq_from_[A-Za-z0-9]+ \[a range\] on pos' 8 "pos >= and pos > as a range"
want '^\[plan\] s -> __seq_upto_[A-Za-z0-9]+ \[a range\] on pos   \(an operation EXACT' 4 "pos <= as a range"
want '^\[plan\] s -> __seq_sym_[A-Za-z0-9]+ \[one key\] on sym   \(an operation EXACT' 10 "sym == as the select walk"
want '^\[plan\] s -> __seq_sym_[A-Za-z0-9]+ \[one key\] on sym   \(an operation exact for ONE conjunct' 4 "sym == && pos >= on the select walk"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$TMPD/err" | sort | uniq -c; exit 1; fi
if ! LOGOS_TRACE_PLAN=1 "$LOGOSC" "$RANK" -o "$TMPD/rank.o" 2>"$TMPD/err"; then
    echo "FAIL: logosc failed on the rank fixture:"; cat "$TMPD/err"; exit 1
fi
want '^\[plan\] s -> count by reporter on __seq_count_[A-Za-z0-9]+   \(the aggregate is count\(\)' 7 "count() by the reporter"
want '^\[plan\] s -> __seq_select_[A-Za-z0-9]+ \[one key\] on sym\+rk   \(an operation EXACT' 2 "sym == && rk == as one select"
want '^\[plan\] s -> __seq_sym_[A-Za-z0-9]+ \[one key\] on sym   \(an operation EXACT' 2 "sym == with rk as the select walk"
want '^\[plan\] s -> __seq_from_[A-Za-z0-9]+ \[a range\] on pos   \(an operation EXACT' 2 "pos >= with rk as a range"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$TMPD/err" | sort | uniq -c; exit 1; fi
if ! LOGOS_TRACE_PLAN=1 "$LOGOSC" "$KEYLESS" -o "$TMPD/kl.o" 2>"$TMPD/err"; then
    echo "FAIL: logosc failed on the keyless fixture:"; cat "$TMPD/err"; exit 1
fi
want '^\[plan\] s -> count by reporter on __ctr_count_[A-Za-z0-9]+ ' 4 "vector count() by the keyless reporter"
want '^\[plan\] s -> count by reporter on __seq_width_[A-Za-z0-9]+ ' 2 "sequence count() by the keyless reporter"
want '^\[plan\] s -> count by reporter on __seq_count_[A-Za-z0-9]+ ' 1 "sequence count() by the keyed reporter"
want '^\[plan\] s -> scan \[every row\]   \(the source declares no operation covering' 1 "count() over a value filter, folded"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$TMPD/err" | sort | uniq -c; exit 1; fi
if ! LOGOS_TRACE_PLAN=1 "$LOGOSC" "$MAPKC" -o "$TMPD/mk.o" 2>"$TMPD/err"; then
    echo "FAIL: logosc failed on the map fixture:"; cat "$TMPD/err"; exit 1
fi
want '^\[plan\] m -> count by reporter on __ctr_kcount_[A-Za-z0-9]+ ' 17 "map count() by the key-range reporter"
want '^\[plan\] m -> __ctr_b(at|from|upto)_' 0 "map count() folded over a range"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] m -> ' "$TMPD/err" | sort | uniq -c; exit 1; fi
if ! LOGOS_TRACE_PLAN=1 "$LOGOSC" "$MMKC" -o "$TMPD/mm.o" 2>"$TMPD/err"; then
    echo "FAIL: logosc failed on the multimap fixture:"; cat "$TMPD/err"; exit 1
fi
want '^\[plan\] m -> count by reporter on __ctr_mmkcount_[A-Za-z0-9]+ ' 8 "multimap count() by the key-range reporter"
want '^\[plan\] m -> __ctr_mm(at|from|upto)_' 0 "multimap count() folded over a range"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] m -> ' "$TMPD/err" | sort | uniq -c; exit 1; fi
if ! LOGOS_TRACE_PLAN=1 "$LOGOSC" "$MMMJ" -o "$TMPD/mj.o" 2>"$TMPD/err"; then
    echo "FAIL: logosc failed on the multimap join fixture:"; cat "$TMPD/err"; exit 1
fi
want '^\[plan\] y -> merge join on u64 ' 1 "multimap pair joined by merge"
want '^\[plan\] a -> no materialization on ordered source: order by is a no-op' 1 "multimap order by key elided"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] ' "$TMPD/err" | sort | uniq -c; exit 1; fi
if ! LOGOS_TRACE_PLAN=1 "$LOGOSC" "$NOORD" -o "$TMPD/no.o" 2>"$TMPD/err"; then
    echo "FAIL: logosc failed on the no-order source fixture:"; cat "$TMPD/err"; exit 1
fi
want '^\[plan\] s -> count by reporter' 0 "no reporter call without an order column"
want '^\[plan\] s -> scan \[every row\]' 2 "both counts folded over the scan"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$TMPD/err" | sort | uniq -c; exit 1; fi
echo "PASS: every sequence query reached its declared producer"
