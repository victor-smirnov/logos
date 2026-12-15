cmake_minimum_required(VERSION 3.28)

# Toolchain: Logos builds with the distribution's stock C++23 toolchain
# (any recent clang or gcc) against stock LLVM/MLIR dev packages. The Jenny
# (custom Clang 21) fork is no longer required. To pick a specific stock
# compiler pass -DCMAKE_CXX_COMPILER=clang++-20 (or set CC/CXX). The legacy
# Jenny toolchain remains available opt-in via
#   -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/jenny.cmake

# ⚠ 0.37.0 -> 0.38.0 ON 2026-08-09, AND THE BUMP IS THE POINT, NOT A SIDE EFFECT.
# P5 deleted the Deem interpreter and the DBSP incremental engine, REMOVING ABI
# records: `logos.mem.deem.Query`, `.QRows`, `.QBodyTab`, `.QRelReg` and every
# symbol reachable only through them. Removals are BREAKING (additions alone are
# not and owe no bump). Authorised: the library API has no users outside Logos.
# `scripts/abi-check.sh`'s BUMP GATE compares MAJOR.MINOR against the base ref,
# so the MINOR is what has to move.
project(logos VERSION 0.197.0 LANGUAGES CXX C ASM)

# ── Version & parallel-install slot ──────────────────────────────────────
# Single source of truth: project(VERSION) above + the pre-release marker
# below. Three language-development stages read off the version:
#   preview     LOGOS_VERSION_PRE=preview, major 0 → 0.Y.Z-preview (nothing guaranteed)
#   stabilising LOGOS_VERSION_PRE="",     major 0 → 0.Y.Z         (tools stable, lang fluid)
#   stable      major >= 1                           → X.Y.Z         (full guarantees)
# `-preview` is ORTHOGONAL — it attaches to any version, a version-safe space for
# experiments.
set(LOGOS_VERSION_PRE "preview" CACHE STRING
    "Pre-release marker appended as -<PRE> (empty = released). Orthogonal to X.Y.Z.")

# FULL = X.Y.Z[-preview] — reported by --version, CPack package version.
# SLOT = X.Y[-preview]   — the parallel-install / ABI-compat boundary users pin to
#        (minor bump = ABI break; see memory project_versioning_abi). Drives the
#        versioned binary `logosc-<SLOT>` and stdlib dir `lib/logos/<SLOT>/`.
set(LOGOS_VERSION_FULL "${PROJECT_VERSION}")
set(LOGOS_VERSION_SLOT "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
if(LOGOS_VERSION_PRE)
    set(LOGOS_VERSION_FULL "${LOGOS_VERSION_FULL}-${LOGOS_VERSION_PRE}")
    set(LOGOS_VERSION_SLOT "${LOGOS_VERSION_SLOT}-${LOGOS_VERSION_PRE}")
endif()

# Release vs snapshot. A release is created EXPLICITLY (-DLOGOS_RELEASE=ON, set by
# the release flow once the ABI check has fixed the version): it owns the clean
# slot X.Y[-preview]. EVERY other build is a SNAPSHOT and gets a git discriminator
# (branch + short commit [+ -dirty]) appended to the slot, so it installs into its
# OWN slot and can never masquerade as / collide with a release or another build:
#   - `cpack` straight off main HEAD          → ...-main-g<sha>      (caught by default)
#   - a feature branch / an uncontrolled fork → ...-<branch>-g<sha>
#   - a dirty working tree                    → ...-g<sha>-dirty
# Default OFF means an accidental release-shaped package is impossible without opt-in.
option(LOGOS_RELEASE
    "Official release build → clean X.Y[-preview] install slot. OFF (default) = snapshot, slot git-disambiguated." OFF)
set(LOGOS_VERSION_BASE "${LOGOS_VERSION_FULL}")
if(LOGOS_RELEASE)
    message(STATUS "Logos ${LOGOS_VERSION_FULL}  [RELEASE]  install slot: logosc-${LOGOS_VERSION_SLOT}")
else()
    include(${CMAKE_SOURCE_DIR}/cmake/LogosVersion.cmake)
    logos_snapshot_disc(${CMAKE_SOURCE_DIR} _disc _full_disc)
    # Install SLOT uses the STABLE disc (one slot per branch/snapshot — a build
    # timestamp must NOT churn the install dir).
    set(LOGOS_VERSION_SLOT "${LOGOS_VERSION_SLOT}-${_disc}")
    # FULL (what `--version` reports + the @abi stamp + the lforge
    # rebuild-on-toolchain-change check) must distinguish otherwise-identical
    # builds. This value is the configure-time one (messages, CPack); the
    # compiler's own copy is regenerated at every build (src/compiler).
    set(LOGOS_VERSION_BASE "${LOGOS_VERSION_FULL}")
    set(LOGOS_VERSION_FULL "${LOGOS_VERSION_FULL}+${_full_disc}")
    message(STATUS "Logos ${LOGOS_VERSION_FULL}  [SNAPSHOT — not a release]  install slot: logosc-${LOGOS_VERSION_SLOT}")
    message(STATUS "  snapshot installs into its own slot; pass -DLOGOS_RELEASE=ON for an official release build")
endif()

# Default to an optimised build when the user hasn't explicitly picked one.
# Single-config generators (Ninja, Make) leave CMAKE_BUILD_TYPE empty by
# default, which gets no `-O` flags and makes the compiler ~6× slower —
# Logos' parser alone dropped from 7μs/byte to 0.4μs/byte once Release
# was enabled. Pick RelWithDebInfo so debuggers still work.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING
        "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Logos uses no C++20 modules. CMake 3.28 turns on per-TU module dependency
# scanning by default for C++20+ targets, which pulls in a `clang-scan-deps`
# requirement for no benefit here. Turn it off — fewer toolchain pieces, and
# faster scanning.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Strict warnings
add_compile_options(-Wall -Wextra -Wpedantic -Wno-unused-parameter)

include(GNUInstallDirs)

# ── LLVM / MLIR toolchain discovery ──────────────────────────────────────
#
# Logos builds against the distribution's STOCK LLVM/MLIR dev packages —
# on Ubuntu 24.04 that is `llvm-20-dev` + `libmlir-20-dev` + `mlir-20-tools` +
# `clang-20`, installed straight from the distro repos, no apt.llvm.org and no
# Jenny fork. Selection prefers a CERTIFIED series and announces what it took —
# see the block below; it is no longer "the newest one present". Pin one with
#   -DLOGOS_LLVM_SERIES=20
# or point at a toolchain outside /usr/lib/llvm-NN entirely with:
#   -DLOGOS_LLVM_DIR=/path/to/lib/cmake/llvm -DLOGOS_MLIR_DIR=/path/to/lib/cmake/mlir
# Optimization level for Logos library/package archives built via
# `logosc --emit-module` (stdlib layers, peg_gen_logos, …). The emit-module
# path used to hardcode -O0 ("skip opt pipeline" for fast builds); logosc now
# honors -O on that path. -O2 here makes the shipped stdlib + tools actually
# optimized (measured ~3.34× on the peg_gen_logos parser). Set to empty for the
# old fast-but-unoptimized build. Affects build time, not correctness (gated by
# ctest + the peg_gen_logos oracle).
set(LOGOS_LIB_OPT "-O2" CACHE STRING "logosc -O level for --emit-module library archives (empty = -O0)")

set(LOGOS_LLVM_DIR  "" CACHE PATH "LLVM cmake dir (empty = auto-discover stock)")
set(LOGOS_MLIR_DIR  "" CACHE PATH "MLIR cmake dir (empty = auto-discover stock)")
set(LOGOS_CLANG_DIR "" CACHE PATH "Clang cmake dir (empty = auto-discover stock)")

# ── WHICH series, and how loudly ─────────────────────────────────────────
#
# "Newest present wins" was the old rule, and it is the wrong rule: it makes the
# compiler we build with a function of whatever happens to be installed, and it
# picks silently. A toolchain nobody gated is a variable nobody is watching.
#
# CERTIFIED is the list the test suite is actually run against, in preference
# order — CI (.github/workflows/abi.yml) and docker/Dockerfile.builder both pin
# 20, and the full 6808-test suite passes on it. Anything outside the list still
# builds, but says so.
#
# KNOWN_BAD carries a MEASURED miscompile, not a suspicion. Series 21 at -O2
# drops the presence-bit update of one TinyObjectMap key: the value reaches the
# element buffer but `has_key()` reads false, so a Writ field silently vanishes
# for its reader. Bracketed A-B-A and sized by a differential build with dead-
# store elimination disabled — across the whole suite it costs exactly
# tests/logos/fail/deem_diag_located.logos, but the blast radius is only bounded
# BELOW: a dropped field nobody asserts on stays invisible. clang-19, clang-20
# and g++-14 are all clean at -O2, so it is specific to that series. Refused by
# default rather than warned about, because the failure mode is silence.
set(LOGOS_LLVM_SERIES_CERTIFIED "20" CACHE STRING
    "LLVM/MLIR major series the gate set runs against, in preference order")
set(LOGOS_LLVM_SERIES_FALLBACK "22;19;18" CACHE STRING
    "Ungated series to fall back on, in preference order (used with a warning)")
set(LOGOS_LLVM_SERIES_KNOWN_BAD "21" CACHE STRING
    "Series with a measured miscompile — refused unless LOGOS_LLVM_ALLOW_KNOWN_BAD")
set(LOGOS_LLVM_SERIES "" CACHE STRING
    "Pin exactly one LLVM/MLIR major series (empty = pick a certified one, then a fallback)")
option(LOGOS_LLVM_ALLOW_KNOWN_BAD
       "Build against a series with a measured miscompile anyway" OFF)

# A series is a CANDIDATE only when every cmake package we go on to consume is
# there — llvm AND mlir AND clang. Testing LLVMConfig.cmake alone accepted a
# half-installed series and failed much later with an unrelated-looking error:
# measured on a box carrying llvm-19 with no MLIR beside llvm-21 with no LLVM.
function(_logos_series_complete _v _out)
    if(EXISTS "/usr/lib/llvm-${_v}/lib/cmake/llvm/LLVMConfig.cmake"
       AND IS_DIRECTORY "/usr/lib/llvm-${_v}/lib/cmake/mlir"
       AND IS_DIRECTORY "/usr/lib/llvm-${_v}/lib/cmake/clang")
        set(${_out} TRUE PARENT_SCOPE)
    else()
        set(${_out} FALSE PARENT_SCOPE)
    endif()
endfunction()

if(NOT LOGOS_LLVM_DIR)
    set(_logos_pick "")
    set(_logos_standing "")
    if(LOGOS_LLVM_SERIES)
        # Explicit pin: no searching, and no silent substitution if it is absent.
        _logos_series_complete("${LOGOS_LLVM_SERIES}" _ok)
        if(NOT _ok)
            message(FATAL_ERROR
                "logos: LOGOS_LLVM_SERIES=${LOGOS_LLVM_SERIES} was pinned, but "
                "/usr/lib/llvm-${LOGOS_LLVM_SERIES} does not carry all three cmake "
                "packages (llvm, mlir, clang). Install "
                "llvm-${LOGOS_LLVM_SERIES}-dev libmlir-${LOGOS_LLVM_SERIES}-dev "
                "mlir-${LOGOS_LLVM_SERIES}-tools clang-${LOGOS_LLVM_SERIES}, or "
                "point -DLOGOS_LLVM_DIR at a toolchain yourself.")
        endif()
        set(_logos_pick "${LOGOS_LLVM_SERIES}")
        set(_logos_standing "pinned")
    else()
        foreach(_v IN LISTS LOGOS_LLVM_SERIES_CERTIFIED)
            _logos_series_complete("${_v}" _ok)
            if(_ok)
                set(_logos_pick "${_v}")
                set(_logos_standing "certified")
                break()
            endif()
        endforeach()
        if(NOT _logos_pick)
            foreach(_v IN LISTS LOGOS_LLVM_SERIES_FALLBACK)
                _logos_series_complete("${_v}" _ok)
                if(_ok)
                    set(_logos_pick "${_v}")
                    set(_logos_standing "ungated")
                    break()
                endif()
            endforeach()
        endif()
    endif()

    if(NOT _logos_pick)
        message(FATAL_ERROR
            "logos: no complete stock LLVM/MLIR series found under /usr/lib/llvm-NN "
            "(searched certified [${LOGOS_LLVM_SERIES_CERTIFIED}] then fallback "
            "[${LOGOS_LLVM_SERIES_FALLBACK}]; each needs the llvm, mlir AND clang "
            "cmake packages). On Ubuntu: apt install clang-20 lld-20 llvm-20-dev "
            "libmlir-20-dev mlir-20-tools.")
    endif()

    if(_logos_pick IN_LIST LOGOS_LLVM_SERIES_KNOWN_BAD AND NOT LOGOS_LLVM_ALLOW_KNOWN_BAD)
        message(FATAL_ERROR
            "logos: LLVM/MLIR series ${_logos_pick} carries a MEASURED miscompile "
            "(-O2 drops a TinyObjectMap presence-bit update; a Writ field silently "
            "disappears for its reader — see tests/logos/fail/deem_diag_located.logos). "
            "Build against a certified series [${LOGOS_LLVM_SERIES_CERTIFIED}] instead, "
            "or pass -DLOGOS_LLVM_ALLOW_KNOWN_BAD=ON to accept silently-wrong output.")
    endif()

    set(LOGOS_LLVM_DIR  "/usr/lib/llvm-${_logos_pick}/lib/cmake/llvm"  CACHE PATH "" FORCE)
    set(LOGOS_MLIR_DIR  "/usr/lib/llvm-${_logos_pick}/lib/cmake/mlir"  CACHE PATH "" FORCE)
    set(LOGOS_CLANG_DIR "/usr/lib/llvm-${_logos_pick}/lib/cmake/clang" CACHE PATH "" FORCE)
    set(LOGOS_LLVM_MAJOR "${_logos_pick}" CACHE STRING "Selected stock LLVM major" FORCE)

    # The choice is announced in every case — a build must never leave the reader
    # guessing which compiler produced it.
    if(_logos_pick IN_LIST LOGOS_LLVM_SERIES_KNOWN_BAD)
        message(WARNING
            "logos: building against KNOWN-BAD LLVM/MLIR series ${_logos_pick} "
            "(LOGOS_LLVM_ALLOW_KNOWN_BAD=ON). Output may be silently wrong.")
    elseif(_logos_standing STREQUAL "ungated")
        message(WARNING
            "logos: LLVM/MLIR series ${_logos_pick} is NOT in the certified list "
            "[${LOGOS_LLVM_SERIES_CERTIFIED}] — the gate set has not been run against "
            "it. Treat a failure here as a toolchain suspect before a code suspect.")
    else()
        message(STATUS
            "logos: LLVM/MLIR series ${_logos_pick} (${_logos_standing}) "
            "at /usr/lib/llvm-${_logos_pick}")
    endif()
endif()
# Fallback: recover the major from an explicitly-set (Debian-layout) cmake dir.
if(NOT DEFINED LOGOS_LLVM_MAJOR AND LOGOS_LLVM_DIR MATCHES "llvm-([0-9]+)")
    set(LOGOS_LLVM_MAJOR "${CMAKE_MATCH_1}")
endif()
# An explicit LOGOS_LLVM_DIR names the toolchain: its MLIR and Clang packages are
# the siblings, never whatever series the system search path finds first.
foreach(_pkg MLIR CLANG)
    string(TOLOWER "${_pkg}" _sub)
    if(NOT LOGOS_${_pkg}_DIR AND EXISTS "${LOGOS_LLVM_DIR}/../${_sub}")
        get_filename_component(_sib "${LOGOS_LLVM_DIR}/../${_sub}" ABSOLUTE)
        set(LOGOS_${_pkg}_DIR "${_sib}" CACHE PATH "" FORCE)
    endif()
endforeach()

# ── System module path (bin-relative, baked into logosc) ─────────────────
#
# logosc resolves its system module library directory at runtime by
# readlink'ing /proc/self/exe and appending LOGOS_LIB_RELDIR. Both the
# build tree (build/bin/logosc → build/lib/logos/) and the install tree
# (<prefix>/bin/logosc → <prefix>/lib/logos/) follow the same layout
# so a single relative suffix works for both, no absolute paths baked in.
set(LOGOS_LIB_RELDIR "lib/logos" CACHE STRING
    "Path under install prefix (and mirrored in build tree) for the Logos system module library")
set(LOGOS_BUILD_LIB_DIR ${CMAKE_BINARY_DIR}/${LOGOS_LIB_RELDIR})
# The stdlib layer archives as FILES: a command that compiles against them lists
# this in DEPENDS. The `stdlib_binary` target only orders the build; after a
# stdlib edit it does not rebuild a dependent, which the digest check (ADR 0046
# D4) then refuses.
# ADR 0050: every member module of the stdlib groups (lang, mem, lcm, std),
# lowest first; a group's members are listed in stdlib/<g>/logos.group.
set(LOGOS_STDLIB_MODULES lang mem-core mem-bt mem-wql lcm-rt lcm-canon std)
# ADR 0051 D8: scripts/build-jobserver.sh runs this build under one token pool
# (`logosc --jobserver`). Only a ninja >= 1.13 is a client of it, so this says which
# bound that build gets: (A) ninja's edges and logosc's threads, or (B) the threads only.
if(CMAKE_GENERATOR MATCHES "Ninja")
    execute_process(COMMAND ${CMAKE_MAKE_PROGRAM} --version OUTPUT_VARIABLE _logos_ninja_v
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_logos_ninja_v VERSION_GREATER_EQUAL 1.13)
        message(STATUS "logos: jobserver (A): ninja ${_logos_ninja_v} is a client; "
                       "under scripts/build-jobserver.sh one pool bounds ninja's edges and logosc's threads")
    else()
        message(STATUS "logos: jobserver (B): ninja ${_logos_ninja_v} is not a client (needs >= 1.13); "
                       "under scripts/build-jobserver.sh the pool bounds logosc's threads, not ninja's edges")
    endif()
endif()
set(LOGOS_STDLIB_ARCHIVES "")
foreach(m ${LOGOS_STDLIB_MODULES})
    list(APPEND LOGOS_STDLIB_ARCHIVES ${LOGOS_BUILD_LIB_DIR}/liblogos-${m}.a)
endforeach()
file(MAKE_DIRECTORY ${LOGOS_BUILD_LIB_DIR})
# An archive of a module that no longer exists would still be linked by a
# `liblogos-*.a` glob and scanned as part of the stdlib dir.
file(GLOB _logos_lib_archives ${LOGOS_BUILD_LIB_DIR}/liblogos-*.a)
foreach(a ${_logos_lib_archives})
    if(NOT a IN_LIST LOGOS_STDLIB_ARCHIVES)
        file(REMOVE ${a})
    endif()
endforeach()

# Find dependencies. PkgConfig is used by sub-targets (reactor/hrpc) which
# re-`find_package` it themselves; the SQLite3 dependency was dropped together
# with the verification SQLite trace sink.
find_package(PkgConfig REQUIRED)

# Global includes
include_directories(include)

# ── ctest IS RETIRED: TESTS ARE DISCOVERED AND RUN BY scripts/lt ──────────────
# No CMakeLists registers tests any more. scripts/lt derives the test set from the
# tree (tests/lt_registry.py, via scripts/lt_discover.py) and runs it itself, so a
# new fixture needs no reconfigure and there is one scheduler. CMake only BUILDS
# what the tests consume (logosc, the stdlib layers, the fixture archives, the
# C++ exercisers).
#
# enable_testing() stays for ONE purpose: a bare `ctest` in the build dir (or
# `cmake --build <dir> --target test`, which runs ctest) must FAIL LOUDLY rather
# than answer "No tests were found", which reads like a red tree. The guard is
# two halves of one message, written at configure time into the build dir:
#   · TEST_INCLUDE_FILES: ctest includes it whenever it reads the test list, so
#     the message is printed on EVERY ctest invocation, even `-N` and the default
#     quiet output that never shows a test's own stderr;
#   · the single test `tests_are_run_by_scripts_lt`, which runs the same file in
#     script mode and exits non-zero, so the ctest exit code is red too.
# scripts/lt never discovers this test: it is not in tests/lt_registry.py.
enable_testing()
set(LOGOS_CTEST_RETIRED_MSG "ctest is retired in this repo: tests are discovered and run by scripts/lt (python3 scripts/lt run --plus 10; python3 scripts/lt task ...). See AGENTS.md.")
set(LOGOS_CTEST_RETIRED_SCRIPT ${CMAKE_BINARY_DIR}/ctest_retired.cmake)
file(WRITE ${LOGOS_CTEST_RETIRED_SCRIPT}
    "# Generated by the root CMakeLists.txt — see the ctest-retired note there.\n"
    "message(NOTICE \"\\n*** ${LOGOS_CTEST_RETIRED_MSG}\\n\")\n"
    "if(LOGOS_CTEST_RETIRED_RUN)\n"
    "  message(FATAL_ERROR \"${LOGOS_CTEST_RETIRED_MSG}\")\n"
    "endif()\n")
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${LOGOS_CTEST_RETIRED_SCRIPT})
add_test(NAME tests_are_run_by_scripts_lt
    COMMAND ${CMAKE_COMMAND} -DLOGOS_CTEST_RETIRED_RUN=ON -P ${LOGOS_CTEST_RETIRED_SCRIPT})

# Modules
add_subdirectory(src/verification)
add_subdirectory(src/core)
add_subdirectory(src/writ)

# The following subtrees consume the C++ Writ API and are temporarily
# disabled while Writ/C++ is being brought byte-for-byte in line with the
# Logos wire format.  Re-enable once the Writ refactor is complete and
# exercisers pass.  See docs/writ-alignment.md (TODO) or the top of
# mlir_gen_expr.cpp (ZoneBuilder) for context.
add_subdirectory(src/reactor)
add_subdirectory(src/hrpc)
add_subdirectory(src/jit)
add_subdirectory(src/compiler)
add_subdirectory(tools/peg_gen_cpp)
add_subdirectory(tools/hrpc_gen)
add_subdirectory(tools/logos-audit)
add_subdirectory(tools/lforge)
add_subdirectory(tools/docgen)
add_subdirectory(tools/peg_gen_logos)
add_subdirectory(examples)

# Logos stdlib native runtime (fiber context switch, etc.)
add_subdirectory(stdlib/rt)

# Test fixtures (archives the corpus links); the tests themselves are
# registered in tests/lt_registry.py.
add_subdirectory(tests/logos)

# ── Install rules ────────────────────────────────────────────────────────
#
# Self-contained versioned tree (LLVM-style): every file of a version lives under
# ONE directory; the system dirs carry only symlinks. `cmake --install <build>
# --prefix <P>`:
#
#   <P>/lib/logos/<SLOT>/bin/logosc      — the real compiler binary
#   <P>/lib/logos/<SLOT>/lib/*.a         — its stdlib + runtime archives
#   <P>/bin/logosc-<SLOT> -> ../lib/logos/<SLOT>/bin/logosc   — versioned PATH entry
#   <P>/bin/logosc        -> logosc-<SLOT>                    — unversioned selector
#                                          (symlink for make install;
#                                           update-alternatives in the .deb/.rpm)
#
# The binary finds its stdlib relative to itself (<exe_dir>/../lib), so the tree
# is relocatable and `rm -rf <P>/lib/logos/<SLOT>` removes a version cleanly.
# Future per-version docs/resources for AI agents live under the SAME tree (e.g.
# <P>/lib/logos/<SLOT>/share/…) and are located via `logosc --print-prefix`.
set(LOGOS_TREE_RELDIR "${LOGOS_LIB_RELDIR}/${LOGOS_VERSION_SLOT}")  # lib/logos/<SLOT>

# Unversioned bin/logosc as a plain symlink: ON for `make install` (single dev
# install), OFF for packages — there alternatives owns /usr/bin/logosc so slots
# coexist without a file clash.
option(LOGOS_INSTALL_UNVERSIONED_SYMLINK
    "Install bin/logosc -> logosc-<SLOT> as a file (OFF for coexisting packages; alternatives instead)" ON)

# Real binary + stdlib into the versioned tree.
install(TARGETS logosc RUNTIME DESTINATION ${LOGOS_TREE_RELDIR}/bin)
install(FILES
    ${LOGOS_STDLIB_ARCHIVES}
    ${LOGOS_BUILD_LIB_DIR}/logos-mem.group
    ${LOGOS_BUILD_LIB_DIR}/logos-lcm.group
    ${LOGOS_BUILD_LIB_DIR}/liblstdlib_fibers.a
    ${LOGOS_BUILD_LIB_DIR}/liblstdlib_rt.a
    DESTINATION ${LOGOS_TREE_RELDIR}/lib)
if(LOGOS_BUNDLE_URING_STATIC)
    install(FILES ${LOGOS_BUILD_LIB_DIR}/liblstdlib_uring.a
        DESTINATION ${LOGOS_TREE_RELDIR}/lib)
endif()

# ── gdb/lldb pretty-printers (debugging Logos binaries built with `logosc -g`) ──
# Installed PER SLOT: the enum-metadata schema and Writ layout the printers
# decode are version-coupled to the compiler, so each version ships matching
# printers under its own tree. Locate at runtime via:
#   source "$(logosc --print-prefix)/share/gdb/logos_gdb.py"
# (logos_gdb.py auto-loads logos_writ_gdb.py from the same dir.) Tracked by
# both CPack DEB and RPM (plain install(FILES), unlike install(CODE) symlinks).
set(LOGOS_GDB_SCRIPTS
    tools/gdb/logos_gdb.py
    tools/gdb/logos_writ_gdb.py)
# Build-tree mirror so `$(logosc --print-prefix)/share/gdb` resolves pre-install
# too (build prefix = CMAKE_BINARY_DIR). COPYONLY re-copies when a script changes.
foreach(_gdb_script ${LOGOS_GDB_SCRIPTS})
    get_filename_component(_gdb_name ${_gdb_script} NAME)
    configure_file(${CMAKE_SOURCE_DIR}/${_gdb_script}
                   ${CMAKE_BINARY_DIR}/share/gdb/${_gdb_name} COPYONLY)
endforeach()
install(FILES ${LOGOS_GDB_SCRIPTS} DESTINATION ${LOGOS_TREE_RELDIR}/share/gdb)

# LLDB data formatters (same per-slot rationale; lldb has its own Python API, so
# this is a separate module from the gdb printers). Located via
# `$(logosc --print-prefix)/share/lldb/logos_lldb.py`.
configure_file(${CMAKE_SOURCE_DIR}/tools/gdb/logos_lldb.py
               ${CMAKE_BINARY_DIR}/share/lldb/logos_lldb.py COPYONLY)
install(FILES tools/gdb/logos_lldb.py DESTINATION ${LOGOS_TREE_RELDIR}/share/lldb)

# logos-gdb / logos-lldb launchers (rust-gdb / rust-lldb style): self-locate the
# formatters in their own slot tree (<slot>/bin/logos-gdb → <slot>/share/gdb;
# logos-lldb → <slot>/share/lldb). Installed beside logosc in the slot bin/,
# mirrored to the build tree, and exposed on PATH like logosc below.
configure_file(${CMAKE_SOURCE_DIR}/tools/gdb/logos-gdb
               ${CMAKE_BINARY_DIR}/bin/logos-gdb COPYONLY)
configure_file(${CMAKE_SOURCE_DIR}/tools/gdb/logos-lldb
               ${CMAKE_BINARY_DIR}/bin/logos-lldb COPYONLY)
install(PROGRAMS tools/gdb/logos-gdb tools/gdb/logos-lldb
        DESTINATION ${LOGOS_TREE_RELDIR}/bin)

# lforge — the primary Logos build tool (cargo-style; drives logosc). Installed
# beside logosc in the slot tree; exposed on PATH as an alternatives slave so it
# always tracks the selected logosc, and finds its sibling logosc via /proc/self/exe.
install(PROGRAMS ${CMAKE_BINARY_DIR}/bin/lforge DESTINATION ${LOGOS_TREE_RELDIR}/bin)

# Writ/C++ as an installed library with a CMake package (ADR 0062 R8).
include(cmake/LogosWritPackage.cmake)

# Versioned PATH symlink bin/logosc-<SLOT> -> ../lib/logos/<SLOT>/bin/logosc.
# Staged as a real symlink + install(DIRECTORY) so it is TRACKED by BOTH CPack
# generators (install(CODE) symlinks are invisible to CPack RPM's %files).
# Clear the WHOLE staging dir (not just this slot's link): reconfiguring an
# existing build dir to a different slot would otherwise leave stale versioned
# symlinks here for install(DIRECTORY) to ship as dangling links.
file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/_pkglinks")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_pkglinks")
file(CREATE_LINK "../${LOGOS_TREE_RELDIR}/bin/logosc"
     "${CMAKE_BINARY_DIR}/_pkglinks/logosc-${LOGOS_VERSION_SLOT}" SYMBOLIC)
# logos-gdb-<SLOT> / logos-lldb-<SLOT> -> ../lib/logos/<SLOT>/bin/… (versioned PATH).
file(CREATE_LINK "../${LOGOS_TREE_RELDIR}/bin/logos-gdb"
     "${CMAKE_BINARY_DIR}/_pkglinks/logos-gdb-${LOGOS_VERSION_SLOT}" SYMBOLIC)
file(CREATE_LINK "../${LOGOS_TREE_RELDIR}/bin/logos-lldb"
     "${CMAKE_BINARY_DIR}/_pkglinks/logos-lldb-${LOGOS_VERSION_SLOT}" SYMBOLIC)
# lforge-<SLOT> -> ../lib/logos/<SLOT>/bin/lforge (versioned PATH entry).
file(CREATE_LINK "../${LOGOS_TREE_RELDIR}/bin/lforge"
     "${CMAKE_BINARY_DIR}/_pkglinks/lforge-${LOGOS_VERSION_SLOT}" SYMBOLIC)
install(DIRECTORY "${CMAKE_BINARY_DIR}/_pkglinks/" DESTINATION ${CMAKE_INSTALL_BINDIR})

# Unversioned bin/logosc -> logosc-<SLOT> (make install only; packages use
# alternatives via the post/postun scriptlets below).
if(LOGOS_INSTALL_UNVERSIONED_SYMLINK)
    install(CODE "
        set(_bindir \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\")
        execute_process(COMMAND \"${CMAKE_COMMAND}\" -E create_symlink
            \"logosc-${LOGOS_VERSION_SLOT}\" \"\${_bindir}/logosc\")
        execute_process(COMMAND \"${CMAKE_COMMAND}\" -E create_symlink
            \"logos-gdb-${LOGOS_VERSION_SLOT}\" \"\${_bindir}/logos-gdb\")
        execute_process(COMMAND \"${CMAKE_COMMAND}\" -E create_symlink
            \"logos-lldb-${LOGOS_VERSION_SLOT}\" \"\${_bindir}/logos-lldb\")
    ")
endif()

# ── ABI spec (versioning + ABI tracking) ─────────────────────────────────
# Regenerate the committed abi/logos.abi from the freshly-built stdlib. Its git
# history IS the ABI changelog; `abi-analyze` diffs two revisions to qualify
# changes as ABI-preserving vs ABI-breaking (the minor-bump gate). Not built by
# ALL — run `cmake --build <dir> --target logos-abi` after changing the surface.
add_custom_target(logos-abi
    COMMAND $<TARGET_FILE:logosc> --emit-abi -L ${LOGOS_BUILD_LIB_DIR}
            -o ${CMAKE_SOURCE_DIR}/abi/logos.abi
    DEPENDS logosc
            ${LOGOS_STDLIB_ARCHIVES}
    COMMENT "Regenerating abi/logos.abi (ABI spec)"
    VERBATIM)

# ── Packaging (.deb / .rpm via CPack) ────────────────────────────────────
#
# `cpack -G DEB` (Debian/Ubuntu) or `cpack -G RPM` (Fedora/RHEL), run from a
# build dir configured against the distro's stock LLVM. Installs logosc + the
# modular stdlib archives under /usr. Needs `dpkg-dev` resp. `rpm-build`.
# Per-slot package name so versions coexist on one system: apt installs
# `logosc-0.1-preview` and `logosc-0.2` side by side (each owns bin/logosc-<SLOT>
# + lib/logos/<SLOT>/; the unversioned bin/logosc is an alternatives link).
set(CPACK_PACKAGE_NAME    "logosc-${LOGOS_VERSION_SLOT}")
set(CPACK_PACKAGE_VERSION "${LOGOS_VERSION_FULL}")
set(CPACK_PACKAGE_VENDOR  "Victor Smirnov")
set(CPACK_PACKAGE_CONTACT "Victor Smirnov <aist11@gmail.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Logos compiler (logosc) and standard library")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_GENERATOR "DEB")

# ── DEB ──
# Depends are set explicitly rather than via dpkg-shlibdeps: Debian ships
# libMLIR.so only under the private /usr/lib/llvm-NN/lib (not a standard loader
# path), which shlibdeps cannot resolve. The libllvm/libmlir package names
# encode the LLVM major the build linked against — derived from the discovered
# toolchain (Ubuntu 24.04=20, 26.04=21), default 20 if unknown.
if(NOT LOGOS_LLVM_MAJOR)
    set(LOGOS_LLVM_MAJOR 20)
endif()
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Victor Smirnov <aist11@gmail.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION    "devel")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE
    "https://github.com/victor-smirnov/logos")
set(CPACK_DEBIAN_PACKAGE_DEPENDS
    "libllvm${LOGOS_LLVM_MAJOR}, libmlir-${LOGOS_LLVM_MAJOR}, libstdc++6, libc6, zlib1g, libzstd1, liburing2")
# A built Logos program is linked with `cc`/`ld` against the static stdlib
# archives, so the toolchain wants a C compiler present.
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "gcc | clang")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)  # logosc-0.1-preview_0.1.0-preview_amd64.deb

# update-alternatives: the unversioned /usr/bin/logosc selector. Priority orders
# slots so a newer one wins by default, and a released slot beats its -preview twin.
# Build the .deb with -DLOGOS_INSTALL_UNVERSIONED_SYMLINK=OFF so the symlink is
# NOT a packaged file (alternatives owns it) — that's what lets slots coexist.
math(EXPR LOGOS_ALT_PRIORITY
     "${PROJECT_VERSION_MAJOR} * 1000 + ${PROJECT_VERSION_MINOR} * 10 + 1")
if(LOGOS_VERSION_PRE)
    math(EXPR LOGOS_ALT_PRIORITY "${LOGOS_ALT_PRIORITY} - 1")  # -preview below released
endif()
configure_file(${CMAKE_SOURCE_DIR}/packaging/deb/postinst.in
               ${CMAKE_BINARY_DIR}/packaging/deb/postinst @ONLY)
configure_file(${CMAKE_SOURCE_DIR}/packaging/deb/prerm.in
               ${CMAKE_BINARY_DIR}/packaging/deb/prerm @ONLY)
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_BINARY_DIR}/packaging/deb/postinst;${CMAKE_BINARY_DIR}/packaging/deb/prerm")

# ── RPM ──
# Fedora keeps its libs on standard /usr/lib64, so rpm's automatic
# dependency generator (autoreqprov) resolves the shared-lib Requires
# correctly — no explicit list needed.
#
# RPM uses '-' as the NEVRA delimiter, so the .deb's slot name (logosc-0.1-preview)
# is invalid as an RPM Name/Version. Follow the Fedora compat-package convention
# (llvm17, gcc14): a hyphen-free concatenated name, and '~' for the pre-release
# tag in the version (RPM sorts X.Y.Z~preview before X.Y.Z). Per-slot name so RPMs
# coexist. The installed file names (bin/logosc-<SLOT>, lib/logos/<SLOT>/) are
# unchanged — only the package's own Name/Version differ.
string(REGEX REPLACE "[^a-zA-Z0-9]" "" LOGOS_VERSION_SLOT_RPM "${LOGOS_VERSION_SLOT}")
string(REPLACE "-" "~" LOGOS_VERSION_RPM "${LOGOS_VERSION_FULL}")
set(CPACK_RPM_PACKAGE_NAME    "logosc${LOGOS_VERSION_SLOT_RPM}")  # logosc01preview
set(CPACK_RPM_PACKAGE_VERSION "${LOGOS_VERSION_RPM}")             # 0.1.0~preview
set(CPACK_RPM_PACKAGE_LICENSE  "Apache-2.0 OR MIT")
set(CPACK_RPM_PACKAGE_GROUP    "Development/Languages")
set(CPACK_RPM_PACKAGE_URL      "https://github.com/victor-smirnov/logos")
set(CPACK_RPM_PACKAGE_SUMMARY  "Logos compiler (logosc) and standard library")
set(CPACK_RPM_PACKAGE_AUTOREQPROV ON)
set(CPACK_RPM_PACKAGE_SUGGESTS "gcc, liburing-devel")
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)   # logosc01preview-0.1.0~preview-1.x86_64.rpm
# update-alternatives equivalent for the unversioned /usr/bin/logosc selector.
# CPack RPM's auto-%files does not capture an install(CODE)-created symlink (unlike
# CPack DEB, which tars the whole staging tree), so — as with the .deb — the .rpm
# ships only logosc-<SLOT> (build with -DLOGOS_INSTALL_UNVERSIONED_SYMLINK=OFF) and
# Fedora's `alternatives` owns /usr/bin/logosc in post/postun scriptlets.
set(CPACK_RPM_PACKAGE_REQUIRES "alternatives")
configure_file(${CMAKE_SOURCE_DIR}/packaging/rpm/post.in
               ${CMAKE_BINARY_DIR}/packaging/rpm/post @ONLY)
configure_file(${CMAKE_SOURCE_DIR}/packaging/rpm/postun.in
               ${CMAKE_BINARY_DIR}/packaging/rpm/postun @ONLY)
set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE   "${CMAKE_BINARY_DIR}/packaging/rpm/post")
set(CPACK_RPM_POST_UNINSTALL_SCRIPT_FILE "${CMAKE_BINARY_DIR}/packaging/rpm/postun")
include(CPack)
