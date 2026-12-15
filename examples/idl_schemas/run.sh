#!/usr/bin/env bash
# run.sh [BUILD_DIR] [OUT_DIR] — build the schemas demo and run it: the Logos
# library server (IDL v2) and two C++ clients, one generated from v2 and one
# from v1 (library_v1.logos), as two sessions against one server on 127.0.0.1.
# The server host, the transport and the channel are the HRPC demo's
# (../idl_hrpc).
#
#   1. logos-idl --cxx: library.logos -> library.hpp, library_v1.logos -> library_v1.hpp;
#   2. logosc: library.logos -> library.o (the server's objects);
#   3. c++: server = ../idl_hrpc/server.cpp + library.o + the Logos stdlib + HRPC;
#           client = client.cpp + library.hpp, client_v1 = client_v1.cpp + library_v1.hpp;
#   4. start the server (two sessions), run the v2 client, then the v1 client.
#
# BUILD_DIR defaults to the repository's build/; OUT_DIR (where the headers and
# the binaries land, kept for reading) to BUILD_DIR/examples/idl_schemas. PORT in
# the environment picks the port.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
B=$(cd "${1:-$ROOT/build}" && pwd)
OUT=${2:-$B/examples/idl_schemas}
mkdir -p "$OUT"
LOGOSC=$B/bin/logosc
CXX=${CXX:-clang++-20}
PORT=${PORT:-$((20000 + $$ % 20000))}
LIBS=("$B/src/hrpc/liblogos_hrpc.a" "$B/src/reactor/liblogos_reactor.a" "$B/src/writ/liblogos_writ.a"
      "$B/src/verification/liblogos_verification.a" -luring -ldl -lpthread -lm)
HRPC=$ROOT/examples/idl_hrpc
FLAGS=(-std=c++23 -O1 -Wall -Wextra -I "$ROOT/include" -I "$OUT" -I "$HERE" -I "$HRPC")
quiet() { grep -v -e 'warning: ' -e 'logosc: wrote' >&2 || true; }

"$LOGOSC" --emit-idl --cxx "$HERE/library.logos" -o "$OUT/library.hpp" 2> >(quiet) > /dev/null
"$LOGOSC" --emit-idl --cxx "$HERE/library_v1.logos" -o "$OUT/library_v1.hpp" 2> >(quiet) > /dev/null
"$LOGOSC" "$HERE/library.logos" -o "$OUT/library.o" 2> >(quiet) > /dev/null
"$CXX" "${FLAGS[@]}" -c "$HRPC/server.cpp" -o "$OUT/server.o"
"$CXX" "${FLAGS[@]}" -c "$HERE/client.cpp" -o "$OUT/client.o"
"$CXX" "${FLAGS[@]}" -c "$HERE/client_v1.cpp" -o "$OUT/client_v1.o"
"$CXX" "$OUT/server.o" "$OUT/library.o" -Wl,--start-group "$B"/lib/logos/liblstdlib*.a "$B"/lib/logos/liblogos-*.a -Wl,--end-group \
    "${LIBS[@]}" -Wl,--gc-sections -Wl,--allow-multiple-definition -Wl,-z,noexecstack -o "$OUT/server"
"$CXX" "$OUT/client.o" "${LIBS[@]}" -Wl,-z,noexecstack -o "$OUT/client"
"$CXX" "$OUT/client_v1.o" "${LIBS[@]}" -Wl,-z,noexecstack -o "$OUT/client_v1"

"$OUT/server" "$PORT" 2 > "$OUT/server.log" 2>&1 &
SRV=$!
trap 'kill $SRV 2>/dev/null || true' EXIT
# Wait until the server listens or dies; no fixed cap (a loaded machine starts it late; the caller bounds the time).
until grep -q listening "$OUT/server.log" 2>/dev/null || ! kill -0 $SRV 2>/dev/null; do sleep 0.05; done
grep -q listening "$OUT/server.log" || { echo "server did not start:"; cat "$OUT/server.log"; exit 1; }
"$OUT/client" "$PORT"
"$OUT/client_v1" "$PORT"
wait $SRV
trap - EXIT
sed 's/^/    /' "$OUT/server.log"
