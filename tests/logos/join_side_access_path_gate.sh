#!/usr/bin/env bash
# join_side_access_path_gate.sh LOGOSC FIXTURE FACTS_ROOT — a join step's own
# `where` conjunct picks its access path, and a source read twice is narrowed
# for neither read. The fixture's answers are the same over a scan, so they
# cannot show the seek; the plan trace can. Over deem_join_where_other_side's
# 4 joins: own_at seeks the base `a` (x.key == k), cross_at seeks the joined
# `b` (y.key == k), and the two self-joins over `a` scan it, each saying why.
set -euo pipefail
LOGOSC="$1"
SRC="$2"
FACTS="${3:?facts root}"
. "$(dirname "$0")/facts_fold.sh"
facts_require "$FACTS" "$LOGOSC" join_side_access_path "$SRC"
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
want '^\[plan\] a -> __ctr_bat_[A-Za-z0-9]+ \[one key\] on key   \(an operation exact for that comparison, but the filter ranges' 1 "own_at: the base seeks"
want '^\[plan\] b -> __ctr_bat_[A-Za-z0-9]+ \[one key\] on key   \(an operation exact for that comparison, but the filter ranges' 1 "cross_at: the joined side seeks"
want '^\[plan\] a -> scan \[every row\]   \(the query reads this source at more than one place' 2 "the self-joins: neither read narrows"
want '^\[facts\] a access rule=scan_shared held=\[where\] failed=\[one_read\]' 2 "the self-joins' ground"
if [ "$fail" -ne 0 ]; then grep -E '^\[plan\] [a-z]+ -> ' "$E" | sort | uniq -c; exit 1; fi
echo "PASS: each join side narrows on its own conjunct, a twice-read source on none"
