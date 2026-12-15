#!/usr/bin/env bash
# memoria_consumer_gate.sh BUILD_ROOT JOBS
#
# ADR 0063 C3: Logos checks its consumer. Memoria/C++ (branch `writ`) builds
# against THIS Logos build's Writ/C++ package (Logos::writ, Logos::peg_gen_cpp)
# and its unit tests pass. A change to Writ/C++, peg_gen_cpp or the LogosWrit
# package that breaks Memoria is red here, not at the next hand-made Memoria
# build (R12 changed both the package and the generator; only R12's own Memoria
# build saw it).
#
# The Memoria build lives in BUILD_ROOT/memoria_consumer: one per Logos build,
# incremental after the first run (a full Memoria build). Memoria's CMake
# reruns itself when the LogosWrit package files change, and its generated
# parsers depend on the peg_gen_cpp binary, so an incremental build sees every
# Logos-side change that matters.
#
# JOBS: ninja's parallelism, equal to the slots lt reserves for this test
# (its `processors`), so lt stays the one scheduler.
#
# Inputs (environment, with the defaults of the machine this was written on):
#   LOGOS_MEMORIA_SRC    Memoria checkout on branch writ   (~/cxx/memoria-writ)
#   LOGOS_MEMORIA_VCPKG  vcpkg root                         (~/cxx/vcpkg)
#   LOGOS_MEMORIA_VCPKG_INSTALLED  installed vcpkg packages (~/cxx/mbuild-writ/vcpkg_installed)
#   LOGOS_MEMORIA_OVERLAY  vcpkg overlay ports              (~/cxx/overlay)
# A missing input is NOT RUN (exit 77, lt reports it skipped), never a pass.
set -u
BUILD=${1:?usage: memoria_consumer_gate.sh BUILD_ROOT JOBS}
JOBS=${2:?usage: memoria_consumer_gate.sh BUILD_ROOT JOBS}
SRC=${LOGOS_MEMORIA_SRC:-$HOME/cxx/memoria-writ}
VCPKG=${LOGOS_MEMORIA_VCPKG:-$HOME/cxx/vcpkg}
INSTALLED=${LOGOS_MEMORIA_VCPKG_INSTALLED:-$HOME/cxx/mbuild-writ/vcpkg_installed}
OVERLAY=${LOGOS_MEMORIA_OVERLAY:-$HOME/cxx/overlay}
OUT=$BUILD/memoria_consumer

for need in "$SRC/CMakeLists.txt" "$SRC/cmake/LogosWrit.cmake" \
            "$VCPKG/scripts/buildsystems/vcpkg.cmake" "$INSTALLED" "$BUILD/LogosWritConfig.cmake"; do
    if [ ! -e "$need" ]; then
        echo "memoria_consumer: NOT RUN — missing $need"
        exit 77
    fi
done

mkdir -p "$OUT"
if [ ! -f "$OUT/build.ninja" ]; then
    echo "memoria_consumer: configuring $SRC in $OUT (a full Memoria build follows)"
    if ! cmake -S "$SRC" -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
            -DCMAKE_TOOLCHAIN_FILE="$VCPKG/scripts/buildsystems/vcpkg.cmake" \
            -DVCPKG_OVERLAY_PORTS="$OVERLAY" -DVCPKG_INSTALLED_DIR="$INSTALLED" \
            -DVCPKG_MANIFEST_INSTALL=OFF -DLogosWrit_DIR="$BUILD" -DBUILD_TESTS=ON \
            > "$OUT/configure.log" 2>&1; then
        echo "FAIL: Memoria does not configure against this Logos build:"
        grep -A6 'CMake Error' "$OUT/configure.log" | head -30
        rm -f "$OUT/build.ninja"
        exit 1
    fi
fi

if ! ninja -C "$OUT" -j "$JOBS" memoria_unit_tests > "$OUT/build.log" 2>&1; then
    echo "FAIL: Memoria does not build against this Logos build ($OUT/build.log):"
    grep -E 'error:|CMake Error|FAILED' "$OUT/build.log" | head -30
    exit 1
fi

if ! "$OUT/tests/unit/memoria_unit_tests" > "$OUT/unit.log" 2>&1; then
    echo "FAIL: Memoria unit tests ($OUT/unit.log):"
    tail -30 "$OUT/unit.log"
    exit 1
fi
echo "memoria_consumer: OK — $(grep -E 'All tests passed' "$OUT/unit.log")"
