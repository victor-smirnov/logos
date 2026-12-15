#!/usr/bin/env bash
# metajit_prune_gate — the metaprog round emits only the bodies its JIT can reach.
#
#   metajit_prune_gate.sh <logosc> <lib-dir> <work-dir>
#
# THE DEFECT (docs/perf/largelib-build-cost.md, candidate 4). The round's mlir_gen
# emitted every body of the program, and the JIT closure deleted the unreachable
# ones only after LLVM IR existed: logos-mem defined 17,080 functions to keep 699.
#
# WHAT IS ASSERTED. A module with a derive (so a metaprog round runs) and three
# functions no metaprogram calls is built with --stats. Summed over the rounds,
# "metajit: defined fns" must equal "metajit: REACHABLE" and "metajit: PRUNED
# bodies" must be 0: nothing is emitted that the closure then throws away.
# CONTROL, measured: the binary before this change emitted defined 131,
# REACHABLE 0, PRUNED 131; LOGOS_METAJIT_NO_PRUNE=1 (every body emitted, none
# deleted) fails here with defined 131 != REACHABLE 0.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
WORK="${3:?work dir}"
fail() { echo "FAIL: $*"; exit 1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/src" || fail "cannot make $WORK"
export TMPDIR="$WORK/tmp"

cat > "$WORK/src/d.logos" <<'EOF'
package metajit_prune;
use logos.std.compiler.metaprog;
#[derive_copy]
struct Pair { a: i64, b: i64 }
fn dead_one(a: i64) -> i64 { return a + 1; }
fn dead_two(v: &Vec<i64>) -> i64 { let mut s: i64 = 0; for x in v.iter() { s += *x; } return s; }
pub fn entry() -> i64 { let mut v: Vec<i64> = Vec::new(); v.push(dead_one(0)); return dead_two(&v); }
EOF
printf 'module metajit-prune\nid metajit_prune_fixture\nversion 0.1\nroot %s/\ndepends logos-lang\ndepends logos-mem\ndepends logos-lcm\ndepends logos-std\n' \
    "$WORK/src" > "$WORK/m.module"

"$LOGOSC" --stats --emit-module "$WORK/m.module" -L "$LIBDIR" -o "$WORK/libm.a" \
    > "$WORK/build.log" 2>&1 || { tail -5 "$WORK/build.log"; fail "building the module"; }
count() {  # the summed count printed for row "$1"
    sed -nE "s/^ +$1 +([0-9]+) +x[0-9]+ +\(count\)$/\1/p" "$WORK/build.log"
}
defined=$(count 'metajit: defined fns'); reach=$(count 'metajit: REACHABLE'); pruned=$(count 'metajit: PRUNED bodies')
[ -n "$defined" ] && [ -n "$reach" ] && [ -n "$pruned" ] \
    || { tail -30 "$WORK/build.log"; fail "--stats printed no metajit count rows (did a metaprog round run?)"; }
[ "$pruned" -eq 0 ] || fail "PRUNED bodies $pruned: the round emitted bodies its JIT cannot reach"
[ "$defined" -eq "$reach" ] || fail "defined fns $defined != REACHABLE $reach"
echo "ok: metajit defined $defined, reachable $reach, pruned $pruned"
