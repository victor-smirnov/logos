#!/bin/bash
# deem_circuit_tick_scale_gate.sh LOGOSC LIB_DIR
#
# A TICK COSTS ITS DELTA, NOT THE STATE (ADR 0033). Answer checks cannot see
# this: a circuit that walks its whole state per tick returns the right rows.
# For each shape, callgrind instructions at N and 4N rows, loaded by one first
# tick and then ticked one row at a time:
#   tick  = (Ir with T ticks - Ir with 0 ticks) / T, ratio at most TICK_X100
#   first = Ir with 0 ticks, ratio at most FIRST_X100 (linear load is 4x)
# Instructions, not time: the box may be loaded.
set -u
LOGOSC="${1:?logosc}"; LIB="${2:?lib dir}"
N=1500; T=20
TICK_X100=135    # measured at the gate's birth: reach 110, keyed 97, distinct 96, anti and left near 100
FIRST_X100=600   # measured: reach 400; a walk per round was 1410
for t in valgrind cc; do
    command -v "$t" > /dev/null 2>&1 || { echo "FAIL(2): $t is not installed: this gate MEASURES"; exit 2; }
done
D=$(mktemp -d); trap 'rm -rf "$D"' EXIT

prog() { # shape-body extra-init n t
cat <<EOF
package demo;
use logos.std.wql.wql;
use logos.std.wql.el;
use logos.lang.result;
use logos.mem.collections.vec;
use logos.mem.collections.zset;
struct A { pub a: i64, pub b: i64 }
struct B { pub a: i64, pub c: i64 }
pub deem j(xs: &[A], ys: &[B]) { $1 }
fn main() -> i32 {
    let n: i64 = $3i64; let t: i64 = $4i64;
    let mut c: JCircuit = JCircuit::new();
    let mut d: JDeltaIn = JDeltaIn::new();
    let mut i: i64 = 0i64;
    while i < n { d.xs.insert(j_row_xs(&A { a: i, b: i + 1i64 }), 1i64); $2 i = i + 1i64; }
    match c.step(&d) { Result::Ok(_o) => {} Result::Err(_e) => { return 1i32; } }
    i = 0i64;
    while i < t {
        let mut e: JDeltaIn = JDeltaIn::new();
        e.xs.insert(j_row_xs(&A { a: n + i, b: n + i + 1i64 }), 1i64);
        match c.step(&e) { Result::Ok(_o) => {} Result::Err(_e) => { return 2i32; } }
        i = i + 1i64;
    }
    return 0i32;
}
EOF
}
one() { # tag body init n t
    local s="$D/$1.logos" o="$D/$1"
    prog "$2" "$3" "$4" "$5" > "$s"
    LOGOS_LIB_DIR="$LIB" "$LOGOSC" -O2 "$s" -o "$o.o" > "$o.log" 2>&1 || { echo "compile failed" > "$o.ir"; cat "$o.log" >> "$o.ir"; return; }
    local A=(); for a in "$LIB"/liblstdlib*.a "$LIB"/liblogos-*.a; do [ -f "$a" ] && A+=("$a"); done
    for a in "$LIB"/*.a; do case "$(basename "$a")" in liblstdlib*|liblogos-*) ;; *) A+=("$a");; esac; done
    cc "$o.o" -Wl,--start-group "${A[@]}" -Wl,--end-group -lpthread -lm -lstdc++ -Wl,--gc-sections -Wl,--allow-multiple-definition -o "$o" 2>> "$o.log" || { echo "link failed" > "$o.ir"; return; }
    valgrind --tool=callgrind --callgrind-out-file=/dev/null "$o" 2>&1 > /dev/null | awk '/Collected/ {print $NF}' > "$o.ir"
}

REACH='rel path(a: i64, b: i64) { from xs e select (e.a, e.b); from path p join xs e on p.b == e.a select (p.a, e.b); } from path p where p.a == 0i64 select (p.b)'
KEYED='from xs x join ys y on x.a == y.a select (x.b, y.c)'
DIST='from xs x select distinct (x.a)'
ANTI='from xs x anti join ys y on x.a == y.a select (x.b)'
LEFT='from xs x left join ys y on x.a == y.a select (x.b)'
YI='d.ys.insert(j_row_ys(\&B { a: i, c: i }), 1i64);'
YI=${YI//\\/}
names=(reach keyed distinct anti left); bodies=("$REACH" "$KEYED" "$DIST" "$ANTI" "$LEFT"); inits=("" "$YI" "" "$YI" "$YI")
for s in 0 1 2 3 4; do
    for n in $N $((N*4)); do for t in 0 $T; do
        one "${names[$s]}_${n}_$t" "${bodies[$s]}" "${inits[$s]}" "$n" "$t"
    done; done
done

rc=0
for s in 0 1 2 3 4; do
    nm=${names[$s]}
    for f in "$D/${nm}_${N}_0" "$D/${nm}_${N}_$T" "$D/${nm}_$((N*4))_0" "$D/${nm}_$((N*4))_$T"; do
        v=$(cat "$f.ir" 2>/dev/null)
        case "$v" in ''|*[!0-9]*) echo "FAIL(2): $nm: no measure from $(basename "$f"): $v"; exit 2;; esac
    done
    a0=$(cat "$D/${nm}_${N}_0.ir"); at=$(cat "$D/${nm}_${N}_$T.ir")
    b0=$(cat "$D/${nm}_$((N*4))_0.ir"); bt=$(cat "$D/${nm}_$((N*4))_$T.ir")
    ta=$(( (at-a0)/T )); tb=$(( (bt-b0)/T ))
    rt=$(( tb*100/ta )); rf=$(( b0*100/a0 ))
    echo "$nm: tick $ta -> $tb Ir (x$rt/100), first $a0 -> $b0 Ir (x$rf/100)"
    [ "$rt" -le "$TICK_X100" ] || { echo "FAIL: $nm: a tick grew x$rt/100 with the state, ceiling $TICK_X100"; rc=1; }
    [ "$rf" -le "$FIRST_X100" ] || { echo "FAIL: $nm: the first tick grew x$rf/100 for 4x rows, ceiling $FIRST_X100"; rc=1; }
done
exit $rc  # lint:exit-ok — rc is the literal 0 or 1 set above
