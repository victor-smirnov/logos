#!/usr/bin/env bash
# bc_pool_gate.sh LOGOSC STDLIB_BIN_DIR REPO_ROOT WORK_DIR
#
# THE BORROW CHECK ON THE POOL (ADR 0049 R4): the bodies are checked on
# LOGOS_EMIT_WORKERS threads, and nothing the compile writes depends on it.
#
# The fixture is generated here: 240 functions of four shapes (loops over
# `&mut`, Vec/String moves, generics, struct moves), about 1,200 checked bodies
# with the stdlib instances. Three variants:
#   good  no error: the archive is compared.
#   bad   5 errors in 5 concrete functions spread over the file (the
#         post-mono pass): the diagnostics are compared, and must come in
#         body order.
#   badg  3 errors in 3 generic functions (the pre-mono pass, which stops
#         the compile before mono).
# Each variant is emitted at W=1, then at W=16 three times (a race shows
# intermittently). -O0, so the archive is one object and only the check runs on
# the pool. Control: with the verdicts appended in completion
# order instead of body order, `bad` at W=16 differed from W=1.
set -uo pipefail
unset MAKEFLAGS MFLAGS LFORGE_MAKEFLAGS   # its subject is W threads, which an inherited pool would cap (ADR 0051 R6)

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"

rm -rf "$WORK" || exit 1
mkdir -p "$WORK/tmp" || exit 1
WORK="$(cd "$WORK" && pwd)"     || exit 1
LIBDIR="$(cd "$LIBDIR" && pwd)" || exit 1
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

gen() {  # gen <variant>: the module source on stdout
python3 - "$1" <<'EOF'
import sys
mode = sys.argv[1]
out = ["package bcpool;", "", "use logos.mem.string;", "use logos.mem.collections.vec;", "",
       "pub struct P { pub name: String, pub n: i64 }",
       "impl P {",
       "    pub fn bump(&mut self, k: i64) -> i64 { let r: &mut i64 = &mut self.n; *r = *r + k; return self.n; }",
       "    pub fn get(&self) -> &i64 { return &self.n; }",
       "}", ""]
BAD = {
 30: "pub fn e_move() -> usize { let s: String = String::from(\"m\"); let t: String = s; return s.len() + t.len(); }",
 70: "pub fn e_mut2() -> i64 { let mut n: i64 = 1i64; let a: &mut i64 = &mut n; let b: &mut i64 = &mut n; *a = 2i64; *b = 3i64; return n; }",
 150: "pub fn e_dangle() -> i64 { let r: &i64; { let k: i64 = 5i64; r = &k; } return *r; }",
 190: "pub fn e_shared(p: &mut P) -> i64 { let g: &i64 = p.get(); p.n = 9i64; return *g; }",
 230: "pub fn e_vec() -> i64 { let mut v: Vec<i64> = Vec::new(); v.push(1i64); let f: &i64 = &v[0usize]; v.push(2i64); return *f; }",
}
BADG = {
 50: "pub fn g_move<T>(v: T) -> T { let a: T = v; let b: T = v; return a; }",
 120: "pub fn g_mut2<T>(v: T) -> T { let mut x: T = v; let a: &mut T = &mut x; let b: &mut T = &mut x; let c: &mut T = a; return x; }",
 200: "pub fn g_ref<T>(v: &mut Vec<T>, t: T) -> usize { let f: &T = &v[0usize]; v.push(t); let g: &T = f; return v.len(); }",
}
err = {'bad': BAD, 'badg': BADG}.get(mode, {})
for i in range(240):
    if i in err: out.append(err[i])
    k = i % 4
    if k == 0:
        out.append(f"pub fn f{i}(p: &mut P) -> i64 {{ let mut acc: i64 = 0i64; let mut j: i64 = 0i64; while j < {i}i64 {{ acc = acc + p.bump(j); j = j + 1i64; }} return acc; }}")
    elif k == 1:
        out.append(f"pub fn f{i}() -> usize {{ let mut v: Vec<String> = Vec::new(); v.push(String::from(\"s{i}\")); let s: String = String::from(\"t\"); v.push(s); return v.len(); }}")
    elif k == 2:
        out.append(f"pub fn f{i}<T>(a: T, b: T, c: bool) -> T {{ if c {{ return a; }} return b; }}")
    else:
        out.append(f"pub fn f{i}(x: i64) -> i64 {{ let p: P = P {{ name: String::from(\"p{i}\"), n: x }}; let q: P = p; let r: &i64 = q.get(); return *r + f{i-1}(1i64, 2i64, x > 0i64); }}")
print("\n".join(out))
EOF
}

emit() {  # emit <variant> <workers> <tag>: archive <variant>/<tag>.a, diagnostics <variant>/<tag>.err
    local d="$WORK/$1"
    ( cd "$REPO" && env TMPDIR="$WORK/tmp" LOGOS_EMIT_WORKERS="$2" \
        "$LOGOSC" -O0 --emit-module "$d/bcpool.module" -L "$LIBDIR" -o "$d/$3.a" ) > "$d/$3.log" 2>&1
    echo $? > "$d/$3.rc"
    # The stdlib's version warning names the build, not the check.
    grep -v ': warning: .* was built with logos ' "$d/$3.log" > "$d/$3.err"
}

for v in good bad badg; do
    mkdir -p "$WORK/$v" || exit 1
    gen "$v" > "$WORK/$v/m.logos" || { bad "$v: the generator failed"; continue; }
    printf 'module bcpool\nid bcpool_fixture\nversion 0.1\nroot %s/\n' "$WORK/$v" > "$WORK/$v/bcpool.module"
    emit "$v" 1 w1
    for r in 1 2 3; do emit "$v" 16 "w16_$r"; done
done

# good: rc 0, no diagnostic, archives byte-identical.
[ "$(cat "$WORK/good/w1.rc")" = 0 ] || { bad "good at W=1: rc $(cat "$WORK/good/w1.rc")"; head -5 "$WORK/good/w1.err"; }
[ -s "$WORK/good/w1.err" ] && bad "good at W=1 printed diagnostics: $(head -3 "$WORK/good/w1.err")"
for r in 1 2 3; do
    cmp -s "$WORK/good/w1.a" "$WORK/good/w16_$r.a" || bad "good: the archive at W=16 (run $r) differs from W=1"
    cmp -s "$WORK/good/w1.err" "$WORK/good/w16_$r.err" || bad "good: the output at W=16 (run $r) differs from W=1"
done

# bad, badg: rc 1, the expected errors in body order, the same bytes at W=16.
check_errs() {  # <variant> <fn names in body order...>
    local v=$1; shift
    [ "$(cat "$WORK/$v/w1.rc")" = 1 ] || bad "$v at W=1: rc $(cat "$WORK/$v/w1.rc"), expected 1"
    local got want
    got=$(grep -oE 'error \[fn [a-z_0-9]+\]' "$WORK/$v/w1.err" | sed -E 's/error \[fn (.*)\]/\1/' | tr '\n' ' ')
    want="$* "
    [ "$got" = "$want" ] || bad "$v at W=1: errors in [$got], expected [$want]"
    for r in 1 2 3; do
        cmp -s "$WORK/$v/w1.err" "$WORK/$v/w16_$r.err" || {
            bad "$v: the diagnostics at W=16 (run $r) differ from W=1"; diff "$WORK/$v/w1.err" "$WORK/$v/w16_$r.err" | head -10; }
        [ "$(cat "$WORK/$v/w16_$r.rc")" = 1 ] || bad "$v at W=16 (run $r): rc $(cat "$WORK/$v/w16_$r.rc")"
    done
}
check_errs bad e_move e_mut2 e_dangle e_shared e_vec
check_errs badg g_move g_mut2 g_ref

if [ "$fail" = 0 ]; then
    echo "bc_pool_gate: OK (archive, 5 + 3 diagnostics: W=1 = W=16 x3)"
    exit 0
fi
echo "bc_pool_gate: FAILED"
exit 1
