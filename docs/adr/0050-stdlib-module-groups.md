# ADR 0050: the stdlib layers as groups of modules

Status: ACCEPTED (R0 reviewed by main; D5 changed to sibling roots). User: «Мы можем декомпозицию модуля на сабмодули сделать явной. Нужды в автоматизации этого процесса нет никакой. Ну, придется немного подвигать файлы по каталогам. Однократная задача.», then «Просто у нас получается теперь группа модулей lang, mem, lcm и std» and «да, поддерживаю зависимость от группы». R0 is this text. The language does not change; no package is renamed. Open questions resolve as rustc/cargo does.

## Problem

ADR 0049 made one module's codegen parallel (R1) and pipelined the layers (R3), but sema, mono and the metaprog dispatch of a module are still one thread, and the layers form a chain: lang → mem → lcm → std. mem is 94,221 lines in 132 files; its compile edge (the metadata archive) is the critical path for everything above it (R3: mem 51.2 s of the ~89 s clean wall). std needs about 7.6K of those lines.

The file-level dependency graph of mem (every `logos.<pkg>` reference outside comments and strings, package granularity, measured at 9afb5df03) has no cycles. The directory-level cycles come from four files:
- `collections/hashmap` and `collections/btree` use `wql/source` (82 lines);
- `compiler/metaprog` uses `wql/writ_graph` (760);
- `wql` uses `bt` only through `wql/dml` → `bt/resolution` (127 lines, no imports of its own);
- `bt/device` is used by std.

No package spans two layers or would span two members below.

## Decision

**D1. A stdlib layer is a group of modules.** lang, mem, lcm and std are groups. Each member is an ordinary module: its own manifest, its own archive, its own compile and wait edges. A group of one member is that module (lang, std).

| group | member | contents | lines |
|---|---|---|---|
| lang | `logos-lang` | unchanged | 23,345 |
| mem | `logos-mem-core` | collections, string, fmt, boxed, manually_drop, uninit, sync, any, algebra, stream, encoding, writ, model, prelude, compiler (tokens, metaprog `ast_only`), and the four cut files | 16,233 |
| mem | `logos-mem-bt` | bt, pkd, version | 25,559 |
| mem | `logos-mem-wql` | wql, deem | 52,429 |
| lcm | `logos-lcm-rt` | io, fiber, sync | 1,264 |
| lcm | `logos-lcm-canon` | canon, wql (deem_bind) | 13,396 |
| std | `logos-std` | unchanged | 8,609 |

Member edges (from the graph above): mem-bt → mem-core; mem-wql → mem-core; lcm-canon → mem-core, mem-bt, mem-wql; std → mem-core, lcm-rt. Each also → lang. So mem-bt ∥ mem-wql, and lcm-rt ∥ all of mem but mem-core.

**D2. Declaration.**
- A member's manifest says `group <g>` with g ∈ {lang, mem, lcm, std} in place of `tier <g>`; `group g` implies `tier g` (prelude, implicit dependencies). A module without `group` (any user module) is not a member and keeps `tier`.
- A group of several members has a group file, `stdlib/<g>/logos.group`, written by hand: `group logos-<g>` and one `member <name>` line per member. The build installs it next to the archives as `logos-<g>.group`.
- A member has no implicit dependencies: it lists them, a member (`depends logos-mem-core`) or a whole group (`depends logos-mem`), as std's Cargo.toml lists core and alloc. Implicit tier dependencies stay a user-module convenience, like a crate's implicit std. Otherwise std would depend on all of mem and lcm, and wait for mem-wql and lcm-canon.

**D3. A dependency on a group is a dependency on all its members** (User: «да, поддерживаю зависимость от группы»).
- `depends logos-mem`, `tier_libraries()` and a program's implicit std dependency name groups. A name resolves as a crate does (ADR 0046 R5): its `--extern name=<path>`, else `lib<name>.a` in the `-L` dirs; a name that is a group (`--extern logos-mem=<path>.group`, else `logos-mem.group` in the `-L` dirs) expands to its members, each resolved the same way (its `--extern`, else `lib<member>.a` in the group file's directory). Nothing is scanned: the members are enumerated by the group file.
- No facade module re-exports anything: packages are not crate-scoped, so `use logos.mem.bt.map` needs only that the archive holding it is a dependency. User sources do not change.
- cargo has no layered groups; the nearest is a workspace with its member list. The difference is D4.

**D4. Layering is a check.** A member's archive records its group in `.pkgi` (`@group <g>`). When a member of g is compiled, every archive in its dependency closure must carry a group ≤ g (lang < mem < lcm < std); an unstamped archive below a member is an error too. A user module is unconstrained. Same-group cycles cannot be declared: a dependency is an archive that exists before the compile.

**D5. The tree.** Each member's root is its own directory, a sibling of the other members' roots (reviewed: a directory holds one module, so a reader of the tree sees which files are core):
- `stdlib/mem/logos.group`; `stdlib/mem/core/` (every mem directory but bt, pkd, version, wql, deem, moved as is); `stdlib/mem/bt/` (bt in place; pkd, version moved in); `stdlib/mem/wql/` (wql in place; deem moved in).
- The cut files go where their package path says: `core/wql/source.logos`, `core/wql/writ_graph.logos`, `core/bt/device.logos`, `core/bt/resolution.logos`.
- `stdlib/lcm/logos.group`; `stdlib/lcm/rt/` (io, fiber, sync); `stdlib/lcm/canon/` (canon in place; `lcm/wql/deem_bind.logos` moved to `canon/wql/`).
- The guard against a member compiling another member's sources: the roots of a group's members must not nest, and the build refuses a group whose roots do.
- Every path reference to a moved file (gates, ledgers, docs) is rewritten by a script, and a grep shows no old path is left. Ledgers follow their hand-edit rules.
- An impl that the orphan/coherence rules refuse after the split moves next to its type or trait, as in Rust; no rule is relaxed.

**D6. ABI.** Exported symbols are prefixed with the owning module's id (`logos_mem..`). The members get their own ids, because the promoted-local suffix (ADR 0049 D2) and duplicate generic instances in sibling archives would otherwise collide at link. So every mem and lcm symbol is renamed (3,695 + 33 rows of `abi/logos.abi`): a break, with a minor version bump in the same commit.

**D7. Link lines name the members**, dependents before dependencies (lforge, `LOGOS_STDLIB_ARCHIVES`, the tool CMake files, `bench-largelib.sh`, `abi-check.sh`).

**D8. Sibling instances: one definition at link, upstream reuse as share-generics.** Two members that do not depend on each other (mem-bt, mem-wql) can each need the same instance of an upstream generic (`Vec<i64>::push`).
- The instance is named after the generic's owner, not after the instantiating module, so both archives define one name. Before R1 both defined it strongly: ld refused, and so did the lcm metaprog JIT ("Unexpected definitions").
- The four layers avoided this only because they formed a chain. mlir_gen skips a body whose link name a dependency archive exports (`is_binary_skip` over `prog.binary_symbols`, the `.symx` of the closure), so lcm declared mem's instance and did not emit one. That is rustc share-generics: reuse of an upstream instance. Siblings do not see each other, so no reuse reaches them.
- rustc 1.98.1, measured with four crates: `up` defines `keep<T>`, b and c each call `keep::<i64>`, d depends on b, and the binary links d and c.
  - d reuses b's instance: it emits no copy and references b's (`U`), at -O0 and -O3, under v0 and legacy mangling.
  - The rustc source for this:
    - `Options::share_generics()` defaults to `self.optimize.objective() != OptimizationObjective::Speed`.
    - rustc_monomorphize partitioning `mono_item_visibility` keeps an upstream monomorphization exported when it shares generics or the generic is `#[inline(never)]`. Otherwise it is `Visibility::Hidden`, and `internalize_symbols` sets `Linkage::Internal`.
  - b and c each define the instance under a different name. rustc_symbol_mangling `compute_symbol_name` hashes in the instantiating crate when `is_generic(instance) || is_globally_shared_function`: "This avoids symbol conflicts in case the same instances is emitted in two crates of the same project". The names are `_RINv…2up4keepxE…_1b` and `…_1c` under v0, and `_ZN2up4keep17h<hash>E` with two hashes under legacy. At -O0 the binary holds both copies.
- Logos gives mono instances (an LIR function with an `ORIGIN`) `weak_odr` linkage. That is the linkage of a C++ explicit instantiation definition, which is kept even when unused locally, because a dependent's `.symx` lookup may rely on it. `linkonce_odr` would not be kept. rustc keeps the two copies apart by name; Logos keeps one name, and ld keeps one copy. What is observable:
  - One definition at link where rustc links two. Neither language guarantees fn-pointer identity.
  - Symbol names are unchanged. `.symx` is the list of names fixed at lowering, not a linkage view, and `abi/logos.abi` regenerated at R1 is byte-identical.
  - weak_odr is not interposable, so LLVM still inlines it.
  - Run time, callgrind against 9afb5df03 (two build dirs, so ±0.5%):

    | benchmark | 9afb5df03 | R1 |
    |---|---|---|
    | agg_avg | 2,170,252,694 Ir | 2,170,282,708 Ir (+0.001%) |
    | deem_point_get, btree (instr/call) | 532 / 352 | 532 / 352 |
    | deem_point_get, memoria (instr/call) | 1516 / 794 | 1516 / 794 |

  - rustc's naming would rename every instance symbol, an ABI break, and still link both copies, for no gain.
- Build time: siblings still duplicate codegen, but little.
  - Measured on the parked R2 split: mem-bt and mem-wql both define 51 instances, 2,743 bytes of code, 0.6% of mem-bt's 458 KB.
  - mem-core and mem-bt share none: upstream reuse holds.
  - Reuse between siblings would need either an archive below both that holds the instances, or an order between the siblings. The order would serialize them, which is what the split exists to avoid. rustc does neither, so this is not a step.

**D9. An upstream generic instance is inlinable at -O1+, as rustc instantiates it locally at the Speed objective.**
- rustc: `Options::share_generics()` returns `unstable_opts.share_generics` when that is set, and otherwise `self.optimize.objective() != OptimizationObjective::Speed`.
  - Below Speed (-O0), a crate reuses an instance an upstream crate exports.
  - At Speed (-O1..-O3), rustc_monomorphize's `mono_item_visibility` keeps the crate's own copy of an upstream generic instance `Visibility::Hidden`, and `internalize_symbols` makes it `Linkage::Internal`, so LLVM can inline it.
- Logos before D9: mlir_gen's `is_binary_skip` declared any function whose link name a dependency's `.symx` exports. That is share-generics at every opt level, so no chain edge could inline an upstream generic instance: user→std, std→mem, lcm→mem, and since R2 also mem-bt→mem-core.
  - The split made this visible in the memoria store build: +1.23% Ir, from `Vec<u64>::new`, `drop` and `length` called out of line in mem-bt.
  - The edges that existed before the split had the same gap.
- Mapping: `LProgram::share_generics = (opt_level == 0)`. -O1, -O2 and -O3 are the Speed objective, and there is no -Os or -Oz.
- At -O1+, mono keeps the body of such an instance, where it used to keep a signature stub. The sites are the generic-instance stubs in mono, mono_scan and mono_clone, through `instance_keeps_body`. mlir_gen then emits the body available_externally, as ADR 0044 D2 does for `#[inline]`:
  - LLVM inlines it where it chooses;
  - a call that is not inlined goes to the archive's one definition;
  - no symbol is added, `.symx` is unchanged, and `abi/logos.abi` is unchanged.
- Codegen units: ADR 0049 R1 kept every available_externally body in all 16 units. With D9, each unit then lowered and optimised every upstream instance, which cost +32% CPU and 2.2× peak RSS on a clean stdlib.
  - A unit now keeps such a body only when an op it emits names it. Pass 2 emits the unit's own bodies first, then an available_externally body when a symbol use (a call, a function address, a global's initializer, a vtable slot) names it, as the JIT's `body_roots_` emission does. An unnamed one stays a declaration.
    - The reach is exact: it reads the emitted MLIR, so implicit calls (drops, drop glue, operator dispatch) count once they are emitted.
    - The first version walked the LIR by hand (the lazy-module walk, generalised, with every drop symbol as a root). It missed closure bodies, generic instances and operator impls: forced on a single object, it kept 108 of 1005 bodies and cost sort 1.40→1.60 Logos/rustc Ir. That walk is gone.
    - The rule holds at every -O1+ compile, not only in units: a program then lowers only the bodies it uses (iter bench 1.09 s → 0.95 s compile, run time unchanged).
  - The reach depends only on the program and the unit index, so W=1 and W=16 give the same bytes.
  - This is the nearest we have to rustc, which places a local instance once per crate and lets ThinLTO import it into other CGUs.
- `LOGOS_SHARE_GENERICS=1` restores sharing at every opt level. It is an A/B knob for measurement only, not a supported option.
- Measured. Run time is callgrind Ir in one build dir. The 02f2d4eb0 and D9 columns were measured after the reboot of, the middle column before it. The compile price is a clean stdlib, (a) on and off interleaved in one dir.

  | | 02f2d4eb0 | split, sharing | split + D9 |
  |---|---|---|---|
  | agg_avg Ir | 2,170,283,330 | 2,170,914,708 | 2,092,553,329 (−3.58%) |
  | deem_point_get btree, deem / direct, instr/call | 532 / 352 | 532 / 352 | 497 / 352 |
  | deem_point_get memoria, deem / direct, instr/call | 1516 / 794 | 1516 / 794 | 1494 / 793 |
  | memoria control (store build) | 30,084,785 | 30,454,069 (+1.23%) | 30,095,985 (+0.037%) |

  Compile price of a clean stdlib, D9 on vs off, interleaved in one dir (`wt-submod-ae/build`, logosc 0.124.0-preview+submod-ae-g78fb71c6), user CPU s / peak RSS MB:
  - Three pairs, not capped, load 7–14: on 1230 / 1216 / 1244 vs off 1173 / 1241 / 1287, a sum of 3690 vs 3701 (−0.3%). RSS 2448–2449 on vs 2449–2451 off.
  - Three pairs under `systemd-run --user --scope -p MemoryMax=40G -p TasksMax=4096`, load 14–25 from other sessions: on 1793 / 1301 / 1608 vs off 1513 / 1661 / 1322, a sum of 4701 vs 4496 (+4.6%). The pairs differ by ±22%, which is load noise. RSS 2446–2449 on both sides.
  - Archives are byte-identical across the clean builds. The pruning is what keeps it there: without it the price was +32% CPU and 2.2× RSS.
- Gate `logos_09_share_generics`:
  - the fixture chain edge sg-down → sg-up `keep<i64>` has no undefined reference at -O2, while the controls (`LOGOS_SHARE_GENERICS=1`, and -O0) keep it;
  - std references fewer upstream generic instances than std rebuilt with sharing;
  - sg-down's defined globals are the same with and without sharing.

## Steps

- **R0.** This text.
- **R1. The compiler.** `group`, group files and their expansion, the D4 check, and D8 (mono instances weak_odr; done 633cfc6a7, gated with the R1 pre-push set). Diff budget, declared before the code: src net +140. Gate `logos_09_module_groups`: a fixture group of two members; a member that names a higher group's member, or an archive with no group, is refused (control: the same module as a non-member builds; with the check removed, the gate is red); `depends <group>` sees every member (control: a group file that omits a member).
- **R2. mem → mem-core, mem-bt, mem-wql.** DONE, with R3 in one commit, after deem's hand-off (02f2d4eb0).
  - **Tree:**
    - 1,047 lines moved into core from bt and wql: `core/wql/{source,writ_graph}` and `core/bt/{device,resolution}`.
    - Every other core directory moved as it is, including deem's new `collections/rowkey`.
    - pkd and version went under `bt/`, and deem under `wql/`.
    - No source file was edited except path comments.
    - The D5 guard is in the build: a group whose member roots nest is a configure error.
    - The move is a script: `git mv` lists, a path rewrite over all tracked text, and the hand edits as a patch. It refuses a directory that the lists do not assign to a member.
  - **Build:**
    - `logos_stdlib_layer` reads each member's `depends` lines from its manifest. A group dependency is passed as the group file plus the metadata archive of every member.
    - `LOGOS_STDLIB_MODULES` in the top CMakeLists.txt is the single list, used by link lines, install, `logos-abi` and the tools. `scripts/stdlib_modules.sh` reads it for the gates.
    - Configure removes the `liblogos-*.a` of a module that no longer exists, because a `liblogos-*.a` glob would still link it.
  - **Gates that changed with the population:**
    - deem_layer_lint, root_coord_lint, store_api_census, jit_population (copies `*.group`), pipeline, pipeline_signals and symbol_index enumerate the members.
    - symbol_index's non-vacuity floor (≥ 1000 names) now applies to the modules together, and each module must be non-empty, because lcm-rt exports 42 names.
  - **`use pkg from <name>` names a module, not a group.** As in Rust, it names one crate, and it pins one archive. The two fixtures that restricted `logos.lang.option` to `logos-mem` now name `logos-mem-core`.
  - **ABI:** every mem and lcm symbol takes its member's prefix (`logos_mem_core..`, `logos_mem_bt..`, `logos_mem_wql..`, `logos_lcm_rt..`), so the version is 0.124.0.
- **R3. lcm → lcm-rt, lcm-canon.** DONE, in the R2 commit. lcm-rt (io, fiber, sync) depends on lang and mem-core, with the mem prelude. lcm-canon depends on the mem group and lang. std depends on lang, mem-core and lcm-rt only.
- **R4. Measurement**, four configurations:
  - main as it is;
  - the split with 16 codegen units + ThinLTO (ADR 0049 R1);
  - the split with one unit per module and no LTO;
  - the split with one unit and the borrow-check pool (ADR 0049 R4, the same `emit_workers()` knob) at one worker.
  - For each: clean N-module build wall and user CPU (5 interleaved runs, detached children reaped), the time until `liblogos-std.a` is ready, peak RSS, full clean `cmake --build` wall, and run-time Ir (callgrind, one build dir) on the Deem `group by … aggregate avg` loop and `bench/deem_point_get` (Memoria and BTree).
  - A boundary that costs run time is named and fixed the rustc way (`#[inline]` / available_externally, ADR 0044).
  - The table states what turning R1's units off would cost and save, and what the borrow-check pool at one worker changes (User decides).
  - A concurrency profile per configuration (see Scheduling).
  - **DONE **, on main with D9. The configurations:
    - main = 02f2d4eb0, logosc 0.123.0-preview+detached-g02f2d4eb, in `wt-submod/build`;
    - the split = 6dcdd9ea0, logosc 0.124.0-preview+submod-ae-g78fb71c6, in `wt-submod-ae/build`;
    - the units=1 and pool=1 rows are the split with `LOGOS_EMIT_SHARDS=1` and with `LOGOS_EMIT_SHARDS=1 LOGOS_EMIT_WORKERS=1`.
  - Method:
    - every run is under `systemd-run --user --scope -p MemoryMax=40G -p TasksMax=4096`;
    - the configurations are interleaved over 5 rounds;
    - each run is a clean `ninja stdlib_layers` with the detached children reaped;
    - load was 10–53 from other sessions, so CPU and RSS are the primary numbers and wall is secondary.
  - Medians of 5 runs:

    | | wall s | user CPU s | sys s | peak RSS MB | liblogos-std.a ready s |
    |---|---|---|---|---|---|
    | main (4 modules) | 217.7 | 1596 | 67 | 3759 | 217.7 |
    | split, 16 units + ThinLTO | 195.0 (−10%) | 1498 (−6%) | 73 | 2448 (−35%) | 162.6 (−25%) |
    | split, 1 unit | 321.9 | 1510 | 55 | 2449 | 226.2 |
    | split, 1 unit, pool = 1 worker | 286.7 | 1413 | 51 | 2451 | 195.1 |

  - Run time, callgrind Ir in one build dir:

    | | agg_avg | dpg btree deem/direct | dpg memoria deem/direct | memoria control |
    |---|---|---|---|---|
    | main | 2,170,283,330 | 532/352 | 1516/794 | 30,084,785 |
    | split, 16 units | 2,092,553,329 | 497/352 | 1494/793 | 30,095,985 |
    | split, 1 unit | 2,092,681,329 | 497/352 | 1494/793 | 30,918,876 |

    The pool does not change the bytes (W=1 ≡ W=16), so it has no run-time row.
  - Turning R1's units off saves nothing measurable in CPU (1510 vs 1498 s) or RSS. It costs +65% wall (195 → 322 s) and +39% time to std (163 → 226 s), and +2.7% Ir in the store build. The query paths are equal.
  - The pool at one worker, on top of one unit: CPU −6%, and wall 322 → 287 s, both inside the load noise. User decides.
  - The full clean `cmake --build` of the split + D9, at load ≤ 12: 160.1 and 160.6 s wall, 1502–1530 s user, 2.45 GB RSS. The only full-build number for main is from another session (9afb5df03, 178 s), so this is not a same-session comparison.
  - Concurrency profile: one run per configuration, busy cores from the scope's cgroup `cpu.stat` every 0.25 s, 32 cores:

    | | wall s | used core-s | mean busy cores | idle tail core-s (≤ 2 module edges running) | tail s | ceiling: wall − used/32 | time at 0–4 / 4–8 / 8–16 / 16–24 / 24–32 busy cores |
    |---|---|---|---|---|---|---|---|
    | main | 241.7 | 1784 | 7.4 | 54 | 1.8 | 186.0 | 52% / 13% / 17% / 18% / 0% |
    | split, 16 units | 180.8 | 1629 | 9.0 | 287 | 10.7 | 129.9 | 38% / 13% / 36% / 8% / 5% |
    | split, 1 unit | 253.6 | 1313 | 5.2 | 1114 | 36.0 | 212.6 | 73% / 8% / 8% / 5% / 6% |
    | split, 1 unit, pool 1 | 295.1 | 1349 | 4.6 | 1644 | 53.0 | 252.9 | 78% / 6% / 7% / 5% / 4% |

    - main has 4 modules, so "≤ 2 module edges" holds for most of its run, and its tail is not comparable.
    - The ceiling is the most a jobserver could recover if every core were busy. It is not a promise: the critical path bounds it from below.
    - Every configuration spends more than a third of its wall at 0–4 busy cores. That idle time is ADR 0051's target.
- **Scheduling:** ADR 0051 (jobserver in lforge; logosc a jobserver client as rustc). User: «ок, тогда сделаем jobserver в lforge. а на уровне logosc повторяем то, что сделано в rustc, с учетом наличия групп модулей у нас.» R4 is its baseline:
  - a concurrency profile per configuration: busy cores over time, from `.ninja_log` and each edge's CPU;
  - the idle tail in core-seconds;
  - the ceiling that units under a jobserver could recover.
  - Fact: the system ninja is 1.11.1, which is neither a jobserver client nor a server (client support arrived in ninja 1.13).

## Not in scope

- Automatic partitioning of a module.
- Renaming packages, or making packages crate-scoped.
- Removing or turning off ADR 0049 R1.
