#!/usr/bin/env bash
# jobserver_stdlib_gate.sh LOGOSC STDLIB_BIN_DIR REPO_ROOT WORK_DIR
#
# THE STDLIB UNDER NINJA AND ONE POOL (ADR 0051 R5, D8.0): `logosc --jobserver -j4`
# serves the pool and runs ninja over a generated build.ninja of three stdlib members
# with no path between them (mem-bt, mem-wql, lcm-rt), each rebuilt against the final
# archives of STDLIB_BIN_DIR as CMake builds it (-O2):
#  (i)   every archive is byte-identical to STDLIB_BIN_DIR's (the pool changes no byte);
#  (ii)  the compiles took tokens (the trace has `+` lines), so (iii) is not vacuous;
#  (iii) the tokens held at once, merged across processes, never exceed 3 (N - 1): with
#        a ninja < 1.13 the pool reaches logosc through the environment ninja passes on;
#  (iv)  after ninja exits the pool holds 3 again.
# (A), ninja >= 1.13 drawing its edges from the same pool, is exercised only where such
# a ninja is the one found; otherwise this prints that it was not.
# Control (by hand, ADR 0051 R5): ninja run without `logosc --jobserver`: (iii) fails
# (each logosc on its private pool: 15 held at once) and (iv) has no pool to count.
set -uo pipefail
LOGOSC="${1:?logosc}"; LIBDIR="${2:?stdlib bin dir}"; REPO="${3:?repo root}"; WORK="${4:?work dir}"
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/b" || exit 1
WORK="$(cd "$WORK" && pwd)"; LIBDIR="$(cd "$LIBDIR" && pwd)"; REPO="$(cd "$REPO" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0; bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
unset MAKEFLAGS MFLAGS LFORGE_MAKEFLAGS
NINJA=$(command -v ninja) || { echo "FAIL: no ninja"; exit 1; }
NV=$("$NINJA" --version)

. "$REPO/scripts/stdlib_modules.sh"
MEMBERS="mem-bt mem-wql lcm-rt"
{
    echo "rule emit"
    echo "  command = cd $REPO && TMPDIR=$WORK/tmp LOGOS_LIB_DIR=$LIBDIR $LOGOSC -O2 --emit-module \$man \$ext -o \$out"
    for m in $MEMBERS; do
        echo "build $WORK/b/liblogos-$m.a: emit"
        echo "  man = $(stdlib_manifest "$REPO" "$m")"
        echo "  ext = $(stdlib_externs "$REPO" "$m" "$LIBDIR" | tr '\n' ' ')"
    done
} > "$WORK/b/build.ninja"

# The served command: ninja, then the pool's count (the server unlinks it on exit).
cat > "$WORK/served.sh" <<'EOF'
"$1" -C "$2" > "$3/ninja.log" 2>&1; rc=$?
python3 -c 'import os, re, sys
f = os.open(re.search(r"fifo:(\S+)", os.environ["MAKEFLAGS"]).group(1), os.O_RDWR | os.O_NONBLOCK); n = 0
try:
    while os.read(f, 1): n += 1
except BlockingIOError: pass
print(n)' > "$3/left"
exit $rc  # lint:exit-ok — rc is ninja's status, already a byte
EOF
TMPDIR="$WORK/tmp" LOGOS_JOBSERVER_TRACE="$WORK/trace" "$LOGOSC" --jobserver -j4 -- bash "$WORK/served.sh" "$NINJA" "$WORK/b" "$WORK" ||
    { bad "the build under the pool failed"; tail -5 "$WORK/ninja.log"; }

for m in $MEMBERS; do cmp -s "$WORK/b/liblogos-$m.a" "$LIBDIR/liblogos-$m.a" || bad "(i) liblogos-$m.a differs from $LIBDIR's"; done
procs=$(awk '$3=="+"{p[$1]=1} END{print length(p)}' "$WORK/trace" 2>/dev/null || echo 0)
[ "$procs" -ge 1 ] || bad "(ii) no compile took a token: (iii) would measure nothing"
peak=$(sort -k4,4n "$WORK/trace" 2>/dev/null | awk '$3=="+"||$3=="r"{c++; if(c>m)m=c} $3=="-"||$3=="l"{c--} END{print m+0}')
[ "$peak" -le 3 ] || bad "(iii) $peak tokens held at once, want <= 3: the pool did not bound logosc through ninja $NV"
[ "$(cat "$WORK/left" 2>/dev/null)" = 3 ] || bad "(iv) after the build the pool holds $(cat "$WORK/left" 2>/dev/null), want 3"
echo "ninja $NV: $procs processes took tokens, peak $peak of 3"
case "$(printf '%s\n1.13\n' "$NV" | sort -V | head -1)" in
    1.13) echo "(A) exercised: ninja $NV is a jobserver client" ;;
    *)    echo "(A) not exercised: no ninja >= 1.13 here (ninja $NV); this is (B)" ;;
esac
[ $fail = 0 ] || { echo "jobserver_stdlib_gate: FAILED"; exit 1; }
echo "jobserver_stdlib_gate: OK"
exit 0
