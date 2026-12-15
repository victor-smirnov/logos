#!/usr/bin/env bash
# ADR 0062 R8: build tests/writ_consumer against Writ/C++ twice — from the Logos
# build tree (LogosWrit_DIR=<build>) and from an install of component `writ` into a
# fresh prefix (CMAKE_PREFIX_PATH=<prefix>/lib/logos/<SLOT>) — run both, and check
# the installed program links the versioned soname from the prefix, not the build.
# usage: run.sh <logos-src> <logos-build>
set -euo pipefail
SRC=$1; BUILD=$2
T=$(mktemp -d "$BUILD/writ_consumer.XXXXXX"); trap 'rm -rf "$T"' EXIT
gen=(); command -v ninja >/dev/null && gen=(-G Ninja)

cmake -S "$SRC/tests/writ_consumer" -B "$T/bt" "${gen[@]}" -DLogosWrit_DIR="$BUILD" -DCMAKE_CXX_COMPILER="${CXX:-c++}" >/dev/null
cmake --build "$T/bt" >/dev/null
"$T/bt/writ_consumer" > "$T/bt.out"

cmake --install "$BUILD" --component writ --prefix "$T/prefix" >/dev/null
cfg=$(ls -d "$T"/prefix/lib/logos/*/lib/cmake/LogosWrit)
slot=${cfg%/lib/cmake/LogosWrit}
for f in include/logos/writ/document.hpp include/logos/core/expected.hpp lib/cmake/LogosWrit/LogosWritConfigVersion.cmake; do
    [[ -e "$slot/$f" ]] || { echo "FAIL: not installed: $f"; exit 1; }
done
cmake -S "$SRC/tests/writ_consumer" -B "$T/inst" "${gen[@]}" -DCMAKE_PREFIX_PATH="$slot" -DCMAKE_CXX_COMPILER="${CXX:-c++}" >/dev/null
cmake --build "$T/inst" >/dev/null
"$T/inst/writ_consumer" > "$T/inst.out"
cmp -s "$T/bt.out" "$T/inst.out" || { echo "FAIL: the two builds print differently"; exit 1; }

needed=$(readelf -d "$T/inst/writ_consumer" | sed -n 's/.*NEEDED.*\[\(liblogos-writ[^]]*\)\].*/\1/p')
[[ "$needed" =~ ^liblogos-writ\.so\.0\.[0-9]+$ ]] || { echo "FAIL: NEEDED is '$needed', not liblogos-writ.so.0.<minor>"; exit 1; }
resolved=$(ldd "$T/inst/writ_consumer" | sed -n "s/.*$needed => \([^ ]*\).*/\1/p")
[[ "$resolved" == "$slot/lib/"* ]] || { echo "FAIL: $needed resolves to '$resolved', not the prefix"; exit 1; }
echo "writ_consumer: build tree and install prefix alike, $needed from the prefix"
cat "$T/inst.out"
