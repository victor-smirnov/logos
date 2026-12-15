#!/usr/bin/env bash
# bench-largelib.sh — the BUILD COST of the large in-tree Logos libraries.
# Measurement only: it never writes into the build tree and never gates.
#
#   scripts/bench-largelib.sh [--callgrind] [--report] [--out DIR] [LIB...]
#
# LIB: the stdlib modules (scripts/stdlib_modules.sh), memoria-ctr memoria-store memoria-testkit (default all).
# Each library is rebuilt ALONE from fixed inputs: the command line is the one
# the build itself runs (`ninja -t commands <archive>`), with only `-o` sent to
# DIR/<lib>/ so the archives in build/ (the --extern inputs, whose sha256 is
# recorded) and the store's build identity are untouched.
#
#   default      wall/user/maxRSS (/usr/bin/time) + the compiler's `--stats`
#                phase table. Wall time is load-dependent: loadavg is recorded.
#   --callgrind  Ir under callgrind (deterministic, the primary metric), then a
#                phase table by INCLUSIVE Ir of each phase's entry function and
#                the top 20 functions by self and by inclusive Ir.
#                ~60x slower: mem takes over an hour; libraries run in parallel.
#
#   --report     only print the table from the outputs already in DIR.
#
# Output: DIR/<lib>/{cmd.sh,time.txt,stats.txt,cg.out,phases.txt,top.txt} and
# DIR/summary.txt. The first line of every file set is `logosc --version`.
set -uo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${BUILD:-$ROOT/build}
OUT=$ROOT/build/bench-largelib
CG=0 REPORT=0
LIBS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --callgrind) CG=1 ;;
        --report) REPORT=1 ;;
        --out) OUT=$2; shift ;;
        -h|--help) sed -n '2,23p' "$0"; exit 0 ;;
        *) LIBS+=("$1") ;;
    esac
    shift
done
. "$(dirname "$0")/stdlib_modules.sh"   # ADR 0050: the stdlib modules
STDMODS=($(stdlib_modules "$(dirname "$0")/.."))
[ ${#LIBS[@]} -gt 0 ] || LIBS=("${STDMODS[@]}" memoria-ctr memoria-store memoria-testkit)
declare -A TGT=(
    [memoria-ctr]=tests/logos/libmemoria-ctr.a [memoria-store]=tests/logos/libmemoria-store.a
    [memoria-testkit]=tests/logos/libmemoria-testkit.a)
declare -A SRC=(
    [memoria-ctr]=conuco/memoria/src/ctr [memoria-store]=conuco/memoria/src/store
    [memoria-testkit]=conuco/memoria/src/testkit)
for m in "${STDMODS[@]}"; do TGT[$m]=lib/logos/liblogos-$m.a; SRC[$m]=stdlib/${m//-//}; done
BIN=$BUILD/bin/logosc
VER=$("$BIN" --version)
mkdir -p "$OUT"

run_one() {   # $1 = lib
    local L=$1 d=$OUT/$1 cmd
    mkdir -p "$d"
    # Since ADR 0049 R3 a pipelined target ends with a `--wait-archive` step: take the compile itself,
    # without `--pipeline <meta>` (that detaches after the metadata; the work is the same).
    cmd=$(ninja -C "$BUILD" -t commands "${TGT[$L]}" | grep -- '--emit-module' | tail -1 |
          sed -E 's# --pipeline [^ ]+##; s# --notify##')
    case "$cmd" in *"--emit-module"*) ;; *) echo "$L: no --emit-module rule for ${TGT[$L]}" >&2; return 1 ;; esac
    # Redirect only the output archive; every input stays the build's own.
    cmd=$(printf '%s' "$cmd" | sed -E "s# -o [^ ]+# -o $d/lib$L.a#")
    { echo "# $VER"; echo "$cmd"; } > "$d/cmd.sh"
    grep -oE -- '--extern [^ ]+' <<<"$cmd" | sed 's/.*=//' | xargs -r sha256sum > "$d/inputs.sha256"
    local inner=${cmd#*&& }
    if [ "$CG" = 1 ]; then
        ( cd "$ROOT" && eval "valgrind --tool=callgrind --callgrind-out-file=$d/cg.out ${inner}" ) \
            > "$d/cg.log" 2>&1
        echo $? > "$d/rc"
        python3 "$ROOT/scripts/bench-largelib-cg.py" "$d/cg.out" > "$d/phases.txt" 2> "$d/top.txt"
    else
        ( cd "$ROOT" && eval "/usr/bin/time -f '%e %U %S %M' -o $d/time.raw ${inner} --stats" ) \
            > "$d/stats.txt" 2>&1
        echo $? > "$d/rc"
        { echo "# $VER"; echo "# loadavg before/after: $LOAD0 / $(cut -d' ' -f1-3 /proc/loadavg)"
          echo "wall_s user_s sys_s maxrss_kb"; cat "$d/time.raw"; } > "$d/time.txt"
    fi
}

LOAD0=$(cut -d' ' -f1-3 /proc/loadavg)
if [ "$REPORT" = 1 ]; then
    :                                                # table from existing outputs only
elif [ "$CG" = 1 ]; then
    for L in "${LIBS[@]}"; do run_one "$L" & done   # Ir does not depend on load
    wait
else
    for L in "${LIBS[@]}"; do run_one "$L"; done     # serial: wall time is the point
fi

{
echo "# $VER"
if [ "$REPORT" = 1 ]; then echo "# report of $OUT: each run's loadavg is in <lib>/time.txt"
else echo "# $(date -u +%FT%TZ)  loadavg at start: $LOAD0  mode: $([ $CG = 1 ] && echo callgrind || echo wall)"; fi
printf '%-16s %6s %5s %5s %6s %3s %16s %9s %10s %7s %7s %s\n' lib lines files fns insts rc total_Ir Ir/line Ir/inst wall_s user_s maxRSS_MB
for L in "${LIBS[@]}"; do
    d=$OUT/$L
    lines=$(find "$ROOT/${SRC[$L]}" -name '*.logos' -print0 | xargs -0 cat | wc -l)
    files=$(find "$ROOT/${SRC[$L]}" -name '*.logos' | wc -l)
    fns=$(find "$ROOT/${SRC[$L]}" -name '*.logos' -print0 | xargs -0 cat | grep -cE '^\s*(pub(\([a-z]+\))? )?(const |unsafe )*fn ')
    ir=- wall=- user=- rss=-
    [ -f "$d/phases.txt" ] && ir=$(awk '$1=="TOTAL"{gsub(",","",$2); print $2}' "$d/phases.txt")
    if [ -f "$d/time.raw" ]; then
        read -r wall user _ rss < <(tail -1 "$d/time.raw"); rss=$((rss / 1024))
    fi
    # insts: functions the output archive defines (each a mono instance or a non-generic fn)
    insts=$(nm --defined-only "$d/lib$L.a" 2>/dev/null | awk 'NF==3 && $2 ~ /[TtWw]/ && $3 !~ /^\.L/' | wc -l)
    per=- peri=-; [ "$ir" != - ] && per=$((ir / lines)) && peri=$((ir / (insts > 0 ? insts : 1)))
    printf '%-16s %6d %5d %5d %6d %3s %16s %9s %10s %7s %7s %s\n' "$L" "$lines" "$files" "$fns" "$insts" \
        "$(cat "$d/rc" 2>/dev/null || echo -)" "$ir" "$per" "$peri" "$wall" "$user" "$rss"
done
} | tee "$OUT/summary.txt"
