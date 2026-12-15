#!/usr/bin/env bash
# canon-emit-ab.sh BASE_LOGOSC BASE_LIB NEW_LOGOSC NEW_LIB [JOBS]
#
# ADR 0048 R3 acceptance: Canon's emitters may change only where they read
# their decisions from, so the generated Logos source must be byte-identical.
# Population: every pass fixture that declares a container or a `kind node` /
# `kind branch`. Each is compiled (-c) by both compilers with --dump-metaprog;
# every post_quote.logos and the compile status must match.
#
# The baseline is a copy of the previous commit's logosc and lib directory,
# never a stored expectation. The dump's `// ast index:` counter is dropped;
# AB_IGNORE (an ERE) names further lines a step expects to differ, such as a
# new `use` of Canon's own module that the dump header carries.
set -uo pipefail

BASE_LOGOSC="${1:?base logosc}"; BASE_LIB="${2:?base lib dir}"
NEW_LOGOSC="${3:?new logosc}";   NEW_LIB="${4:?new lib dir}"
JOBS="${5:-$(nproc)}"

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT

mapfile -t FIX < <(grep -lE '^\s*(pub )?container [A-Z]|kind (node|branch)\b' \
    "$ROOT"/tests/logos/pass/*.logos | sort)
[ "${#FIX[@]}" -gt 0 ] || { echo "FAIL: empty population"; exit 1; }

one() {  # side logosc lib fixture
    local out="$TMPD/$1/$(basename "$4" .logos)" t=""
    mkdir -p "$out"
    grep -q '#\[test\]' "$4" && t=--test
    LOGOS_LIB_DIR="$3" "$2" $t --dump-metaprog="$out/dump" -c "$4" \
        -o "$out/t.o" >/dev/null 2>&1
    echo "status $?" > "$out/status"
    rm -f "$out/t.o"
    find "$out/dump" -type f ! -name post_quote.logos -delete 2>/dev/null
    local d
    for d in $(find "$out/dump" -name post_quote.logos 2>/dev/null); do
        grep -v -E -e '^// ast index:' ${AB_IGNORE:+-e "$AB_IGNORE"} "$d" > "$d.n"
        mv "$d.n" "$d"
    done
}
export -f one; export TMPD; export AB_IGNORE="${AB_IGNORE:-}"

for f in "${FIX[@]}"; do
    echo "base $BASE_LOGOSC $BASE_LIB $f"
    echo "new $NEW_LOGOSC $NEW_LIB $f"
done | xargs -P "$JOBS" -L 1 bash -c 'one "$0" "$1" "$2" "$3"'

if diff -r "$TMPD/base" "$TMPD/new" > "$TMPD/diff"; then
    n=$(find "$TMPD/new" -name post_quote.logos | wc -l)
    bad=$(grep -L '^status 0$' "$TMPD"/new/*/status | wc -l)
    echo "PASS: ${#FIX[@]} fixtures ($bad do not compile, on both sides alike)," \
         "$n emitted documents byte-identical"
    exit 0
fi
echo "FAIL: emission differs"
head -200 "$TMPD/diff"
exit 1
