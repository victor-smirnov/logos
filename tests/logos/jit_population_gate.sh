#!/usr/bin/env bash
# jit_population_gate — the dispatch JIT of `--emit-module` opens only enumerated archives (ADR 0049 R3, P5).
#
#   jit_population_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. The metaprogram JIT of `--emit-module` registered every
# `liblogos-*.a` in the lib dir (LOGOS_LIB_DIR, else the one beside logosc), not
# only the dependencies the module enumerates (`depends`, `--extern`, and their
# import tables). An incremental stdlib build therefore handed mem's JIT the
# previous build's lcm and std, and a pipelined build would hand it a
# half-written one. CONTROL, measured at main 33fb94931: with a garbage
# `liblogos-zz.a` and a truncated `liblogos-half.a` in the dir, building
# tests/logos/ctr_mod printed `logosc-metaprog: add_static_archive(...liblogos-zz.a):
# file too small to be an archive` and the same for liblogos-half.a.
#
# WHAT IS ASSERTED. ctr_mod (its `container` runs the dispatch JIT) is built
# against a copy of the stdlib dir:
#  1. CONTROL. The clean copy builds.
#  2. A garbage `liblstdlib_zz.a` (a native runtime name, which the JIT does take
#     from the dir) is attempted: its add_static_archive message appears. This
#     proves the JIT ran and read the dir in this build.
#  3. A garbage `liblogos-zz.a` and a truncated copy of liblogos-std.a named
#     `liblogos-half.a` are never opened: no message names them, the build
#     succeeds, and its archive is byte-identical to case 1.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/lib" || { echo "FAIL: cannot make $WORK"; exit 1; }
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$LIBDIR" && pwd)"
REPO="$(cd "$REPO" && pwd)"
export TMPDIR="$WORK/tmp"
LIB="$WORK/lib"
cp "$LIBDIR"/*.a "$LIBDIR"/*.group "$LIB/" || { echo "FAIL: cannot copy $LIBDIR"; exit 1; }

# One output path: without a manifest `id` the module id is derived from it.
build() {   # build <copy-to.a> <log>
    (cd "$REPO" && LOGOS_LIB_DIR="$LIB" "$LOGOSC" --emit-module tests/logos/ctr_mod/ctr_mod.module \
        -L "$LIB" -o "$WORK/libctr_mod.a") > "$2" 2>&1 && cp "$WORK/libctr_mod.a" "$1"
}

build "$WORK/clean.a" "$WORK/clean.log" || { bad "case 1: the clean copy does not build"; cat "$WORK/clean.log"; }

echo garbage > "$LIB/liblstdlib_zz.a"
build "$WORK/native.a" "$WORK/native.log" || bad "case 2: the build failed"
grep -q 'add_static_archive([^)]*liblstdlib_zz\.a)' "$WORK/native.log" ||
    bad "case 2: the JIT did not attempt liblstdlib_zz.a: it did not run, or did not read the dir"
rm -f "$LIB/liblstdlib_zz.a"

echo garbage > "$LIB/liblogos-zz.a"
head -c 100000 "$LIB/liblogos-std.a" > "$LIB/liblogos-half.a"
build "$WORK/extra.a" "$WORK/extra.log" || { bad "case 3: the build failed"; cat "$WORK/extra.log"; }
if grep -q 'liblogos-zz\.a\|liblogos-half\.a' "$WORK/extra.log"; then
    bad "case 3: an archive in the dir that the module does not enumerate was opened:"
    grep 'liblogos-zz\.a\|liblogos-half\.a' "$WORK/extra.log"
fi
cmp -s "$WORK/clean.a" "$WORK/extra.a" || bad "case 3: the archive differs from the clean build's"

if [ "$fail" != "0" ]; then echo "jit_population_gate: FAILED"; exit 1; fi
echo "jit_population_gate: OK (the dispatch JIT opens only enumerated archives)"
