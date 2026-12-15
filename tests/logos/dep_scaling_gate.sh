#!/usr/bin/env bash
# dep_scaling_gate — unused dependency archives cost a small constant each (ADR 0046 D1, Rn).
#
#   dep_scaling_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. Before R2/R3 every linked archive's whole symbol set was copied
# into one set (25.3M Ir per synthetic archive) and its exports catalog decoded
# (2.8M), whether the program used the archive or not; `vp` also took
# `Vec<i64>` instances from archives it did not import. The full measurement is
# tests/scale/dep_scaling.sh (N up to 100, archives the size of liblogos-lang);
# this gate is its small-N form.
#
# Archives go to $WORK/lib, apart from the sources (a -L directory is also
# indexed for `.logos` files; see dep_digest_gate.sh).
#
# WHAT IS ASSERTED. K synthetic modules (gen_dep_archives.py, P packages of I
# groups) are built with --emit-module, then tests/scale/{hw,vp}.logos:
#  1. CONTROL. Each archive defines symbols that `vp`'s own object defines (its
#     Vec<i64> instances) and has at least MIN_SYMS symbols: an archive the
#     population wrongly admitted would change vp's object, and a cost per
#     symbol of even 1/4 of the old one would exceed the bound.
#  2. hw and vp compiled with `-l` for the K archives are byte-identical to the
#     compile without them: an archive the program does not import supplies nothing.
#  3. callgrind Ir of hw grows by less than BOUND per archive.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo}"
WORK="${4:?work dir}"
K=2 P=4 I=8
BOUND=1000000 MIN_SYMS=3000
fail() { echo "FAIL: $*"; exit 1; }
rm -rf "$WORK" && mkdir -p "$WORK/lib" "$WORK/tmp" || fail "cannot make $WORK"
export TMPDIR="$WORK/tmp"

python3 "$REPO/tests/scale/gen_dep_archives.py" "$WORK/src" "$K" --packages "$P" --items "$I" >/dev/null \
    || fail "generator failed"
# Serially: lt is the scheduler (one_scheduler_lint).
for ((k = 0; k < K; k++)); do
    "$LOGOSC" --emit-module "$WORK/src/sd$k/sd$k.module" -L "$LIBDIR" -o "$WORK/lib/libsd$k.a" \
        > "$WORK/sd$k.log" 2>&1 || { tail -5 "$WORK/sd$k.log"; fail "building sd$k"; }
done
libs=(); for ((k = 0; k < K; k++)); do libs+=(-l "$WORK/lib/libsd$k.a"); done

for p in hw vp; do
    "$LOGOSC" -O2 -c "$REPO/tests/scale/$p.logos" -o "$WORK/${p}0.o" > /dev/null 2>&1 || fail "$p without archives"
    "$LOGOSC" -O2 -c "$REPO/tests/scale/$p.logos" "${libs[@]}" -o "$WORK/${p}K.o" > /dev/null 2>&1 \
        || fail "$p with $K archives"
done

# 1. CONTROL
defs() { nm --defined-only "$1" 2>/dev/null | awk '$2 ~ /^[TWtw]$/ {print $3}' | sort -u; }
defs "$WORK/vp0.o" > "$WORK/vp.defs"
for ((k = 0; k < K; k++)); do
    defs "$WORK/lib/libsd$k.a" > "$WORK/sd$k.defs"
    n=$(wc -l < "$WORK/sd$k.defs")
    [ "$n" -ge "$MIN_SYMS" ] || fail "control: libsd$k.a defines $n symbols, under $MIN_SYMS"
    shared=$(comm -12 "$WORK/vp.defs" "$WORK/sd$k.defs" | wc -l)
    [ "$shared" -gt 0 ] || fail "control: libsd$k.a defines none of vp's symbols; check 2 would prove nothing"
    echo "control: libsd$k.a defines $n symbols, $shared of them also in vp's object"
done

# 2. POPULATION
for p in hw vp; do
    cmp -s "$WORK/${p}0.o" "$WORK/${p}K.o" || fail "$p's object changed with $K unused archives linked"
done
echo "objects: hw and vp identical with and without the $K archives"

# 3. COST
ir() {
    valgrind --tool=callgrind --callgrind-out-file="$WORK/cg.$1.out" "${@:2}" > "$WORK/cg.$1.log" 2>&1 \
        || fail "callgrind $1"
    grep -o 'refs: *[0-9,]*' "$WORK/cg.$1.log" | tr -dc 0-9
}
i0=$(ir 0 "$LOGOSC" -O2 -c "$REPO/tests/scale/hw.logos" -o "$WORK/tmp/c0.o")
iK=$(ir K "$LOGOSC" -O2 -c "$REPO/tests/scale/hw.logos" "${libs[@]}" -o "$WORK/tmp/cK.o")
[ -n "$i0" ] && [ -n "$iK" ] || fail "no Ir from callgrind"
per=$(( (iK - i0) / K ))
echo "cost: hw $i0 Ir, with $K archives $iK Ir: $per Ir per archive (bound $BOUND)"
[ "$per" -lt "$BOUND" ] || fail "an unused archive costs $per Ir, over $BOUND"
echo "OK"
