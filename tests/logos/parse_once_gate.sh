#!/usr/bin/env bash
# parse_once_gate — a module build parses each of its source files once.
#
#   parse_once_gate.sh <logosc> <lib-dir> <work-dir>
#
# THE DEFECT (docs/perf/largelib-build-cost.md, candidate 1). emit_module loaded
# each file of a module as a separate root, and each load parsed that root's
# whole `use` closure again: logos-lang parsed its 70 files 7,483 times.
#
# WHAT IS ASSERTED. A module of five files in four packages, two of them using a
# shared one (po.base, two files) and one using both, is built with --stats.
# Its "parse: N files, M parses" line must read N = 5 and M = N.
# CONTROL, measured: with one load per root (the old emit_module loop) the line
# reads "5 files, 15 parses".
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
WORK="${3:?work dir}"
fail() { echo "FAIL: $*"; exit 1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/src/base" "$WORK/src/a" "$WORK/src/b" "$WORK/src/top" \
    || fail "cannot make $WORK"
export TMPDIR="$WORK/tmp"
S="$WORK/src"

cat > "$S/base/one.logos" <<'EOF'
package po.base;
pub fn base_one() -> i64 { return 1; }
EOF
cat > "$S/base/two.logos" <<'EOF'
package po.base;
pub fn base_two() -> i64 { return base_one() + 1; }
EOF
cat > "$S/a/a.logos" <<'EOF'
package po.a;
use po.base;
pub fn a_val() -> i64 { return base_one() + 10; }
EOF
cat > "$S/b/b.logos" <<'EOF'
package po.b;
use po.base;
pub fn b_val() -> i64 { return base_two() + 20; }
EOF
cat > "$S/top/top.logos" <<'EOF'
package po.top;
use po.a;
use po.b;
pub fn top_val() -> i64 { return a_val() + b_val(); }
EOF
printf 'module po\nid po_parse_once\nversion 0.1\nroot %s/\n' "$S" > "$WORK/po.module"

"$LOGOSC" -O0 --stats --emit-module "$WORK/po.module" -L "$LIBDIR" -o "$WORK/libpo.a" \
    > "$WORK/build.log" 2>&1 || { tail -5 "$WORK/build.log"; fail "building the module"; }
line=$(grep -E '^  parse: [0-9]+ files, [0-9]+ parses$' "$WORK/build.log") \
    || { tail -20 "$WORK/build.log"; fail "--stats printed no 'parse: N files, M parses' line"; }
read -r files parses < <(sed -E 's/^  parse: ([0-9]+) files, ([0-9]+) parses$/\1 \2/' <<< "$line")
[ "$files" -eq 5 ] || fail "$line: expected the module's 5 files"
[ "$parses" -eq "$files" ] || fail "$line: a file was parsed more than once"
echo "ok: $line"
