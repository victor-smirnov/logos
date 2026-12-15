#!/usr/bin/env bash
# bench_compiles_gate — every live program under bench/ compiles and gives its answer.
#
#   bench_compiles_gate.sh <logosc> <lib-dir> <repo> <work-dir>
#
# THE DEFECT. Nothing compiled bench/: the parity programs and deem_point_get rotted
# under intended language changes (usize indexing, unused_must_use = error, no raw
# pointer autoderef) and were found broken only when ADR 0049 R1 tried to measure them.
#
# WHAT IS ASSERTED.
#  1. Every tracked .logos file under bench/ is in LIVE or STALE below; STALE equals the
#     first column of bench/README.md's "## Stale" table (a new bench must be classified).
#  2. parity/<b>.logos, -O2 -C overflow-checks=off, run with R=3, prints the value in
#     bench_compiles.expected (recorded from the rustc twin bench/parity/<b>.rs).
#  3. deem_point_get/{btree,memoria}.logos, MODE 0/1/2, -O2: each exits 0 (2 = wrong sum).
set -uo pipefail
LOGOSC="${1:?logosc}"; LIBDIR="${2:?lib dir}"; REPO="${3:?repo}"; WORK="${4:?work dir}"
B="$REPO/bench"; EXP="$REPO/tests/logos/bench_compiles.expected"
PARITY="arith btree dot fannkuch fib fnv knuc mandel nbody revcomp spectral structsum"
LIVE="$(for p in $PARITY; do printf "parity/%s.logos " $p; done)deem_point_get/btree.logos deem_point_get/memoria.logos"
STALE="http_hello.logos http_hello_mt.logos garden/origin.logos mpsc_stress.logos persistent_map_bench.logos make.sh run.sh rust_hyper/"
rm -rf "$WORK"; mkdir -p "$WORK"; fail=0
bad() { echo "FAIL: $*"; fail=1; }

readme=$(awk '/^## Stale/{s=1;next} /^## /{s=0} s && /^\| `/' "$B/README.md" | sed -E 's/^\| `([^`]+)`.*/\1/' | sort | tr '\n' ' ')
want=$(printf '%s\n' $STALE | sort | tr '\n' ' ')
[ "$readme" = "$want" ] || bad "bench/README.md stale table [$readme] != gate STALE [$want]"
# Tracked files only: a run's gitignored output (bench/bin/...) is not a bench.
for f in $(git -C "$B" ls-files -- '*.logos' | sort); do  # lint:git-ok — which files are benches (tracked) vs a run's output is what git knows
  case " $LIVE $STALE " in *" $f "*) ;; *) bad "bench/$f is neither LIVE nor STALE";; esac
done
for f in $LIVE; do [ -f "$B/$f" ] || bad "LIVE bench/$f does not exist"; done

link() { cc "$1" -Wl,--start-group "$LIBDIR"/*.a -Wl,--end-group -lpthread -lm -lstdc++ -luring \
           -Wl,--gc-sections -Wl,--allow-multiple-definition -o "$2"; }
jobs=""
for p in $PARITY; do jobs+="parity $p $B/parity/$p.logos -O2 -C overflow-checks=off"$'\n'; done
for s in btree memoria; do for m in 0 1 2; do
  sed "s/\bMODE\b/$m/g" "$B/deem_point_get/$s.logos" > "$WORK/dpg_${s}_$m.logos"
  jobs+="dpg ${s}_$m $WORK/dpg_${s}_$m.logos -O2"$'\n'
done; done
while read -r kind name src flags; do [ -n "$kind" ] || continue; n="${kind}_$name"
  "$LOGOSC" "$src" $flags -o "$WORK/$n.o" < /dev/null > "$WORK/$n.log" 2>&1 || { echo compile > "$WORK/$n.st"; continue; }
  link "$WORK/$n.o" "$WORK/$n.bin" >> "$WORK/$n.log" 2>&1 || { echo link > "$WORK/$n.st"; continue; }
  echo ok > "$WORK/$n.st"
done <<< "$jobs"

for p in $PARITY; do n=parity_$p
  st=$(cat "$WORK/$n.st" 2>/dev/null); [ "$st" = ok ] || { bad "parity/$p.logos: $st"; head -5 "$WORK/$n.log"; continue; }
  want=$(awk -v b="$p" '$1==b{print $2}' "$EXP"); [ -n "$want" ] || { bad "no expected value for $p"; continue; }
  got=$(timeout 60 "$WORK/$n.bin" 3); rc=$?
  [ $rc -eq 0 ] && [ "$got" = "$want" ] || bad "parity/$p.logos R=3: got '$got' rc=$rc, want '$want'"
done
for s in btree memoria; do for m in 0 1 2; do n=dpg_${s}_$m
  st=$(cat "$WORK/$n.st" 2>/dev/null); [ "$st" = ok ] || { bad "deem_point_get/$s.logos MODE=$m: $st"; head -5 "$WORK/$n.log"; continue; }
  timeout 60 "$WORK/$n.bin"; rc=$?
  [ $rc -eq 0 ] || bad "deem_point_get/$s.logos MODE=$m exited $rc"
done; done
[ $fail -eq 0 ] && echo "PASS: $(echo $LIVE | wc -w) live benches compile and answer; $(echo $STALE | wc -w) stale skipped by name"
exit $fail  # lint:exit-ok — fail is 0 or 1
