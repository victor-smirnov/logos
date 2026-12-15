#!/usr/bin/env bash
# bench_compiles_gate — every live program under bench/ compiles and gives its answer.
#
#   bench_compiles_gate.sh <logosc> <lib-dir> <repo> <work-dir> [parity <b> | dpg <btree|memoria>_<MODE>]
#
# Without the last two arguments: the roster (1) only. With them: that ONE program
# (2 or 3) — each is its own lt test (one_scheduler_lint), generated from PARITY below.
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
LOGOSC="${1:?logosc}"; LIBDIR="${2:?lib dir}"; REPO="${3:?repo}"; WORK="${4:?work dir}"; KIND="${5:-}"; ONE="${6:-}"
B="$REPO/bench"; EXP="$REPO/tests/logos/bench_compiles.expected"
PARITY="arith btree dot fannkuch fib fnv knuc mandel nbody revcomp spectral structsum"
LIVE="$(for p in $PARITY; do printf "parity/%s.logos " $p; done)deem_point_get/btree.logos deem_point_get/memoria.logos"
STALE="http_hello.logos http_hello_mt.logos garden/origin.logos mpsc_stress.logos persistent_map_bench.logos make.sh run.sh rust_hyper/"
# Each program owns $WORK/<kind>_<b>; the roster touches no work dir (they run at once).
if [ -n "$KIND" ]; then WORK="$WORK/${KIND}_$ONE"; rm -rf "$WORK"; mkdir -p "$WORK"; fi
fail=0
bad() { echo "FAIL: $*"; fail=1; }

if [ -z "$KIND" ]; then
readme=$(awk '/^## Stale/{s=1;next} /^## /{s=0} s && /^\| `/' "$B/README.md" | sed -E 's/^\| `([^`]+)`.*/\1/' | sort | tr '\n' ' ')
want=$(printf '%s\n' $STALE | sort | tr '\n' ' ')
[ "$readme" = "$want" ] || bad "bench/README.md stale table [$readme] != gate STALE [$want]"
# Tracked files only: a run's gitignored output (bench/bin/...) is not a bench.
for f in $(git -C "$B" ls-files -- '*.logos' | sort); do  # lint:git-ok — which files are benches (tracked) vs a run's output is what git knows
  case " $LIVE $STALE " in *" $f "*) ;; *) bad "bench/$f is neither LIVE nor STALE";; esac
done
for f in $LIVE; do [ -f "$B/$f" ] || bad "LIVE bench/$f does not exist"; done
  [ $fail -eq 0 ] && echo "PASS: $(echo $LIVE | wc -w) live benches classified; $(echo $STALE | wc -w) stale skipped by name"
  exit $fail  # lint:exit-ok — fail is 0 or 1
fi

link() { cc "$1" -Wl,--start-group "$LIBDIR"/*.a -Wl,--end-group -lpthread -lm -lstdc++ -luring \
           -Wl,--gc-sections -Wl,--allow-multiple-definition -o "$2"; }
case "$KIND" in
  parity) case " $PARITY " in *" $ONE "*) ;; *) echo "FAIL: parity/$ONE is not in PARITY"; exit 1;; esac
          jobs="parity $ONE $B/parity/$ONE.logos -O2 -C overflow-checks=off";;
  dpg)    s=${ONE%_*}; m=${ONE##*_}
          case "$s:$m" in btree:[012]|memoria:[012]) ;; *) echo "FAIL: no deem_point_get bench $ONE"; exit 1;; esac
          sed "s/\bMODE\b/$m/g" "$B/deem_point_get/$s.logos" > "$WORK/dpg_$ONE.logos"
          jobs="dpg $ONE $WORK/dpg_$ONE.logos -O2";;
  *) echo "FAIL: unknown kind $KIND"; exit 1;;
esac
while read -r kind name src flags; do [ -n "$kind" ] || continue; n="${kind}_$name"
  "$LOGOSC" "$src" $flags -o "$WORK/$n.o" < /dev/null > "$WORK/$n.log" 2>&1 || { echo compile > "$WORK/$n.st"; continue; }
  link "$WORK/$n.o" "$WORK/$n.bin" >> "$WORK/$n.log" 2>&1 || { echo link > "$WORK/$n.st"; continue; }
  echo ok > "$WORK/$n.st"
done <<< "$jobs"

for p in $( [ "$KIND" = parity ] && echo "$ONE" ); do n=parity_$p
  st=$(cat "$WORK/$n.st" 2>/dev/null); [ "$st" = ok ] || { bad "parity/$p.logos: $st"; head -5 "$WORK/$n.log"; continue; }
  want=$(awk -v b="$p" '$1==b{print $2}' "$EXP"); [ -n "$want" ] || { bad "no expected value for $p"; continue; }
  got=$(timeout 60 "$WORK/$n.bin" 3); rc=$?
  [ $rc -eq 0 ] && [ "$got" = "$want" ] || bad "parity/$p.logos R=3: got '$got' rc=$rc, want '$want'"
done
for sm in $( [ "$KIND" = dpg ] && echo "$ONE" ); do s=${sm%_*}; m=${sm##*_}; n=dpg_$sm
  st=$(cat "$WORK/$n.st" 2>/dev/null); [ "$st" = ok ] || { bad "deem_point_get/$s.logos MODE=$m: $st"; head -5 "$WORK/$n.log"; continue; }
  timeout 60 "$WORK/$n.bin"; rc=$?
  [ $rc -eq 0 ] || bad "deem_point_get/$s.logos MODE=$m exited $rc"
done
[ $fail -eq 0 ] && echo "PASS: $KIND $ONE compiles and answers"
exit $fail  # lint:exit-ok — fail is 0 or 1
