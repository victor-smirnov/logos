#!/usr/bin/env bash
# dep_digest_gate — a dependency is bound by its digest (ADR 0046 D4, as Rust's SVH / E0460).
#
#   dep_digest_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. Cross-archive references are (tag, ResourceID); the tag names a
# dependency by module name only. ResourceIDs come from the producer's counter,
# so B built against A v1 and compiled with a rebuilt A v2 resolved its ids
# against the wrong nodes and types. CONTROL, measured with the check skipped
# (gdb `return` at expect_archive_digest): B built against the declaration
# change of step 4, compiled with A v1 loaded, linked and printed V=609028
# instead of V=609046 (B's `Pair` layout, A's `weight`): a silent miscompile.
#
# Archives go to $WORK/lib, apart from the sources: a -L directory is also
# indexed for `.logos` files, and a consumer that sees A's and B's sources
# compiles them instead of reading the archives (the first draft did).
#
# WHAT IS ASSERTED. B (tests/logos/depdigest/b) is built against A, then:
#  1. CONTROL. The consumer compiles, links and prints V=609046 (derived by hand:
#     score(4) = pick(4*10+2, 4, true) + 4 = 46; second(7, 9) = 9 -> 9000;
#     pair_of(true, 5).y = 6 -> 600000).
#  2. A rebuilt UNCHANGED gives the identical archive, and the consumer compiles.
#  3. A rebuilt with a changed BODY: the consumer gets the user error naming both
#     archives and saying to rebuild B; no object, no internal error.
#  4. A rebuilt with a changed DECLARATION (items inserted, fields reordered): same.
#  5. B rebuilt against the changed A: the consumer compiles again.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"

rm -rf "$WORK" || exit 1
mkdir -p "$WORK/tmp" "$WORK/tree/tests/logos" "$WORK/lib" || exit 1
WORK="$(cd "$WORK" && pwd)"     || exit 1
LIB="$WORK/lib"   # archives only: a -L directory is also searched for sources
REPO="$(cd "$REPO" && pwd)"     || exit 1
LIBDIR="$(cd "$LIBDIR" && pwd)" || exit 1
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
cp -r "$REPO/tests/logos/depdigest" "$REPO/tests/logos/depdigest_use" "$WORK/tree/tests/logos/" || exit 1
A_SRC="$WORK/tree/tests/logos/depdigest/a/a.logos"
cp "$A_SRC" "$WORK/a.orig" || exit 1
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

emit() {  # emit a|b
    ( cd "$WORK/tree" && TMPDIR="$WORK/tmp" "$LOGOSC" --emit-module "tests/logos/depdigest/$1/dd-$1.module" \
        -L "$LIBDIR" -L "$LIB" -o "$LIB/libdd-$1.a" ) > "$WORK/emit_$1.log" 2>&1 \
        || { bad "emit $1 failed"; tail -5 "$WORK/emit_$1.log"; exit 1; }
}
consume() {  # consume <tag>: compiles the consumer to $WORK/<tag>.o; rc in $rc
    rm -f "$WORK/$1.o"
    ( cd "$WORK/tree" && TMPDIR="$WORK/tmp" "$LOGOSC" tests/logos/depdigest_use/use.logos \
        -L "$LIBDIR" -L "$LIB" -l "$LIB/libdd-b.a" -o "$WORK/$1.o" ) > "$WORK/$1.log" 2>&1
    rc=$?
}
refused() {  # refused <tag> <what>
    consume "$1"
    [ "$rc" != "0" ] || bad "$2: the consumer compiled against a stale libdd-b.a (rc=0)"
    [ ! -e "$WORK/$1.o" ] || bad "$2: an object was written"
    grep -qF "error: $LIB/libdd-b.a was built against another version of \`dd-a\` than $LIB/libdd-a.a" "$WORK/$1.log" \
        || { bad "$2: no digest error naming both archives"; tail -5 "$WORK/$1.log"; }
    grep -qF "rebuild $LIB/libdd-b.a" "$WORK/$1.log" || bad "$2: the error does not say to rebuild libdd-b.a"
    if grep -q "internal" "$WORK/$1.log"; then bad "$2: an internal error"; fi
}

emit a
emit b
cp "$LIB/libdd-a.a" "$WORK/a1.a"

consume ok1
[ "$rc" = "0" ] || { bad "control: the consumer did not compile (rc=$rc)"; tail -5 "$WORK/ok1.log"; }
archives=()
for a in "$LIBDIR"/liblstdlib*.a "$LIBDIR"/liblogos-*.a; do [ -f "$a" ] && archives+=("$a"); done
if cc "$WORK/ok1.o" -Wl,--start-group "${archives[@]}" "$LIB/libdd-a.a" "$LIB/libdd-b.a" -Wl,--end-group \
        -lpthread -lm -lstdc++ -o "$WORK/ok1" > "$WORK/ok1.llog" 2>&1; then
    out=$("$WORK/ok1"); [ "$out" = "V=609046" ] || bad "control: printed '$out', expected 'V=609046'"
else
    bad "control: link failed"; tail -5 "$WORK/ok1.llog"
fi

emit a
cmp -s "$LIB/libdd-a.a" "$WORK/a1.a" || bad "unchanged rebuild: libdd-a.a differs"
consume ok2
[ "$rc" = "0" ] || { bad "unchanged rebuild: the consumer did not compile (rc=$rc)"; tail -5 "$WORK/ok2.log"; }

sed -i 's/p.x \* 10 + p.y/p.x * 100 + p.y/' "$A_SRC"
grep -q 'p.x \* 100' "$A_SRC" || bad "body edit did not apply"
emit a
refused body "changed body"

cp "$WORK/a.orig" "$A_SRC"
sed -i 's/^pub struct Pair { pub x: i64, pub y: i64 }/pub enum Extra { E1(i32), E2 }\n\npub fn extra(q: i64) -> i64 { return q; }\n\npub struct Pair { pub y: i64, pub x: i64 }/' "$A_SRC"
grep -q '^pub enum Extra' "$A_SRC" || bad "declaration edit did not apply"
emit a
refused decl "changed declaration"

emit b
consume ok3
[ "$rc" = "0" ] || { bad "rebuilt B: the consumer did not compile (rc=$rc)"; tail -5 "$WORK/ok3.log"; }

if [ "$fail" != "0" ]; then echo "dep_digest_gate: FAILED"; exit 1; fi
echo "dep_digest_gate: OK (stale dependency refused for a body and a declaration change)"
