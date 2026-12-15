#!/usr/bin/env bash
# seq_count_descent_gate.sh LOGOSC FIXTURE LIB_DIR EXTRACTOR — ADR 0048 R9.3b:
# a `count()` answered by a sequence's count reporter costs two ranks whatever
# the length. pass/memoria_seq_count_descent runs the same six count queries
# over two families of 12000 and 120000 symbols. The answers are the fixture's
# (.expected, vs an independent model); this asserts the cost, as call counts
# read from callgrind (a count is deterministic on a shared box; a time is not):
#   1. the reporter is called 6 times by the n = 12000 queries and 6 by the
#      n = 120000 ones, and enters `rank` exactly 24 times: 2 per call, at
#      either length;
#   2. no row producer is entered, not even constructed (`__seq_rows_`/`_at_`/
#      `_from_`/`_upto_`/`_sym_`/`_span_`, the stream's `next*`, the handle's
#      `read`): no row was decoded to answer a count.
# The program's own exit status is checked first: counts from a failing run
# would describe a different execution.
set -euo pipefail
LOGOSC="${1:?logosc}"; FIXTURE="${2:?fixture}"; LIB_DIR="${3:?lib dir}"; EXTRACTOR="${4:?extractor}"
if ! command -v valgrind > /dev/null 2>&1; then
    echo "FAIL(2): valgrind is not installed: this gate measures call counts and has no verdict without it"; exit 2
fi
TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT
if ! "$LOGOSC" "$FIXTURE" -o "$TMPD/t.o" > "$TMPD/cc.log" 2>&1; then
    echo "FAIL(2): logosc failed:"; cat "$TMPD/cc.log"; exit 2
fi
shopt -s nullglob
ARCHIVES=("$LIB_DIR"/liblstdlib*.a "$LIB_DIR"/liblogos-*.a)
for a in "$LIB_DIR"/*.a; do
    case "$(basename "$a")" in liblstdlib*|liblogos-*) ;; *) ARCHIVES+=("$a") ;; esac
done
if ! cc "$TMPD/t.o" -Wl,--start-group "${ARCHIVES[@]}" -Wl,--end-group \
        -lpthread -lm -lstdc++ -Wl,--gc-sections -Wl,--allow-multiple-definition \
        -o "$TMPD/t" > "$TMPD/link.log" 2>&1; then
    echo "FAIL(2): link failed:"; cat "$TMPD/link.log"; exit 2
fi
if ! "$TMPD/t" > "$TMPD/prog.out" 2>&1; then
    echo "FAIL(2): the fixture itself failed:"; cat "$TMPD/prog.out"; exit 2
fi
if ! valgrind --tool=callgrind --callgrind-out-file="$TMPD/cg.out" "$TMPD/t" > /dev/null 2> "$TMPD/cg.err"; then
    echo "FAIL(2): callgrind run failed:"; tail -20 "$TMPD/cg.err"; exit 2
fi
if ! python3 "$EXTRACTOR" "$TMPD/cg.out" > "$TMPD/edges" 2> "$TMPD/edges.err"; then
    echo "FAIL(2): extractor:"; cat "$TMPD/edges.err"; exit 2
fi
sed -i -E 's/\$M[0-9a-f]{16}//g' "$TMPD/edges"
fail=0
# 1. Two families with one declaration are one generated type (the family is
#    content-hashed), so the count reporter is one function; the lengths are
#    told apart by the CALLER: each `s_*`/`l_*` query enters it twice (k = 0, 3),
#    and the reporter enters `rank` exactly twice per call at either length.
edge() { awk -F'\t' -v ca="$1" -v ce="$2" '$2 ~ ca && $3 ~ ce { n += $1 } END { print n + 0 }' "$TMPD/edges"; }
cs=$(edge '^test[$]s_(count|rank|range)_run' '__seq_count_')
cl=$(edge '^test[$]l_(count|rank|range)_run' '__seq_count_')
rk=$(edge '__seq_count_' '__rank__f__')
if [ "$cs" -ne 6 ] || [ "$cl" -ne 6 ]; then
    echo "FAIL: reporter calls: n = 12000 queries $cs, n = 120000 queries $cl (want 6 each)"; fail=1
fi
if [ "$rk" -ne 24 ]; then
    echo "FAIL: the reporter entered rank $rk times over 12 calls (want 24: 2 per call at any length)"; fail=1
fi
# 2. no row producer entered.
rp=$(awk -F'\t' '$3 ~ /SeqRows__next|__read__f__|__seq_rows_|__seq_sym_|__seq_from_|__seq_upto_|__seq_at_|__seq_span_/ { n += $1 } END { print n + 0 }' "$TMPD/edges")
if [ "$rp" -ne 0 ]; then
    echo "FAIL: a row producer was entered $rp times while answering counts:"
    awk -F'\t' '$3 ~ /SeqRows__next|__read__f__|__seq_rows_|__seq_sym_|__seq_from_|__seq_upto_|__seq_at_|__seq_span_/' "$TMPD/edges" | head; fail=1
fi
[ "$fail" -eq 0 ] || exit 1
echo "PASS: count by the reporter: 2 ranks per call at n = 12000 and n = 120000, no row producer entered"
