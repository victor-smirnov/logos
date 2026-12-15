#!/usr/bin/env bash
# lt_pool_gate.sh LOGOSC STDLIB_BIN_DIR REPO_ROOT WORK_DIR
#
# LT SERVES ITS RUN ONE TOKEN POOL (ADR 0051 R6). Run by lt, this gate sees the pool
# every test sees, and compiles a 120-function module at -O2 (16 units, pinned) under it, while
# the other tests of the run draw from the same pool:
#  (i)   LFORGE_MAKEFLAGS names a fifo that exists: lt serves the run's pool;
#  (ii)  the compile joined that pool (its trace has the `i` line logosc writes when it
#        connects to an inherited pool), and its archive is byte-identical to a W=1
#        build with no pool: a shared pool changes no byte (D4);
#  (iii) it gave back every token it took (the trace's `+`/`-` and `l`/`r` balance).
# How many tokens it got depends on the rest of the run, so it is printed, not asserted.
# Control (by hand, ADR 0051 R6): run outside lt, (i) fails.
set -uo pipefail
LOGOSC="${1:?logosc}"; LIBDIR="${2:?stdlib bin dir}"; REPO="${3:?repo root}"; WORK="${4:?work dir}"
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || exit 1
WORK="$(cd "$WORK" && pwd)"; LIBDIR="$(cd "$LIBDIR" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0; bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

fifo=$(printf '%s\n' "${LFORGE_MAKEFLAGS:-}" | sed -n 's/.*--jobserver-auth=fifo:\([^ ]*\).*/\1/p')
[ -n "$fifo" ] && [ -p "$fifo" ] || { echo "FAIL: (i) LFORGE_MAKEFLAGS='${LFORGE_MAKEFLAGS:-}' names no fifo: not run by lt's pool"; exit 1; }

python3 - > "$WORK/m.logos" <<'EOF'
out = ["package ltpool;", "use logos.mem.string;", "use logos.mem.collections.vec;",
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
printf 'module ltpool\nid ltpool_fixture\nversion 0.1\nroot %s/\n' "$WORK" > "$WORK/ltpool.module"
emit() { ( cd "$REPO" && env "$@" TMPDIR="$WORK/tmp" "$LOGOSC" -O2 -C codegen-units=16 --emit-module "$WORK/ltpool.module" -L "$LIBDIR" -o "$WORK/$tag.a" ) > "$WORK/$tag.log" 2>&1; }

tag=base emit -u LFORGE_MAKEFLAGS -u MAKEFLAGS -u MFLAGS LOGOS_EMIT_WORKERS=1 || { bad "the W=1 build failed"; tail -5 "$WORK/base.log"; }
tag=pool emit LOGOS_JOBSERVER_TRACE="$WORK/trace" || { bad "the build under lt's pool failed"; tail -5 "$WORK/pool.log"; }

grep -q ' i ' "$WORK/trace" 2>/dev/null || bad "(ii) the compile did not join lt's pool (no \`i\` line in its trace)"
cmp -s "$WORK/base.a" "$WORK/pool.a" || bad "(ii) the archive under lt's pool differs from the W=1 build"
got=$(awk '$3=="+"{n++} END{print n+0}' "$WORK/trace" 2>/dev/null)
bal=$(awk '$3=="+"||$3=="r"{c++} $3=="-"||$3=="l"{c--} END{print c+0}' "$WORK/trace" 2>/dev/null)
[ "$bal" = 0 ] || bad "(iii) the compile kept $bal token(s) it took from lt's pool"
echo "lt's pool $fifo: the compile took $got token(s), gave back all: $([ "$bal" = 0 ] && echo yes || echo no)"
[ $fail = 0 ] || { echo "lt_pool_gate: FAILED"; exit 1; }
echo "lt_pool_gate: OK"
exit 0
