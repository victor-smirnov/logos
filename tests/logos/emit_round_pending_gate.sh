#!/usr/bin/env bash
# emit_round_pending_gate — a metaprogram round that fails says what it was still waiting for.
#
#   emit_round_pending_gate.sh <logosc> <lib-dir> <work-dir>
#
# THE DEFECT. `--emit-module` runs the metaprogram dispatch, whose rounds collect an
# item-signature type no one declared (`front: Option<NoSuchType>`) as a DEMAND on a later round
# rather than an error. When the same round then failed on a body (`e.next()` on that field reads
# `_::Item`), the round printed the body's cascade and stopped: the demand — the cause — was never
# said, and "unknown type" appeared nowhere. Without the body the module failed with the right
# sentence (the final sema reports it); a plain compile reports it either way. rustc: E0412.
#
# WHAT IS ASSERTED. The members are written here, not committed (no corpus census reads them).
#  1. CONTROL. The member without the body: rc != 0, "unknown type 'NoSuchType'".
#  2. With the body: rc != 0, and stderr names `NoSuchType` (the standing demand), not only the
#     cascade.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
WORK="${3:?work dir}"

rm -rf "$WORK" || exit 1
mkdir -p "$WORK/tmp" "$WORK/src/y" "$WORK/out" || exit 1
WORK="$(cd "$WORK" && pwd)"     || exit 1
LIBDIR="$(cd "$LIBDIR" && pwd)" || exit 1
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

printf 'module roundpend\nversion 0.1\nroot %s/src/\n' "$WORK" > "$WORK/roundpend.module"
member() {  # member <with-body 0|1>
    {
        printf 'package roundpend.y;\n'
        printf 'pub struct Esc<%sa> {\n    pub s: &%sa str,\n    pub front: Option<NoSuchType>,\n}\n' "'" "'"
        [ "$1" = 1 ] && printf 'pub fn g(v: &mut Esc) -> Option<char> { match &mut v.front { Option::Some(e) => { return e.next(); } Option::None => { return Option::None; } } }\n'
    } > "$WORK/src/y/s.logos"
}
emit() {  # emit <tag>: rc in $rc, log $WORK/<tag>.log
    ( cd "$WORK" && TMPDIR="$WORK/tmp" "$LOGOSC" --emit-module "$WORK/roundpend.module" \
        -L "$LIBDIR" -o "$WORK/out/lib$1.a" ) > "$WORK/$1.log" 2>&1
    rc=$?
}

# ── 1. control: no body ─────────────────────────────────────────────────────
member 0; emit nobody
[ "$rc" != "0" ] || bad "control: an unknown field type built (rc=0)"
grep -q "unknown type 'NoSuchType'" "$WORK/nobody.log" || { bad "control: no \"unknown type 'NoSuchType'\""; tail -5 "$WORK/nobody.log"; }
echo "control: rc=$rc"

# ── 2. with the body: the cause is said ─────────────────────────────────────
member 1; emit body
[ "$rc" != "0" ] || bad "body: an unknown field type built (rc=0)"
grep -q "NoSuchType" "$WORK/body.log" || { bad "body: stderr never names NoSuchType (the cause); it reads:"; cat "$WORK/body.log"; }
echo "body: rc=$rc"

if [ "$fail" != "0" ]; then echo "emit_round_pending_gate: FAILED"; exit 1; fi
echo "emit_round_pending_gate: OK"
