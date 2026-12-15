# Build cost of the large in-tree libraries

Measurement only. No compiler change. Frame: ADR 0046 (compile cost proportional to use); User: the metric that matters is the build time of large libraries, not small-file latency.

Binary: `logosc 0.123.0-preview+bench-largelib-g08c35b4d` (origin/main 08c35b4d8), RelWithDebInfo, clang 20, LLVM 20. Primary metric: Ir under callgrind (deterministic; Deem shares the machine). Wall time: serial runs, loadavg 0.5–1.2 during the run (recorded per library in `time.txt`).

## Method

`scripts/bench-largelib.sh [--callgrind] [--report] [--out DIR] [LIB...]`

- Each library is rebuilt alone with the command line the build runs (`ninja -t commands <archive>`), `-o` redirected to `DIR/<lib>/`. The `--extern` inputs are the build's archives; their sha256 goes to `inputs.sha256`. `build/` is not written, so the store's build identity does not move.
- Default mode: `/usr/bin/time` (wall, user, maxRSS) and the compiler's `--stats` phase table.
- `--callgrind`: one callgrind run per library, in parallel. `scripts/bench-largelib-cg.py` turns the profile into a phase table, the named suspects and the top 20 functions by self and inclusive Ir. A phase is the call-edge cost from its parent (`callgrind_annotate --tree=calling`), not a function's inclusive total. Mono, mlir_gen and sema also run inside the metaprog dispatch, so inclusive totals of nested phases overlap.
- Command lines: stdlib layers at `-O2` with `--extern` for each lower layer (lang: none); memoria fixtures at `-O0` with `-L build/lib/logos` (store adds `--extern memoria-ctr=`). Exact lines: `DIR/<lib>/cmd.sh`.

Cost of a run: wall pass 4 min; callgrind pass 1 h 21 min, bounded by mem (1.0T Ir).

## Totals

| lib | lines | files | fns (src) | insts (archive fns) | Ir | Ir / line | Ir / inst | wall s | user s | maxRSS MB |
|---|---|---|---|---|---|---|---|---|---|---|
| lang | 23,345 | 70 | 2,149 | 9,727 | 316.3G | 13.5M | 32.5M | 52.1 | 42.3 | 726 |
| mem | 94,037 | 131 | 4,883 | 17,112 | 1,001.8G | 10.7M | 58.5M | 138.4 | 124.8 | 2,581 |
| lcm | 14,361 | 22 | 974 | 4,226 | 230.7G | 16.1M | 54.6M | 29.1 | 27.1 | 933 |
| std | 8,609 | 37 | 537 | 2,410 | 116.7G | 13.6M | 48.4M | 15.6 | 14.1 | 1,052 |
| memoria-ctr | 226 | 4 | 8 | 4 | 57.8G | 256M | – | 6.6 | 6.2 | 457 |
| memoria-store | 168 | 2 | 11 | 141 | 21.6G | 128M | 153M | 2.7 | 2.4 | 308 |
| memoria-testkit | 6,641 | 1 | 132 | 138 | 31.4G | 4.7M | 228M | 3.8 | 3.4 | 408 |

`fns (src)` counts `fn` heads in the sources (mem includes its `ast_only compiler/metaprog`). `insts` counts the function symbols the output archive defines: non-generic functions plus mono instances. For comparison, `hw` against the same four archives costs 0.47G Ir.

## Per phase (Ir, call-edge cost, % of the library's total)

| phase | lang | mem | lcm | std | memoria-ctr | memoria-store | memoria-testkit |
|---|---|---|---|---|---|---|---|
| parse (`load_modules`, all calls) | 172.7G 54.6% | 208.2G 20.8% | 6.0G 2.6% | 9.8G 8.4% | 1.4G 2.4% | 0.6G 2.6% | 1.2G 3.7% |
| metaprog dispatch | 5.9G 1.9% | 260.5G 26.0% | 25.7G 11.1% | 1.3G 1.1% | 9.2G 15.9% | 0.2G 0.7% | 0.8G 2.7% |
| sema+lower (final) | 5.9G 1.9% | 19.7G 2.0% | 10.9G 4.7% | 1.3G 1.1% | 0.5G 0.8% | 0.2G 0.7% | 0.8G 2.7% |
| borrow_check (final, both calls) | 27.1G 8.6% | 79.5G 7.9% | 26.0G 11.3% | 55.9G 47.9% | 5.5G 9.6% | 1.5G 7.1% | 4.1G 13.2% |
| mono (final) | 14.2G 4.5% | 63.9G 6.4% | 49.3G 21.4% | 20.6G 17.7% | 37.2G 64.4% | 16.8G 78.0% | 18.9G 60.2% |
| mlir_gen | 11.2G 3.5% | 60.6G 6.0% | 16.9G 7.3% | 5.2G 4.4% | 2.6G 4.5% | 1.2G 5.6% | 1.6G 5.1% |
| MLIR → LLVM dialect + translate | 10.6G 3.3% | 32.2G 3.2% | 10.6G 4.6% | 4.6G 4.0% | 0.3G 0.5% | 0.3G 1.4% | 1.3G 4.0% |
| LLVM opt (new PM) | 25.5G 8.1% | 111.1G 11.1% | 35.6G 15.4% | 8.3G 7.1% | –O0 | –O0 | –O0 |
| LLVM codegen (legacy PM) | 24.7G 7.8% | 134.5G 13.4% | 36.2G 15.7% | 8.2G 7.0% | < 0.3% | 0.3G 1.2% | 0.7G 2.3% |
| archive finalisation (payload offset ×3 + `seal_archive`) | 14.2G 4.5% | 23.2G 2.3% | 10.2G 4.4% | 2.4G 2.1% | 0.5G 0.8% | 0.3G 1.6% | 1.1G 3.4% |

Inside mem's metaprog dispatch: borrow_check 69.6G, sema 58.9G, mlir_gen 58.9G, mono 36.8G, MLIR → LLVM 32.1G. Full tables: `DIR/<lib>/phases.txt`; top 20 by self and inclusive Ir: `DIR/<lib>/top.txt`.

Wall (`--stats`, ms): lang parse 31,688 of 52,109 (60.8%), codegen 12,084 (23.2%); mem parse 39,986 (28.9%), dispatch 29,631 (21.4%), codegen 46,889 (33.9%); lcm codegen 13,747 (47.4%), mono 5,582 (19.2%); std untimed residue 6,873 (44.3%), which is the second `borrow_check` (see the instrument defects).

## Optimisation candidates, ranked by measured Ir they would remove

| # | candidate | lang | mem | lcm | std | memoria (3) | total |
|---|---|---|---|---|---|---|---|
| 1 | parse each file once | −171G | −207G | −5.8G | −9.6G | – | −393G |
| 2 | name index in `select_trait_item_` | −8.4G | −34.2G | −24.3G | −12.0G | −41.3G | −120G |
| 3 | no linear `lookupSymbol` in mlir_gen | −7.2G | −93.8G | −11.8G | −2.7G | −0.4G | −116G |
| 4 | metaprog JIT: prune on LIR before mlir_gen | – | up to −87G | up to −5G | – | – | −92G |
| 5 | do not borrow-check a body twice | – | ≈ −70G | small | – | – | −70G |
| 6 | `[v; N]` as one BIR statement | – | – | – | −50G | – | −50G |
| 7 | archive finalisation: one read, one hash | −9G | −15G | −7G | −1.6G | −1.3G | −35G |
| 8 | library builds in prune mode | | | | | up to the rest of mono | – |

Each row's figure is the measured Ir of the code the fix removes; rows 1–3 and 6 are near-exact, rows 4, 5 and 7 are bounds (stated below). Rows 1–3 together: lang −187G of 316G (−59%), mem −335G of 1,002G (−33%), lcm −42G of 231G (−18%), std −24G of 117G (−21%; −74G, −64%, with row 6).

### 1. Every source file is parsed once per root file (super-linear: files × closure)

`emit_module` calls `load_modules(file, …)` once for each file of the module (`load_bucket`). Each call parses that file's whole transitive `use` closure from scratch, and `seen` dedups only after parsing. strace counts `.logos` opens:

| lib | files | opens | parses per file (mean / max) |
|---|---|---|---|
| lang | 70 | 7,483 | 107 / 141 |
| mem | 131 | 19,921 | 152 / 263 |
| lcm | 22 | 563 | 26 / 31 |
| std | 37 | 1,576 | 43 / 75 |

Cost: `load_modules` lang 172.7G (54.6%; `parse_module` 158.8G), mem 208.2G (20.8%; `parse_module` 189.1G), std 9.8G, lcm 6.0G. Wall: lang 31.7 s of 52.1 s, mem 40.0 s of 138.4 s.
Fix: one parse per file (a parse cache keyed by canonical path across the `load_modules` calls, or one `load_modules` over all roots). Expected gain: `load_modules` × (1 − files/opens), as in the table; lang about −31 s and mem about −40 s wall.

### 2. `Mono::select_trait_item_` finds a function by linear scan

Its `find_fn` lambda walks `out_.functions`, `in_.functions` and every struct's methods, once for each method symbol of each candidate impl. Every library pays 1.1–3.6M Ir per call, independent of its own size. That fits a scan of the whole program, which is mostly dependency stubs.

| lib | calls | self Ir | % of total |
|---|---|---|---|
| lang | 2,347 | 8.4G | 2.6% |
| mem | 31,499 | 34.2G | 3.4% |
| lcm | 14,586 | 24.3G | 10.5% |
| std | 4,322 | 12.0G | 10.3% |
| memoria-ctr | 7,450 | 20.4G | 35.3% |
| memoria-store | 3,111 | 9.8G | 45.6% |
| memoria-testkit | 4,065 | 11.1G | 35.2% |

Fix: a name → FunctionView index built once per mono run (`Mono::find_fn_def_by_base`, 0.4–2.0G, has the same shape). Expected gain: nearly all of the self cost.

### 3. mlir_gen finds each FuncOp by a linear module scan

`MLIRGenImpl::generate` calls `mod.lookupSymbol(link_name(fn))` once per emitted body (pass 2) and once per `available_externally` function, right after `forward_declare` created that same op. A `ModuleOp` without a `SymbolTable` cache scans the module linearly, so the pass is O(functions²): 0.7–2.7M Ir per lookup, growing with module size.

| lib | lookups | `SymbolTable::lookupSymbolIn` Ir | % |
|---|---|---|---|
| mem | 34,317 | 93.8G | 9.4% |
| lcm | 5,154 | 11.8G | 5.1% |
| lang | 9,738 | 7.2G | 2.3% |
| std | 2,422 | 2.7G | 2.3% |

Fix: `forward_declare` records the op in a name → FuncOp map (or one `mlir::SymbolTable` for the pass). Expected gain: all of it.

### 4. The metaprog dispatch lowers a whole module to keep 4%

mem: the meta JIT module defines 17,080 functions, 699 are reachable, and 16,381 bodies are deleted after LLVM IR exists. These figures come from the `--stats` subset, whose rows are counts printed with an "ms" unit. Ir inside the dispatch: mlir_gen 58.9G, MLIR → LLVM 32.1G (wall: 6.5 s + 3.5 s + 1.0 s). lcm: mlir_gen 4.1G + 1.3G.
Fix: compute the reachable set on LIR, before mlir_gen, with the same roots. Expected gain: up to 96% of the dispatch's mlir_gen and lowering (mem up to −87G, about −10 s).

### 5. Bodies borrow-checked twice (mem)

`LOGOS_BC_SLOW=0`: of mem's 16,467 checks, 6,302 are repeats of a body the metaprog round already checked (lcm: 305, memoria-ctr: 13). They take 3.7 of mem's 7.5 s of BIR time (`emit_circuit_m`: 1,455 + 1,392 ms). Ir: the dispatch's `borrow_check` is 69.6G, and the final one is 79.5G.
Fix: carry the round's verdicts for bodies unchanged since. Expected gain: about half of the two, ≈ −70G.

### 6. The BIR checker's Datalog is quadratic in body size, and `[v; N]` arrives as N statements

`dl::Database::run`: std 51.2G (43.9%), mem 51.0G (5.1%), lcm 9.9G, lang 5.6G. `LOGOS_BC_SLOW=0` per body: in std, 4 of 3,105 bodies take 7,466 of 7,515 ms. All four hold a byte-buffer repeat literal. `http_send` (`[0 as u8; 4096]`, 31 source lines) has 8,371 statements, 16,836 points, 16,455 rounds and 16.9M derived facts, and takes 4,747 ms. `serve_connection` (×2 instances) and `read_request_message` have about 4,400 statements each. Derived facts ≈ points²/17; rounds ≈ points; over std's bodies ≥ 5 ms, time ∝ points^2.6.
Fix, either: (a) the repeat literal becomes one BIR statement (or a loop) instead of N element stores. That removes about 50G from std (−43%; −7 s wall, which `--stats` books as untimed residue). (b) Make the rule set's fixpoint not advance one CFG point per round. That fixes the class, including genuinely large bodies (mem `emit_circuit_m`: 2,248 lines, 52,278 points).

### 7. Archive finalisation reads the archive 7 times and hashes it twice

`archive_member_payload_offset` (×3, after `ar`) reads the whole output archive through `istreambuf_iterator` into a vector. `seal_archive` calls `read_all()` four times and runs SHA-256 over the payloads twice (record, then check). Measured: lang 7.5G + 6.6G (SHA-256 6.5G: 127 Ir per byte of a 51.3 MB archive, i.e. twice 63), mem 12.4G + 10.8G, lcm 5.5G + 4.7G, std 1.4G + 1.0G. The `ar`/`objcopy` subprocesses are wall time outside Ir.
Fix: map the archive once and compute offsets, index and digest from that mapping. Expected gain: about two thirds (one SHA-256 pass is the floor, unless the R0c chunk sum at 0.13 Ir/byte replaces it).

**Done .** Re-measured first on main g17c3ac27: lang 13.95G (offset ×3 7.67G, `istreambuf_iterator` ≈ 48 Ir/byte; two SHA-256 6.25G). Fix: the offset reads the file with one sized `read`; the re-check after `.dig` is added compares the checked members' bytes before and after (`same_checked_members`: `.dig` is a pure function of them), not a second digest. lang 13.95G → 3.33G (−76%); the one SHA-256 (3.1G) is the floor. Objects and `.wr0` are byte-identical; `.pkgi` differs only by the version string.

### 8. Library mode pays for its dependencies (ADR 0046 D1, library form)

memoria-store (168 lines, 141 archive functions) costs 21.6G; memoria-ctr (226 lines, 4 archive functions) 57.8G; `hw` against the same archives costs 0.47G. Mono runs in all-roots mode for `--emit-module`. In memoria-ctr, `Mono::run` makes 6,859 direct `clone_fn` calls, the checker checks 6,559 distinct bodies, and the archive keeps 4 functions. After fix 2, the rest is `drain_all_` / `instantiate_enum_templates` over dependency templates (store: `drain_all_` 13.6G, of it `select_trait_item_` 9.8G).
Fix: reachability (prune) mode for library builds, rooted at the library's own items, as ADR 0045 R5g did for programs. Expected gain: up to mono's share (store 16.8G of 21.6G, fix 2 included).

**Done ** as ADR 0046 R6: library builds root mono at their own non-generic items. std 13.1 → 7.0 s user per compile, memoria-ctr 3.91 → 2.66 s wall; archives drop the upstream generic instances their own code does not reach (lang 9,734 → 4,441 symbols).

### 9. LLVM at -O2: proportional, not a defect

opt + codegen: mem 245.7G (24.5%), lcm 71.8G (31.1%), lang 50.2G (15.9%), std 16.4G (14.1%). Per archive function: lang 5.2M, std 6.8M, mem 14.4M, lcm 17.0M (the Canon emitters' large bodies). Single-threaded by default; `LOGOS_EMIT_SHARDS` exists. A wall-time lever, not an Ir one.

## The named suspects, priced

| suspect | measured | verdict |
|---|---|---|
| 876 eager `()` instances | Archives define 494 functions with a `()` (`void`) type argument: lang 212, mem 212, lcm 1, std 69, memoria 0. No instance is defined by two layers (symbol sets disjoint). `hw`/`vp` objects define 0. Upper bound if all were dropped: 494 of 33,475 stdlib archive functions, 1.5% of mono and backend. | Not reproduced; the 876 has no source in the tree or the ADRs. Not a candidate. |
| `persist_install_` tables | lang 0.09M, std 206M (0.2%), lcm 507M (0.2%), mem 303M (0.03%), memoria-ctr 545M (0.9%) | Not a library-build cost. It scales with the dependencies a build loads. |
| A19 lint-attribute walk (`check_lint_attrs_`) | lang 42M (0.01%), lcm 93M (0.04%), mem 164M (0.02%) | Negligible after 16fafdef9. |

## Instrument defects found on the way (not fixed here)

- The second `borrow_check` in `compile_to_object` (the one after mono) has no `PhaseTimer`, so `--stats` books it as "(untimed residue)": std's residue is 44.3%, almost all of it BIR.
- The "inside 'metaprog discovery'" subset prints the `metajit:` / `meta module:` counts with an "ms" unit and a percentage of total time.

## Scaling

- Ir is not linear in lines or in functions: 10.7–16.1M Ir per line and 32.5–58.5M per archive function over the four layers, and 128–256M per line for the small memoria libraries (finding 8).
- Four super-linear terms, each with a measured product or exponent:
  - parse: opens = files × closure size (lang: 70 files, 7,483 parses);
  - BIR: time ∝ points^2.6 per body (std);
  - `select_trait_item_`: calls × program functions (1.1–3.6M Ir per call);
  - `lookupSymbol`: emitted functions × module size (0.7M Ir per lookup in lang, 2.7M in mem).
- Linear terms: LLVM (per function), mlir_gen (excluding the lookups), sema.

## A regression guard (proposed, not added)

Ir of a whole library is too slow for lt (memoria-store, the cheapest, takes about 5 min under callgrind), and it moves with every legitimate stdlib change. Structural counters are cheap, deterministic and name the class:

1. Parses = files: a new `LOGOS_TRACE_PHASES` line in `emit_module` prints the `parse_module` count, and a gate on `logos-lang` asserts count == file count. It takes seconds and catches finding 1 directly.
2. Repeats = 0: the same kind of trace line counts bodies borrow-checked twice and `lookupSymbol` calls in mlir_gen (findings 3 and 5); both are expected to be 0 after the fixes.
3. An Ir slope, not a point: emit-module of a generated library at N and 2N files with a `use` chain under callgrind (seconds at small N), asserting Ir(2N)/Ir(N) < 2.3. This is ADR 0046's D2 method applied to library builds, and it catches findings 1–3 as a class.
