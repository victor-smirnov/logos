#!/usr/bin/env bash
# pipeline — an lforge lib is one whole-module job pipelined on its metadata (ADR 0051 R4, D5 a).
#
#   pipeline.sh <lforge> <logosc> <lib-dir>
#
# Libs a <- b <- c (a: 4 files, 160 functions) and a bin m on c; a wrapper logosc logs each
# compile's start and end:
#  (i)   at -j8, b starts before a's logosc exits and c before b's: a lib compiles against
#        its deps' metadata archives (`--pipeline <meta> --notify`);
#  (ii)  at -j1 no compile overlaps another (one token: the unpipelined order), and every
#        archive is byte-identical to -j8's;
#  (iii) the bin m's compile starts after c's logosc exits (it links the archives), and m
#        returns 42;
#  (iv)  --per-file rebuilds the touched project, m returns 42, and no metadata archive of
#        a rebuilt lib is left to shadow its archive.
# Control (by hand, ADR 0051 R4): with lforge not reading the notify line, (i) fails.
set -uo pipefail
unset MAKEFLAGS MFLAGS LFORGE_MAKEFLAGS   # its subject is lforge's own pool and -j, not lt's (ADR 0051 R6)
LFORGE="${1:?lforge}"; LOGOSC="${2:?logosc}"; LIB="${3:?lib dir}"
abs() { case "$1" in /*) echo "$1";; *) echo "$PWD/$1";; esac; }
LFORGE=$(abs "$LFORGE"); LOGOSC=$(abs "$LOGOSC"); LIB=$(abs "$LIB")
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
fail=0; bad() { echo "FAIL: $*"; fail=1; }
unset LFORGE_PER_FILE

# The real compiler, fixed BEFORE any `LOGOSC=<wrap>` prefix: bash applies prefix
# assignments left to right, so `LOGOSC=wrap REAL="$LOGOSC"` would make the wrap call
# itself without end (a fork bomb).
export REAL="$LOGOSC"
cat > "$W/wrap" <<'EOF'
#!/usr/bin/env bash
# A wrap that would run itself (or nothing) refuses at once.
if [ -z "${REAL:-}" ] || [ "$(readlink -f "$REAL")" = "$(readlink -f "$0")" ]; then
    echo "wrap: REAL='${REAL:-}' is empty or this wrap itself" >&2; exit 97
fi
out=""; prev=""
for a in "$@"; do [ "$prev" = -o ] && out="$a"; prev="$a"; done
[ -n "$out" ] && echo "S $(date +%s%N) $(basename "$out")" >> "$PLOG"
"$REAL" "$@"; rc=$?
[ -n "$out" ] && echo "E $(date +%s%N) $(basename "$out")" >> "$PLOG"
exit $rc  # lint:exit-ok — rc is the status of the real logosc, already a byte
EOF
chmod +x "$W/wrap"

P="$W/p"; mkdir -p "$P/src/a" "$P/src/b" "$P/src/c" "$P/src/m"
python3 - "$P" <<'EOF'
import sys
p = sys.argv[1]
for f in range(4):
    fns = [f"pub fn a{f}_{i}(x: i64) -> i64 {{ let mut s: i64 = x; let mut j: i64 = 0i64; "
           f"while j < {i}i64 {{ s = s + j * 3i64; j = j + 1i64; }} return s; }}" for i in range(40)]
    open(f"{p}/src/a/f{f}.logos", "w").write("package a;\n" + "\n".join(fns) + "\n")
open(f"{p}/src/b/b.logos", "w").write("package b;\nuse a;\npub fn b0(x: i64) -> i64 { return a0_0(x); }\n")
open(f"{p}/src/c/c.logos", "w").write("package c;\nuse b;\npub fn c0(x: i64) -> i64 { return b0(x) + 1i64; }\n")
open(f"{p}/src/m/main.logos", "w").write("package m;\nuse c;\nfn main() -> i32 { return c0(41i64) as i32; }\n")
open(f"{p}/lforge.writ", "w").write('''{ name: "pl", version: "0.1.0", targets: [
    { kind: "lib", name: "a", src: "src/a" },
    { kind: "lib", name: "b", src: "src/b", deps: ["a"] },
    { kind: "lib", name: "c", src: "src/c", deps: ["b"] },
    { kind: "bin", name: "m", src: "src/m", entry: "main", deps: ["c"] } ] }
''')
EOF
build() {  # build <tag> [lforge args]: a clean build; the log is $W/<tag>.log
    local tag=$1; shift; : > "$W/$tag.log"
    ( cd "$P" && rm -rf .lforge && LOGOSC="$W/wrap" PLOG="$W/$tag.log" LOGOS_LIB_DIR="$LIB" \
        "$LFORGE" build "$@" ) > "$W/$tag.out" 2>&1 || { bad "$tag: the build failed"; tail -5 "$W/$tag.out"; }
}
t() { awk -v k="$1" -v n="$2" '$1==k && $3==n {print $2; exit}' "$W/$3.log"; }   # t S|E <name> <tag>
bin_start() { awk '$1=="S" && $3 !~ /^lib.*\.a$/ {print $2; exit}' "$W/$1.log"; }
runs_42() { "$P/.lforge/debug/out/m"; [ $? = 42 ] || bad "$1: m does not return 42"; }

# (i), (iii)
build j8 -j8
[ "$(t S libb.a j8)" -lt "$(t E liba.a j8)" ] 2>/dev/null || bad "(i) b did not start before a's logosc exited"
[ "$(t S libc.a j8)" -lt "$(t E libb.a j8)" ] 2>/dev/null || bad "(i) c did not start before b's logosc exited"
[ "$(bin_start j8)" -gt "$(t E libc.a j8)" ] 2>/dev/null || bad "(iii) m started before c's archive was done"
runs_42 j8
mkdir -p "$W/a8"; cp "$P"/.lforge/debug/out/lib?.a "$W/a8/"

# (ii)
build j1 -j1
[ "$(t S libb.a j1)" -gt "$(t E liba.a j1)" ] 2>/dev/null || bad "(ii) at -j1 b overlapped a"
[ "$(t S libc.a j1)" -gt "$(t E libb.a j1)" ] 2>/dev/null || bad "(ii) at -j1 c overlapped b"
for l in a b c; do cmp -s "$W/a8/lib$l.a" "$P/.lforge/debug/out/lib$l.a" || bad "(ii) lib$l.a differs between -j1 and -j8"; done
runs_42 j1

# (iv) per-file over the whole-module tree
touch "$P"/src/*/*.logos
( cd "$P" && LOGOSC="$LOGOSC" LOGOS_LIB_DIR="$LIB" "$LFORGE" build -j8 --per-file ) > "$W/pf.out" 2>&1 ||
    { bad "(iv) the --per-file build failed"; tail -5 "$W/pf.out"; }
runs_42 "(iv)"
left=$(ls "$P"/.lforge/debug/out/_meta/*.a 2>/dev/null | wc -l)
[ "$left" = 0 ] || bad "(iv) $left metadata archive(s) left after the --per-file rebuild"

[ "$fail" = 0 ] || { echo "pipeline: FAILED"; exit 1; }
echo "pipeline: OK (b, c start on their deps' metadata; -j1 = -j8 bytes; bins wait; --per-file)"
exit 0
