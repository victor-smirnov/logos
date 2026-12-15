#!/usr/bin/env bash
# codegen_units_gate.sh LOGOSC STDLIB_BIN_DIR REPO_ROOT WORK_DIR
#
# THE CODEGEN UNIT COUNT (ADR 0051 Rn+1, ADR 0049 D3): at -O1+ the default is the
# number of physical cores; LOGOS_EMIT_SHARDS overrides it, `-C codegen-units=N`
# overrides both; -O0 is one unit unless N is given. The oracle is the archive's
# object members, and P is counted here, not by logosc: unique (CORE, SOCKET) rows
# of `lscpu -p`, else unique (physical_package_id, core_id) in sysfs.
#  (a) flag F + env E -> F objects;  (b) env E -> E;  (c) -O2 default -> P;
#  (d) -O0 -> 1;  (e) -O0 with the flag F -> F;  (f) codegen-units=0 is an error.
# F and E differ from each other and from P, so no case passes by another's rule.
set -uo pipefail
unset MAKEFLAGS MFLAGS LFORGE_MAKEFLAGS LOGOS_EMIT_SHARDS
LOGOSC="${1:?logosc}"; LIBDIR="${2:?stdlib bin dir}"; REPO="${3:?repo root}"; WORK="${4:?work dir}"
rm -rf "$WORK" && mkdir -p "$WORK/tmp" || exit 1
WORK="$(cd "$WORK" && pwd)"; LIBDIR="$(cd "$LIBDIR" && pwd)"
case "$LOGOSC" in /*) ;; *) LOGOSC="$(cd "$(dirname "$LOGOSC")" && pwd)/$(basename "$LOGOSC")" ;; esac
fail=0; bad() { printf 'FAIL: %s\n' "$*"; fail=1; }

P=$(lscpu -p=CORE,SOCKET 2>/dev/null | grep -v '^#' | sort -u | grep -c '' || true)
[ "${P:-0}" -ge 1 ] || P=$(for c in /sys/devices/system/cpu/cpu[0-9]*/topology; do
    echo "$(cat "$c/physical_package_id") $(cat "$c/core_id")"; done 2>/dev/null | sort -u | grep -c '' || true)
[ "${P:-0}" -ge 1 ] || { echo "FAIL: no physical core count from lscpu or sysfs"; exit 1; }
F=3; E=5; case "$P" in 3|5) F=2; E=7 ;; esac

emit() {  # emit <tag> [env...] -- [logosc args...]: prints the archive's object count
    local tag=$1 envs=(); shift
    while [ "$1" != -- ]; do envs+=("$1"); shift; done; shift
    ( cd "$REPO" && env TMPDIR="$WORK/tmp" "${envs[@]}" "$LOGOSC" "$@" --emit-module \
        tests/logos/shardgate/shardgate.module -L "$LIBDIR" -o "$WORK/$tag.a" ) > "$WORK/$tag.log" 2>&1 ||
        { bad "($tag) the compile failed"; tail -3 "$WORK/$tag.log"; echo -1; return; }
    ar t "$WORK/$tag.a" | grep -c '\.o$' || true
}
check() { [ "$2" = "$3" ] || bad "($1) $2 objects, want $3"; echo "($1) $2 objects (want $3)"; }

check a "$(emit a LOGOS_EMIT_SHARDS=$E -- -O2 -C codegen-units=$F)" $F
check b "$(emit b LOGOS_EMIT_SHARDS=$E -- -O2)" $E
check c "$(emit c -- -O2)" "$P"
check d "$(emit d -- -O0)" 1
check e "$(emit e -- -O0 --codegen-units=$F)" $F
"$LOGOSC" -O2 -C codegen-units=0 --emit-module "$REPO/tests/logos/shardgate/shardgate.module" -L "$LIBDIR" \
    -o "$WORK/f.a" > "$WORK/f.log" 2>&1 && bad "(f) codegen-units=0 was accepted"
grep -q "codegen-units must be >= 1" "$WORK/f.log" || bad "(f) no error for codegen-units=0: $(head -1 "$WORK/f.log")"

[ $fail = 0 ] || { echo "codegen_units_gate: FAILED"; exit 1; }
echo "codegen_units_gate: OK (P=$P physical cores, F=$F, E=$E)"
