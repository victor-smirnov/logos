#!/usr/bin/env bash
# memoria_consumer_gate.sh BUILD_ROOT JOBS
#
# ADR 0063 C3: Logos checks its consumer. Memoria/C++ (branch `dev`) builds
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
#   LOGOS_MEMORIA_SRC    Memoria checkout: dev's newest commit that passed Memoria's full
#                        ctest, moved there by Memoria (never by Logos)   (~/cxx/memoria-writ)
#   LOGOS_MEMORIA_CMAKE  CMake 4 (Memoria is C++26; the system 3.28 is not enough)
#                        (~/cxx/vcpkg/downloads/tools/cmake-4.4.4-linux/cmake-4.4.4-linux-x86_64/bin/cmake)
#   LOGOS_MEMORIA_GCC_ROOT  GCC 16 (Memoria's MEMORIA_GCC_ROOT picks gcc/g++ under it)   (/opt/gcc-16.2)
#   LOGOS_MEMORIA_PREFIX  installed vcpkg packages, through CMAKE_PREFIX_PATH
#                        (~/cxx/mbuild-writ/vcpkg_installed/x64-linux)
# The configure is Memoria dev's own (its build/dev cache, scripts/check-logos-minimum.sh):
# RelWithDebInfo (the unit tests' assertions want it), C++26, MEMORIA_REFLECTION.
# A missing input is NOT RUN (exit 77, lt reports it skipped), never a pass.
set -u
BUILD=${1:?usage: memoria_consumer_gate.sh BUILD_ROOT JOBS}
JOBS=${2:?usage: memoria_consumer_gate.sh BUILD_ROOT JOBS}
SRC=${LOGOS_MEMORIA_SRC:-$HOME/cxx/memoria-writ}
CMAKE4=${LOGOS_MEMORIA_CMAKE:-$HOME/cxx/vcpkg/downloads/tools/cmake-4.4.4-linux/cmake-4.4.4-linux-x86_64/bin/cmake}
GCC_ROOT=${LOGOS_MEMORIA_GCC_ROOT:-/opt/gcc-16.2}
PREFIX=${LOGOS_MEMORIA_PREFIX:-$HOME/cxx/mbuild-writ/vcpkg_installed/x64-linux}
OUT=$BUILD/memoria_consumer

for need in "$SRC/CMakeLists.txt" "$SRC/cmake/LogosWrit.cmake" "$CMAKE4" \
            "$GCC_ROOT/bin/g++" "$PREFIX" "$BUILD/LogosWritConfig.cmake"; do
    if [ ! -e "$need" ]; then
        echo "memoria_consumer: NOT RUN — missing $need"
        exit 77
    fi
done

# A build directory configured with another compiler (the clang-era gate) cannot be
# reconfigured in place: start it afresh.
if [ -f "$OUT/CMakeCache.txt" ] && ! grep -q "^MEMORIA_GCC_ROOT:.*=$GCC_ROOT\$" "$OUT/CMakeCache.txt"; then
    rm -rf "$OUT"
fi
mkdir -p "$OUT"
# Configured on EVERY run, with this build's package named: a cache that once failed to
# find it holds LogosWrit_DIR-NOTFOUND, and ninja's own re-run of cmake keeps that cache
# value, so a configure only on the first run never recovered (red from run 5686 on, after
# the checkout's Logos minimum moved). An unchanged configure is cheap.
[ -f "$OUT/build.ninja" ] || echo "memoria_consumer: configuring $SRC in $OUT (a full Memoria build follows)"
if true; then
    if ! "$CMAKE4" -S "$SRC" -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
            "-DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O2 -g -fno-omit-frame-pointer" \
            "-DCMAKE_C_FLAGS_RELWITHDEBINFO=-O2 -g -fno-omit-frame-pointer" \
            -DMEMORIA_GCC_ROOT="$GCC_ROOT" -DMEMORIA_CXX_STANDARD=26 -DMEMORIA_REFLECTION=ON \
            -DCMAKE_PREFIX_PATH="$PREFIX" -DLogosWrit_DIR="$BUILD" -DBUILD_TESTS=ON \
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

if ! TMPDIR=/dev/shm "$OUT/tests/unit/memoria_unit_tests" > "$OUT/unit.log" 2>&1; then
    echo "FAIL: Memoria unit tests ($OUT/unit.log):"
    tail -30 "$OUT/unit.log"
    exit 1
fi
echo "memoria_consumer: OK — $(grep -E 'All tests passed|^test cases:' "$OUT/unit.log" | tail -1)"
