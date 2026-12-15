#!/usr/bin/env bash
# row_cell_access_path_gate.sh LOGOSC FIXTURE FACTS_ROOT — ADR 0020 §10 step 5:
# a row cell as an access path. The fixture's answers are the same when the
# comparison is a filter over a scan, so they cannot show that the planner
# stopped seeing `cell(e.val, N) == v`; the plan trace can. Over
# memoria_row_cell_access's 8 equality queries: the clustered table's
# `op entry.val cell eq` 5 times, exact, the filter dropped (an int cell by a
# parameter and by a literal, a string cell by a parameter, on the indexed and
# the plain table); once in a join, for the base's own cell, the filter kept,
# and once for the joined side's (`p`) own cell;
# the heap table's op once; a string literal carries no bound and scans. Over
# its 8 range queries: `ge`, `gt`, `le`, `lt` (the cell on either side, an int
# and a string cell, indexed, plain and heap), each exact with the filter
# dropped, and two bounds narrowing by the first.
set -euo pipefail
LOGOSC="$1"
SRC="$2"
FACTS="${3:?facts root}"
. "$(dirname "$0")/facts_fold.sh"
facts_require "$FACTS" "$LOGOSC" row_cell_access_path "$SRC"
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
want '^\[plan\] t -> clustered_rows_cell_eq \[one key\] on val\.cell   \(an operation EXACT' 5 "cell == v, the filter dropped"
want '^\[plan\] t -> clustered_rows_cell_eq \[one key\] on val\.cell   \(an operation exact for ONE conjunct' 1 "the join base's cell, the filter kept"
want '^\[plan\] p -> clustered_rows_cell_eq \[one key\] on val\.cell   \(an operation exact for ONE conjunct' 1 "the join side's cell, the filter kept"
want '^\[plan\] h -> heap_rows_cell_eq \[one key\] on val\.cell   \(an operation EXACT' 1 "the heap table's cell"
want '^\[plan\] t -> scan \[every row\]   \(the comparison carries no bound' 1 "a string literal: a filter over a scan"
want '^\[plan\] t -> clustered_rows_cell_ge \[a range\] on val\.cell   \(an operation EXACT' 1 "cell >= v"
want '^\[plan\] t -> clustered_rows_cell_gt \[a range\] on val\.cell   \(an operation EXACT' 1 "cell > 3"
want '^\[plan\] t -> clustered_rows_cell_le \[a range\] on val\.cell   \(an operation EXACT' 1 "cell <= v, the plain table"
want '^\[plan\] t -> clustered_rows_cell_lt \[a range\] on val\.cell   \(an operation EXACT' 3 "v > cell read the other way; a string cell < s, indexed and plain"
want '^\[plan\] t -> clustered_rows_cell_ge \[a range\] on val\.cell   \(an operation exact for ONE conjunct' 1 "two bounds: one narrows, the other filters"
want '^\[plan\] h -> heap_rows_cell_lt \[a range\] on val\.cell   \(an operation EXACT' 1 "the heap table's range"
if [ "$fail" -ne 0 ]; then grep -E '^\[plan\] [a-z]+ -> ' "$E" | sort | uniq -c; exit 1; fi
echo "PASS: every cell comparison reached its declared producer"
