#!/usr/bin/env bash
# bc_round_defer_gate — the metaprog round borrow-checks the bodies its JIT runs
# and leaves every other body to the final check, which reports it once.
#
#   bc_round_defer_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT (docs/perf/largelib-build-cost.md, candidate 5). The round checked
# every body of its program and the final check checked them again: logos-mem
# checked 6,302 bodies twice, 3.7 of its 7.5 s of BIR time.
#
# WHAT IS ASSERTED.
#  1. A module build with a derive, under LOGOS_BC_DEFER_AUDIT=1: the round
#     deferred at least one body, and every deferred body was checked by a
#     later check ("bc-defer-audit: N deferred, 0 never checked", N > 0).
#     CONTROL, measured: the binary before this change prints no audit line.
#  2. The verdicts. Each program below has one body the checker refuses:
#     dead_body (no metaprogram calls it: deferred, refused by the final check),
#     hook_body (the handler itself) and hook_callee (a function the handler
#     calls: both run in the JIT, so refused by the round, before the JIT runs).
#     Each refusal appears exactly once, with the text the binary before this
#     change printed; the two the round refuses print no "metaprog jit" step.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/src" || { echo "FAIL: cannot make $WORK"; exit 1; }
export TMPDIR="$WORK/tmp"
F="$REPO/tests/logos/bc_round_defer"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

cat > "$WORK/src/d.logos" <<'EOF'
package bc_round_defer;
use logos.std.compiler.metaprog;
#[derive_copy]
struct Pair { a: i64, b: i64 }
fn helper(v: &Vec<i64>) -> i64 { let mut s: i64 = 0; for x in v.iter() { s += *x; } return s; }
pub fn entry() -> i64 { let mut v: Vec<i64> = Vec::new(); v.push(1); return helper(&v); }
EOF
printf 'module bc-round-defer\nid bc_round_defer_fixture\nversion 0.1\nroot %s/\ndepends logos-lang\ndepends logos-mem\ndepends logos-lcm\ndepends logos-std\n' \
    "$WORK/src" > "$WORK/m.module"
LOGOS_BC_DEFER_AUDIT=1 "$LOGOSC" --emit-module "$WORK/m.module" -L "$LIBDIR" -o "$WORK/libm.a" \
    > "$WORK/module.log" 2>&1 || { tail -5 "$WORK/module.log"; bad "building the module"; }
line=$(grep -E '^bc-defer-audit: [0-9]+ deferred, [0-9]+ never checked$' "$WORK/module.log")
if [ -z "$line" ]; then
    bad "module: no 'bc-defer-audit' line"
else
    read -r deferred unchecked < <(sed -E 's/^bc-defer-audit: ([0-9]+) deferred, ([0-9]+) never checked$/\1 \2/' <<< "$line")
    [ "$deferred" -gt 0 ] || bad "module: $line — the round deferred nothing"
    [ "$unchecked" -eq 0 ] || { bad "module: $line"; grep 'never checked:' "$WORK/module.log" | head -5; }
fi

check() {  # check <fixture> <line> <fn> <refused-by-round:0|1>
    local log="$WORK/$1.log" want="$1.logos:$2: error [fn $3]: line $2: cannot borrow 'a' as mutable more than once at a time"
    LOGOS_TRACE_DISPATCH=1 "$LOGOSC" "$F/$1.logos" -L "$LIBDIR" -o "$WORK/$1.o" > "$log" 2>&1 \
        && { bad "$1: compiled (rc=0)"; return; }
    local n; n=$(grep -cF "$want" "$log")
    [ "$n" -eq 1 ] || { bad "$1: the refusal appears $n times (want 1): $want"; tail -5 "$log"; }
    [ "$(grep -c 'error' "$log")" -eq 1 ] || { bad "$1: more than one error"; grep error "$log"; }
    if [ "$4" = 1 ] && grep -q '^\[metaprog dispatch\] metaprog jit' "$log"; then
        bad "$1: the JIT ran a body the checker refuses"
    fi
}
check dead_body   19 dead_bad     0
check hook_body   12 emit_ok_hook 1
check hook_callee  7 helper_bad   1

[ "$fail" = 0 ] && echo "ok: $line; refusals once each, the JIT's before it runs"
[ "$fail" = 0 ] || exit 1
exit 0
