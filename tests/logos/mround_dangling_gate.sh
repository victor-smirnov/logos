#!/usr/bin/env bash
# mround_dangling_gate — a call the metaprog round cannot resolve is refused
# with its location, never lowered as a call to a missing symbol.
#
#   mround_dangling_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT (backlog stdlib_unit_call_resolved_by_global_scope). An emit-module
# build that runs the metaprog dispatch (any #[derive_*]) lowers every reached
# body in metaprog mode, where sema defers "call to undefined function" (the
# callee may be one a later round emits). mlir_gen then emitted a func.call to
# the missing symbol and the build died on "'func.call' op 'X' does not
# reference a valid function" with no location — the FINAL pass that would
# have refused the call with a location never ran. Seen in the stdlib build
# (blockptr.logos calling pdtbuf_adopt without importing its package).
#
# WHAT IS ASSERTED.
#  1. bad/: rc != 0, the located sema error for the call, no verifier failure.
#     CONTROL, measured: the binary before the fix printed the verifier line
#     and no located error.
#  2. badarg/: the undefined call is an ARGUMENT or a RECEIVER — of a method
#     (`s.push_str(no_such1(a))`, deem's rid_trace), a fn, a value-returning
#     method. The enclosing call is typed <error> with no callee, so the round
#     stubs the body (IS_METAPROG_STUB, as skip_body does) and the final pass
#     reports every call with its location. CONTROL, measured: the binary
#     before the fix stopped on "internal compiler error: borrow check: the
#     callee of method call `.push_str(..)` ... is not resolved"; with only the
#     borrow check silenced, mlir_gen refused `return g(no_such2(a))` as
#     "`return` value lowered to no value".
#  3. good/ (the same module with the call defined): builds, rc 0 — the
#     derive-driven metaprog round itself is not what refuses.
#  4. hcallee/: the undefined call is in another file's fn that a metaprog
#     HANDLER calls. That body runs in this round, so the round reports the
#     call with its location. CONTROL, measured: the binary before the fix
#     stubbed the callee to a trap and the handler died on it, rc 132 (SIGILL),
#     with no diagnostic.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"

rm -rf "$WORK" || exit 1
mkdir -p "$WORK/tmp" || exit 1
WORK="$(cd "$WORK" && pwd)"     || exit 1
REPO="$(cd "$REPO" && pwd)"     || exit 1
LIBDIR="$(cd "$LIBDIR" && pwd)" || exit 1
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

emit() {  # emit <manifest> <out.a>
    ( cd "$REPO" && TMPDIR="$WORK/tmp" "$LOGOSC" --emit-module "$1" \
        -L "$LIBDIR" -o "$2" ) > "$2.log" 2>&1
}

emit tests/logos/mround_dangling/bad/mround-dangling-bad.module "$WORK/libbad.a"; rc=$?
[ "$rc" != "0" ] || bad "bad/: the module with an undefined callee built (rc=0)"
grep -q "d.logos:5:35: error \[fn helper\]: call to undefined function 'no_such_helper'" "$WORK/libbad.a.log" \
    || { bad "bad/: no located 'call to undefined function' error"; tail -5 "$WORK/libbad.a.log"; }
if grep -q "does not reference a valid function\|module verification failed" "$WORK/libbad.a.log"; then
    bad "bad/: the call reached the MLIR verifier"
fi

emit tests/logos/mround_dangling/badarg/mround-dangling-badarg.module "$WORK/libbadarg.a"; rc=$?
[ "$rc" != "0" ] || bad "badarg/: the module with an undefined callee built (rc=0)"
for want in "7:65: error [fn f1]: call to undefined function 'no_such1'" \
            "8:33: error [fn f2]: call to undefined function 'no_such2'" \
            "9:67: error [fn f3]: call to undefined function 'no_such3'" \
            "10:63: error [fn f4]: call to undefined function 'no_such4'" \
            "11:31: error [fn f5]: call to undefined function 'no_such5'"; do
    grep -qF "d.logos:$want" "$WORK/libbadarg.a.log" \
        || { bad "badarg/: missing located error: $want"; tail -5 "$WORK/libbadarg.a.log"; }
done
if grep -q "internal compiler error\|internal:\|does not reference a valid function" "$WORK/libbadarg.a.log"; then
    bad "badarg/: an internal error before the final pass"
fi

emit tests/logos/mround_dangling/good/mround-dangling-good.module "$WORK/libgood.a"; rc=$?
[ "$rc" = "0" ] || { bad "good/: the defined twin did not build (rc=$rc)"; tail -5 "$WORK/libgood.a.log"; }

emit tests/logos/mround_dangling/hcallee/mround-dangling-hcallee.module "$WORK/libhcallee.a"; rc=$?
[ "$rc" = "1" ] || bad "hcallee/: rc=$rc, want 1 (a located error)"
grep -qF "b.logos:3:8: error [fn helper2]: call to undefined function 'no_such_fn'" "$WORK/libhcallee.a.log" \
    || { bad "hcallee/: no located 'call to undefined function' error"; tail -5 "$WORK/libhcallee.a.log"; }
if grep -q "internal:\|deferred to a trap" "$WORK/libhcallee.a.log"; then
    bad "hcallee/: the round lowered the callee"
fi

if [ "$fail" = "0" ]; then
    echo "mround_dangling: the undefined callee is refused with its location; the twin builds"
    exit 0
fi
exit 1
