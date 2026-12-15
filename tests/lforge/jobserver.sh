#!/usr/bin/env bash
# jobserver — lforge as the build's token pool (ADR 0051 R1, D6).
#
#   jobserver.sh <lforge> <logosc> <lib-dir>
#
# A fake compiler logs each compile's start/end; at most N run at once:
#  (i)   six libs in two independent chains: overlap <= N at N=2 and N=8, and > 4 at
#        N=8 (two libs at once: the DAG, not one target at a time);
#  (ii)  with the real logosc, -j1 and -j8 give byte-identical per-file objects;
#  (iii) a failing file fails the build, its dependents never start, no fifo is left;
#  (iv)  a job SIGKILLed holding a token: the build fails, lforge restores the token;
#  (v)   under a test-owned fifo lforge makes no pool, never refills, and gives every
#        token back;
#  (vi)  N=2, 40 compiles that exit at once, 50 runs: no hang (the reap deadlock);
#  (vii) `lforge jobserver -j3 -- cmd` exports MAKEFLAGS with 2 free tokens.
# Control (run by hand, ADR 0051 R1): main's lforge has no pool, so (i) at N=2 overlaps 4.
set -uo pipefail
unset MAKEFLAGS MFLAGS LFORGE_MAKEFLAGS   # its subject is lforge's own pool and -j, not lt's (ADR 0051 R6)
LFORGE="${1:?lforge}"; LOGOSC="${2:?logosc}"; LIB="${3:?lib dir}"
export LFORGE_PER_FILE=1   # the pool is this gate's subject; per-file mode gives it many jobs (R4: pipeline.sh)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
fail=0; bad() { echo "FAIL: $*"; fail=1; }

cat > "$W/fakec" <<'EOF'
#!/usr/bin/env bash
[ "${1:-}" = --version ] && { echo "logosc 0.0.0-fake"; exit 0; }
[ "${1:-}" = --seal-archive ] && exit 0
src=""; out=""
while [ $# -gt 0 ]; do case "$1" in --only-file) src="$2"; shift;; -o) out="$2"; shift;; esac; shift; done
echo "S $(date +%s%N) $src" >> "$FAKELOG"
case "$(basename "$src")" in
  bad*) exit 1;;
  greedy*) python3 -c 'import os,re; p=re.search(r"fifo:(\S+)",os.environ["LFORGE_MAKEFLAGS"]).group(1); f=os.open(p,os.O_RDWR|os.O_NONBLOCK); os.read(f,1)'; kill -9 $$;;
esac
sleep "${FAKESLEEP:-0.2}"
touch "$out.o" "$out.wr0" "$out.writ0"
echo "E $(date +%s%N) $src" >> "$FAKELOG"
EOF
chmod +x "$W/fakec"

# peak: the most compiles between an S and its E at once
peak() { sort -k2,2n "$1" | awk '$1=="S"{c++; if(c>m)m=c} $1=="E"{c--} END{print m+0}'; }

# project <dir> <files per lib> [bad-lib]: a1<-a2<-a3, b1<-b2<-b3
project() {
    local d=$1 k=$2; rm -rf "$d"; mkdir -p "$d"
    local tg="" l f
    for l in a1 a2 a3 b1 b2 b3; do
        mkdir -p "$d/src/$l"
        for f in $(seq 1 "$k"); do echo "package $l;" > "$d/src/$l/f$f.logos"; done
        local dep=""; case $l in ?2) dep=", deps: [\"${l%2}1\"]";; ?3) dep=", deps: [\"${l%3}2\"]";; esac
        tg="$tg{ kind: \"lib\", name: \"$l\", src: \"src/$l\"$dep },"
    done
    [ -n "${3:-}" ] && echo "package $3;" > "$d/src/$3/bad.logos"
    printf '{ name: "js", version: "0.1.0", targets: [ %s ] }\n' "${tg%,}" > "$d/lforge.writ"
}
fake() { ( cd "$1" && shift && LOGOSC="$W/fakec" LOGOS_LIB_DIR="$LIB" FAKELOG="$W/log" "$LFORGE" build "$@" ); }

# (i)
for n in 2 8; do
    project "$W/p" 4; : > "$W/log"
    fake "$W/p" -j"$n" > "$W/out" 2>&1 || { bad "(i) N=$n build failed"; cat "$W/out"; }
    p=$(peak "$W/log"); [ "$p" -le "$n" ] || bad "(i) N=$n: $p compiles at once"
    [ "$n" = 8 ] && { [ "$p" -gt 4 ] || bad "(i) N=8: peak $p, the two chains never overlapped"; }
    grep -q "lost by a killed job" "$W/out" && bad "(i) N=$n: tokens lost in a clean build"
    echo "(i) N=$n peak $p"
done

# (ii)
mkdir -p "$W/r/src/core" "$W/r/src/util"
for f in a b c; do echo "package core; pub fn f$f() -> i32 { return 1; }" > "$W/r/src/core/$f.logos"; done
echo "package util; use core; pub fn g() -> i32 { return fa() + fb(); }" > "$W/r/src/util/u.logos"
echo '{ name: "r", version: "0.1.0", targets: [ { kind: "lib", name: "core", src: "src/core" }, { kind: "lib", name: "util", src: "src/util", deps: ["core"] } ] }' > "$W/r/lforge.writ"
real() { ( cd "$W/r" && rm -rf .lforge && LOGOSC="$LOGOSC" LOGOS_LIB_DIR="$LIB" "$LFORGE" build -j"$1" > "$W/out$1" 2>&1 ) || { bad "(ii) -j$1 build failed"; cat "$W/out$1"; }; }
real 1; cp -r "$W/r/.lforge/debug/_files" "$W/f1"
real 8
diff -r "$W/f1" "$W/r/.lforge/debug/_files" > /dev/null || bad "(ii) -j1 and -j8 objects differ"

# (iii)
project "$W/p" 2 b1; : > "$W/log"
fake "$W/p" -j4 > "$W/out" 2>&1 && bad "(iii) a failing file did not fail the build"
grep -q "/b2/" "$W/log" && bad "(iii) b2 started after b1 failed"
compgen -G "$W/p/.lforge/debug/jobserver.*" > /dev/null && bad "(iii) a fifo was left"

# (iv)
project "$W/p" 1; echo "package a1;" > "$W/p/src/a1/greedy.logos"; : > "$W/log"
fake "$W/p" -j8 > "$W/out" 2>&1 && bad "(iv) a killed job did not fail the build"
grep -q "token(s) lost by a killed job restored" "$W/out" || { bad "(iv) the lost token was not restored"; cat "$W/out"; }

# (v): a holder keeps the fifo open with 3 tokens, then counts what came back
mkfifo "$W/pool"
python3 - "$W/pool" "$W/done" > "$W/count" <<'EOF' &
import os, sys, time
f = os.open(sys.argv[1], os.O_RDWR | os.O_NONBLOCK); os.write(f, b"+++")
while not os.path.exists(sys.argv[2]): time.sleep(0.05)
n = 0
try:
    while os.read(f, 1): n += 1
except BlockingIOError: pass
print(n)
EOF
holder=$!
project "$W/p" 4; : > "$W/log"
( cd "$W/p" && LFORGE_MAKEFLAGS="-j4 --jobserver-auth=fifo:$W/pool" LOGOSC="$W/fakec" LOGOS_LIB_DIR="$LIB" FAKELOG="$W/log" "$LFORGE" build ) > "$W/out" 2>&1 || bad "(v) inherited build failed"
touch "$W/done"; wait $holder
[ "$(cat "$W/count")" = 3 ] || bad "(v) the pool holds $(cat "$W/count") tokens after the build, want 3"
p=$(peak "$W/log"); [ "$p" -le 4 ] || bad "(v) $p compiles at once under a 4-token pool"
compgen -G "$W/p/.lforge/debug/jobserver.*" > /dev/null && bad "(v) lforge made its own pool"

# (vi)
mkdir -p "$W/q/src/l"; for f in $(seq 1 40); do echo "package l;" > "$W/q/src/l/f$f.logos"; done
echo '{ name: "q", version: "0.1.0", targets: [ { kind: "lib", name: "l", src: "src/l" } ] }' > "$W/q/lforge.writ"
for r in $(seq 1 50); do
    rm -rf "$W/q/.lforge"
    ( cd "$W/q" && FAKESLEEP=0 timeout 60 env LOGOSC="$W/fakec" LOGOS_LIB_DIR="$LIB" FAKELOG=/dev/null "$LFORGE" build -j2 ) > "$W/out" 2>&1
    rc=$?; [ $rc = 124 ] && { bad "(vi) run $r hung"; break; }; [ $rc = 0 ] || { bad "(vi) run $r failed"; cat "$W/out"; break; }
done

# (vii)
out=$( cd "$W" && "$LFORGE" jobserver -j3 -- python3 -c '
import os, re
m = os.environ["MAKEFLAGS"]; p = re.search(r"fifo:(\S+)", m).group(1)
f = os.open(p, os.O_RDWR | os.O_NONBLOCK); b = b""
try:
    while True: b += os.read(f, 1)
except BlockingIOError: pass
os.write(f, b); print(m.split()[0], len(b))' )
[ "$out" = "-j3 2" ] || bad "(vii) got '$out', want '-j3 2'"

[ $fail = 0 ] || exit 1
echo "PASS: lforge jobserver"
exit 0
