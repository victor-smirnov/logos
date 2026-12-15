# ADR 0063. Logos and Memoria/C++: one build, Writ/C++ shared

Status: ACCEPTED (User: «Принимаю ADR 0063, порядок C2, C3, C4»). Proposed (main). Direction set by User: after the Writ/C++ port (ADR 0062), a co-design stage. Memoria's build finds the Logos build and takes Writ/C++ from it.: «переходи к совместному дизайну Logos и Memoria»; «Всё переводим на C++23».

## Problem

ADR 0062 ended with Memoria/C++ (branch `writ`, memoria_p1) on Writ/C++:
- Hermes is deleted (R11h);
- MBT renders with Trama (R10c);
- every parser comes from peg_gen_cpp (R12).

How the two projects meet was decided row by row as the port needed it, and never as a whole. Census (Memoria `writ` 55ad4adb0, Logos 65f3c289b):

- **What Memoria takes from Logos:**
  - `Logos::writ` (liblogos-writ.so, soname `0.<minor>`) and `Logos::peg_gen_cpp`, both through `find_package(LogosWrit CONFIG REQUIRED)`.
  - Link sites: Core, RuntimeApi, Stores and DSLEngine link it PUBLIC; mbt links it PRIVATE.
  - Sources: 19 files use `logos::writ`, and 13 include `logos/writ/*`.
  - Generated parsers: `core/grammars/uid.peg`, `runtimes/reactor/grammars/ip_address.peg`.
- **Discovery is by hand.** Every configure needs `-DLogosWrit_DIR=<logos-build>` (a build tree) or `CMAKE_PREFIX_PATH=<prefix>/lib/logos/<slot>` (an install). The top-level configure passes `LogosWrit_DIR` and `CMAKE_PREFIX_PATH` on to the mbt child configure. Neither path names a version: a Logos of another minor (another ABI) is accepted, and the result is undefined.
- **Both consumption paths work.** A fresh Memoria build links and runs against the build tree (the usual path) and against an installed `writ` component (tested: 257 targets, unit tests green, `liblogos-writ.so.0.164` resolved from the install).
- **C++ standard:**
  - Before Memoria declared C++17 (Core, the API libraries) and C++20 (the rest).
  - `Logos::writ` declared `cxx_std_23` on its interface. So everything linking it publicly already compiled at 23 (146 of 225 translation units).
  - Core reached Writ/C++ through C++23 object libraries (CoreWritDecl, ReactorWritIp).
  - C1 below makes it one standard.
- **Nothing on the Logos side builds Memoria.** abi-check guards the Writ/C++ ABI. But a change in the package, in peg_gen_cpp or in Writ/C++ semantics reaches Memoria unchecked until someone builds it by hand. R12 changed the package and the generator; both were seen only because R12 built Memoria.
- **Exceptions.** Writ/C++ is exception-free (`logos::expected`, `std::optional`). Memoria/C++ throws: 597 `throw` / `do_throw` sites. `core/tools/writ_bridge.hpp` turns a Writ error into a Memoria exception at the boundary. User: Memoria/C++ is to become exception-free too.

## Decision

C1. **One C++ standard, C++23, for all of Memoria** (User). Writ/C++'s standard. Object libraries that exist only to bridge standards go.

C2. **Memoria finds Logos by itself, at a pinned minor.** `find_package(LogosWrit <major>.<minor> CONFIG REQUIRED)`; the package's version file is `SameMinorVersion`. If neither `LogosWrit_DIR` nor a prefix is given, Memoria asks `logosc --print-prefix` (logosc on `PATH`, or `LOGOSC`). That prefix is a build tree, holding `LogosWritConfig.cmake`, or an install slot tree (`lib/cmake/LogosWrit`). The mbt child configure gets what the parent found.

C3. **Logos checks its consumer.** An lt test builds Memoria's `writ` worktree against the Logos build under test and runs `memoria_unit_tests`. It runs in the merge tier and in the commit tier of any change to `include/logos/writ`, `src/writ`, `tools/peg_gen_cpp` or `cmake/LogosWrit*`. Without a Memoria checkout it reports "not run" by name; it never passes silently.

C4. **Memoria becomes exception-free, from the Writ boundary inward.** New Memoria code is written exception-free. Existing throw sites convert by subsystem, each a row with its census. The first row is the boundary: Writ errors stay `expected` through the callers that `writ_bridge.hpp` serves today.

## Rows

| Row | Content | Acceptance | Status |
|---|---|---|---|
| C1 | All of Memoria at C++23 (Memoria `writ` 55ad4adb0): one `MEMORIA_CXX_STANDARD` 23 replaces API 17 / internal 20, required; mbt parses at 23 (its default was `-std=c++17`); CoreWritDecl and ReactorWritIp fold into Core and ReactorLib (Core links `Logos::writ` PUBLIC). The parser generators get their own targets (CoreWritGen, ReactorWritGen): Core and ReactorLib are created at the top level, and a custom command drives only targets of its own directory. An incremental build hid it; a fresh build failed. No source needed a change. Size: +56/−66 in 30 files. | 225 translation units at gnu++23 (mbt child 47); generated container sources equal the floor's; unit tests 5658 assertions, tests-rr 228/228, hrpc asio/reactor 20/20, fresh build green | done |
| C2 | Discovery and version pin (C2). Memoria: `cmake/LogosWrit.cmake`, included by the top level and by mbt, holds the pinned version (0.164) and the lookup. The order: `LogosWrit_DIR`, then `CMAKE_PREFIX_PATH`, then the prefix of `logosc --print-prefix` (`LOGOSC`, or logosc on `PATH`). A build-tree prefix holds `LogosWritConfig.cmake`; an install slot tree holds `lib/cmake/LogosWrit`. Failing all three, the error names the three ways. Logos: none. Budget: Memoria 40–80 lines. Done (Memoria `writ` 790932977): +59/−5. Also fixed on the way: mbt `SET` `CMAKE_PREFIX_PATH` to a fixed clang path, dropping the parent's; it appends now. | a fresh Memoria configure with no Logos `-D` finds the build tree through `LOGOSC`; with a fake `LogosWritConfigVersion.cmake` of another minor the configure refuses with the versions named; the install-prefix build still links and runs | done; LOGOSC alone: 257 targets, unit tests green; no hint: the three ways named; fake 0.165 refused (control: pin removed → taken, fails later); install prefix found |
| C3 | Consumer gate (C3): `memoria_consumer` in `tests/lt_registry.py`; the Memoria checkout and build directory come from `LOGOS_MEMORIA_SRC` / `LOGOS_MEMORIA_BUILD` (default `~/cxx/memoria-writ`, `~/cxx/mbuild-writ`); an incremental build. Done (Logos, this commit): `tests/logos/memoria_consumer_gate.sh`, lt `memoria_consumer` (`writ;memoria;tier_full`, `processors=16` = its `ninja -j`, rc 77 = skipped). The build is `<logos-build>/memoria_consumer` and the `LOGOS_MEMORIA_VCPKG*` inputs default to this machine; only the `memoria_unit_tests` target is built. First run 124 s (a full build), then 0 s when nothing changed. The commit set selects it (`memoria_`). A Logos minor bump makes it red until Memoria's pin (C2) follows: the coupling is deliberate. | the gate is red on a Logos change that breaks Memoria (control: a renamed `Logos::peg_gen_cpp`), green on HEAD, and "not run" without a checkout | done; control: a renamed `Logos::peg_gen_cpp` in the build-tree config → red (CMake error in CoreWrit.cmake), restored → green 23 s; `LOGOS_MEMORIA_SRC=/nonexistent` → skipped |
| C4 | Exception-free Memoria (C4). C4a: census of the 597 throw sites by subsystem and by kind (programming error → assert; recoverable → `expected`); the row order is decided from it | the census table in this ADR, re-runnable by a script | C4a done (Memoria `writ` 2891c4598): table below; the rest DEFERRED (User: «C4 пока что оставим на будущее»); U1/U2 stay open for then |

## C4 census (Memoria `writ` 2891c4598, `scripts/throw_census.py --md`)

The census counts lines, by subsystem. Comments and strings are stripped, and the macro definition files are left out.

**Columns:**
- `raises` = generic + throw + assert + unwrap;
- `generic` = `MEMORIA_MAKE_GENERIC_ERROR(...).do_throw()`;
- `throw` = a `throw` expression or `MMA_THROW`;
- `assert` = `MEMORIA_ASSERT*`, which throws or terminates;
- `unwrap` = `get_or_throw` / `throw_if_error`;
- `result` = Memoria's own `Result<`, an earlier move off exceptions that was left unfinished.

**Totals:** 846 raising lines. 175 of them are in tests, tests-core and examples (test assertions, mostly `MMA_THROW(TestException())`), so 671 are in the product.

| subsystem | raises | generic | throw | assert | unwrap | catch | result |
|---|---|---|---|---|---|---|---|
| containers/packed | 93 | 45 | 2 | 46 | 0 | 0 | 67 |
| stores/swmr | 88 | 84 | 4 | 0 | 0 | 4 | 5 |
| containers/bt | 60 | 42 | 5 | 13 | 0 | 0 | 0 |
| stores/memory_cow | 55 | 55 | 0 | 0 | 0 | 2 | 1 |
| mbt | 46 | 41 | 5 | 0 | 0 | 1 | 0 |
| stores/lmdb | 41 | 40 | 0 | 0 | 1 | 0 | 1 |
| stores/oltp | 37 | 36 | 1 | 0 | 0 | 1 | 4 |
| tests | 105 | 12 | 80 | 3 | 10 | 47 | 0 |
| core/tools | 19 | 11 | 4 | 4 | 0 | 0 | 0 |
| runtimes | 11 | 10 | 1 | 0 | 0 | 9 | 0 |
| stores | 10 | 10 | 0 | 0 | 0 | 0 | 2 |
| containers-api/allocation_map | 9 | 9 | 0 | 0 | 0 | 0 | 0 |
| core/lib | 21 | 8 | 13 | 0 | 0 | 8 | 0 |
| containers-api/common | 13 | 7 | 6 | 0 | 0 | 0 | 12 |
| core/ssrle | 5 | 5 | 0 | 0 | 0 | 0 | 0 |
| containers/allocation_map | 4 | 1 | 0 | 2 | 1 | 0 | 1 |
| containers/multimap | 4 | 4 | 0 | 0 | 0 | 0 | 0 |
| containers/seq_dense | 5 | 0 | 1 | 3 | 1 | 0 | 0 |
| containers/bt_fl | 4 | 4 | 0 | 0 | 0 | 0 | 0 |
| containers/map | 3 | 3 | 0 | 0 | 0 | 0 | 0 |
| containers/container | 20 | 3 | 17 | 0 | 0 | 0 | 0 |
| containers/bt_ss | 3 | 3 | 0 | 0 | 0 | 0 | 0 |
| examples | 3 | 3 | 0 | 0 | 0 | 3 | 0 |
| runtimes/reactor | 76 | 3 | 73 | 0 | 0 | 17 | 0 |
| stores-api/store | 3 | 3 | 0 | 0 | 0 | 0 | 0 |
| tests-core | 67 | 3 | 64 | 0 | 0 | 32 | 0 |
| containers/set | 2 | 2 | 0 | 0 | 0 | 0 | 0 |
| core/memory | 2 | 2 | 0 | 0 | 0 | 0 | 6 |
| runtimes/asio | 5 | 2 | 3 | 0 | 0 | 1 | 0 |
| containers-api/collection | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| containers-api/container | 3 | 1 | 2 | 0 | 0 | 2 | 0 |
| containers/collection | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| containers/sequence | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| core/datatypes | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| core/types | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| core/writ | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| core/bytes | 1 | 0 | 1 | 0 | 0 | 0 | 0 |
| core/exceptions | 1 | 0 | 1 | 0 | 0 | 0 | 0 |
| core/flat_map | 3 | 0 | 3 | 0 | 0 | 1 | 0 |
| core/graph | 15 | 0 | 15 | 0 | 0 | 0 | 0 |
| core/regexp | 1 | 0 | 1 | 0 | 0 | 0 | 0 |
| core/strings | 2 | 0 | 2 | 0 | 0 | 0 | 0 |
| datascope | 0 | 0 | 0 | 0 | 0 | 5 | 0 |
| runtimes/seastar | 0 | 0 | 0 | 0 | 0 | 2 | 0 |
| TOTAL | 846 | 458 | 304 | 71 | 13 | 135 | 99 |

## Open questions

U1. **Memoria's error type.** It decides the conversion of every row after C4a. Options:
- (a) `logos::expected<T, memoria::Error>`. It is Writ/C++'s own type, a thin layer over `std::expected`, and Writ errors meet it without a bridge. `LOGOS_TRY` propagates errors, and Memoria's `Result<>` (99 lines) is replaced.
- (b) Finish Memoria's own `Result<T>`, which is half done.
- (c) Plain `std::expected<T, memoria::Error>`.

Recommended: (a). It is the Rust form `Result<T, E>`; the error type and the propagation macro are shared with Writ; and Memoria ends with one result type instead of three (exceptions, `Result<>`, `logos::expected` at the Writ boundary).

U2. **Row order after C4a.** Recommended: bottom up by layer. core, then containers (packed, bt, ...), then stores (swmr, memory_cow, lmdb, oltp), then runtimes (reactor, asio, hrpc), then mbt. Each layer becomes exception-free before the layer above it converts, so no layer catches what a lower layer still throws. Test assertions (`tests`, `tests-core`) go last; they may stay a test framework's own mechanism.

