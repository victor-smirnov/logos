#!/usr/bin/env bash
# dml_bulk_insert_gate.sh LOGOSC FIXTURE LIB_DIR EXTRACTOR
#
# ADR 0020 §4.3, second slice: `insert into` hands its rows to the target's
# bulk builder in key order (sorted when the query's order is not the key's),
# and a run that lands whole pays NO per-row lookup.
#
# The fixture (`pass/deem_dml_bulk_insert`) checks every statement's ANSWER
# against a BTreeMap model. The per-row path returns the same answer, so a
# statement that never reached the builder, or reached it and then looked up
# every row anyway, would pass the fixture. What is asserted here is the COUNT
# of calls behind each path, read out of callgrind: a deterministic property
# of the program, not a timing.
#
# THE EXPECTATIONS, derived by hand from the fixture's statements (the row
# counts are its `const N_*`):
#   Stock (i64 -> i64):
#     ascending into empty      N_FIRST rows   builder, lands
#     ascending above           N_ABOVE        builder, lands
#     ascending between keys    N_BETWEEN      builder refuses; per row: N_BETWEEN lookups, N_BETWEEN writes
#     ascending, a present key  3 rows         builder refuses; per row: 2 lookups (key 2 absent, key 8 present), refused
#     a key twice               2 rows         a repeated key, not given to the builder; per row: 2 lookups, refused
#     out of order              N_SCRAMBLED    sorted, builder, lands
#   Names (i64 -> str):
#     ascending into empty      N_NAMES        builder, lands
#     out of order              N_NAMES_SCRAMBLED  sorted, builder, lands
#   Tags (multimap u64 -> u64):
#     ascending into empty      N_TAGS         builder, lands
#     onto present keys         N_TAGS_MORE    builder refuses; per row: N_TAGS_MORE adds
#     out of order, keys twice  N_TAGS_SCRAMBLED  sorted stably, builder, lands
# so:
#   map statements given to the builder     = 7   (5 Stock + 2 Names)
#   multimap statements given to the builder = 3
#   map builder calls (btss_batch_insert_src) = 7, of which
#     read in place out of the rows (an i64 -> i64 run already in key
#     order: Stock's into empty, above, between, a present key) = 4
#     through the staging buffer (Stock out of order, both Names)  = 3
#   multimap builder calls (btfl_batch_insert) = 3
#   per-row lookups (dml_has)                = N_BETWEEN + 2 + 2
#   statements owning their rows (dml_own_pairs_into) = 11 (6 Stock, 2 Names,
#     3 Tags), and since every column is owned (i64, u64, String) each
#     query Vec is adopted whole: no dml_own_pairs copy at all
#   per-row map writes (dml_put)             = N_BETWEEN
#   per-row multimap adds (dml_add)          = N_TAGS_MORE
# Every count is exact and summed over all families: a landed run that still
# looked its rows up adds its row count to the lookups, and an out-of-order
# statement that skipped the sort adds N_SCRAMBLED to the lookups and writes.
set -euo pipefail

LOGOSC="${1:?logosc path}"
FIXTURE="${2:?fixture .logos}"
LIB_DIR="${3:?stdlib archive dir}"
EXTRACTOR="${4:?callgrind_calls.py path}"

for f in "$LOGOSC" "$FIXTURE" "$EXTRACTOR"; do
    if [ ! -e "$f" ]; then echo "FAIL(2): missing input: $f"; exit 2; fi
done
if [ ! -d "$LIB_DIR" ]; then echo "FAIL(2): no archive dir: $LIB_DIR"; exit 2; fi
if ! command -v valgrind > /dev/null 2>&1; then
    echo "FAIL(2): valgrind is not installed; this gate counts calls with it."
    exit 2
fi

konst() { sed -n "s/^const $1: u64 = \([0-9]*\)u64;.*/\1/p" "$FIXTURE" | head -1; }
N_BETWEEN=$(konst N_BETWEEN); N_TAGS_MORE=$(konst N_TAGS_MORE)
if [ -z "$N_BETWEEN" ] || [ -z "$N_TAGS_MORE" ]; then
    echo "FAIL(2): could not read N_BETWEEN / N_TAGS_MORE from $FIXTURE."
    exit 2
fi

TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT

if ! "$LOGOSC" "$FIXTURE" -o "$TMPD/t.o" > "$TMPD/cc.log" 2>&1; then
    echo "FAIL(2): logosc failed on $FIXTURE:"; cat "$TMPD/cc.log"; exit 2
fi
shopt -s nullglob
ARCHIVES=("$LIB_DIR"/*.a)
if [ "${#ARCHIVES[@]}" -lt 1 ]; then echo "FAIL(2): no archives in $LIB_DIR"; exit 2; fi
if ! cc "$TMPD/t.o" -Wl,--start-group "${ARCHIVES[@]}" -Wl,--end-group \
        -lpthread -lm -lstdc++ -Wl,--gc-sections -Wl,--allow-multiple-definition \
        -o "$TMPD/t" > "$TMPD/link.log" 2>&1; then
    echo "FAIL(2): link failed:"; cat "$TMPD/link.log"; exit 2
fi

set +e
"$TMPD/t" > "$TMPD/prog.out" 2>&1
PROG_RC=$?
set -e
if [ "$PROG_RC" != 0 ]; then
    echo "FAIL(2): $FIXTURE exited $PROG_RC; its own model checks failed."
    cat "$TMPD/prog.out"; exit 2
fi
if ! valgrind --tool=callgrind --callgrind-out-file="$TMPD/cg.out" \
        "$TMPD/t" > "$TMPD/cg.stdout" 2> "$TMPD/cg.err"; then
    echo "FAIL(2): callgrind run failed:"; tail -20 "$TMPD/cg.err"; exit 2
fi
if ! python3 "$EXTRACTOR" "$TMPD/cg.out" > "$TMPD/edges" 2> "$TMPD/edges.err"; then
    echo "FAIL(2): the call-edge extractor could not read the callgrind file:"
    cat "$TMPD/edges.err"; exit 2
fi
sed -i -E 's/\$M[0-9a-f]{16}//g' "$TMPD/edges"

edge() {   # edge CALLER_RE CALLEE_RE  -> summed count, or "" if no such edge
    awk -F'\t' -v ca="$1" -v ce="$2" \
        '$2 ~ ca && $3 ~ ce { n += $1 } END { if (n > 0) print n }' "$TMPD/edges"
}

PUT_RUN=$(edge 'dml[$]dml_insert__g' '__dml_put_run__f__')
ADD_RUN=$(edge 'dml[$]dml_bag_insert__g' '__dml_add_run__f__')
BTSS=$(edge '__insert_run__f__' 'pack[$]btss_batch_insert_src(_w)?__g')
INPLACE=$(edge '__dml_put_run__f__' '__insert_run__f__')
STAGED=$(edge '__insert_batch__f__' '__insert_run__f__')
BTFL=$(edge '__insert_batch__f__' 'btfl[$]btfl_batch_insert__g')
HAS=$(edge 'dml[$]dml_insert__g' '__dml_has__f__')
PUT=$(edge 'dml[$]dml_insert__g' '__dml_put__f__')
ADD=$(edge 'dml[$]dml_bag_insert__g' '__dml_add__f__')
INTO=$(edge '.' 'dml[$]dml_own_pairs_into__g')
COPY=$(edge 'dml[$]dml_own_pairs_into__g' 'dml[$]dml_own_pairs__g')

for pair in "PUT_RUN:$PUT_RUN" "ADD_RUN:$ADD_RUN" "BTSS:$BTSS" "BTFL:$BTFL" \
            "HAS:$HAS" "PUT:$PUT" "ADD:$ADD" "INPLACE:$INPLACE" "STAGED:$STAGED" "INTO:$INTO"; do
    if [ -z "${pair#*:}" ]; then
        echo "FAIL(2): the call edge for ${pair%%:*} is ABSENT from the profile —"
        echo "         inlined or renamed, so this gate cannot decide. DML edges seen:"
        awk '/dml_/ && n++ < 20' "$TMPD/edges"
        exit 2
    fi
done

echo "measured: map_runs=$PUT_RUN multimap_runs=$ADD_RUN btss_batch=$BTSS btfl_batch=$BTFL in_place=$INPLACE staged=$STAGED" \
     "lookups=$HAS puts=$PUT adds=$ADD"

fail() { echo "FAIL(1): $1"; exit 1; }
[ "$INTO" = 11 ] || fail "statements owning their rows: $INTO, expected 11."
[ -z "$COPY" ] || fail "owned rows were copied $COPY times, expected none — the query's Vec was not adopted."
[ "$PUT_RUN" = 7 ] || fail "map statements given to the builder: $PUT_RUN, expected 7 (five Stock runs, two Names runs)."
[ "$ADD_RUN" = 3 ] || fail "multimap statements given to the builder: $ADD_RUN, expected 3."
[ "$BTSS" = 7 ] || fail "map builder calls: $BTSS, expected 7 — a run reached dml_put_run but not insert_batch."
[ "$INPLACE" = 4 ] || fail "map runs read in place: $INPLACE, expected 4 — an i64 -> i64 run in key order was copied into a staging buffer."
[ "$STAGED" = 3 ] || fail "map runs through the staging buffer: $STAGED, expected 3."
[ "$BTFL" = 3 ] || fail "multimap builder calls: $BTFL, expected 3."
WANT_HAS=$((N_BETWEEN + 2 + 2))
[ "$HAS" = "$WANT_HAS" ] || fail "per-row lookups: $HAS, expected $WANT_HAS — a landed run looked its rows up, an out-of-order run was not sorted for the builder, or a refused one skipped the per-row path."
WANT_PUT=$N_BETWEEN
[ "$PUT" = "$WANT_PUT" ] || fail "per-row map writes: $PUT, expected $WANT_PUT."
[ "$ADD" = "$N_TAGS_MORE" ] || fail "per-row multimap adds: $ADD, expected $N_TAGS_MORE."
echo "PASS: every landed run, sorted when out of order, took the builder with no per-row lookup; every refused run went row by row."
