#!/usr/bin/env bash
# run.sh [BUILD_DIR] [OUT_DIR] — build the IDL-over-HRPC demo and run it: the
# Logos server and the C++ client, two processes on 127.0.0.1.
#
#   1. logos-idl --cxx: bank.logos -> bank.hpp (the client classes);
#   2. logosc: bank.logos -> bank.o (the server's objects);
#   3. c++: server = server.cpp + bank.o + the Logos stdlib + HRPC;
#           client = client.cpp + bank.hpp + HRPC (no Logos code);
#   4. start the server (one session), run the client against it.
#
# BUILD_DIR defaults to the repository's build/; OUT_DIR (where bank.hpp and the
# binaries land, kept for reading) to BUILD_DIR/examples/idl_hrpc. PORT in the
# environment picks the port.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
B=$(cd "${1:-$ROOT/build}" && pwd)
OUT=${2:-$B/examples/idl_hrpc}
mkdir -p "$OUT"
LOGOSC=$B/bin/logosc
CXX=${CXX:-clang++-20}
PORT=${PORT:-$((20000 + $$ % 20000))}
LIBS=("$B/src/hrpc/liblogos_hrpc.a" "$B/src/reactor/liblogos_reactor.a" "$B/src/writ/liblogos_writ.a"
      "$B/src/verification/liblogos_verification.a" -luring -ldl -lpthread -lm)
FLAGS=(-std=c++23 -O1 -Wall -Wextra -I "$ROOT/include" -I "$OUT" -I "$HERE")

"$LOGOSC" --emit-idl --cxx "$HERE/bank.logos" -o "$OUT/bank.hpp" 2> >(grep -v -e 'warning: ' -e 'logosc: wrote' >&2 || true) > /dev/null
"$LOGOSC" "$HERE/bank.logos" -o "$OUT/bank.o" 2> >(grep -v -e 'warning: ' -e 'logosc: wrote' >&2 || true) > /dev/null
"$CXX" "${FLAGS[@]}" -c "$HERE/server.cpp" -o "$OUT/server.o"
"$CXX" "${FLAGS[@]}" -c "$HERE/client.cpp" -o "$OUT/client.o"
"$CXX" "$OUT/server.o" "$OUT/bank.o" -Wl,--start-group "$B"/lib/logos/liblstdlib*.a "$B"/lib/logos/liblogos-*.a -Wl,--end-group \
    "${LIBS[@]}" -Wl,--gc-sections -Wl,--allow-multiple-definition -Wl,-z,noexecstack -o "$OUT/server"
"$CXX" "$OUT/client.o" "${LIBS[@]}" -Wl,-z,noexecstack -o "$OUT/client"

"$OUT/server" "$PORT" 1 > "$OUT/server.log" 2>&1 &
SRV=$!
trap 'kill $SRV 2>/dev/null || true' EXIT
# Wait until the server listens or dies; no fixed cap (a loaded machine starts it late; the caller bounds the time).
until grep -q listening "$OUT/server.log" 2>/dev/null || ! kill -0 $SRV 2>/dev/null; do sleep 0.05; done
grep -q listening "$OUT/server.log" || { echo "server did not start:"; cat "$OUT/server.log"; exit 1; }
"$OUT/client" "$PORT"
wait $SRV
trap - EXIT
sed 's/^/    /' "$OUT/server.log"
