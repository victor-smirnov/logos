#!/usr/bin/env bash
# seq_access_path_gate.sh LOGOSC FIXTURE RANK_FIXTURE KEYLESS_FIXTURE MAP_FIXTURE MM_FIXTURE MM_JOIN_FIXTURE NOORD_FIXTURE PREFIX_FIXTURE COMPOUND_FIXTURE BETWEEN_FIXTURE STRUCTK_FIXTURE FACTS_ROOT — ADR 0048 R9.2: which producer each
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
# R19, over memoria_map_tuple_key_prefix's 11 queries on `x.key.0`: `==` 3 by
# the prefix walk, `>=`/`>` 4 and `<=`/`<` 4 by the component range walks
# (`>`/`<` keep their filter), none scanned.
# R21, over memoria_map_between's 26 queries `lo <op> c <op> hi` (c = key, key.0,
# key.1 under key.0 == a): every one on a `between` walk, exact when both ends
# are non-strict; no one-sided walk and no scan. Its 2 queries with `==` and both
# bounds on one column (key, key.0) take the point walk instead.
# R20, over memoria_map_tuple_key_compound's 11 queries `x.key.0 == a && x.key.1
# <cmp> b`: the pair op on `key.0+key.1`, `==` 3 (exact), `>=`/`>` 4, `<=`/`<` 4;
# none left on R19's `key.0` walk, none scanned.
set -euo pipefail
LOGOSC="$1"
SRC="$2"
RANK="$3"
KEYLESS="$4"
MAPKC="$5"
MMKC="$6"
MMMJ="$7"
NOORD="$8"
PREFIX="$9"
COMPOUND="${10}"
BETWEEN="${11}"
STRUCTK="${12}"
FACTS="${13:?facts root}"
# A FOLD (one_scheduler_lint): each fixture is compiled once, by its own
# per-fixture test (facts_emit.sh, LOGOS_TRACE_PLAN=facts); this gate reads
# that test's plan.err and rc, and refuses on missing or stale facts.
. "$(dirname "$0")/facts_fold.sh"
facts_require "$FACTS" "$LOGOSC" seq_access_path "$SRC" "$RANK" "$KEYLESS" "$MAPKC" "$MMKC" "$MMMJ" "$NOORD" "$PREFIX" "$COMPOUND" "$BETWEEN" "$STRUCTK"
D="$FACTS/$(basename "$SRC" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed:"; cat "$E"; exit 1
fi
fail=0
want() {
    local n
    n=$(grep -Ec "$1" "$E" || true)
    if [ "$n" -ne "$2" ]; then echo "FAIL: $3: '$1' occurs $n times (want $2)"; fail=1; fi
}
want '^\[plan\] s -> scan \[every row\]' 4 "full scans"
want '^\[plan\] s -> __seq_at_[A-Za-z0-9]+ \[one key\] on pos   \(an operation EXACT' 4 "pos == as a point"
want '^\[plan\] s -> __seq_from_[A-Za-z0-9]+ \[a range\] on pos' 8 "pos >= and pos > as a range"
want '^\[plan\] s -> __seq_upto_[A-Za-z0-9]+ \[a range\] on pos   \(an operation EXACT' 4 "pos <= as a range"
want '^\[plan\] s -> __seq_sym_[A-Za-z0-9]+ \[one key\] on sym   \(an operation EXACT' 10 "sym == as the select walk"
want '^\[plan\] s -> __seq_sym_[A-Za-z0-9]+ \[one key\] on sym   \(an operation exact for ONE conjunct' 4 "sym == && pos >= on the select walk"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$RANK" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the rank fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] s -> count by reporter on __seq_count_[A-Za-z0-9]+   \(the aggregate is count\(\)' 7 "count() by the reporter"
want '^\[plan\] s -> __seq_select_[A-Za-z0-9]+ \[one key\] on sym\+rk   \(an operation EXACT' 2 "sym == && rk == as one select"
want '^\[plan\] s -> __seq_sym_[A-Za-z0-9]+ \[one key\] on sym   \(an operation EXACT' 2 "sym == with rk as the select walk"
want '^\[plan\] s -> __seq_from_[A-Za-z0-9]+ \[a range\] on pos   \(an operation EXACT' 2 "pos >= with rk as a range"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$KEYLESS" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the keyless fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] s -> count by reporter on __ctr_count_[A-Za-z0-9]+ ' 4 "vector count() by the keyless reporter"
want '^\[plan\] s -> count by reporter on __seq_width_[A-Za-z0-9]+ ' 2 "sequence count() by the keyless reporter"
want '^\[plan\] s -> count by reporter on __seq_count_[A-Za-z0-9]+ ' 1 "sequence count() by the keyed reporter"
want '^\[plan\] s -> scan \[every row\]   \(the source declares no operation covering' 1 "count() over a value filter, folded"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$MAPKC" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the map fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] m -> count by reporter on __ctr_kcount_[A-Za-z0-9]+ ' 17 "map count() by the key-range reporter"
want '^\[plan\] m -> __ctr_b(at|from|upto)_' 0 "map count() folded over a range"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] m -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$MMKC" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the multimap fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] m -> count by reporter on __ctr_mmkcount_[A-Za-z0-9]+ ' 8 "multimap count() by the key-range reporter"
want '^\[plan\] m -> __ctr_mm(at|from|upto)_' 0 "multimap count() folded over a range"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] m -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$MMMJ" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the multimap join fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] y -> merge join on u64 ' 1 "multimap pair joined by merge"
want '^\[plan\] a -> no materialization on ordered source: order by is a no-op' 1 "multimap order by key elided"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$NOORD" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the no-order source fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] s -> count by reporter' 0 "no reporter call without an order column"
want '^\[plan\] s -> scan \[every row\]' 2 "both counts folded over the scan"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] s -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$PREFIX" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the tuple-key prefix fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] m -> __ctr_bpeq_[A-Za-z0-9]+ \[[a-z ]+\] on key\.0   \(an operation EXACT' 3 "key.0 == by the prefix walk"
want '^\[plan\] m -> __ctr_bpge_[A-Za-z0-9]+ \[[a-z ]+\] on key\.0 ' 4 "key.0 >= and > by the range walk"
want '^\[plan\] m -> __ctr_bple_[A-Za-z0-9]+ \[[a-z ]+\] on key\.0 ' 4 "key.0 <= and < by the range walk"
want '^\[plan\] m -> scan ' 0 "no component filter scanned"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] m -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$COMPOUND" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the tuple-key compound fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] m -> __ctr_bqeq_[A-Za-z0-9]+ \[[a-z ]+\] on key\.0\+key\.1   \(an operation EXACT' 3 "key.0 == && key.1 == by the pair op"
want '^\[plan\] m -> __ctr_bqge_[A-Za-z0-9]+ \[[a-z ]+\] on key\.0\+key\.1 ' 4 "key.0 == && key.1 >=, > by the pair op"
want '^\[plan\] m -> __ctr_bqle_[A-Za-z0-9]+ \[[a-z ]+\] on key\.0\+key\.1 ' 4 "key.0 == && key.1 <=, < by the pair op"
want '^\[plan\] m -> __ctr_bp(eq|ge|le)_' 0 "none left on the key.0 walk"
want '^\[plan\] m -> scan ' 0 "no compound filter scanned"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] m -> ' "$E" | sort | uniq -c; exit 1; fi
D="$FACTS/$(basename "$BETWEEN" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the between fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] m -> __ctr_bbtw_[A-Za-z0-9]+ \[a bounded range\] on key   \(an operation EXACT' 4 "lo <= key <= hi by the between walk"
want '^\[plan\] m -> __ctr_bbtw_[A-Za-z0-9]+ \[a bounded range\] on key   \(a covering' 6 "a strict end on key, filter kept"
want '^\[plan\] m -> __ctr_bpbt_[A-Za-z0-9]+ \[a bounded range\] on key\.0   \(an operation EXACT' 2 "lo <= key.0 <= hi"
want '^\[plan\] m -> __ctr_bpbt_[A-Za-z0-9]+ \[a bounded range\] on key\.0   \(a covering' 6 "a strict end on key.0"
want '^\[plan\] m -> __ctr_bqbt_[A-Za-z0-9]+ \[a bounded range\] on key\.0\+key\.1   \(an operation EXACT' 2 "key.0 == a && lo <= key.1 <= hi"
want '^\[plan\] m -> __ctr_bqbt_[A-Za-z0-9]+ \[a bounded range\] on key\.0\+key\.1   \(a covering' 6 "a strict end on key.1"
want '^\[plan\] m -> __ctr_b(from|upto|p(ge|le)|q(ge|le))_' 0 "no one-sided walk left"
want '^\[plan\] m -> __ctr_bat_[A-Za-z0-9]+ \[one key\] on key   \(an operation exact for ONE conjunct' 1 "key == under both bounds: the point, not between"
want '^\[plan\] m -> __ctr_bpeq_[A-Za-z0-9]+ \[one key\] on key\.0   \(an operation exact for ONE conjunct' 1 "key.0 == under both bounds: the point"
want '^\[plan\] m -> scan ' 0 "no range scanned"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] m -> ' "$E" | sort | uniq -c; exit 1; fi
# R22, over memoria_map_struct_key's queries on user-type keys (a struct, a
# tuple struct ordered by its own RowKey, a fieldless enum, a tuple holding a
# struct): each key comparison takes the key's op; a field filter scans.
D="$FACTS/$(basename "$STRUCTK" .logos)"; E="$D/plan.err"
if [ "$(cat "$D/rc")" -ne 0 ]; then
    echo "FAIL: logosc failed on the struct-key fixture:"; cat "$E"; exit 1
fi
want '^\[plan\] t -> __ctr_bat_[A-Za-z0-9]+ \[one key\] on key   \(an operation EXACT' 1 "key == k by the point op"
want '^\[plan\] t -> __ctr_bfrom_[A-Za-z0-9]+ \[a range\] on key   \(an operation EXACT' 3 "key >= lo (struct, Desc, (P, u64))"
want '^\[plan\] t -> __ctr_bupto_[A-Za-z0-9]+ \[a range\] on key   \(an operation EXACT' 2 "key <= hi (struct, enum)"
want '^\[plan\] t -> __ctr_bupto_[A-Za-z0-9]+ \[a range\] on key   \(a covering' 1 "key < hi, filter kept"
want '^\[plan\] t -> __ctr_bbtw_[A-Za-z0-9]+ \[a bounded range\] on key   \(an operation EXACT' 1 "lo <= key <= hi"
# `e.key.a` is a field OF the key column, not a column: the walker names a
# column only by a field of the bare row variable, so neither side is one.
want '^\[plan\] t -> scan \[every row\]   \(neither side of the filter is a column' 1 "key.a == x is a filter (no field access path)"
want '^\[plan\] t -> scan \[every row\]   \(the query asks for every row' 4 "the four full scans"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] t -> ' "$E" | sort | uniq -c; exit 1; fi
echo "PASS: every sequence query reached its declared producer"
