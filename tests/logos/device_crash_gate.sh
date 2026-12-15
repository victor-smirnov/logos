#!/usr/bin/env bash
# device_crash_gate.sh LOGOSC FIXTURE LIB_DIR
#
# ADR 0040 B3 — A CRASH AT ANY STEP OF A PUBLICATION RECOVERS THE LAST
# CHECKPOINT. The fixture (memoria_store_file_device.logos) writes checkpoint
# cp1 to a file, then, in a new process for every K and both modes, opens it,
# commits cp2 and publishes it through a device that ends the process at its
# K-th write or barrier. A third process opens the file and must find exactly
# the checkpoint the DURABILITY MODEL below predicts, with contents matching
# its formula; it then publishes around an open transaction and commits cp3,
# which a fourth process must find.
#
# The expectation is computed HERE from the device-operation log the crashing
# process prints, not by the store: the header slots are the writes below
# position 4096 (the reserved front), and a publication is in effect once its
# header write is durable.
#   kill: every write issued before the crash is durable; the crashing write
#         is torn (half written), so it is not.
#   lose: only writes followed by a completed barrier are durable.
# The loop ends at the first K the publication survives; then cp2 is expected.
set -uo pipefail

LOGOSC="${1:?usage: $0 LOGOSC FIXTURE LIB_DIR}"
FIXTURE="${2:?}"
LIB_DIR="${3:?}"

TMPD="$(mktemp -d)"
trap 'rm -rf "$TMPD"' EXIT

export LOGOS_LIB_DIR="$LIB_DIR"
if ! "$LOGOSC" "$FIXTURE" -o "$TMPD/f.o" > "$TMPD/cc.log" 2>&1; then
    echo "FAIL(2): logosc failed on $FIXTURE"; tail -20 "$TMPD/cc.log"; exit 2
fi
if grep -qE '^(mlir_gen|sema|mono): ' "$TMPD/cc.log"; then
    echo "FAIL(2): logosc exited 0 but self-diagnosed:"
    grep -E '^(mlir_gen|sema|mono): ' "$TMPD/cc.log" | head -5; exit 2
fi
ARCHIVES=()
for a in "$LIB_DIR"/liblstdlib*.a; do [ -f "$a" ] && ARCHIVES+=("$a"); done
for a in "$LIB_DIR"/liblogos-*.a;  do [ -f "$a" ] && ARCHIVES+=("$a"); done
for a in "$LIB_DIR"/*.a; do
    case "$(basename "$a")" in
        liblstdlib*|liblogos-*) ;;
        *) [ -f "$a" ] && ARCHIVES+=("$a") ;;
    esac
done
if ! cc "$TMPD/f.o" -Wl,--start-group "${ARCHIVES[@]}" -Wl,--end-group \
        -lpthread -lm -lstdc++ -Wl,--gc-sections -Wl,--allow-multiple-definition \
        -o "$TMPD/f.bin" 2> "$TMPD/link.log"; then
    echo "FAIL(2): cc link failed"; tail -20 "$TMPD/link.log"; exit 2
fi

B="$TMPD/f.bin"
cd "$TMPD" || exit 2
"$B" prep base.dev > prep.out 2>&1
if [ $? -ne 0 ] || ! grep -qx 'prep publish true' prep.out; then
    echo "FAIL(3): the cp1 publication failed"; cat prep.out; exit 3
fi

FAIL=0
for MODE in kill lose; do
    K=1; N1=0; N2=0
    while :; do
        cp base.dev w.dev
        "$B" crash w.dev "$K" "$MODE" > crash.out 2>&1
        RC=$?
        if [ "$RC" -eq 0 ]; then
            if ! grep -qx 'published true' crash.out; then
                echo "FAIL(3): $MODE K=$K: the cp2 publication failed"; tail -5 crash.out; exit 3
            fi
            EXPECT=cp2; DONE=1
        elif [ "$RC" -eq 77 ]; then
            # ⚠ THE LOG MUST REACH THE CRASH: a lost log would predict cp1 always.
            LAST=$(sed -n 's/^op \([0-9]*\) .*/\1/p' crash.out | tail -1)
            if [ "$LAST" != "$K" ] || [ "$(tail -1 crash.out)" != crash ]; then
                echo "FAIL(4): $MODE K=$K: the operation log does not end at the crash"; tail -5 crash.out; exit 4
            fi
            EXPECT=$(awk -v mode="$MODE" -v k="$K" '
                $1 == "op" && $3 == "write" && $2 < k && $4 < 4096 { hdr = $2 }
                $1 == "op" && $3 == "barrier" && $2 < k { if (hdr && hdr < $2) synced = 1 }
                END {
                    if (mode == "kill") print (hdr ? "cp2" : "cp1");
                    else print (synced ? "cp2" : "cp1");
                }' crash.out)
            DONE=0
        else
            echo "FAIL(3): $MODE K=$K: the crashing phase exited $RC"; tail -10 crash.out; exit 3
        fi
        "$B" check w.dev > check.out 2>&1
        RC=$?
        if [ "$RC" -ne 0 ] || [ "$(sed -n 1p check.out)" != "restored $EXPECT true" ] \
                || ! grep -qx 'publish open true' check.out || ! grep -qx 'publish cp3 true' check.out; then
            echo "FAIL(5): $MODE K=$K: expected 'restored $EXPECT true' (rc $RC):"
            head -5 check.out; tail -3 crash.out; FAIL=1
        fi
        "$B" verify w.dev > verify.out 2>&1
        if [ $? -ne 0 ] || [ "$(cat verify.out)" != "restored cp3 true" ]; then
            echo "FAIL(5): $MODE K=$K: cp3 was not found after the check publication:"
            head -5 verify.out; FAIL=1
        fi
        [ "$EXPECT" = cp1 ] && N1=$((N1 + 1)) || N2=$((N2 + 1))
        [ "$DONE" = 1 ] && break
        K=$((K + 1))
        if [ "$K" -gt 20000 ]; then echo "FAIL(4): $MODE: the publication never completes"; exit 4; fi
    done
    # ⚠ BOTH OUTCOMES MUST OCCUR, or the injection measured nothing.
    if [ "$N1" -eq 0 ] || [ "$N2" -eq 0 ]; then
        echo "FAIL(4): $MODE: $N1 crash(es) recovered cp1, $N2 cp2 — one outcome never occurred"; exit 4
    fi
    echo "$MODE: $K publication steps; $N1 recovered cp1, $N2 recovered cp2"
done
[ "$FAIL" != 0 ] && exit 5
echo "PASS: every crash point recovered the checkpoint the durability model predicts"
exit 0
