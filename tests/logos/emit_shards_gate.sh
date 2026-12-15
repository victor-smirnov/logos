#!/usr/bin/env bash
# emit_shards_gate.sh LOGOSC STDLIB_BIN_DIR REPO_ROOT WORK_DIR
#
# CODEGEN UNITS + THINLTO (ADR 0049 R1), asserted on a small module and on the
# stdlib archives the corpus links against.
#
# The oracle is the ARCHIVE, not the program: the consumer recompiles from the
# `.wr0` whatever it cannot find in an object, so an archive whose units lost
# every body still links and prints the right answer (measured).
# Every detecting assertion reads `nm` over the members; the program is kept
# for the link, where a duplicate strong definition lands. The gate never
# re-derives the partition: each check is a relation between emitted artifacts.
#
#  A.  members: one object + 8 at S=1; 16 units + 8 at S=16 (pinned: the -O2
#      default is the physical core count, asserted by codegen_units_gate), at
#      W=1 and on a second run. Fires if the env knob is lost.
#  A2. negative control: S=1 and S=16 differ, and S=16 has members
#      *.s0.o..*.s15.o, so the equalities below cannot hold vacuously.
#  F.  D2: W=1, W=default and a second S=16 run are byte-identical.
#  B.  every unit object is >= 64 bytes (an ELF header) — truncation only; a
#      bodyless unit is ~500 bytes, which C sees.
#  C.  D3: the defined-global name set of the units, less the locals ThinLTO
#      promoted (`<name>.llvm.<digits>`) and the linkonce data objects (`V`) S=1 dropped, equals the single object's; >= 8 units
#      define a global; the single object defines >= 32.
#  G.  every logos layer archive in STDLIB_BIN_DIR (built at the default) has P
#      unit members, P = physical cores counted here by lscpu, and at least half
#      of min(P, its globals) of them define a global: the corpus runs against a
#      ThinLTO stdlib. Units are buckets of a link-name hash, so a small layer
#      leaves some empty (lcm-rt,: 27 globals, two of 16 units empty), as in C;
#      one unit taking all is no partition. P = 1: one object.
#  C2. no strong (T/D/R/B) name is defined by two units of a layer.
#  D.  drop glue in the layers' units is W (weak), >= 2 names examined.
#  H.  tests/logos/shardgate_iso: no call to a tiny function of another unit is
#      left after ThinLTO (the retype of calls IRMover typed apart; control:
#      without retype_calls_to_callee, ~10 calls to each mk<i> remain).
#  I.  LOGOS_VERIFY_LAYOUT: one verifier report per unit, W=1 = W=16 (report
#      and archive), twice.
#  E.  the consumer links (without --allow-multiple-definition) and prints
#      SUM=360 = sum(i,0..15) + sum(2i,0..15) against S=1 and S=16.
#
# The fixture manifest carries `id shardgate_fixture`: without an explicit id the
# module tag is a hash of the output path and two paths differ by construction.
# TMPDIR goes to the work dir because emit_module's intermediates are keyed by
# the module name only.
set -uo pipefail
unset MAKEFLAGS MFLAGS LFORGE_MAKEFLAGS   # its subject is W threads, which an inherited pool would cap (ADR 0051 R6)

LOGOSC="${1:?logosc}"
LIBDIR="${2:?stdlib bin dir}"
REPO="${3:?repo root}"
WORK="${4:?work dir}"

rm -rf "$WORK" || exit 1
mkdir -p "$WORK/tmp" || exit 1
WORK="$(cd "$WORK" && pwd)"                       || exit 1
REPO="$(cd "$REPO" && pwd)"                       || exit 1
LIBDIR="$(cd "$LIBDIR" && pwd)"                   || exit 1
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0
note() { printf '%s\n' "$*"; }
bad()  { printf 'FAIL: %s\n' "$*"; fail=1; }
# Never `producer | grep -q` under pipefail (SIGPIPE reads as failure): count.
count_lines() { grep -c '' "$1" 2>/dev/null || true; }
# Link names contain spaces: the name is everything after address and letter.
nm_pairs() { nm -g --defined-only "$@" 2>/dev/null \
    | sed -nE 's/^[0-9a-fA-F]+ (.) (.*)$/\1\t\2/p'; }
UNITS=16
# P: the default unit count, counted independently of logosc (lscpu, else sysfs).
P=$(lscpu -p=CORE,SOCKET 2>/dev/null | grep -v '^#' | sort -u | grep -c '' || true)
[ "${P:-0}" -ge 1 ] || P=$(for c in /sys/devices/system/cpu/cpu[0-9]*/topology; do echo "$(cat "$c/physical_package_id") $(cat "$c/core_id")"; done 2>/dev/null | sort -u | grep -c '' || true)

emit() {  # emit <out.a> <shards|-> <workers|->
    local out="$1" env=()
    [ "$2" != - ] && env+=("LOGOS_EMIT_SHARDS=$2")
    [ "$3" != - ] && env+=("LOGOS_EMIT_WORKERS=$3")
    ( cd "$REPO" && env TMPDIR="$WORK/tmp" "${env[@]}" \
        "$LOGOSC" -O2 --emit-module tests/logos/shardgate/shardgate.module \
        -L "$LIBDIR" -o "$out" ) > "$out.log" 2>&1
}

A1="$WORK/libshardgate_s1.a"
AD="$WORK/libshardgate_d.a"
AD2="$WORK/libshardgate_d2.a"
AW1="$WORK/libshardgate_w1.a"
for spec in "$A1 1 -" "$AD $UNITS -" "$AD2 $UNITS -" "$AW1 $UNITS 1"; do
    set -- $spec
    emit "$1" "$2" "$3"; rc=$?
    if [ "$rc" != "0" ]; then
        bad "emit-module FAILED at shards=$2 workers=$3 (rc=$rc):"; tail -5 "$1.log"
        echo "emit_shards_gate: FAILED"; exit 1
    fi
done
note "built: S=1, S=$UNITS, S=$UNITS again, S=$UNITS at W=1"

# ── A / A2 ────────────────────────────────────────────────────────────────
for a in "$A1" "$AD" "$AD2" "$AW1"; do ar t "$a" > "$a.t" 2>/dev/null; done
n1=$(count_lines "$A1.t")
[ "$n1" = "9" ] || bad "S=1: $n1 members, expected 9 (one object + .wr0 .pkgi .imp .dig .abi-layout/-closure/-pub .symx)"
for a in "$AD" "$AD2" "$AW1"; do
    n=$(count_lines "$a.t")
    [ "$n" = "$((UNITS + 8))" ] || bad "$(basename "$a"): $n members, expected $((UNITS + 8)) ($UNITS units + 8)"
done
nsh=$(grep -c '\.s[0-9]*\.o$' "$AD.t" 2>/dev/null || true)
[ "${nsh:-0}" = "$UNITS" ] || bad "S=$UNITS: ${nsh:-0} members named *.sN.o, expected $UNITS"
cmp -s "$A1" "$AD" && bad "S=1 and the S=$UNITS archive are byte-identical — the units did nothing"
note "members: S=1 -> $n1, S=$UNITS -> $(count_lines "$AD.t")"

# ── F ─────────────────────────────────────────────────────────────────────
cmp -s "$AD" "$AW1" || bad "the S=$UNITS archive differs at W=1 — the result depends on the schedule"
cmp -s "$AD" "$AD2" || bad "two S=$UNITS builds differ — the result is not a function of the input"
note "W=1, W=default and a second S=$UNITS run: compared"

# ── extract ───────────────────────────────────────────────────────────────
X1="$WORK/x1"; XD="$WORK/xd"
mkdir -p "$X1" "$XD" || exit 1
( cd "$X1" && ar x "$A1" ) || bad "ar x failed on the S=1 archive"
( cd "$XD" && ar x "$AD" ) || bad "ar x failed on the S=$UNITS archive"
OBJ1="$X1/shardgate.o"
[ -f "$OBJ1" ] || bad "S=1: no shardgate.o member"
UOBJ=()
for i in $(seq 0 $((UNITS - 1))); do
    f="$XD/shardgate.o.s$i.o"
    if [ -f "$f" ]; then UOBJ+=("$f"); else bad "S=$UNITS: no unit member shardgate.o.s$i.o"; fi
done

# ── B ─────────────────────────────────────────────────────────────────────
for f in "${UOBJ[@]}"; do
    sz=$(stat -c %s "$f" 2>/dev/null || echo 0)
    [ "${sz:-0}" -ge 64 ] || bad "unit member $(basename "$f") is $sz bytes — not an object file"
done

promoted='\.llvm\.[0-9]+$'
if [ "${#UOBJ[@]}" = "$UNITS" ] && [ -f "$OBJ1" ]; then
    # ── C ─────────────────────────────────────────────────────────────────
    nm_pairs "$OBJ1" | cut -f2 | sort -u > "$WORK/names1.txt"
    : > "$WORK/pairsd.txt"
    nonempty=0
    for f in "${UOBJ[@]}"; do
        nm_pairs "$f" | sort -u >> "$WORK/pairsd.txt"
        per=$(nm_pairs "$f" | cut -f2 | sort -u | grep -c '' || true)
        [ "${per:-0}" -ge 1 ] && nonempty=$((nonempty + 1))
    done
    # 52 globals over 16 buckets may leave one empty; one unit taking all is no partition.
    [ "$nonempty" -ge 8 ] || bad "only $nonempty of $UNITS units define a global"
    cut -f2 "$WORK/pairsd.txt" | grep -vE "$promoted" | sort -u > "$WORK/namesd.txt"
    npro=$(cut -f2 "$WORK/pairsd.txt" | grep -cE "$promoted" || true)
    c1=$(count_lines "$WORK/names1.txt"); cd_=$(count_lines "$WORK/namesd.txt")
    comm -23 "$WORK/names1.txt" "$WORK/namesd.txt" > "$WORK/only1.txt"
    # A linkonce DATA object (`V`: a vtable; since ADR 0055 R2a the `Box<dyn Sp>` ones here) is discardable — collect_defined lists it
    # apart from the defined set — and S=1 drops it once every use is devirtualised, while a unit that exported it
    # before ThinLTO keeps its copy. Only that one direction, and only `V`, is excused; it is counted.
    awk -F'\t' '$1 == "V" { print $2 }' "$WORK/pairsd.txt" | sort -u > "$WORK/discardd.txt"
    comm -13 "$WORK/names1.txt" "$WORK/namesd.txt" | comm -23 - "$WORK/discardd.txt" > "$WORK/onlyd.txt"
    ndis=$(comm -13 "$WORK/names1.txt" "$WORK/discardd.txt" | grep -c '' || true)
    o1=$(count_lines "$WORK/only1.txt"); od=$(count_lines "$WORK/onlyd.txt")
    [ "${c1:-0}" -ge 32 ] || bad "the S=1 object defines only ${c1:-0} globals — the comparison is vacuous"
    [ "${o1:-0}" = "0" ] || { bad "$o1 name(s) defined at S=1 are defined by no unit:"; head -5 "$WORK/only1.txt"; }
    [ "${od:-0}" = "0" ] || { bad "$od name(s) defined by a unit are not defined at S=1 (beyond promoted locals):"; head -5 "$WORK/onlyd.txt"; }
    note "defined globals: S=1 -> $c1, units -> $cd_ (+$npro promoted locals), only-S1 $o1, only-units $od (+$ndis discardable linkonce data)"

fi

# ── G / C2 / D on the stdlib ──────────────────────────────────────────────
# Every layer has P units (the default), each defining a global; no strong name is defined
# by two units of one layer; drop glue is W.
nlay=0
: > "$WORK/glue.txt"
for a in "$LIBDIR"/liblogos-*.a; do
    [ -f "$a" ] || continue
    nlay=$((nlay + 1)); la=$(basename "$a" .a)
    nu=$(ar t "$a" 2>/dev/null | grep -cE '\.s[0-9]+\.o$' || true)
    [ "${nu:-0}" = "$((P > 1 ? P : 0))" ] || bad "$la: ${nu:-0} unit members, expected $((P > 1 ? P : 0)) (P=$P physical cores)"
    XL="$WORK/x_$la"; mkdir -p "$XL" && ( cd "$XL" && ar x "$a" ) || { bad "ar x failed on $la"; continue; }
    : > "$XL.pairs"
    uo=("$XL"/*.s[0-9]*.o); [ "$P" -gt 1 ] || uo=("$XL"/*.o)   # P = 1: the one object
    lne=0
    for f in "${uo[@]}"; do
        nm_pairs "$f" | sort -u > "$f.pairs"
        [ -s "$f.pairs" ] && lne=$((lne + 1))
        cat "$f.pairs" >> "$XL.pairs"
    done
    lg=$(cut -f2 "$XL.pairs" | sort -u | grep -c '' || true)
    lneed=$(( (${lg:-0} < ${#uo[@]} ? ${lg:-0} : ${#uo[@]}) / 2 )); [ "$lneed" -ge 1 ] || lneed=1
    [ "$lne" -ge "$lneed" ] || bad "$la: only $lne of ${#uo[@]} units define a global (${lg:-0} globals; need $lneed)"
    cut -f2 "$XL.pairs" | sort | uniq -d > "$XL.dups"
    ns=0
    [ -s "$XL.dups" ] && ns=$(awk -F'\t' 'NR==FNR{d[$0]=1; next} ($2 in d) && $1 ~ /^[TDRB]$/' \
        "$XL.dups" "$XL.pairs" | sort -u | grep -c '' || true)
    [ "${ns:-0}" = "0" ] || bad "$la: $ns strong definition(s) of a name defined by more than one unit"
    grep -P '^.\t.*__\$drop_glue$' "$XL.pairs" >> "$WORK/glue.txt"
done
[ "$nlay" -ge 4 ] || bad "only $nlay liblogos-*.a archive(s) in $LIBDIR — G examined nothing"
ng=$(cut -f2 "$WORK/glue.txt" | sort -u | grep -c '' || true)
[ "${ng:-0}" -ge 2 ] || bad "only ${ng:-0} drop-glue name(s) in the stdlib units — D examines nothing"
nb=$(grep -vP '^W\t' "$WORK/glue.txt" | grep -c '' || true)
[ "${nb:-0}" = "0" ] || { bad "$nb drop-glue definition(s) in the stdlib units are not W:"; grep -vP '^W\t' "$WORK/glue.txt" | head -5; }
note "stdlib: $nlay layers x $P units, no strong duplicate, $ng drop-glue name(s) all W"

# ── H: a call between units is direct after import ──────────────────────────
# Each sum<i> calls mk<j>/get<j> of twelve one-layout structs; at -O2 every call
# inlines. A call left in a unit object means an import kept a call typed apart
# from its callee (the struct-type merge), which LLVM treats as indirect.
AI="$WORK/libshardiso.a"
if ( cd "$REPO" && TMPDIR="$WORK/tmp" "$LOGOSC" -O2 --emit-module tests/logos/shardgate_iso/iso.module \
        -L "$LIBDIR" -o "$AI" ) > "$AI.log" 2>&1; then
    XI="$WORK/xi"; mkdir -p "$XI" && ( cd "$XI" && ar x "$AI" )
    nsum=$(nm_pairs "$XI"/*.s[0-9]*.o | grep -cP '^T\t.*\$sum[0-9]+__' || true)
    [ "${nsum:-0}" = "12" ] || bad "H: ${nsum:-0} sum<i> definitions in the units, expected 12 — H examines nothing"
    ncall=$(objdump -dr "$XI"/*.s[0-9]*.o 2>/dev/null | grep -cE 'R_X86_64_(PLT32|PC32).*shardiso\$(mk|get)[0-9]+__' || true)
    [ "${ncall:-0}" = "0" ] || bad "H: $ncall call(s) to mk<i>/get<i> left in the units — an imported call is typed apart from its callee"
    note "H: 12 sum<i>, $ncall calls to mk/get left"
else
    bad "H: emit-module of the iso fixture failed:"; tail -5 "$AI.log"
fi

# ── E ─────────────────────────────────────────────────────────────────────
link_and_run() {  # link_and_run <archive> <tag>
    local ar_path="$1" tag="$2"
    local obj="$WORK/use_$tag.o" bin="$WORK/use_$tag"
    if ! ( cd "$REPO" && TMPDIR="$WORK/tmp" "$LOGOSC" tests/logos/shardgate_use/use.logos \
            -L "$LIBDIR" -l "$ar_path" -o "$obj" ) > "$WORK/use_$tag.clog" 2>&1; then
        bad "consumer failed to compile against $tag:"; tail -5 "$WORK/use_$tag.clog"; return
    fi
    local archives=()
    for a in "$LIBDIR"/liblstdlib*.a "$LIBDIR"/liblogos-*.a; do [ -f "$a" ] && archives+=("$a"); done
    archives+=("$ar_path")
    if ! cc "$obj" -Wl,--start-group "${archives[@]}" -Wl,--end-group \
            -lpthread -lm -lstdc++ -o "$bin" > "$WORK/use_$tag.llog" 2>&1; then
        bad "consumer failed to LINK against $tag:"
        grep -m5 -E 'multiple definition|undefined reference' "$WORK/use_$tag.llog" || tail -5 "$WORK/use_$tag.llog"
        return
    fi
    local out rc
    out=$("$bin" 2>/dev/null); rc=$?
    [ "$rc" = "0" ] || bad "consumer against $tag exited $rc"
    [ "$out" = "SUM=360" ] || bad "consumer against $tag printed '$out', expected 'SUM=360'"
    note "consumer against $tag: rc=$rc out='$out'"
}
link_and_run "$A1" "s1"
link_and_run "$AD" "units"

# ── I: the layout verifier inside the units ─────────────────────────────────
# Under LOGOS_VERIFY_LAYOUT each unit's mlir_gen records into the cross-engine
# ledger and runs the verifier. A unit records into its own buffer and reports
# after the pool, in unit order (layout::UnitRecords), so W=1 and W=16 print the
# same 16 census lines and write the same archive. Control: before the buffers,
# W=16 aborted with "double free or corruption" (the units pushed into one vector).
for spec in "w1 1" "w16 16" "w16b 16"; do
    set -- $spec
    ( cd "$REPO" && env TMPDIR="$WORK/tmp" LOGOS_VERIFY_LAYOUT=1 LOGOS_EMIT_SHARDS=$UNITS LOGOS_EMIT_WORKERS="$2" \
        "$LOGOSC" -O2 --emit-module tests/logos/shardgate/shardgate.module \
        -L "$LIBDIR" -o "$WORK/lv_$1.a" ) > "$WORK/lv_$1.err" 2>&1 || bad "I: LOGOS_VERIFY_LAYOUT at W=$2 failed"
done
nlv=$(grep -c '^layout-verify: ' "$WORK/lv_w1.err" 2>/dev/null || true)
[ "${nlv:-0}" = "$UNITS" ] || bad "I: ${nlv:-0} layout-verify lines at W=1, expected $UNITS (one per unit)"
for t in w16 w16b; do
    cmp -s "$WORK/lv_w1.err" "$WORK/lv_$t.err" || bad "I: the verifier's report at W=16 ($t) differs from W=1"
    cmp -s "$WORK/lv_w1.a" "$WORK/lv_$t.a" || bad "I: the archive under LOGOS_VERIFY_LAYOUT at W=16 ($t) differs from W=1"
done
note "I: LOGOS_VERIFY_LAYOUT: $nlv unit reports, W=1 = W=16 x2"

if [ "$fail" != "0" ]; then
    echo "emit_shards_gate: FAILED"
    exit 1
fi
echo "emit_shards_gate: OK"
