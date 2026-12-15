#!/usr/bin/env bash
# jobserver_gate.sh LOGOSC STDLIB_BIN_DIR REPO_ROOT WORK_DIR
#
# LOGOSC IS A JOBSERVER CLIENT (ADR 0051 R2, D2-D4). A generated 120-function module
# at -O2 (16 codegen units, pinned: the default is the core count; the borrow check on the pool) is emitted under a test-owned
# fifo pool of K tokens (K-1 bytes; the process's own token is the K-th):
#  (i)   for K in 1 2 4 (and 4 again), the archive is byte-identical to W=1 with no pool;
#  (ii)  the token trace never shows more than K-1 extra tokens held, and the running
#        threads sampled from /proc never exceed K (the independent check). The sampler
#        skips the token acquirer by its name, logosc-jsacq: it holds no token, and its
#        start, wake-ups and exit are runnable for an instant (K=1 and K=2 saw one more
#        thread, at 0 CPU ticks). It is born with that name, and a worker
#        drops it before its first item, so no thread running an item is skipped;
#  (iii) after the compile the pool holds K-1 bytes again; also after a SIGTERM while
#        units run (the handler writes the held tokens back);
#  (iv)  a malformed MAKEFLAGS is a warning, and the archive is still identical;
#  (v)   `logosc --jobserver -j3 -- cmd` serves 2 free tokens, exported as MAKEFLAGS.
# One logosc runs at a time; the gate holds the pool on its fd 3 and one python driver
# runs and samples each compile. Control (by hand, ADR 0051 R2): with on_pool not
# taking tokens, (ii) sees 16 running threads at every K.
set -uo pipefail
LOGOSC="${1:?logosc}"; LIBDIR="${2:?stdlib bin dir}"; REPO="${3:?repo root}"; WORK="${4:?work dir}"
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || exit 1
WORK="$(cd "$WORK" && pwd)"; LIBDIR="$(cd "$LIBDIR" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0; bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
unset MAKEFLAGS MFLAGS LFORGE_MAKEFLAGS

python3 - > "$WORK/m.logos" <<'EOF'
out = ["package jsgate;", "use logos.mem.string;", "use logos.mem.collections.vec;",
       "pub struct P { pub name: String, pub n: i64 }",
       "impl P { pub fn bump(&mut self, k: i64) -> i64 { self.n = self.n + k; return self.n; } }"]
for i in range(120):
    k = i % 3
    if k == 0:
        out.append(f"pub fn f{i}(p: &mut P) -> i64 {{ let mut a: i64 = 0i64; let mut j: i64 = 0i64; while j < {i}i64 {{ a = a + p.bump(j); j = j + 1i64; }} return a; }}")
    elif k == 1:
        out.append(f"pub fn f{i}() -> usize {{ let mut v: Vec<String> = Vec::new(); v.push(String::from(\"s{i}\")); return v.len(); }}")
    else:
        out.append(f"pub fn f{i}(x: i64) -> i64 {{ let mut p: P = P {{ name: String::from(\"p\"), n: x }}; return f{i-2}(&mut p) + (f{i-1}() as i64); }}")
print("\n".join(out))
EOF
printf 'module jsgate\nid jsgate_fixture\nversion 0.1\nroot %s/\n' "$WORK" > "$WORK/jsgate.module"
cat > "$WORK/run.py" <<'EOF'
# run.py TAG TERM WORK LOGOSC LIBDIR: one compile; prints the peak of its running threads.
# TERM=1: SIGTERM it once the trace shows a token taken.
import glob, os, signal, subprocess, sys, time
tag, term, W, L, LIB = sys.argv[1:]
tr = os.environ.get("LOGOS_JOBSERVER_TRACE", "")
with open(f"{W}/{tag}.log", "w") as log:
    p = subprocess.Popen([L, "-O2", "-C", "codegen-units=16", "--emit-module", f"{W}/jsgate.module", "-L", LIB, "-o", f"{W}/{tag}.a"],
                         stdout=log, stderr=subprocess.STDOUT)
    peak = 0
    while p.poll() is None:
        r = 0
        for st in glob.glob(f"/proc/{p.pid}/task/*/stat"):
            try:
                s = open(st).read()
                r += s.rsplit(")", 1)[1].split()[0] == "R" and s[s.index("(") + 1:s.rindex(")")] != "logosc-jsacq"
            except (OSError, ValueError, IndexError): pass
        peak = max(peak, r)
        if term == "1" and os.path.exists(tr) and " + " in open(tr).read():
            p.send_signal(signal.SIGTERM); term = "0"
        time.sleep(0.01)
open(f"{W}/{tag}.rc", "w").write(str(p.returncode))
print(peak)
EOF
cat > "$WORK/count.py" <<'EOF'
# count.py FIFO: drain the pool and print how many bytes it held.
import os, sys
f = os.open(sys.argv[1], os.O_RDWR | os.O_NONBLOCK); n = 0
try:
    while os.read(f, 1): n += 1
except BlockingIOError: pass
print(n)
EOF
emit() {  # emit <tag> <term> [env...]: archive <tag>.a, log <tag>.log, rc <tag>.rc; prints the thread peak
    local tag=$1 term=$2; shift 2
    ( cd "$REPO" && exec env TMPDIR="$WORK/tmp" "$@" python3 "$WORK/run.py" "$tag" "$term" "$WORK" "$LOGOSC" "$LIBDIR" 3>&- )
}
pool_open() { rm -f "$1"; mkfifo "$1" && exec 3<>"$1" && head -c "$2" /dev/zero | tr '\0' '+' >&3; }
pool_count() { python3 "$WORK/count.py" "$1"; }
extra_peak() { awk '$3=="+"{c++; if(c>m)m=c} $3=="-"{c--} END{print m+0}' "$1" 2>/dev/null || echo 0; }

emit base 0 LOGOS_EMIT_WORKERS=1 > /dev/null
[ "$(cat "$WORK/base.rc")" = 0 ] || { bad "the W=1 build failed"; tail -5 "$WORK/base.log"; exit 1; }

# (i)-(iii)
for K in 1 2 4 4b; do
    k=${K%b}; P="$WORK/pool$K"; pool_open "$P" $((k - 1))
    peak=$(emit "k$K" 0 LFORGE_MAKEFLAGS="-j$k --jobserver-auth=fifo:$P" LOGOS_JOBSERVER_TRACE="$WORK/trace$K")
    left=$(pool_count "$P"); exec 3>&-
    [ "$(cat "$WORK/k$K.rc")" = 0 ] || { bad "K=$K: the build failed"; tail -5 "$WORK/k$K.log"; continue; }
    cmp -s "$WORK/base.a" "$WORK/k$K.a" || bad "(i) K=$K: the archive differs from W=1"
    e=$(extra_peak "$WORK/trace$K"); [ "$e" -le $((k - 1)) ] || bad "(ii) K=$K: $e extra tokens held at once"
    [ "$peak" -le "$k" ] || bad "(ii) K=$K: $peak threads running at once"
    [ "$left" = $((k - 1)) ] || bad "(iii) K=$K: the pool holds $left, want $((k - 1))"
    [ "$k" = 4 ] && { [ -s "$WORK/trace$K" ] || bad "(ii) K=4: no token was ever taken"; }
    [ "$k" = 4 ] && { [ "$peak" -ge 2 ] || bad "(ii) K=4: the sampler saw $peak running threads; it measures nothing"; }
    echo "K=$K: extra $e, running $peak"
done

# (iii) SIGTERM while units run
P="$WORK/poolT"; pool_open "$P" 7
emit t 1 LFORGE_MAKEFLAGS="--jobserver-auth=fifo:$P" LOGOS_JOBSERVER_TRACE="$WORK/traceT" > /dev/null
left=$(pool_count "$P"); exec 3>&-
grep -q ' + ' "$WORK/traceT" || bad "(iii) SIGTERM: no token was taken before the signal"
[ "$(cat "$WORK/t.rc")" = -15 ] || bad "(iii) SIGTERM: the compile ended with $(cat "$WORK/t.rc"), not the signal"
[ "$left" = 7 ] || bad "(iii) SIGTERM: the pool holds $left, want 7"

# (iv)
emit bogus 0 LFORGE_MAKEFLAGS="--jobserver-auth=bogus" > /dev/null
grep -q "failed to connect to jobserver" "$WORK/bogus.log" || bad "(iv) no warning for a malformed MAKEFLAGS"
cmp -s "$WORK/base.a" "$WORK/bogus.a" || bad "(iv) the archive under a malformed MAKEFLAGS differs"

# (v)
out=$("$LOGOSC" --jobserver -j3 -- python3 -c '
import os, re
m = os.environ["MAKEFLAGS"]; f = os.open(re.search(r"fifo:(\S+)", m).group(1), os.O_RDWR | os.O_NONBLOCK); b = b""
try:
    while True: b += os.read(f, 1)
except BlockingIOError: pass
os.write(f, b); print(m.split()[0], len(b))')
[ "$out" = "-j3 2" ] || bad "(v) got '$out', want '-j3 2'"

[ $fail = 0 ] || { echo "jobserver_gate: FAILED"; exit 1; }
echo "jobserver_gate: OK"
exit 0
