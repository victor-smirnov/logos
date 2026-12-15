#!/usr/bin/env bash
# share_generics_gate — rustc share_generics(): an upstream generic instance is inlinable at -O1+ (ADR 0050 D9).
#
#   share_generics_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# Below the Speed objective rustc shares generics: a dependent calls the upstream
# instance. At -O1+ it instantiates locally, so LLVM may inline. Logos keeps the
# upstream archive's copy as the one definition and emits the body
# available_externally in the dependent.
#
# WHAT IS ASSERTED.
#  1. A user-module chain edge: sg-down's `hot` calls sg-up's keep<i64>, an instance
#     sg-up's archive defines. At -O2 sg-down's archive has no undefined reference
#     to it (inlined). CONTROLS: LOGOS_SHARE_GENERICS=1 at -O2, and -O0, keep the
#     reference (rustc shares generics at -O0).
#  2. The stdlib chain edge std → mem-core / lang: liblogos-std.a references fewer
#     upstream generic instances than std compiled with LOGOS_SHARE_GENERICS=1
#     (the control).
#  3. No exported symbol is added: an available_externally body defines nothing,
#     so sg-down's defined globals are the same with and without sharing.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || { echo "FAIL: cannot make $WORK"; exit 1; }
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$LIBDIR" && pwd)"
REPO="$(cd "$REPO" && pwd)"
export TMPDIR="$WORK/tmp"
FX=tests/logos/share_generics

emit() {   # emit <manifest> <out.a> <log> [args...]
    local m="$1" o="$2" l="$3"; shift 3
    (cd "$REPO" && "$LOGOSC" --emit-module "$m" -L "$LIBDIR" "$@" -o "$o") > "$l" 2>&1
}
undef() { nm "$1" 2>/dev/null | awk '$1=="U"{print $2}' | LC_ALL=C sort -u; }
defined() { nm -g --defined-only "$1" 2>/dev/null | awk 'NF==3{print $3}' | LC_ALL=C sort -u; }

# 1. the fixture chain edge
emit $FX/up/sg-up.module "$WORK/libsg-up.a" "$WORK/up.log" -O2 || { bad "sg-up does not build"; cat "$WORK/up.log"; }
undef_keep() { undef "$1" | grep -c '^sg_up_fixture\.\..*keep.*i64' || true; }
defined "$WORK/libsg-up.a" > "$WORK/up.defined"
grep -q '^sg_up_fixture\.\..*keep.*i64' "$WORK/up.defined" || bad "case 1: sg-up does not define keep<i64> (the fixture is vacuous)"
for v in O2 shared O0; do
    case $v in
        O2)     emit $FX/down/sg-down.module "$WORK/down-$v.a" "$WORK/down-$v.log" -O2 --extern sg-up="$WORK/libsg-up.a" ;;
        shared) LOGOS_SHARE_GENERICS=1 emit $FX/down/sg-down.module "$WORK/down-$v.a" "$WORK/down-$v.log" -O2 --extern sg-up="$WORK/libsg-up.a" ;;
        O0)     emit $FX/down/sg-down.module "$WORK/down-$v.a" "$WORK/down-$v.log" -O0 --extern sg-up="$WORK/libsg-up.a" ;;
    esac || { bad "sg-down ($v) does not build"; cat "$WORK/down-$v.log"; continue; }
    n=$(undef_keep "$WORK/down-$v.a")
    if [ "$v" = O2 ]; then
        [ "$n" = 0 ] || bad "case 1: at -O2 sg-down still calls sg-up's keep<i64> ($n undefined reference(s))"
    else
        [ "$n" -ge 1 ] || bad "case 1 control ($v): sg-down does not reference sg-up's keep<i64>; the check cannot tell inlined from shared"
    fi
done

# 3. no symbol added
cmp -s <(defined "$WORK/down-O2.a") <(defined "$WORK/down-shared.a") ||
    bad "case 3: sg-down's defined globals differ with and without sharing: $(diff <(defined "$WORK/down-O2.a") <(defined "$WORK/down-shared.a") | head -3 | tr '\n' ' ')"

# 2. the stdlib chain edge std → mem-core / lang
. "$REPO/scripts/stdlib_modules.sh"
ext=""
for m in $(stdlib_modules "$REPO"); do [ "$m" = std ] || ext="$ext --extern logos-$m=$LIBDIR/liblogos-$m.a"; done
# shellcheck disable=SC2086
LOGOS_SHARE_GENERICS=1 emit stdlib/std/logos.module "$WORK/std-shared.a" "$WORK/std.log" -O2 $ext ||
    { bad "case 2 control: std does not build with LOGOS_SHARE_GENERICS=1"; cat "$WORK/std.log"; }
gen() { undef "$1" | grep -E '^logos_(lang|mem_core|lcm_rt)\.\..*\$G' || true; }
gen "$LIBDIR/liblogos-std.a" > "$WORK/std.gen"
gen "$WORK/std-shared.a" > "$WORK/std-shared.gen"
a=$(grep -c '' "$WORK/std.gen"); c=$(grep -c '' "$WORK/std-shared.gen")
[ "$a" -lt "$c" ] || bad "case 2: liblogos-std.a references $a upstream generic instances, the shared control $c (none inlined)"
echo "std: $a upstream generic instances referenced, $c when shared"

if [ "$fail" != "0" ]; then echo "share_generics_gate: FAILED"; exit 1; fi
echo "share_generics_gate: OK"
