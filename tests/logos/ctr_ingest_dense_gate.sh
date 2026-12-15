#!/usr/bin/env bash
# ctr_ingest_dense_gate.sh LOGOSC FIXTURE LIB_DIR EXTRACTOR
#
# ADR 0020 §10 step 4, the INGESTION GATE (the second load-bearing benchmark,
# peer of logos_09_ctr_point_parity): dense i64 -> i64 rows in key order into
# an empty ordered_map through `insert into`, priced in instructions per row
# under callgrind, a deterministic count rather than a timing.
#
# THE MEASURE. The fixture (`pass/deem_ingest_dense`) is compiled twice, at its
# N and at N/2; the per-row cost is
#     (Ir(restock @ N) - Ir(restock @ N/2)) / (N/2)
# over the inclusive cost of the deem `restock` (`#[inline(never)]` on the deem:
# LLVM would otherwise inline its query fn into main): the query that reads the
# slice, the statement's checks, and the bulk build of the leaves and
# branches. The difference cancels what does not scale with N (the store, the
# empty tree, the call). Building the source slice is outside `restock`.
# The fixture is compiled at -O2, as the stdlib archives are
# (LOGOS_LIB_OPT) and as the C++ baseline is (Release); logosc's default
# -O0 prices debug code (301 Ir/row on the day the gate landed).
#
# THE BASELINE, C++ Memoria (the floor): `examples/ingest_map.cpp`, the same
# rows (2k -> k ascending) through `Map<BigInt, BigInt>::append` (its producer
# fills the batch buffer inside `append`). Measured the same way,
# inclusive Ir of `append` at 200000 and 100000 rows, on
# ~/cxx/mbuild-writ (Release, memoria-writ 2891c4598): 43 Ir/row. An older
# build (~/cxx/mbuild, memoria) measured 321 Ir/row; the ADR's
# "291 against about 321" was against that build.
#
# THE CEILING is a ratchet on Logos' own measure, not yet the floor: 100 at
# -O2 on the day the gate landed (2.3x the floor), ceiling 105. 73 once the
# primitive comparison and Clone impls were `#[inline]` (an out-of-line
# `i64::cmp` per row from another archive) and the key-order check's identity
# loop folded away: ceiling 76. 37 once a full FSE leaf is a region clone of
# the first one with its cells overwritten (no format/price/reserve per
# leaf): ceiling 40, under CXX_FLOOR. Lower it with each reduction.
#
# THE PATH. On the N run the gate also asserts the bulk path: one
# dml_insert -> dml_put_run call, one dml_put_run -> insert_run (the rows read
# in place), and no per-row lookup (dml_has, or the bt_descend_find it
# inlines to at -O2). A per-row statement returns the
# same answer and passes the fixture; it would not pass these.
set -euo pipefail

LOGOSC="${1:?logosc path}"
FIXTURE="${2:?fixture .logos}"
LIB_DIR="${3:?stdlib archive dir}"
EXTRACTOR="${4:?callgrind_calls.py path}"

CXX_FLOOR=43
CEIL_ROW=40

for f in "$LOGOSC" "$FIXTURE" "$EXTRACTOR"; do
    if [ ! -e "$f" ]; then echo "FAIL(2): missing input: $f"; exit 2; fi
done
for t in valgrind callgrind_annotate; do
    if ! command -v "$t" > /dev/null 2>&1; then
        echo "FAIL(2): $t is not installed — this gate MEASURES and has no verdict without it."
        exit 2
    fi
done
N=$(sed -n 's/^const N: u64 = \([0-9]*\)u64;.*/\1/p' "$FIXTURE" | head -1)
[ -n "$N" ] || { echo "FAIL(2): could not read const N from $FIXTURE"; exit 2; }
H=$(( N / 2 ))

TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT
shopt -s nullglob
ARCHIVES=("$LIB_DIR"/liblstdlib*.a "$LIB_DIR"/liblogos-*.a)
for a in "$LIB_DIR"/*.a; do
    case "$(basename "$a")" in liblstdlib*|liblogos-*) ;; *) ARCHIVES+=("$a") ;; esac
done

# build_run TAG ROWS: compile the fixture at ROWS, run it, profile it.
build_run() {
    local tag="$1" rows="$2"
    sed "s/^const N: u64 = [0-9]*u64;/const N: u64 = ${rows}u64;/" "$FIXTURE" > "$TMPD/$tag.logos"
    if ! "$LOGOSC" -O2 "$TMPD/$tag.logos" -o "$TMPD/$tag.o" > "$TMPD/$tag.cc" 2>&1; then
        echo "FAIL(2): logosc failed on $FIXTURE at N=$rows:"; cat "$TMPD/$tag.cc"; exit 2
    fi
    if ! cc "$TMPD/$tag.o" -Wl,--start-group "${ARCHIVES[@]}" -Wl,--end-group \
            -lpthread -lm -lstdc++ -Wl,--gc-sections -Wl,--allow-multiple-definition \
            -o "$TMPD/$tag" > "$TMPD/$tag.link" 2>&1; then
        echo "FAIL(2): link failed:"; cat "$TMPD/$tag.link"; exit 2
    fi
    set +e
    "$TMPD/$tag" > "$TMPD/$tag.out" 2>&1
    local rc=$?
    set -e
    if [ "$rc" != 0 ]; then
        echo "FAIL(2): the fixture exited $rc at N=$rows — a wrong answer has no price."
        cat "$TMPD/$tag.out"; exit 2
    fi
    if ! valgrind --tool=callgrind --callgrind-out-file="$TMPD/$tag.cg" "$TMPD/$tag" > /dev/null 2> "$TMPD/$tag.err"; then
        echo "FAIL(2): callgrind run failed:"; tail -20 "$TMPD/$tag.err"; exit 2
    fi
    callgrind_annotate --inclusive=yes "$TMPD/$tag.cg" > "$TMPD/$tag.ann" 2>/dev/null
}
build_run full "$N"
build_run half "$H"

ir() { { grep -E 'test[$]restock__f__' "$TMPD/$1.ann" || true; } | head -1 | awk '{ gsub(",", "", $1); print $1 }'; }
IR_F=$(ir full); IR_H=$(ir half)
if [ -z "$IR_F" ] || [ -z "$IR_H" ]; then
    echo "FAIL(2): the profile does not show the deem \`restock\` — inlined or renamed; no verdict."
    exit 2
fi
PER_ROW=$(( (IR_F - IR_H) / (N - H) ))

python3 "$EXTRACTOR" "$TMPD/full.cg" > "$TMPD/edges"
edge() { awk -F'\t' -v ca="$1" -v ce="$2" '$2 ~ ca && $3 ~ ce { n += $1 } END { print n + 0 }' "$TMPD/edges"; }
PUT_RUN=$(edge 'dml[$]dml_insert__g' '__dml_put_run__f__')
INPLACE=$(edge '__dml_put_run__f__' '__insert_run__f__')
# A lookup is `dml_has` at -O0; at -O2 it is inlined into dml_insert and
# the descent it makes, `bt_descend_find`, is the edge (the control's 200000).
LOOKUPS=$(edge 'dml[$]dml_insert__g' '__dml_has__f__|bt_descend_find')

X10=$(( PER_ROW * 10 / CXX_FLOOR ))
echo "measured: N=$N Ir(restock@N)=$IR_F Ir(restock@N/2)=$IR_H per_row=$PER_ROW Ir" \
     "ceiling=$CEIL_ROW cxx_floor=$CXX_FLOOR ratio=$((X10 / 10)).$((X10 % 10))x" \
     "put_run=$PUT_RUN in_place=$INPLACE lookups=$LOOKUPS"
fail() { echo "FAIL(1): $1"; exit 1; }
[ "$PUT_RUN" = 1 ] || fail "dml_insert handed $PUT_RUN runs to dml_put_run; the claim is one bulk run."
[ "$INPLACE" = 1 ] || fail "dml_put_run reached insert_run $INPLACE times; the rows must be read in place once."
[ "$LOOKUPS" = 0 ] || fail "$LOOKUPS per-row lookups — the run did not land whole."
[ "$PER_ROW" -le "$CEIL_ROW" ] || fail "ingestion costs $PER_ROW Ir/row; the ceiling is $CEIL_ROW (C++ floor $CXX_FLOOR)."
echo "PASS"
