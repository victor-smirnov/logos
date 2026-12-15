#!/usr/bin/env bash
# clean_compile_gate.sh LOGOSC
#
# A program with nothing wrong in it compiles with NO diagnostics: the stdlib's
# own fns are checked in every compile, and a warning about one of them lands
# in the user's file at a stale line (three "type parameter 'T' is
# unused" for iter_count / iter_for_each / iter_fold, whose T is used in
# `I: Iterator<Item = T>` — the lint walked a bound's type args, not its
# associated-type equalities).
#
# The silence is evidence only if the same compile can speak, so the program
# carries one genuinely unused type parameter (U: exactly one warning) beside
# the `Item = T` shape (no warning).
#
# A second program declares a `container` (its family is emitted and compiled
# with the stdlib's bt modules): it printed `duplicate 'use logos.mem.bt.node;'`
# three times, at the user's file and at a stale line (a real
# duplicate in btfl.logos, said once per collect phase with the previous
# file's name). It must compile with no diagnostics at all.
set -u
LOGOSC="$1"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cat > "$work/clean.logos" <<'EOF'
package clean;
fn count_all<I: Iterator<Item = T>, T>(iter: I) -> i64 {
    let mut it: I = iter;
    let mut n: i64 = 0;
    while let Some(_x) = it.next() { n += 1; }
    return n;
}
fn unused_u<U>() -> i64 { return 2; }
fn main() -> i32 {
    let v: Vec<i64> = vec![1, 2, 3];
    return (count_all(v.into_iter()) + unused_u::<i32>()) as i32;
}
EOF
"$LOGOSC" "$work/clean.logos" -o "$work/clean.o" > "$work/out" 2>&1
rc=$?
if [ $rc -ne 0 ]; then echo "FAIL: compile rc=$rc"; cat "$work/out"; exit 1; fi
diags=$(grep -E ': (warning|error) ' "$work/out")
canary=$(grep -c "type parameter 'U' is unused in fn 'unused_u'" "$work/out")
other=$(printf '%s\n' "$diags" | grep -v "type parameter 'U' is unused in fn 'unused_u'" | grep -c .)
if [ "$canary" -ne 1 ]; then echo "FAIL: canary warning seen $canary times, expected 1"; cat "$work/out"; exit 1; fi
if [ "$other" -ne 0 ]; then echo "FAIL: $other unexpected diagnostics:"; printf '%s\n' "$diags" | grep -v "'unused_u'"; exit 1; fi
cat > "$work/ctr.logos" <<'EOF'
package ctr;
use logos.lcm.canon.container_item;
use logos.lcm.canon.metaclass;
use logos.mem.bt.map;
use logos.mem.bt.memstore;
use logos.mem.sync;
container Ledger { kind ordered_map; entry { key: u64, val: u64 } measure max(key); }
fn main() -> i32 { return 0i32; }
EOF
"$LOGOSC" "$work/ctr.logos" -o "$work/ctr.o" > "$work/out2" 2>&1
rc=$?
if [ $rc -ne 0 ]; then echo "FAIL: container compile rc=$rc"; cat "$work/out2"; exit 1; fi
if grep -qE ': (warning|error) |^warning' "$work/out2"; then echo "FAIL: diagnostics on the container program:"; cat "$work/out2"; exit 1; fi
echo "PASS: one canary warning, no other diagnostics; the container program compiles silently"
