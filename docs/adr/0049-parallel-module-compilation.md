# ADR 0049: parallel compilation of a module

Status: ACCEPTED. User: «Компиляцию модулей нужно распараллеливать», then «Да, делай ADR, начинай с ThinLTO». R0 is this text. R1 (codegen units with ThinLTO) DONE. The language does not change. Run results stay the same, and only the object layout of an archive changes (R1). Open questions resolve as rustc does.

## Problem

`logosc --emit-module` runs on one thread from parse to the last object byte. The large-library benchmark (`docs/perf/largelib-build-cost.md`, `scripts/bench-largelib.sh`) and the fixes that followed it removed redundant work. They took mem from 1,002G Ir / 136 s to 585G Ir / ~85 s, and lang from 316G / 54 s to ~135G / ~22 s. What is left is work that has to be done, and it runs serially on a 32-thread machine.

mem at d21bb0f19, Ir by phase (from the benchmark tables, corrected by the later fixes):

| phase | Ir | parallel as in rustc |
|---|---|---|
| LLVM opt + codegen | ~245G (42%) | codegen units, optimised and emitted in parallel, with ThinLTO across them |
| metaprog dispatch | ~109G | partly: its borrow check and its LLVM |
| final borrow check | ~79G | per body: rustc's `mir_borrowck` is a query per body |
| mono | ~64G | collection is a worklist, so it stays serial (the Amdahl floor) |
| mlir_gen | ~25G | per function, but limited by the shared MLIRContext |
| archive finalisation | ~23G | none: remove the 7 re-reads instead (benchmark #7) |
| parse | ~4G | per file |

Codegen is already split into shards: `LOGOS_EMIT_SHARDS`, `emit_module.cpp`, with bodies assigned by hash in `mlir_gen` `set_shard`. The split is off by default for a measured reason. Each shard is optimised alone, so inlining across shard boundaries is lost. On the Deem `group by … aggregate avg` loop (measured) the run time went from 1.52 s unsharded to 2.26 s with 2 shards (+48%), 2.74 s with 4 (+80%) and 3.16 s with 32 (+107%). The same 32 shards took mem from 115.6 s to 49.9 s, and the whole stdlib from 170 s to 103 s. Nothing in the corpus sets the variable, so the sharded path has no gate.

rustc does not trade run time for build time here. A release build has 16 codegen units, and "thin local LTO" runs across them: each unit gets a summary, functions are imported between units by the summaries, and the units are then optimised and emitted in parallel. `#[inline]` items are also instantiated in every unit that uses them (ADR 0044 gave Logos the cross-module half of that).

## Decision

**D1. A module is compiled as N codegen units with ThinLTO across them, by default at -O1 and above, as rustc.**
- **Partition:** the existing body partition (hash of the link name) defines the units.
- **Prelink pipeline:** each unit is lowered to an LLVM module and runs LLVM's ThinLTO prelink pipeline, which produces its summary.
- **Import:** the combined index decides imports. Each unit imports the bodies it can inline from the other units, then runs the ThinLTO backend pipeline and codegen. The units run on a thread pool.
- **Output:** the archive holds one object per unit.
- **Defaults:** N = 16 (rustc's default); workers = half the hardware threads (the knee measured for the existing shards); `-C codegen-units=1` equivalent keeps one unit and skips LTO.
- **Amended (ADR 0051 Rn+1, User):**
  - At -O1+, N defaults to the number of physical cores.
  - `-C codegen-units=N` beats `LOGOS_EMIT_SHARDS`, which beats the default.
  - -O0 stays at one unit unless N is given.
- **Acceptance bound:** run time with ThinLTO must be within noise of one unit. That is the bound R1's acceptance checks, not an assumption.

**D2. The result does not depend on the schedule.** The bytes of an archive depend on the source, the options and N, never on the worker count or thread timing. W = 1 and W = N give identical archives. This covers:
- ThinLTO's renaming of promoted locals (`.llvm.<hash>`): it is keyed by a unit id that is a function of the unit index and the module identity, not of time or of a path;
- the import lists;
- the member order.

**D3. A library exports what it exports today.** ThinLTO must not internalize a public symbol of a module: every symbol in today's `.symx` stays defined and external. Only symbols that are local in today's object may be promoted or renamed. The exported symbol set (the armap and `.symx` names) is unchanged and nothing public is internalized. The only added names are hidden promoted locals, `<name>.llvm.<n>`, whose suffix is the stable SHA1(module id + "#" + unit index). `.pkgi` (less its `@abi` line), `.imp` and the abi members are byte-identical. The `.symx` and `.wr0` bytes move only with member offsets and placement pads (the `.symx` slots hold member offsets; the `.wr0` image pads depend on the member's offset), and `.dig` is a digest over the changed objects. The `.o` members change (count and content). Measured in R1.
- **Amended (ADR 0051 Rn+1):** N is now the machine's physical core count, so the `.o` and `.wr0` bytes of an archive depend on the machine. The metadata does not: `.pkgi`, `.imp`, `.symx`, the abi members and the `.dig` digest (ADR 0046 D4) are equal at 4 and 16 units. This was measured on std and mem-bt. A dependent therefore does not rebuild when only N moves (`logos_09_metadata_digest`). Byte-identity gates compare builds made on one machine, or pin N.

**D4. Then the front end, phase by phase, each step measured against its serial share.**
- (a) Pipelined builds, as cargo with `.rmeta`: a dependent layer starts sema once its dependency's metadata exists, without waiting for that dependency's codegen.
- (b) The borrow check per body on the pool.
- (c) Parse per file.

Mono and sema stay serial until a measurement says otherwise. Each step records the Amdahl ceiling it moves before it is funded.

## Steps

- **R0.** This text.
- **R1. Codegen units + ThinLTO for `--emit-module`.** DONE (565231cc8, cfa2e6867, d5f01221d). Run time measured at logosc 0.123.0-preview+thinlto-ge26774f6 against base aef76ae81; build time and identity at thinlto-gb0645a7e against base 93306e7cc (the same two commits, rebased).
  - **Build:** a hand-rolled loop as rustc's `back/lto.rs` (`emit_codegen_units`, compile_pipeline.cpp): per unit mlir_gen → ThinLTO prelink → in-memory bitcode with summary; combined index, prevailing copy = lowest unit, every external symbol a root and exported (nothing internalized), `ComputeCrossModuleImport`; per unit promote → import → retype → ThinLTO backend → object. Promotion suffixes come from SHA1(module id + "#" + unit index). Not `lto::LTO`: its suffix is the bitcode content hash, and its per-file symbol resolution and internalization are linker semantics the units of one module do not need.
  - **Found on the way:** IRMover maps a source named struct type onto any isomorphic destination type, so an imported body called through a type differing from the callee's only in struct names (370 call sites in one mem unit). LLVM treats such a call as indirect and never inlines it: Memoria point get cost +2.8..6.5% Ir. `retype_calls_to_callee` rewrites the call to the callee's type. Pinned by `logos_09_emit_shards` H (fixture `tests/logos/shardgate_iso`; control without the retype: 10–11 calls to each `mk<i>` left). Also: since ADR 0044 the old shard path failed on mem (an available_externally body partitioned like an own body); every unit now keeps such bodies (93306e7cc).
  - **Run time** (callgrind Ir, deterministic; binaries differ only in the stdlib archives; one object per program compiled once by the base): Deem `group by … aggregate avg`, 2000 runs over 1000 rows: unsharded 2,170.0M, 16 shards without LTO +17.5%, 16 units + ThinLTO +0.011%. deem_point_get on Memoria: per-call Ir equal to unsharded for both the deem query and the direct lookup (fixed cost −0.9M Ir); without LTO +200..220% total. deem_point_get on BTree, parity btree/fib/mandel: equal Ir. Wall time (7 interleaved reps, load 20–35, spread ±10–30%) shows the same order; the no-LTO control reproduces +32% on the aggregate loop. The other parity programs and `persistent_map_bench` no longer compile at HEAD (index type, removed packages) and were not run.
  - **Build time** (`scripts/bench-largelib.sh`, best of 2 interleaved runs, load 24–52, so wall is ±2×): wall s unsharded → units: lang 32.3 → 18.4, mem 159.6 → 72.6, lcm 38.1 → 19.3, std 10.8 → 9.1; user s: lang 29.6 → 49.0, mem 152.9 → 195.0, lcm 35.0 → 48.7, std 9.9 → 24.4. RSS mem 2.3 → 3.7 GB.
  - **Determinism:** W=1 vs W=16 archives byte-identical for lang, mem, lcm, std; two runs byte-identical (gate F).
  - **Identity (D3):** each layer rebuilt by the new compiler with the base build's own command (same `-o`, base archives as `--extern`): `.pkgi` (less `@abi`), `.imp`, `.abi-layout/-closure/-pub` byte-identical; `.wr0` identical once its placement pads are removed (the pads depend on the member's archive offset by design); armap name set identical, plus the promoted locals (lang 12, mem 2011, lcm 422, std 74, all hidden `.llvm.<n>`). `.symx` and `.dig` bytes differ by construction (member offsets, a digest over the objects).
  - **R2:** the measurement shows no import gap once calls are retyped, so R2 is not needed for the benches above.
  - **Gate:** the stdlib is built as units by default, so the corpus runs against it; `logos_09_emit_shards` checks units == 16, W=1 / W=16 identity, the symbol set and H. Since ADR 0051 Rn+1, the module's 16 units are pinned, the stdlib's are checked against the physical core count, and `logos_09_codegen_units` checks the default and the override order.
  - **Open after R1** (not done):
    - The rotted benches: fixed and guarded. The 12 `bench/parity` programs and `bench/deem_point_get` compile and run at HEAD, and `logos_09_bench_compiles` checks their output (parity against values recorded from the rustc twins). The causes were intended changes: `usize` indexing (da9488a41), `unused_must_use` as an error (ace6e5606), no raw-pointer autoderef (d6e321c68), and no unsized `str` local (9b4c7cd84). None was a compiler regression. The HTTP programs, `mpsc_stress` and `persistent_map_bench` have been broken by renamed or removed packages. They are left stale on purpose and listed in `bench/README.md`, which the gate checks.
    - The CPU price: user time rose (std 9.9 → 24.4 s, lang 29.6 → 49.0 s) while std's wall barely moved. Each unit repeats mlir_gen's per-module setup. Whether a small layer should get fewer units (as rustc scales units to module size) needs a measurement first.
  - **The step as specified:**
    - **Build:** in-process ThinLTO through LLVM's `lto::LTO` with the in-process thin backend, or a hand-rolled summary/import/backend loop as rustc's `back/lto.rs`. R1 picks one and says why. Inputs are in-memory bitcode, never temp files read back.
    - **Run-time acceptance:** every runtime bench in `bench/` and the Deem aggregate loop from the Problem section, unsharded vs N = 16 + ThinLTO, interleaved runs, within noise (state the noise), never the +48% class.
    - **Build-time acceptance:** mem, lang, lcm and std wall at the default workers against today's, from `scripts/bench-largelib.sh`.
    - **Determinism:** W = 1 vs W = 16 archives byte-identical; two runs byte-identical.
    - **Gate:** a stdlib built with the default units runs the corpus. Today's "nothing sets LOGOS_EMIT_SHARDS" hole closes because units become the default path.
    - **Remaining checks:** `.symx` unchanged (D3); `logos_09_emit_mlir_determinism` and the archive-integrity gates green.
    - **Per-file mode:** `--only-file` stays one object (its lforge contract).
- **R2.** `#[inline]` and small leaf functions instantiated in each unit that uses them (rustc's local copies), if R1's measurement shows ThinLTO import leaves a gap.
- **R3.** D4(a): metadata-first emission and pipelined layer builds. **Done ** (P5 c25396d1e, P1 841b29395, P2 9c4f0f6a6, P3/P4/P6 217879621).
  - **What a dependent reads** (measured): `.wr0`, `.pkgi`, `.imp`, `.symx`, `.abi-*` and the D4 digest, plus the objects in one place, the metaprogram dispatch JIT, which runs the dependency's code. So the metadata archive carries those members and a `-O0` object per unit (the JIT object, the analogue of cargo building proc macros before their dependents).
  - **P5:** the dispatch JIT opens only the archives the compile enumerated (`--extern`, ADR 0046) and the runtime's `liblstdlib*`, never every `liblogos-*.a` in the lib dir. Gate `logos_09_jit_population`. Control: the old binary opens a stale `liblogos-zz.a`.
  - **P1:** `.symx` (LSYMX2) lists the exported symbols as lowered, before LLVM (rustc's `exported_symbols`). It used to be a hash of the armap. emit_module refuses an archive whose objects disagree with it. Gate `logos_09_symbol_index`.
  - **P2:** the D4 digest covers the metadata (`.wr0` without its placement pads, `.pkgi`, `.imp`, `.symx`), not the objects, like a crate's SVH (amendment in ADR 0046 D4). Gate `logos_09_metadata_digest`. Control: before P2, the same module at 16 and at 4 units had two digests.
  - **Archives:** P1 and P2 change only the `.symx` member and the digest values. Every object and every other member is byte-identical to 33fb94931 (compared modulo the `@abi` stamp).
  - **P3:** `--pipeline <meta>`. emit_codegen_units is split at the LLVM module: `lower_codegen_units` (mlir_gen, the exported symbols, the `-O0` JIT objects) and `finish_codegen_units` (ThinLTO, backends). The metadata archive is written between the two.
  - **P4:** option (iv), fork plus waiter:
    - the compile edge locks `<archive>.lock`, writes the metadata archive, forks and exits;
    - the child, in its own session and logging to `<archive>.log`, finishes the archive and records `<archive>.status`;
    - `--wait-archive` takes the lock shared, replays the log and checks the status;
    - on SIGINT, SIGTERM or SIGHUP it kills the child and removes the metadata archive, and a failed child removes it too, so the next build reruns the compile;
    - if threads are alive at the fork, the compile finishes in-process instead.
  - **P6:** each stdlib layer has two ninja edges, a compile edge that outputs `stdlib-meta/liblogos-<L>.a` against its dependencies' metadata archives, and a wait edge that outputs the archive.
  - **Identity:** `logos_09_pipeline` checks three things:
    - each layer rebuilt unpipelined against the final archives is byte-identical;
    - each metadata archive agrees with its final archive (members, unpadded `.wr0`, digest);
    - 31 stdlib-only fixture modules built against the metadata archives, so their metaprograms run on the `-O0` JIT objects, are byte-identical to the same modules built against the final archives.
  - **Signals:** `logos_09_pipeline_signals` checks `ninja -j1`, Ctrl-C (child gone within 1 s, metadata archive removed, rebuild identical) and an orphaned child (it finishes; the next build runs only the wait edge). Control: with the waiter's kill disabled, the child survives Ctrl-C.
  - **Build time:** a clean build of the 4 layers through ninja, 5 interleaved runs against 9c4f0f6a6 (load 12–22, deem session running), reaping the detached children for CPU:
    - wall: median 105.7 → 88.7 s (−16%), min 99.1 → 64.1 s; the new build was faster in each pair (−9% to −37%);
    - user: median 299.9 → 337.4 s (+12%); sys: about 26 → 34 s;
    - median compile-edge time (the metadata archive) against the base layer's whole edge: lang 12.2 vs 16.9 s, mem 51.2 vs 65.5, lcm 21.9 vs 22.8, std 5.9 vs 7.2; the codegen left after the fork: mem 19.4 s;
    - Phase 1 predicted −21% with the JIT object.
  - **Extra CPU:** the `-O0` JIT objects (a module clone per unit, codegen at `-O0`).
  - **Diff:** src plus `tests/logos/CMakeLists.txt`, +464 / −186 (net +278, against a budget of +330); gates +456.
- **R4.** D4(b): the borrow check on the pool. **Done ** (dd467cac6, gate 8e25f0f7e). Measured at logosc 0.123.0-preview+bcpool-gdd467cac against base c56a42baa.
  - **Price (before the code):** at c56a42baa, unloaded, each layer unpipelined with `--stats`. The check is three calls (the metaprog dispatch round, the pre-mono templates, the post-mono instances). In each call a serial prefix builds the type sets, the callee index and the flow summaries, and then the bodies are checked one by one.
    - mem: 7.2 s of 43.6 s (prefix 1.3 s, bodies 5.9 s); lang 2.2 of 10.9 (bodies 1.9); lcm 2.0 of 14.9 (bodies 1.5); std 0.5 of 4.6.
    - **Where it sits:** the check runs before the metadata archive is written, so it is on the compile edge, which is the critical path to the dependents. mem's compile edge is 36.5 s (`--pipeline`), and lcm is a leaf, so all of lcm is on the path.
    - **Ceiling:** the bodies only. With 16 workers the floor is the largest body: mem's `emit_circuit_m`, ~0.8 s in Datalog alone. Ceiling for mem's edge: −4.4..−5.6 s of 36.5 (12–15%). For the lang → mem → lcm critical path: ~−7 s of ~60 s. That is above the 5% bar.
  - **Build:** `borrow_check` checks the bodies with `on_pool` on `emit_workers()` threads. That is the codegen units' knob: half the hardware threads, or `LOGOS_EMIT_WORKERS`. The verdicts are collected per body and reported in body order, which also covers the ICE for a body BIR cannot lower. Program compiles stay serial (`set_borrow_check_workers`, default 1), because the corpus runs 32 compiles at once. A per-body probe (`LOGOS_BC_SLOW`, `LOGOS_BIR_DUMP`, `LOGOS_DL_DUMP`) forces one thread. The metaprog-reach rules are untouched.
  - **Shared state** (read, then found with TSan on lang, mem, lcm, std at W=8):
    - the Datalog symbol table was one global interner. Each thread now interns into its own copy of the rules' table, cut back to the rules' strings before each function, so a symbol's id depends only on the body.
    - `archive_type_import`'s stub → target memo (sema.cpp) was a global map that two bodies wrote at once (TSan). It is now per thread: the memo is a pure function of the stub, and the registry is never cleared.
    - the type-module and lang-item scopes are thread_local and are installed per body;
    - the type pool, the LIR views, `TypeSets`, the callee index and the flow summaries are only read; MLIRContext is not touched.
    - After the two fixes, TSan reports nothing in the check.
  - **Identity:**
    - W=1 vs W=16 archives are byte-identical for lang, mem, lcm and std;
    - five W=16 runs of each layer are byte-identical;
    - against the base compiler every member is byte-identical except `.pkgi` (its `@abi` stamp) and `.dig`;
    - gate `logos_09_bc_pool`: a generated 240-function module (~1,200 bodies with the stdlib instances), clean, with 5 errors in concrete bodies and with 3 in generic ones; W=1 against three W=16 runs, archive and diagnostics byte-identical, errors in body order. Control: with the verdicts appended in completion order, the 5-error variant differed at W=16.
  - **Build time** (5 interleaved runs, base/new, same `--extern` inputs, load 3–5): wall median, s: lang 10.9 → 9.2 (−16%), mem 42.7 → 38.3 (−10%), lcm 14.9 → 13.5 (−9%), std 4.6 → 4.3 (−7%); the new build was faster in every pair. Borrow check, s: lang 2.1 → 0.5, mem 7.2 → 2.8, lcm 2.1 → 0.7, std 0.5 → 0.3. User s: lang 28.1 → 31.0, mem 110.6 → 115.6, lcm 41.9 → 42.0, std 12.7 → 12.5. maxRSS is unchanged (mem 3.77 → 3.65 GB).
  - **Left:** mem's 2.8 s is the serial prefix (~1.3 s over the three calls) plus the `emit_circuit_m` tail.
  - **The R1 race, found with TSan on the way and fixed (28cd33c91):**
    - Each codegen unit's mlir_gen bumped `layout::end_gen_round()`, a plain global, from the unit pool. TSan reported it on every layer.
    - Under `LOGOS_VERIFY_LAYOUT` the units also pushed into one ledger vector. There W=16 aborted with "double free or corruption".
    - A gen round is one program snapshot (#61). The N units lower one snapshot, so they are one round. mlir_gen leaves the bump to `lower_codegen_units`, which bumps once after the pool.
    - Each unit records into its own `layout::UnitRecords`. Its verifier reads the ledger as it was before the pool plus its own buffer, never another unit's, and its report waits in the buffer.
    - After the pool, the buffers join the ledger and the reports print in unit order.
    - Archives are byte-identical to 9afb5df03's (the same `--extern` inputs, all 4 layers; only `@abi` and `.dig` differ), and W=1 ≡ W=16.
    - The verifier's stderr at W=1 is byte-identical to the old compiler's.
    - Gate: `logos_09_emit_shards` I runs `LOGOS_VERIFY_LAYOUT` at W=1 and twice at W=16. It expects 16 unit reports, with the report and the archive identical across the runs. Control: the old compiler fails it.
  - **TSan recipe** (not a gate: a TSan logosc is a separate ~10 min build). After both fixes it is clean over the whole emit-module path (borrow check, mlir_gen, codegen units, ThinLTO) on lang, mem, lcm and std, with and without `LOGOS_VERIFY_LAYOUT=1`:
    - `cmake -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_FLAGS=-fsanitize=thread -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread`;
    - before `cmake --build build-tsan --target logosc`, drop `[[gnu::target_clones(...)]]` from `chunk_sum` (module_loader.cpp) in the scratch copy. Its ifunc resolver runs before the TSan runtime is up and segfaults; clang does not allow `disable_sanitizer_instrumentation` together with `target_clones`;
    - symlink `build/lib/logos/liblstdlib*.a` into `build-tsan/lib/logos/`, or the dispatch JIT misses the runtime symbols;
    - run each layer's `ninja -t commands` line with `build-tsan/bin/logosc`, `LOGOS_EMIT_WORKERS=8` and `TSAN_OPTIONS="halt_on_error=0 suppressions=<f> log_path=<dir>/x"`. The suppression file holds one line, `race:getAttrNameToKindMapping`: MLIR copies a function-local static whose init guard is in uninstrumented LLVM. TSan exits 66 on any report.
  - **Diff:** src +86 / −32 (net +54, against a budget of net +100 declared before the code); gate +120, registry +4, census pin +4.
- **R5.** D4(c): parallel parse. **Dropped ** (User: «внутренности самой компиляции распараллеливать не надо»). Parallelism stays between modules (ADR 0051) and in the codegen units (R1).
- **Rn.** A gate on the serial fraction. A wall-time number is not deterministic, so the gate checks structure instead:
  - units == N in each archive;
  - every unit's object is non-empty;
  - W = 1 / W = N identity.

## Not in scope

- Parallel compilation of programs: they are `-O0` by default and small. Revisit after R1.
- Parallel parse, mono or sema: the compile of one module stays serial up to its codegen units (User).
- Distributed or cached builds.
