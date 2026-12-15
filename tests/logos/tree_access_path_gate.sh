#!/usr/bin/env bash
# tree_access_path_gate.sh LOGOSC FIXTURE — ADR 0048 R10: which producer each
# query over a tree family was planned onto. The fixture's answers are the same
# under a full scan, so they cannot show a pushdown that degraded to one; the
# plan trace can. Counts are over memoria_deem_tree_source's 27 queries (13 on
# the plain tree, 14 on the labelled one):
#   R10.1: `child ==` 2 as a point; `child >=`/`>` 6 as a range (2 exact, 2
#   with another conjunct left as a filter, 2 covering `>`); `child <=` 2,
#   exact; 4 full scans with no filter (all, group by
#   parent), and 1 scan whose filter no declared operation covers (the label).
#   R10.2: `parent ==` 4 as the parent run (2 with a `child >=` conjunct left as
#   a filter); `count()` under `parent ==` 4 by the keyed reporter (fan-out),
#   and with no filter or a child range 4 by the keyless one (width), each with
#   no rows read.
set -euo pipefail
LOGOSC="$1"
SRC="$2"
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
want '^\[plan\] t -> scan \[every row\]   \(the query asks for every row' 4 "full scans"
want '^\[plan\] t -> scan \[every row\]   \(the source declares no operation' 1 "uncovered filters over a scan"
want '^\[plan\] t -> __tree_at_[A-Za-z0-9]+ \[one key\] on child   \(an operation EXACT' 2 "child == as a point"
want '^\[plan\] t -> __tree_from_[A-Za-z0-9]+ \[a range\] on child' 6 "child >= and child > as a range"
want '^\[plan\] t -> __tree_upto_[A-Za-z0-9]+ \[a range\] on child' 2 "child <= as a range"
want '^\[plan\] t -> __tree_par_[A-Za-z0-9]+ \[one key\] on parent   \(an operation EXACT' 2 "parent == as the parent run"
want '^\[plan\] t -> __tree_par_[A-Za-z0-9]+ \[one key\] on parent   \(an operation exact for ONE conjunct' 2 "parent == && child >= on the parent run"
want '^\[plan\] t -> count by reporter on __tree_fan_[A-Za-z0-9]+ ' 4 "count() under parent == by the fan-out reporter"
want '^\[plan\] t -> count by reporter on __tree_width_[A-Za-z0-9]+ ' 4 "count() over children by the width reporter"
if [ "$fail" -ne 0 ]; then grep '^\[plan\] t -> ' "$TMPD/err" | sort | uniq -c; exit 1; fi
echo "PASS: every tree query reached its declared producer"
