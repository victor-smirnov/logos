#!/usr/bin/env bash
# dep_scaling.sh — ADR 0046 R1: compile cost of hw and vp against N unused dependency archives.
#
#   dep_scaling.sh <logosc> <work-dir> [Ns...]        (default Ns: 0 10 50 100)
#
# Generates max(N) synthetic modules (gen_dep_archives.py), builds each with
# --emit-module like a real library (in parallel, one logosc per core), then
# compiles tests/scale/{hw,vp}.logos at -O2 with `-l` for the first N archives.
# Per point: callgrind (total Ir and the inclusive Ir of the named phases,
# phases.tsv), LOGOS_TRACE_PHASES milliseconds (trace.tsv), and wall/user/sys/
# maxRSS as the median of 5 runs (time.tsv). slope.py fits each column against N.
# The programs use none of the archives: by ADR 0046 D1 every slope is a defect
# beyond a small constant per archive.
set -uo pipefail
LOGOSC="${1:?logosc}"; WORK="${2:?work dir}"; shift 2
NS=("$@"); [ ${#NS[@]} -gt 0 ] || NS=(0 10 50 100)
HERE="$(cd "$(dirname "$0")" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
mkdir -p "$WORK/lib" "$WORK/tmp" "$WORK/out" || exit 1
WORK="$(cd "$WORK" && pwd)"
LIBDIR="$(cd "$(dirname "$LOGOSC")/../lib/logos" && pwd)"
MAXN=0; for n in "${NS[@]}"; do [ "$n" -gt "$MAXN" ] && MAXN=$n; done
"$LOGOSC" --version > "$WORK/out/version"

python3 "$HERE/gen_dep_archives.py" "$WORK/src" "$MAXN" || exit 1
build_one() {
    local k=$1 a="$WORK/lib/libsd$1.a"
    [ -f "$a" ] && [ "$a" -nt "$LOGOSC" ] && return 0
    TMPDIR="$WORK/tmp" "$LOGOSC" --emit-module "$WORK/src/sd$k/sd$k.module" -L "$LIBDIR" -o "$a" \
        > "$WORK/lib/sd$k.log" 2>&1 || { echo "build sd$k failed"; tail -3 "$WORK/lib/sd$k.log"; return 1; }
}
export -f build_one; export WORK LOGOSC LIBDIR
seq 0 $((MAXN - 1)) | xargs -P "$(nproc)" -I{} bash -c 'build_one {}' || exit 1

PHASES='load_modules SemaChecker::run SemaChecker::collect SemaChecker::persist_install_ sema_persist::decode_snapshot SemaChecker::lir_install_ SemaChecker::lower_program mono_pass borrow_check mlir_gen lower_and_emit_object load_archive_exports'
printf 'prog\tN\ttotal\t%s\n' "$(echo $PHASES | tr ' ' '\t')" > "$WORK/out/phases.tsv"
printf 'prog\tN\tphase\tms\n' > "$WORK/out/trace.tsv"
printf 'prog\tN\twall\tuser\tsys\trssKB\n' > "$WORK/out/time.tsv"
for p in hw vp; do for n in "${NS[@]}"; do
    libs=(); for ((k = 0; k < n; k++)); do libs+=(-l "$WORK/lib/libsd$k.a"); done
    cmd=("$LOGOSC" -O2 -c "$HERE/$p.logos" "${libs[@]}" -o "$WORK/tmp/$p.o")
    cg="$WORK/out/cg_${p}_$n"
    valgrind --tool=callgrind --callgrind-out-file="$cg.out" "${cmd[@]}" > "$cg.log" 2>&1 || { echo "callgrind $p N=$n failed"; exit 1; }
    callgrind_annotate --inclusive=yes --threshold=100 "$cg.out" > "$cg.incl" 2>/dev/null
    callgrind_annotate --threshold=100 "$cg.out" > "$cg.self" 2>/dev/null
    row="$p\t$n\t$(grep -o 'refs: *[0-9,]*' "$cg.log" | tr -dc 0-9)"
    for ph in $PHASES; do
        v=$(grep -E "logos::compiler::$ph\(" "$cg.incl" | sed -E 's/^ *([0-9,]+).*/\1/' | tr -d , | sort -n | tail -1)
        row="$row\t${v:-0}"
    done
    printf "$row\n" >> "$WORK/out/phases.tsv"
    LOGOS_TRACE_PHASES=1 "${cmd[@]}" 2>&1 | sed -nE 's/^\[trace +([0-9]+)ms\] (.*)$/\2\t\1/p' \
        | sed "s/^/$p\t$n\t/" >> "$WORK/out/trace.tsv"
    for i in 1 2 3 4 5; do
        /usr/bin/time -f "%e %U %S %M" -o "$WORK/tmp/t" "${cmd[@]}" > /dev/null 2>&1; cat "$WORK/tmp/t"
    done | sort -n | sed -n 3p | tr ' ' '\t' | sed "s/^/$p\t$n\t/" >> "$WORK/out/time.tsv"
done; done
python3 "$HERE/slope.py" "$WORK/out"
