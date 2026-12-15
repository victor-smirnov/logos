#!/usr/bin/env bash
# bc_liveness_scaling_gate — the borrow checker's facts grow linearly with a body.
#
#   bc_liveness_scaling_gate.sh <logosc> <lib-dir> <work-dir>
#
# THE DEFECT (docs/perf/largelib-build-cost.md, candidate 6). A repeat literal
# `[v; N]` lowers to N element temporaries, all live from their definition to
# the aggregate. Liveness was derived for every variable, so the rules held
# about N^2 var_live_on_entry rows: std's http_send ([0 as u8; 4096]) derived
# 16.9M facts over 16,836 points and took 4.3 s to check. Liveness is needed
# only for variables whose use or drop touches an origin.
#
# WHAT IS ASSERTED. `LOGOS_BC_SLOW=0` prints, per checked body, its CFG points
# and the facts its rules derived. For a body with a [7 as u8; 2048] literal and
# a reference parameter live across it, DERIVED must stay under 8 x points.
# CONTROL, measured: with liveness over every variable the same body derives
# 4,241,511 facts over 8,214 points (516 per point); now 36,947 (4.5 per point).
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
WORK="${3:?work dir}"
fail() { echo "FAIL: $*"; exit 1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || fail "cannot make $WORK"
export TMPDIR="$WORK/tmp"

cat > "$WORK/a.logos" <<'EOF'
package bc_liveness_scaling;
fn big_repeat(r: &i64) -> i64 {
    let c: [u8; 2048] = [7 as u8; 2048];
    return *r + (c[5] as i64);
}
fn main() -> i32 { let x: i64 = 3; return big_repeat(&x) as i32; }
EOF

LOGOS_BC_SLOW=0 "$LOGOSC" "$WORK/a.logos" -L "$LIBDIR" -o "$WORK/a.o" > "$WORK/build.log" 2>&1 \
    || { tail -5 "$WORK/build.log"; fail "compiling the fixture"; }
line=$(grep -E '^bc-slow: .* bc_liveness_scaling\$big_repeat' "$WORK/build.log" | head -1)
[ -n "$line" ] || { tail -5 "$WORK/build.log"; fail "no bc-slow line for big_repeat"; }
points=$(sed -nE 's/.* points=([0-9]+) .*/\1/p' <<<"$line")
derived=$(sed -nE 's/.* DERIVED=([0-9]+) .*/\1/p' <<<"$line")
[ -n "$points" ] && [ -n "$derived" ] || fail "cannot read points/DERIVED from: $line"
[ "$points" -gt 4096 ] || fail "points=$points: the literal no longer lowers to element stores; resize the fixture"
[ "$derived" -lt $((8 * points)) ] || fail "DERIVED=$derived >= 8 x points=$points: the rules derive a row per (variable, point)"
echo "ok: big_repeat points=$points derived=$derived"
