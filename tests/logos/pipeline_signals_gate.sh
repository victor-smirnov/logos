#!/usr/bin/env bash
# pipeline_signals_gate — a pipelined layer edge under ninja: -j1, Ctrl-C, an orphan (ADR 0049 R3).
#
#   pipeline_signals_gate.sh <logosc> <lib-dir> <meta-dir> <repo> <work-dir>
#
# A pipelined compile edge exits after its metadata archive and leaves a detached
# child to finish the archive; the `--wait-archive` edge produces the archive.
# A generated build.ninja builds the std layer that way (against <meta-dir>):
#  1. `ninja -j1` (the wait edge cannot run before its child exists): the build
#     succeeds and the archive is byte-identical to <lib-dir>'s.
#  2. Ctrl-C while the child runs: SIGINT to ninja's process group (what a
#     terminal sends). The build stops, the child is killed (gone within 1 s, its
#     status never `ok`; control: without the wait edge's kill it runs to `ok`), the
#     metadata archive is removed; the next `ninja` rebuilds and succeeds, and the
#     archive is byte-identical.
#  3. An orphan: ninja and the wait edge SIGKILLed while the child runs (no
#     handler). The child finishes (status `ok`); the next `ninja` runs only the
#     wait edge, which succeeds at once; the archive is byte-identical.
# Under a test-owned jobserver pool of 3 free tokens (ADR 0051 R3, D5 b/c), held on fd 3:
#  - the pool holds 3 again after 1 and 2 (the interrupted waiter takes back its lent
#    token after the child writes its own back); after 3 it holds 4: the SIGKILLed
#    waiter's lent token is a surplus no handler can take back;
#  - in 1 the child releases tokens between the waiter's `l` and `r`: the waiting edge
#    held no slot while the child ran (control: without the lend there is no `l`);
#  4. with 0 free tokens the compile finishes in-process (no fork), the archive is
#     byte-identical and the pool is empty again.
set -uo pipefail

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
META="${3:?stdlib metadata dir}"
REPO="${4:?repo root}"
WORK="${5:?work dir}"
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
rm -rf "$WORK" && mkdir -p "$WORK/tmp" "$WORK/b" || { echo "FAIL: cannot make $WORK"; exit 1; }
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$LIBDIR" && pwd)"
META="$(cd "$META" && pwd)"
REPO="$(cd "$REPO" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
NINJA=$(command -v ninja) || { echo "FAIL: no ninja"; exit 1; }
B="$WORK/b"
A="$B/liblogos-std.a"
M="$B/meta-liblogos-std.a"
cat > "$B/build.ninja" <<EOF
rule meta
  command = cd $REPO && TMPDIR=$WORK/tmp LOGOS_LIB_DIR=$LIBDIR $LOGOSC -O2 --emit-module stdlib/std/logos.module --extern logos-lang=$META/liblogos-lang.a --extern logos-mem-core=$META/liblogos-mem-core.a --extern logos-lcm-rt=$META/liblogos-lcm-rt.a --pipeline \$out -o $A
rule wait
  command = $LOGOSC --wait-archive \$out --pipeline \$in
build $M: meta
build $A: wait $M
EOF
nj() { (cd "$B" && "$NINJA" "$@" 3>&-) > "$WORK/ninja.log" 2>&1; }
pool_open() {  # pool_open <bytes> <case>: a fresh pool on fd 3, its trace
    rm -f "$WORK/pool"; mkfifo "$WORK/pool" && exec 3<>"$WORK/pool" && head -c "$1" /dev/zero | tr '\0' '+' >&3
    export LFORGE_MAKEFLAGS="--jobserver-auth=fifo:$WORK/pool" LOGOS_JOBSERVER_TRACE="$WORK/trace$2"; : > "$WORK/trace$2"
}
pool_check() {  # pool_check <want> <case>: the pool holds <want> bytes
    local n
    n=$(python3 -c 'import os,sys
f=os.open(sys.argv[1],os.O_RDWR|os.O_NONBLOCK);n=0
try:
    while os.read(f,1): n+=1
except BlockingIOError: pass
print(n)' "$WORK/pool"); exec 3>&-
    [ "$n" = "$1" ] || bad "$2: the pool holds $n tokens, want $1"
    echo "$2: pool $n (lent $(grep -c ' l ' "$WORK/trace$2"), reclaimed $(grep -c ' r ' "$WORK/trace$2"))"
}
status() { cat "$A.status" 2>/dev/null; }
child_pid() { local s; s=$(status); case "$s" in "running "*) echo "${s#running }";; esac; }
wait_child_running() {   # until the status names the detached child: alive, its own session leader (<= 120 s)
    for _ in $(seq 1 1200); do
        local p; p=$(child_pid)
        [ -n "$p" ] && [ "$(ps -o sid= -p "$p" 2>/dev/null | tr -d ' ')" = "$p" ] && { echo "$p"; return 0; }
        sleep 0.1
    done
    return 1
}
# ninja as its own session and process group; its pid is the group's id.
start_ninja() { ( setsid bash -c 'echo $$ > "$1"; exec "$2" -C "$3" -j1' _ "$WORK/ninja.pid" "$NINJA" "$B" > "$1" 2>&1 3>&- & )
                for _ in $(seq 1 100); do [ -s "$WORK/ninja.pid" ] && break; sleep 0.05; done
                npid=$(cat "$WORK/ninja.pid"); rm -f "$WORK/ninja.pid"; }
wait_pid() { for _ in $(seq 1 1200); do kill -0 "$1" 2>/dev/null || return 0; sleep 0.1; done; return 1; }
same() { cmp -s "$A" "$LIBDIR/liblogos-std.a" || bad "$1: the archive is not byte-identical to the pipelined build's"; }

# 1. -j1
pool_open 3 1
nj -j1 || { bad "1: ninja -j1 failed"; tail -5 "$WORK/ninja.log"; }
same 1
pool_check 3 1
awk '$3=="l"{l=$4} $3=="r"{r=$4} $3=="-"&&l&&!r{x=1} END{exit !(l&&r&&x)}' "$WORK/trace1" ||
    bad "1: no token was released between the waiter's lend and reclaim (the wait edge held its slot)"

# 2. Ctrl-C while the child runs
rm -f "$A" "$M"
pool_open 3 2
start_ninja "$WORK/ninja2.log"
if cpid=$(wait_child_running); then
    sleep 0.5   # the wait edge is up
    kill -INT -- "-$npid"
    wait_pid "$npid" || bad "2: ninja did not stop after Ctrl-C"
    grep -q "interrupted by user" "$WORK/ninja2.log" || bad "2: ninja did not report the interrupt"
    for _ in $(seq 1 10); do kill -0 "$cpid" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$cpid" 2>/dev/null; then bad "2: the child $cpid survived Ctrl-C by 1 s"; kill -9 "$cpid"; fi
    [ "$(status)" != ok ] || bad "2: the child ran to its end after Ctrl-C"
    [ ! -e "$M" ] || bad "2: the metadata archive survived Ctrl-C (the next build would not rerun the compile)"
    nj -j1 || { bad "2: the build after Ctrl-C failed"; tail -5 "$WORK/ninja.log"; }
    same 2
else
    bad "2: no running child seen"; wait_pid "$npid"
fi
pool_check 3 2

# 3. An orphan: ninja and the wait edge killed outright
rm -f "$A" "$M"
pool_open 3 3
start_ninja "$WORK/ninja3.log"
if cpid=$(wait_child_running); then
    for _ in $(seq 1 200); do grep -q ' l ' "$WORK/trace3" && break; sleep 0.05; done   # the waiter has lent
    edges=$(ps -o pid= --ppid "$npid" | tr -d ' ')   # ninja runs each edge as its own process group
    kill -KILL -- "-$npid" 2>/dev/null
    for e in $edges; do kill -KILL -- "-$e" 2>/dev/null; done
    [ -n "$edges" ] || bad "3: no running wait edge seen"
    wait_pid "$cpid" || bad "3: the child did not end"
    [ "$(status)" = ok ] || bad "3: the orphaned child did not finish (status '$(status)')"
    nj -j1 || { bad "3: the build after the orphan failed"; tail -5 "$WORK/ninja.log"; }
    [ "$(grep -c -- '--emit-module' "$WORK/ninja.log")" = 0 ] || bad "3: the next build reran the compile"
    [ "$(grep -c -- '--wait-archive' "$WORK/ninja.log")" = 1 ] || bad "3: the next build did not run the wait edge once"
    same 3
else
    bad "3: no running child seen"; wait_pid "$npid"
fi
pool_check 4 3

# 4. No token free: no fork
rm -f "$A" "$M"
pool_open 0 4
nj -j1 || { bad "4: ninja -j1 failed"; tail -5 "$WORK/ninja.log"; }
grep -q "no jobserver token free" "$WORK/ninja.log" || bad "4: the compile detached with no token free"
same 4
pool_check 0 4

if [ "$fail" != "0" ]; then echo "pipeline_signals_gate: FAILED"; exit 1; fi
echo "pipeline_signals_gate: OK (-j1, Ctrl-C, an orphan, no token; the pool balances)"
