#!/usr/bin/env bash
# emit_member_fail_gate — a source member that fails to load fails the build.
#
#   emit_member_fail_gate.sh <logosc> <lib-dir> <work-dir>
#
# THE DEFECT (census). module_loader's parse_file printed a syntax
# error and returned an empty AST; every caller skipped the file and the load
# carried on. `--emit-module` passed no error flag, so a manifest with one
# member of several failing to parse exited 0 and wrote the archive without
# that member; it exited 1 only when no file loaded. The plain compile took the
# first positional file and dropped every later one without a word. rustc: a
# file that does not parse is an error, and two input files are refused
# ("multiple input filenames provided").
#
# WHAT IS ASSERTED. The members are written here, not committed, so no corpus
# census reads a file that is meant not to parse.
#  1. CONTROL. A manifest over two good members builds: rc 0, archive written.
#     1b. Adding a zero-byte member and a comment-only member still builds.
#  2. A third member with a syntax error: rc != 0, the syntax error is printed,
#     no archive is written.
#  3. A member the loader cannot read (mode 000): rc != 0, no archive.
#  4. A plain compile given two source files: rc 2 (usage), no object.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
WORK="${3:?work dir}"

rm -rf "$WORK" || exit 1
mkdir -p "$WORK/tmp" "$WORK/src" "$WORK/out" || exit 1
WORK="$(cd "$WORK" && pwd)"     || exit 1
LIBDIR="$(cd "$LIBDIR" && pwd)" || exit 1
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

printf 'module memberfail\nversion 0.1\nroot %s/src/\n' "$WORK" > "$WORK/memberfail.module"
printf 'package memberfail.one;\n\npub fn one() -> i32 { 1 }\n' > "$WORK/src/one.logos"
printf 'package memberfail.two;\n\npub fn two() -> i32 { 2 }\n' > "$WORK/src/two.logos"

emit() {  # emit <tag>: archive $WORK/out/lib<tag>.a; rc in $rc
    ( cd "$WORK" && TMPDIR="$WORK/tmp" "$LOGOSC" --emit-module "$WORK/memberfail.module" \
        -L "$LIBDIR" -o "$WORK/out/lib$1.a" ) > "$WORK/$1.log" 2>&1
    rc=$?
}

# ── 1. control ─────────────────────────────────────────────────────────────
emit good
[ "$rc" = "0" ] || { bad "control: two good members, rc=$rc"; tail -5 "$WORK/good.log"; }
[ -f "$WORK/out/libgood.a" ] || bad "control: no archive written"
echo "control: rc=$rc"

# ── 1b. empty members are empty units, not load failures ───────────────────
# A zero-byte file and a whitespace/comment-only file have no token: they load
# as units with nothing in them (rustc compiles an empty file). CONTROL,
# measured: before the loader told an empty read from a failed one, the
# zero-byte member reported "cannot read" and, once that was fatal, failed here.
: > "$WORK/src/empty.logos"
printf '\n  // a comment\n/* a block comment */\n\n' > "$WORK/src/comment.logos"
emit empty
[ "$rc" = "0" ] || { bad "empty: empty and comment-only members failed the build, rc=$rc"; tail -5 "$WORK/empty.log"; }
[ -f "$WORK/out/libempty.a" ] || bad "empty: no archive written"
echo "empty: rc=$rc"
rm -f "$WORK/src/empty.logos" "$WORK/src/comment.logos"

# ── 2. a member with a syntax error ────────────────────────────────────────
printf 'package memberfail.bad;\n\npub fn bad( -> i32 { 3 }\n' > "$WORK/src/bad.logos"
emit syntax
[ "$rc" != "0" ] || bad "syntax: a member with a syntax error built (rc=0)"
grep -q 'syntax error' "$WORK/syntax.log" || { bad "syntax: no syntax error printed"; tail -5 "$WORK/syntax.log"; }
[ ! -e "$WORK/out/libsyntax.a" ] || bad "syntax: an archive was written without the failing member"
echo "syntax: rc=$rc"
rm -f "$WORK/src/bad.logos"

# ── 3. a member that cannot be read ────────────────────────────────────────
printf 'package memberfail.three;\n\npub fn three() -> i32 { 3 }\n' > "$WORK/src/three.logos"
chmod 000 "$WORK/src/three.logos"
if [ -r "$WORK/src/three.logos" ]; then
    echo "unreadable: not run (mode 000 is still readable to this user)"
else
    emit unreadable
    [ "$rc" != "0" ] || bad "unreadable: a member that cannot be read built (rc=0)"
    [ ! -e "$WORK/out/libunreadable.a" ] || bad "unreadable: an archive was written without the member"
    echo "unreadable: rc=$rc"
fi
chmod 644 "$WORK/src/three.logos"

# ── 4. a plain compile of two files ────────────────────────────────────────
( cd "$WORK" && TMPDIR="$WORK/tmp" "$LOGOSC" "$WORK/src/one.logos" "$WORK/src/two.logos" \
    -L "$LIBDIR" -o "$WORK/out/two.o" ) > "$WORK/plain.log" 2>&1
rc=$?
[ "$rc" = "2" ] || { bad "plain: two input files, rc=$rc (expected 2)"; tail -5 "$WORK/plain.log"; }
[ ! -e "$WORK/out/two.o" ] || bad "plain: an object was written from two input files"
echo "plain: rc=$rc"

if [ "$fail" != "0" ]; then echo "emit_member_fail_gate: FAILED"; exit 1; fi
echo "emit_member_fail_gate: OK"
