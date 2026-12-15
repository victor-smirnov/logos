#!/usr/bin/env bash
# tree_parent_descent_gate.sh LOGOSC FIXTURE LIB_DIR EXTRACTOR — ADR 0048 R10.2:
# `parent == v` over a tree source costs two `select0` and one `rank1` whatever
# the size, and `count()` under it two `select0` (one `rank1` more when a child
# bound cuts it). pass/memoria_tree_parent_descent runs the same queries over
# two families of 2000 and 20000 nodes. The answers are the fixture's
# (.expected, vs an independent model); this asserts the cost, as call counts
# read from callgrind (a count is deterministic on a shared box; a time is not):
#   1. the fan-out reporter is called 3 times by each size's queries, enters
#      `symseq_select` exactly 12 times (2 per call) and `symseq_rank` 2 times
#      (once per call with a child bound);
#   2. the parent run is built 2 times by each size's queries, enters
#      `symseq_select` 8 times (2 per call) and `symseq_rank` 4 (1 per call); its
#      walk reads the bits exactly 4 times (one window per query, at most 500
#      children);
#   3. no other producer is entered (`__tree_rows_`/`_span_`/`_at_`/`_from_`/
#      `_upto_`): no scan answered a `parent ==`.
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
# Two families with one declaration are one generated type (content-hashed), so
# the sizes are told apart by the CALLER.
edge() { awk -F'\t' -v ca="$1" -v ce="$2" '$2 ~ ca && $3 ~ ce { n += $1 } END { print n + 0 }' "$TMPD/edges"; }
fs=$(edge '^test[$]s_fanc?_run' '__tree_fan_')
fl=$(edge '^test[$]l_fanc?_run' '__tree_fan_')
fsel=$(edge '__tree_fan_' 'symseq_select__')
frk=$(edge '__tree_fan_' 'symseq_rank__')
if [ "$fs" -ne 3 ] || [ "$fl" -ne 3 ]; then echo "FAIL: fan-out reporter calls: n = 2000 $fs, n = 20000 $fl (want 3 each)"; fail=1; fi
if [ "$fsel" -ne 12 ] || [ "$frk" -ne 2 ]; then echo "FAIL: the fan-out reporter entered select $fsel times and rank $frk (want 12 and 2)"; fail=1; fi
ps=$(edge '^test[$]s_kids_run' '__tree_par_')
pl=$(edge '^test[$]l_kids_run' '__tree_par_')
psel=$(edge '__tree_par_' 'symseq_select__')
prk=$(edge '__tree_par_' 'symseq_rank__')
rd=$(edge 'Edges__fill__' 'symseq_read__')
if [ "$ps" -ne 2 ] || [ "$pl" -ne 2 ]; then echo "FAIL: parent run builds: n = 2000 $ps, n = 20000 $pl (want 2 each)"; fail=1; fi
if [ "$psel" -ne 8 ] || [ "$prk" -ne 4 ] || [ "$rd" -ne 4 ]; then echo "FAIL: the parent run entered select $psel, rank $prk, read $rd times (want 8, 4, 4)"; fail=1; fi
rp=$(awk -F'\t' '$3 ~ /__tree_rows_|__tree_span_|__tree_at_|__tree_from_|__tree_upto_/ { n += $1 } END { print n + 0 }' "$TMPD/edges")
if [ "$rp" -ne 0 ]; then
    echo "FAIL: another producer was entered $rp times:"
    awk -F'\t' '$3 ~ /__tree_rows_|__tree_span_|__tree_at_|__tree_from_|__tree_upto_/' "$TMPD/edges" | head; fail=1
fi
[ "$fail" -eq 0 ] || exit 1
echo "PASS: parent == and its count: 2 select0 + 1 rank1 per call at n = 2000 and 20000, one window read, no scan"
