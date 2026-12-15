#!/usr/bin/env bash
# mm_find_cost_gate.sh LOGOSC LIB_DIR EXTRACTOR
#
# THE MULTIMAP POINT-READ PRICE: `find(k, &mut out)` on a `kind multimap`
# container (btfl_key_stream) reads a key's values from the key's LEAF — one
# walk of the leaf's structure stream (PkdSsrle::select_span_eq: the key's and
# the next key's symbol positions, with the values counted before each) and
# the run read straight off the leaf's column. The C++ floor is Memoria's
# `ctr::get` on the same data (frames_bench "UBigInt geo1"): 8926 Ir (C++
# f86e4071f,; 9793 before it).
#
# Data: u64 -> u64, ~50K values, runs geometric with mean 1 (empty runs
# included), random keys inserted in random order; P lookups of present keys.
# Built at -O2 (what runs; logosc's default is -O0 — the generic btfl path is
# instantiated in the probe's own object, so the flag prices it).
#
#   ANSWERS — every lookup's values match an oracle kept at insert time (the
#     count and XOR of each key's values), not read back from the tree.
#   STRUCTURE — the global path (two key selects + two rank descents + a
#     select per leaf of the run) runs only for a run the leaf does not close:
#     the leaf's last key, whose run may continue into the next leaf. At most
#     P/20 probes take it (measured: 38 of 5000).
#   PRICE — (Ir(P probes) - Ir(0 probes)) / P <= CEIL = the C++ floor: a
#     find costs no more than Memoria's on the same data. The difference of two
#     whole runs, not a function's inclusive cost: at -O2 btfl_key_stream is
#     inlined into the caller. It includes the probe loop's own work (a random
#     index, the oracle's XOR: ~250 Ir). Measured: 5236 (-O2,
#     target-cpu native; the memoria-session probe, 200K values: 5155).
#     History: 74397 — six descents per lookup, each scanning the leaf's runs
#     from an index block (seek, select g0, select g1, rank v0, rank v1, a
#     select per leaf of the run); 12054 — the leaf-local span, counting both
#     symbols per run through the generic run decoder; 7597 — over a 2-symbol
#     alphabet the walk counts a's only (b0 = pos0 - rank) and decodes a run
#     in place, one popcount per run (PkdSsrle::select_span_eq2); 5918 — the
#     host target (hardware popcnt); 5103 — the key search and the run read
#     resolve their column once, not per row; 5155 — a prefetch of the child
#     on the descent (+50 Ir, -7.5% cycles: 2330 -> 2155 per find, perf over
#     the find loop only).
#
# CONTROLS (measured when the gate landed): the leaf-local branch in
# btfl_key_stream_k taken out (the global path always) reds STRUCTURE and
# PRICE; select_span_eq2 bypassed (the generic two-symbol walk) reds PRICE.
set -euo pipefail

LOGOSC="${1:?logosc path}"
LIB_DIR="${2:?stdlib archive dir}"
EXTRACTOR="${3:?callgrind_calls.py path}"
CEIL=8926
P=5000

for f in "$LOGOSC" "$EXTRACTOR"; do
    if [ ! -e "$f" ]; then echo "FAIL(2): missing input: $f"; exit 2; fi
done
for t in valgrind callgrind_annotate; do
    if ! command -v "$t" > /dev/null 2>&1; then
        echo "FAIL(2): $t is not installed — this gate MEASURES and has no verdict without it."
        exit 2
    fi
done

TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT
cat > "$TMPD/mm.logos" <<EOF
package test;

use logos.lcm.canon.container_item;
use logos.lcm.canon.metaclass;
use logos.mem.bt.map;
use logos.mem.bt.memstore;
use logos.mem.sync;
use logos.mem.collections.vec;
use logos.lang.result;
use logos.lang.option;
use logos.std.io;
use logos.std.fmt;

extern fn getenv(name: *const u8) -> *const u8;
extern fn atoll(s: *const u8) -> i64;

container Tags {
    kind multimap;
    stream keys {
        entry { key: u64 }
        measure max(key);
        ops { seek(max(key)); insert; remove; }
    }
    stream values {
        entry { val: u64 }
        measure count;
        ops { select(count); scan(val); bulk_append; }
    }
}

// xorshift64: no carries (the arithmetic is checked).
fn rnd(s: &mut u64) -> u64 {
    let mut x: u64 = *s;
    x = x ^ (x << 13u64);
    x = x ^ (x >> 7u64);
    x = x ^ (x << 17u64);
    *s = x;
    return x;
}

fn main() -> i32 {
    let mut store: Arc<MemoryStore> = store_new();
    let snap: Rc<dyn Snapshot> = store_fork_rc(&mut store);
    let m = create_ctr::<typeof(Tags)>(&snap, 1u64).unwrap();
    let mut seed: u64 = 42u64;
    let mut keys: Vec<u64> = Vec::<u64>::new();
    let mut xs: Vec<u64> = Vec::<u64>::new();
    let mut ns: Vec<usize> = Vec::<usize>::new();
    let mut total: u64 = 0u64;
    while total < 50000u64 {
        let k: u64 = rnd(&mut seed);
        let mut vals: Vec<u64> = Vec::<u64>::new();
        let mut x: u64 = 0u64;
        // geometric, p = 1/2: failures before the first success
        while (rnd(&mut seed) & 1u64) == 0u64 { let v: u64 = rnd(&mut seed); x = x ^ v; vals.push(v); }
        total = total + (vals.len() as u64);
        if m.insert(k, &vals).unwrap() { keys.push(k); xs.push(x); ns.push(vals.len()); }
    }
    let p: *const u8 = unsafe { getenv("MM_PROBES\\0".as_ptr()) };
    let mut probes: u64 = 0u64;
    if p != (0 as *const u8) { probes = unsafe { atoll(p) } as u64; }
    let mut out: Vec<u64> = Vec::<u64>::new();
    let n: u64 = keys.len() as u64;
    let mut bad: u64 = 0u64;
    let mut q: u64 = 0u64;
    while q < probes {
        let i: usize = (rnd(&mut seed) % n) as usize;
        out.clear();
        if !m.find(keys[i], &mut out) { bad = bad + 1u64; }
        let mut x: u64 = 0u64;
        let mut j: usize = 0;
        while j < out.len() { x = x ^ out[j]; j = j + 1; }
        if x != xs[i] || out.len() != ns[i] { bad = bad + 1u64; }
        q = q + 1u64;
    }
    println!("keys {} values {} level {} bad {}", keys.len(), total, m.level(), bad);
    if bad != 0u64 { return 1i32; }
    return 0i32;
}
EOF
if ! "$LOGOSC" "$TMPD/mm.logos" -O2 -o "$TMPD/t.o" > "$TMPD/cc.log" 2>&1; then
    echo "FAIL(2): logosc failed on the probe:"; cat "$TMPD/cc.log"; exit 2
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
set +e
MM_PROBES=$P "$TMPD/t" > "$TMPD/prog.out" 2>&1
RC=$?
set -e
cat "$TMPD/prog.out"
if [ "$RC" != 0 ]; then
    echo "FAIL(1): lookups disagree with the insert-time oracle (rc $RC) — a price of wrong answers is no price."
    exit 1
fi
ir_total() { awk '/^summary:/ { print $2 }' "$1"; }
if ! MM_PROBES=0 valgrind --tool=callgrind --callgrind-out-file="$TMPD/cg0.out" "$TMPD/t" > /dev/null 2> "$TMPD/cg.err" \
   || ! MM_PROBES=$P valgrind --tool=callgrind --callgrind-out-file="$TMPD/cg.out" "$TMPD/t" > /dev/null 2>> "$TMPD/cg.err"; then
    echo "FAIL(2): callgrind run failed:"; tail -20 "$TMPD/cg.err"; exit 2
fi
IR0=$(ir_total "$TMPD/cg0.out")
IR1=$(ir_total "$TMPD/cg.out")
if [ -z "$IR0" ] || [ -z "$IR1" ]; then echo "FAIL(2): no callgrind summary line; no verdict."; exit 2; fi
python3 "$EXTRACTOR" "$TMPD/cg.out" > "$TMPD/edges"
# The global path ends in one btfl_stream_rows call per lookup (its selects inlined).
FALLBACK=$(awk -F'\t' '$3 ~ /btfl[$]btfl_stream_rows__g__/ { n += $1 } END { print n + 0 }' "$TMPD/edges")
PER=$(( (IR1 - IR0) / P ))
echo "measured: probes=$P global_path=$FALLBACK Ir/find=$PER ceiling=$CEIL (the C++ floor)"
fail() { echo "FAIL(1): $1"; exit 1; }
[ "$FALLBACK" -le $(( P / 20 )) ] || fail "$FALLBACK of $P lookups took the global path — only a leaf's last key may."
[ "$PER" -le "$CEIL" ] || fail "a multimap find costs $PER Ir; the ceiling is the C++ floor, $CEIL."
echo "PASS"
