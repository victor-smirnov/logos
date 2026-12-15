#!/usr/bin/env bash
# metajit_dyn_gate — a metaprog handler can dispatch through a trait object.
#
#   metajit_dyn_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. mlir_gen emits each vtable as a zero placeholder and records its
# slots in `logos.vtable_specs`; only the object pipeline filled the
# placeholders in. The metaprog JIT ran its module with zero vtables, so a
# handler calling through `&dyn Tv` jumped to address 0 and logosc died with
# SIGSEGV. The fill now runs in lower_mlir_to_llvm_dialect, which every
# pipeline uses.
#
# WHAT IS ASSERTED. tests/logos/metajit_dyn/lib: a handler calls `d.v()` on a
# `&dyn Tv` and emits `made()` returning the value it got (41). The module
# builds, and a program using it prints "made=41".
# CONTROL, measured: the binary before the fix died with SIGSEGV (rc 139)
# building the module.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"
rm -rf "$WORK" || exit 1
mkdir -p "$WORK/tmp" "$WORK/lib" || exit 1
WORK="$(cd "$WORK" && pwd)"     || exit 1
REPO="$(cd "$REPO" && pwd)"     || exit 1
LIBDIR="$(cd "$LIBDIR" && pwd)" || exit 1
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail() { echo "FAIL: $*"; exit 1; }
export TMPDIR="$WORK/tmp"

( cd "$REPO" && "$LOGOSC" --emit-module tests/logos/metajit_dyn/lib/metajit-dyn.module \
    -L "$LIBDIR" -o "$WORK/lib/libmetajit-dyn.a" ) > "$WORK/emit.log" 2>&1
rc=$?
[ "$rc" = 0 ] || { tail -5 "$WORK/emit.log"; fail "building the module (rc=$rc)"; }
( cd "$REPO" && "$LOGOSC" tests/logos/metajit_dyn/use/use.logos -L "$LIBDIR" -L "$WORK/lib" \
    -l "$WORK/lib/libmetajit-dyn.a" -o "$WORK/use.o" ) > "$WORK/use.log" 2>&1 \
    || { tail -5 "$WORK/use.log"; fail "compiling the consumer"; }
archives=()
for a in "$LIBDIR"/liblstdlib*.a "$LIBDIR"/liblogos-*.a; do [ -f "$a" ] && archives+=("$a"); done
cc "$WORK/use.o" -Wl,--start-group "${archives[@]}" "$WORK/lib/libmetajit-dyn.a" -Wl,--end-group \
    -lpthread -lm -lstdc++ -o "$WORK/use" > "$WORK/link.log" 2>&1 || { tail -5 "$WORK/link.log"; fail "link"; }
out=$("$WORK/use") || fail "the consumer exited non-zero"
[ "$out" = "made=41" ] || fail "printed '$out', expected 'made=41'"
echo "ok: $out"
