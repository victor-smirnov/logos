# The Deem interpreter deletion (P5) — call-graph blocker, fixture census, loss ledger

STATUS: **THE DELETION HAPPENED. THIS FILE IS NOW A POST-MORTEM, AND IT IS STILL
PINNED.** Everything above §9 is the measurement that preceded the cut, kept as
written except where a sentence became FALSE — those are corrected in place and
marked, because a post-mortem that quietly rewrites its own predictions is worth
less than the predictions were. §3's table is the LOSS LEDGER: all 85 rows stay,
53 of them declared `GONE-FIXTURE` in the pin block and checked, by FACT 8, to
be really gone with their `.expected` and with a reason.

⚠ **THE RULING ON THE PIN, WHICH WAS THIS ROUND'S TO MAKE AND IS WRITTEN DOWN
HERE.** After the deletion three of the seven facts became unsatisfiable in their
old form — FACT 3 (53 rows name files that no longer exist), FACT 5 (the registry
baseline moved by exactly −53) and FACT 6 (its population rule greps for symbols
that exist nowhere). The honest options were to RETIRE `logos_00_census_pin` or
to convert it into a post-mortem whose facts are about the POST-cut world.
Retirement was refused: this pin is the only machine-checked record of what P5
cost, and it caught three drifts nobody else caught. So:

* FACT 3 gained an EXEMPTION (`GONE-FIXTURE`) and FACT 8 was added to check that
  exemption in the direction it can be abused — the path absent, the `.expected`
  absent, a reason given. Net: every one of the 85 rows is still checked, one
  direction or the other, and a row cannot move between them without an edit here.
* FACT 5 was RE-MEASURED, not relaxed: 6906 / 3223 / 30, a delta of exactly
  −53 / −53 / 0 against the pre-cut 6959 / 3276 / 30, predicted before the
  re-configure and measured after.
* FACT 6 was RE-AIMED from backward to forward. It no longer asks "is the census
  population complete?" — a question about a table that is now history — but "is
  the cut still cut?": no `CUT-SYMBOL` is DEFINED under `stdlib/` or named as a
  string LITERAL under `src/`, and every file under `tests/` that mentions one is
  a LIVE row or a declared `NOT-AFFECTED` line. The `src/` half is pointed
  straight at the trap this round had to disarm (§1b).
* NOTHING WAS WEAKENED AND NO CANARY WAS DROPPED. The `CUT-SYMBOL` list was
  CORRECTED first (§9); three canaries whose targets the cut removed were
  RE-POINTED at live ones; two new canaries were added for FACT 8. Nine became
  eleven.

MEASURED at `9ebb6110` (the tree this file was first committed into), RE-MEASURED
WHOLE at `e53962b6`, and RE-MEASURED AGAIN after the deletion.
Everything below is a grep or a read of a named symbol; no line numbers are cited,
because they move. Reproduce any row with `grep -rnE "^(pub )?(fn|struct) <name>\b" stdlib/`.

⚠ **THIS FILE DRIFTED TWICE BEFORE ANYONE NOTICED, AND NOW IT IS PINNED.** §9
declares every claim in here that a machine can decide and
`tests/logos/census_pin_gate.sh` (`logos_00_census_pin`, `tier_commit`) fails when
the tree disagrees with any of them. A number in this file that no longer matches
the repo is a RED TEST, not a sentence somebody has to re-read.
The pin does not judge prose: whether a class letter was the right judgement is
still a human question, and the class column is now HISTORY — it records how each
row was priced BEFORE the cut, which is what makes the loss ledger readable.

Scope statement being tested (P5 as written): delete `stdlib/mem/wql/deem/check.logos`, `stdlib/mem/wql/deem/exec.logos`, `stdlib/mem/wql/deem/query.logos`
(as written it also named `eval.logos`, which the C2 port has since deleted outright — §1c)
(4713 lines as written), keep `incr.logos` and `incr_rec.logos`, triage ~80 fixtures.
⚠ `eval.logos` no longer exists (the template port, `8c5ad0ea`); the three surviving named files are
974+1450+963 = 3387 lines today. §2 carries the re-measured table.

---

## 1. THE BLOCKER — three independent refusals

### 1a. The four doomed files are the SUBSTRATE of `incr.logos` / `incr_rec.logos`

Every symbol below has exactly ONE definition in `stdlib/`:

| symbol | sole definition | in the cut? |
|---|---|---|
| `qplan_new` `check_rexpr` `struct QPlan` | `stdlib/mem/wql/deem/check.logos` (three files in the tree carry that basename, so this census always writes this one with its path) | yes |
| `relctx_new` `exec_root` `rt_key_hash` `es_scan` `struct RelCtx` `struct OutTab` | `stdlib/mem/wql/deem/exec.logos` | yes |
| `struct Query` `struct QRows` | `stdlib/mem/wql/deem/query.logos` | yes |
| `rbinds_new` `eval_sexpr` `struct RBinds` `struct Tpl` `chk_new` `sx_of` `struct Chk` | `stdlib/mem/wql/deem/tpl.logos` | **NO** — ported at `8c5ad0ea` out of `eval.logos`/`stdlib/mem/wql/deem/check.logos`/`exec.logos`, survives the cut (§1c) |
| `ts_scan` `h_step` `struct RowSet` `dyn_graph_edges` `dyn_graph_edge_rows` `struct DynEdge` | `stdlib/mem/wql/deem/graphsrc.logos` | **NO** — ported at `4569535c` out of `exec.logos`, survives the cut (§5 C4). ⚠ `es_scan` came BACK to `exec.logos`: it walks nothing and its only caller is the `QB_EDGE` arm, so here it would have been unreachable and unsensored after the cut (§5 C4 (3)) |

⚠ The last two rows USED to read `eval.logos` + `stdlib/mem/wql/deem/check.logos` + `exec.logos`, i.e. doomed. Two ports
moved those twelve names to files that are not in the cut, so the blocker below now rests on the first
three rows ONLY. `chk_new` / `sx_of` / `Chk` / `ts_scan` / `h_step` are no longer evidence for it.

Real (non-comment) call/type uses in the two files P5 says it keeps — counted by
`grep -cE "\b(qplan_new|chk_new|sx_of|check_rexpr|relctx_new|exec_root|rt_key_hash|h_step|rbinds_new|eval_sexpr)\("`:

* `stdlib/mem/wql/deem/incr.logos` — **44**
* `stdlib/mem/wql/deem/incr_rec.logos` — **25**

Re-counted TWICE, because the doomed set shrank twice:

* after the `tpl.logos` port (`8c5ad0ea`), dropping `chk_new`/`sx_of`/`rbinds_new`/`eval_sexpr`:
  `qplan_new|check_rexpr|relctx_new|exec_root|rt_key_hash|h_step` → **19** and **21**;
* after the `graphsrc.logos` port (`4569535c`), which moved `h_step` to a surviving file:
  `qplan_new|check_rexpr|relctx_new|exec_root|rt_key_hash` → **12** and **18**. ← current

The refusal does not depend on the difference — 12 and 18 are still unsatisfiable after the cut — but
44/25 and 19/21 are no longer measurements OF THE CUT and must not be quoted as ones. ⚠ Each port
shrinks this number; re-measure it rather than copying, and note that `h_step` is the load-bearing
reason `graphsrc.logos` had to survive at all (`incr.logos` and `incr_rec.logos` both call it).

plus the type uses (`&Query`, `QPlan`, `RelCtx`, `QRows` in `IncrRec::snapshot`, `ir_check`,
`dred`, `epoch`; `Chk` now resolves to `tpl.logos` and survives).

⚠ RE-MEASURED at `e53962b6`, four ways, because `grep -c` counts LINES and a call count is about
OCCURRENCES: 44 / 25 raw lines (the command above, verbatim — confirmed unchanged); 43 / 25 lines with
`//` comments stripped (`sed 's://.*::'`); **54 / 29 OCCURRENCES** stripped
(`| grep -oE … | wc -l`). The load-bearing reading is the last one, and it is LARGER than the recorded
figure, so §1a's conclusion holds a fortiori. A re-measure reported elsewhere as "19 / 21" does not
reproduce by any of the four readings and is not carried here.

And the loop closes at the entry point: `Query { … }` is CONSTRUCTED at exactly one site in the tree —
inside `Query::compile` in `stdlib/mem/wql/deem/query.logos`. `impl Query` exists in three files
(`query.logos`, `incr.logos` for `Query::incremental`, `incr_rec.logos` for `Query::incremental_rec`),
so deleting `query.logos` removes the only way to OBTAIN an `IncrJoin` or an `IncrRec` even if they
still compiled.

⇒ There is no 4713-line cut. The cut is the whole dynamic + dynamic-incremental tier, or nothing.

### 1b. `mapping_state.logos` is `impl EngineState for IncrRec`

`stdlib/mem/wql/deem/mapping_state.logos` (92 lines, not on any list) is nothing but
`pub trait EngineState`, `impl EngineState for IncrRec`, and the four materializers
`deem_state_trace` / `deem_state_epochs` / `deem_state_tail` / `deem_state_controls`, each taking
`e: &IncrRec`. It dies with `incr_rec.logos`.

⚠ CORRECTION (verification pass, measured at `8cf79102`): the compiler does NOT merely lose vocabulary.
`SemaChecker::seed_builtin_source_impls` in `src/compiler/sema_expr.cpp` hard-names the fallback seed
`source_impls_["IncrRec"]` → `EngineState` rels `trace`/`epochs`/`tail`/`controls`, materializers
`deem_state_trace`/`_epochs`/`_tail`/`_controls`, module `logos.mem.deem`. The seed is CONTENT-guarded
(`const bool have_incr = source_impls_.count("IncrRec") > 0; … if (have_incr) return;`) — it defers only
while `mapping_state.logos` declares them. Delete that file and the guard flips OFF, so the C++ fallback
RE-REGISTERS four materializers that no longer exist. The seed must be removed in the same change.
(`writ_graph_edges`, seeded the same way for `Writ`, survives.)

This one bites UPWARD into the static tier: `wql_engine_source_e2e` declares `pub deem encounters(e: &IncrRec)`
— a STATIC `deem` item whose source type is the dynamic engine (ADR 0016 M5, case S). The engine-as-a-source
capability is a static-tier feature that cannot outlive `IncrRec`. `stdlib/mem/wql/params.logos` carries the
comment that names it (on `native_use_at`, "Any `IncrRec` engine-source param present?"); the mechanism itself
is generic (natspec `rel_mod`), so the compiler does not break — the VOCABULARY does.

### 1c. the Trama TEMPLATE engine lived in the cut — RESOLVED by the port at `8c5ad0ea`

`pub struct Tpl`, `Tpl::compile`, `Tpl::render` USED to live in `eval.logos` and reach `stdlib/mem/wql/deem/check.logos`
(`check_stmts`, `cbinds_new`, `chk_new`, `simplify_all`, `chk_err`) and `eval.logos`
(`render_stmts`, `rbinds_new`). They now live, whole, in `stdlib/mem/wql/deem/tpl.logos`
(`eval.logos` no longer exists), so this refusal no longer blocks the cut. It is kept because the
REASON stands: this is a separate SHIPPED public capability, not part of the Datalog
arc: five fixtures use `Tpl` and never mention `Query` (`query_rtval_ops_e2e`, `query_tpl_udf_e2e`,
`query_trama_arith_err_e2e`, `query_trama_dynamic_e2e`, `query_trama_typecheck_e2e`).
`stdlib/mem/wql/trama.logos` and `trama_render.logos` both describe themselves as the STATIC sibling of
"the `Tpl::compile` runtime (logos.std.deem)" — co-designed, not superseded. The static tier never
replaced runtime templating and has no plan to.

---

## 2. The cut, if it is taken anyway

| file | lines | why it is in the cut |
|---|---|---|
Line counts RE-MEASURED by `wc -l` on the MERGED tree, after both ports (`8c5ad0ea` template,
`4569535c` graph walker) shrank `stdlib/mem/wql/deem/check.logos` and `exec.logos` and deleted `eval.logos`:

| file | lines | why it is in the cut |
|---|---|---|
| `stdlib/mem/wql/deem/check.logos` | 974 | on the list (was 1672; the EL/template checker left for `tpl.logos`) |
| `stdlib/mem/wql/deem/exec.logos` | 1212 | on the list (1472 → 1450, `eval_sx` left; → 1167, `ts_scan` and its closure left for `graphsrc.logos`; → 1212, `es_scan` came BACK from `graphsrc.logos` beside its only caller — see §5 C4 (3)) |
| `stdlib/mem/wql/deem/query.logos` | 963 | on the list |
| `stdlib/mem/wql/deem/incr.logos` | 1978 | §1a; also holds `pub struct FactStore`, `IncrJoin` |
| `stdlib/mem/wql/deem/incr_rec.logos` | 1466 | §1a; `IncrRec` |
| `stdlib/mem/wql/deem/mapping_state.logos` | 92 | §1b |
| `stdlib/lcm/deem/facthistory.logos` | 514 | `FactHistory::new` composes `FactStore::new`; sole non-test constructor of `FactStore` |
| **total** | **7199** | 974+1212+963+1978+1466+92+514, `wc -l` on the merged tree |

Two files are NOT in this table and NOT in the cut, each ported out of it precisely so it outlives it:
`stdlib/mem/wql/deem/tpl.logos` (1339, the template engine, §1c) and `stdlib/mem/wql/deem/graphsrc.logos`
(389, the graph walker + `DynEdge`/`dyn_graph_edge_rows`, §5 C4). `eval.logos` no longer exists.

⚠ **This total has now been wrong three times** (8763 → 8480/7437 → 7154), each time because a port
moved lines out from under a recorded number. Do not copy it: run `wc -l` over the seven rows.
The three-file "interpreter proper" cut is 974+1167+963 = **3104**.

`stdlib/mem/wql/deem/deem.logos` (1279) SURVIVES as a file — it holds `RtVal`, `rt_kind`, `rt_eq`,
`SchemaCatalog`, `QEnv` — but its `QEnv` half loses every consumer: `QEnv` is named in real code only in
the eight deem files above (`stdlib/mem/wql/rexpr_walk.logos`'s single `QEnv` mention is a comment), and
`bind_source_erased` / `bind_node_erased` / `bind_source_tree` are `QEnv` methods with no other caller.
The residue inside `deem.logos` is NOT measured here.

Outside `tests/` and outside the deem package there are ZERO real uses: every hit in
`stdlib/mem/wql/{catalog_macro,el,lower,mapping_item,plan_walker,rexpr_walk,trama,trama_render}.logos`, `stdlib/mem/core/wql/writ_graph.logos`,
`tools/peg_gen_cpp/CMakeLists.txt` and `tools/peg_gen_cpp/oracle/run_wql.sh` is a COMMENT.
(`resolve_source` in `plan_walker.logos` is a local definition with a different signature, not a
reference to `stdlib/mem/wql/deem/check.logos`'s.) `catalog_macro.logos` really does `use logos.mem.deem`, but only for
`SchemaCatalog::from_static` — which survives.

---

## 3. Fixture census — 86 files

Population, FIRST ATTEMPT (kept because it is the mistake):
`grep -rlE "Query::run|Query::compile|\.incremental\(\)|incremental_rec\(\)|Tpl::compile|Tpl::render" tests/logos/`
= 82 files — 81 `tests/logos/pass/*.logos` + `tests/logos/rtval_domain_gate.sh`. Re-measured at
`e53962b6`: still 82.

⚠ **THAT POPULATION IS INCOMPLETE, and by construction.** It names the interpreter's ENTRY POINTS, not
the SYMBOLS in the §2 cut. The correct rule — now the one §9 pins and executes — is to grep `tests/` for
the cut's own symbols (`CUT-SYMBOL` in §9: 28 names, every one sole-defined in a §2 file). Measured at
`e53962b6` that yields **92 files**, ten more than the entry-point grep.

Three of the ten are real, non-comment uses and are now rows **83–85** below:
`query_incr_factstore_unit` (`FactStore::new`), `query_incr_factstore_epochs` (`FactHistory::new` ×2),
`query_incr_factstore_float_identity_unit` (`FactStore::new` + `FactHistory::new`, and it reaches
`fs_key_enc`). `FactStore` is defined once, in `stdlib/mem/wql/deem/incr.logos`; `FactHistory` once, in
`stdlib/lcm/deem/facthistory.logos` — both in the cut, so all three die. They are class A, they carry
zero `deem` items and zero interpreter entry points, and they are the witnesses §6 L5 was three short of.

The other seven are mentions inside `//` comments or a ledger row, and are declared line by line as
`NOT-AFFECTED` in §9 — measured, not assumed: with comments stripped (`sed 's://.*::'`) not one of them
matches a cut symbol. Two of the seven (`deem_incr_join_e2e`, `wql_incr_rel_dred_mutrec_full`) did not
exist when this census was first written, which is precisely why the population is now derived by a gate
instead of listed by hand.

⇒ **85 affected test files**, and the population is pinned in BOTH directions: a new fixture that touches
a cut symbol must become a row or a declared `NOT-AFFECTED` line, and a censused fixture cannot be
deleted without the pin going red.

Classes:

* **A — dies with its subject.** No static arm; the file's subject IS the interpreter or the
  dynamic-incremental engine. Deleting it is correct, not a weakening.
* **B — edit.** A real static arm in the SAME file (a `deem` item is declared, or emitted-handle
  functions `<q>_apply`/`_retract`/`_epoch`/`_snapshot` are called). Drop the interpreter arm, keep the
  rest — and then check per fixture that what is left still BITES.
* **C — loss.** No static arm, and the subject is not the interpreter but a cell the interpreter is
  merely the vehicle for. §5 says what the static tier would have to gain.
* **D — capability, not fixture** (`wql_engine_source_e2e` only): §1b.
* **G — gate to re-pin** (`rtval_domain_gate.sh`): §7.
* **K** flag — the file carries a `⚠ KNOWN-WRONG` pin: an expectation that IS a recorded open defect,
  beside the value it OUGHT to give. Deleting the file deletes the record of the defect, so every K row
  must be transcribed into the owning arc BEFORE anything is removed.

⚠ **CORRECTION to the earlier triage.** A `grep` for `_apply(` over these fixtures is a FALSE SIGNAL:
eleven files define local helpers named `src_apply`, `nasty_apply`, `edge_apply` and have no static arm
at all. Measured, the static-arm population is 25 files, not the 17 previously listed, and the overlap is
partial — `query_incr_join_e2e`, `query_incr_join_fuzz`, `query_incr_nasty_{join,sssp,tc}`,
`query_incr_prov_e2e`, `query_incr_sssp_fuzz`, `query_incr_tc_fuzz`, `query_incr_tc_retract`,
`wql_incr_rec_agg_retract_lattice`, `wql_incr_rec_dred_error_window` were all misfiled as B and are A.

`interp` = count of `Query::run|Query::compile|.incremental()|incremental_rec()` lines.
`static arm` = the `deem` items declared in-file, or `handle` for emitted-handle calls.

| # | fixture (`tests/logos/pass/…`) | interp | static arm | class | subject / reason |
|---|---|---|---|---|---|
| 1 | `adv_rec_tc` | 2 | `tc`, `mut_odd` | B | TC/mutual-recursion 3-way: static vs `Query::run` vs naive |
| 2 | `deem_dred_od_rw_split` | 1 | `tcx` | B | DRed read/write split, interpreter vs emitted sibling; the CROSS-TIER claim is lost, the static pin survives — and as of 2026-08-09 the static pin has LIVE controls again (two `emit_scc_od_fns` perturbations, both exit 67), replacing three that pointed at the deleted `fn dred`; the compact re-aim is green and that greenness is measured, see the fixture header |
| 3 | `deem_dred_phases23_spec` | 3 | — | A | executable spec HARVESTED from `incr_rec::dred`; it drives the interpreter, so it dies with what it harvested |
| 4 | `deem_incr_diff_harness` | 10 | 8 deems + handle | B K | the differential spine; built around its own demolition |
| 5 | `deem_incr_static_retract_e2e` | 2 | 5 deems + handle | B | static min/max under retraction; interpreter is one oracle arm |
| 6 | `derive_graph_source_root_row` | 0 | `cfg_n`, `w_all`, `d_parent`/`d_key`/`d_idx` | B | virtual-root coordinate triple, 3 producers 1 consumer — **rewritten onto `dyn_graph_edge_rows` + slice deems, 0 interpreter entry points; all THREE producers survive** (C4) |
| 7 | `query_adv_errvalues` | 1 | — | A | ill-typed DYNAMIC queries are values, never crashes |
| 8 | `query_agg_sum_overflow_e2e` | 2 | `s_sum` | B | checked `sum` accumulator on all three engines |
| 9 | `query_compile_robust_e2e` | 3 | — | A | `Query::compile` robustness defects |
| 10 | `query_diff_err_e2e` | 2 | `s_ov`,`s_dz`,`s_ok` | B | static ≡ dynamic on ERROR inputs |
| 11 | `query_diff_fuzz` | 2 | — | A | 10 query shapes built as TEXT vs a FIXTURE-LOCAL naive oracle; the interpreter is the SUBJECT and the METHOD is now ported to row 12 — §5 C5 |
| 12 | `query_diff_static` | 2 | 10 deems | B | TEN shapes: 6 numeric three-way + 4 STRING shapes that are static-vs-naive only, already in post-cut form; the C5 discharge — §5 C5 |
| 13 | `query_diff_str_adv` | 11 | — | A | the STRING-column differential, 9 shapes; its four folds now have a static analogue in row 12 with an oracle that does not call `str_cmp` — §5 C5 |
| 14 | `query_dyn_bool_arith_pinned` | 2 | — | C | `deem.exec.lenient-bool-one` (docs/spec/deem.md) — the rule's only executable witness; **RE-PINNED ** at `tests/logos/pass/wql_domain_bool_one_tpl.logos`, which drives BOTH `B` arms (`rt_i` and `rt_f`, stdlib/mem/wql/deem/deem.logos) through `Tpl::render` over a `WAny` (FK_ANY) column — the spec's "no fixture drives their `B` arms" is now false and the sentence is struck there, see §5 C1 |
| 15 | `query_el_arith_err_e2e` | 2 | — | A | EL arithmetic errors are values on the dynamic path |
| 16 | `query_f64_avg_nan_fuzz` | 3 | 7 deems | B | f64/avg/NaN 3-way, bit-exact |
| 17 | `query_gpath_e2e` | 3 | — | A | gpath sugar ON THE RUNTIME ENGINE; the static gpath has the `wql_*` suite |
| 18 | `query_incr_budget_e2e` | 2 | — | A | S2 budgeted fixpoint (ADR 0015 §3) — see §6 L2 |
| 19 | `query_incr_ctl_journal_e2e` | 1 | — | A | S3 control atoms + journal — §6 L3 |
| 20 | `query_f64_agg_hand_derived` | 4 | 4 deems | B | f64 aggregates, three engines, hand-derived constants |
| 21 | `query_incr_factstore_e2e_join` | 1 | — | A | FactStore → IncrJoin, two-source seam — §6 L5 |
| 22 | `query_incr_factstore_e2e_rec` | 1 | — | A | FactStore → IncrRec change capture — §6 L5 |
| 23 | `query_incr_guard` | 1 | — | A | `Query::incremental` fragment guard |
| 24 | `query_incr_join_e2e` | 2 | — | A | slice-1 DBSP join differential (`src_apply` is local) |
| 25 | `query_incr_join_fuzz` | 3 | — | A | slice-1 property fuzz |
| 26 | `query_incr_journal_replay` | 1 | — | A | journal container + `replay_fresh` — §6 L5 |
| 27 | `query_incr_nasty_join` | 3 | — | A | adversarial join deltas (`nasty_apply` is local) |
| 28 | `query_incr_nasty_sssp` | 1 | — | A | adversarial SSSP deltas |
| 29 | `query_incr_nasty_tc` | 2 | — | A | adversarial TC deltas |
| 30 | `query_incr_prov_e2e` | 1 | — | A | R4 provenance / `IncrRec::explain` — §6 L4 |
| 31 | `query_incr_s4_select_one` | 1 | — | A | S4 fork/merge over a live engine — §6 L6 |
| 32 | `query_incr_sssp_fuzz` | 1 | — | A | slice-7 recursive MIN vs Bellman-Ford |
| 33 | `query_incr_sssp_guard` | 4 | — | A | recursive-aggregate stratification guard |
| 34 | `query_incr_tc_fuzz` | 2 | — | A | slice-5/6 ±edge property fuzz |
| 35 | `query_incr_tc_guard` | 1 | — | A | `incremental_rec` fragment guard (its `rel` is query TEXT, not a `deem` item) |
| 36 | `query_incr_tc_retract` | 1 | — | A | slice-6 mark-based delete-rederive |
| 37 | `query_incr_trace_e2e` | 2 | — | A | S1 trace reification — §6 L1 |
| 38 | `query_interp_smoke` | 4 | — | A | the interpreter's runtime-unique behaviours, by construction |
| 39 | `query_lenient_e2e` | 4 | — | C | LENIENT/erased sources + Null propagation (ADR 0012-queue2 §4a); interp count RE-MEASURED 08-09 = 4 ✔; **C3 RULED WITHDRAWN, see §5** |
| 40 | `query_lenient_null_fuzz_adv` | 3 | — | C | adversarial Null-propagation differential over erased sources; interp count RE-MEASURED 08-09 = 3 ✔; **C3 RULED WITHDRAWN, see §5** |
| 41 | `query_mapping_runtime_e2e` | 2 | `s_engines` | B | dynamic query consuming a STATIC mapping; the static twin survives |
| 42 | `query_metamorphic_adv` | 1 | — | A | 10 metamorphic invariants, engine vs ITSELF — NOT a differential, so nothing is lost: measured GREEN under a total inversion of the engine's ordered compare — §5 C5 |
| 43 | `query_minmax_float_seed_leak` | 1 | `q_min`,`q_max` | B | min/max must return a value FROM THE GROUP |
| 44 | `query_observer_l1` | 2 | — | A | Nous ladder rung 1 — §6 L7 |
| 45 | `query_order_by_float_data_key` | 2 | `q_asc`,`q_desc` | B | float sort-key parity; the differential collapses to one side |
| 46 | `query_parser_robust_advX` | 6 | — | A | adversarial parser probe over `Query::compile` |
| 47 | `query_proto_observer_l0` | 2 | — | A | Nous ladder rung 0 — §6 L7 |
| 48 | `query_rec_agg_batch_e2e` | 3 | `sssp`,`longest` | A | regression for a DYNAMIC executor defect; the static arm is the oracle and duplicates `wql_*` coverage (salvageable) |
| 49 | `query_rtval_ops_e2e` | 0 | — | C | RtVal operator/builtin semantics through `Tpl` — §6 L8 |
| 50 | `query_run_errors_e2e` | 3 | — | A | query errors are values, compile-phase vs run-phase |
| 51 | `query_tail_order_adv` | 2 | 8 deems | B | order/limit/having, POSITIONAL 3-way |
| 52 | `query_tpl_udf_e2e` | 0 | — | C | template/query UDF registry unification — §6 L8 |
| 53 | `query_trama_arith_err_e2e` | 0 | — | C | `Tpl::render` arithmetic errors are values — §6 L8 |
| 54 | `query_trama_dynamic_e2e` | 0 | — | C | dynamic Trama end to end — §6 L8 |
| 55 | `query_trama_typecheck_e2e` | 0 | — | C | the runtime template CHECKER — §6 L8 |
| 56 | `query_tree_source_e2e` | 0 | 12 deems | B | virtual graph sources — **rewritten: every leg is now a `deem` written TWICE, over `&Writ` and over a `dyn_graph_edge_rows` SLICE, so a single-sourced file became a two-producer differential. The two bound anchors (`root`, `start`) became document-independent query anchors (`parent == 0`; seed on `key == "db"`). ONE LOSS, named: leg (f), `Query::incremental_rec` refusing a tree source — its subject IS `bind_source_tree`, so guard and guarded die together** (C4) |
| 57 | `query_tree_source_graph_e2e` | 0 | 14 deems | B | DAG / cycle / leaf-identity / TOM semantics AND the query capabilities over the walk — **rewritten: join, `rel` recursion over a CYCLIC edge set, `order by` and `group by … aggregate` all preserved as slice-sourced deems beside their `&Writ` twins. A `Vec` alone would NOT have replaced them; `DynEdge` + `dyn_graph_edge_rows` is why they survive. 0 interpreter entry points** (C4) |
| 58 | `query_u64_ordw_origin` | 1 | — | C | `ordw` under/over-carry at the aggregate out-name — **BOTH HALVES DISCHARGED**: the under-carry by `tests/logos/pass/wql_domain_static_ordw_origin.logos` (blocks 10s/11s/20s), the over-carry as a REFUSAL WITH ITS GROUND by `tests/logos/fail/wql_cond_branch_types_fail.logos` (`check_cond_branches` names the clause and both columns). ⚠ RE-MEASURED 2026-08-09: the `wql_domain_static_ordw_origin` header still described the over-carry as an ungrounded host-compiler anti-diagnostic and the computed u64 key as impossible — both were true when written and neither is true now; the header is corrected in the same commit |
| 59 | `vfy_nan_key_probe` | 5 | — | C | PROVENANCE of the f64 refusals (which stage refused, with what message) — ⚠ THE ROW WAS UNDER-PRICED. The file also held the ONLY pin on `rt_eq`'s surviving float arm, which its own header named as the thing a future canonicalising 'fix' would break unseen. The provenance half really died with `stdlib/mem/wql/deem/check.logos`; the behaviour half did not, and was re-pinned at row 86 |
| 60 | `wql_agg_avg_bool_value_rule` | 4 | `q_avg` | B | `avg(bool)` VALUE RULE on the one surviving engine (the "three engines" claim died with `Query`). INDEPENDENT ARM LANDED (§8c): `ref_avg_bool` + a second, INTERLEAVED corpus with no hand constants |
| 61 | `wql_domain_carrier_positions` | 25 | — | C | one law: the carrier at EVERY position that computes or compares a column integer. The deleted file lettered FOURTEEN positions; **the enumeration and its verdicts are now written out in §5 C1** rather than left as "the rest". R/B/G by `tests/logos/pass/wql_arith_u64_tower_e2e.logos`; A/C/D/E/F/H/I/M by `tests/logos/pass/wql_domain_static_carrier_positions.logos` (**BUILT 2026-08-09**, the file this row asked for through three rounds); L as a REFUSAL with its ground (`tests/logos/fail/wql_arith_mixed_tower_fail.logos`); J and K were the dynamic tier's OWN positions and go with it |
| 62 | `wql_domain_incr_disagreement` | 9 | — | C K | ⚠ **"THREE DISAGREEMENTS" WAS ALREADY WRONG WHEN THE ROW WAS WRITTEN, RE-MEASURED 2026-08-09 off the pre-deletion file**: blocks 1/1b (`max` over u64) and 2/2b (`sum` over f32) carry CLOSED dates IN THE FILE (2026-08-05, 2026-08-04) and block 4 is a shape floor its own text says is not a type fact, so exactly ONE disagreement was live — 3/3b, an equi-join on an `f64` key. **TRANSCRIBED 2026-08-09** onto `no_join_f64key` (`pass/wql_incr_eligibility_matrix` + `incr_eligibility_gate.sh`), and the transcription CHANGED WHICH PAIR OF TIERS CARRIES IT: the deleted block was DYNAMIC-accepts vs INCREMENTAL-refuses; what is pinned now is STATIC-accepts vs INCREMENTAL-declines. Same fact about the f64 key, different witnesses — see §5 C1 |
| 63 | `wql_domain_runtime_extremes` | 3 | — | C | 18 types round-tripped through the dynamic tier; the static twin `tests/logos/pass/wql_domain_static_extremes.logos` covers all 18 plus i128/u128 — **K DROPPED 2026-08-09**, the file's own header says no block asserts a wrong value any more (the `f32` one closed 2026-08-04) |
| 64 | `wql_domain_runtime_order_a` | 6 | — | C | `order by` — i8/i16/i32/i64/isize/i24; static twin `tests/logos/pass/wql_domain_static_extremes.logos` (its `ord_T` items ask the same permutation of emitted code) — **K DROPPED 2026-08-09**, see below |
| 65 | `wql_domain_runtime_order_b` | 6 | — | C | `order by` — i56/u8/u16/u32/u24/u56; static twin `tests/logos/pass/wql_domain_static_extremes.logos` — **K DROPPED 2026-08-09**, see below |
| 66 | `wql_domain_runtime_order_c` | 6 | — | C | `order by` — u64/usize/f32/f64/bool/str (both defects closed here); static twin `tests/logos/pass/wql_domain_static_extremes.logos` |
| 67 | `wql_domain_u64_order_seams` | 9 | — | C | the three INTERMEDIATE facts of the u64 order fix — **ALL THREE NOW HAVE ARMS**: the SEEDS and the COMPARE at blocks 30s/40s of `tests/logos/pass/wql_domain_static_ordw_origin.logos`, and the PLUMB at `tests/logos/pass/wql_domain_catalog_ord_plumb.logos` (**BUILT **). ⚠ The plumb was recorded as unaskable and that was WRONG, not merely stale: `SchemaCatalog::field_ord_wrap` lives in `stdlib/mem/wql/deem/deem.logos`, survives P5, is `pub`, and its own docstring says it is public so a fixture can pin exactly this. The reason given — that `el_ty_stored_of` is module-private — is true (still `fn`, `stdlib/mem/wql/el.logos`) and was about the STATIC tier's carrier, which is a different question from the one row 67 asked |
| 68 | `wql_engine_source_e2e` | 1 | 4 deems over `&IncrRec` | D | static `deem` whose SOURCE is the engine — §1b |
| 69 | `wql_graph_float_root_vi` | 0 | `root_vi`,`root_kind`,`root_vi_dyn` | B | float-rooted document: static vs dynamic walker — **rewritten onto `dyn_graph_edge_rows` + a slice deem, so the `parent == 0` filter stays a QUERY and not an `if`; 0 interpreter entry points** (C4) |
| 70 | `wql_graph_null_root_row` | 0 | 8 deems | B | root row + **THE WALKER'S ARMS**: one vocabulary, two walkers — rewritten onto `dyn_graph_edges` and then **WIDENED (C4-finish) with THREE container-rooted documents** (map root over a DAG+cycle graph with a TOM and an array child and two equal leaves under different parents; array root; TOM root). Measured: the two-document form stayed GREEN under both a `ts_row`-salt perturbation and a severed `ts_descend` — it never entered `ts_walk`. Now row-for-row parity with `writ_graph_edges` on all three (C4) |
| 71 | `wql_graph_root_id_cross_document` | 0 | 5 deems | B K | ⚠ tripwire recording an OPEN root-id defect — **rewritten: the cross-document join is now a two-SLICE deem over two `dyn_graph_edge_rows` walks, so the defect keeps BOTH binding times after the cut; it is still a JOIN, not a hand comparison** (C4) |
| 72 | `wql_incr_rec_agg_retract_lattice` | 1 | — | A | REGION 4 harvest — lattice head over a recursive rel under retraction; drives the interpreter |
| 73 | `wql_incr_rec_dred_error_window` | 1 | — | A | REGION 5 harvest — partially-applied-retraction window |
| 74 | `wql_incr_retract_two_ways` | 4 | 4 deems + handle | B | the static retract surface, checked three ways |
| 75 | `wql_incr_static_two_ways` | 2 | `q` + handle | B | the static incremental aggregate handle |
| 76 | `wql_mapping_rules_escape_e2e` | 3 | `s_pg` | B | `<M>__rules()` literal pinned byte for byte |
| 77 | `wql_native_graph_e2e` | 1 | 3 deems | B | native object graph as a `deem!` source |
| 78 | `wql_u64_capability_matrix` | 5 | 10 deems | B K | THREE tiers disagree about what they will answer; becomes a two-tier file |
| 79 | `wql_u64_sum_accumulator` | 10 | — | C | the `sum` accumulator seam over u64, both failure directions — static arm BUILT 2026-08-09 (`tests/logos/pass/wql_domain_static_u64_sum_accumulator.logos`) for the two cells nothing else asked; the rest is covered and the coverage claim is RE-DERIVED below, not inherited |
| 80 | `wql_u64_sum_scalar_arith` | 7 | — | C | the scalar-arith seam one level below, one cell per operator — **static arm BUILT 2026-08-09** (`pass/wql_arith_u64_tower_e2e`), see §5 C1 |
| 81 | `wql_value_domain_measured` | 5 | `sg_sel`,`su_order` | B | the value domain across three engines; becomes two |
| 82 | `tests/logos/rtval_domain_gate.sh` | 1 | — | G | §7 |
| 83 | `query_incr_factstore_unit` | 0 | — | A | slice-8 `FactStore` SET semantics + effective-delta emission, WITHOUT the engine — §6 L5 |
| 84 | `query_incr_factstore_epochs` | 0 | — | A | the `FactHistory` epoch-history layer (ADR 0017 P1) — §6 L5 |
| 85 | `query_incr_factstore_float_identity_unit` | 0 | — | A | `FsKey` content identity under the PostgreSQL float ruling — §6 L5 |
| 86 | `query_tpl_float_eq_identity` | 0 | — | A | `rt_eq`'s FLOAT arm at the only position that still reaches it (`Tpl::render`'s `OP_EQ`/`OP_NE`). Written AFTER the cut, because row 59 was priced for its provenance half and its surviving-behaviour half went unpinned — see row 59 |

Totals: **A 39 · B 26 · C 19 · D 1 · G 1** = 86. K flag on 4 files (4, 62, 71, 78).

⚠ **THE K FLAG ON ROWS 63, 64 AND 65 WAS STALE AND IS DROPPED (2026-08-09).** It was
re-derived rather than inherited. `K` means the row's fixture asserts an answer that is KNOWN to be
wrong, beside a fixed-signature arm that fires when the defect closes. Measured, per file:
`tests/logos/pass/wql_domain_runtime_extremes.logos` opens "NO BLOCK HERE ASSERTS A WRONG VALUE ANY
MORE" (its `f32` block closed 2026-08-04); `tests/logos/pass/wql_domain_runtime_order_c.logos` opens
"NO BLOCK IN THIS FILE ASSERTS A WRONG ORDER ANY MORE" (f32 2026-08-04, u64/usize 2026-08-05) — and
that file is row **66**, which was never K-flagged. In `tests/logos/pass/wql_domain_runtime_order_a.logos`
and `tests/logos/pass/wql_domain_runtime_order_b.logos` the string `KNOWN-WRONG` occurs ONLY in the
family-header prose describing the idiom and in the exit-code legend ("+1, on KNOWN-WRONG columns
only"); NO block body carries one, and neither file can: parts a and b hold the signed widths and the
unsigned widths BELOW 64 bits, where the signed compare and the column's own compare agree by
construction. Both defects this family ever carried lived in part **c**. The old totals line
overstated the arc's open defects by three.

⚠ The totals line previously read "A 31 · B 25", and the class column of the table it summarises has
never said that. Counted off the rows at `e53962b6` — before rows 83–85 were added — the table is
**A 32 · B 24**, so the summary was wrong in BOTH directions and had been since the B→A correction
above was applied to the rows and not to the total. This is the third drift found in this file and the
first one found by a machine: §9 FACT 4 now derives these five numbers from the class column and refuses
to let the summary and the rows tell two stories.
(Rows 83–85 have interp count 0 and no `deem` item: they reach the cut through `FactStore`/`FactHistory`
directly, which is exactly why the entry-point grep could not see them.)

⚠ The class column is a judgement over a measured signature (interp count, declared `deem` items,
emitted-handle calls) plus each file's own header block, which every one of the 84 fixtures carries and
states its subject in. It is NOT a full read of 85 files, and §9 does not check it — the pin decides
existence and arithmetic, never a judgement. The B rows in particular still owe the per-fixture
"does what is left still bite" check that no one has done. Rows 11, 13 and 42 have now had that read
(see §5 C5); all three left class C — 11 and 13 because the METHOD was ported into row 12 and measured
to bite there, 42 because it never had an oracle to lose.

---

## 4. What survives on the static side

Named, so the next attempt does not have to re-find them:
`stdlib/mem/wql/` keeps the whole compile path — `stdlib/mem/wql/el.logos` (`el_ty_stored`, `el_ty_stored_of`,
`el_wrap_ord_key`), `params.logos` (`stamp_rel_incr_shape`, `native_use_at`), `rexpr_walk.logos`
(`emit_scc_od_fns`), `writ_graph.logos` (`writ_graph_edges`), `trama_render.logos`,
`stdlib/mem/wql/codegen.logos` (a second file of that basename lives under `tools/`, so this one is written with its path), `lower.logos`, `plan_walker.logos`, `catalog_macro.logos`.
`stdlib/mem/wql/deem/deem.logos` keeps `RtVal`,
`rt_kind`, `rt_eq`, `SchemaCatalog`.

The static emitted surface is `<q>_apply(&mut h, __src, __w, <params>)` / `<q>_retract` /
`<q>_epoch` / `<q>_snapshot` over caller-supplied typed delta rows. There is no presence set, no content
keying, no arena and no journal on that side — which is why `FactStore` (defined in `incr.logos`) has no
static counterpart to move to.

---

## 5. Class-C requirements — what the static tier would have to GAIN

Stated as symbols, so each is a task and not a wish.

**C1 — the value domain in the dynamic tier** (rows 14, 58, 59, 61, 62, 63, 64, 65, 66, 67, 79, 80).
These pin that a column's own type governs comparison, ordering and accumulation at every position.
The static tier already has the type: `el_ty_stored` / `el_ty_stored_of` (`stdlib/mem/wql/el.logos`) and
the wrap key `el_wrap_ord_key`. What was missing is a STATIC fixture family that asks the same question of
emitted code at the same seams — order key, aggregate accumulator, scalar arithmetic inside an aggregate
argument, and the aggregate OUT-NAME's signedness.

⚠ **PART OF C1 WAS NOT A FIXTURE GAP AT ALL, AND THAT IS THE CORRECTION THIS ENTRY NEEDED.** The
paragraph above assumed every C1 cell was a witness the static tier could already produce and simply had
not been asked for. Rows 61 and 80 — the scalar-arithmetic seam over a `u64` column — were not: the
static tier could not compute them. MEASURED (grep over `stdlib/` and `src/`, both spellings): the EL's
unsigned set was `el_addu` / `el_subu` / `el_mulu` only, written for an aggregate ACCUMULATOR, and
`el_divu` / `el_remu` **did not exist anywhere**. Two of the five operators the EL's grammar has had no
unsigned form, `el_arith_ok` returned `ElTy.fits` and therefore refused every `u64` arithmetic node, and
`infer_emit_ty` laundered every arithmetic node to the class representative `i64`, so a computed `u64`
key was refused twice over. **CLOSED 2026-08-09**: `el_arith_tower` / `el_tower_join` / `el_tower_repr`
(stdlib/mem/wql/el.logos) plus `arith_operand_tower` / `arith_node_tower` (stdlib/mem/wql/codegen.logos) give the EL a second integer
tower; `el_divu` / `el_remu` were written; `el_int_op_fn` takes the tower. Witnesses:

* `tests/logos/pass/wql_arith_u64_tower_e2e.logos` — division, remainder, a computed `order by` key, the u64
  overflow / underflow / div-by-zero arms and a `sum` over an arithmetic argument, all at 2^63 and
  2^64−1 where the signed reading gives a **different** answer, with an i64 control block;
* the fail fixture `wql_arith_wide_int_fail` — rewritten to `u128`, the only remaining towerless case (RETIRED 2026-10-03: `u128`/`i128` gained their own checked towers, now `pass/wql_arith_128_tower_e2e`);
* `tests/logos/fail/wql_arith_mixed_tower_fail.logos`, `tests/logos/fail/wql_arith_u64_neg_fail.logos` — the two refusals the
  second tower creates (a node mixing signednesses; unary `-` over an unsigned value);
* `tests/logos/fail/wql_cond_branch_types_fail.logos` — row 58's over-carry half, which reached the HOST
  compiler as `if-expression branches have incompatible types: u64 vs i64` from `sema_expr.cpp`, naming
  neither clause nor column and pointing at a synthesised blob. `check_cond_branches` (stdlib/mem/wql/codegen.logos)
  now refuses first, naming the clause and both columns.

**Row 62 is TRANSCRIBED, not discharged.** Its live `⚠ KNOWN-WRONG` (block 3b: an equi-join on an `f64`
key is accepted by the dynamic and static tiers and refused by the incremental one) had both accepting
halves inside `Query::compile`. The pin now also lives on the pair that survives the cut:
`no_join_f64key` in `tests/logos/pass/wql_incr_eligibility_matrix.logos` (the static batch answers it,
asserted on the group totals) plus the matching `declined` row in the eligibility gate, whose control
was `ok_join` — the same shape, i64 key, EMITTED. It failed-if-fixed, and the FIX LANDED at ADR 0033 I5:
the DBSP circuit keys an f64 column by its canonical bits, so `no_join_f64key` gets a circuit whose
snapshot equals the static batch (asserted in the same fixture), and the eligibility gate was deleted
with the compiled tier. The disagreement is closed: every tier that answers the query agrees.

**THE STATIC-SIBLING TASK LIST, RE-MEASURED 2026-08-09.** This paragraph used to name six wished-for
files. Three of them should never be built and two of the remaining questions turned out to be answered
elsewhere; what was left is one fixture, and it exists. Each verdict below was measured against the
tree, not carried forward:

- `..._static_order_a` / `_b` / `_c` (rows 63–66) — **STRUCK, the question is already answered.**
  `tests/logos/pass/wql_domain_static_extremes.logos` declares twenty `struct S_T` + `pub deem sel_T` +
  `pub deem ord_T` triples — the eighteen types rows 64/65/66 name, plus `i128`/`u128` — and each `ord_T`
  is `select s.id order by s.x` over the same 1,3,0,2 placement the runtime family uses. Three more files
  would each red for a fact that file reds for first, which is noise, not coverage. The citation now
  lives in rows 63–66 where FACT 1 pins it.
- `..._static_u64_sum_accumulator` (row 79) — **BUILT**, `tests/logos/pass/wql_domain_static_u64_sum_accumulator.logos`,
  and it is deliberately small. The inherited claim "largely covered by `wql_agg_wide_int_arg_e2e` blocks
  A/B/C/E" was re-derived block by block: blocks 1/3/4/5 of `tests/logos/pass/wql_u64_sum_accumulator.logos`
  are indeed covered there, block 7 (min/max over u64) by
  `tests/logos/pass/wql_tier_capability_disagreement.logos` block G, and the widths by
  `tests/logos/pass/wql_agg_arg_seam_e2e.logos` — but only at {10, 20, 40}, a total that FITS `u8` and so
  discriminates nothing. The two cells nothing asked are the new file's subject: `order by sum(u64)` (the
  aggregate out-name of `sum` carrying its argument's unsigned claim, with a `max` control and an i64
  twin over the same 64 bits producing the OTHER permutation) and the narrow widths at a total that
  leaves the column (`sum(u8)` of {200,100,0} = 300, `sum(u32)` of {4e9,4e9,0} = 8000000000).
- ⚠ **AND ROW 79's "BOTH FAILURE DIRECTIONS" DOES NOT MEAN WHAT THE SENTENCE SUGGESTS.** The obvious
  static shape for the under-carry — one epoch of {5}, then `<q>_retract` of {9} over a `u64` `sum` —
  returns `Err` and leaves the snapshot at 5, and it is NOT the borrow: MEASURED 2026-08-09 the arm is
  `ElError::RetractAbsent`, and the i64 TWIN of the same call, where 5 − 9 = −4 needs no borrow at all,
  returns `RetractAbsent` too. Retraction refuses any row the accumulator never folded and a sum over
  folded rows cannot exceed the total, so `el_subu`'s borrow is unreachable through that surface — which
  is exactly what `tests/logos/pass/deem_incr_static_retract_e2e.logos` block E and
  `tests/logos/pass/wql_incr_retract_three_ways.logos` F1/F2 already pin BY ARM NAME, with `Underflow`
  named there as the WRONG answer and the borrow asserted at `el_subu` where it lives. Pinning that `Err`
  as "the under-carry" would have recorded a cheap refusal as an expensive one.
- Rows 14, 59 and 61 were the remaining task list. **ALL THREE ARE NOW BUILT** (59 at row 86; 14 and 61
  on 2026-08-09), and their names have moved into their rows, where FACT 1 can see them. A name in this
  paragraph is a REQUIREMENT, not a description, so nothing is left here.

**ROW 61 — THE FOURTEEN POSITIONS, ENUMERATED AND EACH GIVEN A VERDICT (2026-08-09).** The row named "one
law at EVERY position" and the round before this one could only say "the rest". The deleted file's blocks
ARE the enumeration; it was recovered from `e1dd0ac5^` and every verdict below was MEASURED against the
built tree, not read off the old file:

| | position | verdict |
|---|---|---|
| R | aggregate ARGUMENT (the reference) | `tests/logos/pass/wql_arith_u64_tower_e2e.logos` — `summed` |
| A | the WHERE filter | `tests/logos/pass/wql_domain_static_carrier_positions.logos` block A |
| B | the PROJECTION cell | `tests/logos/pass/wql_arith_u64_tower_e2e.logos` — `divd`/`remd`/`plus1`/`minus1`/`dbl` |
| C | the GROUP KEY, computed | `wql_domain_static_carrier_positions` block C |
| D | HAVING over a computed aggregate | `wql_domain_static_carrier_positions` block D |
| E | a TERNARY in a projection | `wql_domain_static_carrier_positions` block E |
| F | a BOOL cell in a projection | `wql_domain_static_carrier_positions` block F |
| G | the SORT KEY | `tests/logos/pass/wql_arith_u64_tower_e2e.logos` — `by_div` |
| H | the JOIN KEY, computed | `wql_domain_static_carrier_positions` block H |
| I | a UDF ARGUMENT | `wql_domain_static_carrier_positions` block I. ⚠ RE-MEASURED: the first probe used a UDF with a `u64` RETURN and was refused, which would have entered this table as "position I is refused" — the refusal is about the RETURN (pinned separately by the fail fixture `wql_udf_wide_int_ret_fail`, RETIRED 2026-10-03 when a UDF result began keeping its declared type — now `pass/wql_udf_wide_ret_e2e`) and says nothing about the argument. With an `i64` return the argument position is ADMITTED and computes unsigned |
| J | the TEMPLATE tier | the dynamic tier's own position; gone with it |
| K | the INCREMENTAL tier | the dynamic tier's own position; gone with it |
| L | the claim is DROPPED where operands disagree | REFUSED — `tests/logos/fail/wql_arith_mixed_tower_fail.logos`, which names both columns and both signednesses |
| M | the bit-exact positions over a COMPUTED key | `wql_domain_static_carrier_positions` block M |

⚠ **AND THE FEASIBILITY OF A/C/D/E/F/H/M WAS A PREDICTION UNTIL IT WAS COMPILED.** The reasoning that
`arith_operand_tower` / `arith_node_tower` (`stdlib/mem/wql/codegen.logos`) are per-NODE and
clause-agnostic, so every clause should reach the u64 tower by one route, is correct — but it was
SOURCE-DERIVED, and a clause with its own type path would have turned this slice into a codegen change
rather than a fixture. It was falsified cheaply first, by compiling all nine candidate spellings in one
throwaway file: EIGHT compiled and answer the unsigned values (I only after the probe was re-asked with an
`i64` return, see its row), and the one that does not is a spelling of E recorded as a gap below.

⚠ **A CAPABILITY GAP MEASURED HERE AND DELIBERATELY NOT PINNED.** `select (s.p > 0 ? s.u : 0u64)` is
REFUSED: `wql!: select: the two branches … have different types — s.u is u64 and 0 is i64`. The message is
well-grounded in form (it names the clause and both operands) and its CONTENT is false about the source —
the literal is written `0u64`. The cause is one asymmetry: `arith_operand_tower` gives an integer literal
`EL_TOW_NONE` — NEUTRAL, taking its partner's tower — while `check_cond_branches` asks `infer_emit_ty`,
which has no neutral-literal rule and answers `i64`. So the ternary lacks the join rule the arithmetic
already has. It is NOT pinned in a `fail/` fixture on purpose: pinning that `.expected` would ratify the
sentence "`0` is `i64`" about a source that says `0u64`, which is the same mistake as pinning a host
anti-diagnostic. The spelling the deleted file actually used was the UNMIXED one (`(s.p ? s.u : s.u)`), so
no capability was withdrawn — this is a new gap and it is stated here rather than asserted anywhere.

**C2 — runtime templates** (rows 49, 52, 53, 54, 55). There is no static substitute and none was ever
designed: `stdlib/mem/wql/trama_render.logos` is the metaprog-side sibling and says so, naming the
`Tpl::compile` runtime as the other half. To keep the capability, `Tpl` / `Tpl::compile` / `Tpl::render`
plus their dependencies (`check_stmts`, `cbinds_new`, `simplify_all`, `chk_err`, `render_stmts`,
`rbinds_new`, `eval_sexpr`, `RBinds`, `Chk`) had to be MOVED out of `eval.logos`/`stdlib/mem/wql/deem/check.logos` into a
template-only module before either file is deleted. That is a port, not a triage. **DONE at `8c5ad0ea`**
— `stdlib/mem/wql/deem/tpl.logos`, plus `eval_sx` (which this list missed; it lived in `exec.logos` and is
the sole `RtVal::Error` → `chk_fail_p` boundary) and `check_expr` / `check_root` / `src_elem_ty` /
`bin_op_name` / `chk_new` / `chk_fail` / `chk_bad` / `chk_fail_p` / `sx_of` / `CB_CAP` / `impl CBinds`.
Rows 49, 52, 53, 54, 55 are therefore no longer C-class losses.

**C3 — lenient / erased sources** (rows 39, 40) — **RULED: WITHDRAWN, and the withdrawal is now PINNED.**
`QEnv::bind_source_erased` and `QEnv::bind_node_erased` (in `deem.logos`, which survives) have no caller
after the cut and no static analogue: a `deem` item's source is a typed slice, so there is nothing to be
lenient about.

*What was measured, 2026-08-09* (each claim re-grepped, since this document is pinned by no gate):

- **The capability is LIVE but TEST-ONLY.** `bind_source_erased` / `bind_node_erased` have ZERO callers in
  `stdlib/` and ZERO in `src/`; the only call sites in the tree are five, in exactly the two fixtures this
  row names — `tests/logos/pass/query_lenient_e2e.logos` and
  `tests/logos/pass/query_lenient_null_fuzz_adv.logos`. So "no caller after the cut" is true, but
  "already dead code" would be FALSE: the cut withdraws a tested capability, not an unused one.
- **Both symbols are ABI-exported** (`abi/logos.abi`: `QEnv__bind_node_erased__f__refmut_QEnv__slice_u8__WAny`,
  `QEnv__bind_source_erased__f__refmut_QEnv__slice_u8__WAny`). Removing the methods is an ABI BREAK —
  authorised, but it must be a deliberate regenerate + version bump, not a side effect of deleting a file.
- **Why no static form exists, and it is two missing features, not a slice.** (i) There is no erased COLUMN:
  `SemaChecker::native_source_spec` stamps every rel column type concretely from the `Src` impl's trait
  args, and `sema_collect.cpp`'s rel-column check refuses any column type that does not implement `Hash`
  (`rel item(v: WAny)` → ``a rel column type must implement `Hash` ``, exit 1). With no `dyn` column there
  is nowhere for the CEL Null table (`docs/spec/deem.md`) to attach. (ii) There is no runtime BY-NAME field
  resolution: field access is typed against the concrete column type.

*The ruling.* CEL-style Null propagation over string-keyed rows is **withdrawn from the language** with the
interpreter. It is not deferred and not "unspecified": a `deem` item whose source parameter carries an
erased Writ slot is now REFUSED at the item, with the ground stated —
`SemaChecker::enrich_deem_params` (`src/compiler/sema_expr.cpp`), predicate `names_erased_writ_slot_`.
Doors: `tests/logos/fail/deem_erased_source_fail.logos` (`&[WAny]`, the `bind_source_erased` shape) and
`tests/logos/fail/deem_erased_node_fail.logos` (`&WAny`, the `bind_node_erased` shape).

⚠ *Why those doors are not the worthless kind.* Before the check both programs ALREADY failed, and neither
refusal was evidence about erasure: `&[WAny]` died at `<metaprog-blob-subst>:1` with `field read: receiver
is not a struct (got &WAny)` — unlocated, grounded in a rule about structs — and `&WAny` died with the
stdlib walker's ``source `t` is not a slice``, a statement about SHAPE that covers `t: &i64` equally. Each
`.expected` therefore pins the LINE of the offending item plus the ground clause (compile-time column
typing; the withdrawn binding named). MEASURED both ways: perturbing the predicate in the compiler reddens
both doors, and so does a perturbation that withdraws the whole `deem` ITEM form — the second is the check
that a broader refusal cannot satisfy them.

*What is NOT claimed (as of the ruling).* The `QEnv` methods and their two pass fixtures were still present;
the ruling stated the disposition and pinned the static tier's answer. Deleting them was P5's own step, with
the ABI bump above.

**C3 CLOSED, 2026-08-09 (TASK 24) — the plumbing is removed, and one sentence above was already stale.**
The two pass fixtures went with the cut (`query_lenient_e2e` / `query_lenient_null_fuzz_adv` are §3 rows 39
and 40, both GONE-FIXTURE), so at the time of this step the erased binds had ZERO callers of ANY kind. What
was removed, and what was proved before removing each piece:

- **Three `QEnv` methods** — `bind_node_erased`, `bind_source_erased`, `bind_source_tree`
  (`stdlib/mem/wql/deem/deem.logos`). Zero non-comment references under `stdlib/`, `tests/`, `src/`, `tools/`;
  every surviving mention is a comment, a fixture header note, or the compiler's own refusal MESSAGE.
- **The kind codes they alone wrote** — `QB_ENODE` / `QB_ESRC` / `QB_TSRC`. Proved by ENUMERATION, not by
  sampling: `deem.logos` has exactly ten `self.kinds[i] =` sites, one per `bind_*` method, and after the
  three removals no site writes any of the three values. The numbers are NOT re-packed.
- **The reader arms in `stdlib/mem/wql/deem/tpl.logos`** — the two `env_val` arms, the three `check_root` arms
  (`QB_ENODE -> CT_DYN`, `QB_ESRC -> CT_DYNSRC`, `QB_TSRC -> CT_TREESRC`), and the CASCADE those two tags
  left behind: `CT_DYNSRC`/`CT_TREESRC` had no other producer, so the collection-edge refusal drops those
  two disjuncts (keeping `CT_ARR`/`CT_SARR`, which the catalog produces), `ct_is_obj` drops `CT_DYNSRC`,
  and the `TStmt::For` arm drops it too.
- ⚠ **`CT_DYN` WAS KEPT, and keeping it is the measured part.** It has a producer INDEPENDENT of erased
  binding — the catalog `FK_ANY` field arm of `check_expr` (a `WAny` column on a strict schema) — so the
  `CT_DYN` field read, the `dyn_op` arithmetic, the ternary arm and the `For` arm's `CT_DYN` branch all
  stay reachable. Deleting them would have been the "reader arm something else can still reach" failure.
- ⚠ **The walker was NOT touched, and that it CANNOT have been is measured, not assumed.**
  `stdlib/mem/wql/deem/graphsrc.logos` names `QEnv` only in comments, `use`s no module that carries it, and its
  entry points `dyn_graph_edges` / `dyn_graph_edge_rows` take a raw `WAny` root (`ts_scan` takes the root
  WORD). `bind_source_tree` was one way IN to that walker under the old engine, not the walker.

*ABI, with the differ CALIBRATED first.* Three exported records go —
`QEnv__bind_node_erased__f__refmut_QEnv__slice_u8__WAny` and its `bind_source_erased` and
`bind_source_tree` twins (`QEnv__bind_edge_rows__…` SURVIVES). Calibration, before trusting any verdict:
`QEnv::bind_edge_rows` was removed IN THE SOURCE, the stdlib rebuilt, and the emitted spec compared with
the committed one — `sym` 12061 → 12060, `--abi-diff` printed exactly that one record as `[BREAKING]` and
exited **1**; the plant was then restored and the tree re-measured clean. So the emitter really does drop a
record when a method leaves, and the differ really does read that as breaking. Version 0.38.0 → **0.39.0**.
⚠ `MIN_SYM` in `scripts/abi-check.sh` sat EXACTLY at 12061 — the post-P5 measurement — so a three-record
removal trips the "this is not a blob" floor. It is lowered to the newly measured 12058 with the reason
recorded there, exactly as P5 lowered it from 12368.

*Adjacent deadness NOT caused by this step, recorded so nobody later credits it here.* `QEnv::bind_edge_rows`
still writes `QB_EDGE`, and `QB_EDGE` has no reader at all — its reader was the `QB_EDGE` arm of
`exec_rexpr`, cut at P5 with `exec.logos`. `CT_TREEROW` likewise has no producer since that same cut. Both
were already dead BEFORE this step and are left in place; folding them in would have let a later reader
believe the erased-bind removal killed them.

**C4 — the dynamic graph walker** (rows 56, 57, and the loss half of B rows 6, 69, 70, 71).
**DISCHARGED 2026-08-09 in two rounds — and the requirement as originally written was WRONG, so it is
restated here rather than ticked off.** The graph vocabulary (parent, key, idx, child, kind, tag, vi, vs) is
declared ONE vocabulary across binding times with exactly two implementations — `ts_scan` and
`writ_graph_edges`. Delete one and the parity claim is unfalsifiable.

What the old text asked for — "move `ts_scan` (and `QB_TSRC` / `CT_TREESRC` handling) into a source module
independent of the executor" — was insufficient AND partly already true, both measured:

* `QB_TSRC` (`deem.logos`, `const QB_TSRC`) and `QEnv::bind_source_tree` were ALREADY in the surviving
  file; nothing about them needed moving. `CT_TREESRC` appears only in type-checking (`stdlib/mem/wql/deem/check.logos`,
  `tpl.logos`) and never in the walker.
* Moving the FUNCTION would have saved nothing. `ts_scan`'s only caller is the `RExpr::Scan` /`QB_TSRC`
  arm of `exec_rexpr` (`exec.logos`, cut), and every one of the six fixtures reached it through
  `bind_source_tree` + `Query::compile`/`Query::run` — `Query` is in `query.logos`, also cut. The parity
  claim was held by the INTERPRETER, not by the walker. **Measured** by severing that arm
  (`return rs_new();` in place of the `ts_scan` call) on the ported tree: five of the six fixtures went
  red and only the rewritten one stayed green.

DONE: `ts_scan` and its closure (`ts_edge_row`, `ts_row`, `ts_descend`, `ts_walk`, `ts_is_container`,
`ts_kind`, `TS_NCOLS`, `es_scan` — which came BACK in the second round, see (3) below — plus
`RowSet`/`rs_new`/`RS_VARS` and `h_step`) moved byte-identically
out of `exec.logos` into `stdlib/mem/wql/deem/graphsrc.logos`, which is NOT in the cut, and a public entry
point `dyn_graph_edges(root: WAny, scratch: &Writ) -> Vec<WritEdgeRow>` was added there — the same row
type `writ_graph_edges` returns, so the two producers compare directly with no query engine between them.
Row 70 (`wql_graph_null_root_row`, the fixture that pins all EIGHT columns on two documents) was rewritten
onto it and survives the cut.

**C4 FINISHED 2026-08-09 (second round). Three things landed, and the first is the one that mattered.**

**(1) THE ROUTE WAS ONE ROW WIDE, AND THAT WAS MEASURED, NOT SUSPECTED.** Row 70 — the fixture the first
round rewrote and called the surviving parity claim — binds two documents whose roots are a NEVER-SET
(null) root and `d2.int(7)`. Both are NON-CONTAINERS, so `ts_walk` takes no arm at all: `ts_row` is never
called, `ts_descend` is never called, and the only row on either side is the virtual root edge `ts_scan`
emits directly. Every arm of the walker (`is_map` / `is_array` / `is_tinymap`), the `seen` expansion-once
set and the leaf-id salt were sensed ONLY by rows 56 and 57, which reach the walker through
`Query`/`bind_source_tree` and die in P5. The cut would have left the surviving walker's whole body
unsensored behind a file that calls itself the parity fixture.

Row 70 is now WIDENED with three container-rooted documents — a MAP root over a hand-built object graph
(a shared child reached from two parents, a `back` edge closing a cycle, a TOM child with SPARSE key
codes 0/3, an array child, and two EQUAL scalar leaves under DIFFERENT parents), an ARRAY root, and a TOM
root — each asserted against hand-derived facts AND row-for-row against `writ_graph_edges` on all eight
columns.

**Proved by perturbing the ENGINE where the thing lives** (`stdlib/mem/wql/deem/graphsrc.logos`), predicting
the code, and reverting. Before the widening BOTH of the first two left row 70 green:

| perturbation | row 70 | row 57 | row 56 | rows 6/69/71 |
|---|---|---|---|---|
| `ts_row` passes a constant parent word instead of `parent.raw()` | 112 (parity, `parent`) | 4 | 25 | green |
| the FNV SALT alone: `h_step(hh, parent_word)` → `h_step(hh, 0)` | 115 (parity, `child`) | 7 | 31 | green |
| `ts_descend` severed (`if true { return; }`) | 100 (15 rows → 5) | 2 | 3 | green |

Rows 6/69/71 staying green is not a hole: all three bind NON-container roots, whose single leaf id is the
root fold FNV(0,0) — invariant under a parent word that is already 0. They sense the ROOT ROW, which is a
different claim, and row 70 now senses the walk.

**(2) ALL FIVE REMAINING FIXTURES REWRITTEN, WITH ONE NAMED LOSS.** Rows 6, 69 and 71 drop onto
`dyn_graph_edge_rows` + slice deems (no join loss; row 71's cross-document join stays a JOIN, over two
slices). Rows 56 and 57 were the hard pair — they exercise joins, `rel` RECURSION over a cyclic edge set,
`order by` and `group by … aggregate` OVER the walk, and a `Vec<WritEdgeRow>` does not provide any of
that. It does now: `pub struct DynEdge` + `pub fn dyn_graph_edge_rows` (graphsrc.logos) give the walk
NAMED columns, which is what a `&[T]` deem source resolves against, so every one of those capabilities is
preserved as a static deem over the materialized walk — written BESIDE its `&Writ` twin, which turns two
single-sourced class-C files into two-producer differentials. Two runtime-bound anchors
(`bind_i64("root", …)`, `bind_i64("start", db_h)`) became document-INDEPENDENT query anchors
(`where parent == 0`; seed the recursion on `key == "db"`), which is strictly better than what they
replaced.

⚠ **THE ONE LOSS, named rather than dropped:** row 56 leg (f) asserted that `Query::incremental_rec`
REFUSES a tree source with a named error ("tree source", `incr_rec.logos` / `incr.logos`). That refusal's
SUBJECT is `bind_source_tree` itself, an API of `query.logos`. After P5 there is no virtual-source binding
to refuse, so the guard and the thing it guards are deleted together — the assertion has no caller, not
merely no route. It was NOT carried forward onto a slice source, because a slice IS materialized and
"virtual, no delta capture" would be a false statement about it.

**(3) `es_scan` WAS NOT A PRESERVED CAPABILITY, AND IS NO LONGER FILED AS ONE.** It came across with the
ts_* family because it shares their `RowSet` shape, but it walks nothing — it re-reads rows a caller
already materialized, out of a word bound by `QEnv::bind_edge_rows`. Its sole caller in the repo is the
`QB_EDGE` arm of `exec_rexpr`. Post-cut it would have been an unreachable, unsensored function inside the
SURVIVING file. **Moved back into `exec.logos`, beside its caller, so it dies with the query engine.**
`RowSet`/`rs_new`/`RS_VARS` stay in `graphsrc.logos`: every external consumer of theirs is also in
`exec.logos`, so post-cut they are `ts_scan`'s private accumulator (`dyn_graph_edges` projects out of one)
— internal machinery, not a capability, and correctly unexported. `h_step` is the genuine exception:
`incr.logos` and `incr_rec.logos` both call it and both survive.

**C5 — the fuzz method** (rows 11, 13, 42). ⚠ **REWRITTEN at `e53962b6`, and the old paragraph was wrong
about which side the interpreter is on.** It read: "all three generate query TEXT at runtime; a macro
cannot be generated at runtime, so the static tier can only fuzz DATA over fixed shapes — which is what
`query_diff_static` does, and it is strictly weaker". That sentence treats the interpreter as the
second opinion these fixtures would lose. It is not. Read at the COMPARISON SITE — the only place the
question is decidable — the interpreter is the SUBJECT in all three, and the three are not one class.

**Rows 11 and 13 have a real, INDEPENDENT oracle, and it is not the interpreter.**
`query_diff_fuzz` compares at one site, `rows_eq(&mut want, &mut got, ncol)`: `got` comes from
`Query::compile` + `q.run` (the subject), `want` from nested loops written IN THE FIXTURE
(`rowget`, `contains`, `cmp`, `nrows_of`, `rows_sort`, `row_lt`) that call nothing from `logos.mem.deem`
or `logos.std.wql`. `query_diff_str_adv` has the same shape at eight sites (`strv_ms_eq`, `i64ms_eq`,
`pair_ms_eq`, `strv_seq_eq`) over its own byte-wise `str_cmp`/`str_eq`. Deleting the interpreter removes
the THING UNDER TEST; the oracle is fixture-local source text and survives untouched.

**Row 42 has no independent oracle at all — by its own construction.** `query_metamorphic_adv` compares
`rows_eq(&mut got1, &mut got2, ncol)` where BOTH sides are `Query::compile` + `q.run`, and its header
says so: "Instead of an independent oracle, this probe runs the engine against ITSELF under
semantics-preserving transforms". Under this repo's own rule — an oracle that shares the algorithm is not
an oracle — it is a SELF-CONSISTENCY probe, not a differential, and calling it one in the loss ledger
prices it wrong.

**MEASURED, by control revert.** Two perturbations of the ENGINE, each reverted; predictions stated
before running.
* Control 1 — reverse the total order in `rt_cmp` (`stdlib/mem/wql/deem/exec.logos`), the executor's
  comparison fold. Predicted RED for rows 11 and 13, GREEN for row 42.
  RESULT: `query_diff_str_adv` RED, `query_metamorphic_adv` GREEN — and `query_diff_fuzz` and
  `query_diff_static` GREEN, which was WRONG and is the useful part: a scalar `where a < b` in the
  dynamic tier does not go through `rt_cmp` at all. It is decided in `eval_sexpr`'s ordered-compare arm
  (then in `eval.logos`, since ported to `stdlib/mem/wql/deem/tpl.logos`), a DIFFERENT fold; `rt_cmp` serves `order by` and the min/max
  accumulators, which is why only the fixture with an `order by` template noticed. A control that
  perturbs a fold the subject never reaches is a control that changes nothing.
* Control 2 — reverse the ordered compare where scalar comparison actually lives: the four
  `OP_LT/OP_LE/OP_GT/OP_GE` returns of `eval_sexpr`, one site, uniform over str/int/f64.
  Predicted RED for 11, 13 and 12 (`query_diff_static`, whose dynamic arm is one of three), GREEN for 42.
  RESULT, exactly as predicted: `query_diff_fuzz` RED (exit **47**), `query_diff_static` RED,
  `query_diff_str_adv` RED, `query_metamorphic_adv` **GREEN**.
  Row 42 is blind to a TOTAL INVERSION of every ordered comparison the engine makes, because both of its
  sides make it. That is the measurement; it is not an inference from reading.

⇒ **What C5 actually requires is not a replacement oracle.** For rows 11 and 13 the METHOD survives the
deletion and only the HARNESS dies: an independent naive evaluator, over fuzzed data, versus a subject
that must now be `deem`-emitted code instead of runtime-compiled text. And the shape space is finite and
small — measured, `query_diff_fuzz` has 10 templates (`rng.upto(10i64)`, 9 `if tmpl ==` arms + the
trailing else) over 3 column indices and 6 comparison operators, and `query_diff_str_adv` has 9. Ten
`deem` items written out longhand is not "a compile-time fuzzer"; it is enumeration, and the old
paragraph's premise ("a macro cannot be generated at runtime", therefore the method is unreachable) does
not follow from it. `query_diff_static` is the existing instance of exactly this and is weaker only in
the dimensions nobody has added yet — the string column, and shape count.
For row 42 the requirement is ZERO: seven of its ten invariants (T0–T3, T7–T9) permute or duplicate
DATA and need no query text at all, so they port to fixed shapes as they stand; the other three
(T4/T5/T6 — `&&`, `||`, join commutativity) need two spellings of one query, which over a fixed shape
set is two `deem` items instead of one. Nothing about row 42 needs a runtime compiler. It needs a second
opinion, which it has never had.

Requirement, restated: (a) add the string dimension to `query_diff_static` and raise its shape count to
the ten `query_diff_fuzz` enumerates, keeping the fixture-local naive oracle — that discharges rows 11
and 13 as a HARNESS port; (b) re-file row 42, which is a self-consistency probe whose deletion loses no
oracle, and if the metamorphic method is wanted statically, write it against fixed shapes where it costs
nothing. Neither of these is the "metaprog-time shape generator" the old paragraph asked for.

### 5.C5b — BUILT, and the per-fold control the previous round got wrong

(a) is now built rather than argued. `tests/logos/pass/query_diff_static.logos` carries TEN shapes:
the six numeric ones it already had (`sf`/`sj`/`sa`/`sg`/`sm`/`sd`, exit codes 40–45), plus four STRING
shapes (`ss_lt`/`ss_join`/`ss_grp`/`ss_ord`, exit codes 46–49) that run FIRST, in a loop of their own,
with **no dynamic arm at all** — they are already in post-cut form. The string pool is
`query_diff_str_adv`'s: the empty string, the prefix chain `a`/`aa`/`aaa`, `B` (byte 66) against `a`
(byte 97) so byte order and case order disagree, plus a per-iteration pool SPAN that forces collisions,
duplicate keys and empty sources. The fuzzed string LITERAL survives as a fuzzed dimension without one
`deem` item per pool entry by being a typed `str` PARAM (`ss_lt(a: &[SS], q: str)`), the
`wql_typed_params_e2e` spelling.

**The oracle is `b_cmp`, a byte loop over `str_byte_at` written in the fixture — deliberately NOT
`str_cmp`.** Sema lowers the emitted engine's `str` relationals to `logos.lang.str::str_cmp`, so an
oracle that called it would share the exact fold under test in the very dimension being added. Control 6
below is the measurement of that, not an assurance.

**THE STATIC TIER HAS FOUR COMPARE FOLDS, NOT ONE.** This is why Control 1 of the previous round
("reverse `rt_cmp`") changed nothing for the static side, and why one perturbation cannot control this
fixture. Each string shape is aimed at one fold, and each fold was perturbed on its own, in the ENGINE,
with the exit code PREDICTED BEFORE THE RUN and the edit reverted afterwards. The fixture stops at its
first disagreement and the string loop runs first, so the exit code names the shape — a control that
reddens a fold the shape never reaches would show up as the WRONG code, not as a pass.

(Deliberately NOT a markdown table: §9's reader treats every table row in this file as a census row.)

```control
#  perturbation (in the ENGINE, reverted after)                         predicted   measured
1  emit_binop  (stdlib/mem/wql/codegen.logos): OP_LT <-> OP_GT          46          46
2  emit_binop: OP_GE -> " < " only                                      40          40
3  the JS_HASH build insert in build_phase_frag                         47          47
   (stdlib/mem/wql/rexpr_walk.logos) pushes payload 0i64, not the row
4  the batch group fold's key match in rexpr_walk.logos:                48          48
   `__g_key.get(__s) == __k` -> `!=`
5  sort_perm_frag (rexpr_walk.logos) ascending comparator: `>` -> `<`   49          49
6  str_cmp (stdlib/lang/str/str.logos) totally inverted                 RED, 46|49  46
```

Read the rows against each other. Control 1 reddens the `str` ordered compare and NOT the join, group or
order-by shapes — `emit_binop` is not where an equi-join decides equality, which is the mistake the
earlier `rt_cmp` control made in the dynamic tier. Control 2 reddens a numeric shape while all four
string shapes pass, so the codes discriminate and the string loop is not merely being skipped. Control 3
is the fold `emit_binop` cannot reach: the join's answer comes from a HashMap built by `build_phase_frag`
and probed through `bucket_lookup_frag`. Control 4 is the group key, Control 5 the sort key — three folds
that a single inversion of the scalar comparator leaves untouched.

**Control 6 is the oracle-independence measurement.** `str_cmp` is the function every `str` relational
in the emitted engine is lowered to. If the fixture's naive arm called it — as `query_diff_str_adv`'s
`s_lt` does — both sides of the comparison would move together under a total inversion and the fixture
would stay GREEN, exactly the way row 42 stayed green under Control 2 of the previous round. It went RED
at 46. The oracle did not move with the engine, in the one dimension where sharing was most likely.

⇒ Rows 11 and 13 leave class C for **A**. Their subject is the interpreter (measured at the comparison
site, above); their METHOD — fuzzed data against a fixture-local naive evaluator — now exists on the
static side and is measured to bite there, per fold. Row 12 stays class B and is the file that carries it.

(b) **Row 42 is re-filed C → A.** Both sides of its comparison site
`rows_eq(&mut got1, &mut got2, ncol)` are `Query::compile` + `q.run`, and Control 2 of the previous round
— inverting the four `OP_LT/OP_LE/OP_GT/OP_GE` returns of `eval_sexpr`, i.e. every ordered comparison the
engine makes — left it **GREEN** while rows 11, 12 and 13 all went RED. A fixture that cannot see a total
inversion of the operation it is exercising is not losing an oracle when its subject is deleted, because
it never had one. Class C prices a LOSS; there is none here. ⚠ This letter is a JUDGEMENT and §9's pin
does not check it (§9 says so explicitly); the control revert above is the argument, quoted so a reader
can disagree with it on evidence.

---

## 6. THE LOSS LEDGER — what the tree gives up if P5 proceeds anyway

Victor decides this. Each entry is a shipped capability with no static counterpart today.

* **L1 — trace reification** (ADR 0015 §1, invariant I1). `IncrRec` recording `TraceStep`/`TraceEpoch`
  about its own evaluation. Witness: `query_incr_trace_e2e`.
* **L2 — budgeted / anytime fixpoint** (§3). `set_budget_steps`/`set_budget_ns`, `TruncatedTail`,
  resume-from-watermark. Witness: `query_incr_budget_e2e`.
* **L3 — control atoms + journal + I2 boundary** (§4). Witness: `query_incr_ctl_journal_e2e`.
* **L4 — R4 provenance / `IncrRec::explain`** — witness-chain reconstruction. Witness: `query_incr_prov_e2e`. RESTORED on the circuit path (ADR 0033 I9): `explain_<rel>` on `<Q>Circuit`, witness `deem_circuit_explain_e2e`.
* **L5 — `FactStore` / `FactHistory`**: content-keyed presence set, `take_delta`, the append-only journal
  and `replay_fresh`. `stdlib/lcm/deem/facthistory.logos` goes with it. Witnesses:
  `query_incr_factstore_e2e_{join,rec}`, `query_incr_journal_replay`.
* **L6 — S4 assumption branches** (`select_one` fork/merge over a live engine, law I4).
  Witness: `query_incr_s4_select_one`.
* **L7 — the Nous observer ladder rungs 0 and 1.** Both are built on IncrRec's budget cut + trace +
  control atoms; L1's "action" is a control atom whose argument is the derived pending count. Witnesses:
  `query_proto_observer_l0`, `query_observer_l1`. This is the entry that is not a database feature.
* **L8 — the runtime template engine** (`Tpl`), ADR 0011 / ADR 0012-queue2 §§2,3,6,7. §5 C2.
* **L9 — the engine as a `deem!` source** (ADR 0016 M5 case S): the `EngineState` trait,
  `<p>_trace`/`_epochs`/`_tail`/`_controls`. §1b.
* **L10 — runtime query compilation itself**: `Query::compile` over TEXT, re-entrancy over different
  envs, runtime join-tier dispatch, runtime `rel` fixpoint (`query_interp_smoke` enumerates exactly this),
  lenient/erased binding (§5 C3), and the ORACLE role the interpreter plays for the static tier in the
  **24** class-B differentials — after the cut, 24 fixtures lose their second opinion. (25 was the old
  totals line; the class column says 24. §9 FACT 4 now keeps this number and the table together.)
  ⚠ Read §5 C5 before pricing this entry: in the three fixtures that were examined row by row, the
  interpreter is the SUBJECT and not the oracle, and in one of them there is no independent oracle at
  all. "Loses its second opinion" is a claim about a comparison site, and it has to be checked per
  fixture at the comparison site — the B rows still owe exactly that read (§8). Row 12 has now had it
  and answers in the other direction too: its four STRING shapes never had a dynamic arm, and six
  engine-side control reverts (§5.C5b) show the static tier is differentially tested per fold without
  one.
* **L11 — the DRed harvest fixtures** (`deem_dred_phases23_spec`, `wql_incr_rec_agg_retract_lattice`,
  `wql_incr_rec_dred_error_window`). ⚠ These were written to preserve knowledge THROUGH P5 and they do
  not: each drives `Query::compile` + `incremental_rec`, so each dies with its subject. Harvest by fixture
  does not survive the deletion of what it harvests — only harvest by static re-implementation does.

---

## 7. Gates that move, and must be RE-PINNED (never weakened)

* `tests/logos/rtval_domain_gate.sh` (`logos_09_rtval_domain`, `tier_commit`, registered in
  `tests/logos/CMakeLists.txt`) globs `*.logos` in `stdlib/mem/wql/deem` and asserts three hard constants:
  `WANT_VARIANTS="B Error F I Node Null S"`, and two counts that MOVED WITH THE CUT and were
  re-measured rather than relaxed: `WANT_MATCH_SITES` 27 → **16**, `WANT_KIND_CALLS` 27 → **22**.
  The sites did not become unchecked — the files holding them were deleted. `rt_cmp`, one of the
  two i32-code branchers item 3 of that gate names, lived in `exec.logos` and is gone; `rt_eq`
  remains and its defect is unchanged. The gate's header sentence ("`RtVal` is the value of BOTH
  the dynamic query engine and the incremental one") was REWRITTEN in the same commit, because
  `RtVal`'s consumers are now the runtime template engine and the graph walker.
  ⚠ The crude per-LINE count first recorded here (eval 11, exec 2, query 1, deem 4) UNDERCOUNTS: by
  OCCURRENCE it is eval **20**, exec **4**, query **1**, deem **4** — 25 of 29 inside the cut, so the
  conclusion holds a fortiori.
  **MEASURED that the gate bites** (verification pass): one extra `rt_kind(` call site planted in
  `deem.logos` (`fn __probe_kind_site`) turned `logos_09_rtval_domain` red with
  `the rt_kind i32-CODE dispatch surface moved: 28 call site(s)`, ctest exit **8**; reverting restored
  green. The gate reads SOURCE TEXT, so it reds with no rebuild — it will red on the cut and must be
  re-measured and re-stated, with the header sentence ("`RtVal` is the value of BOTH the dynamic query engine and the
  incremental one") rewritten, because it stops being true. `tests/logos/rtval_fallback.ledger` is
  currently empty by design and its `deleted-by` discipline applies here.
* `tests/logos/abi_closure_gate.sh` — built on the derived closure that gives
  `type logos.mem.deem.RtVal` a record; `is_deem_api_type` in `src/compiler/emit_module.cpp` names five
  types by hand — `Query`, `SchemaCatalog`, `QEnv`, `QRows`, `QError` — and TWO of them (`Query`, `QRows`)
  cease to exist. ANSWERED (verification pass, by reading `is_deem_api_type` / `is_deem_internal_type`):
  it is a pure `std::string_view` comparison used as an EXCLUSION predicate — no lookup, so a name that
  no longer resolves is silently DEAD, not an error. The consequence is that the derived closure
  `deem_abi_admitted` starts from a two-thirds-alive seed and SHRINKS, dropping every spec record that
  was admitted only because `Query`/`QRows` named it. That reads as record REMOVAL, so `abi-check.sh`
  will report BREAKING and demand a deliberate bump — the gate bites, but only after the deletion.
* Every deleted fixture has a matching `add_test` entry in `tests/logos/CMakeLists.txt`; the registry
  count (`ctest -N`, 6950 all / 3267 `-LE imported` at `9ebb6110`) must be PREDICTED before the cut and
  compared after — a test that silently stops existing is the failure mode this repo has already met.
  ⚠ RE-MEASURED at `e53962b6`: still **6950 / 3267** (the four C1 fixtures below were added on top of
  that and take it to 6954 / 3271). A round brief circulating "6951 / 3268" does not describe this tree;
  the number was re-derived here by moving the new fixtures aside, re-running `cmake -S . -B build`, and
  counting — not by trusting either the brief or this file.

---

## 7b. Verification pass — what an adversarial re-measure CONFIRMED

Re-measured independently at `8cf79102` (build green, clang-20, `LOGOS_EMIT_SHARDS=8`):

* Every sole-definition row of §1a: confirmed by `grep -rnE '^(pub )?(fn|struct) …' stdlib/`. Call counts
  44 / 25 confirmed. `Query { … }` constructed at exactly one site, in `query.logos`'s `Query::compile`.
* §2 arithmetic AT `8cf79102`: 1672+1472+606+963 = 4713 (P5 as written), +1978+1466+92+514 = **8763**.
  Confirmed AT THAT TREE and SUPERSEDED at `8c5ad0ea`: the template port shrank `stdlib/mem/wql/deem/check.logos` to 974 and
  `exec.logos` to 1450 and deleted `eval.logos` (606 → gone), so the four-file cut is 974+1450+963 =
  **3387** and the whole-tier cut is +1978+1466+92+514 = **7437**. §2 carries the current table.
* The three DRed harvest fixtures: `deem_dred_phases23_spec`, `wql_incr_rec_agg_retract_lattice`,
  `wql_incr_rec_dred_error_window` each declare ZERO `deem` items and each reaches `Query::compile` +
  `q.incremental_rec(&env)`. L11 stands: harvest by fixture does not survive.
* The B→A correction: all eleven have zero `deem` declarations; every `_apply(` hit in them is a local
  `src_apply`/`nasty_apply`/`edge_apply`. Confirmed — the `_apply(` grep was indeed a false signal.
* Row 48 `query_rec_agg_batch_e2e` is the one row filed A while HAVING a static arm (`sssp`, `longest`),
  which by this file's own class definitions is B. The A verdict survives on the merits, not the rule:
  the static half is duplicated by `wql_rel_sssp_e2e` and `wql_rel_widest_path_e2e` (both interp-free,
  both carrying an independent Bellman-Ford / bottleneck oracle) and the cycle case by
  `wql_rel_neg_cycle_abort`.
* Rows 23/33/35 (`query_incr_guard`, `query_incr_sssp_guard`, `query_incr_tc_guard`) guard the DYNAMIC
  entry points and return `Result::Err` values; the static tier keeps its own door for the same rule
  (`tests/logos/fail/wql_rel_agg_group_cycle_fail.logos`). A is correct.
* Registry AT `8cf79102`, historical: `ctest -N` 6950 all / 3267 `-LE imported` / 29 `-L '^tier_commit$'`.
  This is the sentence that went stale; today's numbers are §9's, and they are checked.
  `git diff --stat 9ebb6110 8cf79102 -- stdlib src tests tools abi scripts` is EMPTY, so no emitted
  symbol can have moved; absolute baseline recorded for the next attempt — `wql_rel_sssp_e2e` (rel)
  155 defined symbols, `wql_aggregate_e2e` (non-rel) 283.
* `scripts/abi-check.sh` RC **0**, `VERDICT: ABI-PRESERVING`, sym 12695 / type 365 / vtable 115 /
  schema 2 identical to the `origin/main` base; `abi/logos.abi` correctly NOT regenerated. L1 and L2
  green (691/691, 1890/1890).

## 8. Not measured here

* `scripts/abi-check.sh` was not run: nothing was edited, so its verdict would be about the unmodified
  tree and would say nothing about the deletion.
* The dead residue INSIDE `deem.logos` after the cut (which of its ~40 functions lose every caller).
* Whether each class-B remainder still bites once its interpreter arm is gone — per fixture, by breaking
  it and predicting the exit code. This is the largest piece of work the next attempt owes.
* Build/L4 impact of the cut: no branch of this repo has ever compiled without these files.
* ⚠ THE C2 PORT WAS NOT IN THE TREE THIS SECTION WAS WRITTEN AGAINST. At `e53962b6` `eval.logos` still existed (606 lines,
  `Tpl` inside it) and no template-only module exists beside it; §1c, §2 and §5 C2 describe THAT tree and were
  re-measured against it. If the template port lands, `logos_00_census_pin` goes red on the bare name
  `eval.logos` the moment the file disappears — that red is the pin working, and the repair is to rewrite
  §1c/§2/§5 C2 in the same commit rather than to touch the gate.
* Rows 11, 13 and 42 have now had the per-fixture read §8 asks for, at the comparison site and with two
  control reverts (§5 C5). The other 22 class-B rows and the remaining class-C rows have not.
  ⚠ SUPERSEDED IN PART by §8b: thirteen more class-B rows have now had that read, with four control
  reverts. What remains unread is nine class-B rows and the class-C rows.

---

## 8b. Thirteen class-B rows read at the comparison site — 2026-08-09

Rows 1, 12, 16, 43 and nine others (`tests/logos/pass/adv_rec_tc.logos`,
`tests/logos/pass/deem_dred_od_rw_split.logos`, `tests/logos/pass/deem_incr_diff_harness.logos`,
`tests/logos/pass/deem_incr_static_retract_e2e.logos`, `tests/logos/pass/derive_graph_source_root_row.logos`,
`tests/logos/pass/query_agg_sum_overflow_e2e.logos`, `tests/logos/pass/query_diff_err_e2e.logos`,
`tests/logos/pass/query_diff_static.logos`, `tests/logos/pass/query_f64_avg_nan_fuzz.logos`,
`tests/logos/pass/query_f64_agg_hand_derived.logos`, `tests/logos/pass/query_mapping_runtime_e2e.logos`,
`tests/logos/pass/query_minmax_float_seed_leak.logos`,
`tests/logos/pass/query_order_by_float_data_key.logos`). Verdicts live in each file's header; the
measurements are here.

FOUR CONTROL REVERTS, each at the function where the decision LIVES, never at a call site. Archives
dropped and the stdlib rebuilt for each; every fixture below was run on the same build as its claim.

| control (file · edit) | predicted | measured |
|---|---|---|
| `stdlib/lang/str/str.logos` · `str_cmp` returns the opposite sign, `str_eq` untouched | `query_diff_static` red 46 or 49 | **46** (shape 6, the ordered `str` compare); numeric shapes silent |
| `stdlib/mem/wql/rexpr_walk.logos` · `emit_scc_fn`'s emitted `if #(exitc) { break; }` made unconditional | `adv_rec_tc` red 10 | **10**; also `deem_dred_od_rw_split` **64** and `query_mapping_runtime_e2e` **4** |
| `stdlib/lang/num/float.logos` · `f64_data_key` returns `0` for every input | `query_minmax_float_seed_leak` red | **exit 0 — GREEN, blind**, at `a4028326`; **10** after the repair below |
| `stdlib/lang/num/float.logos` · `f64_data_key` returns `0 - f64_total_key(x)` (injective, order-reversed) | separates the old and new oracle arms of `query_f64_avg_nan_fuzz` | **it does not**: 18 both ways |

WHAT THE MEASUREMENTS SAY, beyond pass/fail.

1. **The str hazard was avoided and the avoidance is now measured.** `query_diff_static`'s oracle is
   `b_cmp`, a byte loop over `str_byte_at`; inverting `str_cmp` moved the ENGINE and not the oracle.
   That is what independence looks like when it is measured.
2. **The float hazard was NOT avoided, in one file, and it was fatal there.**
   `query_minmax_float_seed_leak` wrote its expectations as constants — correctly — and then compared
   them with `f64_data_key(got) != f64_data_key(want)`, the engine's own comparator. A key that
   collapses every float to one value does not make the two sides agree on a wrong answer; it destroys
   the comparison, and the fixture went green over an engine answering `min` over `{ NaN, 1.0 }` with
   NaN. Repaired in-file with two arms that reach no stdlib order at all (`pg_eq`, `same_bits`).
3. **A control that fails to separate is still a measurement.** The order-reversed key was run
   specifically to show that `query_f64_avg_nan_fuzz`'s old min/max oracle shared the engine's ranking.
   It reds both versions at 18, because that file compares BIT PATTERNS and a mis-ordered fold stops
   displacing its seed — so it answers a value in no row, which any row-returning oracle contradicts.
   The sharing was real; the hole was not. The rewrite stands as a dependency removal, not as a repair,
   and its header says exactly that.
4. **The strongest surviving oracle in the thirteen is `adv_rec_tc`**: mutual recursion with an
   INDEPENDENT fixpoint (`naive_odd`) on the other side.
5. **`query_metamorphic_adv`'s failure mode did not recur here.** No fixture in the thirteen compares
   the emitted engine with itself. Two compare BATCH against INCREMENTAL — `deem_incr_diff_harness`
   check 23, `deem_incr_static_retract_e2e` codes 38/39 — and both say in their own headers that those
   are law evaluators over one emitter, not oracles.
6. **`query_mapping_runtime_e2e` lost its subject, not just its arm.** It was a PARITY test between
   `Query::compile_with_mapping` and the static twin; `Query` is gone, so there is ONE consumer and the
   question "do the two agree" is dead. No oracle was manufactured for it.
7. **`deem_dred_od_rw_split` is still a differential** (arm A against `automaton_od`, a closed form
   written in the file) but only on one tier; its checks 22/23/24 are lost, as its header states. Its
   controls belong to the DRed slice and were not re-run here.

⚠ NOT MEASURED, and owed: `logos_09_layout_engine_agreement` (`tier_full`) was not run for this slice.
Nothing here changes a stdlib type or instantiation count — the only stdlib edits were control reverts,
all restored — so it is expected to be unmoved, and that is a prediction, not a measurement.

---

## 8c. Row 60 — the independent arm that was owed, BUILT — 2026-08-10

Scope of this section: **row 60 only** (`tests/logos/pass/wql_agg_avg_bool_value_rule.logos`). The other
five fixtures of that slice (rows 51, 70 and the graph rows) were read and control-reverted in the same
worktree without a source change; their verdicts stay in their own headers.

Row 60 was recorded as *constructible-but-unwritten*: after P5 the file was three hand constants against
one engine. Hand constants are the right way to write an expectation, but three numbers over a
GROUP-SORTED corpus can only see value-rule defects. The arm and a second corpus close that.

- `ref_avg_bool(&Vec<S>, i64) -> f64` — a plain `while` walk; callees are `Vec::get`, `Vec::len` and
  arithmetic. It branches `if r.b { 1.0f64 } else { 0.0f64 }` and never spells `as f64` on a bool, so
  the coercion the file rules on is on the SUBJECT side only.
- `ref_group_keys` — first-occurrence key order, walked in the fixture, so the arm can address a group
  without the engine telling it which column is which.
- `rows_ilv()` — an INTERLEAVED corpus (keys 7,3,7,3,7,3,3,7) with **no hand constants at all**. This is
  the population the three literals structurally cannot cover.

| control (file · edit) | predicted | measured |
|---|---|---|
| `stdlib/mem/wql/rexpr_walk.logos` · the group fold's `inner` quote_block starts the `__g_key` dedup scan at the LAST key instead of `0` (a contiguous-grouping regression) | 41, with 11–18 GREEN | **41**, 11–18 green |
| `tests/logos/pass/wql_agg_avg_bool_value_rule.logos` · invert `if r.b` inside `ref_avg_bool` | 16, with 12–15 GREEN | **16**, 12–15 green |
| `src/compiler/mlir_gen_expr.cpp` · `gen_expr_kind(ECastView…)` int→float arm: drop the `val.getType() == builder_.getI1Type()` disjunct | 13 | **exit 0 — GREEN.** The disjunct is REDUNDANT |
| ~~same site · exclude `LogosType::Kind::Bool` from `is_unsigned_repr_kind`'s disjunct instead~~ | ~~13~~ | ⚠ **DID NOT REPRODUCE — see §8d** |

WHAT THIS SAYS.

1. **The arm is a sensor, not decoration.** The first control is invisible to every hand constant in the
   file — `rows()` is group-sorted, so a contiguous-grouping engine answers it correctly — and the arm
   catches it at a WALKED group count after the whole 8-row fold ran. That is the class of defect the
   post-P5 single-sidedness opened.
2. **The two sides are one-sided, measured both ways.** Perturbing the fixture arm moves only the arm
   (16, literals green); perturbing the engine's value rule moves only the engine (13, caught by the
   literals first, arm never reached). Neither perturbation moved both.
3. **A file-header claim was half wrong and is now corrected in place.** The header said mlir-gen
   zero-extends i1 "on purpose". It does — but the clause that carries it is
   `LogosType::is_unsigned_repr_kind`, which names `Bool` explicitly in
   `include/logos/compiler/sema.hpp`; the i1 TYPE test beside it is dead whenever the operand's Logos
   type is known. Deleting the i1 test alone left the fixture green. ⚠ The rest of this paragraph as
   originally written — "a third control, aimed at the clause that actually decides, reds at 13" —
   **DID NOT REPRODUCE**; see §8d.

⚠ NOT MEASURED, and owed: `logos_09_layout_engine_agreement` (`tier_full`) was not run. This slice adds
no stdlib type and no fixture FILE (the arm lives in an existing file), so stdlib type and instantiation
counts are unchanged — a prediction, not a measurement. **DISCHARGED in §8d: the gate was RUN and
PASSES, so the prediction is now a measurement.**

---

## 8d. Row 60 re-verified adversarially — 2026-08-10

An independent worktree checked out `c0ae091e`, rebuilt, and attacked §8c. Three of its four controls
reproduced; one did not, and one NEW control was needed because §8c's own controls did not fire the
thing §8c claims to have built.

**THE ARM WAS UNDER-CONTROLLED, THOUGH NOT UNFIREABLE.** §8c's control (A) reds at **41**, which is
`sv2.len() != ks2.len()` — an assertion over `ref_group_keys`, NOT over `ref_avg_bool`. Reproduced: 41.
But no control in §8c fires `ref_avg_bool` from the ENGINE side; (B) fires it from the FIXTURE side,
which cannot distinguish a sensor from a tautology. A fourth control was constructed for exactly that
gap — in the `inner` quote_block of `stdlib/mem/wql/rexpr_walk.logos`, bump `__g_cnt` at the row's own
group but redirect the accumulator folds to the NEWEST group. A group-SORTED corpus is answered
perfectly (11–18 green) and the group COUNT is untouched (41 green), so 42 is the only sensor that can
see it. **PREDICTED 42, MEASURED 42.** The arm is a real sensor; §8c was right about that and had not
yet shown it.

**THE `Kind::Bool` CONTROL DID NOT REPRODUCE.** §8c records 13 for "exclude `Kind::Bool` from
`is_unsigned_repr_kind`'s disjunct". Both readings of that edit were built and measured:

| edit | predicted | measured |
|---|---|---|
| drop the i1 test only (`src/compiler/mlir_gen_expr.cpp`) | GREEN per §8c | **GREEN**, and the whole L2 sample green with it |
| exclude `Kind::Bool` at the cast site only, i1 test kept | 13 | **GREEN — refutes §8c** |
| drop `k == Kind::Bool` from `is_unsigned_repr_kind` in `include/logos/compiler/sema.hpp`, i1 kept | 13 | **GREEN — refutes §8c** |
| drop the i1 test AND exclude `Bool` | 13 | **13** |

The two disjuncts are **MUTUALLY REDUNDANT**: each alone is sufficient, so no single-clause edit can red
this fixture. §8c's "only the second is load-bearing" is false, and its recorded 13 is reproducible only
as a control stacked on the UNRESTORED previous one. The fixture header is corrected with all four rows.
Nothing about the fixture's coverage changes — the value rule is still pinned at 13, but against the
removal of BOTH clauses, which is what the header now says.

**Gates re-measured on the pristine tree**: L1 690/690, L2 1892/1892 (+12 684 generated cases, 31
`tier_commit`), `census_pin` + `spec_path_lint` + `gate_lint` green, `scripts/abi-check.sh` rc=0
(ABI-PRESERVING, 3 closure canaries caught), `ctest -N` 6911 / 3228 / 31 — all unchanged, and
`logos_09_layout_engine_agreement` (`tier_full`) **PASSES**.

---

## 8e. Class B closes at the two sites that were not asking — 2026-08-24

CENSUS ROW for the #139 fix (`field_borrow_conflicts` from `case Code::Assign`;
a `TupleIndex` arm in `extract_borrow_place`).

    PREDICTED  ctest -N  7571 -> 7575  (+4: 2 pass + 2 fail)
    MEASURED   ctest -N  7575          exact

    pass/*.logos  2355 -> 2357     fail/*.logos  802 -> 804
    direct-door pins RE-DERIVED BY DIRECT LISTING, not by addition:
        corpus   2355 -> 2357
        glob      191 unmoved  (`wql_*` + `deem_*`; neither new pass fixture is one)
        nonglob  2164 -> 2166  (= corpus - glob, re-derived independently)
    DOOR counts unmoved (36 = 10 + 26): no new fixture declares a container
    family or a `direct` output form.
    `ls tests/logos/*.sh` unmoved at 66 — this round registers no gate. The two
    refuse fixtures are ordinary `fail` tests and the two admits ordinary `pass`
    tests; the verdict is the compiler's, so there is nothing for a gate to add.

FIXTURES, and the twins are the point:

    fail/bc_field_borrow_vs_whole_assign_fail   `&v.f` then `v = Foo{..}`
    pass/bc_field_borrow_disjoint_assign        `&v.f` then `v.g = ..`   MUST admit
    fail/bc_tuple_elem_exclusivity_fail         `&x.0` and `&mut x.0`
    pass/bc_tuple_elem_disjoint                 `&x.0` and `&mut x.1`    MUST admit

---

## 8f. `&<const item>` dangles — the cell closes on the ONE property that separates a const from a static — 2026-08-25

CENSUS ROW for the const-item escaping-borrow refusal (`TypeSets::frame_consts`,
read by `prov_of`'s `AddrOf` arm; the message split at `check_return_value`).

    PREDICTED  ctest -N  7598 -> 7600  (+2: 1 pass + 1 fail)
    MEASURED   ctest -N  7600          exact
               -LE imported  3915 -> 3917   exact
               -L '^tier_commit$'  46 unmoved (a corpus fixture declares no tier)

    direct-door pins RE-DERIVED BY DIRECT LISTING, not by addition:
        corpus   2368 -> 2369   `ls tests/logos/pass/*.logos`
        glob      191 unmoved   `ls tests/logos/pass/{wql_*,deem_*}.logos`
        nonglob  2177 -> 2178   the same listing minus the glob half
    DOORS unmoved (36 = 10 + 26): the new fixture declares no container family
    and no `direct` output form. `ls tests/logos/*.sh` unmoved at 66 — this round
    registers no gate; the verdict is the compiler's.

FIXTURES, one property apart:

    fail/bc_const_item_return_ref_fail       `const K` + `return &K;`   MUST refuse
    pass/bc_static_item_return_ref_admit     `static K` + `return &K;`  MUST admit
                                             (+ an in-scope `&C` of a const,
                                              which stays admitted)

A rule that refused every field borrow would satisfy both refuse fixtures and be
wrong; the two admits are what separates "checks paths" from "refuses more".

⚠ WHAT THIS ROUND DID NOT DO, measured rather than assumed. The same omission
was expected at `IndexWrite` / `FieldIndexWrite` / the `DerefWrite` `saw_index`
block, all of which read the same two root counters. A probe was written first:
`let r: &[i64;2] = &v.arr; v.arr[0] = 9;` — and it ALREADY REFUSES, because the
place-aware `AddrOfTemp` arm reaches it before those counters do. Three further
calls were therefore NOT added. Adding them would have been three copies of a
rule for a case nobody could show failing.

## 8g. The CLOSURE BOUNDARY deposits a loan — four cells, twelve ledger rows — 2026-08-25

CENSUS ROW for the closure-capture loan arc (R1 the shared whole-root loan +
tuple capture paths; R3 a closure literal handed to a callee; R2 `&mut` written
in the body; R4 the IMPLICIT `&mut` reborrow in the body).

    PREDICTED  ctest -N  8014 -> 8034  (+20: 4 pass + 4 fail + 12 rustc-import
                                        admit programs relanded as fail fixtures)
    MEASURED   ctest -N  8034          exact
               -L pass -LE imported  2547 -> 2551   exact
               -L fail               1888 -> 1904   exact  (4 native + 12 imported)
               -L imported           4095 -> 4107   exact

    direct-door pins RE-DERIVED BY DIRECT LISTING at each cell, not by addition:
        corpus   2369 -> 2373   `ls tests/logos/pass/*.logos`
        glob      191 unmoved   `ls tests/logos/pass/{wql_*,deem_*}.logos`
        nonglob  2178 -> 2182   the same listing minus the glob half
    DOORS unmoved (36 = 10 + 26): no new fixture declares a container family or
    a `direct` output form. `ls tests/logos/*.sh` unmoved at 67 — this round
    registers no gate; the verdict is the compiler's.
    bc_admits.ledger  463 -> 451 rows, `# TOTAL` edited in the same change.
    tests/imported/admit  463 -> 451 programs; tests/imported/fail  581 -> 593.

FIXTURES — one refuse and one admit twin per cell, and every twin carries the
three shapes that MUST stay admitted (a disjoint RFC-2229 sibling, a `move`
capture of a Copy value, a capture read after the closure is dead):

    fail/closure_shared_capture_assign      `|| n` then `n = 5`        R1
    pass/closure_shared_capture_ok          + a disjoint TUPLE sibling
    fail/closure_arg_two_mut_captures       `id(|| x=4)` twice         R3
    pass/closure_arg_captures_ok            the same through a call arg
    fail/closure_addrof_mut_capture_twice   `|| set(&mut n)` twice     R2
    pass/closure_addrof_captures_ok         `|| get(&n)` stays shared
    fail/closure_mutref_capture_twice       `|| set(x)` twice, x:&mut  R4
    pass/closure_mutref_capture_ok          `|| *r` and `|| get(x)` —
                                            the two CONTROLS that refuted the
                                            type-keyed variant of R4

⚠ WHAT THE FIRST ATTEMPT GOT WRONG, and why the shape here is different. A prior
attempt took a whole-variable borrow per capture inside `note_closure_caps` and
red six tests. `note_closure_caps` is the wrong site: it builds a call-side NAME
map. The loan site already existed — `case Code::ClosureBox` in
`take_ref_borrows` — and it already read both the MODE (`capture_is_mut`,
`is_move`) and the PLACE (`capture_path`, RFC 2229). Three of the four cells are
therefore a widening of something that was already there, and the fourth (R4) is
a Deref peel in an arm that already existed for the explicit spelling.

⚠ THE TYPE IS THE WRONG ORACLE FOR R4, MEASURED, NOT ASSUMED. Keying "this
capture is a reborrow" on the capture's TYPE being `&mut T` closes the headline
defect and ALSO over-refuses two shapes rustc accepts: `let r = &mut n; let c =
|| *r; let z = *r;` and `|| get(x)` where the formal is SHARED. Both were built
and measured red under the type-keyed variant and green under the reborrow-node
one; both are now in pass/closure_mutref_capture_ok, so the wrong rule cannot
come back silently.

⚠ #129 IS NOT CLOSED AND IS NOT REFUTED. A conditional move of a CAPTURED value
gets no drop flag because `cond_move_flag_for` walks out at
`scope_[i].closure_boundary` — drop elaboration, which none of this arc touches.
The probe written for it does not reach its site: a `move`-captured droppable
value counts ZERO destructor calls whether the move is conditional (DROPS 0,
want 1) or absent entirely (the CONTROL, DROPS 0, want 1), while the
unconditional-move twin counts 1. The baseline is broken one level BELOW #129 —
the closure env never drops what it owns — and #129's framing is invisible until
that is fixed.

## 9. THE PIN — every claim in this file a machine can decide

`tests/logos/census_pin_gate.sh` (`logos_00_census_pin`, label `tier_commit`) reads THIS section and
this whole file, and fails when the tree disagrees. It exists because the two drifts that actually
happened were both mechanically detectable and neither was detected: a registry baseline ctest no longer
agreed with, and a population rule that missed three `FactStore` fixtures. The precedent is
`tests/logos/shared_ref_ub_lint.sh`, whose PATH rows were caught drifting twice while the sentence beside
them saying the same thing was never caught at all. A path has an exit code; a sentence does not.

Six facts, each re-proved on a planted census in the same run (seven self-canaries, so a dead reader
reports the GATE broken rather than the census clean):

1. every `docs/… tests/… stdlib/… src/… tools/… scripts/… abi/…` token in this file names something
   that exists (braces expanded, globs required to match);
2. every BARE filename (`incr.logos`, `params.logos`, …) resolves to exactly ONE file in the tree —
   zero is drift, two or more is an ambiguous sentence that must be written with its path;
3. every §3 row names a fixture that exists AND has its `.expected` beside it, because registration is
   a GLOB over `tests/logos/pass/*.expected` and a `.logos` without one never runs;
4. §3's header count, the number of table rows and the per-class totals are three statements of one
   number, checked against each other and against the class column actually written in the rows;
5. the registry baseline below is TODAY's `ctest -N`;
6. the population is derived from `CUT-SYMBOL` below and held in BOTH directions against the rows plus
   the `NOT-AFFECTED` declarations.

⚠ **FACT 5 GOES RED WHENEVER ANY TEST IS ADDED ANYWHERE IN THE REPO. THAT IS THE DESIGN.** §7's method
is "predict the registry count before the cut, compare after", and a prediction against a number nobody
re-measured is not a prediction. The repair is three lines here, and the gate's failure message prints
the exact values to paste. If the delta is not the one you expected, the gate has just done its job.

⚠ What the pin does NOT do: it does not read prose, and it does not check a JUDGEMENT. Whether row 42 is
class C or class A is an argument (§5 C5 changed it), and no gate can settle that. The pin only
guarantees that the nouns in the argument still exist.

```pin
# Files this census discusses that no longer exist. FACTS 1 and 2 let the name
# through; FACT 7 then requires that it really is absent AND that the line says
# why. Naming a corpse is allowed; pretending a live file is one is not.
GONE-FILE  stdlib/mem/wql/deem/eval.logos  deleted at 8c5ad0ea (C2): its whole contents moved to stdlib/mem/wql/deem/tpl.logos
GONE-FILE  stdlib/mem/wql/deem/check.logos  deleted at P5: the dynamic query CHECKER; its template half had already left for stdlib/mem/wql/deem/tpl.logos
GONE-FILE  stdlib/mem/wql/deem/exec.logos  deleted at P5: the dynamic EXECUTOR (rt_cmp, exec_root, RelCtx, OutTab, es_scan)
GONE-FILE  stdlib/mem/wql/deem/query.logos  deleted at P5: Query / QRows, the runtime query-compilation entry point
GONE-FILE  stdlib/mem/wql/deem/incr.logos  deleted at P5: the DBSP incremental engine (IncrJoin, FactStore, AggState)
GONE-FILE  tests/logos/test-levels.sh  deleted 2026-10-02: the ctest level ladder; ctest is retired and scripts/lt discovers and runs the tests
GONE-FILE  stdlib/mem/wql/deem/incr_rec.logos  deleted at P5: the recursive incremental engine (IncrRec, dred)
GONE-FILE  stdlib/mem/wql/deem/mapping_state.logos  deleted at P5: trait EngineState + the four deem_state_* materializers (L9 / ADR 0016 M5 case S)
GONE-FILE  tests/logos/incr_eligibility_gate.sh  deleted at ADR 0033 I5: the compiled incremental tier's eligibility population; the translator's per-query verdict is pinned by plan_ground_facts_gate.sh
GONE-FILE  stdlib/lcm/deem/facthistory.logos  deleted at P5: FactHistory, the epoch-history layer over FactStore

# registry — `ctest -N` from the build directory, three ways. RE-MEASURED after
# the cut: 6959 / 3276 / 30 -> 6906 / 3223 / 30, i.e. exactly -53 / -53 / 0, one
# ctest per deleted fixture and tier_commit untouched. PREDICTED before the
# re-configure; the measurement agreed.
# ⚠ THE VALUE BELOW WAS MEASURED ON THE MERGED TREE, not taken from a slice.
# Three slices each wrote their own total against the SAME base, so the merge
# conflicted LOUDLY here — unlike the previous round, where two slices wrote the
# BYTE-IDENTICAL hunk and git merged it silently one short.
# Task 30 added ONE pass fixture (tests/logos/pass/trait_ident_pkg_chain.logos) plus two
# non-registering package archives (trait_ident_chain/{lhom,hmid}). PREDICTED
# 6921 / 3238 / 31 before the re-configure; `ctest -N` three ways agreed exactly,
# and the new name was verified individually with `ctest -N -R trait_ident`.
# Task 33 (B-mv-03, the impl-registry identity key) added ONE fail fixture,
# tests/logos/fail/trait_ident_homonym_bound_refused.logos + .expected.
# On its OWN tree it predicted and measured 6923 / 3240 / 31 — +1 / +1 / 0, a
# fail fixture carries no tier_commit label.
# Task 32 added ONE pass fixture (tests/logos/pass/trait_blanket_bare_alias_bound.logos)
# plus one non-registering package archive (trait_blanket_chain/bmid). On its OWN
# tree it also predicted and measured 6923 / 3240 / 31.
# ⚠ THE TWO SLICES WROTE THE SAME TOTAL AGAINST THE SAME BASE. The merged tree
# carries BOTH fixtures, so the merged total is 6924 / 3241 / 31, NOT 6923 —
# the value below was RE-MEASURED on the merged tree with `ctest -N` three ways
# after a re-configure, and both new names were verified individually BY NAME:
#   ctest -N -R trait_ident_homonym_bound_refused
#   ctest -N -R trait_blanket_bare_alias_bound
# The slices' ordinals (#5400 and #5326) were worktree-local and are NOT recorded
# here: each commit inserts a test the other did not have, so both shift on merge.
# This hunk conflicted LOUDLY only because each slice also wrote its own comment
# block. Had the comments matched, the identical values would have merged
# silently and this ledger would have come up ONE SHORT.
# The merged tree measured 6924 / 3241 / 31 exactly, as written above.
# THEN the merge itself exposed one more defect and closed it, adding a third
# fixture: the B-mv-03 refusal was DECLARATION-ORDER dependent — `fn f<T: Hash>`
# written above `pub trait Hash` reverted silently to the pre-B-mv-03 MLIR
# verifier failure. Fixed at pass-0 trait pre-registration (sema_collect.cpp);
# pinned by tests/logos/fail/trait_ident_homonym_bound_decl_order.{logos,expected}.
# +1 / +1 / 0 again — a fail fixture carries no tier_commit label. RE-MEASURED
# on the tree that carries all three, `ctest -N` three ways, after re-configure,
# and the name verified individually with
#   ctest -N -R trait_ident_homonym_bound_decl_order
# And the merge exposed a THIRD, on the blanket side of the same root, found by
# re-running a claim the task-32 report recorded as "red today, not landable":
# it was no longer red the way the report said, and the reason was worse.
# `blanket_implements` matched a BARE query by raw spelling. A query is bare
# exactly when the bound's trait OWNS the bare slot — for every stdlib trait,
# always — so ANY package's `trait Error` + blanket satisfied a bound over
# `logos.lang.error::Error`. MEASURED, with the control: consumer with the local
# homonym rc 0 (compiled), the same consumer with the homonym deleted rc 1
# (correctly refused). Fixed by matching on identity in both directions, which
# also retires the `q.find("::")` text-guess. TWO fixtures, a refusal and an
# admission, because the refusal's message is byte-identical to what an
# over-refusing compiler would print and cannot stand alone:
#   tests/logos/fail/trait_blanket_homonym_bound_refused.{logos,expected}
#   tests/logos/pass/trait_blanket_homonym_bound_admits.{logos,expected}
# plus the non-registering archive tests/logos/trait_blanket_chain/bprobe.
# +2 / +2 / 0. RE-MEASURED after re-configure, three ways, names verified with
#   ctest -N -R trait_blanket_homonym
# And a FOURTH, chasing the reported cross-archive SIGSEGV: the crash did not
# reproduce; the ADMISSION did, every time, and it is quieter than a crash.
# ROOT: a traits_ REGISTRY KEY IS NOT AN IDENTITY. The registry gives the BARE
# name to whichever homonym is collected first, so the incumbent's "canonical"
# key was the same string every OTHER homonym's impl is filed under as its raw
# bare-text alias — a bound over one trait read the other's impls, in whichever
# direction collection order pointed. Identity is now `pkg::Trait` for every
# trait that resolves (`impl_key_trait`), so it cannot collide with a raw alias.
# ⚠ The narrowing is deliberately NOT applied inside `sema_has_impl_recursive`:
# that primitive is also called by hardcoded COMPILER probes ("a rel column must
# implement Hash"), which name a stdlib trait by bare text — narrowing it made
# trait_ident_bare_alias_bound red. The union stays there; the narrowing lives
# where the caller's intent is known.
# +1: tests/logos/fail/trait_ident_cross_archive_bound_refused.{logos,expected}
# (links the existing lhom archive; no new archive). Proved to BITE by reverting
# the identity composition to the registry key — that fixture, and ONLY it, went
# red; restore rebuilt and re-run green before continuing.
# And a FIFTH: mono's eager blanket pass built its candidate list by comparing
# trait SPELLINGS, so `impl<T: Hash> Marker for T` beside a package-local
# `trait Hash` cloned the blanket for every type implementing the STDLIB Hash
# and emitted calls to methods that do not exist ('i32__tag'). A legitimate
# program failing to compile — reproduced by me on this tree before the fix.
# The identity now reaches mono through LIR (impl_keys::IDENTITY_TRAIT /
# IDENTITY_BOUND_TRAIT / IDENTITY_EXTRA_BOUNDS, fn_tbound_keys::TB_IDENTITY, all
# SPARSE with documented fallbacks, so an older archive degrades to the previous
# behaviour instead of losing impls).
# +1: tests/logos/pass/trait_blanket_homonym_no_overinstantiation.{logos,expected}
# — it pins COMPILABILITY plus the value that only the local trait can produce,
# so a "fix" that dropped the local facts fails it too. Proved to BITE by
# restoring the spelling comparison: that fixture, and ONLY it, went red;
# restore rebuilt and re-run green.
# ⚠ THE TWO MONO BARE ALIASES ARE STILL IN. Narrowing the LAST probe
# (`concrete_has_impl` in method_bound_ok) to the identity BREAKS THE STDLIB
# BUILD — 'Vec$G1$tup$3$slice_u8$i64$slice_u8__fmt' does not reference a valid
# function — because not every table that probe reaches is identity-keyed yet.
# That measurement is recorded at the call site. Retiring the aliases is the
# step AFTER those tables, not before.
# ADR 0025 prerequisite (req. 1 + §7 rung 1) added a PAIR:
# fail/ctr_family_mut_while_cursor (+ .expected) and
# pass/ctr_family_cursor_then_mut (+ .expected). The pair is the point: the
# refusal is a CONJUNCTION (borrow-carrying cursor AND `&mut self` mutators) and
# either half alone stays permissive — invisible to the previously-green corpus,
# in which NO test held a cursor across a mutation. The fail half is also the
# only witness that #[borrow_carrying] written inside the family's quote_item
# survives metaprog emission. PREDICTED 6931 / 3248 / 31 before the
# re-configure; `ctest -N` three ways agreed exactly.
# ADR 0025 S0 (vocabulary + Buffer + leaf batches) added FIVE fixtures — four
# pass, one fail — and each pins a different claim of the slice:
#  · pass/stream_buffer_degenerate — §4's base case: a Vec built OUTSIDE the
#    stream vocabulary, read only through BatchStream/Rewind/SizedStream. One
#    packet then None, rewind re-yields the same VALUES (asserted, not counted),
#    size free and unmoved by consumption, and an EMPTY buffer still yielding one
#    empty batch before None (§1's legal tick). Control: perturbing one expected
#    value reds it at that value's code, so the green is not the harness's.
#  · pass/ctr_family_leaf_batches — §5, the emitted leaf-batch producer against
#    the container's OWN per-row cursor as an independent oracle: same rows, same
#    order, same sums; the four landings (full/at/from/upto) with SizedStream
#    agreeing with the rows each yields; and the batch count pinned EXACTLY at
#    the leaf count (8 for 1000 entries in 4K leaves) — with the per-row walk it
#    would be 1000. Derived from the A3 scratch oracle, whose emitter-side
#    control (in-leaf trim `hi = lb` → `hi = cnt`) reds it at code 12.
#  · pass/stream_caps_trait_query — the S0 GATE ("trait-membership questions
#    answerable from the planner"), asked through the metaprog `has_trait` seam
#    the `join_key_caps` comment names, over `typeof(c.leaf_batches())`: the four
#    §3 capabilities answered YES, Rewind answered NO, and a local `impl Rewind`
#    control so the NO cannot be a blanket false. The answer then SELECTS the
#    code path (free `size()` vs the drain the plan would otherwise insert) and
#    which arm ran is asserted. Its header records the layer S1 must lift the
#    query to (a NAME-keyed form: `join_key_caps_named` holds a `str`, and no
#    query takes one) and the MEASURED hole it must not pin: `has_trait` answers
#    0 for a GENERIC type whose bare name is AMBIGUOUS tree-wide — `Buffer`
#    (logos.mem.stream vs logos.lang.fabric) gets a `$M` module fingerprint in
#    its identity while a generic impl registers its target under the bare
#    spelling. Control in ONE program: VecIter/Iterator and Vec/Index — same
#    tier, same imported-generic shape, unambiguous names — answer 1.
#  · fail/ctr_family_mut_while_batch + pass/ctr_family_batch_then_mut — §7 rung 1
#    for the BATCH, a surface that did not exist when the req.1 cursor pair
#    landed. `insert` while a batch lives is refused; with the scope closed it is
#    admitted and the next scan SEES the insert. Measured that the refusal is the
#    BATCH's: delete the `s.batch(&c)` line and the same program compiles (the
#    stream's borrow ended at its last use); use the stream after the mutation
#    and the diagnostic returns. The `Option<B>` pull's laundering is deliberately
#    NOT pinned — it is a recorded hole, not intended behaviour.
# PREDICTED 6936 / 3253 / 31 (+5 / +5 / 0 — the glob registers by `.expected`,
# and no tier_commit label rides that path) BEFORE the re-configure; `ctest -N`
# three ways agreed exactly, and each of the five names was verified individually
# with `ctest -N -R <name>`.
#
# 2026-08-11 — D1 CLOSED, and the `Option<B>` laundering recorded as a hole two
# entries up IS NOW PINNED, so that sentence no longer describes this tree.
# Borrow provenance used to die at ANY by-value hop; a loan now follows the
# HOLDER graph (borrow_check.cpp inherit_loans / bc_hop_roots), so composition
# into an enum literal, extraction by unwrap / field read / match binding,
# pass-through by a by-value fn, and a store into a container all keep it.
# 13 fixtures, one PAIR per door — 8 `fail/bc_d1_*` refusals and 5
# `pass/bc_d1_*_admits` twins, because the refusal message is byte-identical to
# what an OVER-refusing checker prints and neither half stands alone. One twin,
# pass/bc_d1_residency_exempt_return_admits, exists to red if a future rule keys
# on a type NAME instead of is_borrow_carrying_type() and re-captures the
# residency-holder escape hatch.
# PREDICTED 6949 / 3266 / 31 (+13 / +13 / 0 — same `.expected` glob path, no
# tier_commit label rides it) BEFORE the re-configure; `ctest -N` three ways
# agreed exactly.
#
# 2026-08-11 (same day, SEPARATE step) — THE PROTOCOL DOOR RE-PINNED. D1 above
# closed the checker; this step pins what that buys at ADR 0025's own §1
# signature, +2 fixtures:
#   * fail/ctr_family_mut_while_next_batch — the out-of-tree scratch repro that
#     measured D1, brought IN-TREE verbatim so it stops living in a sandbox that
#     no gate reads. It compiled rc=0 on 262398ac and now refuses with "cannot
#     borrow 'c' as mutable: 'c' has shared borrows" (message taken from the
#     actual run, not predicted).
#     It is a DIFFERENT SURFACE from fail/ctr_family_mut_while_batch, which pins
#     the SPLIT pull (`advance()` + `batch(&c)`) and never wraps the batch in an
#     `Option`: two laundering routes to the same freed leaf, and a checker can
#     lose one without the other, so both stay.
#   * pass/ctr_family_next_batch_then_mut — the admit twin, same shape with the
#     batch's and the stream's scope CLOSED before the mutation. It must COMPILE
#     AND RUN: `batches == 1`, `sum == 33`, and `sum2 == 6` so the scan AFTER the
#     mutation SEES it. Without this half the refusal message above is
#     indistinguishable from an over-refusing checker that carried the loan into
#     the `Option` and never released it — a dead container reads exactly like a
#     closed hole.
# PREDICTED 6951 / 3268 / 31 (+2 / +2 / 0 off the 6949 line above — the same
# `.expected` glob, no tier_commit label on either). ⚠ HONEST SEQUENCE, because
# the ledger's rule is predict-BEFORE-reconfigure and that is not what happened
# here: the two fixtures were already on disk and already registered when this
# step began, so the +2 is ledger ARITHMETIC checked against a build tree that
# had seen them, not a prediction made before their first registration. What was
# actually re-run: a fresh `cmake -S . -B build`, then `ctest -N` three ways
# (6951 / 3268 / 31, agreeing exactly with the arithmetic), then each of the two
# names verified individually with `ctest -N -R <name>` (1 each). A prediction
# that could not have been wrong is weaker evidence than one that could; the
# three-way agreement and the per-name checks are the part that carries weight.
#
# 2026-08-11 (same day, SEPARATE step) — D1 ROUND 2 PINNED. The adversarial pass
# over round 1 found EIGHT more laundering routes and the implement step closed
# them; this step pins each one as a PAIR, +16 fixtures, 8 `fail/bc_d1r2_*` and
# 8 `pass/bc_d1r2_*_admits`:
#   Door A  place_write_field   — a place WRITE recorded no loan (`w.b = c.mk()`;
#                                 one rule covers seven statement spellings).
#   Door B  value_block         — pop_scope killed a loan whose HOLDER is an
#                                 outer binding (block-as-value spelling).
#   Door C  let_else            — `let … else` had NO visit_stmt case at all.
#   Door G  destructuring_let   — the `__destruct_*` spill was unrouted AND its
#                                 tuple type read as non-borrow-carrying.
#   Door D  closure_capture     — a capture borrowed the binding but inherited
#                                 none of the loans the binding held.
#   Door F  call_out_param      — Code::Call had no mirror of MethodCall's
#                                 capture flow (`stash(&mut w, c.mk())`).
#   RESIDUE ref_arg_hop         — a `&B` argument was skipped by the hop walk;
#                                 the METHOD spelling of the same program was
#                                 refused. ADR 0025 §2's second ⚠ recorded this
#                                 as open and deliberately UNPINNED; it is now
#                                 closed, pinned here, and the ADR is superseded
#                                 in place.
#   Door E  dyn_erasure         — `Box<dyn Get>` has no type NAME, so erasure
#                                 dropped what `Box<B>` carried.
# NO DOOR IS SKIPPED, and that is MEASURED rather than assumed: the parent's
# door list would be worth nothing here if some door had already been refusing
# for a round-1 reason, so all 8 leak programs were run against a CONTROL REVERT
# of src/compiler/borrow_check.cpp (round-1 checker, rebuilt) — ALL EIGHT
# COMPILED rc=0 with no diagnostic, and all 16 are green again on the restored
# tree. Every fixture therefore pins a refusal that did not exist before this
# arc, and none is a rename of a round-1 pin.
# Each pass twin asserts VALUES, not just exit 0, because the refusal message is
# byte-identical to what an OVER-refusing checker prints: the leak half alone
# cannot tell "hole closed" from "loan now immortal". Two twins carry an extra
# control in the same file — pass/bc_d1r2_dyn_erasure_admits uses a `Box<dyn
# Get>` over a NON-borrow-carrying value AFTER the mutation (the `Arc<dyn
# Snapshot>` ecosystem is what the wrong easy answer would have refused), and
# pass/bc_d1r2_ref_arg_hop_admits keeps a consuming `&`-arg call with a scalar
# result admitted.
# ⚠ THE DROPPED ASSERTION IS BACK — D1 ROUND 3 / F6. The Door A twin's `if z
# != 9i64 { return 3; }` was withheld here as a measured over-refusal (a use of
# a loan's TARGET counted as a use of its HOLDER). Root cause: ref_borrow_sources_
# was keyed per BINDING with no field path, so `w.b = c.mk()` could not express
# "the source of w.b was replaced" and the stale source survived to be re-rooted
# onto the new loan as a co-holder. The map is now keyed by PLACE and the
# assertion is restored in pass/bc_d1r2_place_write_field_admits, with both
# directions pinned (fail/bc_d1r3_f6_place_write_use_after_mut and
# fail/bc_d1r3_f6_place_write_source_escapes).
# PREDICTED 6981 / 3298 / 31 (+14 / +14 / 0 off the 6967 line), MEASURED
# 6980 / 3297 / 31 (+13 / +13 / 0), and the ONE-ROW GAP IS THE FINDING: the
# fourteenth fixture was fail/bc_d1r3_f4_box_ref_local, and it was WITHDRAWN
# rather than pinned. `Box::new(&c.v)` returned past its local still compiles;
# both gates built to catch it (a Ref/Slice type-arg in the erased list; a
# narrower "the construction retained a direct &local") were measured on the
# full `cmake --build` and each traded that leak for a wave of refusals of
# CORRECT code — `Iterator::reduce` for every SliceIter, then
# stdlib/mem/wql::scan_of on all eleven arms, then three PdtBuf/pkd functions.
# Per the standing rule that over-refusing the ecosystem is worse than a
# documented residual hole, the hole is written into borrow_check.cpp
# ("F4: THE DOCUMENTED RESIDUAL HOLE") and is NOT pinned in either direction —
# pinning the admit would write the leak down as intended. The erased-wrapper
# half IS closed and pinned (fail/bc_d1r3_f4_closure_local).
# D1 round 3 therefore pins six findings as 14 `bc_d1r3_*` fixtures, one ledger
# line each — LAUNDERING findings pinned as refuse+admit PAIRS, fixed
# OVER-REFUSALS pinned INVERTED (the admit is the pin; the neighbouring refusals
# are its keep-red control and are named in its header):
#   F0 fail/bc_d1r3_f0_call_byval_return        by-value bc arg across a free
#                                               Call laundered the return
#   F0 pass/bc_d1r3_f0_param_root_admits        same hop, borrow rooted at a
#                                               &-PARAM — stays admitted, VALUES
#   F1 fail/bc_d1r3_f1_method_arg_return        MethodCall consulted the
#                                               receiver only; the arg escaped
#   F1 pass/bc_d1r3_f1_method_arg_admits        same call, arg rooted at a
#                                               &-param, receiver &-param in
#                                               BOTH halves — VALUES
#   F2 pass/bc_d1r3_f2_recv_local_admits        INVERTED: an unrelated VALUE
#                                               receiver used to poison the
#                                               result. Keep-red: F1/F0 fails
#   F3 fail/bc_d1r3_f3_outparam_stash           B manufactured IN the callee and
#                                               stored through its &mut param
#   F3 pass/bc_d1r3_f3_scalar_admits            direction control: callee
#                                               carries NOTHING (result<-0)
#   F3 pass/bc_d1r3_f3_read_before_mut_admits   same call, read BEFORE the
#                                               mutation — NLL, not a lock
#   F4 fail/bc_d1r3_f4_closure_local            erased `Box<dyn Fn()->i64>`
#                                               capturing a &local
#   F4 pass/bc_d1r3_f4_closure_param_admits     identical return type, capture
#                                               by VALUE — the gate reads the
#                                               retention, not the type name
#   F5 pass/bc_d1r3_f5_shadow_admits            INVERTED: name-keyed loan expiry
#                                               revived a dead holder through a
#                                               SHADOW. Keep-red named below
#   F5 fail/bc_d1r3_f5_shadow_held              its keep-red control: the loan
#                                               really IS held
#   F6 fail/bc_d1r3_f6_place_write_use_after_mut  last use AFTER the mutation
#   F6 fail/bc_d1r3_f6_place_write_source_escapes dangling-source direction the
#                                               PLACE keys had to preserve
# F6's ADMIT half is not a new file: it is the restored third assertion in
# pass/bc_d1r2_place_write_field_admits (unchanged registry count), and that
# file now names the two F6 refusals above as its keep-red control.
# Same `.expected` glob as every bc_d1 pair, all 14 local (none under
# tests/imported, so ALL and -LE imported move together), and no tier_commit
# label rides a corpus fixture.
# SEQUENCE, honestly: 13 of the 14 were on disk and measured at 6980 / 3297 / 31
# in the step above. This step adds exactly ONE fixture pair
# (pass/bc_d1r3_f1_method_arg_admits + its `.expected`) — F1 had a refusal and
# no admit of its own, which left "method call with a by-value bc argument"
# pinned in one direction only. PREDICTED 6981 / 3298 / 31 (+1 / +1 / 0 off the
# 6980 measurement) BEFORE `cmake -S . -B build`; measured after it with
# `ctest -N` three ways, plus `ctest -N -R bc_d1r3` = 14. The counts below are
# the measurement.
#
# D1 ROUND 4 (N0/N1/N2/N3) adds ELEVEN fixtures — 7 refusals + 4 admits, all
# local (none under tests/imported, so ALL and -LE imported move together), no
# tier_commit label on any of them:
#   fail/bc_d1r4_n0_field_recv_summary_held     N0 — the peel; field-projection
#                                               receiver of a generic method
#   fail/bc_d1r4_n1_field_container_push_held   N1 — door 8b's place root
#   fail/bc_d1r4_n1_nested_field_push_held      N1 — two field steps
#   fail/bc_d1r4_n1_field_ref_elem_outlives     N1 — THE WITNESS ONLY N1 CLOSES
#                                               (stored_ref_elem/add_ref_sources
#                                               has no summary counterpart)
#   fail/bc_d1r4_n2_bare_closure_return_held    N2 — bare closure return type
#   fail/bc_d1r4_n2_bare_closure_plain_ref_held N2 — same, no bc struct at all
#   fail/bc_d1r4_n3_closure_struct_field_held   N3 — closure in a struct FIELD
#   pass/bc_d1r4_n0_field_recv_admits           read before the mutation (NLL)
#   pass/bc_d1r4_n1_field_container_admits      read before the mutation (NLL)
#   pass/bc_d1r4_n2_bare_closure_admits         captures an i64 PARAM only
#   pass/bc_d1r4_n3_closure_struct_field_admits struct w/ closure field, no
#                                               borrow captured
# PREDICTED 6992 / 3309 / 31 (+11 / +11 / 0) BEFORE re-running cmake; the gate
# then measured exactly that, which is the prediction earning its keep rather
# than a number copied out of a failure message.
#
# D1 round 5 adds 17 fixtures — 12 fail + 5 pass, none imported:
#   fail/bc_d1r5_h0_alias_out_param             H0, &mut reborrow local
#   fail/bc_d1r5_h0b_field_alias                H0, &mut self field spelling
#   fail/bc_d1r5_h1_reborrow_callsite           H1, call-site place root
#   fail/bc_d1r5_h1b_reborrow_struct            H1, struct spelling
#   fail/bc_d1r5_h2_chain_caller_first          H2, declaration order is inert
#   fail/bc_d1r5_h2_chain_callee_first          H2, the reversed twin
#   fail/bc_d1r5_h3_stmt_order_chain            H3, statement order is inert
#   fail/bc_d1r5_h4_closure_ret                 H4, closure-call result
#   fail/bc_d1r5_h4_closure_out                 H4, closure-call out-param sink
#   fail/bc_d1r5_h5_struct_pat                  H5, struct pattern
#   fail/bc_d1r5_h5_tuple_pat                   H5, tuple pattern
#   fail/bc_d1r5_h5_wild_pat_control            H5, the arm that WAS handled
#   pass/bc_d1r5_h0_alias_admits                read before the mutation (NLL)
#   pass/bc_d1r5_h1_reborrow_admits             read before the mutation (NLL)
#   pass/bc_d1r5_h4_closure_out_admits          read before the mutation (NLL)
#   pass/bc_d1r5_h4_closure_scalar_admits       i64-returning closure carries
#                                               nothing (result-type gate)
#   pass/bc_d1r5_h5_struct_pat_admits           read before the mutation (NLL)
# PREDICTED 7009 / 3326 / 31 (+17 / +17 / 0) BEFORE re-running the gate; it
# then measured exactly that.
#
# D1 round 5, SECOND WAVE — the two measured GAPS of the first wave, closed, plus
# the INERT-PROPERTY pins. 12 fixtures, 8 fail + 4 pass, none imported, none
# carrying a tier label (all are corpus registrations, so TIERCOMMIT is
# UNCHANGED — a +12/+12/+0 prediction, not +12/+12/+12):
#   fail/bc_d1r5_h8_match_tmp_scrutinee    H8, a TEMPORARY match scrutinee held
#                                          no loan; also H5b's uniqueness proof
#   fail/bc_d1r5_h8_match_named_twin       H8, naming the scrutinee is INERT
#   fail/bc_d1r5_h8_matchexpr_tmp          H8, the match-as-VALUE spelling
#   fail/bc_d1r5_h0_noalias_twin           H0, a named reborrow is INERT
#   fail/bc_d1r5_h1_noreborrow_twin        H1, the call-site half of the same
#   fail/bc_d1r5_h3_stmt_order_forward     H3, statement order is INERT
#   fail/bc_d1r5_h7_declared_bc_struct_held  H7, F4's residual: the DECLARED
#                                          borrow-carrying edge refuses
#   fail/bc_d1r5_h6_local_body_twin        H6, the callee body in THIS file
#                                          refuses (the archived twin does not —
#                                          written down, deliberately unpinned)
#   pass/bc_d1r5_h8_match_tmp_admits       read through, THEN mutate (NLL)
#   pass/bc_d1r5_h8_match_scalar_admits    a temporary carrying no loan ties none
#   pass/bc_d1r5_h7_param_root_admits      H7, the PARAM-rooted edge admits
#   pass/bc_d1r5_h6_cross_archive_admits   links libbcxa.a; reads before mutating
# The archive's own source (tests/logos/bc_cross_archive/bcxa/bcxa.logos) is NOT
# a corpus file — corpus_registration_gate.sh walks pass/ fail/ only — so it adds
# no registration and needs no ledger line.
# PREDICTED 7021 / 3338 / 31 (+12 / +12 / 0) BEFORE re-running cmake; the gate
# then measured exactly that, three ways.
#
# D1 round 6 (G0 field-place reborrow, G1 fn-pointer summaries, D2 arm binding
# over a deferred scrutinee) adds NINE corpus fixtures and no gate:
#   pass/ctr_family_match_next_batch          the `match` door on a family stream
#   pass/bc_d1r6_g0_field_admit               G0's admit twin
#   pass/bc_d1r6_g1_fnptr_scalar_admit        G1's admit twin (scalar callee)
#   fail/bc_d1r6_g0_field_reborrow            `h.r` IS `vs`
#   fail/bc_d1r6_g0_reborrow_use_after_mut    the re-homed loan must not shorten
#   fail/bc_d1r6_g1_fnptr_result              result half through a fn pointer
#   fail/bc_d1r6_g1_fnptr_outparam            out-param half
#   fail/bc_d1r6_g1_fnptr_reassigned          two callees ⇒ unresolvable
#   fail/bc_d1r6_g1_fnptr_opaque              the SUMMARY was empty, not the site
# PREDICTED 7030 / 3347 / 31 (+9 / +9 / 0); the gate measured exactly that.
#
# D1 round 6, MATRIX CLOSURE: the D2 rule's over-refusal direction was measured
# with a probe in /tmp, i.e. by an artefact that dies with the session and can
# vouch for nothing afterwards. A refusal rule is invisible to its own refusing
# fixture, so the admit half is the only thing that separates "closed hole" from
# "the arm stopped type-checking". Promoted into the corpus, ONE more fixture:
#   pass/bc_d1r6_d2_generic_param_admit       legitimate `T` binding, VALUES asserted
# PREDICTED 7031 / 3348 / 31 (+1 / +1 / 0) BEFORE re-running cmake; the gate then
# measured exactly that, three ways.
#
# D1 round 7 lands FOUR rules — R7a rule 1 (a call result inherits the loans of
# a named reborrow's REFERENT, not just of the terminal name), R7a rule 2 (a
# SHARED reborrow is a reborrow: `&` joins `&mut` at all three recording doors),
# R7b (a destructuring `let` over an Error-typed rhs DEFERS instead of erroring
# out of the unit), R7b's residue (field privacy is checked at the destructuring
# `let`, the third door after the field read and the struct literal) — and until
# now they were PINNED BY NOTHING: the corpus stopped at bc_d1r6_*, every round-7
# probe lived in /tmp, and each rule's control revert therefore reddened exactly
# zero tests. TEN corpus fixtures, no gate, five refusing and five admitting:
#   fail/bc_d1r7_a1_pull_through_reborrow      rule 1, THE FINDING VERBATIM
#   fail/bc_d1r7_a1_family_next_batch_reborrow rule 1, the ADR 0025 customer:
#                                              `r.next_batch().unwrap()` held
#                                              across `insert` behind a named
#                                              reborrow — emitted types, hashed
#                                              instance, freed leaf
#   fail/bc_d1r7_a2_shared_reborrow            rule 2, `let r: &S = &s;`
#   fail/bc_d1r7_b1_destructure_name_mismatch  R7b, the deferral ESCALATES
#   fail/bc_d1r7_b2_destructure_private_field  the residue, the permissive hole
#   pass/bc_d1r7_a1_no_loan_admit              rule 1 ac1: no loan ⇒ no-op
#   pass/bc_d1r7_a1_scope_release_admit        rule 1 ac2: the loan still dies
#   pass/bc_d1r7_a2_shared_read_then_mut_admit rule 2's over-refusal direction
#   pass/bc_d1r7_b1_destructure_deferred       R7b, the door OPENS (PdtCol over a
#                                              factory-backed chain), values asserted
#   pass/bc_d1r7_b2_destructure_same_package_admit  privacy is per PACKAGE
# THE ATTRIBUTION MATRIX, measured one revert at a time with a restored green
# checkpoint between every pair (four reverts, four restores, eight builds):
#   rule 1 OUT → 3 red (a1_pull, a1_family, a2_shared)      restore → 0 red
#   rule 2 OUT → 1 red (a2_shared)                          restore → 0 red
#   R7b    OUT → 2 red (b1_deferred, b1_name_mismatch)      restore → 0 red
#   residue OUT→ 1 red (b2_private_field)                   restore → 0 red
# Each rule is individually load-bearing: rule 2's revert reds ONLY its own
# fixture, and rule 1's two fixtures stay green under it, so the one fixture the
# two rules SHARE (a2_shared needs the shared reborrow recorded AND the referent
# inherited) does not have to separate them. The R7b branch was additionally
# measured from the inside with a fire-count print — 1 fire in each of the two
# b1 fixtures, 0 in the privacy pair and 0 in pass/ctr_family_cursor_then_mut,
# which is what makes the residue an INDEPENDENT finding and not a side effect
# of the deferral — then removed.
# STATED MATRIX GAP: pass/bc_d1r7_b1_destructure_deferred binds NO names. Every
# field reachable through a deferred family chain is private to its defining
# package, and the emitted types whose fields are `pub` are named by content hash
# (`Hs…Cur`), which no source file can spell. The BINDING half of the deferred
# destructure is therefore unpinnable until a pub-field struct exists on a
# deferred chain — a stdlib change, not a test change. What is pinned today: the
# door opens, the unit survives, the values come out right, and the fail twin
# proves the deferral still escalates.
#   ⚠ SUPERSEDED 2026-08-12 (D1 round 8 / S0). The paragraph above is WRONG on
#   its load-bearing clause and the correction is a compiler fix, not a test
#   one. A content-hashed name DOES resolve in PATTERN position — the binding
#   half's actual diagnostic was «unknown field 'found'», i.e. the TYPE had
#   resolved and the FIELD lookup was what failed. It failed because the
#   pattern path called `field_type_of` with two arguments while the expr path
#   passes the receiver's `pkg_name()` as a third (sema_stmt.cpp vs sema.cpp);
#   without the hint the lookup is import-scope dependent and misses a
#   metaprog-emitted struct from another package. An OVER-REFUSAL in sema, one
#   layer below the deferral. Fixed, and the binding half is now pinned IN
#   pass/bc_d1r7_b1_destructure_deferred (it binds `found` and reads it in both
#   directions). What remains true: the hash name does NOT resolve in TYPE
#   position, so the pattern name is the only spelling — and pinning it pins
#   the family MANGLER, which that fixture's header now says out loud.
# PREDICTED 7041 / 3358 / 31 (+10 / +10 / 0 — ten `.expected` files under
# tests/logos/{pass,fail}, which the corpus glob registers one test each, and no
# new gate, so tier_commit is unmoved) BEFORE re-running cmake; the gate then
# measured exactly that, three ways.
# D1 round 8: PREDICTED 7047 / 3364 / 31 (+6 / +6 / 0 — SIX new `.expected`
# files, and no new gate, so tier_commit is unmoved). The six, named because a
# count nobody can decompose is a number and not a prediction:
#   fail/bc_d1r8_u0_twohop_arg          — U0, the two-hop chain in ARG position
#   fail/bc_d1r8_u1_field_rhs_bind      — U1, a ref bound from a struct FIELD
#   fail/bc_d1r8_u3_pattern_bind        — U3, a destructuring `let`
#   pass/bc_d1r8_u0_twohop_read_before_mut_admit      — U0's admit control
#   pass/bc_d1r8_u1_field_rhs_read_before_mut_admit   — U1+U3's admit control
#   pass/bc_d1r8_m0_closure_captured_ref — the fixed closure captured-`&Struct`
#                                          mlir_gen over-refusal
# The round's S0 half added NO file: the R7b binding pin went INTO the existing
# pass/bc_d1r7_b1_destructure_deferred, whose header claimed it was unpinnable.
# Nor did the round's stated MATRIX GAP, closed after the first measurement:
# pass/bc_d1r8_u1_field_rhs_read_before_mut_admit said "both new recording
# shapes" and carried only U1's, so U3's widening had a red fixture and no
# admit control; U3's shape was added to that same file (its own objects, exit
# codes 3/4) rather than as a seventh fixture. Both are edits, not additions,
# so the +6 stands. The gate then measured exactly that, three ways — and again
# after the gap edit, unchanged.
#
# D1 round 9, FIRST HALF: PREDICTED 7059 / 3376 / 31 (+12 / +12 / 0 off round
# 8's 7047 / 3364 / 31 — TWELVE new `.expected` files, no new gate). ⚠ THIS
# PARAGRAPH IS WRITTEN LATE. The twelve landed and the three numbers below were
# bumped to match, but the ledger sentence that decomposes them was never
# written, so for one step the pin block carried round-9 COUNTS under a round-8
# EXPLANATION — a number nobody can decompose, which is the exact thing the
# round-8 paragraph above says a prediction must not be. Reconstructed and
# named here, one line per file:
#   fail/bc_d1r9_p12_twohop_structlit_addrof — P12, the permissive REGRESSION
#                                              r8 introduced (rc=1 at HEAD)
#   fail/bc_d1r9_n0_nested_structlit         — N0, nested literal records
#                                              nothing (unsound, HEAD too)
#   fail/bc_d1r9_n0_inner_binding_nested     — N0, inner aggregate as its own
#                                              binding, then nested
#   fail/bc_d1r9_n0_aggregate_copy_out       — N0, the aggregate copied back
#                                              OUT of the nested place
#   fail/bc_d1r9_s1_summary_field_store      — S1, the summarizer loses `out1`
#                                              for a `&mut` stored in a FIELD
#   fail/bc_d1r9_f0_retarget_held            — F0's abuse direction: use while
#                                              the field is still live
#   fail/bc_d1r9_f0_retarget_leak            — F0, the refusal that must
#                                              survive the inversion
#   pass/bc_d1r9_p12_read_before_mut_admit   — P12's admit control
#   pass/bc_d1r9_n0_read_before_mut_admit    — N0's admit control
#   pass/bc_d1r9_s1_read_before_mut_admit    — S1's admit control
#   pass/bc_d1r9_f0_retarget_then_use_admit  — F0 INVERTED: the legal
#                                              retarget-then-use now admits
#   pass/bc_d1r9_f0_retarget_overlap_admit   — F0, source/destination overlap
#
# D1 round 9, MATRIX-GAP CLOSURE: PREDICTED 7061 / 3378 / 31 (+2 / +2 / 0 off
# 7059 / 3376 / 31), stated BEFORE the reconfigure and then measured three
# ways. TWO gaps were found in the twelve above; ONE of them costs files.
#
#   GAP A, closed and it costs the two: the P12 fix widened FOUR aggregate
#   arms (EnumLitData, StructLit, TupleLit, ArrLit) from
#   `is_borrow_carrying_type` to `type_may_carry_borrow`, and only StructLit
#   had a fixture — shape-general fix, one shape exercised. The enum arm is
#   reachable and now pinned in both directions:
#     fail/bc_d1r9_p12_enum_payload_addrof         — the same two-hop alias
#                                                    into an ENUM payload `&`
#     pass/bc_d1r9_p12_enum_read_before_mut_admit  — its admit control
#   MEASURED BY CONTROL REVERT, not inferred: with the four gate lines put
#   back (/tmp/bcr9/ctl/REV_P12.cpp swapped in, full rebuild, md5-asserted both
#   ways, restored to a green checkpoint) the refusing half COMPILES — rc=0,
#   the unsound admit — and the admit half is rc=0 under BOTH, which is what
#   makes the pair a separation test and not two copies of one file.
#
#   GAP A's REMAINDER, STATED because it has no witness to close it with:
#   TupleLit and ArrLit stay unexercised, and cannot be exercised. The whole
#   D1 mechanism is keyed on the CONTAINER carrying `#[borrow_carrying]`, and
#   a tuple or array literal cannot carry the attribute. Measured, not
#   assumed: `let t: (&i64, i64) = (&rc2.v, 7i64);` and `let a: [&i64; 1] =
#   [&rc2.v];` both admit — and so does the bare `let p: &i64 = &rc2.v;` with
#   no aggregate at all, which locates that admission in the arc's standing
#   SCOPE (D1 tracks provenance through `#[borrow_carrying]` values) rather
#   than in anything the widening opened. Two of the four arms are therefore
#   generality carried for free, priced here so the next reader does not
#   re-measure it.
#
#   GAP B, closed WITHOUT a file — the same gap round 8 recorded above,
#   repeated: N0 widened the place recorder in THREE spellings, each got a
#   refusal fixture, and only the nested-literal one had an admit control, so
#   two of three widenings were pinned in the refusing direction only. The
#   other two shapes went INTO pass/bc_d1r9_n0_read_before_mut_admit with
#   their own objects and DISTINCT contributions (3 + 5 + 7, exit 3 -> 15) so
#   a shape that stops compiling, or one whose read picks up the
#   post-mutation value, moves the exit code instead of hiding in a sum. An
#   edit, not an addition, so the +2 stands.
#
# D1 round 10: PREDICTED 7074 / 3391 / 31 (+13 / +13 / 0 off round 9's final
# 7061 / 3378 / 31 — THIRTEEN new `.expected` files, no new gate), stated
# before the reconfigure and then measured three ways (`ctest -N`, `-LE
# imported`, `-L '^tier_commit$'`) = 7074 / 3391 / 31, agreeing exactly. The
# decomposition, one line per file, written WITH the numbers this time (round
# 9's paragraph above is the reason that sentence is now part of the step):
#   fail/bc_d1r10_j0_while_call_summary    — J0, a summary-raised loan dropped
#                                            at the `while` join
#   fail/bc_d1r10_j0_for_call_summary      — J0, the `for` spelling (a second
#                                            statement kind into the same join)
#   fail/bc_d1r10_j0_if_empty_else         — J0, the ONE-ARMED `if`; the
#                                            both-arms shape hid it
#   fail/bc_d1r10_j0_match_second_arm      — J0 at the match STATEMENT join,
#                                            which never merged loans at all
#   fail/bc_d1r10_j0_matchexpr_second_arm  — J0 at the match EXPRESSION join
#   fail/bc_d1r10_j0_ifexpr_then_arm       — J0 at the if EXPRESSION join
#   fail/bc_d1r10_e0_root_rebind_strands_alias — E0, a root rebind's
#                                            `erase_under` stranding a live
#                                            alias recorded one hop deep
#   fail/bc_d1r10_sp0_aggregate_composed_in — SP0, a recorded aggregate
#                                            composed INTO another aggregate
#   fail/bc_d1r10_sp1_aggregate_copied_out — SP1, the same U2 gate, copied OUT
#   fail/bc_d1r10_sp2_field_retarget       — SP2, the callee-side field
#                                            retarget (a DerefWrite door with
#                                            no alias edge)
#   pass/bc_d1r10_j0_region_scoped_admit   — J0's admit control: the
#                                            region-local loan the deleted
#                                            restriction was written to protect
#   pass/bc_d1r10_e0_rebind_alias_dead_admit — E0's admit control: the freeze
#                                            must not make an alias immortal
#   pass/bc_d1r10_sp_scalar_payload_admit  — SP0-SP2's admit control, all three
#                                            shapes over a borrow-free payload
# The six J0 files are SIX SITES, not one finding spelled six ways: each was
# control-reverted at its own join and each refuses only with its own merge
# restored. The three SP shapes share ONE admit control, on the round-8/9
# precedent — distinct objects and distinct contributions inside one file, so a
# shape that stops compiling moves the exit code instead of hiding in a sum.
#
# D1 round 10, MATRIX GAP — STATED, NOT CLOSED, because closing it is a design
# decision and not an omission. SP0/SP1's fix is the U2 gate widened to "the
# stored value IS, or transitively CONTAINS, a `&mut`", fed by the ONE store
# enumeration; that enumeration recurses into a STRUCT literal only. Measured,
# not inferred, with a two-program separation over the same skeleton:
#   • struct spelling — `let inn = Inner{r:v}; let h = Hold{i:inn}; let mut y =
#     h.i; y.r.push(c.mk());` — rc=1, and LOGOS_DUMP_FLOWS prints
#     `result<-0 out1<-0x1 (rounds=3)` for the callee;
#   • ENUM spelling — the same body with `let e = E::A(inn);` and the payload
#     taken back out through a match arm — rc=0 (the caller's `c.bump()`
#     compiles), and the callee gets NO summary line at all, which is SP0's own
#     signature ("the summary was lost WHOLE").
# ROOT, located: an enum payload has no field NAME, so the place-keyed
# enumeration in `src/compiler/borrow_check.cpp` has nothing to name it with,
# and a positional component (`e.0`) would have to be agreed by BOTH graph
# instances — the checker retracts by place, the summarizer charges to root —
# so it is a round-11 step with its own control revert, not a line to append
# here. It is a PRE-EXISTING permissive hole, not a round-10 regression: round
# 10 only ADDED alias edges, and the struct twin admitted at HEAD too (that is
# exactly what SP0/SP1 are). Recorded so the next round starts from a witness
# instead of re-deriving one.
#
# D1 round 11: PREDICTED 7088 / 3405 / 32 (+14 / +14 / +1 off round 10's final
# 7074 / 3391 / 31 — FOURTEEN new `.expected` files and ONE new gate), stated
# before the reconfigure and then measured three ways (`ctest -N`, `-LE
# imported`, `-L '^tier_commit$'`) = 7088 / 3405 / 32, agreeing exactly. The
# decomposition, one line per file:
#   fail/bc_d1r11_x0_nested_if_break       — X0, the loop-EXIT collector; the
#                                            exit sits in a nested `if`, so the
#                                            if-join is skipped too
#   fail/bc_d1r11_x0_nested_if_break_nocallee — X0's no-callee twin: the loan is
#                                            raised inline, so the witness pins
#                                            the JOIN and not the summarizer
#   fail/bc_d1r11_x0_nested_if_continue    — X0, the `continue` spelling
#                                            (redundant across the two joins —
#                                            the only one of the four that is)
#   fail/bc_d1r11_x0_backedge_continue     — X0 at the BACK EDGE: the use sits
#                                            INSIDE the loop, above the raise
#   pass/bc_d1r11_x0_backedge_local_admit  — X0's admit control, back-edge arm
#                                            (a loop-LOCAL holder crosses
#                                            nothing)
#   pass/bc_d1r11_x0_break_noloan_admit    — X0's admit control, `break` with no
#                                            loan on the path
#   pass/bc_d1r11_x0_break_region_local_admit — X0's admit control, a
#                                            region-scoped loan leaving via
#                                            `break`
#   fail/bc_d1r11_x1_prospective_alias     — X1, a CALL RESULT is a prospective
#                                            reborrow (`ref_source_places` had
#                                            no Call arm)
#   fail/bc_d1r11_x1_result_subplace       — X1's second half: a mask bit names
#                                            a PARAMETER, so every place UNDER
#                                            the seeded one is seeded with it
#   pass/bc_d1r11_x1_result_dead_admit     — X1's admit control: the seeded edge
#                                            is a REBORROW record, not a loan
#   pass/bc_d1r11_x1_nosummary_admit       — X1's FALLBACK route (a `dyn`
#                                            receiver has no summary, the arm
#                                            contributes nothing). A ROUTE
#                                            witness, not a verdict
#                                            discriminator, and labelled as one
#                                            in the file: no revert of the arm
#                                            can red it, so the route is proved
#                                            by a fire counter INSIDE the
#                                            null-summary branch (this file: 1
#                                            entry, 1 no-summary exit, 0 seeds;
#                                            the three refusal witnesses above:
#                                            2 entries, 1 summary exit, 1 seed
#                                            each). Counter removed, sources
#                                            md5-identical after restore.
#   fail/bc_d1r11_x2_byvalue_result        — X2, a BY-VALUE aggregate param lost
#                                            the result mask on field
#                                            projection (`can_carry` said no)
#   pass/bc_d1r11_x2_byvalue_scalar_admit  — X2's admit control: the widened
#                                            `can_carry` must still say NO to a
#                                            scalar aggregate
#   fail/bc_d1r10_sp0_aggregate_composed_in — NOT a new file: RE-AUTHORED. See
#                                            below; it is why the count is +14
#                                            and not +15.
#   (gate) logos_00_bc_flow_mask           — X3's assertion, and the +1 on
#                                            TIERCOMMIT. X3 (name-keyed charging
#                                            manufacturing param-to-param edges
#                                            on disjoint field stores) moves NO
#                                            verdict anywhere in the stdlib, so
#                                            no `.expected` can pin it in either
#                                            direction; the gate reads the masks
#                                            themselves (LOGOS_DUMP_FLOWS) and
#                                            asserts them positively AND
#                                            negatively, with a vacuity floor
#                                            (MIN_FLOWS) so an empty dump
#                                            cannot pass. Its two inputs:
#                                            tests/logos/bc_flow_mask/x3_wire3.logos
#                                            tests/logos/bc_flow_mask/x3_sp0_reauth.logos
#                                            tests/logos/bc_flow_mask/a1_loopbreak.logos
#                                            (round 12 / A1)
#
# D1 round 11, THE NON-WITNESS PAID OFF. fail/bc_d1r10_sp0_aggregate_composed_in
# was registered by round 10 as SP0's refusal witness and was not one: its
# tested line (`h.i = inn`) was REDUNDANT, because `Mid { i: Inner { r: v } }`
# already aliased `v` through the literal. Measured at HEAD, one-at-a-time, with
# a green checkpoint on both sides: with the SP0 arm of the U2 gate reverted
# (`bc_holds_mut_ref_type` dropped from the store door in
# borrow_flow_summary.inc, logosc rebuilt, md5-asserted on restore) the OLD file
# stayed rc=1 — the rule it names could be deleted without moving it. Re-authored
# per the recipe: `h` is now built over a DIFFERENT vec, so the aggregate STORE
# is the sole alias path, and the second vec is dead at the offending line so
# only the first can produce the diagnostic. The revert now reds it — 3 reds
# under the control (this file, sp1, and the X3 mask gate whose twin fixture is
# the same shape) and 159/159 green with the arm restored.
# D1 round 12 (A0/A1/A2): +10 corpus tests, +0 tier_commit. A0 the MatchExpr arm
# of ref_source_places (fail x2 — the match witness and the `if` twin that always
# refused — plus pass x1); A1 the `break v` deposit into a loop's break slot in
# BOTH walkers (fail x2 + pass x1, plus a bc_flow_mask ROW, which registers no
# test of its own: the summarizer half moves no verdict, so the existing gate
# grew a fixture — bc_flow_mask/a1_loopbreak.logos — and its floor went 2 -> 4);
# A2 the PROSPECTIVE half of apply_flow_outparams (fail x3 — the witness and BOTH
# ordering discriminators — plus pass x1). 7 fail + 3 pass = the +10 below.
# D1 round 13 (P0/P1/P2/P3): +18 corpus tests, +0 tier_commit. P0 the pattern
# binding as a reborrow node, three spellings (fail x5 — struct destructure,
# enum payload, `?`, plus the two one-variable twins that always refused — and
# pass x3); P1 the tuple/array holders (fail x3 — the tuple witness, the array
# witness, the struct twin — plus pass x2); P2 the out-param deposit chased
# through the reborrow edge (fail x2 — the witness and the direct-param twin —
# plus pass x1); P3 the out-param SEED predicate (fail x1 + pass x1, plus a
# bc_flow_mask ROW, which registers no test of its own — the mask moves no
# verdict on its own, so the existing gate grew a fixture,
# bc_flow_mask/p3_byvalue_outparam.logos, and its floor went 4 -> 6).
# 11 fail + 7 pass = the +18 below.
#
# D1 ROUND 14 (+19: 12 fail + 7 pass) — THE FOURTH CHANNEL. Re-running the
# mechanical coverage table with the pattern propagators added as a FOURTH
# COLUMN showed that `collect_ref_sources_paths` (§B6) had never had round 8's
# one-shape-enumeration treatment: it answers a different question for a
# DIFFERENT VERDICT (`pop_scope`'s E0597, not the `c.bump()` mutation refusal
# every earlier round used as a witness), so eight omissions in it were
# invisible to twelve rounds of witnesses. Q1 MatchExpr, Q3 Deref, Q4 Closure /
# Q5 FnPtr call results, Q6 the Call-arm gate (`Option<&T>`), Q8 the FieldRead
# gate round 13 deliberately deferred with a standing "needs its own probe
# pair" note; plus Q7, two of the four pattern propagators missing at the
# rvalue-match site (which is where `?` actually arrives).
# 12 fail (7 witnesses + 5 twins) + 7 pass admit controls = the +19.
#
# ADR 0025 S1, THE SPELLABILITY LAYER (+4: 2 pass + 2 fail, +0 tier_commit).
# `CtrLeafFamily` (the assoc-type door a hand-written consumer needs for the
# generated `{N}LeafBatch`/`{N}LeafWalk`) plus the traversal trait pair
# `Bidirectional`/`RandomAccess` in logos.lang.stream. PREDICTED 7139/3456/32
# before the reconfigure and measured identical after.
#   pass/ctr_leaf_family_spelling        the projection in a hand-written fn's
#                                        parameter AND return, values asserted
#                                        end-to-end, plus seek_nth/prev on the
#                                        family walk (oracle: the container's
#                                        own per-row cursor)
#   pass/stream_traversal_buffer         the same axis on the degenerate stream
#   fail/ctr_leaf_family_vector_refused  the abuse direction: a vector family
#                                        has no leaf walk. ⚠ RE-AIMED AT S1b as
#                                        fail/ctr_leaf_family_volume_refused —
#                                        the vector arm GAINED a leaf-batch
#                                        producer, so the claim stopped being
#                                        true of it and the abuse direction moved
#                                        to the VOLUME arm rather than being
#                                        weakened away
#   fail/ctr_leaf_family_wrong_family    the alias is LOAD-BEARING — two
#                                        families, distinct hashes in the
#                                        message
# Both pass fixtures are held by a CONTROL REVERT, run one clause at a time with
# the tree restored (md5-verified) and rebuilt green in between: neutering
# `seek_nth` reds them at 40 / 21, neutering `prev`/`retreat` at 50 / 42.
#
# ADR 0025 S1, THE EMITTER COLLAPSE — THE MEMORIA SCAN (+1 pass, +0 tier_commit).
# The generated ordered_map family now DECLARES the leaf-batch producers
# (`rel entry = #browsfn`, and the three narrowing landings likewise), the
# natspec carries a `b` flag beside `i` (`producer_batches_` =
# `sema_has_impl_recursive("BatchStream", …)`, the exact twin of
# `producer_streams_`), and both consumers of a batch producer emit ADR §1's
# one shape — `next_batch()` outside, the old row loop inside.
#   pass/deem_batch_scan_drain  the DRAINED leg, which no fixture in the tree
#                               exercised at all: `order by`, an aggregate, and
#                               a narrowed landing under a sort, each against
#                               the container's own per-row cursor as an
#                               oracle, plus the streamed leg beside them.
# The STREAMED leg was already covered (deem_ctr_family_streams, source_size,
# cross_domain_join, three_domain_join) and its shape change was measured on the
# EMITTED ARTIFACT (`--gen-dir`) rather than inferred from a green.
# PREDICTED 7140/3457/32 before the reconfigure and measured identical after.
#
# ADR 0025 S1, THE TWO SLICE-GATES REGISTERED (+2 pass + 2 gates, +0 tier_commit).
# S1's own acceptance gates existed as SENTENCES in the ADR and as nothing in the
# tree. Both are now artifacts, and both close a hole that is invisible to a green
# corpus BY CONSTRUCTION — the recurring class: a fixture asserts the ANSWER of a
# scan, and every defect these two catch leaves the answer alone.
#   pass/wql_slice_scan_shape       one slice source, one `where`, one projection
#                                   — the reference the byte-comparison needs.
#                                   Also a plain pass test (rows asserted, empty
#                                   and full answers from the same loop).
#   pass/ctr_leaf_descent_count     the MINIMAL two-traversal program: the
#                                   container's own per-row cursor and one
#                                   leaf-batch scan in §1's shape, nothing else,
#                                   so every counted call has one possible origin.
#                                   Its own exit code pins rows/order/sums/batch
#                                   count against the oracle.
#   RE-GOLDEN 2026-09-28 ("measured equal"): the emitter spells the slice
#                                   param's lifetime — `slice_scan_run<'a>(…, rows:
#                                   &'a [Row], …)` — and the body is byte-identical;
#                                   a lifetime annotation emits no code. The gate's
#                                   extraction took the name followed by `(` and
#                                   compared an EMPTY text (red since 2026-09-22);
#                                   it now admits `<…>` as its count check did.
#   logos_09_slice_scan_codegen     GATE 1. The emitted `slice_scan_run` byte-for-
#                                   byte against the golden checked in beside the
#                                   gate (`tests/logos/slice_scan_shape.golden`),
#                                   plus: the golden must be big enough to
#                                   be an assertion, must carry the indexed loop
#                                   and the `where`, and must carry NONE of §1's
#                                   batch vocabulary — the honest S1 state written
#                                   as an assertion. S1 recorded this gate as NOT
#                                   RUN (no perturbation existed to compare
#                                   against); it is now the perturbation detector
#                                   itself. CONTROL: changing `>=` to `>` in the
#                                   fixture's `where` reds it with the one-line
#                                   diff; and so does changing the EMITTER — an
#                                   answer-preserving `let __n0: i64 = (rows).len();`
#                                   hoist added to this arm's emitted block in
#                                   rexpr_walk.logos reds it on that one added line
#                                   while the fixture stays green. Restored
#                                   md5-identical, rebuilt, re-run green.
#   logos_09_ctr_leaf_descent       GATE 2. §5's asymptotics measured, not
#                                   commented: callgrind call counts (never a
#                                   duration — shared box), attributed BY CALLER so
#                                   the batch plane's descents and the oracle's are
#                                   counted apart. MEASURED: 1000 rows scanned in 8
#                                   descents over 8 leaves, against 1000 per-row
#                                   container calls on the oracle side; batch pulls
#                                   9 = leaves+1; TOTAL descents in the program 18 =
#                                   2*8+2, fully accounted, which is the clause that
#                                   closes "something else descends". The leaf count
#                                   is INDEPENDENT of the batch plane: a CoW tree has
#                                   no sibling pointer, so the row cursor's own
#                                   boundary crossings (`bt_cur_next -> bt_seek_at`,
#                                   8) are the container's leaf count, and the two
#                                   must agree. No counter was welded into the
#                                   stdlib: an instrument inside `advance()` would be
#                                   a production edit on a hot path measuring itself.
#                                   CONTROL: a second `cp.seek(self.at)` inside the
#                                   family's `advance()` — which changes NO answer,
#                                   so the fixture and the whole ctr corpus stay
#                                   green — reds this gate at 16 descents for 8
#                                   leaves. Restored md5-identical, rebuilt, re-run
#                                   green.
# ⚠ AND THE SWEEP THAT REGISTERING THEM FORCED FOUND A GATE ALREADY RED.
# `logos_09_ctr_access_path` is `tier_full`, so no level below L4 runs it, and the
# S1 emitter collapse had orphaned it three steps earlier: the ordered-map family's
# per-row producers were DELETED, so `__ctr_from_`/`__ctr_rows_` — the names three
# of its clauses are written around — name nothing, and the family declares
# `__ctr_bfrom_`/`__ctr_brows_` instead. The narrowing it guards is intact (the
# trace still reads `m -> __ctr_bfrom_… [a range] on key (an operation EXACT …)`,
# one call, filter retired); the PULL UNIT is what moved. RE-PINNED, not weakened:
# the three ordered-map clauses now name today's producers, and the absence clause
# in particular had gone VACUOUS the moment `__ctr_rows_` stopped existing — a
# permissive defect that can never fire again. The POSITIONAL family still emits
# `__ctr_from_`/`__ctr_rows_` and its clauses are untouched, so the two families
# are now told apart by name where one spelling used to cover both. ⚠ THAT LAST
# SENTENCE EXPIRED AT S1b, THE SAME WEEK: the positional arm got its own
# leaf-batch producers and its per-row ones were deleted too, so the vector
# clauses moved to `__ctr_bfrom_`/`__ctr_brows_` as well — WITH the cut this time,
# in one step, which is what naming the gate in a deletion's ledger is for. All 42
# `logos_09_*` artifact gates re-run after the fix: 42/42.
# Both gates are `tier_full`, following `logos_09_ctr_access_path`: they compile a
# fixture (and one of them links and runs it under valgrind), which is per-commit
# weight the lint tier does not carry. tier_commit therefore does not move.
# PREDICTED 7144/3461/32 before the reconfigure and measured identical after.
#
# ADR 0025 S1b, THE VECTOR ARM'S LEAF-BATCH PRODUCER (+7 files, -1 file, +0
# tier_commit). PREDICTED 7150/3467/32 (+6/+6/0 off 7144/3461/32), stated BEFORE
# the reconfigure and then measured three ways. The count is NET and every file
# in it is named, because a count nobody can decompose is a number and not a
# prediction:
#   pass/ctr_vec_leaf_batches            the §5 oracle on the POSITIONAL family:
#                                        rows/order/sums against the container's
#                                        own per-row cursor, leaves == descents
#                                        (12, pinned exactly), the three narrowed
#                                        landings with an honest size(), the
#                                        traversal axis, the EMPTY container and
#                                        a leaf-boundary-exact landing
#   pass/ctr_vec_leaf_family_spelling    the CtrLeafFamily projection on a `kind
#                                        vector` family — the admitting twin the
#                                        vector arm did not have before
#   pass/ctr_vec_batch_then_mut          admit twin, SPLIT pull door
#   pass/ctr_vec_next_batch_then_mut     admit twin, `next_batch()` Option door
#   fail/ctr_vec_mut_while_batch         refuse half, SPLIT pull door
#   fail/ctr_vec_mut_while_next_batch    refuse half, Option door
#   fail/ctr_leaf_family_volume_refused  the abuse direction, RE-AIMED (below)
#   -fail/ctr_leaf_family_vector_refused REMOVED — and this is the only removal
#                                        in this ledger that is not a weakening,
#                                        so it is priced here rather than
#                                        narrated: the fixture's substantive
#                                        claim was "a vector family cannot be
#                                        leaf-walked", S1b IMPLEMENTED the vector
#                                        arm's producer, and an implemented
#                                        subject is the one thing that retires a
#                                        refusal. The abuse DIRECTION did not
#                                        retire with it — it moved, verbatim, to
#                                        the VOLUME (str-valued ordered_map) arm,
#                                        which still emits no leaf batches, and
#                                        the moved file carries the history in
#                                        its header. Net registry effect of the
#                                        swap: zero.
# The four `ctr_vec_*` refuse/admit fixtures are PAIRS on purpose: the two arms
# of the emitter build their walks independently, so a `#[borrow_carrying]` or a
# `&#nm` witness lost from the vector arm reds nothing the ordered pairs pin.
# The two new branches the positional `advance`/`retreat` carry (the ORDINAL trim
# `rem < avail`, the RETREAT clamp `lstart < base`) were FIRE-COUNTED inside the
# block with a temporary counter field (2 fires and 1 fire respectively, with the
# zero cases named), the instrumentation removed and container_item.logos
# md5-verified back, and each arm then held by a CONTROL REVERT run one at a time
# with a green checkpoint between: no-trim reds pass/ctr_vec_leaf_batches at code
# 12, no-clamp at code 27, and the restored tree is green.
#
# ADR 0025 S1b, THE COLLAPSE + THE DESCENT ORACLE (+2 files, +0 tier_commit).
# PREDICTED 7152/3469/32 (+2/+2/0 off 7150/3467/32), stated BEFORE the
# reconfigure and measured three ways. Decomposed:
#   pass/ctr_vec_leaf_descent_count      the descent-gate SUBJECT for the vector
#                                        arm — one row walk, one batch scan, no
#                                        landings, so every counted call has one
#                                        possible origin
#   logos_09_ctr_vec_leaf_descent        GATE 3, tier_full. The SAME
#                                        `ctr_leaf_descent_gate.sh` over the
#                                        positional family, which descends
#                                        through `btvec_seek` rather than
#                                        `bt_seek_at`. The gate grew two REQUIRED
#                                        arguments for those two primitive names
#                                        rather than a default: an absent edge
#                                        already exits 2, but a default that
#                                        matched the WRONG primitive would exit 0
#                                        having counted some other code path's
#                                        calls — the exemption checked in the
#                                        abuse direction.
#                                        MEASURED: 3000 rows scanned in 12
#                                        descents over 12 leaves, batch pulls 13
#                                        = leaves+1, TOTAL descents 26 = 2*12+2,
#                                        fully accounted; the row oracle's own
#                                        boundary crossings independently say 12.
#                                        CONTROL: a second `cp.seek(self.at)` in
#                                        the vector family's `advance()` — which
#                                        changes NO answer, so the fixture and the
#                                        ctr corpus stay green — reds this gate at
#                                        24 descents for 12 leaves. Restored
#                                        md5-identical, rebuilt, re-run green.
# tier_commit does not move: like `logos_09_ctr_leaf_descent`, this gate compiles,
# links and runs a fixture under valgrind, which is per-commit weight the lint
# tier does not carry.
# ADR 0025 S2, THE NODE LAYER (+1 registered test, +0 fixtures, +0 tier_commit).
# PREDICTED 7153/3470/32 (+1/+1/0 off 7152/3469/32), stated BEFORE the
# reconfigure. Decomposed:
#   logos_09_plan_nodes                  GATE, tier_full. `plan_nodes_gate.sh`
#                                        over FOUR fixtures that already exist —
#                                        no new fixture is registered, and that
#                                        is a measurement rather than a saving:
#                                        the node layer emits no code, so the
#                                        only thing a new fixture could assert is
#                                        the trace, which is what this gate reads
#                                        off the fixtures whose ARTIFACTS supply
#                                        the independent side of the comparison
#                                        (deem_join_step_reread's `__hm1`+`__hm2`
#                                        over one drained `__rel_d`,
#                                        deem_batch_scan_drain's three `__it_m`
#                                        bindings, deem_hashmap_source's zero,
#                                        deem_cross_domain_join's one index over
#                                        a container that is never drained).
# tier_commit does not move: the gate compiles four fixtures with `--gen-dir`,
# which is per-commit weight the lint tier does not carry.
#
# ADR 0025 S2, THE REFUSAL CENSUS RE-DERIVED (+1 registered test, +0 fixtures,
# +0 tier_commit). PREDICTED 7154/3471/32 (+1/+1/0 off 7153/3470/32), stated
# BEFORE the reconfigure. Decomposed:
#   logos_09_plan_ground_census          GATE, tier_full. `plan_ground_census_gate.sh`
#                                        over the WHOLE wql_/deem_ pass corpus
#                                        (175 fixtures, already registered — no
#                                        new fixture, and again a measurement
#                                        rather than a saving: the census's
#                                        subject is the corpus AS IT IS, and a
#                                        fixture written to witness a ground
#                                        would be the gate grading its own
#                                        homework. The 15 grounds the corpus does
#                                        NOT reach are recorded as debt instead).
# tier_commit does not move: the gate compiles 175 fixtures with `--gen-dir`
# (~45 s at -P nproc), which is per-commit weight the lint tier does not carry.
#
# ADR 0025 S2h, THE MATERIALIZATION DEBT LEDGER CLOSED (+1 registered test,
# +1 FIXTURE, +0 tier_commit). PREDICTED 7155/3472/32 (+1/+1/0 off 7154/3471/32)
# from the single added `pass/*.expected`; the gate's red reported exactly
# ALL 7155 / -LE imported 3472 / tier_commit 32 before this block was touched.
# Decomposed:
#   logos_02_semantic_core_pass_deem_mat_ground_witness
#                                        FIXTURE, suite_semantic_core. Three
#                                        `deem` queries over ONE iterator source,
#                                        witnessing `MG_REL_BLOCK`,
#                                        `MG_UNDECIDED` and `MG_UNPROVEN`.
#
# ⚠ THIS REVERSES THE S2 BLOCK ABOVE, WHICH SAID A WITNESS FIXTURE WOULD BE THE
# GATE GRADING ITS OWN HOMEWORK. The reversal is deliberate and the earlier
# sentence was right about the RISK and wrong about the ONLY WAY TO TAKE IT. S2
# recorded the unreached grounds as debt because the census's subject is the
# corpus as it is; S2h had to discharge that debt, because ADR 0025 forbids
# retiring the single-pass proof while any ground it carries is unwitnessed —
# a proof cannot be retired on the strength of sentences nobody has compiled.
# (S2j retired it by INVERSION: `plan_insert_drains` carries all eight grounds
# onto nodes. The debt had to be paid first for exactly that reason.)
# What makes this fixture a measurement and not a self-graded green: each query
# carries a RUNTIME oracle over the emitted artifact (row sequence + the PULL
# COUNT of an iterator that has no length and cannot be read twice), and the
# writing of it FOUND TWO THINGS the census could not have — a node whose ground
# was set and whose justification was the empty string (now `access_plan`'s
# `swhy` fallback plus the census's FACT F, probe-paired: reverting the fallback
# reds FACT F on exactly this fixture), and a drain of a source the query never
# names. And it did NOT discharge the fourth ground: `MG_GPATH` turned out to be
# unreachable and was deleted instead, which is the outcome a fixture-writing
# stage has to be able to reach if it is measuring rather than decorating.
# tier_commit does not move: a `pass` fixture registers into suite_semantic_core.
#
# ADR 0025 S3a/S3b, DRAIN -> BUFFER (+1 registered test, +0 fixture,
# +0 tier_commit). PREDICTED 7156/3473/32 (+1/+1/0 off 7155/3472/32) from the
# single added `add_test`; the gate's red then reported exactly
# ALL 7156 / -LE imported 3473 / tier_commit 32 before this block was touched —
# the prediction was written down first, which is the only thing that makes the
# agreement evidence.
# Decomposed:
#   logos_09_drain_import_pair           GATE, suite_semantic_core + tier_full.
#                                        Pins the TWO-LINE import pair that makes
#                                        the Drain node's `Buffer<R>` landing
#                                        resolve at all.
#
# WHY A WHOLE GATE FOR TWO `use` LINES, AND WHY IT IS NOT A LINT OVER PROSE. The
# two lines look like one duplicated line and they are not: a spliced item's own
# `use P;` makes P's names VISIBLE but does not LOAD P, so the trigger module
# must import it too. Removing either half ALONE, one at a time, full stdlib
# rebuild each, restored byte-identical with a green 6/6 checkpoint between and
# after:
#   quote literal alone   1 pass / 5 FAIL   trigger import alone   0 pass / 6 FAIL
# The refusal is ASYMMETRIC and that asymmetry is the hazard the pin exists for:
# the one fixture that survives with the trigger import deleted
# (`deem_batch_scan_drain`) survives because it loads the package transitively
# through Memoria, so anyone who probes this question with the obvious batch
# fixture measures GREEN and deletes "the redundant one". The gate reads its
# artifact clause on `deem_join_step_streams` instead, precisely so a pass is
# evidence about the import pair and not about Memoria's dependency graph.
#
# ⚠ THE GATE RETIRES WITH ITS SUBJECT. Its FACT 2 requires the witness dump to
# carry a `Buffer<` landing, so if the Drain arm ever stops spelling `Buffer` the
# gate goes RED rather than standing guard over a fact nobody needs — and the
# instruction in the failure text is to retire it, not to weaken the assert.
# Both FACT 2 clauses were proved to bite against states that ACTUALLY EXISTED
# rather than by hypothesis: on the pre-S3a corpus snapshot the witness dump has
# 0 spliced `use logos.mem.stream;` lines, and on the pre-S3b snapshot it has 0
# `Buffer<`.
# tier_commit does not move: the gate compiles 6 fixtures with `--gen-dir` and
# registers into tier_full beside the other three ADR 0025 codegen gates.
# ADR 0025 S3f, THE READ-ONCE PAIR AND THE EMPTY LANDING (+2 registered tests,
# +1 FIXTURE, +0 tier_commit). PREDICTED 7158/3475/32 (+2/+2/0 off 7156/3473/32),
# written down BEFORE the reconfigure; measured after it: ALL 7158 / -LE imported
# 3475 / tier_commit 32. Round total off the pin this round STARTED from:
# +3/+3/0 against 7155/3472/32.
# Decomposed:
#   logos_02_semantic_core_pass_deem_drain_buffer_empty
#                                        FIXTURE, suite_semantic_core. The drain
#                                        landing BUILT AND NEVER PUSHED TO — the
#                                        degenerate case §1 has a rule for and
#                                        the corpus was silent about, because
#                                        every other drain fixture lands rows.
#   logos_09_drain_read_once_pair        GATE, suite_semantic_core + tier_full.
#                                        The read-once decision pinned in BOTH
#                                        directions off ONE fixture.
#
# WHY THE PAIR IS THE UNIT. A refusal pinned alone is green on the PESSIMAL
# compiler (drain everything, correct answers, every refusal test still green);
# an admission pinned alone is green on the compiler that never drains — which
# is the miscompile the withdrawal exists to prevent and it is SILENT (the
# second index build reads an iterator the first one spent, the answer goes
# empty). So both halves are read off `deem_join_step_reread`, whose two queries
# differ in exactly one thing — how many times the query names the source:
#   ADMIT  `q_dup`      one naming  -> `let mut __rel_d: DupIter = dup_rows(d);`
#                                      consumed in place; no landing.
#   REFUSE `q_selfstep` two namings -> `__it_d` + `Buffer<(i64,i64)>` landing,
#                                      filled by `push`, read by `as_slice`.
# and each half must carry the plan ground that explains it (`-> stream` /
# `-> no materialization` vs `-> drain on drained: second use`), so an artifact
# and a trace that disagree cannot both be green.
#
# WHY THE BEHAVIOURAL FIXTURES COULD NOT DO THIS. `deem_join_step_reread` and
# the new `deem_drain_buffer_empty` both count the SOURCE's own `next()` calls —
# a strong oracle for "read once" and blind to WHERE the rows went. An emitter
# that kept a private `Vec`, or that drained the admitted query too, gives
# identical pull counts and identical answers. The landing is an artifact fact
# and is read off the artifact.
#
# AND WHY THE EMPTY FIXTURE NEEDED THE GATE. Its empty run asserts 0 rows —
# which a drain-free emitter also produces. What makes it an assertion is the
# source's call log: `TICKS == 1` (consulted once, answered `None`); 0 would mean
# the query never touched it, 2 would mean the landing was built once per naming
# — the spent-iterator defect, also 0 rows on the answer.
#
# ⚠ AND THE LIMIT OF THAT COUNTER WAS MEASURED, NOT ASSUMED. A first writing of
# the fixture claimed `TICKS == 0` would catch an emitter that elided the drain.
# It would not: compiled and run, the SAME fixture with the source named ONCE —
# the admitted shape, `-> stream` / `-> no materialization`, no landing at all —
# reports the same `TICKS` 1 and 4. Every runtime assertion in the file is green
# under an emitter that stopped draining. That is exactly why the gate half
# exists and why the fixture is registered as one half of a pair; neither is
# sufficient alone.
#
# PROBE PAIR ON THE NEW GATE, one perturbation at a time, fixture restored to a
# byte-identical source (md5 b34aa8a0f611dd2236ce62f501a71bad) with a green
# checkpoint between and after: `q_dup` given a second naming (admit -> refuse)
# reds 7 clauses, `q_selfstep` reduced to one naming (refuse -> admit) reds 4.
# ⚠ RECORDED, NOT HIDDEN: one clause (`.push(`) did NOT fire in the second probe
# — a streamed join pushes into its hash bucket too — so it is kept for the
# "landing built and never filled" case but is not one of the clauses that
# separate refuse from admit.
#
# ⚠ CENSUS-GATE NUMBERS MOVED WITH THE FIXTURE, AND ONLY WITH IT.
# `logos_09_plan_ground_census`: fixtures 176 -> 177, drain+sort 10 -> 11,
# `__it_` 10 -> 11, arrange 596 -> 598, index 596 -> 598 (the S2d EQUALITY
# carried the addition unremarked), hash join 493 -> 495. `__ks`, key vector,
# `__ix<k>` (311), already-a-buffer (204) and read-once (18) did NOT move — this
# fixture has no `order by`, no aggregate, no `rel` block, and its read-once
# proof is WITHDRAWN rather than granted. Corpus snapshot before/after S3f:
# `Only in after: deem_drain_buffer_empty.gen`, all 160 pre-existing dumps
# byte-identical. THE SNAPSHOT BASELINE FOR THE NEXT STAGE IS THEREFORE
# 161 dumps / 6,856,383 bytes (corrected from 6,856,379 by the S2i audit — measured twice, byte-identical runs; the chain closes: 6,801,240 + 46,018 + 9,125 = 6,856,383) (was 160 / 6,847,258 after S3b, and 160 /
# 6,801,240 before S3a — that growth closes exactly: 2089 spliced
# `use logos.mem.stream;` lines x 22 bytes + S3b's 60 == 46,018).
# `logos_09_drain_import_pair`'s compile clause went 6/6 -> 7/7 with it: its
# fixture list is EVERY dump carrying a `Buffer<` landing, re-derived by grep
# rather than kept by hand.
#
# ── THE WHOLE ROUND, STAGE BY STAGE, INCLUDING WHAT DID NOT HAPPEN ──────────
#
#   S3a  LANDED. The import pair (`use logos.mem.stream;` in wql.logos AND
#        literally in both `quote_item!`s of `rexpr_walk::emit_fn_quote_blob`).
#        Abuse-direction probe pair, each half removed ALONE, full stdlib
#        rebuild each, byte-restored with a green 6/6 checkpoint between and
#        after: quote literal alone 1/5, trigger import alone 0/6, both 6/0.
#        Pinned by `logos_09_drain_import_pair`.
#   S3b  LANDED. Drain -> Buffer, ACCUMULATOR spelling (two string literals).
#        Measured against the WRAP spelling on the same tree: WRAP +830 corpus
#        bytes / +29 instrs / frame 0x148->0x198; THIS +60 / +20 / 0x148->0x188.
#        Byte-pin, plan_nodes and ground_census did NOT move, which is what says
#        the slice arm was untouched.
#   S3e  LANDED. Census FACT G — the 311 `__ix<k>` permutation vectors counted,
#        plus the per-fixture direction `perm >= ks`. NOT an equality against a
#        Sort node, and the number that refuses the equality is 85.
#   S3f  LANDED (this block). The read-once pair + the empty landing.
#
#   NOT LANDED, EACH REFUSED ON A MEASUREMENT RATHER THAN DEFERRED:
#   * `__ix` -> Sort node emission. 85 of the 311 bindings, in 39 of the 89
#     fixtures that emit them, are the aggregate emitter's group-row enumeration
#     order with NO `__ks` anywhere — a Sort node owning all 311 would assert a
#     materialization for an ordering nobody requested, 85 times. The other 226
#     are ALREADY node-owned under FACT E through `join_sel::sort_key_vector`;
#     what the task described would have been a RENAME of its verdict word to
#     `sort`, and FACT B (`drain + sort == __it_` per fixture, over the PRELUDE
#     plane) reds 89 fixtures on exactly that rename. Recorded in the census
#     gate's FACT G header.
#   * indices-vs-rows / deleting the `streams` param from the four frags: the
#     same measurement blocks it — the buckets that would hold ROWS are the ones
#     the 85 non-sort bindings feed.
#   * `plan_mark_single_pass` dies: DONE at S2j, and not by deletion. The S2h
#     refusal stands as measured — dropping the proof outright makes every query
#     pessimal (11 artifacts, +2,953 bytes then, +3,061 on today's corpus) and no
#     runtime fixture can see it. So the grounds MOVED instead: the walk now
#     inserts the `Drain`/`Sort` node directly (`plan_insert_drains`) and the
#     `once`/`owhy` side channel is gone. Corpus text-preserving, `diff -rq`
#     empty at 161 dumps / 6,856,383 bytes. What is still owed is the OTHER half:
#     the second read refused by `Rewind` rather than by a planner walk.
#   * S3d, the slice arm dies: NOT STARTED. `logos_09_slice_scan_codegen`'s
#     golden therefore still shows the pre-batch slice loop ON PURPOSE, and it
#     transitioned this round through the BYTE-COMPARABLE arm (empty diff), not
#     the measured-equal one — see that gate's header for the arithmetic that
#     closes it (2089 x 22 + 60 == 46,018 == the whole corpus growth, leaving no
#     unexplained byte).
#
# ADR 0025 S2j, THE INVERSION AND THE TYPING DOOR'S FIRST HALF (+2 registered
# tests, +2 FIXTURES, +0 tier_commit). PREDICTED 7160/3477/32 (+2/+2/0 off
# 7158/3475/32), written down BEFORE the reconfigure; measured after it: ALL 7160
# / -LE imported 3477 / tier_commit 32. The two are a PAIR and are priced as one
# stage: neither half is an oracle alone.
# Decomposed:
#   logos_02_semantic_core_pass_stream_rewind_door_admitted
#                                        FIXTURE, suite_semantic_core. `Buffer`
#                                        through `read_again<S: Rewind>`, and the
#                                        second pass asserted to yield the SAME
#                                        three rows in order — a compile-only
#                                        admission would pass a `Rewind` impl that
#                                        re-lands nothing.
#   logos_06_diagnostics_fail_stream_rewind_door_refused
#                                        FIXTURE, suite_diagnostics. The SAME
#                                        signature, a `BatchStream` with no
#                                        `Rewind` impl (the shape a walk has), and
#                                        the diagnostic pinned verbatim.
# tier_commit does not move: both register through the `.expected` globs beside
# the rest of the corpus. ⚠ AND THE PAIR IS SPLIT ACROSS TWO SUITES by the
# harness's own rule (pass -> semantic_core, fail -> diagnostics), so nothing in
# the registry says these two belong together — which is why each fixture's
# header names the other by path, and why they are priced here as one stage.
#
# ── THE WHOLE ROUND, STAGE BY STAGE, INCLUDING WHAT DID NOT HAPPEN ──────────
#
#   I1  LANDED. THE INVERSION. `plan_mark_single_pass` -> `plan_insert_drains`
#       (`stdlib/mem/wql/plan_walker.logos`): the walk that used to RECORD a
#       per-rel read-once proof now INSERTS the `Drain`/`Sort` node directly,
#       carrying the same eight grounds through the same `js_reads_once`
#       cascade. `once`/`owhy` leave `AccessPlan` entirely
#       (`stdlib/mem/wql/access_plan.logos`), `access_plan_decide_mode` recovers
#       "reads it once" as the ABSENCE of a drain node, and
#       `access_plan_plan_nodes` — the third pass that existed only to turn the
#       boolean into the node — is gone with its two call sites.
#       ⚠ THE ORACLE IS THE CORPUS, NOT THE SUITE. Text-preserving: `diff -rq`
#       EMPTY over 161 dumps / 6,856,383 bytes, the S3f baseline unchanged in
#       both directions. That is what makes this an inversion of MECHANISM and
#       not a change of plan — and it is also why L2 alone could not have told
#       the two apart.
#       ⚠ AND IT IS THE CHANGE S2h REFUSED, TAKEN THE OTHER WAY. S2h measured
#       the BARE deletion (the proof dropped with nothing in its place): 11
#       artifacts move, +2,953 bytes then, +3,061 re-measured on today's corpus,
#       every query pessimal, and NO runtime fixture can see it because a
#       conservative plan returns the same rows. The refusal stands; what the
#       grounds needed was somewhere to go.
#   I2  LANDED, ONE HALF OF TWO. THE TYPING DOOR, as a registered pair:
#       `tests/logos/fail/stream_rewind_door_refused.logos` (a non-`Rewind`
#       stream refused at `read_again<S: Rewind>`) and
#       `tests/logos/pass/stream_rewind_door_admitted.logos` (`Buffer<i64>`
#       admitted through the same signature, and behaviourally re-read).
#       WHAT IS PINNED is that the type-level door EXISTS and SEPARATES. What is
#       NOT: the wql emitter does not route through it yet — a second read is
#       still refused by a PLANNER — and both fixtures' headers,
#       `stdlib/lang/stream/stream.logos`'s `Rewind` doc and
#       `plan_insert_drains`'s own header say so in the same words, so the open
#       half is stated in three places and claimed in none.
#       PROBE PAIR, one perturbation at a time, on copies outside the tree so the
#       registered files were never edited: the refuse half given
#       `impl Rewind for WalkIter` and nothing else compiles (rc 0, diagnostic
#       gone, that test red — the bound is what refuses); the admit half's own
#       `read_again` called with a second non-`Rewind` stream is refused (rc 1,
#       same message — the admission is a check, not a signature that admits
#       everything). Both directions therefore have a witness that the OTHER
#       direction's defect would red.
#
#   NOT LANDED, REFUSED ON A MEASUREMENT RATHER THAN DEFERRED:
#   * S3d, THE SLICE ARM DIES: BUILT, MEASURED, REVERTED — no longer "not
#     started", and the byte-pin's measured-equal arm was REFUSED BY THE
#     MEASUREMENT rather than left unexamined. In order:
#       D0  BASELINE pinned before anything was touched (161 / 6,856,383).
#       D1  FAIL-FAST PROBE, hand-written, no stdlib rebuild: is a one-packet
#           `SliceStream<R>` over a borrowed slice affordable at all?
#       D2  SHAPE SURVEY, over the pinned corpus rather than over the emitter's
#           source: 98 of the 161 dumps carry 379 indexed slice loops, against 5
#           dumps carrying a `next_batch()` loop. The arm is the corpus's
#           majority shape, which is what makes its codegen a price and not a
#           detail.
#       D3  VOCABULARY UNIT minted (`SliceStream<R>`, one packet then `None`).
#       D4  EMITTER COLLAPSE: both sites (the `emit_simple` else-arm and
#           `chain_nest_frag`'s base loop) through one fragment.
#       D5  THE BYTE-PIN, MEASURED-EQUAL ARM — AND THE ARM WAS NOT TAKEN.
#           `slice_scan_run`, same fixture, disassembled both ways:
#             BASE   59 instructions · 242 bytes .text · frame 0x78
#             NEW   128 instructions · 528 bytes .text · frame 0x108
#           +69 instructions, +286 bytes, frame doubled, for a source that is
#           ALREADY materialized. "OR measured equal" is a licence to re-golden
#           when the emitted code is equivalent; the measurement says it is not,
#           so the golden did not move and the round did not spend it.
#       D6  CORPUS ORACLE — the thing L2 could not see, run because D5 is one
#           function and the arm is 379 loops.
#       D7  CLASSIFY BEFORE TOUCHING, minimal repro, one variable at a time:
#           the emitted join-order branch puts the stream in an ARM scope and the
#           sort's key vector at FUNCTION scope, and the packet-borrowed key is
#           then refused — `'__bb0' does not live long enough … borrowed by
#           '__ks'` (E0597) — though the rows live in the caller's slice, which
#           outlives everything. ONE arm compiles (lt2, rc 0); TWO SIBLING ARMS
#           of the same shape are refused (lt4, rc 1); the same two arms with the
#           PRE-COLLAPSE indexed loop compile (lt5, rc 0). Re-measured on today's
#           compiler while writing this block, not quoted from the round's notes.
#       D8  STOP, with the reason: the blocker is the borrow-provenance
#           over-refusal class (the D1-residual task), not the batch design. A
#           collapse landed on top of it would have bought +286 bytes per slice
#           scan AND a scoping rule the emitter has to route around.
#       D9  RESTORE PROVED, not assumed: `SliceStream` is absent from `stdlib/`,
#           the golden is untouched, and the corpus is back at the D0 baseline.
#     The record of (1) and (2) lives in `tests/logos/slice_scan_codegen_gate.sh`'s
#     header, beside the clause it is about.
#
#   ══ 2026-08-14 — S5-D4: D7's BLOCKER IS CLOSED, AT THE CHECKER ═══════════
#   D8 stopped on "the borrow-provenance over-refusal class, not the batch
#   design". That diagnosis is now a fix, and the fix is in the CHECKER, which
#   is where D7 said the defect was:
#
#     THE RECORDED REPRO DOES NOT RUN AS-IS, AND THAT IS THE FIRST FINDING.
#     `sandbox/s3d_slice_arm_repro/{lt2,lt4}.logos` BOTH fail rc 1 with
#     `unknown generic type 'SliceStream'` — D9 reverted the vocabulary unit out
#     of stdlib, so anyone re-measuring from those files reads an rc-1/rc-1 pair
#     and concludes the wrong thing. Re-minted inside the probe file, D7's triple
#     reproduces EXACTLY (q2 rc 0 · q4 rc 1 · q5 rc 0).
#
#     ROOTED TO AN 8-LINE PROGRAM WITH NO STREAM IN IT. Not the packet, not
#     `unwrap`, not `#[borrow_carrying]`, not arm-siblinghood, not a name
#     collision — each refuted by its own single-variable probe (r1-r5, m1-mA in
#     `sandbox/s5_lt/`). The minimum: a `Vec<str>` at outer scope, and TWO push
#     sites reached through a REFERENCE-TYPED LOCAL declared in an inner scope.
#
#     THE ACTUAL MECHANISM, which is NOT what the shape survey suggested. Arm 1
#     records `b` — the reference LOCAL — as a §B6 borrow source of `ks`; `b`
#     dies at the block's `}`; `ks` is then marked dangling; and the FIRST
#     LATER USE of `ks` is refused. One arm passes only because a `return ks`
#     is a MOVE (`consume`) and not a live read; two arms fail because arm 2's
#     `push` IS one. So "one loan site vs two" was the symptom; "is `ks` read
#     again after the block" is the trigger.
#
#     THE FIX, and it is one arm in one switch: `collect_ref_sources_paths`'
#     `AddrOfTemp` case emitted the place's ROOT LOCAL. When the place walk went
#     THROUGH a reference (`b[i]`, `b.f`, `*b`, `b[a..c]` with `b: &T`) the
#     storage borrowed is the POINTEE, whose life is whatever `b` itself
#     borrows — so the arm now emits `ref_sources_under(root)`, which is exactly
#     what the neighbouring `VarRef` arm has always done for the plain copy
#     (`o = r` emits r's sources, never `r`). `BorrowPlace` carries a new
#     `through_ref` bit set by the walker; the LOAN channel's policy (root at
#     the reference variable, for reborrow exclusivity) is untouched, which is
#     why the bit exists instead of a second walker.
#     Fire-counted: `LOGOS_DUMP_BC_THRUREF=1` (`fired=` per compile; 0 on the
#     direct-from-parameter twin, ≥1 on every probe that moved).
#
#     THE PAIR, one variable — the referent's ORIGIN, nothing else
#     (`sandbox/s5d_pair/`):
#       pA  `let b: &[Row] = rows;` (a PARAMETER)  → rc 0   (was rc 1)
#       pB  `let v: [Row;1] = …; let b: &[Row;1] = &v;` (a dying LOCAL)
#                                                  → rc 1, E0597 naming **`v`**
#     The refusal SURVIVES and now names the thing that dies. It is not a
#     weakening in the other direction either: with `b` outliving `v`, the old
#     rule emitted `b`, saw nothing die, and ADMITTED the dangle.
#
#     BLAST: whole stdlib rebuilds; L2 2120/2120 + 36 gates; the tier_full sweep
#     81/81; and the corpus snapshot is BYTE-IDENTICAL (166 dumps / 7,649,819,
#     `diff -rq` empty) — a checker change may not move an artifact, and this
#     one does not.
#
#   ⚠ AND THE SLICE-ARM COLLAPSE IS STILL NOT LANDED — the door is open, the
#   MEASUREMENT still refuses it. D5's numbers (59 → 128 instructions, 242 → 528
#   bytes of `.text`, frame 0x78 → 0x108, for an ALREADY-materialized source) are
#   what the byte-pin's "OR measured equal" arm has to clear, and they are a
#   fact about codegen that a checker fix cannot change. So the blocker count
#   goes from TWO reasons to ONE, and the surviving one is a number rather than
#   a compiler bug. ⚠ A CONFLICT IS RECORDED RATHER THAN RESOLVED: a later note
#   quotes the collapse as "-2 instructions per ROW, favourable", which is
#   consistent with D5's +69 only if one is per-loop setup and the other
#   per-iteration. Both cannot be summarised as one verdict, and "a trade" is
#   not "measured equal" — landing it is a design call with a re-measurement
#   under it, not a licence this round holds.
#
#   ══ 2026-08-14 — S5-D5: THE AGGREGATE PULLS BATCHES (S4's other half) ═════
#   S4 proved the fold single-pass at the OPERATOR and could not claim it,
#   because `emit_aggregate`'s base loop was still `while __i0 < (src).len()`.
#   `plan_walker.logos` recorded the one-sided attempt and its failure verbatim
#   (`deem_batch_scan_drain`: `'…LeafWalk' has no method 'len'`). This is the
#   PAIR, both halves in one step:
#     EMITTER  `emit_aggregate`'s base nest routes through `batch_scan_frag` —
#              §1's ONE shape, the same function `emit_simple`'s streamed arm
#              and `chain_nest_frag`'s join base already call. Third and last
#              site. GATED on three facts the plan CARRIES: `pure_group` (the
#              representative class seeds `__g_row.push(__i0)`, and a global row
#              ORDINAL is unspellable in a batch pull — that class keeps the
#              indexed walk and says so), the producer's batch flag, and the
#              plan's own drain plane.
#     PLANNER  the pure class stops claiming a Drain it no longer performs.
#              ⚠ `ap_effective_batch` and not `prm.rel_batch[ri]`:
#              `plan_apply_access` — which installs the PUSHDOWN-CHOSEN op's
#              batch flag — runs AFTER `plan_insert_drains`, so reading the
#              field there is reading it before it is written, and the proof
#              would have been about a producer the emitter never calls.
#   MEASURED, not asserted. The corpus moved EXACTLY ONE FILE:
#     166 dumps, −23 bytes, `diff -rq` names `deem_batch_scan_drain.gen` alone.
#     `let mut __it_m: …LeafWalk` + `let mut __rel_m: Buffer<(u64,u64)>` collapse
#     to ONE binding — the walk IS the source — and the fold now runs inside the
#     `next_batch()` loop. One full pass over the data and one Buffer removed.
#   GATES MOVED WITH THE STAGE, each delta attributed to that one query:
#     drain+sort 13 → 12 (drain 8 → 7) · `__it_` 13 → 12 (measured IN the
#     fixture, 2 → 1, not inferred from the corpus difference) · read-once
#     18 → 19. Everything else HELD — arrange 598, index 598, hash-join 495,
#     `__ks` 127, `__ix<k>` 319, container 204, elided 8, group frame
#     152/208/13/7 — which is the control that says this is one decision and not
#     a shape change: the FOLD did not move, only what the rows arrive in.
#   `logos_09_plan_nodes` was RE-AUTHORED, not relaxed. Its clause asserted "the
#   aggregate's re-read was NAMED"; there is no re-read to name, and pinning a
#   ground the compiler correctly stopped emitting is pinning a defect. Three
#   assertions replace it: drain == 0 (so a drain RETURNING is red), read-once
#   == 2 (the absence is still a POSITIVE line), and — the independent channel —
#   the emitted `parity_sums_run` must contain `next_batch()` and no `Buffer<`.
#   A one-sided change would leave the plan clause green and that one red, which
#   is exactly the failure S4 measured.
#   ⚠ THE NEW ARM HAS NO CORPUS WITNESS, AND WAS MEASURED OUT OF TREE RATHER
#   THAN LEFT UNEXECUTED. A PURE aggregate over a ROW-at-a-time producer keeps
#   its drain on a new sentence; the corpus's only two rel-registered aggregate
#   sources are `deem_batch_scan_drain`'s batch family (now proved) and
#   `deem_pushdown_all_shapes`' representative-class query, so nothing in it
#   reaches that arm. `sandbox/s5d_aggprobe/pure_rowsrc.logos` does: a pure
#   aggregate over `MapSource::rel entry` states the ROWS-not-batches ground,
#   compiles, and runs its 6-pull / 2-group oracle green under `run_test.sh`.
#   It is NOT added as a fixture — that moves the pinned census — and the
#   trade-off is written here so the next reader finds a decision, not a gap.
#   * THE TYPING DOOR'S SECOND HALF (the emitter's second read refused BY THE
#     TYPE): open, and now open with a fixture pair standing under it, so its
#     landing will be a change of mechanism with both directions already pinned.
#
# ══ ADR 0025 S3 — ORDER AS A FACT, STAGE BY STAGE ══════════════════════════
#
# The census's method is "PREDICT the count, then measure", and a stage that is
# summarised only by its delta is a number with no subject. What follows is what
# each step of S3 DID, in order, and — the half a summary always drops — WHAT
# THE TREE DOES NOT CONTAIN, so the next stage does not go looking for it.
#
#   S3.0  RE-BASELINE the corpus oracle on this tree before touching it. Build
#         confirmed current first: a baseline taken against a stale build is a
#         measurement of the previous stage.
#   S3.1  THE ORDER FACTS TRAVEL FROM THE TYPE. `o`/`r`/`n` natspec flags from
#         `producer_impls_trait_fn` (OrderedBy / Bidirectional / RandomAccess)
#         emitted into the same `!` flag SET as `i`/`b`, so membership answers
#         and no existing reader changes (`src/compiler/sema_expr.cpp`,
#         `src/compiler/sema_collect.cpp`, `src/compiler/sema_impl.hpp`).
#         (b) FIRE-COUNT CONTROL: a permanent `LOGOS_TRACE_NATSPEC` instrument
#         on the only channel by which producer capabilities reach the planner.
#         It is consumed at metaprog time and appears in NO artifact, so
#         "built but never reached" and "reached and ignored" are otherwise the
#         same observation.
#         (c) THE DECLARATION HALF: `order <rel> = <col>;` — no grammar rule
#         needed, it is `rel_bind`'s shape with a data lead, like `size` —
#         collected with the column-name check, emitted as the `^<col>` natspec
#         section, parsed into `MacroParams.rel_ordered` / `rel_bidir` /
#         `rel_randacc` / `rel_ordcol`. BOTH generated family arms declare it
#         (`stdlib/lcm/canon/container_item.logos`). The type says THAT the rows
#         are ordered; only the declaration says by WHICH column, because
#         `OrderedBy<u64>` names a key TYPE and a row can have two `u64`s.
#   S3.2  THE REFUSALS, IN PAIRS, and SPLIT ON PURPOSE. `order` over a producer
#         whose return type does not implement `OrderedBy` is refused at SPEC
#         time (`tests/logos/fail/deem_order_not_ordered.logos`); `order` naming
#         a non-column is refused at COLLECT time
#         (`tests/logos/fail/deem_order_unknown_column.logos`). The split is not
#         cosmetic: collect runs over a partly populated impl graph, and asking
#         the type question there refuses working code. Checked in the ABUSE
#         direction — admitting the first case makes the planner delete a Sort
#         node over unsorted rows, i.e. a WRONG ANSWER, not a slow one.
#   S3.3  THE ELISION. `ap_order_is_noop` (4 required clauses) in
#         `plan_prove_once`'s Simple arm; the decision is recorded ONCE on
#         `AccessPlan.ord_noop` (`stdlib/mem/wql/access_plan.logos`), carried to
#         `MacroParams.rel_ord_noop` by `plan_apply_access` exactly as `rel_node`
#         is (`stdlib/mem/wql/params.logos`), and read by `emit_simple`, which
#         CLEARS `mods.has_sort`. New ground `MG_ORDERED_SOURCE` — the second
#         ground for the ABSENCE of a node, extending `MG_CONTAINER`'s precedent.
#   S3.4  THE ARTIFACT. `emit_simple`'s admitted arm is a bare streamed
#         `next_batch()` loop: no `Buffer<`, no `__ix0`, no `__ks`, no
#         `__rel_m_sl`, no insertion sort. The refuse twin keeps all five. The
#         `limit` harvest falls out with NO new mechanism — it is the streamed
#         arm's existing `__out.len() < (3i64)` break, twice (outer leaf pull +
#         inner row loop), with no landing in front of it.
#   S3.5  THE GATE REGISTERED: `logos_09_order_elision_pair`
#         (`tests/logos/order_elision_pair_gate.sh`), `tier_commit` because the
#         wrong direction of this decision is a wrong ANSWER. 15 clauses, every
#         count PREDICTED. One prediction was wrong on first run (`__rel_m_sl`
#         3 against 4 — the binding counts beside its three uses) and is
#         corrected IN the gate WITH the reason, not silently.
#   S3.6  CENSUS MOVED WITH THE STAGE, delta predicted before measuring.
#   S3.7  GATE-LINT RED, CLASSIFIED NOT SUPPRESSED: [R1-exit-undecidable] on
#         `exit` inside the gate's awk program. Fixed AT THE CLASS by removing
#         awk's `exit` (a `done` flag), so exactly one meaning of the word
#         survives in the file, rather than annotating past the rule.
#   S3.8  FULL GATES + the leaf-count oracles + the corpus.
#
# ── S3-desc, THE TRAVERSAL HARVEST (Victor's §3 axis) ──────────────────────
#
#   T0    RE-BASELINE on this tree, build confirmed current.
#   T1    THE CONTAINER PRIMITIVE: `land_end()` on BOTH generated family walks
#         (ordered map + positional), DELEGATING to
#         `RandomAccess::seek_nth(size())` instead of assigning `at`/`clo`/`chi`
#         — so the clamp, the ordinal origin and the `endr` convention exist
#         once, and "the backward scan lands in ONE seek_nth, never a skip loop"
#         is true by construction rather than by assertion.
#   T2    THE PLAN CARRIES THE DIRECTION: `AccessPlan.ord_rev` +
#         `MacroParams.rel_ord_rev` + `rel_src_ord_rev`, copied by
#         `plan_apply_access` exactly as `ord_noop` is.
#   T3    THE REFUSAL CLAUSES, in the abuse direction: `desc` requires
#         `rel_bidir` AND `rel_randacc` AND `rel_batch`, each by name.
#   T4    THE EMITTER: `batch_scan_rev_frag` (land_end, `prev_batch` outer,
#         decrementing inner loop), selected from the plan's `rel_ord_rev`.
#   T5    NEW GROUND `MG_ORDERED_SOURCE_REV`, kept DISTINCT from
#         `MG_ORDERED_SOURCE` (the 4th absence ground), with its own access line
#         and explain sentence.
#   T6    THE FIXTURES, split at a real seam: the family admit/refuse set
#         (`tests/logos/pass/deem_order_desc_elision.logos`) and a forward-only
#         ordered source for the traversal refusal
#         (`tests/logos/pass/deem_order_desc_forward_only.logos`).
#   T7    THE GATE: `logos_09_order_desc_pair`
#         (`tests/logos/order_desc_pair_gate.sh`), `tier_commit`, 34 clauses,
#         every count PREDICTED from measurement.
#   T8    CONTROL AT THE DECISION SITE: the three `desc` clauses deleted from
#         `ap_order_is_noop`, full stdlib rebuild, wrong answer measured,
#         RESTORED and re-measured green.
#   T9    THE DESCENT ORACLES EXTENDED — stricter, never weakened: 3 new clauses
#         on both container families and clause 6 tightened `2*LEAVES+2` ->
#         `3*LEAVES+3` (`tests/logos/ctr_leaf_descent_gate.sh` over
#         `tests/logos/pass/ctr_leaf_descent_count.logos` and
#         `tests/logos/pass/ctr_vec_leaf_descent_count.logos`).
#   T10   BLAST RADIUS: `tests/logos/pass/deem_batch_scan_drain.logos`'s two
#         `desc` queries would have silently lost the fixture's sorted-drain leg.
#   T11   `logos_09_plan_nodes` RED, classified and re-pinned STRICTER
#         (`tests/logos/plan_nodes_gate.sh`).
#   T12   `logos_09_plan_ground_census`: INHERITED RED measured BEFORE anything
#         was re-pinned (`tests/logos/plan_ground_census_gate.sh`).
#   T13   THE CENSUS FIXED AT THE CLASS: the "no materialization on <ground>"
#         line is PARSED now, not pattern-matched against one hardcoded ground.
#   T14   TWO ERRORS CANCELLING, caught and recorded.
#   T15   CENSUS MOVED WITH THE STAGE; delta PREDICTED before measuring.
#   T16   FULL GATES + the leaf-count oracles + the corpus.
#
# ── THE DESCENT ORACLES' OWN CONTROL PAIRS, EXECUTED ───────────────────────
#
# T9 extended two gates; an extension nobody perturbed is a clause that has
# never been shown to be able to fail. Both directions were RUN, on copies
# outside the tree for the fixture half and on a full stdlib rebuild for the
# primitive half, and the tree was restored and re-measured green between them.
#
#   (1) THE PERTURBATION THAT DOUBLES THE DESCENT. A second complete backward
#       traversal added to each fixture (its own accumulators, asserted equal to
#       the first, so the PROGRAM still exits 0 and the gate is judging counts
#       and not a crash). MEASURED, both red at clause 7, exit 1: ordered
#       `rev_descents` 16 against LEAVES=8 (`rev_pulls` 18, landing 3, total 36
#       against 27); positional `rev_descents` 24 against LEAVES=12
#       (`rev_pulls` 26, landing 3, total 52 against 39).
#   (2) THE WRONG-PRIMITIVE ABUSE DIRECTION. Both families' `land_end` rewritten
#       to find the end by DESCENDING (`c.seek(endr-1)` before assigning the
#       fields) instead of delegating to `seek_nth` — the same landing, one
#       descent nobody asked for — and the whole stdlib rebuilt. MEASURED, both
#       red, exit 1: total descents 28 against 27 (ordered) and 40 against 39
#       (positional).
#       ⚠ AND IT RED AT CLAUSE 6, NOT CLAUSE 9, WHICH THE GATE'S OWN PROSE HAD
#       CLAIMED. The landing count stayed 2 in both runs: clause 9's edge is
#       CALLER-QUALIFIED (walk constructor -> seek), and a descent paid inside
#       `land_end` is a different caller, so it lands in the unqualified total
#       and nowhere else. The clause was NOT weakened — it is the one that
#       catches a third constructed walk — and the two messages were corrected
#       to stop making each other's claim. Restored, rebuilt, both green.
#
# ── WHAT S3 DOES NOT CONTAIN (recorded, never invented) ────────────────────
#
#   * `offset` DOES NOT EXIST. No keyword in `stdlib/mem/wql/grammars/wql.peg`,
#     no field in `stdlib/mem/wql/plan.logos`, no node in
#     `stdlib/mem/wql/lower.logos`, no fixture. §3's "offset/limit push down as
#     ONE seek_nth instead of a skip loop" therefore HAS NO SURFACE TO LAND ON
#     for its offset half: there is no skip loop to replace, because there is no
#     way to ask for one. Recorded in `stdlib/lang/stream/stream.logos`.
#   * SUPERSEDED, CORRECTED: the prior stage recorded that "`seek_nth` therefore
#     has no wql consumer and cannot acquire one". It DID acquire one — through
#     the DIRECTION axis rather than the ORDINAL one: `land_end()` is
#     `seek_nth(size())` and every emitted `desc` scan opens with it, pinned at
#     ZERO descents by the leaf-descent gate's clause 9. What is still missing is
#     only a query surface that asks for a position BY ORDINAL.
#   * NO SOURCE IN THE TREE IS `OrderedBy` + `Bidirectional` BUT NOT
#     `RandomAccess`. The three `desc` clauses cannot be exercised SEPARATELY by
#     any fixture: the ordered producers are (a) generated family walks, which
#     have all three, and (b) hand-written forward-only iterators, which have
#     none. `tests/logos/pass/deem_order_desc_forward_only.logos` fires all three
#     at once. Their separation is proved by CONTROL (T8: deleted together,
#     wrong answer measured, restored) and NOT by three fixtures.
#   * NO ROW-AT-A-TIME BACKWARD SCAN SHAPE EXISTS in the emitter — only the
#     leaf-batch one (`batch_scan_rev_frag`). That is why `rel_batch` is a
#     REQUIRED clause and not an optimisation: without it the planner would clear
#     `has_sort` for a non-batch producer and the FORWARD row loop would answer a
#     `desc` query. Closed at the registration/decision site, because a permissive
#     defect is invisible to a green corpus by construction.
#   * `BTreeMapIter` / `HashMapIter` ARE NOT ON THIS PLANE: they implement
#     `Iterator`, not `BatchStream`, and neither declares `OrderedBy`. The ADR's
#     "BTreeMap-iter sources would declare OrderedBy too" has no subject in the
#     tree today.
#   * COMPILER DEFECT, OUT OF SCOPE, minimal repro recorded: a module holding a
#     `static mut` + a container-family deem + a native-source deem fails at
#     `logosc-metaprog: jit add_module: Duplicate definition of symbol 'test$…'`
#     — two metaprog rounds re-add the module's static to the JIT. It FORCED the
#     T6 fixture split (which was the correct seam regardless). Not fixed here.
#
# ADR 0025 S3 moved these by +4 / +4 / +1, and the delta was PREDICTED before
# the gate was run: three fixtures (`pass/deem_order_elision`, and the two
# refusal halves `fail/deem_order_not_ordered` + `fail/deem_order_unknown_column`)
# and one registered gate (`logos_09_order_elision_pair`), of which only the
# gate carries `tier_commit`. The measured move was exactly that.
# ADR 0025 S3-desc moved them again by +3 / +3 / +1, PREDICTED before measuring:
# two fixtures (`pass/deem_order_desc_elision` — the family admit/refuse set —
# and `pass/deem_order_desc_forward_only`, which is a separate file because a
# module holding a `static mut`, a family deem and a native-source deem hits a
# metaprog/JIT duplicate-symbol defect) plus one registered gate
# (`logos_09_order_desc_pair`), of which only the gate carries `tier_commit`.
# The descent gates and `deem_batch_scan_drain` were EXTENDED and EDITED, not
# added, so they move nothing here — which is the arithmetic that made the
# prediction checkable.
#
# ⚠ AND THE PREDICTION FAILED ON FIRST MEASUREMENT, +1/+1/+1 AGAINST +3/+3/+1 —
# THE GATE EARNING ITS KEEP, EXACTLY AS ITS OWN MESSAGE SAYS. The cause is worth
# recording because it is the 12th gate-lie form (A TEST MISSING) arriving by a
# route with no diagnostic at all: a `pass/*.logos` fixture is registered ONLY
# if a sibling `.expected` file exists, and both new fixtures had none. They
# compiled, they ran green under the gate that reads their artifacts, and they
# were in NO suite — so `test-levels.sh` would have reported a clean tree while
# two of this stage's three subjects never executed. Nothing red would have been
# visible; only the count was. The fix was the two `.expected` files, after
# which the measurement matched the prediction exactly.
#
# ADR 0025 S4 moved them by +2 / +2 / +1: one fixture
# (`pass/wql_group_single_pass_fold_e2e`, WITH its `.expected` — the 12th
# gate-lie form is now a thing this stage checks first rather than discovers)
# and one registered lint (`logos_00_agg_frag_single_site`, `tier_commit`).
#
# ADR 0025 §8 (S4-naming — THE GROUP FRAME ENTERS THE PLAN VOCABULARY) moves
# them by +1 / +1 / +1, PREDICTED before the gate was run and measured exactly:
# ONE registered gate, `logos_09_group_frame_naming` (`tier_commit`), and NO new
# fixture — the stage's subject is `pass/wql_group_single_pass_fold_e2e`, which
# S4 already registered and which already witnesses all four of the new grounds
# (6 group frames, 12 accumulators, one `avg` count column, two representative
# rows). A stage that names a class does not need a new fixture to name it with;
# writing one would have added a second copy of the same six queries and moved
# three numbers here for nothing.
# 2026-08-14 — ADR 0025 S5 (the streaming return surface, §12 `buffered`).
# PREDICTED 7171 / 3488 / 36 (+1 / +1 / 0) BEFORE the reconfigure and measured
# IDENTICAL after. ONE new fixture with its `.expected`
# (`pass/deem_stream_return_surface`), and NO new gate: the stage's claim is a
# PROTOCOL claim (exactly one packet for the `buffered` form; an empty result is
# a packet and not an absence), and a protocol is asserted at `next()` by a
# consumer, not by an artifact grep. tier_commit therefore does not move.
# ⚠ WHAT DID NOT MOVE, AND IS THE POINT OF THE STAGE: the Vec surface. All 505
# emitted `*_run` entries are unchanged and the corpus delta is PURE ADDITION —
# measured as a line multiset over the 165-dump snapshot, ZERO lines of the
# baseline disappeared, 486 `*_stream` entries appeared, +567,879 bytes (+8.0%).
# That is why the codegen byte-pin `logos_09_slice_scan_codegen` needed no
# re-golden: it pins ONE function's text and this change adds siblings.
# S5-PIPELINE (§12's composition oracle). PREDICTED 7172 / 3489 / 36
# (+1 / +1 / 0) BEFORE the reconfigure and measured IDENTICAL after. ONE new
# fixture with its `.expected` (`pass/deem_pipeline_chain`), and NO new gate,
# for the same reason the stage above added none: the claim is a PROTOCOL claim
# counted at `next()` by a consumer — SEAM 1 in packets (exactly 1, the
# `buffered` form) and SEAM 2 in PULLS through the chained source (3 of 12 under
# `limit 3`, 12 of 12 unbounded as the control) — and no artifact grep can see a
# pull count. tier_commit therefore does not move.
# ⚠ WHAT THE FIXTURE DOES NOT ASSERT, both by measurement rather than omission:
# direct-over-direct (the `direct` form is not landed — the ADR's S5 bullet
# carries the three-way probe `s5d/pd1..pd3`, all rc 1 byte-identical), and the
# OUTPUT-seam `Drain` node (deliberately not inserted at S5; with `direct`
# absent the answer is constant across all 486 entries). "The plan says so" is
# therefore asserted at SEAM 2, where the plan has two answers to give and gives
# the positive-absence one (`no materialization … consumes it where it stands`).
# S6-A (ADR 0025 §2/S6 — the row-major batch layout) adds TWO registrations and
# PREDICTED both before the reconfigure: `pass/deem_rowmajor_batch_source` (the
# fixture) and `logos_09_rowmajor_batch_layout` (the artifact gate, tier_full).
# +2 ALL, +2 -LE imported, +0 tier_commit — measured 7174 / 3491 / 36, exactly
# the prediction. tier_commit does not move because reading the WRONG layout
# does not compile (`slice has no method 'a_at'`), so the commit tier already
# reds through the fixture; the gate is for the case that compiles and reads
# wrong.
# S6-B (ADR 0025 §10 — the DBSP seam) adds ONE registration and PREDICTED it
# before the reconfigure: `pass/stream_weighted_epoch_seam` (the boundary
# fixture), and NO gate. +1 ALL, +1 -LE imported, +0 tier_commit — measured
# 7175 / 3492 / 36, exactly the prediction. No gate because the claims are
# VALUE claims a running program answers (an epoch is one batch; `Some(empty)`
# != `None`; a mixed-sign packet folds to the same accumulator as the two
# constant-weight epochs it replaces; a `Buffer` replayed across an epoch
# boundary is z⁻¹) — there is no emitted artifact to grep, because the emitter
# is deliberately UNMOVED: `<q>_apply` still takes `(__src, __wd, &[R])` and
# the consumption seam is declared, not taken (ADR §10). The corpus artifact
# control for that "unmoved" claim is the byte-identical snapshot, not a
# registration.
# THE #47 ENTRY TICKET (ADR 0025 — the criteria and their instruments) adds TWO
# registrations and PREDICTED both before the reconfigure:
# `pass/deem_pipeline_handle_seam` (the pipeline arm whose q1 reads a CONTAINER
# HANDLE — the arm the S5 audit named as missing, without which criterion 3's
# reading is blind by construction) and `logos_09_rc_seam_hot_path` (the
# non-blind reference-count instrument that reads it, tier_full). +2 ALL,
# +2 -LE imported, +0 tier_commit — measured 7177 / 3494 / 36, exactly the
# prediction. tier_commit does not move because the fixture's own runtime oracle
# (one packet at seam 1; 3-of-8 pull-through with its unbounded control) already
# reds at the commit tier, while the ARTIFACT reading needs objdump and two full
# compiles. The criterion-1 instrument
# (`tests/logos/criterion1_materialization_instrument.sh`) adds NO registration
# and that is a decision with a reason, recorded in
# `docs/adr/0025-criteria-and-instruments.md` §1: its values are
# corpus-size-dependent by construction (one added fixture moved the denominator
# +10, another +15), so a ctest gate over them either re-baselines every commit
# or becomes a number to tune — the three properties of it that DON'T move with
# a slice are gated inside the script itself.
# ── R-A: THE C2 NUMBER, MOVED AND MEASURED (2026-08-15) ────────────────────
# The whole-corpus artifact sweep (`criterion1_materialization_instrument.sh`,
# 170 user dumps) run on TWO TREES — R-A, and the CONTROL with
# `rexpr_walk::slice_stream_src` forced to `return false` and the tree rebuilt —
# then counted for the three spellings that R-A is about:
#
#                                   CONTROL      R-A      delta
#   indexed walks (`while (+__i<k> <`)   1166     1017      -149
#   §1 batch pulls (`.next_batch()`)       15      164      +149
#   the wrap (`SliceStream::<`)             0      149      +149
#
#   THE ACCOUNTING CLOSES WITH NO REMAINDER: every wrap emitted removed exactly
#   one indexed walk, corpus-wide. (An earlier reading of this said -147 and it
#   was the READER, not the tree: `while (__i` misses the `limit` arm's
#   `while ((__i < …) && …)` double paren. The regex above catches both.)
#
#   ⚠ SCOPE OF ROW 1, so the two documents cannot be read as disagreeing: 1166
#   and 1017 are the `__i` FAMILY, which is what R-A's plane is made of. The
#   WHOLE indexed-walk population — every minted name, both paren spellings —
#   is 4301 -> 4152 on the same two trees, the same -149. The audit's published
#   "3975" is that population read with a regex that cannot see the double
#   paren (4293 on its own dumps, 318 sites missed); ADR 0025 §2 carries the
#   fixed derivation and the three-column table. Re-run:
#     grep -ho 'while ((\?[A-Za-z_0-9]* < [^;{]*\.len())' /tmp/<sweep>/*.user | wc -l
#
#   AND CRITERION 1 DID NOT MOVE: the instrument's own SUMMARY is IDENTICAL on
#   both trees — `N1/D1=1336/4042=33.05%  T=617  D2=3632 accounted=1919
#   (52.84%)`. That is the control for the claim R-A makes about itself: it
#   changed the SCAN SHAPE and materialized nothing — no new `Vec`, no new
#   `Buffer`, no new worklist class. `SliceStream` borrows.
#
# ⚠ WHAT IS NOT CLOSED, STATED AS A NUMBER RATHER THAN AS "PARTIAL". 1017
#   indexed walks REMAIN, and R-A routed exactly ONE of the S2j audit's 13
#   sites: `emit_simple`, both of its arms (the plain scan and the sort's phase
#   1). The other twelve — `emit_find`, `step_wrap` x2, `chain_nest_frag`,
#   `emit_aggregate`, `emit_incremental` x4, `rel_body_simple_frag`,
#   `chain_body_frag` — still emit the indexed walk for a slice param, and the
#   JOIN sites are where the per-scan-site cursor claim (`__ss<k>`, k numbered)
#   acquires its first real consumer: today every call site passes k = 0 because
#   `emit_simple` scans once. The wrap and its numbering are built for them; the
#   routing is not done, and 1017 is the honest size of what is left.
#
# R-A (ADR 0025 — the slice arm dissolves) adds THREE registrations and PREDICTED
# all three before the reconfigure: `pass/stream_slice_stream_seam` (the
# `SliceStream` contract, by values — one packet, the empty slice as a TICK,
# rewind, `size`, and `Epoch<R> == SliceStream<R> + w` as arithmetic rather than
# as prose), `pass/deem_slice_param_batch_e2e` (a `&[R]` PARAM through the wrap
# end to end: the empty source through three emitted shapes, the sort arm's
# body-side ordinal across a `where`, and a borrowed `str` key), and
# `fail/slice_stream_mutate_under_scan_fail` (the REFUSE half — mutating the
# owner under a live stream; its ADMIT half is the last block of
# `stream_slice_stream_seam`, the same `push` on the same `Vec` after the
# stream's last use, so the pair separates refusal from over-refusal).
# +3 ALL, +3 -LE imported, +0 tier_commit — measured 7180 / 3497 / 36, exactly
# the prediction. tier_commit does not move because R-A adds NO gate script: the
# EMITTED-TEXT claim already has one — `logos_09_slice_scan_codegen`, whose
# golden and whose presence/absence clauses INVERTED with this stage (see that
# script's header for the two numbers the transition was taken on) — and the
# remaining claims are VALUE claims a running program answers.
#
# D4 (the wrong-answer miscompile R-A's verify found, and which PREDATES R-A)
# adds TWO registrations, PREDICTED before the reconfigure and measured exactly:
# `pass/vec_struct_homonym_stride_deem` (the reported symptom — a deem over
# `vec.as_slice()` returning every other row — with its identical-layout,
# non-colliding CONTROL struct in the same program, so the fixture separates the
# defect from the shape) and `pass/vec_struct_homonym_stride_shapes` (the CLASS:
# the nine further shapes that reach the same `&recv.field[idx]` address path —
# set/swap/remove, iteration, `&mut` element write-through, the Vec in a struct
# field, `Vec<Vec<T>>`, a raw `*mut T` field indexed in USER code, `Option`
# payloads, reverse, and growth across reallocs — all measured RED on the
# pre-fix compiler by control revert, all green after). Both carry `.expected`.
# +2 ALL, +2 -LE imported, +0 tier_commit — measured 7182 / 3499 / 36. Neither is
# a gate script: both are VALUE claims a running program answers, and the value
# is what the defect got wrong.
#
# R-D STAGE 1 (ADR 0025, the FOURTH pull site) adds ONE registration, PREDICTED
# 7183 / 3500 / 36 before the reconfigure and measured exactly:
# `pass/deem_batch_build_side_join` — a BatchStream producer the plan STREAMS
# onto a join's BUILD side. That query did not compile on the previous tree
# (`let '__bo1': type mismatch — expected Option, got Option`, from
# `build_phase_frag`'s unconditional `Iterator::next` spelling), so this is a
# fixture whose ADMISSION is the claim; its VALUE half is the answer, which
# crosses a batch boundary INSIDE one hash bucket (key 1 lives in batch 0 and
# batch 1) so a build that stopped at the first batch answers 2 rows and reds
# with exit 2 — measured by control revert on the emitter arm itself, not at the
# call site. +1 ALL, +1 -LE imported, +0 tier_commit; not a gate script.
#
# R-D STAGE 2 (the cursor itself) adds a SECOND registration, PREDICTED
# 7184 / 3501 / 36 and measured exactly: `pass/wql_writ_walk_cursor` — the
# document walk reified from mutual recursion (`wg_walk`/`wg_descend`) to an
# explicit frame stack with an owned seen set and an INVENTED batch boundary
# (`WG_BATCH_CAP`), differentiated ROW FOR ROW ON ALL EIGHT COLUMNS against the
# `Vec` producer it replaces the traversal of. The oracle is the other producer
# and it is independent where it matters: the two share only the single-spelled
# leaf rules (`wg_node_id`/`wg_kind`/`wg_vi`) and the root coordinates, while
# the TRAVERSAL — the thing this stage rewrote — is written twice and compared.
# Control revert on the cursor's map ORDINAL bookkeeping (advance `ord` with
# `pos` instead of only on present slots) reds it at exit 5, the `child` column,
# which is FNV(parent, ordinal) — measured on a full rebuild, restored by md5.
# The fixture also pins `batches >= 2` (the walk is suspended and resumed mid
# document), two live independent cursors over one borrowed document, and
# `Rewind` as a RESTART. +1 ALL, +1 -LE imported, +0 tier_commit.
# ⚠ SCOPE, stated so R-E cannot inherit it inflated: the cursor is LANDED IN
# THE STDLIB, UNCONSUMED AND UNINSTRUMENTED — no `rel` declares over it (Stage
# 3 refused), it emits ZERO gen dumps, and every arc instrument (criterion1,
# plan_ground, rc_seam) reads the artifact/plan channels and is blind to it BY
# CONSTRUCTION. Its only witness is this hand-written differential, which L2's
# sampler does not select (verified passing directly). It is NOT plane coverage.
#
# ⚠ R-D STAGE 3 (declaring `rel edge` over the cursor) IS REFUSED, and its
# ground is MEASURED, not asserted — see the REFUSAL block at the foot of
# `stdlib/mem/core/wql/writ_graph.logos`. Throwaway build with `rel edge = writ_walk`
# and nothing else changed: all six writ fixtures still COMPILE and answer (the
# S6-A `Buffer` route killed three), but the plan gains +3 materialization nodes
# (same-188-fixture population; first recorded as +5 by a population mix the
# audit caught — 2,701 was the pre-round 186-fixture baseline) while D2 DROPS
# 3,954→3,933 and accounted IMPROVES 83.38%→83.83% (the refusal is on the
# node/byte axes, not one-sided), and the six fixtures gain +17,048 generated
# bytes, because a cursor makes
# `ap_offers` true and drops every writ rel into the drain cascade whose first
# arm is the blanket `if prog.has_rels()`. Criterion (a) is "at or below
# baseline", so the switch was reverted (md5-proven) and the writ fixture bytes
# on this tree are IDENTICAL to the pre-round baseline, all six.

# ── 2026-08-15 — R-E COMPILER, THE typeof-IN-MODULE ROUND-ORDER FIX (+2) ─────
# PREDICTED BEFORE THE RECONFIGURE, measured after, agreed exactly:
# ALL 7184→7186, -LE imported 3501→3503, tier_commit 36→36 (+1 pass, +1 fail,
# both local, neither carries a tier label). Verified individually with
# `ctest -N -R typeof_container` = 2.
#
# THE DEFECT. ADR 0025 §6 recorded `typeof(<container>)` as unresolvable "in any
# hand-written item of the declaring module" and priced the `direct` stream form
# behind it. It is a ROUND-ORDER defect in two sema sites, not a language limit:
#   * src/compiler/sema.cpp, resolve_type's TYPEOF_TYPE container arm — `<X>Cfg` is emitted
#     by the container item's handler in a LATER metaprog round, and round 0
#     hard-errored on the hand-written item that named it. The hatch for type
#     ALIASES (`alias_decl_resolve_`) was the narrow case of a general fact: a
#     user item is re-collected every round, so its signature re-resolves for
#     free. Now, while the container item is still CONTAINER_DEF (`ci->pending`),
#     the missing config is recorded as a DEMAND on `LProgram::pending` — who
#     owes what — and main()'s post-fixpoint sweep refuses if it never arrives.
#     CONTAINER_DEF_DONE with the config still absent keeps the original error.
#   * src/compiler/sema_expr.cpp, expect_type — the error-propagation rule ("uses of an
#     error-typed value are silent") tested only the OUTERMOST kind, so
#     `&mut <error>` / `&mut <error>::LeafWalk` hard-errored at the CALL in a
#     non-terminal round. A signature you can write but cannot call is half a
#     fix; both spellings are now covered (Error under pointee/elem/assoc-base/
#     type-args, GOT side only).
#
# ⚠ THE §6 ROW'S CAUSAL CLAIM WAS ALREADY FALSE AND STAYS FALSE. `direct` never
# needed this fix — the emitter spells the concrete `Hs…LeafWalk` as TEXT from
# `MacroParams` (R-E gate, measured). This is a hand-written-consumer ergonomics
# fix. `MG_OUT_BUFFERED()` and its two siblings in stdlib/mem/wql/rexpr_walk.logos
# still state that ground on 605 landings and must be rewritten by whoever moves
# `direct`, whether or not it lands.
#
# WHAT IS ADMITTED, and it is not everything: a hand-written `let` annotation, a
# fn PARAMETER, and a `pub type` alias — declared AND called
# (pass/typeof_container_hand_written_state, which checks its rows and key sum
# against the container's own per-row cursor, so the green is behavioural).
# A STRUCT FIELD is still REFUSED (fail/typeof_container_field_no_family_fail).
#
# ⚠ THE FIELD POSITION WAS ADMITTED, THEN REVERTED BY AN INDEPENDENT ORACLE.
# A stage flag in src/compiler/mlir_gen_types.cpp's register_struct (skip a not-yet-lowerable
# field in the per-round metaprog JIT gen, keep the final gen strict) DID make
# the used-struct form compile — and every such program then ABORTS under
# LOGOS_VERIFY_LAYOUT with `[declined] <kind 32>` (AssocType): two of the three
# layout engines cannot size the field. Reverted; the verifier was not touched.
# The five files it needed (src/compiler/mlir_gen.hpp, src/compiler/mlir_gen.cpp,
# src/compiler/mlir_gen_impl.hpp, src/compiler/mlir_gen_types.cpp,
# src/compiler/main.cpp) are back at 2cf0eaf1 verbatim.
#
# ⚠ B3, MEASURED AND REFUTED IN THE SAME ROUND: raising the FACTORY DEMAND from
# type-position resolution (`defer_factory_backed(make_metaclass_wrapper(cfg))`)
# to make the never-created-container case resolve made ALL ELEVEN probes worse,
# including the ones that pass today — "the factory did not satisfy the deferred
# trait obligation … the CtrFamily impl is missing after the drain round". The
# refutation is written at the site so the next reader does not re-try it.
#
# BLAST, both legs LABELLED by the tree they were measured on:
#   BASE = 2cf0eaf1, src/compiler clean (git stash), logosc md5 27f1eac1…
#   FIX  = 2cf0eaf1 + src/compiler/sema.cpp + src/compiler/sema_expr.cpp only, full `cmake --build`
#   * whole LOCAL pass corpus compiled both ways: 2087 → 2088 rows, ZERO moved,
#     the one added row is the new fixture (rc=0).
#   * whole LOCAL fail corpus both ways: 698 → 699 rows, ZERO moved, the one
#     added row is the new fixture (rc=1, its own .expected string still hit).
#     Refusal diffs are therefore zero, as predicted.
#   * answer_diff_instrument.sh, 188 rows each tree: ZERO moved.
#   * criterion1_materialization_instrument.sh: N1/D1=2703/5417=49.90%, D2 3954,
#     accounted 3297 (83.38%), worklist 657 — IDENTICAL to HEAD, as predicted
#     for a compiler-only change that touches no emitter.
#   * CONTROL: pass/typeof_container_hand_written_state FAILS on the md5-pinned
#     baseline binary and passes on the fixed one.
#
# FIRE COUNTS, and one of them is a correction. Over the 30 pass fixtures that
# spell `typeof(`: the deferral arm fires 40 times across 9 fixtures; the
# CONTAINER_DEF_DONE refusal arm fires ZERO times. Those 40 are NOT newly-quiet
# errors: they land inside enrich_deem_params' existing diagnostic-rollback
# probe (src/compiler/sema_expr.cpp ~22702), which already created and discarded that exact
# error. What is new there is only that the demand is now RECORDED.
# ⚠ THE ASYMMETRY IS REAL AND UNCLOSED: that probe rolls back DIAGS and not
# PENDINGS, so a demand raised inside a speculative resolve outlives it. It
# refuses rather than admits, and 2088 pass + 699 fail fixtures plus a full
# stdlib+tools build show no program taking that path to a new refusal — but it
# is an asymmetry, not a proof, and the symmetric rollback is the next round's.
# ⚠ NOT PINNED BY ANY FIXTURE, stated rather than papered over: the
# CONTAINER_DEF_DONE arm and main()'s post-fixpoint pending sweep for this
# demand. No source-level program in the tree reaches either — the first is dead
# in this corpus, the second needs a handler that is in scope and produces
# nothing, which cannot be written from source (dropping the `use` line refuses
# earlier, with its own diagnostic).
# ⚠ +1 / +1 / +0 at ADR 0025 R-H (2026-08-16): `logos_09_pull_shape`
# (tests/logos/pull_shape_gate.sh), the criterion-2 pull-shape gate. §7 of
# docs/adr/0025-criteria-and-instruments.md recorded that criterion 2 had NO
# gate of any kind — its numbers lived in prose and were re-typed by each
# stage, and three stages in a row (R-A, R-E, R-F) found a defect in one of
# those hand-run greps. `tier_full`, so tier_commit does not move.
# +71 / +70 / +0 (2026-08-16, the conuco arc): the conuco/memoria package moved
# from ONE aggregate gate to 67 per-test ctest entries plus a build fixture and
# a population witness (net +69 registrations: -1 aggregate, +69 new), and
# tests/logos/pass/dst_self_ptr_receiver.logos — the regression test for the
# `*const Self`-receiver-on-a-DST call that lowered to nothing — adds the last
# one. ALL moves by one more than NOIMPORTED because the pre-existing aggregate
# gate landed inside this same arc. All `tier_full`, so tier_commit does not move.
# +1 / +1 / +0 (2026-08-16): tests/logos/pass/if_expr_branch_local_drop.logos —
# the regression test for a `let` inside an if-as-EXPRESSION branch whose drop
# was emitted after the whole `if`, so the untaken path freed a stale slot.
# +1 / +1 / +0 (2026-08-16): the conuco memoria suite gains `ctr_vec_bool` — the
# positional family's bool element type, whose cursor `value()` and handle
# `get()` emitted `as bool` and could not be built at all. Per-test conuco
# entries are globbed, so the population grows by one with the file.
# -2 / -2 / +0 (2026-08-16): the memoria port's 68 tests moved OUT of
# conuco/memoria and into the corpus as `memoria_*`. The conuco scaffolding they
# needed — a build fixture and a population witness — goes with them (70 entries
# out, 68 in), because a corpus test needs neither: the population witness IS the
# glob the whole corpus already uses, and the fixture is an ordinary archive
# dependency.
# -1 / -1 / +0 (2026-08-16): the Deem×Memoria showcase left the corpus for
# examples/deem_memoria_showcase.logos. It is a DEMO — it prints its answers and
# nothing in the build runs it — so it registers no test. It still verifies the
# rows it prints and says `self-check: FAILED at check <n>` when they disagree.
# +1 / +1 / +0 (2026-08-18): tests/logos/pass/writ_objdata_roundtrip.logos — the
# WritObjectData freeze/thaw round trip (ADR 0027 OPEN-1).
# ⚠ AND THE PIN'S `ALL` WAS ALREADY ONE HIGH. Measured on this tree with the new
# test REMOVED: ALL 7257 / -LE imported 3574, against a pinned 7258 / 3574. So
# the +1 lands on a baseline of 7257 and `ALL` stays 7258 BY COINCIDENCE — the
# new test papered over a stale row rather than moving it. The stale +1 dates to
# 05fe9e45 (the showcase leaving the corpus was priced -1/-1 and only
# NOIMPORTED actually moved). Numbers below are measured, not derived.
# +5 / +5 / +0 (2026-08-18): the `#[zone_mut]` thin-source refusal — the PAIR, and
# the count is the prediction. THREE fail tests (tests/logos/fail/
# zone_mut_thin_source_{ref,place,wmap}.logos: the raw-pointer leg, the safe-code
# place leg, and the partial-spec leg over WMap<WString,WAny>) and TWO pass
# controls (tests/logos/pass/zone_mut_thin_source_admits{,_wmap}.logos: the
# zone_mut_ref constructor, the fat→fat reborrow that NO test in the tree pinned
# before, the shared-`&` arm that must stay thin, and the deliberately-thin
# WMap<Wu6,WAny> / WMap<K,WAny> specs — the abuse direction of the spec
# exemption). A refusal without its admit cannot tell separation from
# over-refusal, so 3+2 is the unit, not 3.
# +8 / +8 / +0 (2026-08-18, second round): the ABUSE pass found the first round's
# refusal bypassed on two axes, and each axis is priced as a refuse+admit PAIR.
# (a) AGGREGATE laundering, 3 fail — a tuple/array coerces ELEMENTWISE inside
# types_compatible, so the element position never reached expect_type and the
# refused `*mut T` → `&mut T` substitution walked straight past it (including the
# ORIGINAL WMap<WString,WAny> defect, tuple-laundered):
#   tests/logos/fail/zone_mut_thin_source_tuple.logos
#   tests/logos/fail/zone_mut_thin_source_array.logos
#   tests/logos/fail/zone_mut_thin_source_tuple_ret.logos
# (b) POST-MONO, 3 fail — inside a generic body the pointee is a TypeVar, so sema
# is structurally unable to decide, and the deciding instantiation is written by
# the USER (`Box<ZS>` reaches it from FULLY SAFE code, no unsafe and no cast).
# The claim that this hole was harmless because "the sweep measured ZERO in-tree
# instantiations" is refuted by construction: an in-tree sweep cannot see a
# user's type argument.
#   tests/logos/fail/zone_mut_thin_source_generic.logos
#   tests/logos/fail/zone_mut_thin_source_generic_place.logos
#   tests/logos/fail/zone_mut_thin_source_box_safe.logos
# The 2 admits are what separate the rule from a blanket refusal — a generic
# instantiated AT the `#[zone_mut]` type still RUNs when it only reborrows an
# already-fat `&mut`, and the identical aggregate literals still RUN when the
# element is a genuine fat ref:
#   tests/logos/pass/zone_mut_thin_source_admits_aggregate.logos
#   tests/logos/pass/zone_mut_thin_source_admits_generic.logos
# +13 / +13 / +0 (2026-08-22, #110 — ONE VALUE, N DESTRUCTOR CALLS. Five distinct
# roots, each closed by a fixture whose oracle COUNTS `Drop` lines and whose
# control twin proves the count is not accidental; every hunk bite-proved by a
# control revert that reds exactly its own fixture and leaves the others green.
# PREDICTED +13/+13/+0 before reconfiguring; MEASURED +13/+13/+0.
#
# (1) THE AUTO-COPY ROOT, 3+1. compute_auto_copy_types' enum arm asked
# `struct_name()` (empty on an Enum TypeRef) against the BARE `enums_` key
# (written only qualified): both misses landed on a generous `return true`, so
# EVERY enum-typed field read as Copy and a struct whose only field is an enum —
# `OptionIter<T> { state: Option<T> }`, the stdlib victim — was auto-promoted
# into `copy_types_`. Copy AND droppable at once: no move is tracked, and drop
# glue fires at every slot. The pair is refuse+admit, because the same root also
# ADMITTED a use-after-move (a permissive defect is invisible to a green corpus):
#   tests/logos/pass/drop_enum_field_struct_move_once.logos          (1 line)
#   tests/logos/pass/drop_enum_field_struct_move_once_control.logos  (2 values, 2 lines)
#   tests/logos/fail/use_after_move_enum_field_struct.logos          (REFUSE half)
#   tests/logos/pass/copy_enum_field_payload_copy.logos              (ADMIT half —
#     `Option<i64>` payload is Copy, so the struct stays Copy; a blanket
#     "enums are never Copy" reds this file, the pre-fix rule reds its twin)
# (2) THE FOR-LOOP LEAK, 2 — the opposite direction, present in the tree before
# this round: lower_for_each synthesises TWO owning slots (the item binding and
# the iterator) and released NEITHER. `for x in v` over a `Vec<Inner>` printed
# ZERO destructor lines. The loop boundary also moved out one frame so `break`
# releases the item, and the `for x in it` scrutinee is now marked moved:
#   tests/logos/pass/drop_for_loop_item_once.logos          (exhaust / break / move-out)
#   tests/logos/pass/drop_for_loop_item_once_control.logos  (Option + NAMED iterator)
# (3) R1 `return t.0;`, 1+1 — lower_return carried a hand COPY of
# mark_moved_in_expr_recursive; the member had grown a TupleIndex case, the copy
# had not. One walker now:
#   tests/logos/pass/drop_tuple_element_returned_once.logos
#   tests/logos/pass/drop_tuple_element_returned_once_control.logos (via a local)
# (4) R2 `match a[0]`, 1+1 — the by-value match on an array-index place was the
# ONE array-element move spelling not refused, and the one that double-freed.
# IndexRead joins the scrutinee place list, so it gets the same E0508 answer:
#   tests/logos/fail/match_array_index_move_out.logos    (REFUSE half)
#   tests/logos/pass/match_array_index_copy_elem.logos   (ADMIT half, Copy element)
# (5) INDIRECT CALLS CONSUME THEIR ARGS, 1+1 — the return-path walker had a case
# for `Call` and none for `FnPtrCall`/`ClosureCall`, so `return pred(v)` dropped
# the payload in the callee AND the arm. `Option::is_some_and` is that body:
#   tests/logos/pass/drop_fnptr_arg_consumed_once.logos          (hand + stdlib)
#   tests/logos/pass/drop_fnptr_arg_consumed_once_control.logos  (direct call)
# RE-AIMED, not added (no registry delta): the two #103 homonym fixtures went
# from asserting TWO `INNER DROP` lines to ONE. Their header said they must, and
# the 0-vs-1 discrimination was RE-PROVEN by control revert on the post-#110
# tree, not assumed.
# 2026-08-23 (#114/#115/#116 — THE CLASS ENUMERATED BY THE PROPERTY, NOT BY A
# SPELLING. #112 defined its subject with `grep '*((&x) as *const T)'` and closed
# 34 sites of it; a grep-defined class certifies everything it cannot see. The
# property is: for a program that constructs exactly k droppable values, the
# number of executed destructor calls must be exactly k — `>k` a double free,
# `<k` a leak. The instrument is a drop-count harness with a payload that OWNS
# HEAP and PRINTS, and its coverage is by REACHABILITY, not by spelling.
#
# FOUR ROOTS CLOSED, and only one of them was a raw duplicate.
#
# #116 ArrayIntoIter. `next` performs a CORRECT `ptr::read`; the missing half was
# a `Drop` reconciling the cursor — and a `Drop` alone was not enough, because
# the storage is an INLINE `[T; N]` whose automatic element glue fires for all N
# regardless of `idx`. Storage moved into a `#[no_auto_drop] ArrayIntoIterBuf`
# cell and a hand-written `Drop` now destroys exactly `[idx, N)`. MEASURED
# before: 2 items in -> 4 destructor calls, 4 -> 8, rc 0 BOTH TIMES — no abort,
# only the count sees it. After: 8 values -> 8 calls across drained / partially
# drained / never advanced. ⚠ NO WIDENING OF THE GREP COULD HAVE FOUND THIS: the
# defect was the ABSENCE of a line, and a missing line has no spelling.
#
# #114 is a COMPILER guard, and it is NOT #110's trait-default residual. Three
# literal copies of `if (kind() == TypeVar) continue;` in sema_expr.cpp (3439
# `f(args)` through a callable var; 7013 closure-as-callee; 7031 fn-ptr-as-
# callee) skipped move-marking for EVERY TypeVar argument of an INDIRECT call.
# Its own comment states the bargain: it suppressed a `T: Copy` over-refusal and
# bought a double free for every non-Copy `T`. The two-line witness, no trait, no
# iterator, no Option, no match:
#     fn go<Item>(v: Item, f: fn(Item) -> bool) { f(v); }
# -> `DROP n=1` twice, `free(): double free detected in tcache 2`, rc 134. The
# direct-call path (`track_args_moved`, sema_expr.cpp:7189) has no such skip,
# which is exactly why the same program with `eat::<Item>(v)` was always clean:
# the two paths disagreed. The repair narrows the skip to a Copy-BOUNDED type
# parameter (`SemaChecker::typevar_param_is_copy_bounded`) — Rust's own rule,
# decidable at sema, where the question is the PARAMETER's bound and not the
# unknown instantiation. `Iterator::any`/`all`/`position`/`fold` reach it
# because a trait default calls its `FnMut` parameter with a by-value `Item`:
# all four went rc 134 -> rc 0 with 3 values / 3 drops.
#
# ITS RED LIST, MEASURED BY BUILDING: four stdlib functions stopped compiling,
# and every one was a live double free the old skip had hidden — `cmp_min_by`,
# `cmp_max_by` (stdlib/lang/cmp/ord.logos) and `iter_max_by`, `iter_min_by`
# (stdlib/lang/iter/iter.logos) all
# handed both operands to a by-value comparator and then returned one of them.
# All four now take Rust's borrowing comparator. THEN THE OTHER DIRECTION
# APPEARED: with the signature closed, the two `iter_*_by` free fns LEAKED —
# three heap-owning items in, ONE destructor call out — because
# `if take { best = Some(v); } else { best = Some(cur); }` is a CONDITIONAL move
# out of a match binding and no drop is emitted on the not-moved path. They now
# route through `iter_pick_by`, as #112 already did for the trait methods.
# ⚠ CLOSING ONE DIRECTION EXPOSED THE OTHER; a fixture written after step one
# would have pinned a leak green.
#
# #115 — and the filing was WRONG about what is unchecked. The turbofish is not
# the hatch: `it.find(consuming)` with no type argument was admitted identically,
# and a NON-`Fn` bound (`Ord`) is refused with a byte-identical diagnostic with
# and WITHOUT the token. What was unchecked is the `Fn`-family bound's SIGNATURE
# on every path — only CALLABILITY was tested, so `i64` was refused while any
# callable of any shape was accepted: wrong parameter type (rc 134), wrong arity
# (rc 134), wrong return type (rc 0, silently wrong). Handing a callee that
# declared `Pay` by value a `&Pay` is a type confusion; the double free is only
# its visible symptom. The check now lives where the bound and the supplied type
# meet (sema_collect.cpp check_type_bounds, the `is_fn_family` arm), compares
# arity / parameters / return, defers when the substituted declaration still
# mentions a TypeVar, and compares SHAPES with lifetimes stripped — a raw
# `type_str` comparison over-refused six green imported HRTB fixtures (`Fn(&'a
# i32)` vs `fn(&i32)`), measured, then fixed.
#
# ITS RED LIST, MEASURED BY RUNNING `ctest -L imported` (3683 tests): 15 reds, of
# which 6 were that HRTB over-refusal (now 0), 1 was
# `coerce-bare-fn-returning-zst-to-closure` passing `fn(u64)` where `RangeI64::
# map` declares `FnMut(i64)` — a real mismatch the corpus had been accepting,
# re-aimed to i64 — and 2 were the `cmp_min_by`/`cmp_max_by` caller re-aim.
# ⚠ AND FOUR OF THE 15 WERE ALREADY RED AT 93e123df, WHICH #112's LEDGER DENIES.
# That entry says "CALLERS RE-AIMED: 16 files, all measured, none left red". The
# tree at HEAD carried `test_harness_coretest_batch_b49`,
# `test_harness_coretest_batch_b51_dei`, `fold-inferred-closure-params-b167` and
# `test_harness_coretest_batch_b89` red on `expected fn(&i32) -> bool, got
# fn(i32) -> bool`. Imported is excluded from the L4 gate, which is why nothing
# caught it; the enumeration that found the first three swept only
# `tests/imported/pass/iterators/`, so b89 (in `option/`) was outside even that.
# All four are re-aimed here. `ctest -L imported` now: 2 reds, both the known
# #111 over-refusals (`regions-bot`, `call-through-ref-to-fn-bound-b158`).
#
# THE GATE. `tests/logos/stdlib_raw_dup_lint.sh` held exactly the broad grep's
# spelling and its header claimed a new duplicate "in any spelling" reds at
# birth. That quantifier was false and `stdlib/lang/array/array.logos:41`
# proved it. Added:
#   FACT 6 every `*IntoIter`/`*Drain`/`*IntoValues`/`*IntoKeys` in stdlib must
#          carry an `impl … Drop for` it in the same file — the ABSENCE axis the
#          grep cannot reach. BITE-PROVED: delete ArrayIntoIter's Drop -> rc 1
#          naming it; rename the four suffixes away -> rc 2 (roster empty), never
#          a green.
#   FACT 7 the `dupown_*_drop_once` fixtures are paired with `_copy_ctl` twins
#          and their .expected pin destructor lines. BITE-PROVED: delete one twin
#          -> rc 1.
# AND ITS LIMIT IS NOW WRITTEN AT THE SITE instead of implied: FACTs 1-5 hold ONE
# read spelling; the three others present in stdlib (the two-step `let p = (&X)
# as *const T; let v = p[i]`, the raw-ptr field index `self.<p>[i]`, the raw
# deref `*p`) are named there with what covers them and what does not.
#
# #117 CONFIRMED, NOT FIXED, and the interaction is now on the record: `Copy` has
# no `Clone` supertrait, so #112's `T: Clone` bounds refuse Copy types, while
# #114's root was a guard that existed to avoid over-refusing `T: Copy`. Both
# sides of the same gap are load-bearing in OPPOSITE directions. The repairs here
# add NO new `Clone` bound, so #117 is not deepened. Its real fix is upstream of
# either: give `Copy` its `Clone` supertrait.
#
# LEFT OPEN, WITH REPROS, BOTH FOUND BY THIS ROUND'S OWN DROP COUNTER AND BOTH
# INDEPENDENT OF EVERY CHANGE HERE (no generics, no iterator, no Fn bound):
#   * CONDITIONAL MOVE, DOUBLE FREE. `let keep: Inner = if a.n < b.n { a } else
#     { b };` -> 2 values, 3 destructor calls, rc 134. Cell: two owners, arising
#     from branch-insensitive move marking on a branch VALUE.
#   * CONDITIONAL MOVE, LEAK. `if c { keep = a; } else { keep = b; }` -> 3
#     values, 2 destructor calls. Same root, other direction: a variable moved in
#     ONE branch is marked moved for the whole scope, so the other branch's value
#     is never dropped. This is what forced `iter_pick_by` above.
#   Both need drop flags (per-path move state), which the language does not have;
#   that is a mechanism, not a patch, and it is not this round's.
#
# ── EVIDENCE ────────────────────────────────────────────────────────────────
# CONTROL per site: the pre-fix counts above were measured on the 93e123df build
# BEFORE any rebuild in this round (a0/a2/a4 = 2/4/8 drops; p_any/p_all/
# p_position/p_fold = rc 134; k1-k4, k7, k9, k10 = admitted), and re-measured on
# the fixed build (a0/a2/a4 = 2/2/4; the four adapters rc 0 with exact counts;
# k1-k4/k7/k9/k10 all refused with a signature diagnostic; k5/k6/k8 unchanged).
# ⚠ THE #116 AND #114 CONTROLS ARE PRE-STATE MEASUREMENTS ON THE UNMODIFIED
# BUILD, NOT REVERT-AFTER-FIX RUNS. That is the same discrimination in the same
# direction, but it is not the same procedure, and it is named here rather than
# implied.
# L1 738/738. L2 2396/2396 (the one L2 red, pass/cmp_min_max_by, was the
# comparator re-aim and is green). `ctest -L fail` 1456/1456. `ctest -L imported`
# 3681/3683 (the two #111 over-refusals). All 21 logos_00 lints green, including
# key_identity (the new `current_type_bounds_` consult carries its ground comment
# and its ledger row) and the widened raw-dup lint.
# ABI: scripts/abi-check.sh — CHANGED(breaking) 1 (`logos.lang.array.
# ArrayIntoIter` field list), ADDED 1 (`ArrayIntoIterBuf`), sym unchanged at
# 12601. VERDICT: ABI-BREAKING. project VERSION 0.41.0 -> 0.42.0 in the SAME
# change; re-run reads "ABI broke AND version bumped (0.41 -> 0.42) — OK".
#
# +11 registered: 7516 -> 7527 / 3833 -> 3844 / tier_commit 46 -> 46.
# PREDICTED BEFORE RECONFIGURE as 8 pass + 3 fail + 0 gates = 7527, verified by
# `ctest -N`. Pins re-derived BY DIRECT FILE LISTING, not by arithmetic:
# tests/logos/pass/*.logos 2311 -> 2319, tests/logos/fail/*.expected 787 -> 790,
# tests/logos/*.sh 65 -> 65.
# 2026-08-23 (#119 — `OnceCell` HELD TWO OPPOSITE OWNERSHIP ERRORS AT ONCE, and
# a fix measured on either one alone proves nothing about the other.
# `impl<T> OnceCell<T>` carries NO `Copy` bound (unlike `impl<T: Copy> Cell<T>`
# three screens above it), so a droppable `T: Default` reaches every method.
#   LEAK      `set` (:504) and `get_or_init` (:515) did `*self.storage.get() =
#             value;` over the live `T::default()` seed `once_cell_new` had
#             written there. A raw store runs no destructor. MEASURED on the
#             7585e7c9 build BEFORE any edit in this round, payload
#             `struct Inner { n: i64, v: Vec<i64> }` with a printing `Drop`:
#             fresh cell + one `set` = k 2 values in, ONE destructor out
#             (`DROP n=0` never ran).
#   DOUBLE    `into_inner` (:526) did `let v: T = *self.storage.get();` —
#   DROP      a bitwise read out of storage `self` still owned — and then `self`
#             dropped `storage` again. MEASURED, same build: k 2, `DROP n=2`
#             printed TWICE, `DROP n=0` never, **rc 0 — silent, no abort**.
#             #116's shape in the two-step spelling neither #112 grep matches.
# `LazyCell` builds on `once_cell_new` and delegates `force` to `get_or_init`,
# so it inherited the LEAK half exactly and only that half (it has no
# `into_inner`).
#
# ⚠ THE FIRST FIX ATTEMPT WAS REVERTED BEFORE THIS ROUND, AND ITS REASON WAS
# THIS ROUND'S FIRST DECISION. The structure that attempt reached for is #116's
# — storage `#[no_auto_drop]` plus a hand-written `impl Drop for OnceCell<T>` as
# the single owner. IT IS BLOCKED BY A LIVE COMPILER DEFECT, re-measured on
# 7585e7c9 at the start of this round, no user `Drop` anywhere in the probe:
#     #[no_auto_drop] pub struct W<T> { v: UnsafeCell<T> }
#     pub struct N<T> { w: W<T>, c: UnsafeCell<bool> }   // -> 1 drop, expected 0
# The suppression holds with a sole field (0 drops), with an `i64` sibling (0),
# and with a NON-generic struct sibling (0); it is DEFEATED by ANY generic-struct
# sibling — `UnsafeCell<bool>`, `UnsafeCell<i64>`, a user `MyGen<bool>`, all 1
# drop (8 probe cases, 4 clean / 4 firing). `OnceCell` is
# `{ storage, present: UnsafeCell<bool> }` — the trigger shape exactly, which is
# why the earlier attempt's every arm dropped one too many while its own
# hand-written `Drop` printed exactly once: the second owner was the compiler.
# FILED SEPARATELY (task #123). Root cause NOT read — localised by black-box
# bisection only; its resemblance to the #58/#60/#99 bare-generic-name class is
# a hypothesis, unverified.
#
# ── WHAT LANDED, AND WHY IT NEEDS NO LAYOUT CHANGE ──────────────────────────
# The invariant is written at the struct and every method keeps it: STORAGE
# ALWAYS HOLDS EXACTLY ONE LIVE `T` — the seed while `present` is false, the set
# value afterwards. Never zero, never two. Because it is TOTAL, the compiler's
# ordinary field glue stays correct on every path the round does not touch, and
# a cell that dies unset destroying its seed is not a special case but the
# invariant holding.
#   set / get_or_init  destroy the value they are about to overwrite:
#                      `drop_in_place::<T>(self.storage.get());`. `get_or_init`
#                      evaluates `f()` into a local FIRST, so storage never holds
#                      a destroyed value across a call the cell does not control.
#   into_inner         moves `self` into `OnceCellTakeGuard<T>`, a PRIVATE,
#                      SOLE-FIELD `#[no_auto_drop]` wrapper, before the raw read
#                      — the compiler owns nothing from that point and the caller
#                      is the single owner of the returned `T`. Only on the SET
#                      path; the unset path lets `self` drop normally.
# ⚠ #116's SECOND LESSON DOES NOT BIND HERE, and the difference is why the guard
# can be strictly better than `ArrayIntoIterBuf`'s pub-type/private-field
# compromise. `ArrayIntoIterBuf` had to stay `pub` because it is the TYPE OF A
# FIELD of a public struct, and making it private made every cross-package use
# of a legitimately obtained value refuse (measured, #116). `OnceCellTakeGuard`
# is a MODULE-SCOPE PRIVATE declaration whose only VALUE is a local of one
# function, and it appears in no public signature: nameable
# nowhere AND constructible nowhere, so it cannot become the leak-by-
# construction type #116 also measured (2 values in, 0 destructor calls out).
# ⚠ AND `logos.lang.cell` CANNOT REACH `ManuallyDrop`: no `stdlib/lang/*` imports
# `logos.mem.*` (grep: zero hits), which is why the guard is declared locally
# rather than borrowed. The one new import, `use logos.lang.ptr;`, is cycle-free
# — `ptr.logos` imports only `logos.lang.option`, which `cell.logos` already
# imports, and neither imports `cell`.
#
# ── THE PRIMITIVE WAS NOT NEW, AND ITS WRITTEN PROMISE WAS FALSE ────────────
# The filing said `drop_in_place` DOES NOT EXIST. It does:
# `stdlib/lang/ptr/ptr.logos:142`, `pub unsafe fn drop_in_place<T>(p: *mut T)`,
# NO bound, already called by `manually_drop_drop`. So no language-surface
# decision was on the table and no primitive was added. But its doc comment
# claimed "Runs only a user `impl Drop`; fields are NOT recursively dropped
# (Logos explicit-`Drop` convention)" — FALSIFIED BY PROBE: `T = Outer { tag,
# s: Inner }` with no `Drop` of its own printed `Inner`'s destructor through
# `drop_in_place`, identically to ordinary scope-exit glue. That is the FOURTH
# comment of this shape (#112 found three claiming "only for Copy" and a probe
# falsified every one). The comment is replaced by what a fixture holds: it runs
# T's FULL destructor, user `impl Drop` AND recursive glue; it is `unsafe`
# because NOTHING stops it destroying a value someone else still owns, and there
# is no bound to hang that obligation on; afterwards the storage holds a
# destroyed value that must be neither read nor re-dropped, only overwritten or
# forgotten. Both directions pinned:
#   tests/logos/pass/ptr_drop_in_place_recurses.logos      (admit: 5 payload
#       shapes incl. field-only and two-level, + a `ManuallyDrop`-alone control
#       proving suppression is really in force, + a scope-exit reference arm)
#   tests/logos/fail/ptr_drop_in_place_needs_unsafe_fail.logos (refuse: the `unsafe`
#       marker is the ONLY enforcement, so it gets a fixture; without one the
#       admit half stays green if `unsafe` is ever dropped from the signature)
#
# ── EVIDENCE ────────────────────────────────────────────────────────────────
# THE ORACLE IS A DESTRUCTOR COUNT WITH A HEAP-OWNING PAYLOAD, BOTH DIRECTIONS
# PER METHOD, and every `.expected` pins the exact lines in order:
#   dupown_oncecell_into_inner_drop_once   set / set-discarded / unset  k 2,2,1
#   dupown_oncecell_set_drop_once          dies set / second set Err    k 2,3
#   dupown_oncecell_get_or_init_drop_once  unset runs f / set does not  k 2,2
#   dupown_oncecell_unset_seed_drop_once   never set / read-only / lazy k 1,1,1
#   dupown_lazycell_force_drop_once        force x2 / one of two forced k 2,3
# each with a `_copy_ctl` twin (`T = i64`) whose oracle is the VALUE and the exit
# code. All ten predicted BEFORE running and matched byte-for-byte on the first
# run. The `unset_seed` fixture exists because THIS ARC HAS TWICE WATCHED A FIX
# TRADE THE DOUBLE DROP FOR A LEAK OF THE SEED.
#
# CONTROL REVERT PER STEP, on the fixed tree, restored to a stated-green
# checkpoint between them (md5 294200c9e6e0a1809dc9698c5d8f2121 both times):
#   step 1, guard removed from `into_inner` (build rc 0): into_inner fixture
#     rc 1 — `DROP n=1` and `DROP n=2` each printed TWICE — and the OTHER FOUR
#     STAYED GREEN. That discrimination is the point: the guard serves exactly
#     one method.
#   step 2, both `drop_in_place` calls removed (build rc 0): set rc 1,
#     get_or_init rc 1, lazycell rc 1, into_inner rc 1 (its arms call `set`),
#     and `unset_seed` STAYED GREEN — every single `DROP n=0` from a write path
#     vanished, and only those. Restored, rebuilt, all ten green again.
#
# THE FIVE STANDING CONTROLS, re-measured on the landed tree with the same
# heap-owning payload: `RefCell::replace` 2/2, `RefCell::swap` 2/2,
# `RefCell::into_inner` 1/1, `Cell::into_inner` 2/2, `UnsafeCell::into_inner`
# 2/2. All exact; none of their bodies, layouts or signatures is touched.
# `impl<T> OnceCell<T>` acquires NO `Copy`, `Clone`, `Default` or `Drop` bound —
# `T: Default` stays exactly where it was, on `once_cell_new`/`lazy_cell_new`
# only — so none of #117's Copy-bound over-refusals is reintroduced.
# `LazyCell` needed ZERO edits and is pinned anyway.
#
# L1 740/740 + 46 gates. L2 2419/2419 + 46 gates. `ctest -L fail` 1457/1457
# (+1: the round's own refuse fixture). All 21 logos_00
# lints green. `logos_00_shared_ref_ub_lint` was the round's ONLY unexpected red
# and it was the census working: `OnceCellTakeGuard` reaches an INTERIOR root
# through its field, so it is correctly non-Freeze and now carries a reviewed
# TRANSITIVE row (axis `-`: not `pub`, in no public signature, no `&T` parameter
# anywhere in the tree, so an axis would be a standing gate over a surface that
# does not exist).
# ABI: scripts/abi-check.sh — ADDED 0, sym 12601, type 370 (all unchanged),
# VERDICT ABI-PRESERVING, no bump. The open question the decision could not
# answer — whether a NON-`pub` struct enters `.abi-layout` at all, there being no
# existing non-`pub` struct in `stdlib/lang/*` to sample — IS NOW ANSWERED BY
# MEASUREMENT: it does not. `logos.lang.cell.OnceCell fields=[storage:T,
# present:bool]` and `LazyCell fields=[cell:OnceCell<T>,init:fn() -> T]` are
# byte-identical to base. (Contrast the blocked option, which would have inserted
# a flag and a storage wrapper into `OnceCell` — a layout move and a mandatory
# bump.)
#
# ALSO FOUND, NOT FIXED, NOT #119: taking a BUILTIN type's trait-impl method as
# a fn-pointer VALUE does not lower — `lazy_cell_new::<i64>(i64::default)`
# self-diagnoses `undefined 'logos.lang.default.i64__default__f__void'` and the
# compile fails, while a user type's `Inner::default` in the same position
# lowers fine. Recorded at the site in
# `dupown_oncecell_unset_seed_copy_ctl.logos`, which uses a local `zero` instead.
#
# +12 registered: 7539 -> 7551 / 3856 -> 3868 / tier_commit 46 -> 46.
# PREDICTED BEFORE RECONFIGURE as 11 pass + 1 fail + 0 gates = 7551, verified by
# the gate's own measurement. Pins re-derived BY DIRECT FILE LISTING, not by
# arithmetic: tests/logos/pass/*.logos 2331 -> 2342,
# tests/logos/fail/*.expected 790 -> 791, tests/logos/*.sh 65 -> 65.
# The direct-door gate's own corpus/nonglob pins moved with them (2331 -> 2342,
# 2140 -> 2151), re-derived the same way; doors unmoved at 36 = 10 + 26.
# 2026-08-23 (#121 / #122 / #123 + two UNFILED shapes — THE CONDITIONAL-MOVE
# AND SUPPRESSION ROUND. Five holes in the drop plane, each landed alone with a
# control revert and a rebuild between:
#   #121 a FIELD as the move source got no drop flag (`cond_move_flag_for`
#        refused every dotted name) — LEAK, one dot from the shape #118 closed.
#        Widened to dotted paths (root frame, path type, tuple segments), the
#        guarded destructor emitted as a move-and-drop of the place, and a
#        PREFIX move now counts as a move of the path (without that last rule
#        `if c { consume(h.p); } else { eatH(h); }` DOUBLE FREED).
#   #122 a `return` / `break` / `continue` reached from a block lowered in
#        EXPRESSION position ran ZERO destructors — `lower_block` was the only
#        block builder that unwound. One shared `push_stmt_with_unwind`, 15 call
#        sites. The filed root (`reaching.size() < 2`) was REFUTED: those
#        programs have no conditional move at all. A `break`/`continue` ARM is
#        diverging but still REACHING, which was the real second half.
#   #123 `#[no_auto_drop]` was honoured in ONE place (sema's
#        `has_droppable_fields`, which answers only for the CONTAINER), so any
#        droppable sibling re-exposed the suppressed field. The filed condition
#        ("a GENERIC-struct sibling") is too narrow — a plain `Pay` sibling
#        defeats it identically. The flag now reaches LIR (struct_keys
#        NO_AUTO_DROP 28) and mlir-gen's `value_needs_drop` asks.
#   UNFILED-1 a move in a LAZY `&&`/`||` RHS: recorded unconditionally, so the
#        short-circuited path LEAKED.
#   UNFILED-2 a move in a MATCH GUARD whose guard FAILS: the next arm restarts
#        from the pre-state and the move is forgotten — 1 value, 2 destructor
#        calls, rc 134. The only ABORTING direction in the sweep.
# +8 registered: 7554 -> 7562 / 3871 -> 3879 / tier_commit 46 -> 46.
# PREDICTED BEFORE RECONFIGURE as 8 pass + 0 fail + 0 gates = 7562, verified by
# the gate's own measurement. Pins re-derived BY DIRECT FILE LISTING, not by
# arithmetic: tests/logos/pass/*.logos 2343 -> 2351,
# tests/logos/fail/*.logos 800 -> 800, tests/logos/*.sh unchanged.
# The direct-door gate's own corpus/nonglob pins moved with them (2343 -> 2351,
# 2152 -> 2160), re-derived the same way; glob unmoved at 191 and doors unmoved
# at 36 = 10 + 26 — none of the eight declares a container family or a `direct`
# output form; all eight are destructor-count fixtures over
# `struct Pay { n: i64, v: Vec<i64> }` plus their Copy-payload `_ctl` twins.
#   tests/logos/pass/cond_move_field_source.logos        (+ _ctl)
#   tests/logos/pass/divergent_arm_unwind.logos          (+ _ctl)
#   tests/logos/pass/no_auto_drop_sibling.logos          (+ _ctl)
#   tests/logos/pass/cond_move_lazy_and_guard.logos      (+ _ctl)
# STILL OPEN, measured and NOT closed here: a conditional move of a CAPTURED
# value inside a closure BODY (`let f = move || { if c { consume(a); } }`)
# leaks on the not-taken path. The flag cannot be armed: the capture's
# destructor runs in the OWNER's frame while the clear would have to run inside
# the closure, so the closure env would have to carry `&mut __df_N` — a capture
# -set and env-layout change, not a merge change. Filed rather than bodged.
# 2026-08-24 (#121-A — A SUBTREE'S OWNERSHIP IS NOT ONE BIT. The #121 landing
# opened the drop-flag keyspace to dotted paths; when an ANCESTOR and a
# DESCENDANT are both candidates in one merge, the descendant is moved on every
# arm (the ancestor-moving arm moves it by prefix) so it correctly gets NO flag,
# while the ancestor keeps one that is SET on the arm that moved only the
# descendant — and `emit_cond_move_field_drops` then destroyed the subtree AS A
# UNIT. MEASURED with a sibling as discriminator: `M1 M2 D1 D2 D1`, q once, p
# twice, rc 0, silent. Refusing to flag either end was tried by the previous
# round and REVERTED — it stops the double free but LEAKS the `whole+` cell of
# `pass/cond_move_field_source`. The answer is DECOMPOSITION: a flagged place's
# guarded drop is emitted FIELD-WISE, skipping descendants that carry their own
# ownership.
#   src/compiler/sema.cpp        emit_cond_move_field_drops (skip list),
#                                make_drop_stmt (extra_moved union),
#                                emit_frame_drops (flagged_descendants),
#                                elaborate_cond_moves (note_static_move)
#   src/compiler/sema_impl.hpp   move_path_of, flagged_descendants,
#                                note_static_move, Frame::cond_move_static_moves
#   src/compiler/borrow_check.cpp is_cond_move_field_drop_temp takes the StmtRef
#   include/…/lir_schema.hpp     stmt_keys::COMPILER_GLUE (42)
#   include/…/lir_view.hpp       SLetView::compiler_glue
#   include/…/lir.hpp            SLet::compiler_glue
#   include/…/lir_mirror.hpp     lir_mirror_emit_let carries it
#   src/compiler/lir_mirror.cpp  emit_let_direct writes it
#   src/compiler/mono_clone.cpp  the Let clone carries it
# FOUR shapes, each with its own CONTROL REVERT (build rc 0 every time; the reds
# are the destructor COUNT and valgrind, never an exit code):
#   1 DECOMPOSITION. ctl `make_drop_stmt(tmp, tinfo)` (no skip list):
#     a1/a2/a3 `M1 M2 D1 D2 D1`, c1 `M1 D1 D1`, c3 arm2 `M1 M2 M3 D1 D2 D1 D3 D2
#     D1` (9 destructor calls for 3 values), overlap fixture rc 1, valgrind gate
#     rc 5 with `Invalid free`. Restored: every cell exact.
#   2 MIXED FIELD/TUPLE MOVE PATH — a SECOND, PRE-EXISTING defect of the same
#     class, found by enumerating the PROPERTY (a projection chain rooted at a
#     local) instead of the node. `mark_moved_expr` had two walkers, FieldRead
#     and TupleIndex, each bottoming out only at a VarRef, so a chain that MIXED
#     them was recorded by NEITHER: `consume(t.0.p)` and `consume(o.i.0)` double
#     -freed with NO conditional anywhere in the program (`M1 M2 D1 D2 D1`).
#     ctl (two walkers restored): b1/b2/b3/b4/a4/a5 red, a1/c1 green — the
#     partition is exact. valgrind gate rc 5, 4 invalid-access records.
#   3 THE CONTAINER'S SKIP IS NOT `moved_vars_`. A merge inside a LOOP BODY has
#     its per-branch move set reverted before the enclosing frame's drops are
#     emitted, so a path was FLAGGED and simultaneously absent from the
#     container's static skip: destroyed once unguarded and once by its flag,
#     with no ancestor/descendant overlap at all. ctl (`fd` not passed):
#     `while true { if c { consume(h.p); break; } else { break; } }` gives
#     `M30 M31 D30 D31 D30` on BOTH arms, the else arm moving nothing.
#   4 THE STATIC-MOVE WITNESS. Same revert, one level up: a descendant a merge
#     proved moved on EVERY arm also vanishes from `moved_vars_` inside a loop,
#     so the flagged ANCESTOR's field-wise drop had nothing to skip. ctl
#     (`note_static_move` not called): loop_overlap `M32 M33 D32 D33 D32`,
#     fixture rc 1, valgrind `Invalid free`.
# AND THE BORROW-CHECK EXEMPTION, PINNED AND RE-CLOSED. The parent replaced a
# NAME-prefix test with a structural one; that closed the borrow half and left
# the MOVE half open — `let __cmfd_9: Pay = h.p; return eatH(h);` compiled rc 0
# while the same program named `zz_9` was refused, because a field-read chain is
# exactly what a genuine partial move looks like. The exemption is now granted
# on PROVENANCE: the emitter stamps `stmt_keys::COMPILER_GLUE`, mono carries it,
# the predicate demands it. CONTROL (`sl.compiler_glue = false`): both glue
# fixtures fail to compile with "use of moved field 'h.p'" — the bit is READ,
# not merely written. ⚠ THE `if` SPELLING IS NOT A BITE-PROOF: under that same
# control `if c { consume(h.p); }` still compiled; only the MATCH form reaches
# the refusing walker, which is why `pass/cond_move_glue_name_admit` spells its
# glue cell as a match and says so at the line.
#   tests/logos/pass/cond_move_field_overlap.logos       (+ .expected)
#   tests/logos/pass/cond_move_glue_name_admit.logos     (+ .expected)
#   tests/logos/fail/cond_move_glue_name_borrow_fail.logos  (+ .expected)
#   tests/logos/fail/cond_move_glue_name_move_fail.logos    (+ .expected)
#   tests/logos/cond_move_field_valgrind_gate.sh   (logos_09_cond_move_field_valgrind)
# TWO ORACLES ON EVERY CELL. The count oracle is DEMONSTRATED BLIND — a
# `Vec<i64>` payload's owning struct never releases the sub-field (#133), so
# valgrind reports the same 64-byte loss whether the destructor ran once, twice
# or not at all, and no `Invalid free` ever appears. The overlap fixture
# therefore allocates with `malloc` and frees in its destructor: 90 allocs / 90
# frees, 0 invalid accesses, 0 bytes lost. Under every control above the same
# program aborts rc 134 (`free(): double free detected in tcache 2`) — the
# payload choice is what turned a silent rc-0 defect into an aborting one.
# COST, INTERLEAVED IN ONE PROCESS (ctl = this same tree with shapes 1, 3 and 4
# reverted, saved as a second `logosc` binary; shape 2 on in both): the emitted
# code SHRANK. 111 drop/move fixtures — compile time 186.430s -> 186.119s
# (-0.17%), object bytes 2 051 064 -> 2 050 336 (-0.0355%), and exactly ONE
# fixture's object changed at all (`cond_move_field_overlap`, -728 B). A
# 60-fixture unrelated slice: -0.04% time, object bytes IDENTICAL to the byte.
# The field-wise drop does not add code — it removes the descendant's branch
# from the ancestor's glue.
# STILL OPEN, MEASURED AND NOT CLOSED HERE: an ARRAY ELEMENT cannot be flagged
# (`path_segment_type` cannot name one), so `ov_array` pins the whole-array drop
# as correct-today rather than element-wise; and a value whose ANCESTOR type has
# its own `impl Drop` runs that `drop` on a partially-moved value (`ov_userdrop`
# pins what the compiler does — counts balance, Rust would refuse the move).
# +5 registered: 7562 -> 7567 / 3879 -> 3884 / tier_commit 46 -> 46.
# PREDICTED BEFORE RECONFIGURE as 2 pass + 2 fail + 1 gate = 7567, and the
# tier_commit column unmoved because the valgrind gate declares tier_full;
# verified by the gate's own measurement. Pins re-derived BY DIRECT FILE
# LISTING: tests/logos/pass/*.logos 2351 -> 2353, tests/logos/fail/*.logos
# 800 -> 802, tests/logos/*.sh 65 -> 66.
# The direct-door gate's own corpus/nonglob pins moved with them (2351 -> 2353,
# 2160 -> 2162), re-derived the same way; glob unmoved at 191 and doors unmoved
# at 36 = 10 + 26.
# 2026-08-24 (#123 — ONE ATTRIBUTE, THREE ANSWERS. `#[no_auto_drop]` is the
# `ManuallyDrop<T>` lang-item shape and `docs/spec/items.md`
# `item.struct.no-auto-drop` says it suppresses NEITHER-user-drop-NOR-field-glue.
# The 2026-08-23 landing added the second consult (mlir-gen `value_needs_drop`,
# which decides a FIELD's fate). MEASURED ON THIS TREE BEFORE THIS ROUND, both
# oracles, `/home/logos/sandbox/sub_c/p{1,2,3,4}.logos`:
#   Vec<NAD> (2 elements)        -> D1 D2      both suppressed values destroyed
#   Box<NAD>                     -> D3
#   fn sink<T>(t: T) at T=NAD    -> D4         (concrete `fn eat(n: NAD)` correct)
#   Vec<Vec<NAD>>                -> D6
#   Rc<NAD>                      -> D3
#   Vec<ManuallyDrop<Pay>>       -> D2         the lang item itself
#   Box<ManuallyDrop<Pay>>       -> D3
#   `#[no_auto_drop]` + impl Drop, as a LOCAL      -> U (user destructor ran)
#   the SAME value as a struct FIELD               -> nothing
#   by-value param / move-closure capture / shadow -> U
# while Vec<OQ> (OQ { n: NAD }), array, tuple, Option, Vec<Wrap> all HELD. The
# discriminator is not the sibling and not the depth: it is whether the storage
# site goes through a MONOMORPHISED body.
#
# THE CENSUS, BY THE QUESTION AND NOT BY THE ATTRIBUTE NAME. `grep -rnE
# "(value_needs_drop|has_droppable_fields|drop_fn_for|needs_drop|
# type_no_auto_drop|type_is_no_auto_drop)\(" --include=*.cpp --include=*.hpp
# src/ include/` = 58 lines, of which 14 are the definitions/declarations
# themselves, so 44 PREDICATE CONSULTS across 9 files (mlir_gen_stmt 19,
# sema.cpp 7, sema_stmt 6, sema_impl.hpp 3, borrow_check 4, sema_expr 2,
# sema_auto_trait 2, mlir_gen_dyn 1) — plus 6 sites that EMIT a drop without
# consulting any predicate at all: the two steps of `gen_stmt_kind(SDropView)`
# (`v.drop_fn()` is called on trust, `v.drop_fields()` gates the recursion) and
# the four assignments in mono_clone's `__typevar_pending__drop` arm that
# MANUFACTURE `drop_fn = <concrete>+"__drop"` and `drop_fields = true` for every
# substituted struct. 50 decision sites. THE SIX UNCONSULTING ONES WERE THE
# DEFECT: everything a generic body drops goes through them.
#
# WHAT LANDED — two gates, one per layer, each the layer's single answer:
#   src/compiler/mlir_gen_stmt.cpp  MLIRGenImpl::type_is_no_auto_drop (new),
#                                   consulted by `value_needs_drop` (replacing
#                                   its inline lookup) AND at the top of
#                                   `gen_stmt_kind(SDropView)` — the LAST gate,
#                                   the one mono's manufactured drops reach
#   src/compiler/sema.cpp           SemaChecker::type_no_auto_drop (new),
#                                   consulted at the top of `make_drop_stmt` —
#                                   the ORIGIN of every compiler-emitted scope
#                                   drop, and the site that closes the
#                                   `drop_fn_for` (user-`impl Drop`) half
#   src/compiler/sema_impl.hpp      the declaration
#   tests/logos/key_identity.ledger  +1 row (mlir_gen_stmt all_struct_defs_ O 1
#                                   concrete_struct_name(ty)), and sema.cpp
#                                   structs_ O 2 -> O 3
# ⚠ NEITHER HELPER IS CONSULTED FROM `drop_fn_for`, `is_move_type`,
# `compute_auto_copy_types` OR borrow_check's `needs_drop`. Suppressing the
# destructor does not make the value COPY: a `ManuallyDrop<T>` still MOVES, and
# a non-move `ManuallyDrop` would hand out duplicate owners of the inner T,
# which is the defect the attribute exists to prevent. Those four are the sites
# that CANNOT honour it, and the reason is one sentence: they answer "who owns
# this", not "who destroys it".
# ⚠ THE THIRD FAMILY IS ALREADY HONOURED, DOWNSTREAM, AND WAS MEASURED RATHER
# THAN READ. `sema_stmt.cpp` drop_old_referent (678) / drop_old (2972) /
# drop_old_place (7943) and `sema_impl.hpp` the B8 uninit drop flag (2928) all
# test `!drop_fn_for(t).empty() || has_droppable_fields(t)`, so the user-drop
# half sets their flag for a suppressed type. They emit NOTHING anyway: the
# lowering asks `value_needs_drop` again. CONTROL: `let mut y: Pay = mk(1); y =
# mk(2);` prints `D1` before the store at all three sites (the mechanism is
# live), and the identical program at `#[no_auto_drop] NADD` prints nothing —
# under the FULL revert as well. Over-set upstream, refused downstream, no
# observable effect; recorded, not "fixed" into a fourth arm.
#
# CONTROL REVERTS — three binaries, all built from THIS tree, build rc 0 each:
#   ctl_both (both gates off): `pass/no_auto_drop_container` rc 1, program rc
#     134 `free(): double free detected in tcache 2` at cell `vec`, valgrind six
#     Invalid-free records. p1/p2/p3/p4 red exactly on the ten cells listed above.
#   ctl_mlir (SDrop gate off, sema gate on): IDENTICAL rc 134 at the same cell —
#     the mlir gate is the one that fires for every container cell.
#   ctl_sema (sema gate off, SDrop gate on): ALL 34 probe cells and BOTH fixtures
#     GREEN, and the emitted objects are BYTE-IDENTICAL on all six programs.
# ⚠ SO THE SEMA ARM HAS NO FIXTURE THAT BITES IT, AND I COULD NOT BUILD ONE.
# It is not a dead arm — its condition is true during a shipped compile (a
# `#[no_auto_drop] impl Drop` local reaches `make_drop_stmt` and is refused
# there) and under ctl_mlir it alone greens four cells (p3 ud_local, p4
# clos_nadd / param / shadow). It is REDUNDANT with a downstream net, not
# unreached. It is kept because it is the site that makes SEMA's own answer to
# the question uniform, and because the two layers read DIFFERENT maps
# (`structs_` vs `all_struct_defs_`), so neither subsumes the other
# structurally. That is a judgement, and it is the one thing in this row a
# reviewer should re-open first.
# ⚠ ONE DRAFT DEFECT CAUGHT BEFORE IT SHIPPED: the first `type_is_no_auto_drop`
# had a THIRD, bare-`struct_name()` fallback. `all_struct_defs_` carries a
# first-registered-wins bare alias, so a user struct sharing a name with a
# suppressed stdlib type would have inherited the suppression and LEAKED —
# silent, and in the direction no fixture looks. Removed and re-measured: the
# two qualified steps are sufficient for the generic instance
# (`Vec<ManuallyDrop<Pay>>` clean without it).
# ⚠ AND ONE GATE-BLINDING SIDE EFFECT, caught by `logos_00_key_identity_lint`:
# placing `type_no_auto_drop` immediately ABOVE `has_droppable_fields` put its
# qualified `structs_` probe inside the lint's ORDER_WINDOW, silently promoting
# an UNRELATED bare `current_type_bounds_` lookup from cell D to cell O — a
# grounded site reclassified as order-protected on the strength of a probe in
# another function. The helper now sits BELOW `has_droppable_fields` and the
# row is D again. Two of the three ledger rows the lint asked for were real.
#
# THE FIXTURE PAIR — 29 values, 25 storage sites, both directions on every cell:
#   tests/logos/pass/no_auto_drop_container.logos      (+ .expected)
#   tests/logos/pass/no_auto_drop_container_ctl.logos  (+ .expected)
# The suppression side reclaims twenty values BY HAND (`R<n>`) — the other half
# of the ManuallyDrop contract — and lets the compiler destroy nine (`D<n>`);
# exactly one of R/D per M, and no `U`. The control twin is the same program
# with the attribute removed and the hand reclaim removed with it: 29 `D`, four
# `U`, no `R`. The pair is what stops a suppression fix being satisfied by a
# compiler that emits no drop glue at all. `ManuallyDrop` itself cannot appear
# on the control side (its attribute is stdlib's), so those three cells hold a
# bare `Pay` in the same three containers and the genuine wrapper is exercised
# by `md_inner`, correct on both sides.
# TWO ORACLES, and the payload is `malloc`/`free` because the count oracle is
# DEMONSTRATED BLIND (#133: a user-`Drop` value in a field never releases its
# sub-fields, so a `Vec<i64>` payload loses the same 64 B whether the destructor
# ran once, twice or never, and never reports an Invalid free). Both fixtures:
# 42 allocs / 42 frees, 0 invalid accesses, 0 bytes lost. The two new gates
# re-use the EXISTING script with a different fixture argument — no new `.sh`:
#   logos_09_no_auto_drop_valgrind      pass/no_auto_drop_container.logos
#   logos_09_no_auto_drop_ctl_valgrind  pass/no_auto_drop_container_ctl.logos
#
# #116 AND #119 RE-MEASURED UNDER BOTH ORACLES — NEITHER IS BROKEN TODAY, and
# neither depends on this round. `ArrayIntoIter` (8 values, drained / partially
# drained / never advanced) and `OnceCell` (set+into_inner / discarded /
# unset / get_or_init, 7 values incl. the `T::default()` seed) were re-run with
# a malloc/free payload and NO `println!` (the fmt path's own String allocations
# swamp the leak report and were mistaken for a defect on the first pass):
# p6 9 allocs / 9 frees, p7 8/8, "All heap blocks were freed", 0 errors — and
# BYTE-FOR-BYTE the same transcript and the same valgrind verdict under
# ctl_both. All 19 registered `dupown_*` + `array_into_iter` fixtures rc 0.
# Their `#[no_auto_drop]` buffers survive the container hole only because
# neither is ever stored in a generic container nor passed to a generic sink.
#
# COST, INTERLEAVED IN ONE PROCESS (ctl/fix/ctl/fix per fixture; the baseline
# binary is `logosc_ctl_both`, this same tree with both gates reverted and saved
# as a second compiler): the emitted code SHRANK.
#   235 drop/move/cell/iter fixtures  199.114s -> 197.297s (-0.91%),
#     object bytes 5 273 680 -> 5 273 256 (-0.0080%), ONE object changed
#     (`no_auto_drop_container`, -424 B)
#   60 unrelated fixtures             52.481s -> 52.262s (-0.42%),
#     object bytes IDENTICAL to the byte, 0 objects changed
# Suppressing drop glue removes code; it does not add any.
#
# STILL OPEN, MEASURED AND NOT CLOSED HERE:
#   * `sema_impl.hpp:3234` refuses `let s = arr[i]` when `needs_drop(et)`. For a
#     `#[no_auto_drop]` element that refusal is arguably an over-refusal (the
#     element has no destructor to manage), but widening a REFUSAL is not a
#     suppression fix and no cell demanded it.
#   * `mono_clone.cpp` still MANUFACTURES `drop_fn`/`drop_fields` for a
#     suppressed concrete struct; the LIR carries a drop the lowering then
#     discards. Honest-IR cleanup, no observable effect, deliberately not
#     shipped as a third arm that fires zero times.
# +4 registered: 7567 -> 7571 / 3884 -> 3888 / tier_commit 46 -> 46.
# PREDICTED BEFORE RECONFIGURE as 2 pass + 0 fail + 2 gate REGISTRATIONS = 7571,
# tier_commit unmoved because both gates declare tier_full; `ctest -N` three ways
# agreed exactly. Pins re-derived BY DIRECT FILE LISTING, not by arithmetic:
# tests/logos/pass/*.logos 2353 -> 2355, tests/logos/fail/*.logos 802 -> 802,
# tests/logos/*.sh 66 -> 66 (the gate SCRIPT is re-used, not copied).
# The direct-door gate's corpus/nonglob moved with them (2353 -> 2355,
# 2162 -> 2164), re-derived the same way; glob unmoved at 191 and doors unmoved
# at 36 = 10 + 26 — neither fixture declares a container family or a `direct`
# output form.
# 2026-08-24 (CLASS D, cell D-c — THE ARRAY-LITERAL SPELLING OF A RETURNED
# TEMPORARY BORROW, and the NAMED-local twin that is not a temporary at all.
# `fn f(x: i64) -> &[i64] { return &[x]; }` compiled, linked and returned 81
# where 1 is correct; `let a: [i64;2] = [x,x]; return &a;` returned 55 where 3
# is correct. `LOGOS_DUMP_RETGATE=1` proved the return gate is REACHED
# (`retkind=26 typed=1`) and answers `prov{loc=0 tmp=0 np=0}` — while the SAME
# trace line prints `srcs=[a,]`, because `collect_ref_sources_paths` has carried
# the SliceLit/SliceIndex pair since D1 residuals R1/R2 and `prov_of` never got
# them. NOT a new mechanism and NOT a new deposit door: two `case` labels in an
# existing switch, mirroring the pair the sibling walk already has. SlicePtr is
# the node the array->slice coercion actually returns (kind 26, not 23).
#   src/compiler/borrow_check.cpp   prov_of: case SliceLit, case SlicePtr
#   tests/logos/fail/bc_slice_return_temp_array_fail.logos   (+ .expected)
#   tests/logos/fail/bc_slice_return_local_array_fail.logos  (+ .expected)
#   tests/logos/pass/bc_slice_return_param_admit.logos       (+ .expected)
# CONTROL REVERT, stated: with the two arms deleted and REBUILT, both refuse
# fixtures rc 0 (admitted) and the admit twin rc 0; restored and rebuilt,
# rc 1 / rc 1 / rc 0. The green checkpoint was re-proved between the two.
# ⚠ AND IT REFUTES TASK #92 AS WRITTEN. #92's list lives verbatim at
# src/compiler/borrow_check.cpp ("MISSING LANGUAGE FEATURE, MEASURED, NOT A
# DEFECT") and enumerates `&0i64` under three ANNOTATIONS, concluding "there is
# today no way to write the shape at all". Re-measured: the three still refuse,
# but `fn foo() -> &[i64] { return &[0i64]; }` compiled — the enumeration was BY
# SPELLING, and the property is "return a borrow of a temporary", whose four
# spellings are `&<scalar lit>`, `&<tuple lit>`, `&<struct lit>` (all refused)
# and `&<array lit>` (admitted, and DANGLING, not promoted). #92's stated repair
# site is also wrong for the missing member: `&[0i64]` never reaches an
# `AddrOfTemp` — it is a SliceLit. #92 should be re-filed as TWO things: a
# promotion feature for the three, and this dangling defect for the fourth,
# which this row closes.
#   PREDICTED  ctest -N  7577 -> 7580  (+3: 1 pass + 2 fail; tier_commit 46
#              unmoved — a fail fixture carries no tier_commit label and this
#              pass fixture is not in the tier's population)
#   MEASURED   ctest -N  7580 / 3897 / 46          exact
# Pins re-derived BY DIRECT FILE LISTING, not by arithmetic:
# tests/logos/pass/*.logos 2358 -> 2359, tests/logos/fail/*.logos 805 -> 807,
# tests/logos/*.sh 66 -> 66. The direct-door gate's corpus/nonglob moved with
# them (2358 -> 2359, 2167 -> 2168), re-derived the same way; glob unmoved at
# 191 and doors unmoved at 36 = 10 + 26.
# 2026-08-24 (CLASS D, cell D-b — A BLOCK TAIL BORROW OF A BLOCK-LOCAL, i.e.
# DOOR B'S OWN BUG IN A SECOND CHANNEL. `let r: &i64 = { let t = mk(); &t.n };`
# admitted. The isolating control differs in ONE PROPERTY, not one line: the
# import's control moved TWO (temporary->named AND let->assign), so it was
# rebuilt — `db_iso_tail_assign` (tail + ASSIGN) also admitted, which is what
# proves it is the tail POSITION and not the `let`.
# MECHANISM, proved not inferred: §B6's record for `r` is made by
# `record_ref_sources` at the enclosing `let`, i.e. AFTER `visit_block` popped;
# `collect_ref_sources_paths`' AddrOf/AddrOfTemp arms are guarded by `var_has`,
# a LIVENESS filter, so a popped `t` emits nothing. The n7 pair settles it in
# one run: `[retgate] … prov{loc=0 tmp=0 np=0} srcs=[]` for the tail against
# `prov{loc=1 …} srcs=[t,]` for the fn-scope twin — both channels flipping on
# one property. ⚠ THE FIRST HYPOTHESIS WAS WRONG AND WAS REFUTED BY PROBE, not
# argued away: `db_stale_name` predicted a recorded-but-late entry tripping on a
# later unrelated `t` and admitted (rc 0) — nothing is recorded at all.
# `visit_block`'s own comment already states this bug in the LOAN channel's
# words ("the hop ran AFTER visit_block returned, i.e. after pop_scope had
# already released the loan"). The §B6 answer is now taken at the SAME point,
# beside that hop, over the frame the pop is about to erase. No map is written
# and no deposit door is added; the diagnostic is `check_live`'s existing E0597
# string and the population is `collect_ref_sources`, unchanged.
#   src/compiler/borrow_check.cpp   visit_block, before pop_scope
#   tests/logos/fail/bc_block_tail_borrow_local_fail.logos   (+ .expected)
#   tests/logos/fail/bc_if_tail_borrow_local_fail.logos      (+ .expected)
#   tests/logos/pass/bc_block_tail_borrow_outer_admit.logos  (+ .expected)
# CONTROL REVERT, stated: block removed and REBUILT -> db_probe rc 0,
# n4_tail_if rc 0, n5_tail_match rc 0, and the correct twin db_iso_let_noblock
# rc 0; restored and rebuilt -> rc 1 / 1 / 1 / 0.
# ⚠ THE IF- AND MATCH-ARM TAILS CAME WITH IT and were measured, not assumed —
# both lower to a block whose tail is the borrow and both reach this site. The
# LOOP-BREAK tail (`break &t.n`) and the RETURN tail (`return { let t = …;
# &t.n };`) DO NOT: they pass no escaping result here and STAY OPEN, with their
# probes recorded (n6_loop_break, n7_return_tail, both rc 0).
#   PREDICTED  ctest -N  7580 -> 7583  (+3: 1 pass + 2 fail)
#   MEASURED   ctest -N  7583 / 3900 / 46          exact
# Pins re-derived BY DIRECT FILE LISTING: tests/logos/pass/*.logos 2359 -> 2360,
# tests/logos/fail/*.logos 807 -> 809, tests/logos/*.sh 66 -> 66. The
# direct-door gate's corpus/nonglob moved with them (2359 -> 2360,
# 2168 -> 2169); glob unmoved at 191, doors unmoved at 36 = 10 + 26.
# 2026-08-24 (CLASS D, cell D-d.2 — AN AUTO-REF'D `&mut self` RECEIVER IN
# ARGUMENT POSITION WALKED PAST A LIVE B82 MUT RESERVATION.
# ⚠ THE FILED PROPERTY WAS WRONG AND WAS REFUTED BY PROBE, NOT ARGUED AWAY. The
# import filed "a loan created by a NESTED CALL in argument or subscript
# position". The block is irrelevant (`d2i`/`d2f`/`d2m` all refuse) and so is
# the nesting (`d2j`, no block at all, admitted); and the SUBSCRIPT half,
# `v[v.len()-1] = …`, DOES NOT REPRODUCE — it is a correct program that rustc
# accepts under two-phase borrows, B82 already models the reservation, and
# `dd_vec` admits as it should. What is left is the auto-ref'd `&mut self`
# receiver.
# MECHANISM: `v.bm(0)` returns `&mut i64`, so its receiver borrow is HELD
# ACROSS the call; `visit_args` routes a ref-kind argument through
# `take_ref_borrows` -> `take_borrow`, which under `in_call_args_ > 0` deposits
# a mut RESERVATION instead of `mut_borrowed`. `take_borrow` reads that counter
# back at its own B82 arm ("Rust rejects f(&mut x, &mut x) too"), which is why
# the same mutation spelled as a free call always refused; the AddrOfTemp arm of
# `visit` — the node an auto-ref'd receiver actually IS — read `mut_borrowed`,
# `shared_borrows` and both field tables and never `mut_reservations`.
# NOT a new deposit door and not a new counter: one `else if` on a counter that
# is already written at one site and read at another, spelling reused verbatim.
#   src/compiler/borrow_check.cpp   visit, case AddrOfTemp
#   tests/logos/fail/bc_recv_reservation_conflict_fail.logos   (+ .expected)
#   tests/logos/pass/bc_recv_reservation_disjoint_admit.logos  (+ .expected)
# CONTROL REVERT, stated: branch removed and REBUILT -> refuse fixture rc 0,
# admit twin rc 0; restored and rebuilt -> rc 1 / rc 0.
# ⚠ THE ADMIT TWIN IS THE WHOLE ARGUMENT. `is_mut` only, because B82's
# reservation is deliberately compatible with shared reads taken during the
# same argument evaluation — `v.push(v.len())` is a two-phase borrow and must
# stay admitted. So must `two(v.pushret(1), v.pushret(2))`, where each receiver
# borrow ENDS at its own call and nothing is held across (`p1`, rc 0 — and the
# diagnosis's claim that rustc gives E0499 there is WITHDRAWN: nothing holds
# either borrow past its call, and the same reading makes `p3`/`p4` correct in
# both orders). The distinction the reservation encodes is exactly "does the
# borrow outlive the inner call", which is why `v.bm(0)` refuses and
# `v.pushret(1)` does not.
# ⚠ WHAT IS STILL OPEN, WITH ITS PROBE: the receiver TAKES no reservation of its
# own (this arm is check-only by B94's policy). Giving it one would be deposit
# door N+1 — the #87 disease — so it was NOT written; `p1` is the probe, and on
# the reading above it is not a hole.
#   PREDICTED  ctest -N  7583 -> 7585  (+2: 1 pass + 1 fail)
#   MEASURED   ctest -N  7585 / 3902 / 46          exact
# Pins re-derived BY DIRECT FILE LISTING: tests/logos/pass/*.logos 2360 -> 2361,
# tests/logos/fail/*.logos 809 -> 810, tests/logos/*.sh 66 -> 66. The
# direct-door gate's corpus/nonglob moved with them (2360 -> 2361,
# 2169 -> 2170); glob unmoved at 191, doors unmoved at 36 = 10 + 26.
# 2026-08-24 (CLASS D, D-c's NEIGHBOURS — A PROJECTION OF A TEMPORARY.
# `&[x][0u64]` and `&S{n:x}.n` returned borrows into storage that dies at the
# semicolon, and both compiled. `value_local_root` is ALREADY the walk for this
# question — it peels FieldRead/TupleIndex/IndexRead/Deref with the raw-pointer
# stop — and it terminates ONLY on a `VarRef`. A temporary has no name, so the
# walk fell off the end and prov_of conservative-accepted. ONE terminal test,
# using `is_temporary_value_expr`, the predicate that already exists for
# "this expression IS the temporary" and is read three lines above.
# ⚠ THE `!is_ref_kind` GUARD IS LOAD-BEARING, and its twin is what says so:
# that predicate answers YES for ANY `Call`, and `&get(b).n` where `get`
# returns a REFERENCE borrows the CALLER's storage. The value-returning call
# (`&mk().n`) is a genuine dangle and is now caught; the param-rooted one is
# answered earlier by `inner_prov` and never reaches this walk.
#   src/compiler/borrow_check.cpp   value_local_root (terminal) + prov_of
#   tests/logos/fail/bc_return_borrow_of_temp_projection_fail.logos (+ .expected)
#   tests/logos/pass/bc_return_borrow_through_ref_call_admit.logos  (+ .expected)
# CONTROL REVERT, stated: terminal test removed and REBUILT -> refuse fixture
# rc 0, admit twin rc 0; restored and rebuilt -> rc 1 / rc 0.
#   PREDICTED  ctest -N  7585 -> 7587  (+2: 1 pass + 1 fail)
#   MEASURED   ctest -N  7587 / 3904 / 46          exact
# Pins re-derived BY DIRECT FILE LISTING: tests/logos/pass/*.logos 2361 -> 2362,
# tests/logos/fail/*.logos 810 -> 811, tests/logos/*.sh 66 -> 66. The
# direct-door gate's corpus/nonglob moved with them (2361 -> 2362,
# 2170 -> 2171); glob unmoved at 191, doors unmoved at 36 = 10 + 26.
# 2026-08-24 (CLASS D, cell D-a — AN ANONYMOUS RVALUE TEMPORARY, ONCE IT
# PASSES THROUGH A CALL. `let x: It = iter(&mk());` admitted.
# ⚠ THE FILED CONTROL MOVED TWO PROPERTIES AT ONCE (temporary->named AND
# let->assign) and was REBUILT before anything was concluded:
# `da_iso_tmp_assign` (temporary + assign) admits, `da_iso_let_named` (named +
# let) refuses -> it is the temporary, and the conclusion holds for the right
# reason.
# MECHANISM: prov_of's AddrOfTemp arm answers `{is_local=true, is_temp=false}`
# for a direct `&<rvalue>` on the RVALUE-LIFETIME-EXTENSION rule — correct for
# `let r = &mk();`, which rustc extends — and the Call arm merged that answer
# through the call UNCHANGED, while the `let` gate reports on `is_temp` ALONE.
# Extension is a property of the CONSUMING SITE, not of the expression.
# ⚠ THE FIX IS NOT THE ONE THE DIAGNOSIS RECOMMENDED, and it is smaller. The
# diagnosis proposed re-siting prov_of's AddrOfTemp arm and moving the
# extension exemption to the `Let` site — which changes the answer for EVERY
# consumer, including the direct `let` the exemption exists for. The rule
# already exists ONE ARM UP, in the MethodCall arm: "a temporary receiver + a
# ref-self method => is_temp" (`recv_contributes &&
# is_temporary_value_expr(v.receiver()) && method_self_kind(v) != 0`). This is
# the same statement for a temporary ARGUMENT, applied where the argument is
# merged so it cannot fire for one the callee does not let reach the result.
# The direct forms never reach the Call arm and are untouched — `e1`
# (`let r = &mk2();`) and `e2` (`let r = &mk2().n;`) still admit, `e3`
# (`let r = thru(&mk2());`) now refuses, which is exactly Rust.
#   src/compiler/borrow_check.cpp   prov_of, case Call (merge_arg_prov)
#   tests/logos/fail/bc_let_borrow_temp_through_call_fail.logos (+ .expected)
#   tests/logos/pass/bc_let_borrow_temp_extended_admit.logos    (+ .expected)
# CONTROL REVERT, stated: lambda removed and both merge loops restored to
# `prov_of(a)`, REBUILT -> refuse fixture rc 0, admit twin rc 0; restored and
# rebuilt -> rc 1 / rc 0.
#
# ⚠ THE RED LIST WAS NOT EMPTY, AND ITS NAMES WERE THE SPEC — the only cell in
# this round with one. It came in two waves and BOTH were the SAME idiom, which
# is what says the shape is right rather than merely patchable.
#   WAVE 1, the stdlib build itself FAILED — five functions:
#     btvec_node_total  pk_private  pk_merged_payload  btss_batch_insert
#     btfl_batch_insert
#   WAVE 2, ten ctest reds — and NINE of them are ONE source location set,
#   `BtflBranchRef::{totals, update_row, set_child_addr}` (stdlib/mem/bt/
#   btfl.logos), a generic impl instantiated across eight memoria fixtures:
#     memoria_btfl_multimap  memoria_btfl_tristream  memoria_btfl_vle
#     memoria_ctr_meta  memoria_dyn_boundary  memoria_example_multimap
#     memoria_gen_multimap  memoria_showcase_deem
#   TWO of the three were DEAD BINDINGS — `let mut cb: ColRef = …` in
#   `set_child_addr` and `let mut ub: ColRef = …` in `update_row`, both
#   declared and never read, both deleted with the round that made them
#   visible; `totals` got the hoist.
#   The TENTH is `pass/dyn_return_ref_strip`, and it is a CORPUS FIXTURE that
#   carried the defect: `let d1: &dyn Speak = as_dyn(&Inner { v: 5 });` — the
#   struct-literal temporary drops at the end of the statement while `d1`
#   borrows into it past it, which rustc rejects on the same line. The fixture's
#   SUBJECT is vtable-key stripping for a `&dyn Trait` returned from a `&T`
#   parameter; that is untouched, still dispatched, still exit 42. NOTHING WAS
#   WEAKENED — no `.expected`, no gate, no timeout, no attribute; one owner was
#   bound to a variable so the borrow it already relied on is legal.
# Every stdlib site is `let b: ColRef = <helper>(&node_view_at(p), …);`. `ColRef` is
# DECLARED `#[borrow_carrying]` with the comment "Borrows its NodeView, so no
# resize can happen while it lives" (stdlib/mem/bt/view.logos), and
# `&node_view_at(p)` is a temporary that drops at the end of the statement — so
# under the attribute's own contract these are E0716, and rustc rejects the
# shape too. They were invisible because nothing asked. They are REPAIRED, not
# excused, in the idiom the file already uses three lines away
# (`let mut a: NodeView = node_view_at(node);`): the view is bound to a local so
# the borrow the attribute claims is honest. AFTER the repairs the red list is
# EMPTY: `ctest -L pass -LE imported` 2540/2540, `ctest -L fail` 1471/1471.
# No behaviour changes — `NodeView`
# and `ColRef` are both `{ *mut PkdAlloc, … }` and every column re-resolves per
# call — which is precisely why the violation was harmless in fact and real in
# contract. NOTHING WAS WEAKENED: no gate, no fixture, no attribute.
#
# ⚠ WHAT IS LEFT OPEN, WITH ITS PROBE, RATHER THAN CLOSED WITH A NEW DOOR: the
# ASSIGN half. `da_iso_tmp_assign` (`let mut x: It = …; x = iter(&mk());`)
# STILL ADMITS at rc 0. The Assign arm has no E0716 report at all: it records
# through `note_holder_escape_prov`, which is ONE helper with FOUR call sites
# (assign / declared / outparam / …) and no report anywhere. Giving it one is a
# new refusal channel across four doors, not a one-line consult of a fact that
# is already computed — deposit door N+1, the #87 disease — so it was NOT
# written. Same call as the class-A round, and for the same reason.
#   PREDICTED  ctest -N  7587 -> 7589  (+2: 1 pass + 1 fail)
#   MEASURED   ctest -N  7589 / 3906 / 46          exact
# Pins re-derived BY DIRECT FILE LISTING: tests/logos/pass/*.logos 2362 -> 2363,
# tests/logos/fail/*.logos 811 -> 812, tests/logos/*.sh 66 -> 66. The
# direct-door gate's corpus/nonglob moved with them (2362 -> 2363,
# 2171 -> 2172); glob unmoved at 191, doors unmoved at 36 = 10 + 26.
# ══ 2026-08-24 · CLASS D VERIFY — THE FIVE MISSES + #92 CONST PROMOTION ═════
#
# The class-D landing's own adversarial verify found five misses. This round is
# exactly those, in the order they had to be taken, plus the promotion decision.
#
# ── MISS 3 (FIRST, because it was an OVER-REFUSAL LIVE IN THE TREE) ─────────
# D-b's new tail check compared §B6 SOURCE NAMES against `scopes_.back().
# declared` as STRINGS, so a SHADOWED NAME in an inner block produced a false
# E0597. One-property pair, only the inner local's NAME differs:
#   let o: Buf = mk2();
#   let _r: &i64 = { let p: &i64 = &o.n; let o: i64 = 1i64; let _u: i64 = o; p };
#                                              -> REFUSED
#   ... with the inner local named `zz`         -> ADMITTED
# THE SIBLING HAD IT TOO, and the brief asked whether one predicate can serve
# both: IT CAN, AND IT DOES. pop_scope's `dangling_` deposit is the same
# question one frame later — measured on its own one-property pair
# (`let r = &o.n; { let o: i64 = …; }  return *r;` refused, `zz` admitted) —
# and both now read `dying_binding`.
# MECHANISM FOUND, NOT MINTED: F5 ("a lookup KEY is not an IDENTITY", third
# instance in this file at BorrowRecord::holder_slot) already carries the dense
# per-binding SLOT and already has `note_binding_slot`/`slot_of_binding`. §B6's
# sources were the FOURTH instance and the only one still keyed on the bare
# name; the slot is captured where the source is COLLECTED, which is the only
# point at which the name still denotes the binding the borrow was formed from.
#   src/compiler/borrow_check.cpp  struct RefSrc, ScopeFrame::declared_slots,
#                                  dying_binding, visit_block's D-b arm,
#                                  pop_scope's §B6 arm
#   tests/logos/pass/bc_block_tail_shadowed_name_admit.logos (+ .expected)
# CONTROL REVERT, stated: the slot comparison removed from `dying_binding`,
# REBUILT -> both shadow probes rc 1 and both `zz` twins rc 0; restored and
# rebuilt -> rc 0 / rc 0, with the two genuine dangles at rc 1 throughout.
# RED LIST: EMPTY. `ctest -L fail` 1471/1471, `-L pass -LE imported` 2540/2540.
#
# ── #92 CONST PROMOTION (SECOND, because it is what makes MISS 4 CORRECT) ───
# Victor's decision: Rust promotes `&<const expr>` to `&'static`, parity is the
# default, nothing may be refused. IMPLEMENTED AS A PAIR, and the pair is the
# whole point: the emitter's `AddrOfTemp` tail is `create_entry_alloca` + store,
# i.e. a FRAME SLOT, so relaxing borrow_check alone would have turned a refused
# shape into an ADMITTED DANGLE. One predicate, two consumers:
#   include/logos/compiler/const_promote.hpp   is_const_value / is_promoted_borrow
#   src/compiler/borrow_check.cpp   prov_of, AddrOfTemp arm -> {} (no provenance)
#   src/compiler/mlir_gen_expr.cpp  gen_promoted_const — an Internal CONSTANT
#                                   global; fails CLOSED via bug_null if the
#                                   two halves ever disagree
#   src/compiler/sema_stmt.cpp      promotion takes precedence over temporary
#                                   lifetime EXTENSION: `let z: &i64 = &0i64;`
#                                   was rewritten to a NAMED FRAME LOCAL
#                                   (`__lit_temp_N`), which is what
#                                   pass/regions/regions-bot dangled on;
#                                   `[retgate]` named it (`srcs=[__lit_temp_0,]`)
# ⚠ SCOPE, STATED: scalar literals and arrays of scalar literals, the EMPTY
# array included. `&S{..}` / `&(a,b)` are NOT promoted — they keep today's
# refusal, a KNOWN residual divergence from Rust, not a new hole, because the
# emitter cannot yet materialise them and the shared predicate is exactly what
# the emitter can do.
#   tests/logos/pass/bc_const_promotion_admit.logos (+ .expected, exit 59)
# ⚠ AND IT IS NOT "IT COMPILES": the fixture stomps the frame with 71 in eight
# i64 slots between the borrow and the read, and the exit code is the VALUE.
# ⚠ ONE FIXTURE ASSERTED THE OPPOSITE AND WAS RE-HOMED, NOT DELETED:
# tests/imported/pass/nll/return-ref-to-temp.logos (`fn make() -> &i32 { return
# &5i32; }`) pinned a refusal rustc does not make. It MOVED OUT OF
# `tests/imported/fail/nll/` into the path named above, with `exit: 5` — a STRICTLY STRONGER claim about the
# same program (it must now compile, link, run and hand back a READABLE
# pointer, which a frame-slot lowering could not). Imported total unmoved at
# 3683.
#
# ── MISS 4 — `-L imported` WAS NOT RUN BY THE LANDING. IT IS NOW ────────────
#   BEFORE this round:  3679/3683  (4 red)
#   AFTER  this round:  3681/3683  (2 red)  == THE PINNED COUNT
# and the COMPOSITION is the finding, because the pin's two names changed:
#   • `empty-slice-return-b172` (`return &[];`) — the landing's regression,
#     CLOSED by promotion.
#   • `regions-bot` (`let zero: &i64 = &0i64; return zero;`) — one of the two
#     PINNED #111 over-refusals, ALSO CLOSED by promotion. #111 is down to one.
#   • `if-generic` — NOT this landing and NOT a defect: "use of moved variable
#     'expected'" on an unbounded generic `T`, i.e. DIVERGENCE A16 (structural
#     auto-Copy became a decision, 31e4002e, the same day). rustc rejects the
#     same program without a `Copy`/`Clone` bound; the IMPORT relied on the old
#     accident. FOR VICTOR: the #111 pin line (census 3252) now names the wrong
#     pair — it should read `call-through-ref-to-fn-bound-b158` (#111) and
#     `if-generic` (A16 corpus revision), and the latter is a fixture repair,
#     not a compiler task. NOTHING WAS WEAKENED to reach 3681.
#
# ── MISS 1 — `SliceIndex` (expr code 24) WAS NAMED AND NOT ADDED ────────────
# The landing's own comment names the pair it mirrors as SliceLit/SLICE_INDEX
# and then adds SlicePtr as the second member. One `case` label closes it.
#   fn f() -> &i64 { let a: [i64;2] = [1i64,2i64]; let s: &[i64] = &a;
#                    return &s[0u64]; }                      // was rc 0
# ── MISS 2 — THE RANGE SPELLING OVER A LOCAL ────────────────────────────────
#   fn f(x: i64) -> &[i64] { let a: [i64;3] = [x,x,x]; return &a[0..2]; }
#                                                            // was rc 0
# RUNTIME WITNESS FOR BOTH, and it is not "admits" — it DANGLES. With a
# frame-stomping intervening call and the constant varied to defeat a
# lucky-stable read, the exit code IS the clobber constant: 9 -> 9, 40 -> 40,
# 71 -> 71, where 1 is correct, for both spellings. After the fix all six
# refuse.
# ⚠ MISS 2 TOOK FOUR MEASURED ATTEMPTS AND EVERY REJECTED ONE IS RECORDED AT
# THE SITE, because each was refuted by the STDLIB BUILD — the only oracle that
# sees it, since `ctest` links PREBUILT archives:
#   1. "any borrow-forming arg ties"     -> reds writ/parser.parse,
#      writ/wbs.wbs_read, wql/join_sel.decide_join_step
#   2. "…and the result is ref-kind"     -> still reds deem/tpl.eval_sexpr
#      (`intern(scratch,&u2)` borrows SCRATCH, not the local String)
#   3. Rust's ONE-INPUT ELISION rule     -> reds 7 corpus fixtures, headed by
#      pass/bc_esc_summary_seed_field_admit, whose SUBJECT is that
#      `stored_str(c: &Cfg) -> str` hands back the LITERAL's `str` and whose
#      mask reads `result<-0  EXACT`
#   4. LANDED: one-input elision, but only where the summary ADMITS IT IS A
#      GUESS (`over_approx`). An exact summary measures the BODY; elision is a
#      rule about a SIGNATURE; the body wins.
# AND THE LINE THAT ACTUALLY HELD MISS 2 OPEN was not a filter at all but an
# EARLY EXIT — `if (!bc_result && fs->over_approx) return {};` — reached before
# the arg loop ran. Proved with a trace, not inferred: the arm was entered
# (`elided_to=0 fs=1 retref=1`) and the loop body printed nothing. That is the
# census-a-checker's-own-early-exits lesson, in the permissive direction.
#   src/compiler/borrow_check.cpp  prov_of: case SliceIndex; the Call arm's
#                                  `elided_to`; value_local_root's slice peels
#   tests/logos/fail/bc_slice_index_return_local_fail.logos (+ .expected)
#   tests/logos/fail/bc_slice_range_return_local_fail.logos (+ .expected)
#   tests/logos/pass/bc_slice_borrow_param_admit.logos      (+ .expected)
# CONTROL REVERTS, stated, one property each, REBUILT between:
#   `case SliceIndex` removed          -> MISS 1 probe rc 0, MISS 2 probe rc 1
#   `elided_to` forced to -1           -> MISS 1 probe rc 1, MISS 2 probe rc 0
#   both restored, rebuilt             -> rc 1 / rc 1, param twins rc 0
#
# ── THE `.expected` THAT MATCHED ANYTHING ──────────────────────────────────
# fail/bc_slice_return_temp_array_fail.expected was `cannot return reference
# to` — a prefix shared by ALL THREE messages that site can print, written weak
# to accommodate one the round knew was wrong (`local variable '?'`). The
# message is now RIGHT: `value_local_root` peels the slice family (the same
# transparency `prov_of` states one function over), so the walk reaches the
# ArrLit and the report says TEMPORARY VALUE, as its `&0i64` sibling does. Full
# message pinned, as its sibling does.
# ⚠ ONE IMPRECISION LEFT, STATED RATHER THAN PINNED AWAY: MISS 1's fixture also
# reports "temporary value" though its referent is the named local `a`, because
# `er.kind() == AddrOfTemp` sets `is_temp` at the report site before any walk
# runs. PRE-EXISTING, shared with every `&<place>` return, and re-messaging it
# would move `.expected` files this round did not measure. Full message pinned
# as it stands; the fixture header says so.
#
# ── MISS 5 — THE ORACLE THAT WAS NOT RUN. IT IS NOW ────────────────────────
# The landing's stdlib argument ("AFTER the repairs the red list is EMPTY")
# rests on a measurement `ctest` cannot make: it links PREBUILT archives, so a
# stdlib that no longer compiles is invisible to it. The oracle is
# `cmake --build build`, which recompiles every stdlib archive with the freshly
# built logosc. TAKEN, at the final tree: BUILD_RC 0, all four archives
# relinked. It is also what refuted MISS 2's first three attempts, none of
# which `ctest` would have caught.
#
#   PREDICTED  ctest -N  7589 -> 7594  (+5: 3 pass + 2 fail; the imported
#              re-home is net-zero)
#   MEASURED   ctest -N  7594 / 3911 / 46          exact
# Pins re-derived BY DIRECT FILE LISTING: tests/logos/pass/*.logos 2363 -> 2366,
# tests/logos/fail/*.logos 812 -> 814, tests/logos/*.sh 66 -> 66. The
# direct-door gate's corpus/nonglob moved with them (2363 -> 2366,
# 2172 -> 2175); glob unmoved at 191, doors unmoved at 36 = 10 + 26.
# The mlir_gen report census moved in the ADDING direction, 15 -> 16
# (mlir_gen_expr.cpp), and says what it reports: the promotion pair's
# fail-closed.
#
# ⚠ AND THE MESSAGE REPAIR ITSELF DRIFTED TWO OTHER FIXTURES BEFORE IT WAS
# NARROW ENOUGH, which is the prefix-`.expected` lesson arriving a second time
# in the same round. `is_temporary_value_expr` answers YES for a Call /
# MethodCall / ClosureBox and for a StructLit, so the first cut re-messaged
# fail/bc_d1r3_f4_closure_local and fail/bc_d1r4_n3_closure_struct_field_held
# from "local variable" to "temporary value". BOTH STILL REFUSED — only the
# STRING moved — and both of those `.expected` files are prefixes too, so the
# drift was visible only because `-L fail` was run and read. The terminal is
# now required to be an ARRAY or SCALAR literal.
#
# ── FULL EVIDENCE, MEASURED ON THE FINAL TREE ──────────────────────────────
#   cmake --build build -j$(nproc)          rc 0  (the stdlib oracle; MISS 5)
#   ctest -j$(nproc) -L fail                1472/1472
#   ctest -j$(nproc) -L pass -LE imported   2543/2543
#   ctest -j$(nproc) -L imported            3681/3683  == the pinned count
#   ctest -j$(nproc) -R '^logos_00_'          21/21   (all lints)
#   ctest -j$(nproc) -R '^logos_09_'        2423/2423 (the three census gates)
#   scripts/abi-check.sh   VERDICT: ABI-PRESERVING — additive only; closure OK
#   ctest -N               7594 / 3911 / 46, as predicted
# NOT COMMITTED.
#
# ── THE DIFF BUDGET, DECLARED BEFORE AND CHECKED AFTER ─────────────────────
#   DECLARED  files=18 add=175 del=0 names=4 branch=32
#   MEASURED  files=23 add=313 del=56 names=26 branch=56
# OVER on every axis; 1.3x / 1.8x / — / — / 1.8x. NOT explained away:
#   • `add` 1.8x. The declaration was made BEFORE the emitter was read, and it
#     is the emitter that priced the round: `gen_promoted_const` is 80 logic
#     lines because a constant must be MATERIALISED (DenseElementsAttr, APInt/
#     APFloat, the empty-array case), not merely permitted. A promotion that
#     only relaxed the checker would have been the 30 lines predicted and would
#     have shipped an admitted dangle.
#   • `del=0` was an undeclarable declaration and is scored as such. The 56
#     deletions are §B6's source type moving from `std::string` to `RefSrc`
#     (36 in borrow_check) plus the re-homed fixture (12).
#   • `names=26` is 25 fixture `fn`s in four new `.logos` files plus ONE real
#     new type (`struct RefSrc`); the tool says its name count is a regex and
#     this is what that costs.
# THE HONEST SMELL, stated: MISS 2 took FOUR attempts, and attempts 1-3 were
# refuted only by the STDLIB BUILD. Every rejected rule is recorded at the site
# rather than in this ledger, so the next reader pays once.
# 2026-08-25 (§8g — THE rustc BORROW-CHECK / NLL / LIFETIME IMPORT, batch B167).
# 983 upstream compile-fail tests — the ui directories borrowck, nll, moves,
# lifetimes, regions, dropck and drop — at rust-lang/rust
# da5114692c9ebe46b869488c5f34f92eb10b98c1, rust 1.100.0, landed on THREE
# shelves. THE SHELF IS THE FINDING:
#   PIN        412 fail fixtures under tests/imported/fail — borrowck 219,
#              nll +76, moves 44, lifetimes 27, regions +38, drop 6, dropck 2
#   ADMIT      463 rows in tests/logos/bc_admits.ledger, programs under
#              tests/imported/admit/ — programs rustc REJECTS and logosc
#              COMPILES, i.e. borrow-check holes, each with its root
#   named      167 UNPORTABLE + 39 NOISE + 26 not-confirmed + 3 A16 + 4 hangs,
#              all in tests/imported/notes/B167-borrowck-import.md
# ⚠ THE ADMIT SHELF IS A LEDGER, NOT A SKIP LIST. logos_00_bc_admits_ledger
# (tier_commit, the EVERYDAY tier, even though the imported fixtures are
# scheduled separately) reds when a listed program STOPS being admitted — a
# class fix reds it BECAUSE IT IMPROVED and must DELETE the row — when a row's
# source is gone, and when the row count drifts from the `# TOTAL` line. Five
# control reverts, each with its rc: hole closes rc 1 · source removed rc 1 ·
# row added without editing TOTAL rc 1 · TOTAL line removed rc 4 (GATE BROKEN) ·
# reader replaced by a compiler that always exits 0 rc 4 (GATE BROKEN). Green
# checkpoint restored between each.
# ⚠ A PIN MUST REFUSE FOR THE UPSTREAM REASON, and the re-check moved 26 rows
# off the pin shelf. Each landed program's diagnostic was matched against the
# FAMILY its upstream error code belongs to; the largest demoted group is the
# NINE E0596 (`&`-vs-`&mut`) tests whose Logos diagnostic is METHOD RESOLUTION
# (`'T' has no method 'm'`), because a `&mut self` method is not resolvable at
# all through a `&T` binding and the borrow rule is never reached.
# ⚠ DEDUPE against the 138 hand-written refusals already in the imported fail
# dirs closures, move, nll and regions: 0 identical basenames, 1 identical TOKEN
# SKELETON (regions/regions-bounds.rs — already imported; the B167 copy was
# DELETED, which is why the pin count is 412 and not 413), 20 near-duplicates at
# trigram Jaccard >= 0.70, all read and all distinct upstream tests.
# ⚠ R7 IS REFUTED AND THE CONTAMINATION IS CLEANED. Blocks 2 and 3 were briefed
# with a root "move tracking is gated on `impl Drop`"; the flip is divergence
# A16 (structural auto-Copy) — deleting `impl Drop` also makes the struct Copy.
# 3 rows carry the R7 class tag and are recorded as EXPECTED TO ADMIT, not as
# holes. MEASURED over the whole batch rather than argued: of the 75 landed move
# pins that declare an `impl Drop`, 68 FLIP to admitted when exactly that block
# is deleted, 7 hold. The brief's "8 in nllmoves, 1 in lifereg" is not what the
# slice reports say and the discrepancy is written down rather than reconciled.
# tests/logos/*.sh 66 -> 67 (bc_admits_ledger_gate.sh — one NEW gate script; the
# mlir_gen_bug ledger idiom is REUSED, not copied: same both-directions hold,
# same in-run canary, and a `# TOTAL` line because an admit row has no count to
# hold instead).
# DIRECT-DOOR pins re-derived BY DIRECT LISTING and UNMOVED (2369 / 191 / 2178,
# doors 36 = 10 + 26): this batch adds 875 `.logos` files and that gate's
# population is `tests/logos/pass` only, so none of them enters it.
# CENSUS PREDICTED BEFORE EACH RECONFIGURE AND MEASURED AFTER, per block:
#   block 1 borrowck  7600 -> 7820 (+219 pins +1 gate)   MEASURED 7820  exact
#   block 2 nll+moves 7820 -> 7940 (+120 pins)           MEASURED 7940  exact
#   block 3 life/reg  7940 -> 8013 (+73 pins)            MEASURED 8013  exact
# 2026-08-25 (the CLOSURE BOUNDARY deposits a loan — §8g). PREDICTED BEFORE THE
# RECONFIGURE, per cell, and MEASURED after each: 8014 -> 8020 (R1: +1 pass,
# +1 fail, +4 imported programs relanded as fail fixtures) -> 8022 (R3: +1/+1)
# -> 8025 (R2: +1/+1 and +1 relanded) -> 8031 (R4: +1/+1 and +4 relanded)
# -> 8034 (+3 relanded). MEASURED 8034 exact at every step.
# -LE imported 3919 -> 3927 (+8 = the 4 native pass + 4 native fail fixtures;
# the 12 relanded rustc-import programs carry the `imported` label and are
# excluded by construction). tier_commit 47 UNMOVED — this round registers no
# gate, and the two ledgers it moves (bc_admits.ledger 463 -> 451 rows,
# direct_door_census 2369/191/2178 -> 2373/191/2182) are existing tests.
# ⚠ THE BLOCK ABOVE DESCRIBES WORK THAT IS NOT IN THIS TREE. Its round ended
# with the change in `git stash` (its own closing line says so), but the pin
# went in at 8034 / 3927. MEASURED at HEAD d14894f4 with NOTHING of this round
# applied: ALL 8014, -LE imported 3919 — so `logos_00_census_pin` was ALREADY
# RED before this round touched anything, by -20 / -8. Controlled in both
# directions: fixtures moved out + reconfigure -> 8014/3919, moved back in +
# reconfigure -> 8024/3929. The numbers below are THIS tree's, which means
# re-pinning here also absorbs that pre-existing -20/-8 — said out loud because
# a gate that goes green for a reason other than the one the round is claiming
# is exactly what this file exists to stop.
#
# 2026-08-25 (D1 + D2 — A LOAN OUTLIVES THE LIVENESS OF ITS HOLDER, two roots).
# PREDICTED BEFORE THE RECONFIGURE and MEASURED after: ALL 8014 -> 8024 (+6
# pass, +4 fail), -LE imported 3919 -> 3929 (+10 = all ten are native), one
# reconfigure at handover rather than one per cell (the fixtures were verified
# by direct `run_test.sh` between cells and staged outside the corpus, so no
# intermediate sweep saw a half-registered fixture). Both predictions exact.
# tier_commit 47 UNMOVED — this round registers no gate. The DIRECT-DOOR pins
# were re-derived BY DIRECT LISTING in direct_door_census_gate.sh: corpus
# 2369 -> 2375, glob 191 UNMOVED, nonglob 2178 -> 2184, doors 36 = 10 + 26
# UNMOVED. bc_admits.ledger UNMOVED at 463 rows and its gate GREEN: both fixes
# only ever RELEASE a loan, so no listed program can stop being admitted, and
# no class-C row closes through them.
# 2026-08-25 (D6 + D3 — A `&mut` FIELD CAPTURE REGISTERED A SHARED LOAN, and
# NLL RELEASE WAS FRAME-LOCAL). PREDICTED BEFORE THE RECONFIGURE and MEASURED
# after: ALL 8024 -> 8036 (+5 pass, +6 fail, +1 imported fail), -LE imported
# 3929 -> 3940 (+11 = the twelfth is the imported fixture). tier_commit 47
# UNMOVED — this round registers no gate. The +1 imported fail is
# `borrowck-loan-rcvr`, MOVED from tests/imported/admit: D6 closed its hole, so
# its bc_admits.ledger row was DELETED and the ledger went 463 -> 462 rows with
# its gate GREEN. The DIRECT-DOOR pins were re-derived BY DIRECT LISTING in
# direct_door_census_gate.sh: corpus 2375 -> 2380, glob 191 UNMOVED, nonglob
# 2184 -> 2189, doors 36 = 10 + 26 UNMOVED (no new fixture declares a container
# family or a `direct` output form).
#
# ⚠ ONE ROW CLOSED, NOT TWO. `borrowck-closures-unique-imm` (bck.C) also stopped
# being admitted mid-round — with the WRONG REASON: the closure capture site
# passed `root_type = nullptr` to take_field_borrow, so the mut-binding check
# refused `|| { this.x = … }` for `let this: &mut Foo`, which is legal. That was
# a false refusal D6 exposed, it is fixed in the same change (the capture's root
# TYPE is now passed), the row STAYS, and the fix is pinned by
# pass/bc_d6_mut_field_capture_through_mutref_admit.
# 2026-08-26 — +1 EVERYWHERE, PREDICTED BEFORE IT WAS MEASURED: one test added,
# `logos_00_population_pin_lint`, a tier_commit lint with no fixtures of its own.
# 8546 -> 8547 / 4443 -> 4444 / 502 -> 503. It is the reader that connects THIS
# pin to the OTHER statement of the same fact: the pass-corpus literals in
# direct_door_census_gate.sh and plan_ground_census_gate.sh, which are tier_full
# and were therefore stale for 23 consecutive commits while FACT 5 below was
# re-derived at each of them.
# 2026-08-26 — 8547 -> 8551 / 4444 -> 4445 / 503 UNMOVED, and the arithmetic is
# not +4 everywhere. The D1 by-value-hop round added 3 pass + 1 fail fixture
# under tests/logos (+4 to ALL and to NOIMPORTED) and MOVED three programs off
# the borrow-check admit shelf onto tests/imported/fail/nll (-3 non-imported
# `logos_00_bc_admit_*` tests, +3 tests carrying the `imported` label). So ALL
# is +4 and NOIMPORTED is +4-3 = +1. TIER_COMMIT goes 503 -> 500 because the
# `logos_00_bc_admit_*` per-program tests ARE in that tier: 455 - 3 = 452 admit
# tests plus 48 other tier_commit gates (47 before 2a3bc0594 added
# logos_00_population_pin_lint) = 500. VERIFIED BY DIRECT LISTING, not by
# arithmetic on the previous line: `ctest -N -R '^logos_00_bc_admit_'` counts
# 452, which is also the ledger's `# TOTAL`.
# 2026-08-26 — 8551 -> 8555 / 4445 -> 4448 / 500 -> 499. The class-C / C-beta
# round added 3 pass + 1 fail fixture under tests/logos (+4 to both ALL and
# NOIMPORTED) and moved ONE program off the borrow-check admit shelf onto
# tests/imported/fail/borrowck (-1 non-imported `logos_00_bc_admit_*`, +1 test
# carrying the `imported` label). ALL +4-1+1 = +4; NOIMPORTED +4-1 = +3;
# TIERCOMMIT -1, since the admit tests are in that tier. VERIFIED BY DIRECT
# LISTING: `ctest -N -R '^logos_00_bc_admit_'` counts 451, which is also the
# ledger's `# TOTAL`.
# 2026-08-27 (class-B arc, THE ONE RECORD SITE). One test added:
# `lint_record_borrow_monopoly`, labelled `lint;tier_full`, which holds that a
# borrow is deposited only through `BorrowChecker::record_borrow`. It carries
# no `imported` label and is not in `tier_commit`, so ALL +1, NOIMPORTED +1,
# TIERCOMMIT +0 — PREDICTED BEFORE THE RECONFIGURE and reported by this gate as
# 8556 / 4449 / 499, which is the prediction read back.
# 2026-08-27 (class-B arc, step B — the through-reference exemption rule).
# FOUR programs moved off the borrow-check admit shelf onto
# tests/imported/fail/borrowck (-4 non-imported `logos_00_bc_admit_*`, all four
# in tier_commit; +4 tests carrying the `imported` label), and THREE one-token
# fixture pairs landed in tests/logos/{pass,fail} (+6, non-imported, not
# tier_commit). ALL -4+4+6 = +6; NOIMPORTED -4+6 = +2; TIERCOMMIT -4.
# PREDICTED 8562 / 4451 / 495 BEFORE THE RECONFIGURE and measured at exactly
# that; `ctest -N -R '^logos_00_bc_admit_'` counts 447, which is also the
# ledger's `# TOTAL`.
# 2026-08-27 (class-B arc, step C — a written `ref` binding raises a loan).
# NINE programs moved off the borrow-check admit shelf onto tests/imported/fail
# (-9 non-imported `logos_00_bc_admit_*`, all nine in tier_commit; +9 tests
# carrying the `imported` label), and SIX core fixtures landed in
# tests/logos/{pass,fail} — four admits and two refusals (+6, non-imported,
# not tier_commit). ALL -9+9+6 = +6; NOIMPORTED -9+6 = -3; TIERCOMMIT -9.
# PREDICTED 8568 / 4448 / 486 and measured at exactly that; `ctest -N -R
# '^logos_00_bc_admit_'` counts 438, which is also the ledger's `# TOTAL`.
# 2026-08-27 (class-B arc, step D — dropck liveness in the loan channel).
# EIGHT programs moved off the borrow-check admit shelf onto tests/imported/fail
# (-8 non-imported `logos_00_bc_admit_*`, all eight in tier_commit; +8 tests
# carrying the `imported` label), and FOUR core fixtures landed in
# tests/logos/{pass,fail} — two admits and two refusals (+4, non-imported, not
# tier_commit). ALL -8+8+4 = +4; NOIMPORTED -8+4 = -4; TIERCOMMIT -8.
# PREDICTED 8572 / 4444 / 478 and measured at exactly that; `ctest -N -R
# '^logos_00_bc_admit_'` counts 430, which is also the ledger's `# TOTAL`.
# 2026-08-27 (class-B arc, step E — the write path inherits the shared-`&`
# question). FOUR programs moved off the borrow-check admit shelf onto
# tests/imported/fail (-4 non-imported `logos_00_bc_admit_*`, all four in
# tier_commit; +4 tests carrying the `imported` label), and TWO core fixtures
# landed in tests/logos/{pass,fail} — one admit and one refusal (+2,
# non-imported, not tier_commit). ALL -4+4+2 = +2; NOIMPORTED -4+2 = -2;
# TIERCOMMIT -4. PREDICTED 8574 / 4442 / 474 and measured at exactly that;
# `ctest -N -R '^logos_00_bc_admit_'` counts 426, the ledger's `# TOTAL`.
# 2026-08-27 (class-B arc, step F — same-frame reverse drop order). THREE
# programs moved off the borrow-check admit shelf onto tests/imported/fail (-3
# non-imported `logos_00_bc_admit_*`, all three in tier_commit; +3 tests
# carrying the `imported` label), and TWO core fixtures landed in
# tests/logos/{pass,fail} — one admit and one refusal (+2, non-imported, not
# tier_commit). ALL -3+3+2 = +2; NOIMPORTED -3+2 = -1; TIERCOMMIT -3.
# PREDICTED 8576 / 4441 / 471 and measured at exactly that; `ctest -N -R
# '^logos_00_bc_admit_'` counts 423, the ledger's `# TOTAL`.
# 2026-08-27 (E0507 asked at the DEREF, where `consuming` is already computed).
# ELEVEN programs moved off the borrow-check admit shelf onto
# tests/imported/fail (-11 non-imported `logos_00_bc_admit_*`, all eleven in
# tier_commit; +11 tests carrying the `imported` label), and FOUR core fixtures
# landed in tests/logos/{pass,fail} — one admit carrying every exemption and
# three refusals, one per position/spelling the old rule could not see (+4,
# non-imported, not tier_commit). ALL -11+11+4 = +4; NOIMPORTED -11+4 = -7;
# TIERCOMMIT -11. PREDICTED 8580 / 4434 / 460 and measured at exactly that;
# `ctest -N -R '^logos_00_bc_admit_'` counts 412, the ledger's `# TOTAL`.
# ⚠ A TWELFTH MOVED AND CAME BACK. `nll/move-errors--d` was closed, counted and
# migrated, and the full-conformance run (L4 with `imp`) showed the refusal was
# an over-refusal — see the ledger note. It is back on the admit shelf and its
# core fail fixture was deleted; these are the numbers AFTER that reversal.
#
# 2026-08-27 — THE CLOSURE BODY WALK. `EClosureBoxView::body()` went from ZERO
# call sites in borrow_check.cpp to two, and 12 ledger rows closed and migrated
# to tests/imported/fail/. Every delta below was PREDICTED before the gate was
# read, and the gate agreeing is the reason to trust the count:
#   ALL          8580 → 8585   +5  the six new bc_capbody fixtures register as
#                                  5 ctest tests (3 pass + 2 fail).
#   NOIMPORTED   4434 → 4427   -7  = +5 new, -12 `logos_00_bc_admit_*` rows.
#                                  Those 412 registrations are NOT labelled
#                                  `imported` even though their programs live
#                                  under tests/imported/ — which is exactly why
#                                  this column moves DOWN while ALL moves up.
#   TIERCOMMIT    460 → 448   -12  the 12 retired rows; the new fixtures are
#                                  not tier_commit.
# Ledger `# TOTAL` 412 → 400, re-derived by direct listing, and
# `ls tests/imported/admit/*/*.logos | wc -l` independently counts 400.
# 2026-08-27 (the generic-autoref receiver tie — four fail fixtures and their
# four legal twins, tests/logos/{fail,pass}/bc_genrecv_*):
#   ALL          8585 → 8594   +9  4 pass + 4 fail + the constructed-legals
#                                  admit, one ctest test each.
#   NOIMPORTED   4427 → 4436   +9  same nine; none is `imported`.
#   TIERCOMMIT    448 → 448     0  the new fixtures are not tier_commit.
# PREDICTED +8/+8/0 for the four pairs and read as that, then +1/+1/0 for
# pass/bc_genrecv_constructed_legals_admit and read as that.
# No ledger row closed: this fix's finding column over the whole corpus was
# ZERO and all four refusals had to be CONSTRUCTED, so `# TOTAL` stays 400,
# re-derived by direct listing (`ls tests/imported/admit/*/*.logos | wc -l`).
# 2026-08-28 (the MATCH-GUARD SCRUTINEE BORROW, E0510 — seven ledger rows
# closed, six legal twins and two native refusals landed):
#   ALL          8594 → 8602   +8  +6 pass +2 fail native, +7 imported fail
#                                  fixtures, −7 bc_admit row tests (the seven
#                                  rows the fix closed).
#   NOIMPORTED   4436 → 4437   +1  the same +8 native less the −7 row tests;
#                                  the seven new fail fixtures ARE `imported`.
#   TIERCOMMIT    448 → 441    −7  a closed row's per-row test leaves
#                                  tier_commit with the row.
# PREDICTED +8/+1/−7 from the row count before the pin was read, and read as
# that. `# TOTAL` 400 → 393, re-derived by direct listing
# (`ls tests/imported/admit/*/*.logos | wc -l`).
# 2026-08-28 (the RVALUE-MATCH PATTERN LOAN — four ledger rows closed, two
# native pairs landed):
#   ALL          8602 → 8606   +4  +2 pass +2 fail native, +4 imported fail
#                                  fixtures, −4 bc_admit row tests (the four
#                                  rows the fix closed).
#   NOIMPORTED   4437 → 4437    0  the +4 native less the −4 row tests; the
#                                  four new fail fixtures ARE `imported`.
#   TIERCOMMIT    441 → 437    −4  a closed row's per-row test leaves
#                                  tier_commit with the row.
# PREDICTED +4/0/−4 from the row count before the pin was read, and read as
# that. `# TOTAL` 393 → 389, re-derived by direct listing
# (`ls tests/imported/admit/*/*.logos | wc -l`).
# 2026-08-28 (`recvmutbind` DECLINED — one new native pass fixture, no row
# delta. The mechanism priced CEILING 1 / COST 0 on the whole acceptance
# corpus and was refuted by a HAND-WRITTEN counter-example, which is landed as
# tests/logos/pass/bc_recvmutbind_pattern_mut_binding.logos so the decline is
# re-runnable rather than a sentence:
#   ALL          8606 → 8607   +1  one pass fixture
#   NOIMPORTED   4437 → 4438   +1  it is native, so it is not `imported`
#   TIERCOMMIT    437 →  437    0  a pass fixture declares no tier_commit label
# PREDICTED +1/+1/0 before the pin was read, and read as that.
# 2026-08-28 (`idxbaseloan` LANDED — the IndexRead arm now holds a SHARED,
# path-keyed loan on the index base across the index expression, closing ONE
# ledger row, `slice-index-bounds-check-invalidation--min` (E0510):
#   ALL          8607 → 8610   +3  +2 native pass +1 native fail; the moved
#                                  program is −1 admit row test +1 imported
#                                  fail fixture, net 0.
#   NOIMPORTED   4438 → 4440   +2  the +3 native less the −1 row test.
#   TIERCOMMIT    437 →  436   −1  a closed row's per-row test leaves with it.
# ⚠ PREDICTED +3/+3/−1 AND MEASURED +3/+2/−1. The gate earned its keep on the
# middle column: a `logos_00_bc_admit_*` row test carries no `imported` label,
# so it lives in the NOIMPORTED half and leaving subtracts from it. Recorded as
# measured, and the reasoning corrected rather than the number.
# `# TOTAL` 389 → 388, re-derived by direct listing
# (`ls tests/imported/admit/*/*.logos | wc -l`).
# 2026-08-28 (`opeqinitread` LANDED — lower_compound_assign asks the
# definite-assignment tracker about the place it READS, closing ONE ledger row,
# `borrowck-init-op-equal` (E0381):
#   ALL          8610 → 8612   +2  +1 native pass +1 native fail; the moved
#                                  program is −1 admit row test +1 imported
#                                  fail fixture, net 0.
#   NOIMPORTED   4440 → 4441   +1  the +2 native less the −1 row test.
#   TIERCOMMIT    436 →  435   −1  a closed row's per-row test leaves with it.
# PREDICTED +2/+1/−1 before the pin was read, using the correction the previous
# entry bought, and read as that. `# TOTAL` 388 → 387, re-derived by direct
# listing.
# 2026-08-28 (`recvresvbare` producer LANDED — the MethodCall arm deposits a
# B82 reservation for a bare-place receiver across argument evaluation, closing
# TWO ledger rows, `suggest-local-var-imm-and-mut` (E0502) and
# `two-phase-sneaky` (E0499):
#   ALL          8612 → 8614   +2  +1 native pass +1 native fail; the two moved
#                                  programs are −2 admit row tests +2 imported
#                                  fail fixtures, net 0.
#   NOIMPORTED   4441 → 4441    0  the +2 native cancels the −2 row tests.
#   TIERCOMMIT    435 →  433   −2  two closed rows' per-row tests leave.
# PREDICTED +2/0/−2 before the pin was read and measured as that.
# 2026-08-28 (`patbyvalsubmove` LANDED — a by-value pattern binding moves the
# SUB-PLACE it names, closing TWO ledger rows, `bindings-after-at-or-patterns-
# slice-patterns-box-patterns` and `issue-53807--c-iflet-noloop`, both E0382:
#   ALL          8614 → 8616   +2  +1 native pass +1 native fail; the two moved
#                                  programs are −2 admit row tests +2 imported
#                                  fail fixtures, net 0.
#   NOIMPORTED   4441 → 4441    0  the +2 native cancels the −2 row tests (an
#                                  admit row test carries no `imported` label).
#   TIERCOMMIT    433 →  431   −2  two closed rows' per-row tests leave.
# Same arithmetic as the `recvresvbare` entry directly above, same shape of
# change; measured as +2/0/−2.
# 2026-08-28 (the LOOP-EDGE `moved_fields` join LANDED — a field moved on one
# iteration is moved on entry to the next, closing FOUR ledger rows,
# `issue-41962--r25`, `--t25`, `move-in-pattern-mut-in-loop` and
# `issue-53807--move-in-loop`, all E0382:
#   ALL          8616 → 8618   +2  +1 native pass +1 native fail; the four moved
#                                  programs are −4 admit row tests +4 imported
#                                  fail fixtures, net 0.
#   NOIMPORTED   4441 → 4439   −2  the +2 native less the −4 row tests (an admit
#                                  row test carries no `imported` label).
#   TIERCOMMIT    431 →  427   −4  four closed rows' per-row tests leave.
# PREDICTED +2/−2/−4 before the pin was read, and read as that.
# 2026-08-28 (the LIFETIME-NAME SCOPE rule LANDED — a fn signature's parameter
# and return types are now read for undeclared lifetime names, and a name is in
# scope if it is the fn's own, the enclosing `impl<'a>`'s, `'static` or `'_`.
# FOUR ledger rows close: `no-lending-iterators`, `region-error-ice-109072`,
# `regions-name-undeclared`, `regions-undeclared`, all upstream E0261 except the
# first, whose divergence is stated in its own header:
#   ALL          8618 → 8622   +4  +1 native pass +3 native fail; the four moved
#                                  programs are −4 admit row tests +4 imported
#                                  fail fixtures, net 0.
#   NOIMPORTED   4439 → 4439    0  the +4 native exactly cancels the −4 row
#                                  tests (an admit row test carries no
#                                  `imported` label).
#   TIERCOMMIT    427 →  423   −4  four closed rows' per-row tests leave.
# PREDICTED +4/0/−4 before the pin was read, and read as that.
# 2026-08-28 (the AddrOf CAPTURE-MUTABILITY read LANDED, with the TupleIndex
# capture path beside it. `EAddrOf` carries no `is_mut` field, so a closure
# body's `set(&mut x)` recorded x as a SHARED capture — a wrong ANSWER first
# (the capture went into the env BY VALUE and the write was lost) and three
# ledger rows second: `borrow-immutable-upvar-mutation` for the UPSTREAM reason
# E0596, `issue-53040` and `regions-return-ref-to-upvar-issue-17403` with the
# right verdict through a different channel:
#   ALL          8630 → 8637   +7  +5 native pass +2 native fail; the three
#                                  moved programs are −3 admit row tests +3
#                                  imported fail fixtures, net 0.
#   NOIMPORTED   4443 → 4447   +4  the +7 native less the −3 row tests (an admit
#                                  row test carries no `imported` label).
#   TIERCOMMIT    419 →  416   −3  three closed rows' per-row tests leave.
# PREDICTED +7/+4/−3 before the pin was read, and read as that.
# 2026-08-29 (the AddrOfTemp `&mut self` RECEIVER RESERVATION LANDED. visit()'s
# AddrOfTemp arm CHECKED the receiver and, per B94, recorded nothing, so nothing
# held it while `visit_args` evaluated the sibling operands and `f.foo(f.bar())`
# compiled. The MethodCall arm now deposits a whole-root B82 reservation
# RECORD-ONLY — not through `take_borrow`, whose binding-mut question is what
# declined the identical rule at 5/11 and 4/9. THREE ledger rows close, all
# upstream E0499: `suggest-local-var-double-mut--d-double-mut-on-local-receiver`,
# `suggest-local-var-double-mut--two-mut-borrows-in-call-args`,
# `two-phase-multi-mut`:
#   ALL          8637 → 8639   +2  +1 native pass +1 native fail; the three
#                                  moved programs are −3 admit row tests +3
#                                  imported fail fixtures, net 0.
#   NOIMPORTED   4447 → 4446   −1  the +2 native less the −3 row tests (an admit
#                                  row test carries no `imported` label).
#   TIERCOMMIT    416 →  413   −3  three closed rows' per-row tests leave.
# PREDICTED +2/−1/−3 before the pin was read, and read as that.
#
# 2026-08-29 — `logos_00_probe_log_lint` registered. It checks that every `site:`
# in `src/compiler/PROBES.md` still names a symbol that exists: the probe record
# moved out of `.cpp` comments (where writing it costs a rebuild, because
# probe-batch builds BEFORE it prices) into a versioned file beside the sources,
# and a record whose link has rotted is worse than none, since it is read as
# current. One test, native, `tier_commit`:
#   ALL 8639 → 8640  ·  NOIMPORTED 4446 → 4447  ·  TIERCOMMIT 413 → 414
# PREDICTED +1/+1/+1 before the pin was read, and read as exactly that.
# 2026-08-29 (the METHOD-CALL RECEIVER's PARTIAL-MOVE CHECK landed. A receiver
# is a whole-value use of its place, and `moved_fields` was never asked about
# it: `consume` reads that map, `check_live` does not, and a receiver in
# place-base position reaches only `check_live`. TWO ledger rows close, both
# upstream E0382 — `borrowck-uninit-field-access` (by-value `self`) and
# `move-deref-coercion` (`val.inner` is a deref coercion, i.e. a `&self` call):
#   ALL          8640 → 8644   +4  +2 native pass +2 native fail; the two moved
#                                  programs are −2 admit row tests +2 imported
#                                  fail fixtures, net 0.
#   NOIMPORTED   4447 → 4449   +2  the +4 native less the −2 row tests (an admit
#                                  row test carries no `imported` label).
#   TIERCOMMIT    414 →  412   −2  two closed rows' per-row tests leave.
# PREDICTED +4/+2/−2 before the pin was read, and read as exactly that.
# 2026-08-29 (the COMPOUND-ASSIGN WRITABILITY CALL landed. `place op= e` asked
# `place_write_supported` — "can the address machinery lower this place" — and
# never `check_place_writable`, the question its plain place-assign sibling has
# always asked, so a write through a SHARED reference was refused spelled `=`
# and admitted spelled `+=`. TWO ledger rows close, both upstream E0594/E0596:
# `issue-85765` and `issue-93093`:
#   ALL          8644 → 8647   +3  +1 native pass +2 native fail; the two moved
#                                  programs are −2 admit row tests +2 imported
#                                  fail fixtures, net 0.
#   NOIMPORTED   4449 → 4450   +1  the +3 native less the −2 row tests (an admit
#                                  row test carries no `imported` label).
#   TIERCOMMIT    412 →  410   −2  two closed rows' per-row tests leave.
# PREDICTED +3/+1/−2 before the pin was read, and read as exactly that. The
# ctest total was predicted as +3 and re-counted after the reconfigure as
# 8644 → 8647 before any pin was touched.
# 2026-08-29 (the CALL-HOP DEPOSIT landed — `callidxcallonly`: a place reached
# through a reference-returning CALL broke the borrow walk, so `bp.root` stayed
# empty and no loan was recorded at all. TWELVE ledger rows close, all upstream
# E0505/E0506/E0596; three sema over-refusals the hop would otherwise have
# manufactured were repaired in the same change):
#   ALL          8647 → 8653   +6  +3 native pass +3 native fail; the twelve
#                                  moved programs are −12 admit row tests +12
#                                  imported fail fixtures, net 0.
#   NOIMPORTED   4450 → 4444   −6  the +6 native less the −12 row tests (an
#                                  admit row test carries no `imported` label).
#   TIERCOMMIT    410 →  398  −12  twelve closed rows' per-row tests leave.
# PREDICTED +6/−6/−12 before the pin was read, and read as exactly that.
# 2026-08-29 (tmcbdyn — an ERASED payload hides a borrow; ledger 340 -> 337).
#   ALL          8661 -> 8667   +6  three imported rows move admit -> fail (net
#                                   0: the admit row test leaves, the fail
#                                   fixture arrives) plus SIX native fixtures,
#                                   three fail/pass PAIRS one token apart.
#   NOIMPORTED   4443 -> 4446   +3  the +6 native less the -3 row tests (an
#                                   admit row test carries no `imported` label).
#   TIERCOMMIT    389 ->  386   -3  the three closed rows' per-row tests leave.
# PREDICTED +6/+3/-3 before the pin was read, and read as exactly that.
# 2026-08-29 (THREE ARMS — the root bits, the field-place receiver, the
# `TupleIndex` arm; ledger 337 -> 334).
#   ALL          8667 -> 8673   +6  three imported rows move admit -> fail (net
#                                   0: the admit row test leaves, the fail
#                                   fixture arrives) plus SIX native fixtures,
#                                   three fail/pass PAIRS one token apart.
#   NOIMPORTED   4446 -> 4449   +3  the +6 native less the -3 row tests (an
#                                   admit row test carries no `imported` label).
#   TIERCOMMIT    386 ->  383   -3  the three closed rows' per-row tests leave.
# PREDICTED +6/+3/-3 before the pin was read, and read as exactly that.
# 2026-08-29e — FIVE ARMS LANDED, EIGHT LEDGER ROWS CLOSED (334 -> 326).
#   ALL          8673 -> 8690  +17  25 new fixture tests (8 imported rows relanded
#                                   as fail fixtures + 7 native fail + 10 native
#                                   pass) less the 8 per-row admit tests that
#                                   leave with their rows.
#   NOIMPORTED   4449 -> 4458   +9  the 17 NATIVE new less the 8 admit row tests
#                                   (an admit row test carries no `imported`
#                                   label; the 8 relanded rows do).
#   TIERCOMMIT    383 ->  375   -8  the eight closed rows' per-row tests leave,
#                                   and nothing joins: every new fixture is
#                                   registered through the `corpus` path, which
#                                   is the tier canary's derived exemption.
# PREDICTED +17/+9/-8 before the pin was read, and read as exactly that. The
# TIERCOMMIT column going DOWN while tests are added is the shape to check: it
# is the only one of the three that can, and it does so exactly when a round
# succeeds.
# 2026-08-30 (slicearr — an array pattern's element binding had a NULL type and
# the container's place; ledger 326 -> 324).
#   ALL          8690 -> 8696   +6  two imported rows move admit -> fail (net 0:
#                                   the admit row test leaves, the fail fixture
#                                   arrives) plus SIX native fixtures — two
#                                   fail/pass PAIRS one token apart, and one
#                                   pass/pass pair pinning the two narrowings
#                                   (each half is the counter-example that
#                                   condemns one of the two declined spellings,
#                                   so neither has a fail partner).
#   NOIMPORTED   4458 -> 4462   +4  the +6 native less the -2 row tests (an
#                                   admit row test carries no `imported` label).
#   TIERCOMMIT    375 ->  373   -2  the two closed rows' per-row tests leave.
# PREDICTED +6/+4/-2 before the pin was read, and read as exactly that.
# 2026-08-30d (the `&mut`-affine partition re-mechanised + P9's missing struct
# field site; ledger 316 -> 310).
#   ALL          8705 -> 8712  +7  SIX imported rows move admit -> fail (net 0
#                                  each: the admit row test leaves, the fail
#                                  fixture arrives) plus SEVEN native fixtures —
#                                  three fail/pass PAIRS one token apart, and
#                                  one extra pass fixture pinning the `'_`
#                                  exemption the strict spelling would refuse.
#   NOIMPORTED   4463 -> 4464  +1  the +7 native less the -6 admit row tests (an
#                                  admit row test carries no `imported` label).
#   TIERCOMMIT    365 ->  359  -6  the six closed rows' per-row tests leave, and
#                                  nothing joins: the new fixtures come in
#                                  through the `corpus` path.
# DERIVED +7/+1/-6 from the round's own file moves, and the gate measured
# exactly that.
# 2026-08-31f (three declaration-site lifetime rules landed; ledger 310 -> 306).
#   ALL          8712 -> 8720  +8  FOUR imported rows move admit -> fail (net 0
#                                  each: the admit row test leaves, the fail
#                                  fixture arrives) plus EIGHT native fixtures —
#                                  three fail/pass PAIRS one token apart, plus
#                                  two extra pass fixtures pinning exemptions
#                                  that have a price and no purchase: the `'_`
#                                  and elided payload lifetimes, and the enum
#                                  PREPASS carve-out without which five legal
#                                  programs are refused.
#   NOIMPORTED   4464 -> 4468  +4  the +8 native less the -4 admit row tests (an
#                                  admit row test carries no `imported` label).
#   TIERCOMMIT    359 ->  355  -4  the four closed rows' per-row tests leave, and
#                                  nothing joins: the new fixtures come in
#                                  through the `corpus` path.
# DERIVED +8/+4/-4 from the round's own file moves, and the gate measured
# exactly that.
# 2026-08-31h (two arms, NINE ledger rows, 306 -> 297). PREDICTED FROM THE FILE
# MOVES BEFORE THE GATE WAS READ, and the gate measured exactly that:
#   ALL          8720 -> 8727  +7  SEVEN new native fixtures (3 fail + 4 pass:
#                                  two refuse/admit pairs one token apart, the
#                                  legal-shapes set for the outlives narrowing,
#                                  and the fixture that pins the name-collision
#                                  HOLE). The NINE imported programs that moved
#                                  admit -> fail are net zero here: each loses an
#                                  admit-row test and gains an imported fail one.
#   NOIMPORTED   4468 -> 4466  -2  the +7 native less the -9 admit row tests (an
#                                  admit row test carries no `imported` label,
#                                  an imported fail test does).
#   TIERCOMMIT    355 ->  346  -9  the nine closed rows' per-row tests leave and
#                                  nothing joins: the new fixtures come in
#                                  through the `corpus` path.
# 2026-08-31l (ONE native pass fixture, the elision engine's COST SENSOR —
# bc_ltmintgen_two_minted_regions_one_typaram. PREDICTED +1 / +1 / +0 before the
# gate was read: a `tests/logos/pass` fixture joins ALL and NOIMPORTED and comes
# in through the `corpus` path, not `tier_commit`. The ledger is UNTOUCHED at
# 297 — nothing landed this round.)
#   ALL          8727 -> 8728  +1
#   NOIMPORTED   4466 -> 4467  +1
#   TIERCOMMIT    346 ->  346  +0
# 2026-08-31m (ONE native pass fixture, the REGION SLOT's cost sensor —
# bc_ltregslot_dyn_field_coerced_arg, the legal twin of the one `.expected` loss
# `ltregslot` produces. PREDICTED +1 / +1 / +0 before the gate was read: a
# `tests/logos/pass` fixture joins ALL and NOIMPORTED and arrives through the
# `corpus` path, not `tier_commit`. The ledger is UNTOUCHED at 297 — nothing
# landed this round.)
#   ALL          8728 -> 8729  +1
#   NOIMPORTED   4467 -> 4468  +1
#   TIERCOMMIT    346 ->  346  +0
# 2026-08-31n (THE ELISION ENGINE AND THE REGION SLOT LANDED — ledger 297 -> 276.
# FOUR new native pass fixtures and ONE new native fail fixture; ONE pass fixture
# MOVED to fail (bc_ltunmentbind_renamed_binder_hole, as its own header
# demanded); TWENTY-ONE imported ports moved admit -> fail. PREDICTED +5 / -16 /
# -21 before the gate was read, and the arithmetic is the prediction:
#   ALL         +5, the five NEW native fixtures. An admit -> fail MOVE is 1:1
#               and adds nothing.
#   NOIMPORTED  the 21 admit ports are registered NATIVELY (the `bc_admit` tier)
#               and their fail homes carry the `imported` label, so they LEAVE
#               this count: -21 + 5 = -16.
#   TIERCOMMIT  -21: `logos_00_bc_admit_*` is the tier_commit-labelled ledger,
#               and 21 of its rows are closed.)
# ⚠ AND ONE MORE, FOUND BY L1 AFTER THE FIRST RE-DERIVATION: the ADMIT half of
# tests/logos/fail/variance_arg_mut_inv.logos, whose ported program Rust accepts (the
# region at the invariant position is the CALLEE's own binder). +1 / +1 / +0.
#   ALL          8729 -> 8735   +6
#   NOIMPORTED   4468 -> 4453  -15
#   TIERCOMMIT    346 ->  325  -21
# 2026-08-31p — TWO MECHANISMS, NINE LEDGER ROWS (`capmovewalk`: a `move`
# closure's body is now walked, 2 rows; the by-value parameter gate at
# take_borrow_whole_, 7 rows). SIX new native fixtures — 4 pass, 2 fail — and
# nine `logos_00_bc_admit_*` rows deleted, their programs relanded as imported
# fail fixtures in their own directories.
#   ALL          +6 (the six native fixtures) and +0 for the nine, which are
#                registered either way — as an admit row or as a fail port.
#   NOIMPORTED   +6 - 9 = -3: the nine admit rows are registered NATIVELY
#                (`logos_00_bc_admit_*`), and their fail homes carry the
#                `imported` label, so they LEAVE this count.
#   TIERCOMMIT   -9: `logos_00_bc_admit_*` is the tier_commit-labelled ledger.
#   ALL          8735 -> 8741   +6
#   NOIMPORTED   4453 -> 4450   -3
#   TIERCOMMIT    325 ->  316   -9
# 2026-08-31p, M4 STAGE — the reborrow exemption re-keyed on the DEREFERENCED
# reference (permissive, 0 rows on its own) and then the by-value parameter gate
# at the field / AddrOfTemp sites: 3 more ledger rows, and TWO new native
# fixtures (1 pass, 1 fail).
#   ALL          +2 (the two native fixtures); the three moved rows are
#                registered either way — as an admit row or as a fail port.
#   NOIMPORTED   +2 - 3 = -1.
#   TIERCOMMIT   -3.
#   ALL          8741 -> 8743   +2
#   NOIMPORTED   4450 -> 4449   -1
#   TIERCOMMIT    316 ->  313   -3
# 2026-08-31r — TWO MECHANISMS. M1: the `for` iterable's loan, recorded under a
# statement-scoped synthetic holder (`__foreach_it_N`), 2 ledger rows. M2: one
# reader for the whole-value moved fact (`report_moved_value`), 0 rows — a
# diagnostic delegation that restores the move LINE on the borrow route. FOUR
# new native fixtures (2 pass, 2 fail) and two `logos_00_bc_admit_*` rows
# deleted, their programs relanded as imported fail fixtures in their own home.
#   ALL          +4 (the four native fixtures) and +0 for the two, which are
#                registered either way — as an admit row or as a fail port.
#   NOIMPORTED   +4 - 2 = +2: the two admit rows are registered NATIVELY
#                (`logos_00_bc_admit_*`), and their fail homes carry the
#                `imported` label, so they LEAVE this count.
#   TIERCOMMIT   -2: `logos_00_bc_admit_*` is the tier_commit-labelled ledger,
#                and none of the four new native fixtures is tier_commit.
#   ALL          8743 -> 8747   +4
#   NOIMPORTED   4449 -> 4451   +2
#   TIERCOMMIT    313 ->  311   -2
# 2026-08-31t — THREE MECHANISMS. M1: the whole-value SHARED closure capture
# records a shared LOAN on the root (moved root excepted), 4 ledger rows. M2:
# `Code::Assign`'s shared-borrow reader and `field_borrow_conflicts`' first arm
# both reported the same E0506, 22 duplicate lines deleted, 0 rows. M3: that
# capture loan is dropped SILENTLY when it conflicts at the record
# (`RecordFlags::implicit`), removing M1's one added line, 0 rows. TWO new
# native fixtures (1 pass, 1 fail) and four `logos_00_bc_admit_*` rows deleted,
# their programs relanded as imported fail fixtures in their own root's home.
#   ALL          +2 (the two native fixtures); the four moved rows are
#                registered either way — as an admit row or as a fail port.
#   NOIMPORTED   +2 - 4 = -2: the four admit rows are registered NATIVELY
#                (`logos_00_bc_admit_*`) and their fail homes carry the
#                `imported` label, so they LEAVE this count.
#   TIERCOMMIT   -4: `logos_00_bc_admit_*` is the tier_commit-labelled ledger,
#                and neither new native fixture is tier_commit.
#   ALL          8747 -> 8749   +2
#   NOIMPORTED   4451 -> 4449   -2
#   TIERCOMMIT    311 ->  307   -4
# 2026-08-31u — ONE MECHANISM WITH ROWS AND TWO WITHOUT. M1: a `&self` method
# receiver in ARGUMENT position mints its shared BorrowSite in `RegionInferer`,
# 2 ledger rows. M2/M3: `merge_arg_prov` peels field / tuple-index / addr-of-temp
# hops and also accepts a materialized `__rtmp_N` base, 0 rows and two
# dangling-reference holes closed. FIVE new native fixtures (2 pass, 3 fail) and
# two `logos_00_bc_admit_*` rows deleted, their programs relanded as imported
# fail fixtures in their own root's home (tests/imported/fail/borrowck/).
#   ALL          +5 (the five native fixtures); the two moved rows are
#                registered either way — as an admit row or as a fail port.
#   NOIMPORTED   +5 - 2 = +3: the two admit rows are registered NATIVELY
#                (`logos_00_bc_admit_*`) and their fail homes carry the
#                `imported` label, so they LEAVE this count.
#   TIERCOMMIT   -2: `logos_00_bc_admit_*` is the tier_commit-labelled ledger,
#                and none of the five new native fixtures is tier_commit.
#   ALL          8749 -> 8754   +5
#   NOIMPORTED   4449 -> 4452   +3
#   TIERCOMMIT    307 ->  305   -2
# 2026-09-02w: +2 native fixtures, the pinned twins of the E0716 method-receiver
#              hole — tests/logos/fail/bc_e716recvtemp_nodrop_fail.logos
#              tests/logos/pass/bc_e716recvtemp_legal_shapes.logos. NO ledger row
#              moved (the mechanism buys none), so ALL and NOIMPORTED move by
#              the same +2 and TIERCOMMIT does not move at all.
#   ALL          8754 -> 8756   +2
#   NOIMPORTED   4452 -> 4454   +2
#   TIERCOMMIT    305 ->  305    0
# 2026-09-02w (2): +1 fail fixture,
#              tests/logos/fail/bc_e716recvrefbase_dangle_fail.logos — the
#              BOUNDARY twin of the false refusal repaired in the same commit.
#              It is a FAIL fixture, so the direct_door corpus pin does not move.
#   ALL          8756 -> 8757   +1
#   NOIMPORTED   4454 -> 4455   +1
#   TIERCOMMIT    305 ->  305    0
# 2026-09-06a: +7 native fixtures for the defaulted-trait-method conformance
#              hole — 3 fail (bc_sigdefuniq_default_wrongparam_fail,
#              _wrongparam_var_fail, _selfparam_fail) and 4 pass
#              (bc_sigdefuniq_default_rightparam_pass, _selfparam_pass,
#              _notprovided_pass, bc_sigdefuniq_overload_sametypearity_pass).
#              All seven are NATIVE and none is tier_commit, so ALL and
#              NOIMPORTED move by the same +7 and TIERCOMMIT does not move.
#              The ledger buys no row: the mechanism is trait conformance.
#   ALL          8761 -> 8768   +7
#   NOIMPORTED   4459 -> 4466   +7
#   TIERCOMMIT    305 ->  305    0
# 2026-09-01: the `T: 'a` outlives-bound arm. SIX ledger rows closed, so six
#              `logos_00_bc_admit_*` tests (tier_commit, NOT labelled imported)
#              disappear and six `logos_06_diagnostics_fail_*` appear in their
#              place with the `imported` label; plus 5 NATIVE fixtures (3 fail:
#              bc_ltbndread_undeclared_lifetime_fail, bc_ltbndstat_named_
#              lifetime_arg_fail, bc_ltbndstat_struct_lit_arg_fail; 2 pass:
#              bc_ltbndread_declared_lifetime_pass, bc_ltbndstat_legal_shapes).
#              ⚠ THE THREE COLUMNS MOVE BY THREE DIFFERENT AMOUNTS, and that is
#              the whole reason they are three: ALL sees -6+6+5, NOIMPORTED sees
#              -6+5 because the arriving fail ports ARE imported and the leaving
#              admit tests were never labelled so, TIERCOMMIT sees -6 alone.
#   ALL          8768 -> 8773   +5
#   NOIMPORTED   4466 -> 4465   -1
#   TIERCOMMIT    305 ->  299   -6
# 2026-09-02 (six more ledger rows closed by the caller-env half of the `T: 'a`
#             bound check — the callee's bound at a bare-TypeVar type argument
#             is the CALLER's obligation. Six IMPORTED admit tests -> six
#             imported fail ports, plus THREE native fixtures (one pass, eight
#             legal caller-env shapes; two fail, one token from (4) and (8)).
#             ⚠ THE SAME THREE-DIFFERENT-AMOUNTS SHAPE, re-derived not adjusted:
#             ALL sees -6+6+3, NOIMPORTED sees -6+3 because the arriving fail
#             ports ARE imported and the leaving admit tests never were,
#             TIERCOMMIT sees -6 alone (the natives declare no tier_commit).
#   ALL          8773 -> 8776   +3
#   NOIMPORTED   4465 -> 4462   -3
#   TIERCOMMIT    299 ->  293   -6
# 2026-09-01 (ONE LEDGER ROW RETIRED, NOT CLOSED — no compiler change at all.
#             `suggest-…--c22b-outlives-bound-ignored` writes its `T: 'b` bound,
#             so it is legal Rust; the admit row asserted a defect that is not
#             there. The program MOVED from tests/imported/admit/lifetimes/ to
#             tests/imported/pass/lifetimes/ (+ a `.expected`), so one admit
#             test leaves and one imported pass test arrives.
#             ⚠ THE THREE COLUMNS AGAIN MOVE BY THREE DIFFERENT AMOUNTS, and
#             here two of them are not even the same sign of change: ALL sees
#             -1+1 = 0, NOIMPORTED sees -1 alone because the ARRIVING pass test
#             is labelled `imported` and the LEAVING admit test never was,
#             TIERCOMMIT sees -1 alone because the admit tests carry
#             `tier_commit` and the imported pass corpus does not.
#             PREDICTED before the re-configure, then measured three ways;
#             the new name verified with `ctest -N -R c22b` = 1.
#   ALL          8776 -> 8776    0
#   NOIMPORTED   4462 -> 4461   -1
#   TIERCOMMIT    293 ->  292   -1
# 2026-09-01g (NO LEDGER ROW MOVED — a GRAMMAR fix and its fixture pair.
#             `type_param` offered an all-lifetime bound-list alternative and
#             an all-trait one and no MIXED one, so `T: Tr + 'static` was a
#             syntax error in both the inline and the `where` spelling. Two
#             NATIVE fixtures arrive, one pass and one fail, one token apart
#             ('static vs an undeclared 'z, which is the abuse direction of the
#             new alternative).
#             ⚠ THE THREE COLUMNS MOVE BY TWO AMOUNTS, PREDICTED THEN MEASURED:
#             ALL sees +2 and NOIMPORTED sees +2 — the same +2, because BOTH
#             arrivals are native and so neither is filtered by `-LE imported`;
#             TIERCOMMIT sees 0, because a native pass/fail corpus fixture
#             declares no `tier_commit` label. That is the first entry in this
#             block where two columns agree, and they agree for a reason that
#             is checkable rather than a coincidence: nothing imported moved.
#   ALL          8776 -> 8778   +2
#   NOIMPORTED   4461 -> 4463   +2
#   TIERCOMMIT    292 ->  292    0
# 2026-09-01i (`enum_is_move` asks `enum_by_name` under the name mono composed,
#   so a generic enum instance is a move type). Three native fixtures added
#   (pass/bc_enumdefkey_legal_shapes, fail/bc_enumdefkey_gen_enum_move_borrowed_fail,
#   fail/bc_enumdefkey_option_move_borrowed_fail), one imported program moved
#   admit -> fail (borrowck/borrowck-issue-2657-1: +1 imported fail fixture,
#   -1 logos_00_bc_admit_* test, which is where TIERCOMMIT loses its one).
#   ALL          8778 -> 8781   +3
#   NOIMPORTED   4463 -> 4465   +2
#   TIERCOMMIT    292 ->  291   -1
# 2026-09-01k (`declare_pat_bindings` declares the RefBind/RefPat kinds, so a
#   `ref mut` binding is a tracked local). FOUR native fixtures added
#   (pass/bc_patdeclrefbmut_sequenced_reborrows_pass,
#   pass/bc_patdeclrefbmut_legal_shapes_pass,
#   fail/bc_patdeclrefbmut_two_live_mut_reborrows_fail,
#   fail/bc_patdeclrefbmut_scrutinee_used_in_arm_fail), one imported program
#   moved admit -> fail (nll/issue-27282-mutation-in-guard: +1 imported fail
#   fixture, -1 logos_00_bc_admit_* test, which is again where TIERCOMMIT loses
#   its one). ALL nets +4 because the imported +1 and the admit -1 cancel;
#   NOIMPORTED sees only the four native arrivals minus that admit test.
#   ALL          8781 -> 8785   +4
#   NOIMPORTED   4465 -> 4468   +3
#   TIERCOMMIT    291 ->  290   -1
# 2026-09-01n (the struct/impl METHOD ARGUMENT is a variance site; a field read
#   on a lifetime-only struct carries the receiver's region). TWO native fixtures
#   added (pass/bc_mcallvar_legal_twins, fail/bc_fieldassign_variance_elided_
#   holder_fail — the two shapes that left pass/bc_fieldassign_variance_legal_
#   shapes, whose header pinned them as a KNOWN HOLE), EIGHT imported programs
#   moved admit -> fail (lifetimes/: e0621-mut-ref-aliases-pointee-lifetime-
#   distinct, ex2a-push-one-existing-name-2, ex2a-push-one-existing-name-early-
#   bound, ex3-both-anon-regions-latebound-regions, ex3-both-anon-regions-both-
#   are-structs-{latebound,earlybound}-regions, ex2e-push-inference-variable-3,
#   ex3-both-anon-regions-both-are-structs-2). ALL nets +2 (imported +8 and
#   admit -8 cancel); NOIMPORTED +2 -8; TIERCOMMIT -8 (the eight admit tests).
#   ALL          8785 -> 8787   +2
#   NOIMPORTED   4468 -> 4462   -6
#   TIERCOMMIT    290 ->  282   -8
# 2026-09-02p (a body borrow through a PARAMETER reference carries the
#   parameter's region: `&*p`, `&p.f` / `&mut p.f`, a default-mode match binding,
#   an elided `let`). TWO native fixtures added (pass/bc_stfacts_legal_twins,
#   fail/bc_stfacts_field_via_param_static_fail), FIVE imported programs moved
#   admit -> fail (nll/: mir-check-cast-unsize, lub-match; regions/: regions-
#   addr-of-self, regions-addr-of-upvar-self--c-control-noclosure, --upvar-self).
#   ALL nets +2 (imported +5 and admit -5 cancel); NOIMPORTED +2 -5; TIERCOMMIT
#   -5 (the five admit tests). Predicted before the pin was read; it matched.
#   ALL          8787 -> 8789   +2
#   NOIMPORTED   4462 -> 4459   -3
#   TIERCOMMIT    282 ->  277   -5
# 2026-09-02r (six declaration sites reach the fn-signature E0106 rule and the
#   E0261/E0262 binder rule; two counts widened). TWENTY-TWO native fixtures
#   added — eleven fail/pass PAIRS one token apart (bc_dcl{fnptr,fnbnd,assoc,
#   implhdr,shadow,traitlt,ltpos,ltdistinct,retargs,alias,implbnd}_*) — and
#   THIRTEEN imported programs moved admit -> fail (lifetimes/ ×12, borrowck/
#   regions-bound-missing-bound-in-impl). ALL nets +22 (imported +13 and admit
#   -13 cancel); NOIMPORTED +22 -13; TIERCOMMIT -13 (the thirteen admit tests).
#   Predicted before the pin was read.
#   ALL          8789 -> 8811  +22
#   NOIMPORTED   4459 -> 4468   +9
#   TIERCOMMIT    277 ->  264  -13
# 2026-09-02s (the 'static-slot rule: an EMPTY region is not 'static, by
#   direction, with its facts). FOURTEEN native fixtures added — seven fail/pass
#   PAIRS one token apart (bc_st{slot,fnptr,callelide,promote,place,reborrow,
#   recv}_*) — and EIGHTEEN imported programs moved admit -> fail (nll/ ×17,
#   regions/regions-addr-of-upvar-self--d-static-local). ALL nets +14 (imported
#   +18 and admit -18 cancel); NOIMPORTED +14 -18; TIERCOMMIT -18 (the eighteen
#   admit tests). Predicted before the pin was read.
#   ALL          8811 -> 8825  +14
#   NOIMPORTED   4468 -> 4464   -4
#   TIERCOMMIT    264 ->  246  -18
# 2026-09-02y — the object-lifetime-bound block: 19 admit rows -> imported fail
#   (18 closed + 1 collision port), +1 admit variant (--bounded), +16 native
#   fail + +18 native pass bc_objlt_* twins. ALL +35 (+34 native, -19 admit,
#   +19 imported fail, +1 admit); NOIMPORTED +16 (+34 -19 +1); TIERCOMMIT -18
#   (the admit tests). Predicted before the pin was read.
#   ALL          8867 -> 8902  +35
#   NOIMPORTED   4492 -> 4508  +16
#   TIERCOMMIT    233 ->  215  -18
# 2026-09-03a — the WF-of-a-written-type block: 5 admit rows -> imported fail,
#   +8 native fail + +15 native pass bc_wf_* twins. ALL +23 (+23 native, -5
#   admit, +5 imported fail); NOIMPORTED +18 (+23 -5); TIERCOMMIT -5 (the admit
#   tests). Predicted before the pin was read.
#   ALL          8902 -> 8925  +23
#   NOIMPORTED   4508 -> 4526  +18
#   TIERCOMMIT    215 ->  210   -5
# 2026-09-02c — the §B6-store-through-a-bare-pointer block: 4 admit rows ->
#   imported fail, +5 native fail + +5 native pass bc_b6* twins. ALL +10 (+10
#   native, -4 admit, +4 imported fail); NOIMPORTED +6 (+10 -4); TIERCOMMIT -4
#   (the admit tests). Predicted before the pin was read.
#   ALL          8925 -> 8935  +10
#   NOIMPORTED   4526 -> 4532   +6
#   TIERCOMMIT    210 ->  206   -4
# 2026-09-06a — the rigid-minted-region block: 6 admit rows -> imported fail,
#   +4 native fail + +6 native pass bc_ltrigid_* twins. ALL +10 (+10 native,
#   -6 admit, +6 imported fail); NOIMPORTED +4 (+10 -6); TIERCOMMIT -6 (the
#   admit tests). Predicted before the pin was read.
#   ALL          8935 -> 8945  +10
#   NOIMPORTED   4532 -> 4536   +4
#   TIERCOMMIT    206 ->  200   -6
# 2026-09-02land — the pattern-site E0507 block: 3 admit rows -> imported fail
#   (2 moves + 1 borrowck), +3 native fail + +3 native pass bc_patref_* /
#   bc_destrpat_* twins. ALL +6 (+6 native, -3 admit, +3 imported fail);
#   NOIMPORTED +3 (+6 -3, the admit tests are not `imported`-labelled);
#   TIERCOMMIT -3 (the admit tests). Predicted before the pin was read.
#   ALL          8945 -> 8951   +6
#   NOIMPORTED   4536 -> 4539   +3
#   TIERCOMMIT    200 ->  197   -3
# 2026-09-03b — the closure-parameter mint: 3 admit rows -> imported fail
#   (1 nll + 2 regions), +3 native fail + +3 native pass bc_closmint_* twins.
#   ALL +6 (+6 native, -3 admit, +3 imported fail); NOIMPORTED +3 (+6 -3, the
#   admit tests are not `imported`-labelled); TIERCOMMIT -3 (the admit tests).
#   Predicted before the pin was read; all three landed on the number.
#   ALL          8951 -> 8957   +6
#   NOIMPORTED   4539 -> 4542   +3
#   TIERCOMMIT    197 ->  194   -3
# 2026-09-03e — a `&<rvalue>` is answered by WHERE IT LIVES, and an ASSIGNMENT
#   does not extend a temporary: 4 admit rows -> imported fail (3 nll +
#   1 regions), +4 native fail + +5 native pass bc_tmpfresh_*/bc_tmpassign_*
#   twins. ALL +9 (+9 native, -4 admit, +4 imported fail); NOIMPORTED +5
#   (+9 -4, the admit tests are not `imported`-labelled); TIERCOMMIT -4 (the
#   admit tests). Predicted before the pin was read; all three landed on the
#   number, and `ctest -N` was predicted 8966 before the reconfigure.
#   ALL          8957 -> 8966   +9
#   NOIMPORTED   4542 -> 4547   +5
#   TIERCOMMIT    194 ->  190   -4
# 2026-09-03g — a callee with EXPLICIT LIFETIME BINDERS is no longer exempt
#   from the elision receiver-tie when its own flow summary says parameter 0
#   reaches the result: 1 admit row -> imported fail (nll), +2 native fail +
#   +3 native pass bc_selflt_* twins. ALL +5 (+5 native, -1 admit, +1 imported
#   fail); NOIMPORTED +4 (+5 -1, the admit tests are not `imported`-labelled);
#   TIERCOMMIT -1 (the admit test). Predicted before the pin was read; all
#   three landed on the number.
#   ALL          8966 -> 8971   +5
#   NOIMPORTED   4547 -> 4551   +4
#   TIERCOMMIT    190 ->  189   -1
# 2026-09-03i — the binding-mut question at the MethodCall bare-place receiver
#   route: 2 admit rows -> imported fail (borrowck), +2 native fail + +4 native
#   pass bc_drfmut_* twins. ALL +6 (+6 native; the 2 rows move admit->imported
#   fail, which is +0 to ALL); NOIMPORTED +4 (+6 native, -2 admit tests, which
#   are not `imported`-labelled and their fail ports are); TIERCOMMIT -2 (the
#   two admit tests). Predicted before the pin was read; all three on the number.
#   ALL          8971 -> 8977   +6
#   NOIMPORTED   4551 -> 4555   +4
#   TIERCOMMIT    189 ->  187   -2
# 2026-09-03k — `is_unowned_move_source`'s FieldRead/TupleIndex arms walk the
#   receiver CHAIN: 2 admit rows -> imported fail (borrowck, nll), +2 native
#   fail + +2 native pass bc_mvchain_* twins. ALL +4 (+4 native; the 2 rows
#   move admit->imported fail, which is +0 to ALL); NOIMPORTED +2 (+4 native,
#   -2 admit tests, which are not `imported`-labelled and their fail ports
#   are); TIERCOMMIT -2 (the two admit tests). Predicted before the pin was
#   read; all three landed on the number.
#   ALL          8977 -> 8981   +4
#   NOIMPORTED   4555 -> 4557   +2
#   TIERCOMMIT    187 ->  185   -2
# 2026-09-03n (the call-result loan round): +6 native fixtures (three fail
#   pairs' halves under tests/logos/fail, three pass halves under
#   tests/logos/pass) and -3 admit tests (three ledger rows closed and moved
#   admit->imported fail, which is +0 to ALL). NOIMPORTED +3 (+6 native, -3
#   admit tests, which are not `imported`-labelled and their fail ports are);
#   TIERCOMMIT -3 (the three admit tests). Predicted before the pin was read;
#   all three landed on the number.
#   ALL          8981 -> 8987   +6
#   NOIMPORTED   4557 -> 4560   +3
#   TIERCOMMIT    185 ->  182   -3
# 2026-09-03p (the `move`-capture deposit): +4 native fixtures (two fail halves
#   under tests/logos/fail, two pass halves under tests/logos/pass) and -1 admit
#   test (one ledger row closed and moved admit->imported fail, +0 to ALL).
#   NOIMPORTED +3 (+4 native, -1 admit test, which is not `imported`-labelled
#   while its fail port is); TIERCOMMIT -1 (the one admit test). Predicted from
#   the shape of the 09-03n entry BEFORE the pin was read; all three landed.
#   ALL          8987 -> 8991   +4
#   NOIMPORTED   4560 -> 4563   +3
#   TIERCOMMIT    182 ->  181   -1
# 2026-09-04a (the written `self:` type of an inherent impl method): +5 native
#   fixtures (2 fail, 3 pass under tests/logos) and -2 admit tests (two ledger
#   rows closed and moved admit->imported fail, +0 to ALL). NOIMPORTED +3 (+5
#   native, -2 admit tests, which are not `imported`-labelled while their fail
#   ports are); TIERCOMMIT -2 (the two admit tests). Predicted from the shape of
#   the 09-03p entry BEFORE the pin was read; all three landed on the number.
#   ALL          8991 -> 8996   +5
#   NOIMPORTED   4563 -> 4566   +3
#   TIERCOMMIT    181 ->  179   -2
# 2026-09-04d — M-SELF's CALL half. Same shape as 09-04a, and predicted from it
#   BEFORE the pin was read: +5 native fixtures (2 fail, 3 pass); the two closed
#   ledger rows move imported admit -> imported fail, so ALL is unchanged by them
#   (-2 admit tests, +2 imported fail tests) while NOIMPORTED loses the 2 admit
#   gates (admit tests are not labelled `imported`, the ports they run are);
#   TIERCOMMIT -2 (the two admit tests). All three landed on the number.
#   ALL          8996 -> 9001   +5
#   NOIMPORTED   4566 -> 4569   +3
#   TIERCOMMIT    179 ->  177   -2
# 2026-09-04f (the closure-signature-from-the-bound rule). +4 native fixtures
#   (bc_closbnd_{ret_wrong_region_fail,elided_capture_fail} and their two pass
#   twins) and ONE imported admit -> imported fail move, which is +1/-1 in ALL.
#   The removed admit gate is NOT labelled `imported`, so NOIMPORTED takes only
#   +4-1 = +3; it WAS tier_commit, so TIERCOMMIT takes -1. All three landed.
#   ALL          9001 -> 9005   +4
#   NOIMPORTED   4569 -> 4572   +3
#   TIERCOMMIT    177 ->  176   -1
# 2026-09-09 (the struct-literal region mint). SIX new native fixtures, three
#   fail/pass PAIRS one token apart; and THREE imported `admit` rows closed, so
#   their fixtures moved from tests/imported/admit/ to tests/imported/fail/.
#   The moved three are `imported`-labelled at their new home and were NOT
#   before, so NOIMPORTED takes +6-3 = +3; they WERE tier_commit as admit gates
#   and the fail tier is not, so TIERCOMMIT takes -3.
#   ALL          9005 -> 9011   +6
#   NOIMPORTED   4572 -> 4575   +3
#   TIERCOMMIT    176 ->  173   -3
# 2026-09-04land (the three runtime soundness holes). EIGHTEEN new native
#   fixtures — 17 pass + 1 fail — none of them `imported`, none of them
#   tier_commit, so ALL and NOIMPORTED take +18 and TIERCOMMIT is unmoved.
#   Every one asserts a RUN, and the nine that pin drop glue assert a destructor
#   COUNT on stdout, because an exit code cannot tell one drop from two.
#   ALL          9011 -> 9029   +18
#   NOIMPORTED   4575 -> 4593   +18
#   TIERCOMMIT    173 ->  173    0
# 2026-09-04drop (the destructor-identity defect's remaining two doors). NINE
#   new native pass fixtures, none `imported`, none tier_commit, so ALL and
#   NOIMPORTED take +9 and TIERCOMMIT is unmoved. Every one RUNS and asserts its
#   stdout, and the count of destructor marks IS the assertion: a leak and a
#   double free are both invisible to an exit code.
#   ALL          9029 -> 9039   +10
#   NOIMPORTED   4593 -> 4603   +10
#   TIERCOMMIT    173 ->  173     0
# 2026-09-04 (the soundness queue, `logos_00_soundness_queue`). ONE new gate,
#   tier_commit, not imported: the off-ledger soundness defects get the bc
#   ledger's two-direction discipline. Its 18 programs live under
#   tests/soundness/open/, which nothing globs, so they add no test of their own.
#   ALL          9039 -> 9040   +1
#   NOIMPORTED   4603 -> 4604   +1
#   TIERCOMMIT    173 ->  174   +1
# 2026-09-05a (soundness queue: 4 rows closed, 20 -> 17 with one added). The
#   four programs leave tests/soundness/open/ (unglobbed, so no test leaves)
#   and land as native fixtures with their twins: +12 pass + +7 fail, all
#   `bc_recvaot_*` / `bc_patmut_*`, none imported, none tier_commit.
#   Predicted before the pin was read.
#   ALL          9040 -> 9059   +19
#   NOIMPORTED   4604 -> 4623   +19
#   TIERCOMMIT    174 ->  174     0
# 2026-09-06b (soundness queue: 2 rows closed, 4 added, 21 -> 23). The two
#   programs leave tests/soundness/open/ (unglobbed) and land with their twins
#   and the round's counter-examples: +20 pass + +16 fail, all `bc_patmut_*`,
#   none imported, none tier_commit. Predicted from the file count before the
#   pin was read (the gate then said +36).
#   ALL          9059 -> 9095   +36
#   NOIMPORTED   4623 -> 4659   +36
#   TIERCOMMIT    174 ->  174     0
# 2026-09-06d (soundness queue: 2 rows closed, 2 added, 23 -> 23). The two
#   programs leave tests/soundness/open/ (unglobbed) and land with their twins
#   and the round's counter-examples: +60 pass + +6 fail, all `bc_patown_*`,
#   none imported, none tier_commit. Predicted from the file count before the
#   pin was read (`ls tests/logos/pass/bc_patown_*.logos | wc -l` -> 60,
#   `ls tests/logos/fail/bc_patown_*.logos | wc -l` -> 6).
#   ALL          9095 -> 9161   +66
#   NOIMPORTED   4659 -> 4725   +66
#   TIERCOMMIT    174 ->  174     0
# 2026-09-08a (soundness queue: 7 rows closed, 2 added, 28 -> 23). The seven
#   programs leave tests/soundness/open/ (unglobbed) and land with their twins
#   and the round's counter-examples: +35 pass + +20 fail, all `bc_mutplace_*`,
#   none imported, none tier_commit. Predicted from the file count before the
#   pin was read (`ls tests/logos/pass/bc_mutplace_*.logos | wc -l` -> 35,
#   `ls tests/logos/fail/bc_mutplace_*.logos | wc -l` -> 20).
#   And ONE bc-ledger row closed by the same change: many-mutable-borrows (E0596,
#   `v.push(0)` on a non-mut Vec) moves tests/imported/admit -> tests/imported/fail:
#   its logos_00_bc_admit_* test (tier_commit, non-imported) becomes an imported
#   fail fixture — ALL unchanged, NOIMPORTED -1, TIERCOMMIT -1 (the gate said so).
#   ALL          9161 -> 9216   +55
#   NOIMPORTED   4725 -> 4779   +54
#   TIERCOMMIT    174 ->  173    -1
# 2026-09-09b (soundness queue: 5 rows closed, 5 added, 28 -> 28). The five
#   programs leave tests/soundness/open/ (unglobbed) and land with their twins
#   and the round's counter-examples: +51 pass + +24 fail, all `bc_bindmut_*`,
#   none imported, none tier_commit. Predicted from the file count before the
#   pin was read (`ls tests/logos/pass/bc_bindmut_*.logos | wc -l` -> 51,
#   `ls tests/logos/fail/bc_bindmut_*.logos | wc -l` -> 24).
#   ALL          9216 -> 9291   +75
#   NOIMPORTED   4779 -> 4854   +75
#   TIERCOMMIT    173 ->  173     0
# 2026-09-09d (the soundness-queue landing that gave the `@`-binding a case at
#   every binder walker: six rows closed, their programs landed as fixtures in
#   pairs, plus the non-`@` closures of the same change pinned so the class
#   cannot reopen quietly. +12 pass + +6 fail, none imported, none tier_commit.
#   Predicted from the file count before the pin was read
#   (`ls tests/logos/pass/{at_bind_*,pat_bind_enum_*}.logos | wc -l` -> 12,
#   `ls tests/logos/fail/{at_bind_*,bc_bindmut_at_top_nomut_*}.logos` -> 6).
#   ALL          9291 -> 9309   +18
#   NOIMPORTED   4854 -> 4872   +18
#   TIERCOMMIT    173 ->  173     0
# 2026-09-05b (soundness queue, LANDING — ONE LAYER IS ALL A PATTERN DOOR WAS
#   EVER WRITTEN FOR: the scrutinee's whole `&`/`&mut` chain is collapsed to a
#   single layer by one predicate, asked at every non-reference pattern door and
#   mirrored in the value by gen_match. Three rows closed, each landed as a PAIR
#   one token apart, two of the three pass halves asserting a DESTRUCTOR COUNT.
#   +3 pass + +3 fail, none imported, none tier_commit. Predicted from the file
#   count before the pin was read (`ls tests/logos/pass/patpeel_*.logos` -> 3,
#   `ls tests/logos/fail/patpeel_*.logos` -> 3).
#   ALL          9309 -> 9315    +6
#   NOIMPORTED   4872 -> 4878    +6
#   TIERCOMMIT    173 ->  173     0
# 2026-09-06 (dropmemo round): ONE pass fixture added,
#   tests/logos/pass/mlirgen_odr_drop_glue_field_ctl.logos — the renamed control
#   half of soundness-queue row `homonym_field_drop_glue_segv`. Counted by direct
#   listing before the pin was read (`ls tests/logos/pass/mlirgen_odr_drop_glue_field_ctl.logos`
#   -> 1); the queue's own program is under tests/soundness/open/ and registers nowhere.
#   ALL          9315 -> 9316    +1
#   NOIMPORTED   4878 -> 4879    +1
#   TIERCOMMIT    173 ->  173     0
# 2026-09-06f (scalar pattern core): FIFTEEN fixtures added — the six pass/fail
#   PAIRS that replace the six soundness-queue rows closed by the scalar-core
#   landing (patcore_range_under_ref, patcore_literal_under_ref,
#   patcore_refpat_scalar_under_ref, patcore_match_expr_literal_under_ref,
#   patcore_iflet_literal_under_ref, patcore_at_range_under_ref, each with its
#   one-token fail twin), plus THREE pass fixtures that pin class members no row
#   ever held: patcore_perarm_scalar_and_binder (the per-ARM shape),
#   patcore_refpat_scalar_depth2 (compiled clean and computed garbage before),
#   patcore_letelse_literal_under_ref (both directions of the let-else door).
#   Counted by direct listing (`ls tests/logos/pass/patcore_*.logos` -> 9,
#   `ls tests/logos/fail/patcore_*.logos` -> 6). The six deleted queue programs
#   are under tests/soundness/open/ and register nowhere, so they move nothing.
#   ALL          9316 -> 9331   +15
#   NOIMPORTED   4879 -> 4894   +15
#   TIERCOMMIT    173 ->  173     0
# 2026-09-06h — +2. The tuple-element `ref`/`ref mut` landing registers a PAIR
#   one token apart: pass/tupref_element_ref_mut_write (RUNS, asserts exit 0 and
#   that the write reached `t.0`) and fail/tupref_element_ref_mut_nomut (`let`
#   instead of `let mut`, pinning "cannot borrow 't.0' as mutable: 't' not
#   declared as mut"). Counted by direct listing (`ls tests/logos/*/tupref_*` ->
#   2 .logos + 2 .expected). The deleted queue program
#   (refmut_binding_write_refused_outside_variant) and the added one
#   (match_tuple_copy_elem_no_default_mut_ref) are under tests/soundness/open/
#   and register nowhere, so they move nothing.
#   ALL          9331 -> 9333   +2
#   NOIMPORTED   4894 -> 4896   +2
#   TIERCOMMIT    173 ->  173    0
# 2026-09-06j (default binding modes mint a PatRefBind — three soundness-queue
#   rows closed: match_tuple_copy_elem_no_default_mut_ref,
#   struct_copy_field_no_default_mut_ref, slice_copy_elem_no_default_mut_ref).
#   SIX registered fixtures, three one-token PAIRS, counted by direct listing
#   (`ls tests/logos/pass/dbm_*.logos tests/logos/fail/dbm_*.logos` -> 6):
#   pass/dbm_{tuple,struct,slice}_default_ref_mut_writes (each RUNS and asserts
#   both fields on stdout) and fail/dbm_{tuple,struct,slice}_default_shared_write_refused
#   (`&` instead of `&mut`, pinning "deref-write: '=' left side must be a
#   pointer or mutable reference"). The three deleted queue programs and the two
#   added ones (arrayelem_default_ref_mode_not_minted,
#   sharedref_deref_write_says_raw_pointer) are under tests/soundness/open/ and
#   register nowhere, so they move nothing.
#   ALL          9343 -> 9349   +6
#   NOIMPORTED   4906 -> 4912   +6
#   TIERCOMMIT    173 ->  173    0
# 2026-09-06k — the block-expression scope-drop repair adds TWO pass fixtures,
#   blockexpr_scope_drop_valgrind and blockexpr_scope_drop_format_ctl, and each
#   is registered TWICE: once in the logos_02 pass corpus and once as a
#   logos_09 valgrind gate (tests/lattice/valgrind/leak_gate.sh). Hence +4 here
#   against +2 on direct_door's corpus/nonglob. The six new soundness-queue
#   programs are under tests/soundness/open/ and register nowhere. Both valgrind
#   gates are tier_full, so TIERCOMMIT does not move.
#   ALL          9349 -> 9353   +4
#   NOIMPORTED   4912 -> 4916   +4
#   TIERCOMMIT    173 ->  173    0
# 2026-09-06n — the place-assign drop_old repair closes FOUR tier-1 soundness
#   rows and lands NINE fixtures: four pass halves (placedrop_tuple_elem_drop_old,
#   placedrop_index_elem_drop_old, placedrop_deref_field_drop_old,
#   placedrop_tuple_reinit_after_move) and five fail halves
#   (placedrop_tuple_elem_moved_container_fail, placedrop_index_moved_container_fail,
#   placedrop_deref_field_shared_ref_fail, placedrop_tuple_reinit_not_mut_fail,
#   placedrop_tuple_reinit_wrong_elem_fail). Each is registered ONCE — no valgrind
#   gate this time, the oracle is a destructor count on stdout — hence +9 here
#   against direct_door's +4, which counts the `pass` half only. The four deleted
#   queue programs were under tests/soundness/open/ and registered nowhere; the one
#   new queue row (tuple_elem_reinit_after_move_refused) likewise.
#   The class enumeration then found a FIFTH member (a `Box` root) and its pair
#   is two more pass halves, placedrop_box_deref_field_drop_old and
#   placedrop_rawptr_deref_field_no_drop_old — eleven fixtures in all, +11.
#   ALL          9353 -> 9364  +11
#   NOIMPORTED   4916 -> 4927  +11
#   TIERCOMMIT    173 ->  173    0
# 2026-09-07q (the default binding mode carried into container-door sub-patterns).
#   TEN fixtures, five pairs one token apart: six `pass` halves that RUN and assert a
#   destructor COUNT on stdout (dbmcarry_tuple/struct/slice_nested_payload_drop_once,
#   dbmcarry_nested_payload_drop_count_exit — the closed tier-1 row's own program,
#   dbmcarry_ergo_tuple_scalar_nomut — the closed tier-2 row's pass twin, and
#   dbmcarry_mutref_tuple_nested_payload_write — a `&mut` over-refusal the same carry
#   repairs) and four `fail` halves pinning the Rust-2024 modifier sentence in full.
#   Each is registered ONCE — no valgrind gate, the oracle is a destructor count —
#   hence +10 here against direct_door's +6, which counts the `pass` half only.
#   The two deleted queue programs were under tests/soundness/open/ and registered
#   nowhere; the one new queue row (variant_payload_nested_struct_sub_double_drops)
#   likewise.
#   ALL          9364 -> 9374  +10
#   NOIMPORTED   4927 -> 4937  +10
#   TIERCOMMIT    173 ->  173    0
# 2026-09-07s (the closure round — the FnOnce-consumes rule at the forms it was
#   never applied to, plus the closure body's missing params epilogue). SIX new
#   fixtures in three PAIRS, each registered once (the oracle is a destructor
#   count on stdout; no valgrind gate): pass/closure_fnonce_capture_drop_never_called,
#   pass/closure_fnonce_narrow_capture_drop_never_called,
#   pass/closure_void_body_param_epilogue and their fail halves
#   fail/closure_fnonce_called_twice_fail, fail/closure_fnonce_narrow_called_twice_fail,
#   fail/closure_void_body_param_moved_twice_fail. ONE imported program moved
#   shelves — the nll program `issue-52663-span-decl-captured-variable` left the
#   admit shelf for tests/imported/fail/nll/ — because the bc_admits hole it
#   pinned CLOSED: its
#   `logos_00_bc_admit_*` test is gone (that test declares tier_commit and is
#   NOT labelled imported) and one `logos_00_imported_fail_*` test replaces it.
#   ALL -1+1+6 = +6; NOIMPORTED -1+6 = +5; TIERCOMMIT -1.
#   The three deleted queue programs were under tests/soundness/open/ and
#   registered nowhere; the two new queue rows likewise.
#   ALL          9374 -> 9380  +6
#   NOIMPORTED   4937 -> 4942  +5
#   TIERCOMMIT    173 ->  172  -1
# 2026-09-07u (the place-write repair — a place built on a reference-typed LOCAL
#   loads the pointer out of its slot). NINE new fixtures, each registered ONCE
#   (the oracle is stdout + an exit code; no valgrind gate): seven pass halves
#   pass/refslot_index_write_local_refmut, refslot_tuple_write_local_refmut,
#   refslot_variable_index_write, refslot_nested_array_write,
#   refslot_reborrow_local_write, refslot_struct_elem_field_write and the shape
#   control refslot_shape_controls_ctl, plus two fail halves
#   fail/refslot_index_write_not_mut_fail and refslot_tuple_write_not_mut_fail.
#   The two closed queue programs left tests/soundness/open (registered nowhere)
#   and one new queue program arrived there, so neither count moves for them.
#   ALL          9380 -> 9389  +9
#   NOIMPORTED   4942 -> 4951  +9
#   TIERCOMMIT    172 ->  172   0
# 2026-09-07v (the `mut` modifier at the PARAMETER-position pattern doors). TEN
#   new fixtures, each registered ONCE, none carrying the `imported` label and
#   none in tier_commit (the oracle is stdout + an exit code, and for the
#   move-typed member a DESTRUCTOR COUNT on stdout; no valgrind gate): five pass
#   halves pass/patparammut_fn_tuple_param, patparammut_fn_struct_param,
#   patparammut_fn_struct_rename_param, patparammut_closure_tuple_param and
#   patparammut_fn_tuple_movetype, plus their five one-token fail twins
#   fail/patparammut_fn_tuple_nomut_fail, patparammut_fn_struct_nomut_fail,
#   patparammut_fn_struct_rename_other_fail, patparammut_closure_tuple_nomut_fail
#   and patparammut_fn_tuple_movetype_nomut_fail.
#   The closed queue program left tests/soundness/open and one new queue program
#   arrived there; both are registered nowhere, so neither count moves for them.
#   ALL          9389 -> 9399  +10
#   NOIMPORTED   4951 -> 4961  +10
#   TIERCOMMIT    172 ->  172    0
# 2026-09-09f (the Rust-2024 binding-modifier rule's `ref`/`ref mut` two thirds,
#   plus the two `mut` LEAF holes and the nested `@`-binding door the same rule
#   reaches). TEN fixtures, in FIVE pairs one token apart: match_ergo_ref_variant_payload_{under_ref_fail,deref_pass},
#   match_ergo_ref_struct_shorthand_{under_ref_fail,byvalue_pass},
#   match_ergo_mut_leaf_{under_ref_fail,byvalue_pass},
#   match_ergo_mut_array_elem_{under_ref_fail,byvalue_pass},
#   match_ergo_ref_at_binding_{under_ref_fail,byvalue_pass}. Each registers ONCE
#   (no valgrind gate; the oracle is an exit code plus one stdout line for the
#   pass halves and the diagnostic in full for the fail halves). All ten are
#   under tests/logos, so both counts move by the same +10. The soundness shelf is
#   net zero: match_ergo_ref_modifier_ref_mode_admit's program left it and
#   tuplestruct_door_default_ref_mode_not_carried arrived, and neither is
#   registered.
#   ALL          9399 -> 9409  +10
#   NOIMPORTED   4961 -> 4971  +10
#   TIERCOMMIT    172 ->  172    0
# 2026-09-07 (STAGE 3 OF THE RE-PORT — the 25 rows of bc_admits_blocked.ledger
#   re-ported as-is from upstream rustc; NO COMPILER SOURCE TOUCHED). FIVE ports
#   re-ported to a REFUSAL at the same construct and MOVED off the admit shelf to
#   tests/imported/fail/ with the diagnostic pinned: move-errors--d (nll),
#   regions-escape-unboxed-closure (borrowck), and the three region-projection
#   ones (regions-outlives-projection-container, -wc, and
#   regions-assoc-type-in-supertrait-outlives-container).
#   THE DELTA IS A SWAP AND ITS TWO HALVES ARE LABELLED DIFFERENTLY, which is why
#   the counts move the way they do: each leaving program was registered as
#   `logos_00_bc_admit_<dir>_<name>` (labels logos;pass;suite_semantic_core;
#   tier_commit — NOT `imported`, so it counted in NOIMPORTED), and each arriving
#   fixture is an imported fail fixture (labelled `imported`, so it does not).
#   ALL          9409 -> 9409    0   (-5 admit tests, +5 imported fail fixtures)
#   NOIMPORTED   4971 -> 4966   -5
#   TIERCOMMIT    172 ->  167   -5
# 2026-09-07 (STAGE 4 OF THE RE-PORT — the 24 `bck.C`/`nllmoves.C`/`lifereg.R18`
#   rows re-ported as-is). THE SAME SWAP AS 09-07 ABOVE, HALF THE SIZE: TWO admit
#   programs left the shelf because their re-port is REFUSED at the upstream
#   construct (borrowck-escaping-closure-error-2, whose old port returned the
#   closure through a BARE closure type instead of `Box<dyn FnMut() + 'a>`, and
#   var-matching-lifetime-but-unused-not-mentioned, whose old port had DROPPED
#   upstream's `consume<T: 'static>`), and both landed as imported fail fixtures
#   under tests/imported/fail/borrowck/ with their sentences pinned.
#   Each leaving program was `logos_00_bc_admit_<dir>_<name>` (labels logos;pass;
#   suite_semantic_core;tier_commit — NOT `imported`, so it counted in NOIMPORTED);
#   each arriving fixture is labelled `imported`, so it does not.
#   ALL          9409 -> 9409    0   (-2 admit tests, +2 imported fail fixtures)
#   NOIMPORTED   4966 -> 4964   -2
#   TIERCOMMIT    167 ->  165   -2
#   ⚠ A THIRD ROW MOVED THIS ROUND AND MOVES NO COUNT: issue-75904-move-closure-loop
#   went from bc_admits.ledger to bc_admits_blocked.ledger (bucket 3, docs/DIVERGENCES.md
#   A16). Its PROGRAM stays on the admit shelf and keeps its test — a row moving
#   between ledgers is not a test leaving the registry.
# 2026-09-07b — M-SIG LANDS: five `logos_00_bc_admit_*` tests leave the registry
#   and five `imported` fail fixtures arrive, exactly as on 2026-09-07 above.
#   ALL          9409 -> 9409    0   (-5 admit tests, +5 imported fail fixtures)
#   NOIMPORTED   4964 -> 4959   -5
#   TIERCOMMIT    165 ->  160   -5
# 2026-09-08 — `bck.NEW-SUBSLICE` LANDS: ONE `logos_00_bc_admit_*` test leaves the
#   registry (its row is deleted), ONE `imported` fail fixture arrives in its place,
#   and FIVE native fixtures are added (3 pass + 2 fail, the landing's pairs).
#   ALL          9409 -> 9414   +5   (-1 admit test, +1 imported fail, +5 native)
#   NOIMPORTED   4959 -> 4963   +4   (the imported fail fixture is labelled imported)
#   TIERCOMMIT    160 ->  159   -1   (only the admit test declared tier_commit)
# 2026-09-08 — `lifereg.L7` LANDS: TWO `logos_00_bc_admit_*` tests leave the registry
#   (both rows deleted, 94 -> 92), and the two programs land as FOUR imported fixtures
#   — 2 fail halves with the diagnostic pinned in full, 2 one-token pass halves that RUN.
#   ALL          9414 -> 9416   +2   (-2 admit tests, +4 imported fixtures)
#   NOIMPORTED   4963 -> 4961   -2   (all four new fixtures are labelled imported)
#   TIERCOMMIT    159 ->  157   -2   (only the two admit tests declared tier_commit)
# 2026-09-08 (STAGE 7 OF THE RE-PORT — `issue-27282-move-match-input-into-guard` was
#   never a defect: its as-is re-port is REFUSED at the upstream construct, so its row
#   left bc_admits.ledger (92 -> 91) and the program landed on the fail shelf. The
#   upstream file of `borrowck-unboxed-closures` also split: two of its three thirds
#   are correctly refused and are now fail fixtures of their own.
#   ALL          9416 -> 9418   +2   (-1 admit test, +3 imported fail fixtures)
#   NOIMPORTED   4961 -> 4960   -1   (all three new fixtures are labelled imported)
#   TIERCOMMIT    157 ->  156   -1   (only the admit test declared tier_commit)
# 2026-09-08b — bck.A-REFPARAM CLOSED. Two NATIVE fixtures added (the one-token
#   pair tests/logos/pass/bc_refparam_addrof_mut.logos and
#   tests/logos/fail/bc_refparam_addrof_nonmut.logos),
#   and TWO IMPORTED SHELF MOVES THAT CANCEL: mut-borrow-of-mut-ref went admit ->
#   fail (-1 admit test, +1 imported fail) and borrowed-referent-issue-38899 went
#   fail -> admit (-1 imported fail, +1 admit test).
#   ALL          9418 -> 9420   +2   (the two native fixtures; the moves are +0)
#   NOIMPORTED   4960 -> 4962   +2   (both new fixtures are NOT labelled imported)
#   TIERCOMMIT    156 ->  156    0   (admit tests are tier_commit: -1 +1 = 0)
# 2026-09-08c (the coercion-consumes-its-source landing). FOUR native tests,
#   two one-token fixture PAIRS: tests/logos/{pass,fail}/
#   coerce_unsize_consumes_source_rc (the closed row
#   rc_coerce_unsized_source_not_moved) and tests/logos/{pass,fail}/
#   dyn_upcast_consumes_source_box (the `dyn`-upcast sibling that DOUBLE-FREED
#   on the pre-fix binary and contains no smart pointer at all).
#   ALL          9420 -> 9424   +4   (four native fixtures)
#   NOIMPORTED   4962 -> 4966   +4   (none is labelled imported)
#   TIERCOMMIT    156 ->  156    0   (none declares tier_commit)
# 2026-09-08d (the fat-representation queue block). FOUR native tests, two
#   one-token fixture PAIRS, one per closed soundness-queue row:
#   tests/logos/pass/enum_ctor_arg_array_to_slice_unsize.logos and
#   tests/logos/fail/enum_ctor_arg_array_to_slice_unsize.logos (the closed row
#   enum_variant_ctor_arg_no_unsize_coercion — an enum variant ctor argument
#   takes the `&[T;N] -> &[T]` unsize; the fail half passes the array BY VALUE)
#   and tests/logos/pass/method_arg_wrapper_unsize_dispatch.logos with
#   tests/logos/fail/method_arg_wrapper_unsize_dispatch.logos (the closed row
#   method_with_unsized_wrapper_param_not_found — the method-candidate selector
#   admits the single-field wrapper unsize; the fail half passes an `i64`).
#   ALL          9424 -> 9428   +4   (four native fixtures)
#   NOIMPORTED   4966 -> 4970   +4   (none is labelled imported)
#   TIERCOMMIT    156 ->  156    0   (none declares tier_commit)
# 2026-09-08e/f (the Rust-canonical drop landing). FIVE native pass fixtures.
#   tests/logos/pass/drop_guard_instantiated.logos (commit e) — the first program in
#   the tree that INSTANTIATES the stdlib's `DropGuard<F>`, added with its
#   Rust-canonical repair; it was DECLARED, documented and instantiated nowhere,
#   which is why its two E0509 sites were invisible (a generic body is checked at
#   its mono instance). ⚠ THIS PIN WAS NOT MOVED IN COMMIT e AND SHOULD HAVE
#   BEEN: cmake had not re-globbed at the time the gate ran, so the registry
#   still read 9428 and the gate passed on a stale count. It is corrected here,
#   with the delta split by commit rather than merged.
#   tests/logos/pass/drop_glue_recurses_after_user_drop.logos with
#   tests/logos/pass/drop_glue_recurses_after_user_drop_ctl.logos, and
#   tests/logos/pass/drop_glue_enum_payload_after_user_drop.logos with
#   tests/logos/pass/drop_glue_enum_payload_after_user_drop_ctl.logos (commit f) —
#   two one-token fixture PAIRS, one per closed soundness-queue row
#   (replace_site_skips_field_drop_glue, enum_user_drop_skips_payload_glue).
#   Each control half is the arm with the user `impl Drop` DELETED, which read
#   the same destructor counts before the fix and after it.
#   ⚠ The two soundness-queue PROGRAMS deleted in the same commit cost ZERO
#   registered tests: the whole shelf is held by one gate, `logos_00_soundness_queue`.
#   ALL          9428 -> 9433   +5   (five native fixtures)
#   NOIMPORTED   4970 -> 4975   +5   (none is labelled imported)
#   TIERCOMMIT    156 ->  156    0   (none declares tier_commit)
# 2026-09-08g (the E0509 half of the Rust-canonical drop landing). THREE native
#   fixture PAIRS, one per closed soundness-queue row, plus SIX admit-shelf tests
#   that stopped existing because their programs became fail fixtures.
#   The three pairs (a fail half pinning the sentence in full, a pass half ONE
#   TOKEN apart that RUNS and asserts a destructor count):
#   tests/logos/fail/drop_body_moves_own_field_e0507.logos with
#   tests/logos/pass/drop_body_moves_own_field_e0507_ok.logos;
#   tests/logos/fail/drop_body_conditional_move_e0507.logos with
#   tests/logos/pass/drop_body_conditional_move_e0507_ok.logos;
#   ⚠ RENAMED `_e0509` -> `_e0507` on 2026-09-10, when the corpus was converted
#   off the local by-value `trait Drop` onto the stdlib lang item. The SUBJECT is
#   unchanged — a `Drop::drop` body may not move a field of `self` out — but with
#   the canonical `&mut Self` receiver the move is refused for the REFERENCE, and
#   that is E0507, exactly as rustc's own `.stderr` for the upstream ui test
#   `borrowck-describe-field-generic-param-owned-box` says inside a
#   `fn drop(&mut self)` body (rust-lang/rust @ da5114692c9, ui/borrowck; it is
#   UPSTREAM, not a path in this tree). The pair count and the file count are
#   unmoved; only the four names are. E0509 keeps its ten other carriers.
#   tests/logos/fail/letstruct_destructure_drop_owner_e0509.logos with
#   tests/logos/pass/letstruct_destructure_drop_owner_e0509_ok.logos.
#   The six that left the admit shelf, each now an imported FAIL fixture with its
#   E0509 sentence pinned: borrowck-move-out-of-struct-with-dtor,
#   borrowck-struct-update-with-dtor--b, borrowck-struct-update-with-dtor--t17,
#   borrowck-move-error-with-note--b, nll/enum-drop-access,
#   nll/issue-52059-report-when-borrow-and-drop-conflict.
#   Plus TWO more native FAIL fixtures the same commit had to add, each because a
#   stronger rule landing upstream of an older one retired that older rule's only
#   observation: tests/logos/fail/partial_move_root_use_ctl.logos (the E0382
#   partial-move sentence, whose two imported carriers now report E0509 first,
#   exactly as rustc does) and
#   tests/logos/fail/cond_move_field_overlap_userdrop_e0509.logos (the
#   `ov_userdrop` subject of the #121-A corpus, which pinned a divergence the
#   owner retired; kept byte for byte, asserting the refusal instead of a count).
#   ALL          9433 -> 9441   +8   (+6 native pairs, +2 native controls,
#                                     +6 imported fail, -6 admit)
#   NOIMPORTED   4975 -> 4977   +2   (+6 native pairs and -6 admit cancel; the two
#                                     controls are the net. `logos_00_bc_admit_*`
#                                     is not labelled imported)
#   TIERCOMMIT    156 ->  150   -6   (the admit tests declare tier_commit; the new
#                                     corpus fixtures do not)
# 2026-09-09 (G156-5b, the drop-identity class). Nine native fixtures land with
#   the two soundness_queue rows they close, and NOTHING is removed: the queue's
#   programs are not ctest tests, so deleting two of them moves no registry count.
#   ALL          9441 -> 9449   +8   (7 native pass + 1 native fail)
#   NOIMPORTED   4977 -> 4985   +8   (all eight are native)
#   TIERCOMMIT    150 ->  150    0   (corpus fixtures do not declare tier_commit)
# ⚠ EIGHT, NOT NINE. An eighth pass fixture was written and then MOVED to the
#   soundness queue instead: bc_dropident_diffsig_bound_dispatch was a
#   non-regression pin that turned out to be a PRE-EXISTING defect, and it is now
#   the soundness_queue row `inherent_clash_bound_dispatch_refused` (its program
#   lives on the queue's shelf, which this census does not index).
# 2026-09-09h — THE FAT-REFERENCE RETURN ABI. Six native pass fixtures, and the
#   ledger side is a NET -1 (one tier-1 soundness_queue row closed, none minted;
#   the queue's shelf is not indexed here).
#   ALL          9449 -> 9455   +6   (six native pass, no fail half: a `run` row
#                                     has no diagnostic to pin)
#   NOIMPORTED   4985 -> 4991   +6   (all six are native)
#   TIERCOMMIT    150 ->  150    0
#   The six: fatret_closure_impl_fn_pair_survives / fatret_fnptr_thin_return
#   (the fat/thin PAIR, one token apart), fatret_customdst_ref_returned /
#   fatret_customdst_selfdescribing_thin (the second pair), the closed row
#   generic_drop_body_calling_closure_param (a firing COUNT on stdout, not an
#   exit code), and fatret_closure_returning_closure — the three-site agreement
#   pin, written natively because the three IMPORTED fixtures that caught that
#   site are not run by `L4 bc`.
# 2026-09-09sigland — THE RETURN SLOT OF THE IMPL-VS-TRAIT CONFORMANCE CHECK.
#   Thirteen native fixtures: five FAIL halves pinning the new diagnostic in
#   full and eight PASS halves — the five one-token twins plus three
#   legal-shape pins (the check's exemptions, a generic impl's substituted
#   `Self`, and the alpha-rename control that localises the two new
#   soundness_queue rows). The ledger side is a NET +2: two tier-3 rows MINTED
#   (a legal-Rust receiver over-refusal, both directions), none closed.
#   ALL          9455 -> 9468  +13   (five fail, eight pass, all native)
#   NOIMPORTED   4991 -> 5004  +13   (all thirteen are native)
#   TIERCOMMIT    150 ->  150    0
# 2026-09-09elide — PER-SIGNATURE ELISION EXPANSION IN THE SAME CONFORMANCE
#   CHECK, one landing further up. Eight native fixtures in FOUR one-token
#   pairs: the two closed soundness_queue rows landed as their own programs
#   (bc_sigelide_trait_elides_receiver_pass / bc_sigelide_impl_elides_receiver_pass,
#   the two directions of elided-vs-named on the receiver), plus the two shapes
#   the priced arm `sigelide` got WRONG and the landed root gets right
#   (bc_sigelide_two_elided_inputs_pass — a fresh binder per elided INPUT — and
#   bc_sigelide_separate_input_binders_pass — the parameter slot). Each fail
#   half is one token from its pass half and pins the diagnostic in full. The
#   ledger side is a NET -2: two tier-3 rows CLOSED, none minted; # TOTAL 79 -> 77.
#   ALL          9468 -> 9476  +8   (four fail, four pass, all native)
#   NOIMPORTED   5004 -> 5012  +8   (all eight are native)
#   TIERCOMMIT    150 ->  150   0
# 2026-09-09c (ONE RECURSIVE BINDER WALK AT EVERY PARAMETER DOOR. The two
#   fn-param doors and the closure-param door read the PATTERN'S KIND and never
#   the PARAMETER'S TYPE, which is one root with two directions: a nested
#   sub-pattern bound NOTHING, and a shape that cannot match at all was ADMITTED.
#   Six pass fixtures (the two closed rows' own programs with stdout asserted;
#   the rest-position indexing on lengths where the suffix index and the pattern
#   index differ; a DESTRUCTOR COUNT, because an exit code cannot tell a leak
#   from a double free; the depth/cross-kind shapes; and the closure door's own
#   pair) and seven fail halves, each one token from its pass half or pinning a
#   defect that COMPILED CLEAN AND RAN on b917cf69ace435e6 (the tuple-arity and
#   array-pattern-on-a-tuple admits, which had no row and closed in the commit
#   that found them). Ledger side: two tier-3 rows CLOSED and ONE MINTED (a
#   fn parameter of a tuple type containing `()` segfaults the compiler, found
#   while writing counter-examples and unrelated to patterns); # TOTAL 77 -> 76.
#   ALL          9476 -> 9489  +13  (seven fail, six pass, all native)
#   NOIMPORTED   5012 -> 5025  +13  (all thirteen are native)
#   TIERCOMMIT    150 ->  150   0
# 2026-09-09j-capret (§CAPRET — the closure-capture return exemption keyed on a
#   NAME SET replaced by a predicate on the returned reference. bc_admits row
#   `issue-40510-1` CLOSED and its program moved to the imported FAIL shelf;
#   three new native pairs pin the predicate in both directions.)
#   ALL          9489 -> 9495  +6   (+3 native pass, +3 native fail, and the
#                                    moved row: -1 admit gate, +1 imported fail)
#   NOIMPORTED   5025 -> 5030  +5   (+6 native, -1 the vanished admit gate)
#   TIERCOMMIT    150 ->  149  -1   (the vanished admit gate was tier_commit;
#                                    none of the six new fixtures is)
#   2026-09-09 (bck.NEW-BCS: E0716 at every door that records a temporary
#   provenance. One bc_admits row closed; three native pairs pin the three
#   doors.)
#   ALL          9495 -> 9501  +6   (+3 native pass, +3 native fail, and the
#                                    moved row: -1 admit gate, +1 imported fail)
#   NOIMPORTED   5030 -> 5035  +5   (+6 native, -1 the vanished admit gate)
#   TIERCOMMIT    149 ->  148  -1   (the vanished admit gate was tier_commit;
#                                    none of the six new fixtures is)
# 2026-09-10 (dropord — aggregate field/element drop order flipped to Rust's).
#   ALL          9517 -> 9521  +4   (the two drop-order PAIRS: two struct halves,
#   NOIMPORTED   5051 -> 5055  +4    two tuple halves; all four native pass
#   TIERCOMMIT    148 ->  148   0    fixtures, none tier_commit, none imported.
#                                    The two closed soundness-queue programs were
#                                    never registered tests, so they move neither.)
# 2026-09-10h (Deref/DerefMut lang-item identity:
#   ALL          9553 -> 9555  +2    one pass half (deref_bound_lang_item_autoderef,
#   NOIMPORTED   5087 -> 5089  +2    RUNS and asserts got42) and one fail half
#   TIERCOMMIT    148 ->  148   0    (deref_bound_local_homonym_no_autoderef, which
#                                    pins the diagnostic in full). Both native,
#                                    neither tier_commit, neither imported. No
#                                    soundness-queue row closed, so `# TOTAL` is
#                                    unmoved at 76.)
# 2026-09-10d (stdlib-`Vec` identity, both directions:
#   ALL          9555 -> 9562  +7    four pass halves (vec_pkg_slice_coerce_stdlib,
#   NOIMPORTED   5089 -> 5096  +7    vec_pkg_for_ref_stdlib, vec_pkg_get_local_own_method,
#   TIERCOMMIT    148 ->  148   0    vec_pkg_listcomp_local_homonym — all four RUN and
#                                    assert exit 0) and three fail halves
#                                    (vec_pkg_slice_coerce_local, vec_pkg_get_stdlib_noncopy,
#                                    vec_pkg_listcomp_annot_local, each pinning its
#                                    diagnostic). All seven native, none tier_commit, none
#                                    imported. TWO soundness-queue rows closed, `# TOTAL`
#                                    79 -> 77; their programs were never registered tests,
#                                    so they move none of these three.)
# 2026-09-10e (the authoritative-negative drop landing:
#   ALL          9562 -> 9567  +5    five PASS halves, all of which RUN and assert an exit
#   NOIMPORTED   5096 -> 5101  +5    code: mlirgen_odr_drop_glue_field (the closed
#   TIERCOMMIT    148 ->  148   0    soundness-queue program homonym_field_drop_glue_segv,
#                                    landed against the `_ctl` twin that already existed),
#                                    and the two NEW carriers the round found by varying the
#                                    carrier rather than the count, each with its own
#                                    one-token control: mlirgen_odr_drop_glue_tuple_elem{,_ctl}
#                                    and mlirgen_odr_drop_glue_enum_payload{,_ctl}. All five
#                                    native, none tier_commit, none imported. The round
#                                    declared NO fail fixture. ONE soundness-queue row closed,
#                                    `# TOTAL` 78 -> 77.)
# 2026-09-11i (ALL +2, NOIMPORTED +2, TIERCOMMIT 0 — the alias-lookup-order
#   ALL          9567 -> 9569  +2   landing: the pass PAIR one token apart,
#   NOIMPORTED   5101 -> 5103  +2   alias_local_shadows_imported_homonym and its
#   TIERCOMMIT    148 ->  148   0   _control. Both native pass fixtures, neither
#                                   tier_commit, neither imported. The round
#                                   declared NO fail fixture: after the repair the
#                                   program is ACCEPTED, and the thing pinned is
#                                   that it compiles, runs and exits 0. NO
#                                   soundness-queue row moved, `# TOTAL` stays 77.)
# 2026-09-11j (ALL +1, NOIMPORTED +1, TIERCOMMIT 0 — the dyn-vtable package-key
#   ALL          9569 -> 9570  +1   landing. The +1 is `coex_dyn_bare_key`, the
#   NOIMPORTED   5103 -> 5104  +1   multi-package carrier registered by the
#   TIERCOMMIT    148 ->  148   0   PRECEDING commit (7eabc226a), which added the
#                                   fixture and did NOT move these pins — so both
#                                   population gates have been red since it, and
#                                   that commit's record reported only the carrier
#                                   itself as L1's one failure. Re-derived here by
#                                   direct listing, in the commit that makes the
#                                   corpus green again. One native pass fixture,
#                                   not tier_commit, not imported. NO fail fixture
#                                   declared: after the repair the program is
#                                   ACCEPTED and what is pinned is that it runs and
#                                   exits 0. NO soundness-queue row moved, `# TOTAL`
#                                   stays 77.)
# 2026-09-11b (the E0207 landing. RE-DERIVED BY DIRECT LISTING, and each delta is
#                what the change predicts, which is the gate earning its keep:
#                ALL +10 = +10 new NATIVE fixtures (6 pass, 4 fail) and +3 new
#                imported fail tests MINUS the 3 `logos_00_bc_admit_*` tests whose
#                programs moved off the admit shelf. NOIMPORTED +7 = the same +10
#                native less those 3 admit tests, which do not carry the imported
#                label. TIERCOMMIT -3 = exactly those 3 admit tests. bc_admits
#                `# TOTAL` 90 -> 87, soundness_queue `# TOTAL` 77 -> 78.)
# 2026-09-11c (the closure-literal capture-list landing. RE-DERIVED BY DIRECT
#                LISTING, every delta accounted for by name:
#                ALL +10 = +10 new NATIVE fixtures (5 pass, 5 fail) and +1 new
#                imported fail test (issue-58776-borrowck-scans-children) MINUS
#                the 1 `logos_00_bc_admit_*` test whose program moved off the
#                admit shelf. NOIMPORTED +9 = the same +10 native less that 1
#                admit test, which does not carry the imported label (the
#                relanded fail test does, so it does not join here).
#                TIERCOMMIT -1 = exactly that admit test. bc_admits `# TOTAL`
#                87 -> 86, soundness_queue `# TOTAL` unchanged at 78.)
# 2026-09-11e (`lifereg.B` per-path landing). ALL +3 = FOUR tests added minus ONE
#                removed. Added: the two native carriers
#                logos_02_semantic_core_pass_bc_lifereg_path_{sibling,rewrite}_admit,
#                the imported pass half ...--c17-samelt, and the imported fail
#                fixture logos_06_diagnostics_fail_mut-slice-struct-lifetime-
#                transmute--c17. Removed: the ONE logos_00_bc_admit_* test whose
#                program moved off the admit shelf.
#                NOIMPORTED +1 = the two native carriers less that admit test.
#                TIERCOMMIT -1 = exactly that admit test; none of the four new
#                fixtures declares tier_commit. bc_admits `# TOTAL` 86 -> 85,
#                soundness_queue `# TOTAL` 78 -> 80 (two rows OPENED, the deref
#                and container projections of the same defect).
# 2026-09-11b-vgleak (the borrowed-`Box<dyn>` landing). ALL +2 = the fixture PAIR
#                tests/logos/pass/boxdyn_borrow_arg_keeps_box_drop.logos and
#                tests/logos/fail/boxdyn_borrow_arg_keeps_box_drop.logos, both
#                native. NOIMPORTED +2 = the same two. TIERCOMMIT unmoved: neither
#                declares tier_commit. soundness_queue `# TOTAL` 81 -> 82 (one row
#                CLOSED and deleted, two OPENED — both mlir-gen refusals of legal
#                programs, measured identical on the control binary). bc_admits
#                `# TOTAL` unchanged at 85.
# 2026-09-11-bufdrop (the owning-buffer drop-glue class landing). ALL +4 = the
#                two fixture PAIRS
#                tests/logos/pass/bufwriter_drop_flushes_buffer.logos
#                tests/logos/pass/bufwriter_close_then_drop_flushes_once.logos
#                tests/logos/pass/btreemap_drop_frees_storage.logos
#                tests/logos/pass/btreemap_free_then_drop_frees_once.logos
#                — all four native PASS halves — the round declared NO fail fixture,
#                because the defect is a leak and a leak has no diagnostic to pin.
#                NOIMPORTED +4 = the same four. TIERCOMMIT unmoved: none declares
#                tier_commit. soundness_queue `# TOTAL` unchanged at 82 and
#                bc_admits unchanged at 85 — this landing closed NO ledger row; its
#                subject was the `unrowed_backlog.ledger` vg_leak_records group,
#                whose count goes 50 -> 39 records (9 buffered + 2 BTreeMap).
# 2026-09-12a-taggedidentity (the `tagged_enums_` identity landing): ALL +2,
#                NOIMPORTED +2, TIERCOMMIT unmoved. ONE of the two is this
#                round's own: tests/logos/pass/coex_tagged_enum_bare_key.logos . ⚠ THE
#                OTHER IS A DRIFT LEFT BY THE PRECEDING COMMIT 7b3ee3277, which
#                added tests/logos/pass/coex_enum_bare_key.logos and did not move this
#                pin — so this gate has been RED at HEAD since, and the round
#                record that reported "L1 807/807, rc 0" was reporting the
#                CORPUS half of L1 while its gates tier was failing. A gate's rc
#                is a measurement with a timestamp. Re-derived by direct listing:
#                ls tests/logos/pass/*.logos -> 3048 (was 3046 pinned, 3047 at
#                7b3ee3277). soundness_queue `# TOTAL` unchanged at 82,
#                bc_admits unchanged at 85 — this landing closed NO ledger row.
# 2026-09-12b-dwvardoor (the plain-deref-write door of `lifereg.B`): ALL +4,
#                NOIMPORTED +4, TIERCOMMIT unmoved. All four are this round's
#                own, landed as TWO PAIRS one token apart —
#                pass/bc_lifereg_derefwrite_samelt_admit +
#                fail/bc_lifereg_derefwrite_param_escape_fail (the `*d = y`
#                VarRef spelling, which WAS soundness_queue row
#                lifereg_deref_store_param_admits) and
#                pass/bc_lifereg_derefwrite_field_ptr_samelt_admit +
#                fail/bc_lifereg_derefwrite_field_ptr_escape_fail (the `*h.r = y`
#                FieldRead spelling, which NO row ever named — the arrival
#                census found it, not the ledger). Re-derived by direct listing:
#                ls tests/logos/pass/*.logos -> 3050, ls tests/logos/fail/*.logos
#                +2. soundness_queue `# TOTAL` 83 -> 84 (one row DELETED, two
#                OPENED); bc_admits unchanged at 85 — this landing closed NO
#                ledger row, and `--t17` was explicitly declined by measurement.
# 2026-09-12f (argresvassign — the `Code::Assign` two-phase-RESERVATION arm).
#                +8 registered tests: FIVE pass halves
#                pass/bc_argresvassign_{scalar,struct,array,shadow,twophase_recv}_admit
#                and THREE fail halves
#                fail/bc_argresvassign_{scalar,struct,array}_refuse — the three
#                carriers of the one live arm (scalar / struct literal / array
#                literal), plus the shadowed-name guard (rule 12) and the
#                two-phase-receiver guard. The closed bc_admits row's own program
#                MOVED to tests/imported/fail/nll/issue-27868.logos (the old
#                admit-shelf path is declared RENAMED-FIXTURE below), which is
#                -1 `logos_00_bc_admit_*`
#                and +1 `logos_06_diagnostics_fail_*`: net 0 on ALL, and -1 on both
#                NOIMPORTED and TIERCOMMIT, because the admit-shelf test carries
#                `tier_commit` and NOT the `imported` label while the fail-shelf one
#                is the other way round. So ALL +8, NOIMPORTED +7, TIERCOMMIT -1.
#                Re-derived by direct listing, not by adding: ls
#                tests/logos/pass/*.logos -> 3055 (+5), ls tests/logos/fail/*.logos
#                +3. bc_admits `# TOTAL` 85 -> 84; soundness_queue unchanged at 85.
# 2026-09-12b (RPIT BOUND — the declared `-> impl Trait` return bound is now
#                checked against the hidden concrete type; bc_admits row
#                borrow-immutable-upvar-mutation-impl-trait CLOSED).
#                TEN new native fixtures: FIVE pass halves
#                bc_rpitbound_{kind_mut,kind_move,trait,sig_arity}_admit and
#                bc_rpitbound_hidden_typaram_admit (the DEFERRAL guard), and FIVE
#                fail halves bc_rpitbound_{kind_mut,kind_move,trait_unimpl,
#                trait_uncalled,sig_arity}_refuse. The closed row's own program
#                MOVED to tests/imported/fail/borrowck/ (the old admit-shelf path
#                is declared RENAMED-FIXTURE below): -1 `logos_00_bc_admit_*`,
#                +1 `logos_06_diagnostics_fail_*` — net 0 on ALL and -1 on both
#                NOIMPORTED and TIERCOMMIT, by the same label asymmetry the
#                2026-09-12f note one block down derives. So ALL +10,
#                NOIMPORTED +9, TIERCOMMIT -1, and that is what the gate
#                measured before the pin was touched.
#                Re-derived by direct listing, not by adding: ls
#                tests/logos/pass/*.logos -> 3060 (+5), ls
#                tests/logos/fail/*.logos +5. bc_admits `# TOTAL` 84 -> 83;
#                soundness_queue 85 -> 87 (two rows OPENED, no row closed).
# 2026-09-12i (LOOP BACK-EDGE LOAN RETIREMENT — a mut loan raised at point P
#                inside a loop body is no longer retired by a holder last-use at
#                a point Q with body_first <= Q < P, because the back edge makes
#                Q LATER than P; and the pass-1 re-home in pop_scope is ungated
#                for MUT loans. bc_admits row borrowck-lend-flow-loop CLOSED).
#                FOUR new native fixtures: THREE pass halves
#                bc_backedge_reassign_holder_admit (the closed row's own program
#                with one line deleted), bc_backedge_field_use_below_raise_admit
#                (the Q>P control at the FIELD site) and
#                bc_backedge_two_holders_admit (a legal program the BASE binary
#                refused and this change ADMITS), and ONE fail half
#                bc_backedge_field_lend_flow_refuse — the only carrier the second
#                member of the class has, since that site fired ZERO times across
#                the whole acceptance population and four times here.
#                The closed row's own program MOVED to
#                tests/imported/fail/borrowck/ (declared RENAMED-FIXTURE below):
#                -1 `logos_00_bc_admit_*`, +1 `logos_06_diagnostics_fail_*` — net
#                0 on ALL and -1 on both NOIMPORTED and TIERCOMMIT, the same
#                label asymmetry the 2026-09-12b block above derives. So ALL +4,
#                NOIMPORTED +3 (+4 native, -1 for the admit test), TIERCOMMIT -1,
#                and that is what the gate measured before the pin was touched.
#                Re-derived by direct listing, not by adding: ls
#                tests/logos/pass/*.logos -> 3063 (+3), ls
#                tests/logos/fail/*.logos +1. bc_admits `# TOTAL` 82 -> 81;
#                soundness_queue 89 -> 91 (two rows OPENED by this round's own
#                counter-example battery — both PRE-EXISTING over-refusals that
#                reproduce on the base binary — and no row closed).
# 2026-09-12k (uninitborrow — the definite-assignment class landing). Re-derived
#                by direct listing, not by adding: ls tests/logos/pass/*.logos
#                -> 3069 (+6), ls tests/logos/fail/*.logos +5, plus the closed
#                row's program moved tests/imported/admit/moves ->
#                tests/imported/fail/moves (registry-neutral in ALL, +1 in the
#                fail shelf). bc_admits `# TOTAL` 81 -> 80; soundness_queue
#                91 -> 92 (ONE row OPENED, loop_init_before_break_refuses, a
#                PRE-EXISTING over-refusal that reproduces on the base binary).
#                tier_commit 139 -> 138 was already the measured value before
#                this round; it is re-pinned here by direct measurement.
# 2026-09-12n (bcdoor — the operand-position `&<temporary>` minting-site class
#                landing). ALL 9646 -> 9652 (+6: the three native PAIRS
#                bc_bcdoor_{fnptr,closure,argborrow}_{admit,refuse}).
#                NOIMPORTED 5164 -> 5169 (+6 native, -1: the closed row's own
#                `logos_00_bc_admit_lifetimes_temporary-lifetime-extension-tuple-
#                ctor` retires as its program moves tests/imported/admit/lifetimes
#                -> tests/imported/fail/lifetimes, registry-neutral in ALL).
#                TIERCOMMIT 138 -> 137 is that same retired admit test, and it is
#                the delta PREDICTED before the cut. bc_admits `# TOTAL` 80 -> 79;
#                soundness_queue unchanged at 92, gate rc 0.
# 2026-09-12r (escroot — call-result region instantiation + the let door that sees
#                a local borrow + the out-param escape walk made call-aware and
#                deref-honest). PREDICTED before the cut, then measured by the gate
#                before the pin was touched: SIX native PAIRS —
#                bc_escroot_call_result_{static,escape},
#                bc_escroot_{ref_local_index,local_array_index},
#                bc_letbind_call_{param,local}_named, bc_letbind_temp_{anon,named},
#                bc_static_call_{callee_region_instantiated,result_let_static},
#                bc_method_call_{fn_binder_instantiated,result_let_static} — ALL +12.
#                THREE closed rows' programs MOVE tests/imported/admit ->
#                tests/imported/fail (method-ufcs-inherent-3, method-ufcs-inherent-4,
#                regions-free-region-ordering-caller1; declared RENAMED-FIXTURE below):
#                registry-neutral in ALL, -3 `logos_00_bc_admit_*` in NOIMPORTED and
#                TIERCOMMIT. So ALL 9652 -> 9664, NOIMPORTED 5169 -> 5178, TIERCOMMIT
#                137 -> 134. Re-derived by direct listing: ls tests/logos/pass/*.logos
#                3072 -> 3078 (+6), ls tests/logos/fail/*.logos 1272 -> 1278 (+6). bc_admits `# TOTAL` 79 -> 76;
#                soundness_queue 94 -> 100 (two rows CLOSED, eight OPENED — every one a
#                neighbour of this class rowed with its reason, or a defect the
#                counter-example battery found that reproduces on the base binary).
# 2026-09-13b (selfregion-land — an impl header's `'_` is a NAMED impl binder at every
#                site that builds `Self` from the header, the BODY `Self` carries the
#                header's regions, and a value SPELLED `Self` (struct literal, `Self::V(..)`,
#                `Self::V { .. }`, unit `Self::V`) is checked against / typed as Self).
#                PREDICTED before the cut, then measured by the gate before the pin was
#                touched: ELEVEN native PAIRS + ONE pass-only half, all bc_selfregion_* —
#                +23. TWO closed rows' programs MOVE tests/imported/admit/nll ->
#                tests/imported/fail/nll (issue-55394--b, issue-98170; declared
#                RENAMED-FIXTURE below): registry-neutral in ALL, -2 `logos_00_bc_admit_*`
#                in NOIMPORTED and TIERCOMMIT. So ALL 9664 -> 9687, NOIMPORTED 5178 -> 5199,
#                TIERCOMMIT 134 -> 132 — measured digit for digit. bc_admits `# TOTAL`
#                76 -> 74; soundness_queue 104 -> 105 (one row OPENED, a battery find that
#                reproduces on the base binary; none closed).
# 2026-09-13d (staticdemand — a static item's elided regions are 'static at every write to a
#                `static mut` (bare, place, tuple/array), and a callee's `'x: 'static` is asked at
#                every call site that holds the callee's where-clause: exact, overload/deferred,
#                generic, method, trait-bound method, `dyn` method, `T::f`).
#                FOURTEEN native PAIRS, all bc_staticdemand_* — +28. TWO closed rows' programs MOVE
#                tests/imported/admit -> tests/imported/fail (issue-69114-static-mut-ty,
#                regions-static-bound; declared RENAMED-FIXTURE below): registry-neutral in ALL,
#                -2 `logos_00_bc_admit_*` in NOIMPORTED and TIERCOMMIT. So ALL 9687 -> 9715,
#                NOIMPORTED 5199 -> 5225, TIERCOMMIT 132 -> 130 — measured by `ctest -N` on the
#                re-globbed build before this pin was touched. bc_admits `# TOTAL` 74 -> 72;
#                soundness_queue 108 -> 117 (nine rows OPENED, none closed).
# 2026-09-13f (declarrivalland — three declaration checks now asked at every arrival: a where SUBJECT resolves at every
#                fn/impl/trait-method arrival (the add-fallback deleted), a value path's LIFETIME turbofish is counted at
#                the enum ctor / struct literal / unit variant, an impl item's REGIONS are compared with the trait's at the
#                associated const and the method return).
#                EIGHT native PAIRS, all bc_declarrival_* — +16. THREE closed rows' programs MOVE
#                tests/imported/admit -> tests/imported/fail (outlives-with-missing, constructor-lifetime-early-binding-error,
#                trait-associated-constant; declared RENAMED-FIXTURE below): registry-neutral in ALL, -3 `logos_00_bc_admit_*`
#                in NOIMPORTED and TIERCOMMIT. So ALL 9715 -> 9731, NOIMPORTED 5225 -> 5238, TIERCOMMIT 130 -> 127 — measured
#                by `ctest -N` on the re-globbed build before this pin was touched. bc_admits `# TOTAL` 72 -> 69;
#                soundness_queue 122 -> 125 (three rows OPENED, none closed).
# 2026-09-14b (ptrcoerceland — a cross-kind coercion is asked the rule of the kind it lands in at a strict site, and a
#                Vec store's explicit `&mut v` receiver is rooted). THIRTEEN native PAIRS (bc_ptrcoerce_*, bc_vecstore_*)
#                plus TWO pass pins (bc_ptrcoerce_generic_struct_pointee_admit, bc_ptrcoerce_elided_mutptr_admit) — +28.
#                TWO closed rows' programs MOVE tests/imported/admit -> tests/imported/fail (type-check-pointer-coercions,
#                borrowck-loan-vec-content; declared RENAMED-FIXTURE below): registry-neutral in ALL, -2
#                `logos_00_bc_admit_*` in NOIMPORTED and TIERCOMMIT. So ALL 9731 -> 9759, NOIMPORTED 5238 -> 5264,
#                TIERCOMMIT 127 -> 125 — PREDICTED, then measured by `ctest -N` on the re-globbed build before this pin
#                was touched. bc_admits `# TOTAL` 69 -> 67; soundness_queue 130 -> 144 (fourteen rows OPENED, none closed).
# 2026-09-14d (meetoblland — a region binder offered two or more regions is instantiated at a meet token that keeps
#                them; the pairing walks read enum aggregate, fat-pointer and raw-pointer regions). TWELVE native PAIRS (bc_meet_*) — +24. TWO closed rows' programs MOVE tests/imported/admit ->
#                tests/imported/fail (regions-creating-enums3, regions-glb-free-free--glb-free-free; declared RENAMED-FIXTURE
#                below): registry-neutral in ALL, -2 `logos_00_bc_admit_*` in NOIMPORTED and TIERCOMMIT. So ALL 9759 -> 9783,
#                NOIMPORTED 5264 -> 5286, TIERCOMMIT 125 -> 123 — PREDICTED, then measured by `ctest -N` on the re-globbed
#                build before this pin was touched. bc_admits `# TOTAL` 67 -> 65; soundness_queue 149 -> 153 (four rows
#                OPENED, none closed).
# 2026-09-14f (thrurefland — an overwrite of a place skips a field loan behind a reference inside it; a comparison on
#                pointer-like operands needs a common type). THIRTEEN native PAIRS (bc_thruref_* / bc_ptrcmp_*, the two
#                closed queue programs landing as bc_thruref_assign_ref_local_admit / bc_thruref_place_retarget_row_admit
#                and two refuse-only halves among them) — +26. ONE closed row's program MOVES tests/imported/admit ->
#                tests/imported/fail (type-check-pointer-comparisons; declared RENAMED-FIXTURE below): registry-neutral in
#                ALL, -1 `logos_00_bc_admit_*` in NOIMPORTED and TIERCOMMIT. So ALL 9783 -> 9809, NOIMPORTED 5286 -> 5311,
#                TIERCOMMIT 123 -> 122 — PREDICTED, then measured by `ctest -N` on the re-globbed build before this pin
#                was touched. bc_admits `# TOTAL` 65 -> 64; soundness_queue 161 -> 164 (two rows CLOSED, five OPENED).
# 2026-09-14h (harvest — the hand batteries of 43 earlier rounds, snapshot + committed src/compiler/probes, manifest
#                src/compiler/probes/2026-09-14h-harvest/MANIFEST.tsv). 184 native pass fixtures bc_<round>_hb_<id>_admit and
#                180 native fail fixtures bc_<round>_hb_<id>_refuse, no pairs, no moves — +364, all native, none tier_commit.
#                So ALL 9809 -> 10173, NOIMPORTED 5311 -> 5675, TIERCOMMIT 122 -> 122 — PREDICTED, then measured by `ctest -N`
#                on the re-globbed build before this pin was touched. bc_admits `# TOTAL` 64 unchanged; soundness_queue 164 -> 165
#                (one row OPENED, none closed).
# 2026-09-14i (harvest 2 — the hand batteries of rounds 2026-09-14e-thruref and 2026-09-14f-thrurefland, second snapshot
#                /home/logos/sandbox/hand-harvest-2026-09-14b, manifest src/compiler/probes/2026-09-14i-harvest2/MANIFEST.tsv).
#                33 native pass fixtures bc_0914{e_thruref,f_thrurefland}_hb_<id>_admit and 41 native fail fixtures
#                bc_0914{e_thruref,f_thrurefland}_hb_<id>_refuse, no pairs, no moves — +74, all native, none tier_commit.
#                So ALL 10173 -> 10247, NOIMPORTED 5675 -> 5749, TIERCOMMIT 122 -> 122 — PREDICTED, then measured by `ctest -N`
#                on the re-globbed build before this pin was touched. bc_admits `# TOTAL` 64 unchanged; soundness_queue 165 -> 167
#                (two rows OPENED, none closed); unrowed_backlog 15 -> 16.
# 2026-09-14k (fnptrbinderland — a fn value's own regions carried by its type; bc_admits issue-54124 and issue-101280 CLOSED,
#                soundness_queue fnptr_elided_param_{let_from_named,return_from_named,nested_option}_admits,
#                fnptr_item_named_binder_vs_fnptr_type_refused and fnptr_hrtb_sub_binder_to_named_return_refused CLOSED). 17 native pass
#                fixtures (7 bc_fnptrbind_*_admit halves + 10 bc_0914k_fnptrbinderland_hb_<id>_admit), 10 native fail fixtures (5
#                bc_fnptrbind_*_refuse halves + 5 bc_0914k_fnptrbinderland_hb_<id>_refuse), and two ports moved tests/imported/admit ->
#                tests/imported/fail (their logos_00_bc_admit_* tests, tier_commit and not imported-labelled, leave; two imported fail
#                tests join). So ALL 10260 -> 10287 (+17 +10 +2 -2), NOIMPORTED 5762 -> 5787 (+17 +10 -2), TIERCOMMIT 122 -> 120 (-2)
#                — measured by `ctest -N` on the re-globbed build 0230e503bd682184 before this pin was touched. bc_admits `# TOTAL`
#                64 -> 62; soundness_queue 176 -> 172 (five rows CLOSED, one OPENED).
# 2026-09-14m (storeedge-land — a stored value with no `&mut` in it makes the destination a holder, not an alias; bc_admits
#                buffer-reuse-pattern-issue-147694 CLOSED, soundness_queue vec_push_after_outer_push_store_rehomed_{admits,refused} and
#                setter_field_store_after_outer_set_rehomed_{admits,refused} CLOSED). 6 native pass fixtures (3 bc_storeedge_*_admit halves
#                + 3 bc_0914m_storeedgeland_hb_<id>_admit), 13 native fail fixtures (2 bc_storeedge_*_refuse halves + 11
#                bc_0914m_storeedgeland_hb_<id>_refuse), and one port moved tests/imported/admit -> tests/imported/fail (its
#                logos_00_bc_admit_* test, tier_commit and not imported-labelled, leaves; one imported fail test joins). So ALL
#                10287 -> 10306 (+6 +13 +1 -1), NOIMPORTED 5787 -> 5805 (+6 +13 -1), TIERCOMMIT 120 -> 119 (-1) — PREDICTED, then
#                measured by `ctest -N` on the re-globbed build b54c1160ae8e4066 before this pin was touched. bc_admits `# TOTAL`
#                62 -> 61; soundness_queue 183 -> 185 (four rows CLOSED, six OPENED).
# 2026-09-14o (autoreffund — an auto-borrowed operand's temporary is owned by the temp scope and initialised where the operand is
#                evaluated; soundness_queue's eight autoref rows CLOSED, bc_admits issue-36082 CLOSED). 53 native pass fixtures (8
#                bc_autoreffund_*_admit row programs + 45 bc_0914o_autoreffund_hb_<id>_admit), 2 native fail fixtures
#                (bc_0914o_autoreffund_hb_{i03,i04}_refuse), and one port moved tests/imported/admit -> tests/imported/fail (its
#                logos_00_bc_admit_* test, tier_commit and not imported-labelled, leaves; one imported fail test joins). So ALL
#                10306 -> 10361 (+53 +2 +1 -1), NOIMPORTED 5805 -> 5859 (+53 +2 -1), TIERCOMMIT 119 -> 118 (-1) — PREDICTED
#                (src/compiler/probes/2026-09-14o-autoreffund/PREDICTIONS.txt), then measured by the gate on the re-globbed build
#                0e7b5f11a0939689 before this pin was touched. bc_admits `# TOTAL` 61 -> 60; soundness_queue 194 -> 191 (eight rows
#                CLOSED, five OPENED).
# 2026-09-15 (shadowslot landing — a drop resolves its binding by SLOT and a shadowed binding keeps its name-keyed records;
#                soundness_queue eight shadow rows CLOSED, four OPENED). 86 native pass fixtures (8 bc_shadowslot_*_admit row
#                programs + 33 bc_0914p_shadowslot_hb_<id>_admit + 45 bc_0915_shadowland_hb_<id>_admit), no fail fixture, no port
#                moved. So ALL 10361 -> 10447 (+86), NOIMPORTED 5859 -> 5945 (+86), TIERCOMMIT 118 -> 118 — PREDICTED 10447 / 5945 /
#                118 (src/compiler/probes/2026-09-14p-shadowslot/LAND_PREDICTIONS_V2.txt), then measured by the gate on the
#                re-globbed build 854d99ae9a2e2fbd before this pin was touched. soundness_queue 197 -> 193.
# 2026-09-15b (refeqland — a comparison of two references compares THROUGH them in sema lower_binop; soundness_queue rows
#                nested_ref_eq / ref_struct_eq / ref_pair_aggregate_eq / generic_ref_typevar_eq / ref_pair_ordering CLOSED, five
#                OPENED). 57 native pass fixtures (5 bc_refeqland_*_admit row programs + 25 bc_0915a_refeq_hb_<id>_admit + 27
#                bc_0915b_refeqland_hb_<id>_admit), no fail fixture, no port moved. So ALL 10447 -> 10504 (+57), NOIMPORTED
#                5945 -> 6002 (+57), TIERCOMMIT 118 -> 118 — PREDICTED 10504 / 6002 / 118
#                (src/compiler/probes/2026-09-15a-refeq/LAND_PREDICTIONS.txt), then measured by `ctest -N` on the re-globbed
#                build 0fb613dc74481394 before this pin was touched. soundness_queue 200 -> 200.
# 2026-09-15c (argref PRICING — `&<reference binding>` one level short; no compiler change lands, soundness_queue 200 -> 211).
#                4 native pass fixtures (bc_0915c_argref_hb_{a09,a24,b02,b03}_admit, legal programs that refuted argrefpos /
#                argrefneg), no fail fixture, no port moved. So ALL 10504 -> 10508 (+4), NOIMPORTED 6002 -> 6006 (+4), TIERCOMMIT
#                118 -> 118 — measured by `ctest -N` on the re-globbed build 0fb613dc74481394 before this pin was touched.
# 2026-09-15d (argrefland — `&<reference binding>` is the binding's address; a `&`-pattern chain loads to its core; soundness_queue
#                211 -> 209). 92 native pass fixtures: the six closed rows' programs (bc_argrefland_*_admit) and 86 hand-battery
#                programs whose verdict moved base -> landed (bc_0915d_argrefland_hb_<id>_admit); no fail fixture, no port moved. So
#                ALL 10508 -> 10600 (+92), NOIMPORTED 6006 -> 6098 (+92), TIERCOMMIT 118 -> 118 — measured by `ctest -N` on the
#                re-globbed build 306d961fdb8b20b2 43 before this pin was touched, and again on the landed build 72c2afc955f79321 43 (same counts).
# 2026-09-15e (the soundness queue's rows become ctest tests — one `logos_00_squeue_<id>` per program under
#                tests/soundness/open/, `soundness_queue_gate.sh --one <id>`; `logos_00_soundness_queue` keeps only the roster,
#                `--roster`). No fixture added or moved. 209 rows = 209 new tests, each labelled tier_commit like the bc ledger's
#                logos_00_bc_admit_*. So ALL 10600 -> 10809 (+209), NOIMPORTED 6098 -> 6307 (+209), TIERCOMMIT 118 -> 327 (+209)
#                — PREDICTED 10809 / 6307 / 327 before reconfiguring, then measured by `ctest -N` on the reconfigured build.
#                ⚠ From now on every soundness_queue row opened or closed moves all three numbers by one, as a bc_admits row does.
# 2026-09-15f (consume PRICING — a by-value operand placed into a consuming node is not marked moved; no compiler change lands,
#                soundness_queue 209 -> 219). 10 queue rows opened (10 new logos_00_squeue_<id> tests, each tier_commit) and 4 native fail
#                fixtures (bc_0915e_consume_hb_x0{1,2,3,4}_refuse, the sentence prediction the pricing refuted), no pass fixture, no port
#                moved. So ALL 10809 -> 10823 (+14), NOIMPORTED 6307 -> 6321 (+14), TIERCOMMIT 327 -> 337 (+10) — PREDICTED before the
#                re-glob, then measured by `ctest -N` on the rebuilt, re-globbed build 7eb6735b16576c45 43 before this pin was touched.
# 2026-09-15g (consumeland LANDING — the operator half of consumex: a by-value operator / *Assign operand is marked moved;
#                soundness_queue 219 -> 221). 1 queue row closed (byvalue_operator_operand_not_moved_double_drop, its program moved to
#                pass/bc_0915f_consumeland_operator_operands_moved_admit) and 3 opened (aggregate_literal_temp_place_base_never_dropped_run,
#                match_expr_array_pattern_segfaults_run, operator_trait_rhs_type_param_refused): tier_commit +3 -1. Native fixtures: 44 pass
#                (the closed row's program + 43 hand-battery programs bc_0915f_consumeland_hb_*_admit) and 3 fail (the closed row's twin
#                bc_0915f_consumeland_operator_operands_moved_refuse, bc_0915f_consumeland_hb_i0{2,3}_refuse), none tier_commit. So
#                ALL 10823 -> 10872 (+49), NOIMPORTED 6321 -> 6370 (+49), TIERCOMMIT 337 -> 339 (+2) — PREDICTED before the re-glob, then
#                measured by `ctest -N` on the re-globbed build before this pin was touched.
# 2026-09-15h (rustcaudit — every soundness_queue row whose legality rested on a READING checked with rustc 1.98.1; no compiler
#                change; soundness_queue 221 -> 221). 2 queue rows closed as CONTRADICTED (vec_index_store_len_in_index_refused,
#                struct_lit_field_invariant_region_static_refused: their programs moved to fail/bc_0915f_rustcaudit_*_refuse) and 2 opened
#                (boxdyn_mut_explicit_deref_arg_no_vtable, struct_lit_mutref_field_unannotated_static_borrow_refused): tier_commit +2 -2.
#                2 more rows were reclassified tier 3 -> 4 in place (no test added or removed). Native fixtures: 2 fail (the moved programs)
#                and 4 pass (bc_0915f_rustcaudit_*_admit), none tier_commit. So ALL 10872 -> 10878 (+6), NOIMPORTED 6370 -> 6376 (+6),
#                TIERCOMMIT 339 -> 339 — PREDICTED before the re-glob, then measured by `ctest -N` on the re-globbed build.
# 2026-09-15i (aggtemp PRICING — the temporary-owner door for a place-base receiver and the array rows in series behind it; no compiler
#                change, soundness_queue 221 -> 231). 10 queue rows OPENED and none closed (extended_field_base_temp_dropped_at_let_end_run,
#                array_len_builtin_discards_receiver_run, foreach_array_rvalue_elements_never_dropped_run,
#                fnptr_field_call_on_temporary_never_dropped_run, fru_temporary_base_unmoved_field_never_dropped_run,
#                array_repeat_rvalue_noncopy_len3_admits, call_result_index_projection_invalid_mlir_refused,
#                nested_array_literal_index_initializer_lost_refused, ifexpr_arm_extended_field_borrow_refused,
#                array_temp_elem_field_store_refused): each is its own ctest test, all tier_commit, so +10 / +10 / +10. Native fixtures:
#                3 pass (bc_0915g_aggtemp_hb_b0{1,2,3}_admit, the hand programs that REFUTED the arms), none tier_commit. So
#                ALL 10878 -> 10891 (+13), NOIMPORTED 6376 -> 6389 (+13), TIERCOMMIT 339 -> 349 (+10) — PREDICTED before the re-glob,
#                then measured by `ctest -N` on the re-globbed build before this pin was touched.
# 2026-09-15j (aggtemp LANDING — a fresh move-type rvalue in a place-base position owns its temporary, an extending borrow's
#                place chain owns it to the end of the BLOCK, and an array / repeat literal CONSUMES its operands except as a
#                for-each iterable; soundness_queue 231 -> 220). 11 queue rows CLOSED and none opened, so 11 logos_00_squeue_<id>
#                tests (all tier_commit) go away; their programs land as 9 pass and 2 fail native fixtures, plus 12 pass hand-battery
#                fixtures bc_0915g_aggtemp_hb_g*_admit (none tier_commit). So ALL 10891 -> 10903 (+23 -11), NOIMPORTED 6389 -> 6401
#                (+23 -11), TIERCOMMIT 349 -> 338 (-11) — PREDICTED before the re-glob, then measured by `ctest -N` on the re-globbed
#                build d8d756468efca2d6 43 before this pin was touched.
# 2026-09-16f (atbind LANDING — a match binder over an OWNED aggregate place binds through bind_name_at_slot at all FOUR
#                sites, so the shape is recorded and `y.field` GEPs the real place; soundness_queue 227 -> 230). TWO queue rows
#                CLOSED (at_binding_aggregate_segfaults_run, at_binding_by_value_never_dropped) and FIVE OPENED
#                (at_binding_or_subpattern_enum_segfaults_run, at_binding_outer_and_inner_partial_move_admits,
#                at_binding_nested_field_partial_move_admits, let_at_binding_struct_pattern_moved_variable_refused,
#                variant_payload_nested_at_pattern_refused), so logos_00_squeue_* goes 227 -> 230, all tier_commit: +3.
#                Native fixtures: 11 pass (the 2 closed rows' programs + 9 hand-battery programs that caught something),
#                none tier_commit. So ALL 10939 -> 10953 (+14), NOIMPORTED 6437 -> 6451 (+14), TIERCOMMIT 345 -> 348 (+3)
#                — PREDICTED before the re-glob from the row/fixture counts, then MEASURED by `ctest -N` on the re-globbed
#                build 26f0fdf8f299ee7a 43 before this pin was touched.
# 2026-09-16n (arrstore2 LANDING — the array place write's two guards are doors in SERIES; both ask
#                store_loans_die_in_stmt_ now, the second scoped to the store's own LHS; soundness_queue 234 -> 233).
#                TWO queue rows CLOSED (array_store_value_reads_loan_refused, array_index_store_index_reads_loan_refused)
#                and ONE OPENED (array_field_store_value_reads_field_loan_refused, the struct-FIELD spelling, rowed with
#                its reason), so logos_00_squeue_* goes 234 -> 233, all tier_commit: -1. Native fixtures: 7 pass (the 2
#                closed rows' programs + 5 hand-battery programs whose verdict MOVED base(refused) -> landed(compiles and
#                RUNS exit 0)) and 2 fail (the abuse-direction twins x02/x04, rustc E0506), none tier_commit. So
#                ALL 10988 -> 10996 (+9 -1), NOIMPORTED 6486 -> 6494 (+9 -1), TIERCOMMIT 352 -> 351 (-1) — PREDICTED
#                here from the row/fixture counts, then MEASURED by `ctest -N` on the re-globbed build before this pin
#                was touched.
# 2026-09-16p-tupdoor: one tier-3 squeue row CLOSED (match_tuple_door_nested_struct_binds_nothing) and
#                ONE OPENED at the same door (match_tuple_door_nested_slice_binds_nothing, REASON 1, no
#                carrier in pat_bind), so logos_00_squeue_* stays 233 and tier_commit is UNCHANGED.
#                Native fixtures: 4 pass (the closed row's program + 3 hand-battery programs whose
#                verdict MOVED base(refused "undefined variable") -> landed(compiles and RUNS with the
#                right stdout)) and 1 fail (the abuse twin x02, rustc E0507, which the wide arm ADMITTED
#                and the landed byval_ extension refuses). So ALL 10996 -> 11001 (+5), NOIMPORTED
#                6494 -> 6499 (+5), TIERCOMMIT 351 -> 351 (0) — MEASURED by `ctest -N` on the re-globbed
#                build before this pin was touched.
#                ALL 11001 -> 11003 (+2), NOIMPORTED 6499 -> 6501 (+2), TIERCOMMIT 351 -> 353 (+2) — 2026-09-17b-ptrmentionland
#                opens TWO soundness_queue rows and lands NO fixture (its candidate arm was refuted in the abuse direction and
#                reverted, so no pass/fail program joined the corpus). Each row is its own ctest test logos_00_squeue_<id>, native
#                and in tier_commit, so all three registries move by exactly the row count. RE-DERIVED BY `ctest -N` THREE WAYS
#                after a reconfigure, not by adding to the previous line; the pass-fixture population pin is UNMOVED at 3835.
#                ALL 11014 -> 11020 (+6), NOIMPORTED 6512 -> 6518 (+6), TIERCOMMIT 355 -> 354 (-1) — 2026-09-17f-refpatland
#                lands SEVEN fixtures (3 pass, 4 fail) and DELETES one soundness_queue row. ⚠ THE PREDICTION WAS +6 ON ALL
#                THREE AND TIERCOMMIT REFUTED IT: the new pass/fail fixtures are NOT in tier_commit, while the removed row's
#                logos_00_squeue_<id> test WAS, so tier_commit moves by -1 alone. RE-DERIVED BY `ctest -N` THREE WAYS after a
#                reconfigure, not by adding to the previous line.
#                ALL 11063 -> 11072 (+9), NOIMPORTED 6561 -> 6570 (+9), TIERCOMMIT 353 -> 354 (+1) — 2026-09-17p-ordcmpland
#                lands EIGHT fixtures (5 pass, 3 fail), DELETES one soundness_queue row (tier 3) and OPENS one (tier 1), so the
#                closed row's logos_00_squeue_<id> test cancels against ONE of the two opened, so the net of the three row edits is +1 in all three registries and the eight fixtures move ALL / NOIMPORTED only. The
#                new pass/fail fixtures are NOT in tier_commit (17f measured that), which is why TIERCOMMIT is unmoved at 353
#                even though a row opened and a row closed. RE-DERIVED BY `ctest -N` THREE WAYS on the rebuilt tree, not by
#                adding to the previous line.
#                ALL 11072 -> 11075 (+3), NOIMPORTED 6570 -> 6573 (+3), TIERCOMMIT 354 -> 354 (0) — 2026-09-17q-byvalparam lands
#                THREE fixtures (2 pass, 1 fail) and edits NO soundness_queue row, so all three move together and TIERCOMMIT is
#                unmoved: the new pass/fail fixtures are not in tier_commit. RE-DERIVED BY `ctest -N` THREE WAYS after a
#                reconfigure, not by adding to the previous line.
#                ALL 11075 -> 11076 (+1), NOIMPORTED 6573 -> 6574 (+1), TIERCOMMIT 354 -> 354 (0) — 2026-09-17-adr0027s1 lands
#                ONE pass fixture (writ_row_format, the ADR 0027 S1 WRow format+popcount fixture) and NO fail fixture, and edits
#                no soundness_queue row, so ALL and NOIMPORTED move together by one and TIERCOMMIT is unmoved: a new pass fixture
#                is not in tier_commit. RE-DERIVED BY the gate's own three-way `ctest -N` measurement on the reconfigured tree,
#                not by adding to the previous line.
#                ALL 11076 -> 11077 (+1), NOIMPORTED 6574 -> 6575 (+1), TIERCOMMIT 354 -> 355 (+1) — 2026-09-17-ledger-sync adds a gate
#                ONE test, `logos_00_ledger_sync`, labelled "logos;lint;suite_lint;tier_commit". It is NOT imported and it IS in
#                tier_commit, so unlike the S1 pass fixture above — which moved ALL and NOIMPORTED but left TIERCOMMIT alone — all
#                THREE move together by one. RE-DERIVED FROM THE GATE'S OWN MEASUREMENT (it printed measured 11077/6575/355 on the
#                reconfigured tree), not by adding one to the previous line.
#                ALL 11077 -> 11080 (+3), NOIMPORTED 6575 -> 6578 (+3), TIERCOMMIT 355 -> 355 (0) — 2026-09-18-adr0027s3 lands
#                THREE FIXTURES ADDED, NOT EDITED: pass/writ_row_view, pass/bc_row_ref_return_admit,
#                fail/bc_row_ref_return_dangle. TIERCOMMIT does not move — none of the three is tier_commit.
#                RE-DERIVED FROM THE GATE'S OWN MEASUREMENT (it printed measured 11080/6578/355), never by adding 3.
#                ⚠ The gate was run TWICE: the first run measured 11079/6577 because `writ_row_view` was created in the
#                same call that launched the rebuild, so the CONFIGURE_DEPENDS glob had not yet seen it and ctest did not
#                register it. Pinning that first triple would have pinned a corpus MISSING one of this round's own tests.
#                ALL 11080 -> 11082 (+2), NOIMPORTED 6578 -> 6580 (+2), TIERCOMMIT 355 -> 355 (0) — 2026-09-18-static-storage lands
#                TWO PASS FIXTURES ADDED: pass/static_aggregate_storage_O0 and pass/static_aggregate_storage_O2 — the
#                -O0 and -O2 halves of #343 (a struct/tuple `static` was declared `ptr` and memcpy'd its real size into
#                that 8-byte global). They are ONE program at two optimisation levels; the `_O2` suffix dispatches the
#                flag in logos_pass_extra_args. TIERCOMMIT does not move — neither is tier_commit.
#                RE-DERIVED FROM THE GATE'S OWN MEASUREMENT (it printed measured 11082/6580/355), never by adding 2.
#                ALL 11082 -> 11084 (+2), NOIMPORTED 6580 -> 6582 (+2), TIERCOMMIT 355 -> 355 (0) — 2026-09-18-array-order lands
#                TWO FIXTURES ADDED for #377: fail/array_relational_refused (sema now refuses `<` on an aggregate the
#                lowering cannot order — it used to reach mlir-gen and crash the MLIR verifier with an `!llvm.ptr`
#                operand on `arith.cmpi`) and pass/array_relational_admitted (its twin: the seven shapes that MUST keep
#                working — scalars, array `==`/`!=`, all-primitive tuples, `&i32`, C-like enums, `str`, a struct with
#                `lt`). TIERCOMMIT does not move — neither is tier_commit.
#                RE-DERIVED FROM THE GATE'S OWN MEASUREMENT (it printed measured 11084/6582/355), never by adding 2.
#                ALL 11084 -> 11086 (+2), NOIMPORTED 6582 -> 6584 (+2), TIERCOMMIT 355 -> 355 (0) — 2026-09-18-struct-operator
#                TWO FIXTURES ADDED for #427: fail/struct_relational_no_impl_refused (sema now refuses an operator whose
#                method the type never implements, instead of letting mono fabricate a call the MLIR verifier rejects) and
#                pass/struct_relational_impl_admitted (the ADMIT twin). RE-DERIVED FROM THE GATE'S OWN PRINTED MEASUREMENT
#                (it printed measured 11086/6584/355), never by adding 2 to the previous pin.
#                ALL 11086 -> 11089 (+3), NOIMPORTED 6584 -> 6587 (+3), TIERCOMMIT 354 -> 354 (0) — 2026-09-18-partial-cmp-return
#                THREE FIXTURES ADDED for #430 + #432 (one refusal closes both halves of one hole): 
#                fail/partial_cmp_non_ordering_return_refused (the LOUD half — `partial_cmp -> i32` derived the comparison
#                method name from an empty `enum_name()` and emitted `__is_lt`, a callee with no type prefix, which the MLIR
#                verifier rejected), fail/partial_cmp_option_foreign_payload_refused (the SILENT half — `-> Option<Verdict>`
#                compiled clean and ANSWERED WRONG, because the unresolved bare helper name was bound by ffo_canonical to
#                stdlib's `cmp_opt_is_lt(Option<Ordering>)`), and pass/partial_cmp_ordering_forms_admitted (the ADMIT twin).
#                RE-DERIVED FROM THE GATE'S OWN PRINTED MEASUREMENT (it printed measured 11089/6587/354), never by adding 3.
#                TIERCOMMIT 355 -> 354 (-1), ALL and NOIMPORTED UNMOVED at 11086/6584 — 2026-09-18-squeue-271-retire.
#                SOUNDNESS ROW ref_pair_eq_without_impl_admits RETIRED (#271, closed by #427's refusal): its program left
#                tests/soundness/open/ (a tier_commit test, hence the -1) and its successor landed as
#                fail/struct_ref_pair_eq_without_impl_refused, which registers in the DIAGNOSTICS tier — so the two outer
#                columns cancel to zero and only the tier_commit column moves. RE-DERIVED FROM THE GATE'S OWN PRINTED
#                MEASUREMENT (it printed measured 11086/6584/354). ⚠ MY ARITHMETIC PREDICTION (+1 to ALL) WAS WRONG and the
#                gate said so; the earlier green on this pin was read BEFORE the glob reconfigure and was measured over a
#                stale ctest registration, so it was not a verdict at all.
#                TIERCOMMIT 354 -> 353 (-1), ALL and NOIMPORTED UNMOVED at 11089/6587 — 2026-09-19-diag-legibility.
#                SOUNDNESS ROW generic_enum_type_printed_without_args RETIRED (#151, closed by #433's legibility fix):
#                its program left tests/soundness/open/ (a tier_commit test, hence the -1) and its successor landed as
#                fail/generic_enum_type_printed_with_args, which registers in the DIAGNOSTICS tier — so the two outer
#                columns cancel to zero and only tier_commit moves, exactly as in the 2026-09-18 #271 retirement.
#                RE-DERIVED FROM THE GATE'S OWN PRINTED MEASUREMENT (it printed measured 11089/6587/353).
#                ALL 11089 -> 11091 (+2), NOIMPORTED 6587 -> 6589 (+2), TIERCOMMIT 353 -> 355 (+2) — 2026-09-18 ADR 0028 S1
#                TWO C++ TESTS in src/compiler: `dl_test` and `dl_souffle_oracle`, labelled "dl;cpp;tier_commit", so all
#                three move by two (merged onto 2026-09-19-diag-legibility). ⚠ The author's tree carries one IMPORTED
#                test more, tests/imported/pass/methods/builder-returning-self-b163.logos, which exists there but is
#                IGNORED by git (the `build*` pattern in .gitignore matches its name) while the CONFIGURE_DEPENDS glob
#                registers it; the pin is the committed tree's count.
#                ALL 11091 -> 11094 (+3), NOIMPORTED 6589 -> 6592 (+3), TIERCOMMIT 355 -> 352 (-3) — 2026-09-19 ADR 0028
#                DerefMove + declared-signature elision. Three soundness-queue rows closed (box_field_move, struct_binder_result,
#                box_mutref_payload_write_immut_box): their three tier_commit squeue gates leave (-3 everywhere) and the
#                programs land as pass fixtures (+3 to ALL and NOIMPORTED). Three new fixtures join: pass/
#                box_field_move_siblings, pass/trait_default_next_item_binder, fail/box_field_move_twice (+3 to ALL and
#                NOIMPORTED). Pins re-derived from the gate's printed measurement after the merge; ALL on the author's tree
#                carries the one git-ignored imported fixture noted above, so the committed tree's ALL is one less.
#                TIERCOMMIT 352 -> 351 (-1), ALL and NOIMPORTED UNMOVED at 11094/6592 — 2026-09-19 ADR 0028 region-erased
#                impl keys. SOUNDNESS ROW trait_impl_for_ref_method_call_receiver_refused CLOSED (#188): its tier_commit
#                squeue gate leaves (-1 everywhere) and its program lands as pass/trait_impl_for_ref_method_call_receiver
#                (+1 to ALL and NOIMPORTED), so only TIERCOMMIT moves. The gate printed measured 11095/6592/351; ALL
#                there carries the one git-ignored imported fixture noted above.
#                ALL 11094 -> 11095 (+1), NOIMPORTED 6592 -> 6593 (+1), TIERCOMMIT 351 -> 351 (0) — 2026-09-19 ADR 0028
#                Rust-compatible `hold`. ONE FIXTURE ADDED: fail/writ_hold_projection_captures_local (a capturing closure
#                is not the `for<'a> fn(&'a Writ) -> &'a T` projection `hold` now takes). The gate printed measured
#                11096/6593/351; ALL there carries the one git-ignored imported fixture noted above.
#                ALL 11095 -> 11095 (0), NOIMPORTED 6593 -> 6591 (-2), TIERCOMMIT 351 -> 347 (-4) — 2026-09-19 ADR 0028
#                slice 2 (exact callee instances, explicit autoref, Rust's two-phase set). Two soundness-queue rows closed
#                (#218, #253): their tier_commit gates leave (-2 everywhere) and the programs land as pass/fail fixtures
#                (+2 to ALL and NOIMPORTED). Two bc_admits rows closed (#38, #39): their tier_commit gates leave (-2
#                everywhere) and the programs move to tests/imported/fail/borrowck (+2 to ALL only). Six imported
#                tpb-* pass fixtures move to imported fail (0). The gate printed measured 11096/6591/347; ALL there
#                carries the one git-ignored imported fixture noted above.
#                ALL 11095 -> 11100 (+5), NOIMPORTED 6591 -> 6596 (+5), TIERCOMMIT 347 -> 347 (0) — 2026-09-20 ADR 0028
#                call modes. ⚠ TWO COMPONENTS, AND THEY ARE NOT THE SAME SIZE. (a) THIS WORK: +2 everywhere — the new
#                tier_commit squeue gates for closure_field_fnonce_called_twice_double_free (#440, a live double free
#                found by the call-mode battery) and for let_tuplestruct_generic_elem_type_unsubstituted (#126, REOPENED
#                on a measurement: its repair never reached main and the defect still reproduces). (b) DRIFT THAT
#                PREDATES THIS WORK, absorbed here rather than smuggled: the pin was last moved at e936dd77f and five
#                fixtures landed after it without moving it — fail/trait_ident_chain_mirror_bound_refused,
#                fail/trait_ident_supertrait_identity, pass/dyn_vtable_homonym_target, pass/where_ref_subject_reads_self
#                and trait_ident_chain/lhom/lhom2, all from #438 — while tier_commit fell 2 the other way. So before this
#                commit the committed tree measured 11098/6594/345 against a pin of 11095/6591/347: adrift in BOTH
#                directions. Named, not silently ratified.
#                ALL 11100 -> 11101 (+1), NOIMPORTED 6596 -> 6597 (+1), TIERCOMMIT 347 -> 348 (+1) — 2026-09-20 ADR 0028
#                closure captures as an aggregate. ONE tier_commit squeue gate added, for #442
#                generic_closure_id_collides_across_instances: a closure inside a generic function instantiated at two
#                types does not compile (`redefinition of symbol named '__closure_0'`), because mono copies the closure
#                id verbatim while rustc compiles the twin at exit 0. Found while COSTING the closure lift, not by the
#                lowering itself; it is also a prerequisite for that lift, since a lifted body is a function and two
#                instantiations cannot share one name.
#                ALL 11101 -> 11102 (+1), NOIMPORTED 6597 -> 6597 (0), TIERCOMMIT 348 -> 348 (0) — 2026-09-20 #441. The one
#                IMPORTED fixture the 2026-09-18 note above says "the author's tree carries" is COMMITTED:
#                tests/imported/pass/methods/builder-returning-self-b163.logos (+ .expected). It had been swallowed by
#                the unanchored `build*` in .gitignore since it was written; 62075b0ed anchored the rule, which made it
#                visible, and it existed on one machine only. It is labelled `imported`, so only ALL moves. From here
#                the committed tree and the author's tree count the same, and that note describes history, not a
#                standing difference.
#                ALL 11102 -> 11102 (0), NOIMPORTED 6597 -> 6597 (0), TIERCOMMIT 348 -> 346 (-2) — 2026-09-20,
#                #442 and #105 CLOSED by the per-instantiation closure id. TWO soundness-queue rows retire and
#                their programs land as pass fixtures, so the two outer columns cancel exactly (a tier_commit
#                squeue gate leaves, an advanced_features pass fixture arrives) and only tier_commit moves, the
#                same shape as the 2026-09-18 #271 and 2026-09-19 #151 retirements. The second row was found by
#                its own gate going red for the right reason: the queue requires a row's program to STILL
#                exhibit the recorded behaviour, and it had stopped.
#                ALL 11102 -> 11104 (+2), NOIMPORTED 6597 -> 6599 (+2), TIERCOMMIT 346 -> 346 (0) — 2026-09-20
#                ADR 0029 S2, the captures in the closure TYPE. TWO local fixtures, neither a squeue gate, so
#                tier_commit is unmoved: pass/closure_send_not_from_sibling and fail/closure_dyn_send_needs_own_env.
#                They pin the two directions the signature-keyed Send union got wrong, both measured against the
#                committed binary before the change. OVER-REFUSAL: a Send literal beside a `*mut`-capturing sibling
#                of the identical signature was refused, and deleting the sibling admitted the same program.
#                UNSOUND ADMIT: `fn take(b: Box<dyn Fn() -> i32>) { need_send(b) }` compiled when a trivial
#                `move || x` appeared EARLIER in the file and was refused when it did not, or when `take` was moved
#                above it — a thread-safety verdict turning on declaration order. PREDICTED 11104/6599/346 (+2/+2/0),
#                stated BEFORE the reconfigure, and CONFIRMED after it. ⚠ AN INTERMEDIATE READ SAID 347, AND IT WAS
#                THE CONFIGURE, NOT THE TREE: the `logos_09_facts_*` rule registers a SECOND test for a pass fixture
#                that has NO `.expected`, and the pass fixture was written one step before its `.expected`. The
#                configure in between had already minted `logos_09_facts_closure_send_not_from_sibling`; re-running
#                cmake retired it. A count read off a build tree whose glob predates the file is not this tree's
#                count — the same class as a GREEN read before a reconfigure, and the reason the prediction is
#                written down first.
#                ALL 11104 -> 11105 (+1), NOIMPORTED 6599 -> 6600 (+1), TIERCOMMIT 346 -> 346 (0) — 2026-09-20/21
#                #440's RUST-SHAPED carrier closed: ONE local fail fixture, closure_field_fnonce_generic_called_twice,
#                `struct H<F> where F: FnOnce() -> String` called twice. A fail fixture is not in the `direct_door`
#                pass population, so those pins do not move, and the queue row itself stays OPEN for the bare
#                `f: || -> String` spelling, whose type states no family (ADR 0029 D5). tier_commit is unmoved: no
#                squeue gate leaves while the row stands. PREDICTED 11105/6600/346 (+1/+1/0), stated BEFORE the
#                reconfigure.
#                ALL 11105 -> 11105 (0), NOIMPORTED 6600 -> 6600 (0), TIERCOMMIT 346 -> 345 (-1) — 2026-09-21,
#                #170 rpit_dyn_fn_kind_unchecked CLOSED by the Fn-family reaching the ERASED form. The two outer
#                columns cancel exactly — a tier_commit squeue gate leaves, a local fail fixture
#                (rpit_dyn_fn_kind_refused) arrives — and only tier_commit moves, the same shape as the 2026-09-20
#                #442/#105 retirement above. The row's program compiled SILENTLY while rustc refused it with E0525;
#                it is refused on all three of its carriers now (a Box return, a Box let annotation and a `&dyn Fn`
#                parameter), with the one-token legal contrasts measured as controls. PREDICTED 11105/6600/345
#                (0/0/-1), stated BEFORE the reconfigure.
#                ALL 11105 -> 11106 (+1), NOIMPORTED 6600 -> 6601 (+1), TIERCOMMIT 345 -> 345 (0) — 2026-09-21,
#                ADR 0028: ONE local fail fixture, bc_flow_hop_two_args_bir_admits, the program of backlog row
#                bir_flow_summary_seed_underreports (#447). It is a FAIL fixture because the SHIPPED compile is
#                correct — the counter-based checker refuses it — and the defect is the ADR 0028 checker's alone,
#                live in shadow mode and a compile-time hole the moment S6 switches. Not a squeue gate, so
#                tier_commit is unmoved. PREDICTED 11106/6601/345 (+1/+1/0), stated BEFORE the reconfigure.
#                ALL 11106 -> 11107 (+1), NOIMPORTED 6601 -> 6602 (+1), TIERCOMMIT 345 -> 346 (+1) — 2026-09-21,
#                ADR 0028 blocker triage: ONE soundness-queue row ARRIVES (#448
#                derefwrite_rawptr_field_under_live_borrow_admits), so all three columns move together — a new
#                squeue program brings its own tier_commit gate. It is a MOVE, not a discovery from nothing: the
#                program was the second half of pass/bc_derefwrite_field_rawptr_admit, pinned there at rc 0, and
#                rustc refuses the shape with E0506. A pass fixture may not pin a program Rust rejects. The pass
#                fixture keeps its first, legal half and loses no test of its own. PREDICTED 11107/6602/346
#                (+1/+1/+1), stated BEFORE the reconfigure.
#                ALL 11107 -> 11107 (0), NOIMPORTED 6602 -> 6602 (0), TIERCOMMIT 346 -> 347 (+1) — 2026-09-21,
#                ADR 0028 blocker triage, second batch: ONE pass fixture LEAVES and ONE squeue program ARRIVES, so
#                the outer columns cancel and only tier_commit moves (#449
#                field_retarget_overlapping_mutborrow_admits, was pass/bc_d1r9_f0_retarget_overlap_admit). The
#                fixture pinned a stated RULE that Rust does not have — that retargeting a `&mut` FIELD converges
#                with retargeting a plain local — and rustc refuses the field form with E0499 because a struct's
#                region parameter is one shared invariant region. PREDICTED 11107/6602/347 (0/0/+1), stated BEFORE
#                the reconfigure.
#                ALL 11111 -> 11113 (+2), NOIMPORTED 6559 -> 6561 (+2), TIERCOMMIT 247 -> 245 (-2) — 2026-09-23,
#                #465: TWO squeue rows CLOSED and left the tier (#225 let_mutref_annotation_to_meet_struct_refused ->
#                pass/let_mutref_annotation_to_meet_struct_admit, #223 enum_payload_binding_declared_binder_name_collision
#                -> fail/…_fail), so their fixtures cancel their squeue tests in ALL; plus the new twin
#                pass/let_underscore_lifetime_annotation_admit + fail/let_underscore_lifetime_annotation_escape_fail (+2).
#                ALL 11113 -> 11116 (+3), NOIMPORTED 6561 -> 6564 (+3), TIERCOMMIT 245 -> 245 (0) — 2026-09-23,
#                #464 `Writ::link`: pass/writ_link_cycle_admit, pass/writ_link_foreign_arena_panics,
#                fail/writ_link_outlives_document_fail.
#                ALL 11116 -> 11116 (0), NOIMPORTED 6564 -> 6563 (-1), TIERCOMMIT 245 -> 244 (-1) — 2026-09-23,
#                #462: imported/admit/regions/regions-pattern-typing-issue-19552 MOVED to imported/fail/regions
#                (BC ledger 11 -> 10): the admit shelf's test was registered outside the imported label and in the
#                committed tier; the fail twin is an imported diagnostics test. ALL unchanged.
#                ALL 11116 -> 11117 (+1), NOIMPORTED 6563 -> 6563 (0), TIERCOMMIT 244 -> 240 (-4) — 2026-09-23:
#                THREE squeue rows closed (#224 -> fail/tuplestruct_ctor_declared_binder_name_fail, #227 ->
#                pass/tuplestruct_ctor_declared_binder_name_admit, #177 -> pass/anon_region_let_annotation_named_region_admit)
#                and BC row regions-nested-fns-2 (#76) moved admit -> imported/fail; new twin
#                pass/closure_hr_ret_capture_used_not_returned_admit.
#                ALL 11117 -> 11119 (+2), NOIMPORTED 6563 -> 6564 (+1), TIERCOMMIT 240 -> 239 (-1) — 2026-09-23:
#                BC row var-appears-twice (#68) moved admit -> imported/fail/nll; new pass fixtures
#                alias_hole_twice_same_region_admit and tuple_copy_clone_bounds_admit.
#                ALL 11119 -> 11120 (+1), NOIMPORTED 6564 -> 6565 (+1), TIERCOMMIT 239 (0) — 2026-09-23, #469:
#                pass/cell_get_copy_handles_admit.
#                ALL 11120 -> 11121 (+1), NOIMPORTED 6565 -> 6564 (-1), TIERCOMMIT 239 -> 235 (-4) — 2026-09-23:
#                trait default templates: BC rows elided-self-lifetime-in-trait-fn (#43) and
#                trait-method-lifetime-suggestion (#46) moved admit -> imported/fail/lifetimes; squeue #101/#102
#                -> fail/trait_default_body_{type,call}_fail; new pass/trait_default_body_template_admit.
#                ALL 11121 (0), NOIMPORTED 6564 -> 6563 (-1), TIERCOMMIT 235 -> 234 (-1) — 2026-09-23: BC row
#                regions-normalize-in-where-clause-list (#77) moved admit -> imported/fail/regions.
#                ALL 11121 -> 11122 (+1), NOIMPORTED 6563 (0), TIERCOMMIT 234 -> 233 (-1) — 2026-09-23: BC row
#                trait-method-return-lifetime-mismatch (#47) admit -> imported/fail; new pass/struct_bound_lifetime_in_signature_admit.
#                ALL 11122 (0), NOIMPORTED 6563 -> 6562 (-1), TIERCOMMIT 233 -> 232 (-1) — 2026-09-23: BC row
#                propagate-fail-to-approximate-longer-no-bounds (#67) admit -> imported/fail/nll.
#                ALL 11122 -> 11123 (+1), NOIMPORTED 6562 (0), TIERCOMMIT 232 -> 231 (-1) — 2026-09-23: BC row
#                dropck-only-error (#40) admit -> imported/fail/dropck; new pass/assoc_bound_eq_self_supertrait_admit.
#                ALL 11123 -> 11124 (+1), NOIMPORTED 6562 (0), TIERCOMMIT 231 -> 230 (-1) — 2026-09-23: BC row
#                issue-74400 (#44) admit -> imported/fail/lifetimes; new pass/fn_bound_hr_param_outer_ret_admit.
#                ALL 11124 -> 11125 (+1), NOIMPORTED 6562 -> 6563 (+1), TIERCOMMIT 230 (0) — 2026-09-23, #461:
#                fail/elided_result_body_source_fail.
#                ALL 11125 (0), NOIMPORTED 6563 -> 6562 (-1), TIERCOMMIT 230 -> 229 (-1) — 2026-09-23: the LAST
#                BC row, anonymous-region-in-apit--closure-param-escapes (#21), admit -> imported/fail/borrowck.
#                ALL 11125 (0), NOIMPORTED 6562 (0), TIERCOMMIT 229 -> 224 (-5) — 2026-09-23: FIVE squeue rows closed
#                (ptr_coercion_*, #212-#216), each landed as a fail fixture that replaces its squeue test.
#                ALL 11125 (0), NOIMPORTED 6562 (0), TIERCOMMIT 224 -> 221 (-3) — 2026-09-23: three squeue rows closed
#                (static_mut_*, #197/#198/#200), landed as fail fixtures.
#                ALL 11125 (0), NOIMPORTED 6562 (0), TIERCOMMIT 221 -> 217 (-4) — 2026-09-23: squeue #240, #245-#247 closed,
#                landed as fail fixtures.
#                ALL 11125 (0), NOIMPORTED 6562 (0), TIERCOMMIT 217 -> 215 (-2) — 2026-09-23: squeue #196, #307 closed.
#                ALL 11125 (0), NOIMPORTED 6562 (0), TIERCOMMIT 215 -> 213 (-2) — 2026-09-23: squeue #184, #199 closed.
#                ALL 11125 -> 11128 (+3), NOIMPORTED 6562 -> 6565 (+3), TIERCOMMIT 213 -> 207 (-6) — 2026-09-23: squeue
#                #125, #132, #148, #176, #267, #305 closed (5 pass + 1 fail fixtures), 3 new pass fixtures.
#                ALL 11128 -> 11129 (+1), NOIMPORTED 6565 -> 6566 (+1), TIERCOMMIT 207 -> 206 (-1) — 2026-09-23: squeue
#                #186 closed (2 fail fixtures).
#                ALL 11129 -> 11130 (+1), NOIMPORTED 6566 -> 6567 (+1), TIERCOMMIT 206 -> 205 (-1) — 2026-09-23: squeue
#                #111 closed (2 pass fixtures).
#                ALL 11130 -> 11131 (+1), NOIMPORTED 6567 -> 6568 (+1), TIERCOMMIT 205 -> 204 (-1) — 2026-09-23: squeue
#                letelse_or_pattern_takes_else closed (2 pass fixtures).
#                ALL 11131 -> 11132 (+1), NOIMPORTED 6568 -> 6569 (+1), TIERCOMMIT 204 -> 202 (-2) — 2026-09-23: squeue
#                #313, #309 closed (3 pass fixtures).
#                ALL 11132 -> 11133 (+1), NOIMPORTED 6569 -> 6570 (+1), TIERCOMMIT 202 -> 200 (-2) — 2026-09-23: squeue
#                #265, #266 closed (3 pass fixtures).
#                ALL 11133 -> 11135 (+2), NOIMPORTED 6570 -> 6572 (+2), TIERCOMMIT 200 -> 198 (-2) — 2026-09-23: squeue
#                #290, #302 closed (4 pass fixtures).
#                ALL 11135 -> 11136 (+1), NOIMPORTED 6572 -> 6573 (+1), TIERCOMMIT 198 -> 197 (-1) — 2026-09-23: squeue
#                index_place_through_refmut_never_drops_old closed (2 pass fixtures).
#                ALL 11136 -> 11138 (+2), NOIMPORTED 6573 -> 6575 (+2), TIERCOMMIT 197 -> 196 (-1) — 2026-09-23: squeue
#                #293 closed (3 pass fixtures).
#                ALL 11138 -> 11139 (+1), NOIMPORTED 6575 -> 6576 (+1), TIERCOMMIT 196 -> 195 (-1) — 2026-09-23: squeue
#                #285 closed (2 pass fixtures).
#                ALL 11139 -> 11141 (+2), NOIMPORTED 6576 -> 6578 (+2), TIERCOMMIT 195 -> 193 (-2) — 2026-09-23: squeue
#                #294, #295 closed (4 pass fixtures).
#                ALL 11141 -> 11142 (+1), NOIMPORTED 6578 -> 6579 (+1), TIERCOMMIT 193 -> 192 (-1) — 2026-09-23: squeue
#                static_array_whole_borrow_reads_garbage closed (2 pass fixtures).
#                ALL 11142 -> 11144 (+2), NOIMPORTED 6579 -> 6581 (+2), TIERCOMMIT 192 (0) — 2026-09-23: squeue #86 closed
#                (2 pass fixtures), #470 opened (its neighbour, the `while` shape).
#                ALL 11144 -> 11145 (+1), NOIMPORTED 6581 -> 6582 (+1), TIERCOMMIT 192 -> 191 (-1) — 2026-09-23: squeue
#                #470 closed (2 pass fixtures).
#                ALL 11145 -> 11148 (+3), NOIMPORTED 6582 -> 6585 (+3), TIERCOMMIT 191 -> 190 (-1) — 2026-09-23: squeue
#                tuple_elem_shared_borrow_through_ref_dangles_run closed (4 pass fixtures).
#                ALL 11148 -> 11149 (+1), NOIMPORTED 6585 -> 6586 (+1), TIERCOMMIT 190 -> 189 (-1) — 2026-09-23: squeue
#                param_ref_struct_cast_after_addr_of_reads_slot_run closed (2 pass fixtures).
#                ALL 11149 -> 11151 (+2), NOIMPORTED 6586 -> 6588 (+2), TIERCOMMIT 189 (0) — 2026-09-23: 2 pass fixtures
#                (if-condition terminating scope, field-base temporaries).
#                ALL 11151 -> 11154 (+3), NOIMPORTED 6588 -> 6591 (+3), TIERCOMMIT 189 -> 188 (-1) — 2026-09-24: squeue
#                #144 closed (2 pass + 2 fail fixtures).
#                ALL 11154 -> 11157 (+3), NOIMPORTED 6591 -> 6594 (+3), TIERCOMMIT 188 -> 186 (-2) — 2026-09-24: squeue
#                #135, #115 closed (5 pass fixtures).
#                ALL 11157 -> 11159 (+2), NOIMPORTED 6594 -> 6596 (+2), TIERCOMMIT 186 -> 184 (-2) — 2026-09-24: squeue
#                #92, #93 closed (4 pass fixtures).
#                ALL 11159 -> 11161 (+2), NOIMPORTED 6596 -> 6598 (+2), TIERCOMMIT 184 -> 183 (-1) — 2026-09-24: squeue
#                #284 closed (2 pass + 1 fail fixtures).
#                ALL 11161 -> 11164 (+3), NOIMPORTED 6598 -> 6601 (+3), TIERCOMMIT 183 -> 182 (-1) — 2026-09-24: squeue
#                #141 closed (4 pass fixtures, the row among them).
#                ALL 11164 -> 11167 (+3), NOIMPORTED 6601 -> 6604 (+3), TIERCOMMIT 182 -> 181 (-1) — 2026-09-24: squeue
#                weak_local_never_dropped closed (4 pass fixtures, the row among them).
#                ALL 11167 -> 11170 (+3), NOIMPORTED 6604 -> 6607 (+3), TIERCOMMIT 181 -> 178 (-3) — 2026-09-24: squeue
#                three eq-address rows closed (6 pass fixtures, the 3 rows among them).
#                ALL 11170 -> 11172 (+2), NOIMPORTED 6607 -> 6609 (+2), TIERCOMMIT 178 -> 179 (+1) — 2026-09-24: squeue
#                #471 opened (arraylit_partial_generic_enum_elems_internal) + pass/generic_enum_ctor_inferred_in_literals.
#                ALL 11172 -> 11174 (+2), NOIMPORTED 6609 -> 6611 (+2), TIERCOMMIT 179 -> 178 (-1) — 2026-09-24: squeue
#                #262 closed (3 pass fixtures, the row among them).
#                ALL 11174 -> 11175 (+1), NOIMPORTED 6611 -> 6612 (+1) — 2026-09-24: pass/arraylit_cast_target_elem_type.
#                ALL 11175 -> 11177 (+2), NOIMPORTED 6612 -> 6614 (+2), TIERCOMMIT 178 -> 177 (-1) — 2026-09-24: squeue
#                enum_payload_partial_move_leak closed (3 pass fixtures, the row among them).
#                ALL 11177 -> 11179 (+2), NOIMPORTED 6614 -> 6616 (+2), TIERCOMMIT 177 -> 173 (-4) — 2026-09-24: squeue
#                #159 #217 #296 #82 closed (4 rows -> fail fixtures) + pass/tier2_refusal_admit_twins, pass/array_repeat_operand_evaluated_once.
#                TIERCOMMIT 173 -> 174 (+1) — 2026-09-24: #159 reopened (deref_of_non_reference_admitted back to the queue; its fail fixture withdrawn).
#                ALL 11179 -> 11180 (+1), NOIMPORTED 6616 -> 6617 (+1), TIERCOMMIT 174 -> 172 (-2) — 2026-09-24: squeue
#                #124 #310 closed (2 rows -> fail fixtures) + pass/struct_pat_ref_and_local_shadow_twins.
#                TIERCOMMIT 172 -> 171 (-1) — 2026-09-24: squeue #311 closed (A16: not a defect) -> fail/double_ref_move_while_borrowed_refused.
#                TIERCOMMIT 171 -> 169 (-2) — 2026-09-24: squeue #147 #308 closed (2 rows -> fail fixtures).
#                ALL 11180 -> 11183 (+3), NOIMPORTED 6617 -> 6620 (+3), TIERCOMMIT 169 -> 167 (-2) — 2026-09-24: squeue
#                #129 #79 closed (5 pass fixtures, the 2 rows among them).
#                ALL 11183 -> 11184 (+1), NOIMPORTED 6620 -> 6621 (+1), TIERCOMMIT 167 -> 164 (-3) — 2026-09-24: squeue
#                #84 #80 #123 closed (4 pass fixtures, the 3 rows among them).
#                TIERCOMMIT 164 -> 163 (-1) — 2026-09-24: squeue match_array_nested_array_subpattern_mlirgen_malfunction closed (moved to pass/).
#                ALL 11184 -> 11186 (+2), NOIMPORTED 6621 -> 6623 (+2), TIERCOMMIT 163 -> 160 (-3) — 2026-09-24: squeue
#                #299 #81 #94 closed (5 pass fixtures, the 3 rows among them).
#                ALL 11186 -> 11187 (+1), NOIMPORTED 6623 -> 6624 (+1), TIERCOMMIT 160 -> 159 (-1) — 2026-09-24: squeue
#                #114 closed (2 pass fixtures, the row among them).
#                ALL 11187 -> 11188 (+1), NOIMPORTED 6624 -> 6625 (+1), TIERCOMMIT 159 -> 157 (-2) — 2026-09-24: squeue
#                #116 #131 closed (3 pass fixtures, the 2 rows among them).
#                ALL 11188 -> 11189 (+1), NOIMPORTED 6625 -> 6626 (+1) — 2026-09-24: pass/tuple_in_tuple_place_assign.
#                ALL 11189 -> 11192 (+3), NOIMPORTED 6626 -> 6629 (+3), TIERCOMMIT 157 -> 155 (-2) — 2026-09-24: squeue
#                #85 #96 closed (4 pass + 1 fail fixtures, the 2 rows among them).
#                ALL 11192 -> 11193 (+1), NOIMPORTED 6629 -> 6630 (+1), TIERCOMMIT 155 -> 153 (-2) — 2026-09-24: squeue
#                #280 #282 closed (3 pass fixtures, the 2 rows among them).
#                ALL 11193 -> 11195 (+2), NOIMPORTED 6630 -> 6632 (+2), TIERCOMMIT 153 -> 150 (-3) — 2026-09-24: squeue
#                #264 #268 #277 closed (5 pass fixtures, the 3 rows among them).
#                ALL 11195 -> 11198 (+3), NOIMPORTED 6632 -> 6635 (+3), TIERCOMMIT 150 -> 149 (-1) — 2026-09-24: squeue
#                #122 closed (4 pass fixtures, the row among them).
#                ALL 11198 -> 11202 (+4), NOIMPORTED 6635 -> 6639 (+4), TIERCOMMIT 149 -> 148 (-1) — 2026-09-24: squeue
#                #306 closed (5 pass fixtures, the row among them).
#                ALL 11202 -> 11210 (+8), NOIMPORTED 6639 -> 6647 (+8), TIERCOMMIT 148 -> 147 (-1) — 2026-09-24: squeue
#                #120 #121 closed, let_array_named_rest_refused rowed (#472); 6 new pass fixtures, 2 new fail fixtures
#                (fnparam/closure E0005); fail/fnparam_array_drop_rest_unbound moved to pass (net 0).
#                ALL 11210 -> 11213 (+3), NOIMPORTED 6647 -> 6650 (+3), TIERCOMMIT 147 -> 146 (-1) — 2026-09-24: squeue
#                #118 closed (3 pass fixtures, the row among them) + fail/match_pattern_duplicate_binding_e0416.
#                ALL 11213 -> 11215 (+2), NOIMPORTED 6650 -> 6652 (+2), TIERCOMMIT 146 -> 144 (-2) — 2026-09-24: squeue
#                #159 #146 closed as fail fixtures (net 0); + spec/fail expr_diag__deref-non-pointer, pass/fnitem_array_elem_static_return_ok.
#                ALL 11215 -> 11216 (+1), NOIMPORTED 6652 -> 6653 (+1), TIERCOMMIT 144 -> 142 (-2) — 2026-09-24: squeue
#                #117 #451 closed (2 pass fixtures, net 0) + fail/match_deref_at_byvalue_move_e0507.
#                ALL 11216 -> 11217 (+1), NOIMPORTED 6653 -> 6654 (+1), TIERCOMMIT 142 -> 141 (-1) — 2026-09-24: squeue
#                #260 closed as a fail fixture (net 0) + pass/refcell_push_outliving_refs_ok.
#                ALL 11217 -> 11219 (+2), NOIMPORTED 6654 -> 6656 (+2) — 2026-09-24: fail/vec_iter_mut_store_block_local_e0597,
#                pass/vec_iter_mut_store_outliving_ok.
#                ALL 11219 -> 11221 (+2), NOIMPORTED 6656 -> 6658 (+2), TIERCOMMIT 141 -> 140 (-1) — 2026-09-24: squeue
#                #244 closed as a fail fixture (net 0) + fail/elided_ptr_regions_generic_call_refused, pass/ptr_same_region_compare_ok.
#                ALL 11221 -> 11223 (+2), NOIMPORTED 6658 -> 6660 (+2), TIERCOMMIT 140 -> 139 (-1) — 2026-09-24: squeue
#                #263 closed (3 pass fixtures, the row among them).
#                ALL 11223 -> 11227 (+4), NOIMPORTED 6660 -> 6664 (+4), TIERCOMMIT 139 -> 134 (-5) — 2026-09-24: squeue
#                #458 #126 #109 #145 #300 closed (9 pass fixtures, the 5 rows among them).
#                ALL 11227 -> 11231 (+4), NOIMPORTED 6664 -> 6668 (+4), TIERCOMMIT 134 -> 128 (-6) — 2026-09-24: squeue
#                #301 #90 #279 #183 #209 #283 closed (10 pass fixtures, the 6 rows among them);
#                + pass/refbind_over_ref_scrutinee_deref_coerced_call (+1 ALL, +1 NOIMPORTED).
#                ALL 11232 -> 11234 (+2), NOIMPORTED 6669 -> 6671 (+2), TIERCOMMIT 128 -> 125 (-3) — 2026-09-24: squeue
#                #207 #185 #208 closed (5 pass fixtures, the 3 rows among them).
#                ALL 11234 -> 11235 (+1), NOIMPORTED 6671 -> 6672 (+1), TIERCOMMIT 125 -> 122 (-3) — 2026-09-24: squeue
#                #107 #211 #222 closed (4 pass fixtures, the 3 rows among them).
#                ALL 11235 -> 11243 (+8), NOIMPORTED 6672 -> 6680 (+8), TIERCOMMIT 122 -> 118 (-4) — 2026-09-24: squeue
#                #204 #206 #139 #152 #154 #155 closed (10 pass fixtures, the 6 rows among them; 2 fail
#                fixtures); rows #473 #474 opened (+2 ALL, +2 NOIMPORTED, +2 TIERCOMMIT).
#                ALL 11243 -> 11256 (+13), NOIMPORTED 6680 -> 6693 (+13), TIERCOMMIT 118 -> 107 (-11) — 2026-09-24:
#                squeue #156 #238 #201 #202 #128 #273 #241 #242 #203 #190 #189 closed (10 pass + 1 fail
#                fixtures are the rows; + 6 pass, 7 fail).
#                ALL 11256 -> 11258 (+2), NOIMPORTED 6693 -> 6695 (+2), TIERCOMMIT 107 -> 106 (-1) — 2026-09-24: squeue
#                #314 closed (3 pass fixtures, the row among them).
#                ALL 11258 -> 11260 (+2), NOIMPORTED 6695 -> 6697 (+2), TIERCOMMIT 106 -> 104 (-2) — 2026-09-25: squeue
#                #140 #133 closed (3 pass fixtures, the 2 rows among them; 1 fail).
#                ALL 11260 -> 11262 (+2), NOIMPORTED 6697 -> 6699 (+2), TIERCOMMIT 104 -> 103 (-1) — 2026-09-25: squeue
#                #89 closed (its program is a fail fixture now; + 1 pass, 1 fail).
#                ALL 11262 -> 11265 (+3), NOIMPORTED 6699 -> 6702 (+3), TIERCOMMIT 103 -> 100 (-3) — 2026-09-25: squeue
#                #454 #106 #278 closed (#454's program is a fail fixture, the other two pass; + 2 pass, 1 fail).
#                ALL 11265 -> 11266 (+1), NOIMPORTED 6702 -> 6703 (+1), TIERCOMMIT 100 -> 99 (-1) — 2026-09-25: squeue
#                #108 closed (2 pass fixtures, the row among them).
#                ALL 11266 -> 11268 (+2), NOIMPORTED 6703 -> 6705 (+2), TIERCOMMIT 99 -> 98 (-1) — 2026-09-25: squeue
#                #150 closed (3 pass fixtures, the row among them).
#                ALL 11268 -> 11271 (+3), NOIMPORTED 6705 -> 6708 (+3), TIERCOMMIT 98 -> 97 (-1) — 2026-09-25: squeue
#                #472 closed (3 pass fixtures, the row among them; 1 fail).
#                ALL 11271 -> 11273 (+2), NOIMPORTED 6708 -> 6710 (+2), TIERCOMMIT 97 -> 96 (-1) — 2026-09-25: squeue
#                #127 closed (3 pass fixtures, the row among them).
#                ALL 11273 -> 11275 (+2), NOIMPORTED 6710 -> 6712 (+2), TIERCOMMIT 96 -> 95 (-1) — 2026-09-25: squeue
#                #288 closed (2 pass fixtures, the row among them; 1 fail).
#                ALL 11275 -> 11277 (+2), NOIMPORTED 6712 -> 6714 (+2), TIERCOMMIT 95 -> 94 (-1) — 2026-09-25: squeue
#                #153 closed (its program is a fail fixture now; + 1 pass, 1 fail).
#                ALL 11277 -> 11278 (+1), NOIMPORTED 6714 -> 6715 (+1), TIERCOMMIT 94 -> 93 (-1) — 2026-09-25: squeue
#                #149 closed (2 pass fixtures, the row among them).
#                ALL 11278 -> 11280 (+2), NOIMPORTED 6715 -> 6717 (+2), TIERCOMMIT 93 -> 91 (-2) — 2026-09-25: squeue
#                #248 #161 closed (4 pass fixtures, the 2 rows among them).
#                ALL 11280 -> 11282 (+2), NOIMPORTED 6717 -> 6719 (+2), TIERCOMMIT 91 -> 90 (-1) — 2026-09-25: squeue
#                #471 closed (2 pass fixtures, the row among them; 1 fail).
#                ALL 11282 -> 11285 (+3), NOIMPORTED 6719 -> 6722 (+3), TIERCOMMIT 90 -> 88 (-2) — 2026-09-25: squeue
#                #226 #229 closed (3 pass fixtures, the 2 rows among them; 2 fail); imported
#                nll/where-clauses-in-structs moved fail -> pass (RENAMED-FIXTURE, net 0).
#                ALL 11285 -> 11287 (+2), NOIMPORTED 6722 -> 6724 (+2), TIERCOMMIT 88 -> 87 (-1) — 2026-09-25: squeue
#                #230 closed (1 pass fixture is the row; + 2 fail); 7 imported regions/*where* ports
#                moved fail -> pass (RENAMED-FIXTURE, net 0).
#                ALL 11287 -> 11289 (+2), NOIMPORTED 6724 -> 6726 (+2), TIERCOMMIT 87 -> 86 (-1) — 2026-09-25: squeue
#                #194 closed (1 pass fixture is the row; + 2 fail).
#                ALL 11289 -> 11292 (+3), NOIMPORTED 6726 -> 6729 (+3), TIERCOMMIT 86 -> 84 (-2) — 2026-09-25: squeue
#                #138 #210 closed (3 pass fixtures, the 2 rows among them; 2 fail).
#                ALL 11292 -> 11292 (0), NOIMPORTED 6729, TIERCOMMIT 84 -> 83 (-1) — 2026-09-25: squeue #112
#                closed (its program is a fail fixture now).
#                ALL 11292 -> 11294 (+2), NOIMPORTED 6729 -> 6731 (+2), TIERCOMMIT 83 -> 82 (-1) — 2026-09-25: squeue
#                #160 closed (its program is a fail fixture now; + 1 fail, 1 pass).
#                ALL 11294 -> 11296 (+2), NOIMPORTED 6731 -> 6733 (+2), TIERCOMMIT 82 -> 81 (-1) — 2026-09-25: squeue
#                #187 closed (its program is a pass fixture now; + 1 pass, 1 fail).
#                ALL 11296 -> 11299 (+3), NOIMPORTED 6733 -> 6736 (+3), TIERCOMMIT 81 -> 80 (-1) — 2026-09-25: squeue
#                #297 closed (its program is a pass fixture now; + 2 pass, 1 fail).
#                ALL 11299 -> 11300 (+1), NOIMPORTED 6736 -> 6737 (+1), TIERCOMMIT 80 -> 81 (+1) — 2026-09-25: squeue
#                #475 opened (struct_lit_const_promotion_refused, its open-shelf program).
#                ALL 11300 -> 11305 (+5), NOIMPORTED 6737 -> 6742 (+5), TIERCOMMIT 81 -> 80 (-1) — 2026-09-25: squeue
#                #475 closed (a pass fixture now; + 1 pass, 1 fail) and i128_literal_promotion_refused opened (+1
#                open-shelf); #91 closed (a fail fixture now; + 1 fail, 1 pass).
#                ALL 11305 -> 11306 (+1), NOIMPORTED 6742 -> 6743 (+1), TIERCOMMIT 80 -> 79 (-1) — 2026-09-25: squeue
#                #476 closed (a pass fixture now; + 1 pass).
#                ALL 11306 -> 11308 (+2), NOIMPORTED 6743 -> 6745 (+2), TIERCOMMIT 79 -> 78 (-1) — 2026-09-25: squeue
#                #163 closed (a fail fixture now; + 1 fail, 1 pass).
#                ALL 11308 -> 11313 (+5), NOIMPORTED 6745 -> 6750 (+5), TIERCOMMIT 78 -> 77 (-1) — 2026-09-25: squeue
#                #291 closed (a pass fixture now; + 2 pass, 3 fail).
#                ALL 11313 -> 11315 (+2), NOIMPORTED 6750 -> 6752 (+2) — 2026-09-25: primitive operator impls
#                (+ 1 pass, 1 fail).
#                ALL 11315 -> 11317 (+2), NOIMPORTED 6752 -> 6754 (+2), TIERCOMMIT 77 -> 76 (-1) — 2026-09-25: squeue
#                #270 closed (a pass fixture now; + 1 pass, 1 fail).
#                ALL 11317 -> 11319 (+2), NOIMPORTED 6754 -> 6756 (+2), TIERCOMMIT 76 -> 75 (-1) — 2026-09-25: squeue
#                #274 closed (a pass fixture now; + 1 pass, 1 fail).
#                ALL 11319 -> 11323 (+4), NOIMPORTED 6756 -> 6760 (+4), TIERCOMMIT 75 -> 73 (-2) — 2026-09-25: squeue
#                #239 #298 closed (both pass fixtures now; + 3 pass, 1 fail).
#                ALL 11323 -> 11326 (+3), NOIMPORTED 6760 -> 6763 (+3), TIERCOMMIT 73 -> 70 (-3) — 2026-09-25: squeue
#                #100 #88 #136 closed (pass fixtures now), #440 (a fail fixture now); + 2 pass; impl_fn_return_env_leaks
#                opened (+1 open-shelf).
#                ALL 11326 -> 11328 (+2), NOIMPORTED 6763 -> 6765 (+2), TIERCOMMIT 70 -> 69 (-1) — 2026-09-25: squeue
#                #137 closed (a pass fixture now; + 1 pass, 1 fail).
#                ALL 11328 -> 11334 (+6), NOIMPORTED 6765 -> 6771 (+6), TIERCOMMIT 69 -> 67 (-2) — 2026-09-25: squeue
#                #193 #205 closed (local type inference; pass fixtures now, -2 open-shelf); + 4 pass, 2 fail.
#                ALL 11334 -> 11338 (+4), NOIMPORTED 6771 -> 6775 (+4), TIERCOMMIT 67 -> 68 (+1) — 2026-09-25: squeue
#                #473 closed (a pass fixture now); + 2 pass; debug_through_generic_ref_unresolved and
#                array_impl_compound_generic_elem_refused opened (+2 open-shelf).
#                ALL 11338 -> 11339 (+1), NOIMPORTED 6775 -> 6776 (+1), TIERCOMMIT 68 -> 67 (-1) — 2026-09-25: squeue
#                #478 closed (a pass fixture now); + 1 pass.
#                ALL 11339 -> 11342 (+3), NOIMPORTED 6776 -> 6779 (+3), TIERCOMMIT 67 -> 66 (-1) — 2026-09-25: squeue
#                #477 closed (a pass fixture now); + 2 pass, 1 fail.
#                ALL 11342 -> 11343 (+1), NOIMPORTED 6779 -> 6780 (+1), TIERCOMMIT 66 -> 65 (-1) — 2026-09-25: squeue
#                #474 closed (a pass fixture now); + 1 pass.
#                ALL 11343 -> 11345 (+2), NOIMPORTED 6780 -> 6782 (+2), TIERCOMMIT 65 (±0) — 2026-09-25: squeue
#                #479 closed (a pass fixture now); + 1 pass; array_impl_nested_generic_elem_refused opened.
#                ALL 11345 -> 11346 (+1), NOIMPORTED 6782 -> 6783 (+1), TIERCOMMIT 65 -> 64 (-1) — 2026-09-25: squeue
#                #480 closed (a pass fixture now); + 1 pass.
#                ALL 11346 -> 11358 (+12), NOIMPORTED 6783 -> 6795 (+12), TIERCOMMIT 64 -> 71 (+7) — 2026-09-25: the
#                discovery battery's findings: 8 squeue rows opened, #486 closed with them (a pass fixture now); + 2 pass, 2 fail.
#                ALL 11358 -> 11360 (+2), NOIMPORTED 6795 -> 6797 (+2), TIERCOMMIT 71 -> 69 (-2) — 2026-09-26: squeue
#                #481 #482 closed (pass fixtures now); + 2 pass.
#                ALL 11360 -> 11363 (+3), NOIMPORTED 6797 -> 6800 (+3), TIERCOMMIT 69 -> 66 (-3) — 2026-09-26: squeue
#                #483 #487 #488 closed (pass fixtures now); + 3 pass.
#                ALL 11363 -> 11364 (+1), NOIMPORTED 6800 -> 6801 (+1), TIERCOMMIT 66 -> 65 (-1) — 2026-09-26: squeue
#                #485 closed (a fail fixture now); + 1 pass.
#                ALL 11364 -> 11369 (+5), NOIMPORTED 6801 -> 6806 (+5), TIERCOMMIT 65 -> 66 (+1) — 2026-09-26: the
#                second discovery battery: + 4 pass; iterator_trait_item_assoc_type_refused opened (+1 open-shelf).
#                ALL 11369 -> 11378 (+9), NOIMPORTED 6806 -> 6815 (+9), TIERCOMMIT 66 -> 71 (+5) — 2026-09-26: the
#                third discovery battery: + 4 pass; five squeue rows opened (+5 open-shelf).
#                ALL 11378 -> 11379 (+1), NOIMPORTED 6815 -> 6816 (+1), TIERCOMMIT 71 -> 70 (-1) — 2026-09-26: squeue
#                #164 closed (a pass fixture now); + 1 pass.
#                ALL 11379 -> 11380 (+1), NOIMPORTED 6816 -> 6817 (+1), TIERCOMMIT 70 -> 68 (-2) — 2026-09-26: squeue
#                #493 #494 closed (pass fixtures now); + 1 pass.
#                ALL 11380 -> 11387 (+7), NOIMPORTED 6817 -> 6824 (+7), TIERCOMMIT 68 -> 69 (+1) — 2026-09-26: the
#                fourth discovery battery: + 6 pass (index bounds traps); const_initializer_qualified_path_refused opened.
#                ALL 11387 -> 11388 (+1), NOIMPORTED 6824 -> 6825 (+1), TIERCOMMIT 69 -> 68 (-1) — 2026-09-26: squeue
#                #495 closed (a pass fixture now); + 1 fail.
#                ALL 11388 -> 11394 (+6), NOIMPORTED 6825 -> 6831 (+6), TIERCOMMIT 68 -> 70 (+2) — 2026-09-26: four
#                pass fixtures (operators on reference Self, literal rhs, identity From, recursive Rc/Weak node type) and
#                two squeue rows (Ord max/min default, heterogeneous PartialEq<Rhs>).
#                ALL 11394 -> 11401 (+7), NOIMPORTED 6831 -> 6838 (+7), TIERCOMMIT 70 -> 72 (+2) — 2026-09-26: four
#                pass fixtures (refutable aggregate in a payload, unit variant in a tuple element, nested-variant non-Copy
#                return, `@` string arm), one fail (tuple scrutinee E0004), two squeue rows (inference gaps).
#                ALL 11401 -> 11404 (+3), NOIMPORTED 6838 -> 6841 (+3), TIERCOMMIT 72 -> 71 (-1) — 2026-09-26: squeue
#                #498 #499 closed (two pass fixtures now), let_tuple_literal_width_from_later_use_refused opened, two
#                fail fixtures (tuple / array value widening is E0308).
#                ALL 11404 -> 11406 (+2), NOIMPORTED 6841 -> 6843 (+2), TIERCOMMIT 71 -> 71 — 2026-09-26: squeue #492
#                #496 closed (two pass fixtures now), bare_self_param_shorthand_refused and
#                ref_param_address_taken_return_yields_slot opened.
#                ALL 11406 -> 11407 (+1), NOIMPORTED 6843 -> 6844 (+1), TIERCOMMIT 71 -> 69 (-2) — 2026-09-26: squeue
#                #501 #502 closed (two pass fixtures now), + 1 fail (a parameter with no type).
#                ALL 11407 -> 11410 (+3), NOIMPORTED 6844 -> 6847 (+3), TIERCOMMIT 69 -> 69 — 2026-09-26: the Rust-parity
#                audit's first critical fixes: + 3 pass (primitive consts, the Vec surface, map drop semantics).
#                ALL 11410 -> 11554 (+144), NOIMPORTED 6847 -> 6991 (+144), TIERCOMMIT 69 -> 213 (+144) — 2026-09-26:
#                the Rust-parity audit's 144 squeue rows (docs/audit/2026-09-26-rust-parity.md).
#                ALL 11554 -> 11554, NOIMPORTED 6991 -> 6991, TIERCOMMIT 213 -> 211 (-2) — 2026-09-26: squeue #503 #514
#                closed (two pass fixtures now).
#                ALL 11554 -> 11553 (-1), NOIMPORTED 6991 -> 6990 (-1), TIERCOMMIT 211 -> 171 (-40) — 2026-09-26: the audit
#                std merge (audit/std-strings, -iter, -coll): 40 squeue rows closed, + 37 pass, + 2 fail; a spec fail
#                fixture that asserted a refusal of legal Rust moved to pass.
#                ALL 11553 -> 11605 (+52), NOIMPORTED 6990 -> 7042 (+52), TIERCOMMIT 171 -> 216 (+45) — 2026-09-27:
#                the feature-interaction audit's 45 squeue rows (c7529a4e3) and the two metacall pass fixtures
#                (5e58ce50c) landed WITHOUT moving this pin (census_pin was not run before those commits); here
#                with ADR 0030 R0's + 3 pass (format_args_evaluated_once, vec_macro_moves_elements,
#                matches_macro_patterns) and + 2 fail (macro_arg_diag_reports_its_line,
#                vec_macro_arg_diag_reports_its_line).
#                ALL 11605 -> 11606 (+1), NOIMPORTED 7042 -> 7043 (+1), TIERCOMMIT 216 -> 216 — 2026-09-27:
#                + 1 pass (borrow_of_unit_struct_and_const_path).
#                ALL 11606 -> 11611 (+5), NOIMPORTED 7043 -> 7048 (+5), TIERCOMMIT 216 -> 211 (-5) — 2026-09-27: the
#                derive rework (fix/derive-outside) closes 5 squeue rows (their programs become pass fixtures),
#                + 3 neighbour pass, + 2 fail (derive_ord_enum_refused, derive_default_enum_refused).
#                ALL 11611 -> 11612 (+1), NOIMPORTED 7048 -> 7049 (+1), TIERCOMMIT 211 -> 212 (+1) — 2026-09-27:
#                + logos_00_ast_key_census (ADR 0030 H0: no action sets two fields in one key slot).
#                ALL 11612 -> 11614 (+2), NOIMPORTED 7049 -> 7051 (+2), TIERCOMMIT 212 -> 213 (+1) — 2026-09-27:
#                ADR 0030 S2: + 1 pass (tail_return_owned_value_moves), + 1 squeue row
#                (receiver_chain_temp_dropped_after_borrowed_local_refused); two imported ports DISABLED
#                with that row as ground (still registered, so no count moves for them).
#                ALL 11614 -> 11622 (+8), NOIMPORTED 7051 -> 7059 (+8), TIERCOMMIT 213 -> 210 (-3) — 2026-09-27:
#                fix/std-outside: + 4 pass, + 7 fail (#695 x2, collect loans x3, Rc/Arc E0596 x2), 3 squeue rows closed
#                (their programs are fixtures now).
#                ALL 11622 -> 11630 (+8), NOIMPORTED 7059 -> 7067 (+8), TIERCOMMIT 210 -> 210 — 2026-09-27: ADR 0030 S1
#                (codegen signature ABI): + 8 pass.
#                ALL 11630 -> 11631 (+1), NOIMPORTED 7067 -> 7068 (+1), TIERCOMMIT 210 -> 210 — 2026-09-27: ADR 0030 S2
#                (value-block tails): + 1 pass (match_as_value_block_tail).
#                ALL 11631 -> 11632 (+1), NOIMPORTED 7068 -> 7069 (+1), TIERCOMMIT 210 -> 210 — 2026-09-27: ADR 0030
#                HIR pass: + 1 pass (hir_let_forms_in_every_position).
#                ALL 11632 -> 11633 (+1), NOIMPORTED 7069 -> 7070 (+1), TIERCOMMIT 210 -> 210 — 2026-09-27: ADR 0030
#                HIR: + 1 pass (hir_expression_exits).
#                ALL 11633 -> 11634 (+1), NOIMPORTED 7070 -> 7071 (+1), TIERCOMMIT 210 -> 209 (-1) — 2026-09-27: ADR 0030
#                HIR destructuring assignment: + 2 pass, squeue row destructuring_assign_drop_wrong closed.
#                ALL 11634 -> 11634, NOIMPORTED 7071 -> 7071, TIERCOMMIT 209 -> 208 (-1) — 2026-09-27: ADR 0030 HIR
#                `while` -> `loop`: squeue row break_value_in_for_while_admitted closed (E0571), its program a fail fixture.
#                ALL 11634 -> 11635 (+1), NOIMPORTED 7071 -> 7072 (+1), TIERCOMMIT 208 -> 208 — 2026-09-27: ADR 0030
#                HIR built-in macros: + 1 pass (hir_builtin_macros_expand).
#                ALL 11635 -> 11641 (+6), NOIMPORTED 7072 -> 7078 (+6), TIERCOMMIT 208 -> 207 (-1) — 2026-09-27: ADR 0030
#                HIR labels: + 3 pass (hir_labeled_blocks_and_loop_tails, labeled_block_drops_closures_try,
#                loop_break_values_infer_as_one_type), + 4 fail (break_inside_closure_refused,
#                break_through_closure_refused = squeue row break_through_closure_admitted closed,
#                continue_to_labeled_block_refused, unlabeled_break_in_labeled_block_refused).
#                ALL 11641 -> 11645 (+4), NOIMPORTED 7078 -> 7082 (+4), TIERCOMMIT 207 -> 207 — 2026-09-27: ADR 0030 L0
#                (#[lang]): + 4 fail (lang_item_unknown_refused, lang_item_duplicate_refused,
#                impl_copy_non_copy_field_refused, impl_copy_non_copy_variant_refused — E0204); + 1 pass
#                (attr_name_eq_literal_form_parses) = squeue row attr_name_eq_literal_form_refused closed, -1 squeue.
#                ALL 11645 -> 11646 (+1), NOIMPORTED 7082 -> 7083 (+1), TIERCOMMIT 206 -> 206 — 2026-09-27: ADR 0030 L0
#                slice 2b (Option/Result): + 1 fail (try_on_user_result_without_try_refused, E0277).
#                ALL 11646 -> 11648 (+2), NOIMPORTED 7083 -> 7085 (+2), TIERCOMMIT 206 -> 207 (+1) — 2026-09-27: ADR 0030
#                L0 expansion hygiene: + 1 pass (macro_expansion_hygiene_homonyms), + 1 squeue row
#                (user_type_homonym_of_stdlib_type_link_refused, found by it).
#                ALL 11648 -> 11678 (+30), NOIMPORTED 7085 -> 7115 (+30), TIERCOMMIT 207 -> 205 (-2) — 2026-09-27: ADR 0030
#                S3.1 (one usefulness matrix): + 30 battery catches as fixtures (tests/logos/{fail,pass}/exh_*), 2 squeue
#                rows closed into pass fixtures (range_pattern_full_span_refused, let_single_variant_enum_refused);
#                match_arm_after_catchall and spec pat_diag_3 move fail -> pass (the arm-after-`_` is rustc's warning).
#                ALL 11678 -> 11680 (+2), NOIMPORTED 7115 -> 7117 (+2), TIERCOMMIT 205 -> 204 (-1) — 2026-09-27: ADR 0030
#                S3: the `&P` arm test is the one pattern tester — squeue reference_range_pattern_wrong (#517) closed
#                into a pass fixture, + 2 pass (ref_pattern_inner_shapes, ref_pattern_expr_match_inner_shapes).
#                ALL 11680 -> 11682 (+2), NOIMPORTED 7117 -> 7119 (+2), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (default binding mode): + 2 pass (at_binding_under_default_ref_mode, let_else_ref_aggregate_refutable).
#                ALL 11682 -> 11685 (+3), NOIMPORTED 7119 -> 7122 (+3), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (variant payload sub-patterns): + 3 pass (variant_payload_scalar_subpatterns, variant_payload_ref_binder,
#                variant_payload_structural_subpatterns).
#                ALL 11685 -> 11688 (+3), NOIMPORTED 7122 -> 7125 (+3), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (slice patterns through the one tester; the slot convention at reference-typed positions): + 3 pass
#                (slice_patterns_one_tester, nested_pattern_under_ref_position, slice_subpattern_in_tuple_and_payload).
#                ALL 11688 -> 11691 (+3), NOIMPORTED 7125 -> 7128 (+3), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (the PatStr carrier): + 2 pass (string_literal_patterns_everywhere, struct_field_literal_patterns),
#                + 1 fail (string_literal_pattern_on_string_refused); spec pat_diag_1__str-position moved fail -> pass.
#                ALL 11691 -> 11692 (+1), NOIMPORTED 7128 -> 7129 (+1), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S2
#                (a tail match arm returns through the one unwind): + 1 pass (tail_match_arms_drop_the_frame).
#                ALL 11692 -> 11693 (+1), NOIMPORTED 7129 -> 7130 (+1), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (moving binders in payload subs carried): + 1 pass (payload_moving_binders).
#                ALL 11693 -> 11694 (+1), NOIMPORTED 7130 -> 7131 (+1), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (guard bindings dead on both edges, BIR): + 1 pass (guard_bindings_in_loop).
#                ALL 11694 -> 11695 (+1), NOIMPORTED 7131 -> 7132 (+1), TIERCOMMIT 204 -> 204 — 2026-09-27: a generic
#                enum's type args in the mangled instance key: + 1 pass (generic_enum_type_args_distinct_instances).
#                ALL 11695 -> 11696 (+1), NOIMPORTED 7132 -> 7133 (+1), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (bare value names are tests at every door): + 1 pass (value_patterns_in_containers).
#                ALL 11696 -> 11697 (+1), NOIMPORTED 7133 -> 7134 (+1), TIERCOMMIT 204 -> 204 — 2026-09-27: ADR 0030 S3
#                (`|&x|` closure params are reference patterns): + 1 pass (closure_ref_pattern_params).
#                ALL 11697 -> 11698 (+1), NOIMPORTED 7134 -> 7135 (+1), TIERCOMMIT 204 -> 204 — 2026-09-28: partial moves
#                kept: + 1 pass (partial_moves_kept).
#                ALL 11698 -> 11700 (+2), NOIMPORTED 7135 -> 7137 (+2), TIERCOMMIT 204 -> 204 — 2026-09-28: format-family
#                macros with no arguments: + 1 pass (zero_arg_format_macros), + 1 fail
#                (format_macro_without_format_string_refused).
#                ALL 11700 -> 11701 (+1), NOIMPORTED 7137 -> 7138 (+1), TIERCOMMIT 204 -> 204 — 2026-09-28: ADR 0030 S3
#                (`&mut [T]` slice patterns): + 1 pass (mutable_slice_patterns).
#                ALL 11701 -> 11702 (+1), NOIMPORTED 7138 -> 7139 (+1), TIERCOMMIT 204 -> 204 — 2026-09-28: thin-ref
#                binders and array args: + 1 pass (array_ref_binders).
#                ALL 11702 -> 11703 (+1), NOIMPORTED 7139 -> 7140 (+1), TIERCOMMIT 204 -> 204 — 2026-09-28: symbolic
#                array lengths, const temporaries: + 1 pass (const_generic_arrays_and_const_temps).
#                ALL 11703 -> 11705 (+2), NOIMPORTED 7140 -> 7142 (+2), TIERCOMMIT 204 -> 204 — 2026-09-28: Box
#                deref-moves and drop elaboration: + 2 pass (box_deref_move_drops,
#                conditional_partial_move_drop_order).
#                ALL 11705 -> 11713 (+8), NOIMPORTED 7142 -> 7150 (+8), TIERCOMMIT 204 -> 204 — 2026-09-28: memory
#                safety round: + 8 pass (loop_conditional_move_flags, index_mut_write_drops_old, ref_to_fat_reseat,
#                assoc_projection_values_move_and_drop, deref_of_temporary_extended, loop_break_aggregate_values,
#                branch_arms_unsize_to_expected_dyn, generic_static_calls_move_args).
#                ALL 11713 -> 11718 (+5), NOIMPORTED 7150 -> 7155 (+5), TIERCOMMIT 204 -> 204 — 2026-09-28: `&T: Ord`,
#                by-value method probe, owning-dyn elision, 2024 tail temporaries: + 4 pass (ord_for_references,
#                ref_receiver_prefers_referent_method, owning_dyn_is_no_elision_position,
#                block_tail_temporaries_drop_first), + 1 fail (owning_dyn_two_elided_inputs_refused).
#                ALL 11718 -> 11721 (+3), NOIMPORTED 7155 -> 7158 (+3), TIERCOMMIT 204 -> 206 (+2) — 2026-09-28: squeue
#                row dyn_default_object_lifetime_refused (#674, tier 3) CLOSED and landed as pass
#                owning_dyn_param_is_no_elision_input; + 3 tier-1 squeue rows (#699 ufcs_trait_path_peels_every_reference,
#                #700 double_ref_receiver_collapsed_before_dispatch, #701 if_let_scrutinee_temporary_dropped_after_else).
#                ALL 11721 -> 11724 (+3), NOIMPORTED 7158 -> 7161 (+3), TIERCOMMIT 206 -> 207 (+1) — 2026-09-28: literal
#                width behind references: + 1 pass (literal_behind_reference_takes_expected_type), + 1 fail
#                (int_reference_width_mismatch_refused), + 1 tier-3 squeue row (#702 let_bound_reference_to_literal_refused).
#                ALL 11724 -> 11725 (+1), NOIMPORTED 7161 -> 7162 (+1), TIERCOMMIT 207 -> 206 (-1) — 2026-09-28: squeue
#                #527 constant_promotion_refused CLOSED (landed as pass literal_reference_is_const_promoted), #518
#                vec_literal_elem_type_ignores_call_site_wrong tier 1 -> 3 (now refused), + 1 pass
#                (array_literal_elements_take_element_type).
#                ALL 11725 -> 11726 (+1), NOIMPORTED 7162 -> 7163 (+1), TIERCOMMIT 206 -> 206 — 2026-09-28: ADR 0030
#                S3.3a (binding-mode `@` subs carried): + 1 pass (payload_at_binding_modes).
#                ALL 11726 -> 11727 (+1), NOIMPORTED 7163 -> 7164 (+1), TIERCOMMIT 206 -> 206 — 2026-09-28: ADR 0030
#                S3.4a (one mlir match door): + 1 pass (match_one_door); squeue let_ref_mut_binding_crash tier 3 -> 2
#                (compiles now, leaks the borrowed temporary).
#                ALL 11727 -> 11728 (+1), NOIMPORTED 7164 -> 7165 (+1), TIERCOMMIT 206 -> 206 — 2026-09-28: ADR 0030
#                S3.4b (one sema match lowering): + 1 pass (match_core_unit_arms).
#                ALL 11728 -> 11730 (+2), NOIMPORTED 7165 -> 7167 (+2), TIERCOMMIT 206 -> 206 — 2026-09-28: grammar
#                `;` after block-like statements: + 1 pass (semicolon_after_block_statements), + 1 fail
#                (match_semicolon_arms_unify).
#                ALL 11730 -> 11731 (+1), NOIMPORTED 7167 -> 7168 (+1), TIERCOMMIT 206 -> 205 (-1) — 2026-09-28: grammar,
#                Rust item syntax: + 2 pass (rust_item_syntax, gat_lifetime_projection_refused), squeue #587
#                gat_lifetime_projection_refused CLOSED (-1 tier-3 row).
#                ALL 11731 -> 11732 (+1), NOIMPORTED 7168 -> 7169 (+1), TIERCOMMIT 205 -> 203 (-2) — 2026-09-28: grammar, Rust literal syntax: + 3 pass (rust_literal_syntax; byte_char_literal_refused #577 and raw_byte_string_literal_refused #636 closed, 2 tier-3 squeue rows).
#                ALL 11732 -> 11732 (+0), NOIMPORTED 7169 -> 7169 (+0), TIERCOMMIT 203 -> 202 (-1) — 2026-09-28: squeue empty_statement_refused #621 closed (a lone `;`, 05ac2f82b), landed as pass.
#                ALL 11732 -> 11733 (+1), NOIMPORTED 7169 -> 7170 (+1), TIERCOMMIT 202 -> 202 (+0) — 2026-09-28: grammar, attributes in every position: + 1 pass (rust_attribute_positions).
#                ALL 11733 -> 11733 (+0), NOIMPORTED 7170 -> 7170 (+0), TIERCOMMIT 202 -> 201 (-1) — 2026-09-28: squeue cfg_all_any_empty_refused #617 closed, landed as pass.
#                ALL 11733 -> 11733 (+0), NOIMPORTED 7170 -> 7170 (+0), TIERCOMMIT 201 -> 200 (-1) — 2026-09-28: squeue lifetime_self_receiver_refused #679 closed (2f0bf0774), landed as pass.
#                ALL 11733 -> 11734 (+1), NOIMPORTED 7170 -> 7171 (+1), TIERCOMMIT 200 -> 200 (+0) — 2026-09-28: grammar, assignment as an expression: + 1 pass (assignment_expressions).
#                ALL 11734 -> 11734 (+0), NOIMPORTED 7171 -> 7171 (+0), TIERCOMMIT 200 -> 199 (-1) — 2026-09-28: squeue assignment_as_expression_refused #614 closed, landed as pass.
#                ALL 11734 -> 11735 (+1), NOIMPORTED 7171 -> 7172 (+1), TIERCOMMIT 199 -> 199 (+0) — 2026-09-28: Deem reds: + 1 pass (borrowing_drop_order_at_return).
#                ALL 11735 -> 11737 (+2), NOIMPORTED 7172 -> 7174 (+2), TIERCOMMIT 199 -> 200 (+1) — 2026-09-28: #16 closed (+1 pass localvec_homonym_listcomp_drops), #327 lint (+1 tier-commit test logos_00_wany_ref_ctor_lint).
#                ALL 11737 -> 11739 (+2), NOIMPORTED 7174 -> 7176 (+2), TIERCOMMIT 200 -> 200 (+0) — 2026-09-28: #437 Writ resolvers check ownership: + 2 pass (writ_foreign_slot_get_refused, writ_foreign_root_refused).
#                ALL 11739 -> 11740 (+1), NOIMPORTED 7176 -> 7177 (+1), TIERCOMMIT 200 -> 201 (+1) — 2026-09-28: adv1_multi_impl_shape left the nonglob pass half for squeue row inherent_impl_same_method_one_funcinfo_ice (#703); +fail impl_generic_template_raw_read_refused; +squeue gate test.
#                ALL 11740 -> 11740 (+0), NOIMPORTED 7177 -> 7177 (+0), TIERCOMMIT 201 -> 198 (-3) — 2026-09-28: closed squeue rows refcell_replace_noncopy_refused, derive_default_nonpod_field_refused, receiver_chain_temp_dropped_after_borrowed_local_refused joined the nonglob pass half (their gate tests left).
#                ALL 11740 -> 11741 (+1), NOIMPORTED 7177 -> 7178 (+1), TIERCOMMIT 198 -> 198 (+0) — 2026-09-28: +fail const_fn_not_parsed.
#                ALL 11741 -> 11741 (+0), NOIMPORTED 7178 -> 7178 (+0), TIERCOMMIT 198 -> 197 (-1) — 2026-09-28: closed squeue inherent_impl_same_method_one_funcinfo_ice (#703) rejoined the nonglob pass half.
#                ALL 11741 -> 11741 (+0), NOIMPORTED 7178 -> 7178 (+0), TIERCOMMIT 197 -> 196 (-1) — 2026-09-28: closed squeue let_ref_mut_binding_crash (#595) joined the nonglob pass half.
#                ALL 11741 -> 11745 (+4), NOIMPORTED 7178 -> 7182 (+4), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +3 pass or_ref_binders_swapped, or_bindings_shared_storage, or_binders_move_drop; +1 fail cast_unit_block_to_int (ADR 0030 S3.3b).
#                ALL 11745 -> 11747 (+2), NOIMPORTED 7182 -> 7184 (+2), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +1 pass const_patterns_structural, +1 fail const_array_pattern_length_mismatch (ADR 0030 S3, const patterns).
#                ALL 11747 -> 11748 (+1), NOIMPORTED 7184 -> 7185 (+1), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +1 pass tail_match_temporaries_dropped (ADR 0030 S3 matrix re-run).
#                ALL 11748 -> 11789 (+41), NOIMPORTED 7185 -> 7226 (+41), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +41 pass s4_* — the S4 audit-cluster members S4.1 turned green (ADR 0030 S4.1).
#                ALL 11789 -> 11792 (+3), NOIMPORTED 7226 -> 7229 (+3), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +3 fail cast_u32_as_char_refused, shared_ref_to_mut_ptr_refused, raw_ptr_to_ref_coercion_refused (ADR 0030 S4.2).
#                ALL 11792 -> 11792 (+0), NOIMPORTED 7229 -> 7229 (+0), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +3 fail S4.2 refusals; char_as_f64_unsigned moved pass -> fail (its cast is E0604 now).
#                ALL 11792 -> 11795 (+3), NOIMPORTED 7229 -> 7232 (+3), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +3 pass s4_* (S4.3 greens).
#                ALL 11795 -> 11801 (+6), NOIMPORTED 7232 -> 7238 (+6), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +6 pass own_* (ADR 0030 S5.1).
#                ALL 11801 -> 11802 (+1), NOIMPORTED 7238 -> 7239 (+1), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +1 pass own_break_value_before_drops (ADR 0030 S5.1b).
#                ALL 11802 -> 11803 (+1), NOIMPORTED 7239 -> 7240 (+1), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +1 pass own_uninit_let_flag (ADR 0030 S5.2).
#                ALL 11803 -> 11806 (+3), NOIMPORTED 7240 -> 7243 (+3), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +3 fail cast_unit_{literal,binding,loop_cond}_refused (#704).
#                ALL 11806 -> 11810 (+4), NOIMPORTED 7243 -> 7247 (+4), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +3 pass plc_*, +1 fail plc_index_mut_value_type_refused (ADR 0030 S6.1).
#                ALL 11810 -> 11816 (+6), NOIMPORTED 7247 -> 7253 (+6), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: +6 pass lit_* (ADR 0030 S7.1).
#                ALL 11816 -> 11816 (+0), NOIMPORTED 7253 -> 7253 (+0), TIERCOMMIT 196 -> 195 (-1) — 2026-09-29: closed squeue let_tuple_literal_width_from_later_use_refused (#500) joins the pass half (ADR 0030 S7.1).
#                ALL 11816 -> 11817 (+1), NOIMPORTED 7253 -> 7254 (+1), TIERCOMMIT 195 -> 195 (+0) — 2026-09-29: S7.2 +1 pass fixture lit_array_var_unsizes_to_slice (nonglob).
#                ALL 11817 -> 11820 (+3), NOIMPORTED 7254 -> 7257 (+3), TIERCOMMIT 195 -> 195 (+0) — 2026-09-29: S4.4a +3 fail fixtures static_call_literal_overflow, static_call_array_literal_overflow, closure_call_literal_overflow (fail tier: not in the direct-door corpus).
#                ALL 11820 -> 11822 (+2), NOIMPORTED 7257 -> 7259 (+2), TIERCOMMIT 195 -> 196 (+1) — 2026-09-29: S4.4a +1 fail deref_coerce_arg_pointee_region_fail (split from ptr_coercion_call_arg_pointee_region_fail), +1 squeue row len_returns_i64_not_usize (#705).
#                ALL 11822 -> 11827 (+5), NOIMPORTED 7259 -> 7264 (+5), TIERCOMMIT 196 -> 196 (+0) — 2026-09-29: S4.4b +1 pass lub_arms_fn_pointer, +4 fail lub_break_mut_then_shared_refused, lub_{if,match}_arm_literal_overflow, lub_break_literal_overflow.
#                ALL 11827 -> 11829 (+2), NOIMPORTED 7264 -> 7266 (+2), TIERCOMMIT 196 -> 197 (+1) — 2026-09-29: S4.4c +1 pass lub_array_elems, +1 squeue row str_in_composite_annotation_resolves_to_u8_slice (#706).
#                ALL 11829 -> 11834 (+5), NOIMPORTED 7266 -> 7271 (+5), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S4.5 +1 pass cast_closure_to_fn_ptr, +4 fail cast_{ref_to_int,char_to_float,bool_to_float,ptr_to_ref}_refused.
#                ALL 11834 -> 11833 (-1), NOIMPORTED 7271 -> 7270 (-1), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S4.5: cast_bool_to_float_refused withdrawn (bool -> float is the avg-over-bool ruling), net +1 pass +3 fail.
#                ALL 11833 -> 11835 (+2), NOIMPORTED 7270 -> 7272 (+2), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S4.6 +1 pass lub_dyn_arms, +1 fail lub_dyn_arm_missing_impl.
#                ALL 11835 -> 11836 (+1), NOIMPORTED 7272 -> 7273 (+1), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S5.4 +1 pass own_closure_param_moved_on_branch.
#                ALL 11836 -> 11837 (+1), NOIMPORTED 7273 -> 7274 (+1), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: +1 pass vec_nested_annotated_element_hint (S4.4c regression fix).
#                ALL 11837 -> 11838 (+1), NOIMPORTED 7274 -> 7275 (+1), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S6.4 +1 pass plc_tuple_index_through_deref.
#                ALL 11838 -> 11839 (+1), NOIMPORTED 7275 -> 7276 (+1), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S6.5 +1 fail plc_compound_no_op_assign_refused.
#                ALL 11839 -> 11840 (+1), NOIMPORTED 7276 -> 7277 (+1), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S6.5 +1 pass plc_index_through_returned_array_ref.
#                ALL 11840 -> 11841 (+1), NOIMPORTED 7277 -> 7278 (+1), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S7.5 +1 pass lit_not_literal_takes_use_type.
#                ALL 11841 -> 11843 (+2), NOIMPORTED 7278 -> 7280 (+2), TIERCOMMIT 197 -> 197 (+0) — 2026-09-29: S6.7 +2 fail plc_deref_write_{type_mismatch_refused,literal_overflow}.
#                ALL 11843 -> 11844 (+1), NOIMPORTED 7280 -> 7281 (+1), TIERCOMMIT 197 -> 198 (+1) — 2026-09-29: +1 squeue row static_call_resolves_homonym_type_fn_admits (#707).
#                ALL 11844 -> 11849 (+5), NOIMPORTED 7281 -> 7286 (+5), TIERCOMMIT 198 -> 199 (+1) — 2026-09-30: ADR 0030 C-INF: +pass cinf_literal_generic_args, +pass cinf_vec_literal_elem_from_use (squeue row closed), +fail cinf_generic_arr_literal_overflow, +fail cinf_deferred_bound_refused, squeue +array_call_result_index_crash +array_type_not_copy_refused.
#                ALL 11849 -> 11851 (+2), NOIMPORTED 7286 -> 7288 (+2), TIERCOMMIT 199 -> 201 (+2) — 2026-09-30: ADR 0030 C-INF (b): squeue +mem_swap_is_unsafe_raw_pointer_refused +array_map_missing_refused.
#                ALL 11851 -> 11851 (+0), NOIMPORTED 7288 -> 7288 (+0), TIERCOMMIT 201 -> 200 (-1) — 2026-09-30: ADR 0030 C-INF: squeue let_bound_reference_to_literal_refused closed into pass cinf_let_bound_reference_to_literal.
#                ALL 11851 -> 11852 (+1), NOIMPORTED 7288 -> 7289 (+1), TIERCOMMIT 200 -> 200 (+0) — 2026-09-30: ADR 0030 C-EXP.1: +pass cexp_expected_type_scope.
#                ALL 11852 -> 11853 (+1), NOIMPORTED 7289 -> 7290 (+1), TIERCOMMIT 200 -> 200 (+0) — 2026-09-30: ADR 0030 C-EXP.2b: fail aggregate_unsize_generic_field_literal_overrefusal closed into pass cexp_generic_field_literal_unsize; +pass cexp_struct_literal_shape.
#                ALL 11853 -> 11855 (+2), NOIMPORTED 7290 -> 7292 (+2), TIERCOMMIT 200 -> 201 (+1) — 2026-09-30: ADR 0030 C-EXP.2b: fail bc_aggscrutpair_temp_scrut_receiver_reuse -> pass ..._admit (rustc accepts), +fail bc_aggscrutpair_temp_scrut_binder_used_after_reuse, squeue +const_item_borrow_returned_dangles_run.
#                ALL 11855 -> 11858 (+3), NOIMPORTED 7292 -> 7295 (+3), TIERCOMMIT 201 -> 200 (-1) — 2026-09-30: ADR 0030 S0: +pass s0_generic_loop_break_value, s0_local_shadows_diverging_fn, s0_const_item_borrow_promoted (squeue closed), bc_const_item_return_ref_promoted_admit (was fail); +fail s0_negated_literal_unsigned_refused.
#                ALL 11858 -> 11858 (+0), NOIMPORTED 7295 -> 7296 (+1), TIERCOMMIT 200 -> 202 (+2) — 2026-09-30: ADR 0030 S0 gate sample: fail bc_backedge_field_lend_flow_refuse + imported fail nll/wf-self-type had gone silent -> squeue rows.
#                ALL 11858 -> 11858 (+0), NOIMPORTED 7296 -> 7297 (+1), TIERCOMMIT 202 -> 203 (+1) — 2026-09-30: ADR 0030 C-EXP.2d gate sample: imported fail borrowck/copy-suggestion-region-vid had gone silent -> squeue row.
#                ALL 11858 -> 11890 (+32), NOIMPORTED 7297 -> 7329 (+32), TIERCOMMIT 203 -> 202 (-1) — 2026-10-01: S0-S7 gap round: +28 pass fixtures gap1001_* (27 cluster representatives + 1 admit twin) and deferred_let_without_type (squeue row closed, tier_commit -1); +4 fail fixtures gap1001_*.
#                ALL 11890 -> 11894 (+4), NOIMPORTED 7329 -> 7333 (+4), TIERCOMMIT 202 -> 206 (+4) — 2026-10-01: +4 squeue rows (the S0-S7 gap audit's clusters outside ADR 0030: #716-#719).
#                ALL 11894 -> 11896 (+2), NOIMPORTED 7333 -> 7337 (+4), TIERCOMMIT 206 -> 209 (+3) — 2026-10-01: long-red re-triage: 3 str _admit pins -> fail *_sig_fail, residency dangle fail -> pass (runtime #437); 3 holes -> squeue rows (tier_commit +3); +2 fail twins; -2 imported fail moved to squeue.
#                ALL 11896 -> 11902 (+6), NOIMPORTED 7337 -> 7343 (+6), TIERCOMMIT 209 -> 209 (+0) — 2026-10-01: S8 row 1 (E0133 on the call): +1 pass s8_unsafe_fn_pointer_admit, +5 fail s8_*.
#                ALL 11902 -> 11903 (+1), NOIMPORTED 7343 -> 7344 (+1), TIERCOMMIT 209 -> 209 (+0) — 2026-10-01: S8 row 2: +1 fail s8_user_panic_fn_is_not_divergent.
#                ALL 11903 -> 11904 (+1), NOIMPORTED 7344 -> 7345 (+1), TIERCOMMIT 209 -> 209 (+0) — 2026-10-01: S8 row 3: +1 pass s8_generic_bitwise_operator_struct.
#                ALL 11904 -> 11907 (+3), NOIMPORTED 7345 -> 7348 (+3), TIERCOMMIT 209 -> 208 (-1) — 2026-10-01: S8 row 4: +3 pass s8_probe_*; squeue row dst_method_receiver_no_reborrow_admits (#722) closed -> fail/sd_dst_view_blocks_mut_receiver (tier_commit -1).
#                ALL 11907 -> 11909 (+2), NOIMPORTED 7348 -> 7350 (+2), TIERCOMMIT 208 -> 207 (-1) — 2026-10-01: +2 pass impl_for_concrete_tuple (squeue #678 closed, tier_commit -1) / impl_trait_for_tuple_no_type_params; +1 fail s8_e0133_tuple_receiver.
#                ALL 11909 -> 11909 (+0), NOIMPORTED 7350 -> 7350 (+0), TIERCOMMIT 207 -> 206 (-1) — 2026-10-01: squeue hashmap_str_key_borrow_escapes_admitted closed -> fail/hashmap_str_key_borrow_escapes (S8 row 4, B-it-09 retired).
#                ALL 11909 -> 11908 (-1), NOIMPORTED 7350 -> 7349 (-1), TIERCOMMIT 206 -> 206 (+0) — 2026-10-02: gate el_hashable_agreement retired: #340 derives the index admission from the impls.
#                ALL 11908 -> 11930 (+22), NOIMPORTED 7349 -> 7371 (+22), TIERCOMMIT 206 -> 206 (+0) — 2026-10-03, branch `deem` (Rust typing + explanations): +23 pass/fail fixtures, -2 retired fail fixtures (wql_arith_wide_int_fail, wql_udf_wide_int_ret_fail), +1 gate plan_ground_facts.
#                ALL 11930 -> 11931 (+1), NOIMPORTED 7371 -> 7372 (+1), TIERCOMMIT 206 -> 206 (+0) — 2026-10-03, branch `deem` E8 (#349): +1 pass wql_gpath_magic_e2e.
#                ALL 11931 -> 11932 (+1), NOIMPORTED 7372 -> 7373 (+1), TIERCOMMIT 206 -> 206 (+0) — 2026-10-03, branch `deem` (#353): +1 pass wql_str_lit_escape_e2e.
#                ALL 11932 -> 11934 (+2), NOIMPORTED 7373 -> 7375 (+2), TIERCOMMIT 206 -> 206 (+0) — 2026-10-03, branch `deem` E9a (facts): +1 pass wql_rel_fact_e2e, +1 fail wql_rel_fact_type_fail.
#                ALL 11934 -> 11935 (+1), NOIMPORTED 7375 -> 7376 (+1), TIERCOMMIT 206 -> 206 (+0) — 2026-10-03, branch `deem` E9b (demand): +1 pass wql_rel_demand_e2e.
#                ALL 11935 -> 11935 (+0), NOIMPORTED 7376 -> 7376 (+0), TIERCOMMIT 206 -> 205 (-1) — 2026-10-03 (main, merged into `deem`): squeue double_ref_receiver_collapsed_before_dispatch closed -> pass/double_ref_receiver_through_ref_impl (S8 rows 4-5).
#                ALL 11935 -> 11936 (+1), NOIMPORTED 7376 -> 7377 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-03 (main, merged into `deem`): +1 pass s8_ufcs_two_traits (S8 row 6, UFCS through resolve_trait_item_).
#                ALL 11936 -> 11937 (+1), NOIMPORTED 7377 -> 7378 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-03, branch `deem`: +1 gate souffle_oracle (Soufflé as an independent oracle for Deem's Datalog).
#                ALL 11937 -> 11938 (+1), NOIMPORTED 7378 -> 7379 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-03 (main, merged into `deem`): +1 pass has_trait_named_sees_derives (#723).
#                ALL 11938 -> 11942 (+4), NOIMPORTED 7379 -> 7383 (+4), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-03: #726 deem_source_distinct (pass), deem_source_distinct_bad_{col,ty} (fail), logos_09_plan_distinct_declared (gate).
#                ALL 11942 -> 11944 (+2), NOIMPORTED 7383 -> 7385 (+2), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-03: #352 mapping_hidden_rel_cross_pkg_e2e (pass), wql_mapping_hidden_rel_fail (fail).
#                ALL 11944 -> 11945 (+1), NOIMPORTED 7385 -> 7386 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-03, branch `deem` (#347 NDV consumer): +1 pass wql_join_ndv_order_e2e.
#                ALL 11945 -> 11948 (+3), NOIMPORTED 7386 -> 7389 (+3), TIERCOMMIT 205 -> 205 (+0) — 2026-10-03, branch `deem`: gate souffle_oracle split into four shards souffle_oracle_0..3 over every wql_/deem_ fixture (-1 +4).
#                ALL 11948 -> 11949 (+1), NOIMPORTED 7389 -> 7390 (+1), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-03: s8_trait_item_shape_impls (ADR 0030 S8 row 6: a bound's method at a structural Self) joins the nonglob half.
#                ALL 11949 -> 11951 (+2), NOIMPORTED 7390 -> 7392 (+2), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-03: s8_trait_item_method_generics + s8_trait_item_trait_args (ADR 0030 S8 row 6) join the nonglob half.
#                ALL 11951 -> 11952 (+1), NOIMPORTED 7392 -> 7393 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-03, branch `deem` E9e: +1 pass wql_rel_demand_chain_e2e.
#                ALL 11952 -> 11953 (+1), NOIMPORTED 7393 -> 7394 (+1), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-03: s8_trait_item_str_ref_self (ADR 0030 S8 row 6: Self = &str) joins the nonglob half.
#                ALL 11953 -> 11954 (+1), NOIMPORTED 7394 -> 7395 (+1), TIERCOMMIT 205 -> 206 (+1) — (main, merged into `deem`) 2026-10-03: squeue row raw_ptr_impl_method_refused (#727, ADR 0030 S8 row 6) joins the tier_commit set.
#                ALL 11954 -> 11955 (+1), NOIMPORTED 7395 -> 7396 (+1), TIERCOMMIT 206 -> 206 (+0) — 2026-10-04, branch `deem`: +1 pass wql_incr_epoch_atomic_e2e (the insert-only `<q>_epoch` is one outcome).
#                ALL 11955 -> 11956 (+1), NOIMPORTED 7396 -> 7397 (+1), TIERCOMMIT 206 -> 206 (+0) — (main, merged into `deem`) 2026-10-03: generic_bound_assoc_fn_takes_trait_impl (squeue #510 closed by ADR 0030 S8 row 6, tier_commit -1) joins the nonglob half; squeue row concrete_tuple_impl_bound_refused (#728) opens (tier_commit +1).
#                ALL 11956 -> 11956 (+0), NOIMPORTED 7397 -> 7397 (+0), TIERCOMMIT 206 -> 205 (-1) — (main, merged into `deem`) 2026-10-04: map_named_fn_item_collect (squeue #515 closed by ADR 0030 S8 row 6, tier_commit -1) joins the nonglob half.
#                ALL 11956 -> 11957 (+1), NOIMPORTED 7397 -> 7398 (+1), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-04: fail/generic_impl_own_bound_unmet_array (ADR 0030 S8 row 6: a generic impl answers a bound only where its own bounds hold).
#                ALL 11957 -> 11958 (+1), NOIMPORTED 7398 -> 7399 (+1), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-04: fail/str_from_raw_outside_unsafe (ADR 0030 S8 row 6: the intrinsic is named by its unsafe declaration).
#                ALL 11958 -> 11961 (+3), NOIMPORTED 7399 -> 7402 (+3), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-04: s8_parse_target_through_unwrap (+ fail/parse_target_unannotated_e0282, fail/parse_target_solution_not_fromstr; ADR 0030 S8 row 6: method generics as inference variables) joins the nonglob half.
#                ALL 11961 -> 11962 (+1), NOIMPORTED 7402 -> 7403 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-04, branch `deem`: +1 pass wql_order_undecided_step_e2e (the WG_UNDECIDED witness).
#                ALL 11962 -> 11963 (+1), NOIMPORTED 7403 -> 7404 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-04, branch `deem`: +1 pass wql_loop_join_order_e2e (a loop join under `order by` lost its source ordinal).
#                ALL 11963 -> 11966 (+3), NOIMPORTED 7404 -> 7407 (+3), TIERCOMMIT 205 -> 205 (+0) — 2026-10-04, branch `deem`: +3 fail wql_anti_var_later_step_fail, wql_anti_var_select_fail, wql_join_on_later_var_fail (a row var read outside its scope is a named error).
#                ALL 11966 -> 11967 (+1), NOIMPORTED 7407 -> 7408 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-04, branch `deem`: +1 pass wql_order_pred_base_e2e (the RJ_PREDBASE witness).
#                ALL 11967 -> 11968 (+1), NOIMPORTED 7408 -> 7409 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-04, branch `deem`: +1 fail wql_group_step_var_fail (a step var after `group by`).
#                ALL 11968 -> 11969 (+1), NOIMPORTED 7409 -> 7410 (+1), TIERCOMMIT 205 -> 205 (+0) — 2026-10-04, branch `deem`: +1 pass wql_rel_dead_e2e (a rel no reader reaches is not evaluated).
#                ALL 11969 -> 11970 (+1), NOIMPORTED 7410 -> 7411 (+1), TIERCOMMIT 205 -> 205 (+0) — (main, merged into `deem`) 2026-10-04: ADR 0030 S9 rows 1-2 fixture s9_decl_identity_impl_twins.
#                ALL 11970 -> 11973 (+3), NOIMPORTED 7411 -> 7414 (+3), TIERCOMMIT 205 -> 205 (+0) — 2026-10-04, branch `deem`: +1 pass wql_rel_wide_e2e (16 rels), +2 fail wql_rel_cap_overflow_fail, wql_agg_cap_overflow_fail (a fan overflow is a parse error).
#                ALL 11973 -> 11973 (+0), NOIMPORTED 7414 -> 7414 (+0), TIERCOMMIT 205 -> 203 (-2) — (main, merged into `deem`) 2026-10-04: squeue #709 and #728 closed (pass fixtures, row files gone), +1 s9_generic_fn_value_from_bound, -1 trait_engine_test retired with mono's TraitEngine.
#                ALL 11973 -> 11973 (+0), NOIMPORTED 7414 -> 7414 (+0), TIERCOMMIT 203 -> 203 (+0) — 2026-10-05, branch `deem`: +1 pass wql_rel_many_e2e (70 rels), -1 fail wql_rel_cap_overflow_fail (there is no rel cap left).
#                ALL 11973 -> 11974 (+1), NOIMPORTED 7414 -> 7415 (+1), TIERCOMMIT 203 -> 203 (+0) — 2026-10-05, branch `deem`: +1 pass wql_rel_sips_e2e (the magic-sets transformation).
#                ALL 11974 -> 11976 (+2), NOIMPORTED 7415 -> 7417 (+2), TIERCOMMIT 203 -> 199 (-4) — (main, merged into `deem`) 2026-10-04: S9 row 7 — squeue sized_supertrait_blocks_impl_refused, operator_bound_explicit_rhs_refused, #539, #641 closed; fixtures s9_impl_method_bound_implied, s9_impl_method_generic_bound_stricter.
#                ALL 11976 -> 11977 (+1), NOIMPORTED 7417 -> 7418 (+1) — 2026-10-05: fixture wql_step_many_terms_e2e (a join step's `on` keeps every conjunct).
#                ALL 11977 -> 11979 (+2), NOIMPORTED 7418 -> 7420 (+2) — 2026-10-05 dynamic consumer lists: +3 pass (wql_chain_wide_e2e, wql_agg_wide_e2e, wql_ty_dict_wide_e2e), +1 fail (wql_rel_cols13_fail), -2 fail (wql_agg_cap_overflow_fail, wql_ty_dict_overflow_fail — now pass fixtures).
#                ALL 11979 -> 11981 (+2), NOIMPORTED 7420 -> 7422 (+2) — 2026-10-05 fixed-table sweep 2: +1 pass wql_params_wide_e2e, +1 fail wql_ward_wide_split (wql_ward_capacity renamed wql_ward_wide_accept).
#                ALL 11981 -> 11984 (+3), NOIMPORTED 7422 -> 7425 (+3), TIERCOMMIT 199 -> 196 (-3) — (main, merged into `deem`) 2026-10-05: S9 row 6 — fixtures s9_coherence_disjoint_impls, s9_ufcs_trait_args_select_impl, s9_orphan_rule_admits_local; core_3_adv_blanket_specific pass -> fail; squeue #516 #550 #698 closed.
#                ALL 11984 -> 11985 (+1), NOIMPORTED 7425 -> 7426 (+1) — 2026-10-05: fixture wql_rel_sips_edge_e2e (demand through a traversal).
#                ALL 11985 -> 11987 (+2), NOIMPORTED 7426 -> 7428 (+2), TIERCOMMIT 196 -> 197 (+1) — (main, merged into `deem`) 2026-10-06: S9 row 8 — squeue #732 added; fixture s9_match_enum_binding_reassigned.
#                ALL 11987 -> 11988 (+1), NOIMPORTED 7428 -> 7429 (+1) — 2026-10-06: fixture writ_parse_typed_wide (a typed dense map or array keeps every entry).
#                ALL 11988 -> 11989 (+1), NOIMPORTED 7429 -> 7430 (+1) — 2026-10-06: fixture quote_deem_pkg (a deem item quoted into a named package).
#                ALL 11989 -> 11991 (+2), NOIMPORTED 7430 -> 7432 (+2) — 2026-10-06 (#729): fixtures wql_unknown_name_fail, wql_known_names_e2e.
#                ALL 11991 -> 11998 (+7), NOIMPORTED 7432 -> 7439 (+7), TIERCOMMIT 197 -> 195 (-2) — (main, merged into `deem`) 2026-10-06: S9 row 8 (vtable slots by impl identity, dyn compatibility)
#                ALL 11998 -> 12001 (+3), NOIMPORTED 7439 -> 7442 (+3), TIERCOMMIT 195 -> 195 (+0) — (main, merged into `deem`) 2026-10-06: S9 row 8 (a vtable per coercion)
#                ALL 12001 -> 12006 (+5), NOIMPORTED 7442 -> 7447 (+5), TIERCOMMIT 195 -> 195 (+0) — (main, merged into `deem`) 2026-10-06: S9 row 9 (operators typed by sema)
#                ALL 12006 -> 12009 (+3), NOIMPORTED 7447 -> 7450 (+3) — 2026-10-06 (#341): fixtures wql_ctr_col_hoist, wql_mapping_wide_e2e, gate logos_09_ctr_col_hoist.
#                ALL 12009 -> 12010 (+1), NOIMPORTED 7450 -> 7451 (+1) — 2026-10-06: fixture fail/wql_mapping_cols13_fail (a 13-column mapping rel, refused with the mapping item as its context).
#                ALL 12010 -> 12012 (+2), NOIMPORTED 7451 -> 7453 (+2) — 2026-10-06 (#362): fixture wql_ctr_point_parity, gate logos_09_ctr_point_parity.
#                ALL 12012 -> 12019 (+7), NOIMPORTED 7453 -> 7460 (+7), TIERCOMMIT 195 -> 195 (+0) — (main, merged into `deem`) 2026-10-06: S9 closed, S9a step A
#                ALL 12019 -> 12021 (+2), NOIMPORTED 7460 -> 7462 (+2), TIERCOMMIT 195 -> 196 (+1) — 2026-10-06 (ADR 0031 R0): fixture wql_core_shapes, gate logos_09_core_dump (tier_commit).
#                ALL 12021 -> 12022 (+1), NOIMPORTED 7462 -> 7463 (+1) — 2026-10-06 (ADR 0031 R2): fixture fail/wql_rel_aggr_order_fail (an aggregating rel body's `order by`, silently dropped before).
#                ALL 12022 -> 12023 (+1), NOIMPORTED 7463 -> 7464 (+1) — 2026-10-07 (ADR 0031 R6.4): fixture wql_empty_axis_e2e.
#                ALL 12023 -> 12024 (+1), NOIMPORTED 7464 -> 7465 (+1) — 2026-10-07 (ADR 0031 R6.6): fixture fail/wql_rel_aggr_having_fail (an aggregating rel body's `having`, silently not applied before).
#                ALL 12024 -> 12034 (+10), NOIMPORTED 7465 -> 7475 (+10), TIERCOMMIT 196 -> 195 (-1) — (main, merged into `deem`) 2026-10-07: S9a, S10 rows 1-4, S9b planned
#                ALL 12034 -> 12035 (+1), NOIMPORTED 7475 -> 7476 (+1), TIERCOMMIT 195 -> 196 (+1) — 2026-10-08 (ADR 0031 R8): gate logos_00_deem_layer_lint (tier_commit).
#                ALL 12035 -> 12041 (+6), NOIMPORTED 7476 -> 7482 (+6), TIERCOMMIT 196 -> 193 (-3) — (main, merged into `deem`) 2026-10-08: S9b rows 1-4 + cleanup, Q1 planned + row 1, #738 fixed
#                ALL 12041 -> 12042 (+1), NOIMPORTED 7482 -> 7483 (+1), TIERCOMMIT 193 -> 194 (+1) — 2026-10-08 (merge of origin/main into `deem`): the gate logos_00_deem_layer_lint (ADR 0031 R8), which the pin script's main-delta arithmetic does not see.
#                ALL 12042 -> 12044 (+2), NOIMPORTED 7483 -> 7485 (+2), TIERCOMMIT 194 -> 195 (+1, the gate) — 2026-10-08 (ADR 0031 R7.2): fixture wql_rel_scc_hoist_e2e + gate logos_09_scc_index_hoist.
#                ALL 12044 -> 12049 (+5), NOIMPORTED 7485 -> 7490 (+5), TIERCOMMIT 195 -> 196 (+1) — (main, merged into `deem`) 2026-10-08: #738 follow-ups, ast.hpp RES, L2 lint/docs fixes, Q1 values
#                ALL 12049 -> 12048 (-1), NOIMPORTED 7490 -> 7489 (-1), TIERCOMMIT 196 -> 195 (-1) — 2026-10-08 the same merge, MEASURED: the base-to-main arithmetic counted one tier_commit test more than this tree registers.
#                ALL 12048 -> 12054 (+6), NOIMPORTED 7489 -> 7495 (+6) — 2026-10-08 (ADR 0031 R4.1): +4 pass (wql_rel_col_u64_e2e, wql_rel_col_u128_e2e, wql_rel_col_user_type_e2e, wql_rel_col_literal_type_e2e), +3 fail (wql_rel_col_no_hash_fail, wql_rel_col_lit_range_fail, wql_rel_col_select_type_fail), -1 fail/wql_rel_col_noinj_fail (a u128 column is admitted now; its shape lives on as wql_rel_col_u128_e2e).
#                ALL 12054 -> 12055 (+1), NOIMPORTED 7495 -> 7496 (+1) — 2026-10-08 (ADR 0031 R4.3): fixture fail/wql_type_error_located_fail (a type error reported at its line:col in the query).
#                ALL 12055 -> 12056 (+1), NOIMPORTED 7496 -> 7497 (+1), TIERCOMMIT 195 -> 195 (+0) — (main, merged into `deem`) merge of origin/main: 2026-10-08: Q1 row 4c (generated code names what it did not import by path; extern fns are items of their package)
#                ALL 12056 -> 12059 (+3), NOIMPORTED 7497 -> 7500 (+3) — 2026-10-08 (ADR 0031 R4.4): pass/wql_wide_lit_e2e, fail/wql_str_int_compare_fail, fail/wql_wide_lit_signed_fail.
#                ALL 12059 -> 12059 (+0), NOIMPORTED 7500 -> 7500 (+0), TIERCOMMIT 195 -> 194 (-1) — (main, merged into `deem`) merge of origin/main: 2026-10-08: 8df5636dc #707's row leaves the ledger, its fail fixture's .expected; 0fd60ca41 Q1 row 4 traits
#                ALL 12059 -> 12061 (+2), NOIMPORTED 7500 -> 7502 (+2) — 2026-10-08 (ADR 0031 R4.5): pass/wql_const_typed_e2e, fail/wql_const_type_mismatch_fail.
#                ALL 12061 -> 12062 (+1), NOIMPORTED 7502 -> 7503 (+1), TIERCOMMIT 194 -> 194 (+0) — (main, merged into `deem`) merge of origin/main: 2026-10-08: Q1 4d part 1, c905dc453 (decl_pkg for __deem_bind; field_type_name / struct_field_count / struct_field_name; value_type_name in source spelling)
#                ALL 12062 -> 12063 (+1), NOIMPORTED 7503 -> 7504 (+1) — 2026-10-09 (ADR 0031 R4.5d): gate logos_09_ty_default (no pass fixture reads a name as the i64 baseline; tier_full).
#                ALL 12063 -> 12064 (+1), NOIMPORTED 7504 -> 7505 (+1), TIERCOMMIT 194 -> 194 (+0) — (main, merged into `deem`) merge of origin/main: 2026-10-09: Q1 4d (empty→all fallback removed, afc88e0ee)
#                ALL 12064 -> 12066 (+2), NOIMPORTED 7505 -> 7507 (+2) — 2026-10-09 (#737): pass/wql_whole_row_select_e2e, fail/wql_whole_row_select_fail.
#                ALL 12066 -> 12067 (+1), NOIMPORTED 7507 -> 7508 (+1) — 2026-10-09 (recursive min/max over any integer / bool, Ord): +pass/wql_rel_lattice_u64_e2e, +fail/wql_rel_lattice_str_fail, -fail/wql_rel_col_wide_int_fail (its u64 lattice is admitted now; the shape lives on as the pass fixture).
#                ALL 12067 -> 12068 (+1), NOIMPORTED 7508 -> 7509 (+1) — 2026-10-09 (lattice over str / Ord + Copy): fail/wql_rel_lattice_str_fail became pass/wql_rel_lattice_ord_e2e; +fail/wql_rel_lattice_no_ord_fail.
#                ALL 12068 -> 12070 (+2), NOIMPORTED 7509 -> 7511 (+2) — 2026-10-09 (tuple group keys): pass/wql_group_tuple_key_e2e, fail/wql_group_tuple_key_f64_fail.
#                ALL 12070 -> 12072 (+2), NOIMPORTED 7511 -> 7513 (+2) — 2026-10-09 (multi-key recursive aggregates): pass/wql_rel_lattice_multikey_e2e, fail/wql_rel_lattice_key_arity_fail.
#                ALL 12072 -> 12081 (+9), NOIMPORTED 7513 -> 7522 (+9), TIERCOMMIT 194 -> 194 (+0) — (main, merged into `deem`) merge of origin/main: 2026-10-09: Q1 closed (fb1f6b81a), lang-trait operators (b087dacbd), gate_lint NOT_GATES deem_fn_sig.sh (e5bd59e1c)
#                ALL 12081 -> 12082 (+1), NOIMPORTED 7522 -> 7523 (+1), TIERCOMMIT 194 -> 194 (+0) — 2026-10-09: merge of origin/deem dc5473b3a over 0df86f7d4: main's nonglob 4421 + deem's glob 237, measured by direct listing.
#                ALL 12082 -> 12088 (+6), NOIMPORTED 7523 -> 7529 (+6), TIERCOMMIT 194 -> 194 (+0) — 2026-10-09: raw_ptr_deref_forms_admitted (pass, nonglob) + five raw-pointer / cast fail fixtures (registry only).
#                ALL 12088 -> 12089 (+1), NOIMPORTED 7529 -> 7530 (+1), TIERCOMMIT 194 -> 194 (+0) — 2026-10-09: if_let_scrutinee_temp_drops_before_else (pass, nonglob).
#                ALL 12081 -> 12083 (+2), NOIMPORTED 7522 -> 7524 (+2) — 2026-10-09 (tuple index `key.N`): pass/wql_tuple_index_e2e, fail/wql_tuple_index_range_fail.
#                ALL 12089 -> 12094 (+5), NOIMPORTED 7530 -> 7535 (+5), TIERCOMMIT 194 -> 194 (+0) — 2026-10-09: merge of origin/main 0de42e796 into deem: main 12089 + deem's five (wql_tuple_index_e2e, fail/wql_tuple_index_range_fail, wql_rel_group_e2e, fail/wql_rel_group_step_var_fail, fail/wql_rel_group_in_cycle_fail); measured.
#                ALL 12094 -> 12098 (+4), NOIMPORTED 7535 -> 7539 (+4), TIERCOMMIT 194 -> 194 (+0) — 2026-10-09: merge of origin/deem over e36ca105e: main's nonglob 4425 + deem's glob 239, measured by direct listing.
#                ALL 12098 -> 12099 (+1), NOIMPORTED 7539 -> 7540 (+1), TIERCOMMIT 194 -> 194 (+0) — 2026-10-09: closure_literal_borrowed_called (pass, nonglob).
#                ALL 12099 -> 12099 (+0), NOIMPORTED 7540 -> 7540 (+0), TIERCOMMIT 194 -> 193 (-1) — 2026-10-09: squeue #701 closes: its row file lands as pass/if_let_scrutinee_temporary_dropped_after_else (nonglob +1); the row's squeue test leaves (tier_commit -1).
#                ALL 12099 -> 12100 (+1), NOIMPORTED 7540 -> 7541 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: blanket_impl_over_closure_called (pass, nonglob).
#                ALL 12100 -> 12101 (+1), NOIMPORTED 7541 -> 7542 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: rpit_bound_names_own_type_param (pass, nonglob).
#                ALL 12101 -> 12103 (+2), NOIMPORTED 7542 -> 7544 (+2), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: rel_column_generic_instance_hashable (pass, nonglob) + rel_column_generic_instance_not_hashable (fail).
#                ALL 12103 -> 12107 (+4), NOIMPORTED 7544 -> 7548 (+4), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: assoc_eq_matching_admitted (pass, nonglob) + three assoc-type fail fixtures.
#                ALL 12107 -> 12109 (+2), NOIMPORTED 7548 -> 7550 (+2), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: option_result_copy_clone (pass, nonglob) + option_of_non_copy_not_copy (fail).
#                ALL 12109 -> 12110 (+1), NOIMPORTED 7550 -> 7551 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: has_trait_named_generic_spelling (pass, nonglob).
#                ALL 12103 -> 12110 (+7), NOIMPORTED 7544 -> 7551 (+7), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: deem's seven (pass/deem_source_wide_e2e, pass/deem_source_unique_e2e, pass/deem_source_unique_violated_abort, pass/deem_conj_pushdown_e2e, fail/canon_ordered_map_three_cols_fail, fail/deem_source_unique_bad_col, fail/wql_generic_col_not_copy_fail); measured.
#                ALL 12110 -> 12118 (+8), NOIMPORTED 7551 -> 7559 (+8), TIERCOMMIT 193 -> 193 (+0) — 2026-10-10: merge of origin/main through 1ec4de6d8 (main's seven above, counted from the common 12103) + pass/deem_source_size_asked_once (#348); measured.
#                ALL 12118 -> 12119 (+1), NOIMPORTED 7559 -> 7560 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-10: pass/deem_source_option_col_e2e (#322c); measured.
#                ALL 12119 -> 12124 (+5), NOIMPORTED 7560 -> 7565 (+5), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: merge of origin/deem over bbc89800b: main's nonglob 4436 + deem's glob 245, measured by direct listing.
#                ALL 12124 -> 12125 (+1), NOIMPORTED 7565 -> 7566 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: iterator_adapters_through_bound (pass, nonglob).
#                ALL 12125 -> 12126 (+1), NOIMPORTED 7566 -> 7567 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: trait_default_const_through_type_param (pass, nonglob).
#                ALL 12126 -> 12128 (+2), NOIMPORTED 7567 -> 7569 (+2), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: literal_into_via_unique_from_impl (pass, nonglob) + literal_into_ambiguous_from_impls_refused (fail).
#                ALL 12128 -> 12129 (+1), NOIMPORTED 7569 -> 7570 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: rpit_closure_literal_solved_for_callers (pass, nonglob).
#                ALL 12129 -> 12130 (+1), NOIMPORTED 7570 -> 7571 (+1), TIERCOMMIT 193 -> 193 (+0) — 2026-10-09: const_item_as_const_generic_arg (pass, nonglob).
#                ALL 12130 -> 12131 (+1), NOIMPORTED 7571 -> 7572 (+1), TIERCOMMIT 193 -> 192 (-1) — 2026-10-09: nested_fn_items_in_block_scope (pass, nonglob) + squeue #536 closes as fail/generic_param_leaks_into_nested_item_refused (tier_commit -1).
#                ALL 12131 -> 12132 (+1), NOIMPORTED 7572 -> 7573 (+1), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: local_type_shadows_imported_homonym_of_other_kind (pass, nonglob).
#                ALL 12132 -> 12133 (+1), NOIMPORTED 7573 -> 7574 (+1), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: mut_box_dyn_receiver_reborrowed (pass, nonglob).
#                ALL 12133 -> 12134 (+1), NOIMPORTED 7574 -> 7575 (+1), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: assoc_const_typed_self (pass, nonglob).
#                ALL 12134 -> 12135 (+1), NOIMPORTED 7575 -> 7576 (+1), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: nested_fn_item_with_desugared_body (pass, nonglob).
#                ALL 12135 -> 12137 (+2), NOIMPORTED 7576 -> 7578 (+2), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: ordering_partial_eq (pass, nonglob) + enum_eq_without_partialeq_refused (fail).
#                ALL 12137 -> 12138 (+1), NOIMPORTED 7578 -> 7579 (+1), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: fold_literal_init_solved_by_closure (pass, nonglob).
#                ALL 12138 -> 12139 (+1), NOIMPORTED 7579 -> 7580 (+1), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: mutable_receiver_through_deref_chain (pass, nonglob).
#                ALL 12139 -> 12140 (+1), NOIMPORTED 7580 -> 7581 (+1), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: impl_param_elided_region_more_general (pass, nonglob).
#                ALL 12140 -> 12143 (+3), NOIMPORTED 7581 -> 7584 (+3), TIERCOMMIT 192 -> 192 (+0) — 2026-10-09: two_traits_same_method_generic_struct, smart_pointer_format, user_struct_named_like_generic_display_impl (pass, nonglob).
#                ALL 12143 -> 12143 (+0), NOIMPORTED 7584 -> 7584 (+0), TIERCOMMIT 192 -> 191 (-1) — 2026-10-09: box_rc_display_debug_refused closed (#666) → pass fixture; tier_commit -1.
#                ALL 12143 -> 12144 (+1), NOIMPORTED 7584 -> 7585 (+1), TIERCOMMIT 191 -> 191 (+0) — 2026-10-09: eq_marker_over_partial_eq (pass, nonglob).
#                ALL 12144 -> 12144 (+0), NOIMPORTED 7585 -> 7585 (+0), TIERCOMMIT 191 -> 189 (-2) — 2026-10-09: partialeq_eq_derive_both_refused (#682), vec_eq_requires_eq_refused (#691) closed → pass fixtures; tier_commit -2.
#                ALL 12144 -> 12158 (+14), NOIMPORTED 7585 -> 7599 (+14), TIERCOMMIT 189 -> 190 (+1) — 2026-10-09: merge of origin/deem (+7 corpus: 6 glob, 1 nonglob; +1 squeue row) and impl_for_ref_beats_blanket_ref_pattern.
#                ALL 12158 -> 12158 (+0), NOIMPORTED 7599 -> 7599 (+0), TIERCOMMIT 190 -> 189 (-1) — 2026-10-09: partialord_marker_no_lt_refused closed → pass fixture; tier_commit -1.
#                ALL 12158 -> 12159 (+1), NOIMPORTED 7599 -> 7600 (+1), TIERCOMMIT 189 -> 190 (+1) — 2026-10-10: squeue #745 str_is_u8_slice_debug_quotes_bytes (str as its own type, queued).
#                ALL 12159 -> 12161 (+2), NOIMPORTED 7600 -> 7602 (+2), TIERCOMMIT 190 -> 189 (-1) — 2026-10-09: tuple_lexicographic_order, collections_safe_mutation_api (pass, nonglob); char_hash_ord_impls_refused (#667) closed → pass fixture, tier_commit -1.
#                ALL 12161 -> 12161 (+0), NOIMPORTED 7602 -> 7602 (+0), TIERCOMMIT 189 -> 188 (-1) — 2026-10-09: hashmap_iter_tuple_refused (#677) closed → pass fixture; tier_commit -1.
#                ALL 12161 -> 12163 (+2), NOIMPORTED 7602 -> 7604 (+2), TIERCOMMIT 188 -> 187 (-1) — 2026-10-09: impl_trait_ref_and_plus_bounds (pass), impl_plus_bound_unmet_refused (fail), amp_impl_trait_param_refused (#660) closed → pass fixture; tier_commit -1.
#                ALL 12163 -> 12169 (+6), NOIMPORTED 7604 -> 7610 (+6), TIERCOMMIT 187 -> 184 (-3) — 2026-10-09: derive_debug_field_named_c, derive_on_lifetime_generic_struct, ufcs_self_is_argument_less_one_ref, generic_field_default_ref_binding (pass), struct_literal_generic_field_judged (fail); squeue #699 #671 #717 #685 closed → pass fixtures; #746 opened; tier_commit -4.
#                ALL 12169 -> 12170 (+1), NOIMPORTED 7610 -> 7611 (+1), TIERCOMMIT 184 -> 184 (+0) — 2026-10-09: zip_over_caller_type_params (pass, nonglob).
#                ALL 12170 -> 12172 (+2), NOIMPORTED 7611 -> 7613 (+2), TIERCOMMIT 184 -> 184 (+0) — 2026-10-09: assoc_fn_path_as_value (pass); squeue #747 opened; assoc_fn_path_as_value_refused closed → pass fixture; tier_commit +1 -1.
#                ALL 12172 -> 12174 (+2), NOIMPORTED 7613 -> 7615 (+2), TIERCOMMIT 184 -> 182 (-2) — 2026-10-09: option_result_combinators_take_closures, array_and_box_clone (pass); squeue option_combinators_take_fn_pointers_refused, box_clone_refused closed → pass fixtures; tier_commit -2.
#                ALL 12174 -> 12176 (+2), NOIMPORTED 7615 -> 7617 (+2), TIERCOMMIT 182 -> 181 (-1) — 2026-10-09: checked_arith_all_int_types, string_derefs_to_str (pass); string_str_method_autoderef_refused closed → pass fixture; tier_commit -1.
#                ALL 12176 -> 12178 (+2), NOIMPORTED 7617 -> 7619 (+2), TIERCOMMIT 181 -> 181 (+0) — 2026-10-09: merge of origin/deem: deem_local_item_e2e (glob) and its fail twin.
#                ALL 12178 -> 12179 (+1), NOIMPORTED 7619 -> 7620 (+1), TIERCOMMIT 181 -> 181 (+0) — 2026-10-09: block_local_const_and_generic_fn (pass, nonglob).
#                ALL 12179 -> 12179 (+0), NOIMPORTED 7620 -> 7620 (+0), TIERCOMMIT 181 -> 180 (-1) — 2026-10-09: const_in_fn_body_refused closed → pass fixture; tier_commit -1.
#                ALL 12179 -> 12181 (+2), NOIMPORTED 7620 -> 7622 (+2), TIERCOMMIT 180 -> 178 (-2) — 2026-10-09: grammar_tuple_struct_param_open_range_unit_generic (pass); merge of origin/deem (wql_pred_forms_e2e, glob); squeue open_range_for_head_parse_refused, tuple_struct_closure_param_pattern_refused closed → pass fixtures; tier_commit -2.
#                ALL 12181 -> 12182 (+1), NOIMPORTED 7622 -> 7623 (+1), TIERCOMMIT 178 -> 178 (+0) — 2026-10-09: closure_takes_concrete_bound_return (pass, nonglob).
#                ALL 12182 -> 12183 (+1), NOIMPORTED 7623 -> 7624 (+1), TIERCOMMIT 178 -> 178 (+0) — 2026-10-11: +1 call_region_binders_variance (nonglob).
#                ALL 12183 -> 12184 (+1), NOIMPORTED 7624 -> 7625 (+1), TIERCOMMIT 178 -> 178 (+0) — 2026-10-11: merge of origin/deem: wql_group_many_keys_e2e (glob).
#                ALL 12184 -> 12184 (+0), NOIMPORTED 7625 -> 7625 (+0), TIERCOMMIT 178 -> 176 (-2) — 2026-10-11: squeue ufcs_next_after_region_erased_binding_refused, vec_iter_find_elided_region_refused closed → pass fixtures (nonglob); tier_commit -2.
#                ALL 12184 -> 12187 (+3), NOIMPORTED 7625 -> 7628 (+3), TIERCOMMIT 176 -> 176 (+0) — 2026-10-11: fat_mut_reborrow_and_shared_slice_prefix (pass, nonglob); fat_mut_reborrow_conflict_dyn/_slice (fail).
#                ALL 12187 -> 12189 (+2), NOIMPORTED 7628 -> 7630 (+2), TIERCOMMIT 176 -> 176 (+0) — 2026-10-11: user_struct_named_like_stdlib_loan_type (pass, nonglob) + its _still_carries fail twin.
#                ALL 12189 -> 12191 (+2), NOIMPORTED 7630 -> 7632 (+2), TIERCOMMIT 176 -> 176 (+0) — 2026-10-11: box_dyn_result_default_static_bound (pass, nonglob) + box_dyn_written_bound_keeps_loan (fail).
#                ALL 12191 -> 12193 (+2), NOIMPORTED 7632 -> 7634 (+2), TIERCOMMIT 176 -> 176 (+0) — 2026-10-11: bound_method_mut_self_through_refmut (pass, nonglob) + bound_method_mut_self_through_rc (fail).
#                ALL 12193 -> 12195 (+2), NOIMPORTED 7634 -> 7636 (+2), TIERCOMMIT 176 -> 176 (+0) — 2026-10-11: merge of origin/deem: deem_rel_left_join_e2e (glob) and deem_rel_outer_same_scc_fail.
#                ALL 12195 -> 12195 (+0), NOIMPORTED 7636 -> 7636 (+0), TIERCOMMIT 176 -> 173 (-3) — 2026-10-12: squeue box_dyn_return_mut_self_object_lifetime_refused, field_slice_region_projection_refused, owned_return_from_ref_param_keeps_loan_refused closed → pass fixtures (nonglob); tier_commit -3.
#                ALL 12195 -> 12196 (+1), NOIMPORTED 7636 -> 7637 (+1), TIERCOMMIT 173 -> 173 (+0) — 2026-10-12: self_static_call_in_generic_impl (pass, nonglob).
#                ALL 12196 -> 12197 (+1), NOIMPORTED 7637 -> 7638 (+1), TIERCOMMIT 173 -> 173 (+0) — 2026-10-12: enum_impl_every_default_method (pass, nonglob).
#                ALL 12197 -> 12198 (+1), NOIMPORTED 7638 -> 7639 (+1), TIERCOMMIT 173 -> 173 (+0) — 2026-10-12: closure_shape_from_sibling_and_dyn_borrow (pass, nonglob).
#                ALL 12198 -> 12199 (+1), NOIMPORTED 7639 -> 7640 (+1), TIERCOMMIT 173 -> 173 (+0) — 2026-10-12: sum_product_collect_over_result_option (pass, nonglob).
#                ALL 12199 -> 12199 (+0), NOIMPORTED 7640 -> 7640 (+0), TIERCOMMIT 173 -> 172 (-1) — 2026-10-12: squeue collect_into_option_refused closed → pass fixture (nonglob); tier_commit -1.
#                ALL 12199 -> 12201 (+2), NOIMPORTED 7640 -> 7642 (+2), TIERCOMMIT 172 -> 172 (+0) — 2026-10-12: supertrait_impl_from_derive (pass, nonglob) + supertrait_impl_missing_without_derive (fail).
#                ALL 12201 -> 12202 (+1), NOIMPORTED 7642 -> 7643 (+1), TIERCOMMIT 172 -> 171 (-1) — 2026-10-12: vec_truncate_drops_tail_in_order (pass) + squeue vec_truncate_drop_order_wrong closed → pass fixture (nonglob); tier_commit -1.
#                ALL 12202 -> 12203 (+1), NOIMPORTED 7643 -> 7644 (+1), TIERCOMMIT 171 -> 170 (-1) — 2026-10-12: float_lower_upper_exp_rust_format (pass) + squeue float_exp_format_c_style_wrong closed → pass fixture (nonglob); tier_commit -1.
#                ALL 12203 -> 12204 (+1), NOIMPORTED 7644 -> 7645 (+1), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: +pass/float_assoc_consts.
#                ALL 12204 -> 12206 (+2), NOIMPORTED 7645 -> 7647 (+2), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: merge of origin/deem — deem_rel_full_join_e2e (pass) + deem_full_join_rel_base_same_scc_fail (fail).
#                ALL 12206 -> 12207 (+1), NOIMPORTED 7647 -> 7648 (+1), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: +pass/assoc_projection_through_item_bound.
#                ALL 12207 -> 12209 (+2), NOIMPORTED 7648 -> 7650 (+2), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: +pass/iter_flatten_option_ref, +fail/iter_flatten_item_not_into_iterator_fail.
#                ALL 12209 -> 12211 (+2), NOIMPORTED 7650 -> 7652 (+2), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: merge of origin/deem — deem_full_join_group_e2e (pass, glob) + deem_full_join_rel_group_row_fail (fail).
#                ALL 12211 -> 12214 (+3), NOIMPORTED 7652 -> 7655 (+3), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: +pass/trait_default_where_item_bound, +fail/blanket_default_where_item_unmet_fail, +fail/trait_default_where_item_unmet_fail.
#                ALL 12214 -> 12215 (+1), NOIMPORTED 7655 -> 7656 (+1), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: +pass/method_arg_deref_coercion.
#                ALL 12215 -> 12217 (+2), NOIMPORTED 7656 -> 7658 (+2), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: +pass/generic_operator_through_bound, +fail/generic_operator_without_bound_fail.
#                ALL 12217 -> 12219 (+2), NOIMPORTED 7658 -> 7660 (+2), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: generic_float_literal_arg (pass) + generic_float_literal_ord_fail (fail).
#                ALL 12219 -> 12220 (+1), NOIMPORTED 7660 -> 7661 (+1), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: merge of origin/deem — +pass/deem_btreemap_order_e2e (glob).
#                ALL 12220 -> 12222 (+2), NOIMPORTED 7661 -> 7663 (+2), TIERCOMMIT 170 -> 170 (+0) — 2026-10-12: +pass/generic_impl_bound_at_call, +fail/generic_impl_bound_unmet_at_call_fail.
#                ALL 12222 -> 12223 (+1), NOIMPORTED 7663 -> 7664 (+1), TIERCOMMIT 170 -> 171 (+1) — 2026-10-13: +squeue fn_ref_as_fnmut_refused (tier_commit +1).
#                ALL 12223 -> 12224 (+1), NOIMPORTED 7664 -> 7665 (+1), TIERCOMMIT 171 -> 170 (-1) — 2026-10-13: #747 closes squeue closure_returns_param_data_refused + closure_return_region_of_param_refused (#668) into pass; new fail closure_hrtb_param_into_type_param_fail.
#                ALL 12224 -> 12225 (+1), NOIMPORTED 7665 -> 7666 (+1), TIERCOMMIT 170 -> 170 (+0) — 2026-10-13: merge of origin/deem — +pass/deem_merge_join_e2e (glob), ADR 0026 F9.
#                ALL 12225 -> 12227 (+2), NOIMPORTED 7666 -> 7668 (+2), TIERCOMMIT 170 -> 169 (-1) — 2026-10-13: merge of deem 99b4d5f77 (+1 glob deem_merge_join_e2e) with main box_dyn fixtures (+1 nonglob, closure_return_region registered).
#                ALL 12227 -> 12228 (+1), NOIMPORTED 7668 -> 7669 (+1), TIERCOMMIT 169 -> 169 (+0) — 2026-10-13: pass apit_nested_in_smart_ptr.
#                ALL 12228 -> 12229 (+1), NOIMPORTED 7669 -> 7670 (+1), TIERCOMMIT 169 -> 168 (-1) — 2026-10-13: squeue #748 fn_ref_as_fnmut_refused closes into pass; fail fn_ref_of_fnmut_not_fnmut_fail.
#                ALL 12229 -> 12232 (+3), NOIMPORTED 7670 -> 7673 (+3), TIERCOMMIT 168 -> 168 (+0) — 2026-10-13: Deem eqrel — +pass/deem_eqrel_e2e (glob), +fail/deem_eqrel_arity_fail, +fail/deem_eqrel_col_ty_fail.
#                ALL 12232 -> 12244 (+12), NOIMPORTED 7673 -> 7685 (+12), TIERCOMMIT 168 -> 168 (+0) — 2026-10-13: logos_09_souffle_oracle re-sharded 4 -> 16 (SOUFFLE_SHARDS).
#                ALL 12244 -> 12246 (+2), NOIMPORTED 7685 -> 7687 (+2), TIERCOMMIT 168 -> 168 (+0) — 2026-10-13: merge of deem 725577905 (Soufflé oracle 4->16 shards, +12 tests).
#                ALL 12246 -> 12248 (+2), NOIMPORTED 7687 -> 7689 (+2), TIERCOMMIT 168 -> 167 (-1) — 2026-10-13: generic-impl assoc consts/methods through T:: (+pass generic_impl_assoc_item_through_t), &x[i] over a slice-ref element (+pass index_borrow_of_slice_ref_elem), squeue #706 closes into pass.
#                ALL 12248 -> 12253 (+5), NOIMPORTED 7689 -> 7694 (+5), TIERCOMMIT 167 -> 167 (+0) — 2026-10-13: merge of main cfec13d47 into deem — Deem subsume: +pass/deem_subsume_e2e, +pass/deem_subsume_rec_e2e (glob), +fail/deem_subsume_rec_group_fail, +fail/deem_subsume_eqrel_fail, +fail/deem_subsume_scope_fail.
#                ALL 12253 -> 12255 (+2), NOIMPORTED 7694 -> 7696 (+2), TIERCOMMIT 167 -> 166 (-1) — 2026-10-13: merge of deem 744533d73 (+2 glob subsume, +5 registry) with main derive-ord/brace-pattern.
#                ALL 12255 -> 12258 (+3), NOIMPORTED 7696 -> 7699 (+3), TIERCOMMIT 166 -> 166 (+0) — 2026-10-13: Deem EL min/max — +pass/deem_minmax_builtin_e2e (glob), +fail/deem_minmax_builtin_str_fail, +fail/deem_minmax_builtin_mixed_fail.
#                ALL 12258 -> 12259 (+1), NOIMPORTED 7699 -> 7700 (+1), TIERCOMMIT 166 -> 166 (+0) — 2026-10-13: merge deem 02f6113f7 (+1 fail) with main d2c423c66 (+1 pass).
#                ALL 12259 -> 12261 (+2), NOIMPORTED 7700 -> 7702 (+2), TIERCOMMIT 166 -> 166 (+0) — 2026-10-13: +pass/deem_str_concat_e2e, +pass/deem_merge_join_memoria_e2e (glob).
#                ALL 12261 -> 12266 (+5), NOIMPORTED 7702 -> 7707 (+5), TIERCOMMIT 166 -> 165 (-1) — 2026-10-13: merge deem f9c06e45c (+2) with main 7be6f12e4.
#                ALL 12266 -> 12267 (+1), NOIMPORTED 7707 -> 7708 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-14: merge of main 7521be76a into deem — +pass/wql_join_literal_key_e2e; fail/wql_domain_layer_blob_str_plus_fail becomes pass/wql_domain_layer_blob_str_plus_e2e (±0).
#                ALL 12267 -> 12269 (+2), NOIMPORTED 7708 -> 7710 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-14: +pass/deem_str_functors_e2e (glob), +fail/deem_str_functors_ty_fail.
#                ALL 12269 -> 12272 (+3), NOIMPORTED 7710 -> 7713 (+3), TIERCOMMIT 165 -> 165 (+0) — 2026-10-14: merge deem onto main (+2 nonglob, +3 registry: collect + tuple_ctor fixtures).
#                ALL 12272 -> 12274 (+2), NOIMPORTED 7713 -> 7715 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-14: merge of main 04b72a374 into deem — +pass/deem_bitwise_e2e (glob), +fail/deem_bitwise_ty_fail.
#                ALL 12274 -> 12276 (+2), NOIMPORTED 7715 -> 7717 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-14: merge deem 57977b076 (+1 glob, +2 registry) onto main (+1 nonglob, +2 registry: try_into fixtures).
#                ALL 12276 -> 12277 (+1), NOIMPORTED 7717 -> 7718 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-14: merge of main 8a824187a into deem — +pass/deem_full_join_stream_e2e (glob).
#                ALL 12277 -> 12278 (+1), NOIMPORTED 7718 -> 7719 (+1), TIERCOMMIT 165 -> 164 (-1) — 2026-10-14: merge deem aaec808c4 (+1 glob, +1 registry) onto main (+2 nonglob, +1 registry, tier -1).
#                ALL 12278 -> 12281 (+3), NOIMPORTED 7719 -> 7722 (+3), TIERCOMMIT 164 -> 163 (-1) — 2026-10-14: #745: str_own_type_vs_byte_slice, slice_debug_missing_refused, str_is_u8_slice_debug_quotes_bytes join pass, str_is_not_byte_slice_e0308 fail; squeue -2 closed +1 opened.
#                ALL 12281 -> 12282 (+1), NOIMPORTED 7722 -> 7723 (+1), TIERCOMMIT 163 -> 163 (+0) — 2026-10-14: merge of main a8ed297e9 into deem — +pass/deem_order_option_e2e (glob).
#                ALL 12282 -> 12283 (+1), NOIMPORTED 7723 -> 7724 (+1), TIERCOMMIT 163 -> 163 (+0) — 2026-10-14: merge deem a8036a951 (+1 glob deem_order_option_e2e, +1 registry) onto main (+1 nonglob pass/option_result_ordering, +1 registry).
#                ALL 12283 -> 12286 (+3), NOIMPORTED 7724 -> 7727 (+3), TIERCOMMIT 163 -> 163 (+0) — 2026-10-15: pass/box_dyn_as_ref_as_mut (nonglob); fail/box_dyn_as_mut_needs_mut_e0596, fail/box_dyn_as_ref_then_move_e0505 (registry).
#                ALL 12286 -> 12287 (+1), NOIMPORTED 7727 -> 7728 (+1), TIERCOMMIT 163 -> 163 (+0) — 2026-10-15: +pass/deem_to_number_e2e (glob).
#                ALL 12287 -> 12290 (+3), NOIMPORTED 7728 -> 7731 (+3), TIERCOMMIT 163 -> 164 (+1) — 2026-10-15: merge deem a72add361 (+1 glob deem_to_number_e2e, +1 registry) onto main (+1 nonglob box_dyn_double_deref_mut_reborrow, +3 registry incl. unsized_deref_by_value_e0277, squeue str_by_value_admitted tier +1).
#                ALL 12290 -> 12292 (+2), NOIMPORTED 7731 -> 7733 (+2), TIERCOMMIT 164 -> 164 (+0) — 2026-10-15: +pass/deem_pow_e2e (glob), +fail/deem_pow_str_arg_fail.
#                ALL 12292 -> 12293 (+1), NOIMPORTED 7733 -> 7734 (+1), TIERCOMMIT 164 -> 163 (-1) — 2026-10-15: merge deem 8e4b8d5a4 (+1 glob deem_pow_e2e, +2 registry) onto main 46d0d7fd7 (4819 = 272 + 4547, 12291/7732/163).
#                ALL 12293 -> 12296 (+3), NOIMPORTED 7734 -> 7737 (+3), TIERCOMMIT 163 -> 163 (+0) — 2026-10-15: +pass/memoria_write_after_commit_{abort,vec_set_abort,fork_admit} (ADR 0039 M2g).
#                ALL 12296 -> 12297 (+1), NOIMPORTED 7737 -> 7738 (+1), TIERCOMMIT 163 -> 164 (+1) — 2026-10-15: +logos_00_store_api_census (ADR 0039 M1, tier_commit lint).
#                ALL 12297 -> 12300 (+3), NOIMPORTED 7738 -> 7741 (+3), TIERCOMMIT 164 -> 164 (+0) — 2026-10-15: +pass/version_laws_reference, +fail/version_read_after_release_refuse, +fail/version_snapshot_write_refused (ADR 0039 M2).
#                ALL 12300 -> 12303 (+3), NOIMPORTED 7741 -> 7744 (+3), TIERCOMMIT 164 -> 164 (+0) — 2026-10-15: merge deem 74a671e24 (+4 nonglob, +7 registry, tier +1: ADR 0039 M2g/M1/M2) onto main 1d495dae2 (+3 nonglob, +3 registry).
#                ALL 12303 -> 12304 (+1), NOIMPORTED 7744 -> 7745 (+1), TIERCOMMIT 164 -> 165 (+1) — 2026-10-15: squeue row elided_return_no_input_lifetime_admitted (tier +1).
#                ALL 12304 -> 12305 (+1), NOIMPORTED 7745 -> 7746 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-15: pass/recursive_rpit_own_opaque.
#                ALL 12305 -> 12307 (+2), NOIMPORTED 7746 -> 7748 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: pass/memoria_node_store_absent_abort (ADR 0039 M3a), pass/borrow_paren_deref_is_place.
#                ALL 12307 -> 12309 (+2), NOIMPORTED 7748 -> 7750 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: pass/memoria_fork_isolates_{vector,multimap} (ADR 0039 M3v).
#                ALL 12309 -> 12310 (+1), NOIMPORTED 7750 -> 7751 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: pass/memoria_store_of_other_model_abort (ADR 0039 M3b).
#                ALL 12310 -> 12313 (+3), NOIMPORTED 7751 -> 7754 (+3), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: pass/struct_lit_static_field_does_not_pin_region, pass/lifetime_only_alias_elided, fail/struct_lit_local_borrow_escapes_refused.
#                ALL 12313 -> 12314 (+1), NOIMPORTED 7754 -> 7755 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: pass/box_dyn_unsize_at_hinted_generic_arg.
#                ALL 12314 -> 12315 (+1), NOIMPORTED 7755 -> 7756 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: pass/call_slice_arg_region_instantiates_binder.
#                ALL 12315 -> 12317 (+2), NOIMPORTED 7756 -> 7758 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: r10 fixtures (call_static_arg_*) + bc_self_type_elided_lt_admit -> fail/..._refused.
#                ALL 12317 -> 12319 (+2), NOIMPORTED 7758 -> 7760 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: hrtb_fn_ptr_call_* fixtures.
#                ALL 12319 -> 12321 (+2), NOIMPORTED 7760 -> 7762 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: merge main c4d807d0c onto deem: pass/memoria_merge_heads, pass/memoria_dag_topology (ADR 0039 M4a).
#                ALL 12321 -> 12323 (+2), NOIMPORTED 7762 -> 7764 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-16: merge deem 0329e6a7a (+2 nonglob, +2 registry: M4a memoria) onto main (+1 nonglob rpit_nested_in_return_type, +2 registry).
#                ALL 12323 -> 12324 (+1), NOIMPORTED 7764 -> 7765 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: +1 pass/generic_inherent_const_reads_impl_param (nonglob).
#                ALL 12324 -> 12325 (+1), NOIMPORTED 7765 -> 7766 (+1), TIERCOMMIT 165 -> 164 (-1) — 2026-10-17: +2 pass/raw_ptr_ord_hash_by_address, pass/raw_ptr_impl_method_refused (closed squeue #727; tier_commit -1).
#                ALL 12325 -> 12326 (+1), NOIMPORTED 7766 -> 7767 (+1), TIERCOMMIT 164 -> 165 (+1) — 2026-10-17: +1 squeue row hashmap_get_unsafe_raw_api_refused.
#                ALL 12326 -> 12327 (+1), NOIMPORTED 7767 -> 7768 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: pass/memoria_ctr_map_edges (ADR 0039 M4b: deem.data edge cases ported).
#                ALL 12327 -> 12331 (+4), NOIMPORTED 7768 -> 7772 (+4), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: +2 pass structlit_static_field_takes_expected_region, fn_item_result_only_region_reifies (+2 fail twins).
#                ALL 12331 -> 12332 (+1), NOIMPORTED 7772 -> 7773 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: +1 pass/generic_cmp_operand_ref_tuple_enum.
#                ALL 12332 -> 12334 (+2), NOIMPORTED 7773 -> 7775 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: +1 pass/call_free_invariant_binder_inferred (+1 fail twin).
#                ALL 12334 -> 12336 (+2), NOIMPORTED 7775 -> 7777 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: +2 pass array_and_ref_partial_ord_generic, structlit_field_call_free_binder_inferred.
#                ALL 12336 -> 12336 (+0), NOIMPORTED 7777 -> 7777 (+0), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: array_relational_refused -> pass/array_relational_lexicographic ([T; N] PartialOrd).
#                ALL 12336 -> 12338 (+2), NOIMPORTED 7777 -> 7779 (+2), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: +2 pass structlit_field_unit_variant_no_region, branch_join_covariant_static_admitted.
#                ALL 12338 -> 12339 (+1), NOIMPORTED 7779 -> 7780 (+1), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: merge main 31c74fca3 onto deem: pass/memoria_ctr_str_key (ADR 0039 M4b).
#                ALL 12339 -> 12311 (-28), NOIMPORTED 7780 -> 7752 (-28), TIERCOMMIT 165 -> 165 (+0) — 2026-10-17: ADR 0039 M4b, deem.data deleted: -28 pass (the data_* fixtures except data_plain_check, data_dview_*, dview_try_insert, derive_branch_node_{op_list,shuttle}) -1 fail (data_mut_while_iter) +1 pass (memoria_dview_map).
#                ALL 12311 -> 12311 (+0), NOIMPORTED 7752 -> 7752 (+0), TIERCOMMIT 165 -> 164 (-1) — 2026-10-17: +1 pass/hashmap_get_unsafe_raw_api_refused (closed squeue #752); merge deem aa4583302.
#                ALL 12311 -> 12311 (+0), NOIMPORTED 7752 -> 7752 (+0), TIERCOMMIT 164 -> 163 (-1) — 2026-10-18: str flip closes squeue #750 (row gone, fail fixture str_by_value_refused added).
#                ALL 12311 -> 12312 (+1), NOIMPORTED 7752 -> 7753 (+1), TIERCOMMIT 163 -> 163 (+0) — 2026-10-18 wql_join_tree_key_e2e (the first fixture to reach JS_TREE: a key that orders but does not hash; one join, one output).
#                ALL 12311 -> 12315 (+4), NOIMPORTED 7752 -> 7756 (+4), TIERCOMMIT 163 -> 162 (-1) — 2026-10-18: E0106 zero-input default: pass elided_return_owning_and_raw_fat_not_lifetimes; squeue #751 closed as fail elided_return_no_input_lifetime_refused, plus 3 fail twins.
#                ALL 12315 -> 12316 (+1), NOIMPORTED 7756 -> 7757 (+1), TIERCOMMIT 162 -> 162 (+0) — 2026-10-18: merge deem e1b77812f (its +1 wql_join_tree_key_e2e on top of main's E0106 pins).
#                ALL 12316 -> 12321 (+5), NOIMPORTED 7757 -> 7762 (+5), TIERCOMMIT 162 -> 162 (+0) — 2026-10-18: E0659 + use-as: pass import_glob_ambiguous_unused_admitted, use_as_trait_rename_impl_and_bound; 3 fail twins.
#                ALL 12321 -> 12323 (+2), NOIMPORTED 7762 -> 7764 (+2), TIERCOMMIT 162 -> 162 (+0) — 2026-10-18: trait-object identity: renamed trait names a dyn; owning trait object is not its trait.
#                ALL 12323 -> 12325 (+2), NOIMPORTED 7764 -> 7766 (+2), TIERCOMMIT 162 -> 162 (+0) — 2026-10-18: merge origin/deem 660c7a2c1 (ADR 0039 M1w S1, M5, M6 part 1) into main after trait-object identity.
#                ALL 12325 -> 12326 (+1), NOIMPORTED 7766 -> 7767 (+1), TIERCOMMIT 162 -> 162 (+0) — Canon cursor methods in tuple/array literals.
#                ALL 12326 -> 12330 (+4), NOIMPORTED 7767 -> 7771 (+4), TIERCOMMIT 162 -> 163 (+1) — merge origin/deem 48fdbccf0 (ADR 0039 M9/M1w, ADR 0033 I0) after the cursor-tuple fix.
#                ALL 12330 -> 12333 (+3), NOIMPORTED 7771 -> 7774 (+3), TIERCOMMIT 163 -> 163 (+0) — after the qualified-path + type-rename fixtures.
#                ALL 12333 -> 12337 (+4), NOIMPORTED 7774 -> 7778 (+4), TIERCOMMIT 163 -> 163 (+0) — after the qualified generic-type fixtures.
#                ALL 12337 -> 12342 (+5), NOIMPORTED 7778 -> 7783 (+5), TIERCOMMIT 163 -> 163 (+0) — qualified pattern/literal heads.
#                ALL 12342 -> 12345 (+3), NOIMPORTED 7783 -> 7786 (+3), TIERCOMMIT 163 -> 163 (+0) — prelude variants pinned to lang items.
#                ALL 12345 -> 12348 (+3), NOIMPORTED 7786 -> 7789 (+3), TIERCOMMIT 163 -> 163 (+0) — qualified tuple-struct ctor, param repetition.
#                ALL 12323 -> 12327 (+4), NOIMPORTED 7764 -> 7768 (+4), TIERCOMMIT 162 -> 162 (+0) — merge main 1fc043382 onto deem: deem's memoria_delta_laws, memoria_ctr_frame_limit, memoria_ctr_writ_cells, version_laws_memory over main's trait-object line.
#                ALL 12327 -> 12328 (+1), NOIMPORTED 7768 -> 7769 (+1), TIERCOMMIT 162 -> 162 (+0) — memoria_zset_rows (ADR 0039 M9: a persistent Z-set of struct rows).
#                ALL 12328 -> 12329 (+1), NOIMPORTED 7769 -> 7770 (+1), TIERCOMMIT 162 -> 163 (+1) — logos_00_incr_tier_census (ADR 0033 I0 gate, tier_commit).
#                ALL 12329 -> 12330 (+1), NOIMPORTED 7770 -> 7771 (+1), TIERCOMMIT 163 -> 163 (+0) — zset_normal_form (ADR 0033 I1: ZSet<T> / Delta<T>).
#                ALL 12330 -> 12333 (+3), NOIMPORTED 7771 -> 7774 (+3), TIERCOMMIT 163 -> 164 (+1) — ADR 0033 I2: deem_circuit_matrix, deem_circuit_linear_e2e, logos_09_circuit_shape (tier_commit).
#                ALL 12348 -> 12352 (+4), NOIMPORTED 7789 -> 7793 (+4), TIERCOMMIT 163 -> 164 (+1) — merge origin/deem e36cfacce (ADR 0033 I1/I2/O1).
#                ALL 12352 -> 12356 (+4), NOIMPORTED 7793 -> 7797 (+4), TIERCOMMIT 164 -> 164 (+0) — use pkg.Item; / use pkg.{A, B};.
#                ALL 12356 -> 12359 (+3), NOIMPORTED 7797 -> 7800 (+3), TIERCOMMIT 164 -> 164 (+0) — use pkg.f; value imports, E0255.
#                ALL 12359 -> 12363 (+4), NOIMPORTED 7800 -> 7804 (+4), TIERCOMMIT 164 -> 164 (+0) — re-export/rename/one-segment-call fix.
#                ALL 12363 -> 12370 (+7), NOIMPORTED 7804 -> 7811 (+7), TIERCOMMIT 164 -> 164 (+0) — extern + const/static visibility fix.
#                ALL 12370 -> 12374 (+4), NOIMPORTED 7811 -> 7815 (+4), TIERCOMMIT 164 -> 164 (+0) — qualified const/static paths + const identity carry.
#                ALL 12374 -> 12375 (+1), NOIMPORTED 7815 -> 7816 (+1), TIERCOMMIT 164 -> 164 (+0) — static identity keying.
#                ALL 12370 -> 12372 (+2), NOIMPORTED 7811 -> 7813 (+2), TIERCOMMIT 164 -> 164 (+0) — ADR 0033 I2 S3: deem_circuit_join_e2e (glob) + std_hashmap_tombstone_churn (nonglob).
#                ALL 12375 -> 12377 (+2), NOIMPORTED 7816 -> 7818 (+2), TIERCOMMIT 164 -> 164 (+0) — merge of deem bdd37afdf (ADR 0033 I2 S3).
#                ALL 12377 -> 12378 (+1), NOIMPORTED 7818 -> 7819 (+1), TIERCOMMIT 164 -> 164 (+0) — metaprog_handler_helper_fns (#743).
#                ALL 12378 -> 12381 (+3), NOIMPORTED 7819 -> 7822 (+3), TIERCOMMIT 164 -> 164 (+0) — let_chain_drops_before_else, if_let_inner_scrutinee_temp_drops_before_else (#742), closure_returns_iter_item_projection_data (#740).
#                ALL 12381 -> 12385 (+4), NOIMPORTED 7822 -> 7826 (+4), TIERCOMMIT 164 -> 164 (+0) — Pins after #730 fixtures: corpus 4871 = 277 + 4594, registry 12385/7826/164.
#                ALL 12385 -> 12390 (+5), NOIMPORTED 7826 -> 7831 (+5), TIERCOMMIT 164 -> 164 (+0) — Pins after #731 fixtures: corpus 4873 = 277 + 4596, registry 12390/7831/164.
#                ALL 12390 -> 12391 (+1), NOIMPORTED 7831 -> 7832 (+1), TIERCOMMIT 164 -> 164 (+0) — merge of deem e25c2278e (ADR 0033 I2 S4): deem_circuit_set_e2e (glob).
#                ALL 12391 -> 12391 (+0), NOIMPORTED 7832 -> 7832 (+0), TIERCOMMIT 164 -> 163 (-1) — Pins after the loop_local squeue closure: corpus 4875 = 278 + 4597, registry 12391/7832/163.
#                ALL 12391 -> 12392 (+1), NOIMPORTED 7832 -> 7833 (+1), TIERCOMMIT 163 -> 163 (+0) — merge of deem 0dd2736ea (ADR 0033 I2 S4 rels): deem_circuit_rel_e2e (glob).
#                ALL 12392 -> 12393 (+1), NOIMPORTED 7833 -> 7834 (+1), TIERCOMMIT 163 -> 163 (+0) — metacall_block_thunk_as_ast (M2).
#                ALL 12393 -> 12396 (+3), NOIMPORTED 7834 -> 7837 (+3), TIERCOMMIT 163 -> 163 (+0) — D1: fail fixture quote_vis_empty_const_private_fail + GENDIR_CASES adv_rec_tc, wql_chain_wide_e2e.
#                ALL 12392 -> 12393 (+1), NOIMPORTED 7833 -> 7834 (+1), TIERCOMMIT 163 -> 163 (+0) — ADR 0033 I2 S5: deem_circuit_group_e2e (glob).
#                ALL 12396 -> 12397 (+1), NOIMPORTED 7837 -> 7838 (+1), TIERCOMMIT 163 -> 163 (+0) — merge of deem 11413c1ae (deem_circuit_group_e2e) over D1.
#                ALL 12397 -> 12398 (+1), NOIMPORTED 7838 -> 7839 (+1), TIERCOMMIT 163 -> 163 (+0) — ADR 0033 I2 S5b: deem_circuit_env_e2e (glob).
#                ALL 12398 -> 12400 (+2), NOIMPORTED 7839 -> 7841 (+2), TIERCOMMIT 163 -> 163 (+0) — M3 metacall_value_import_args + metacall_block_str_ret (merged over S5b).
#                ALL 12400 -> 12401 (+1), NOIMPORTED 7841 -> 7842 (+1), TIERCOMMIT 163 -> 163 (+0) — ADR 0033 I2 S5c: deem_circuit_usum_e2e (glob), merged over M3.
#                ALL 12401 -> 12402 (+1), NOIMPORTED 7842 -> 7843 (+1), TIERCOMMIT 163 -> 163 (+0) — ADR 0033 I2 outer joins: deem_circuit_outer_e2e (glob).
#                ALL 12402 -> 12404 (+2), NOIMPORTED 7843 -> 7845 (+2), TIERCOMMIT 163 -> 163 (+0) — M7 deem_class_source_fn_type_arg (glob) + deem_class_source_fn_type_arity_fail.
#                ALL 12404 -> 12405 (+1), NOIMPORTED 7845 -> 7846 (+1), TIERCOMMIT 163 -> 163 (+0) — ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (glob).
#                ALL 12405 -> 12410 (+5), NOIMPORTED 7846 -> 7851 (+5), TIERCOMMIT 163 -> 163 (+0) — merge of deem c03a8640f (deem_circuit_trav_e2e, glob) over S9b row 2 (+1 pass trait_method_value_sole_impl_not_inherent, +4 fail trait_impl_missing_method_*).
#                ALL 12410 -> 12413 (+3), NOIMPORTED 7851 -> 7854 (+3), TIERCOMMIT 163 -> 163 (+0) — BC 'static borrow carries no loan (+1 pass bc_static_field_result_no_arg_loan, +1 fail bc_option_mut_result_keeps_arg_loan_fail) + squeue where_concrete_self_generic_trait_arg_static_call_refused.
#                ALL 12413 -> 12418 (+5), NOIMPORTED 7854 -> 7859 (+5), TIERCOMMIT 163 -> 167 (+4) — Pins after BC 'static fixes.
#                ALL 12418 -> 12420 (+2), NOIMPORTED 7859 -> 7861 (+2), TIERCOMMIT 167 -> 167 (+0) — ADR 0033 I2 S6: deem_circuit_str_e2e (glob) + deem_circuit_row_noeq_fail. (merge of main 20eb365be)
#                ALL 12420 -> 12421 (+1), NOIMPORTED 7861 -> 7862 (+1), TIERCOMMIT 167 -> 167 (+0) — ADR 0033 I3 min/max: deem_circuit_minmax_e2e (glob).
#                ALL 12421 -> 12423 (+2), NOIMPORTED 7862 -> 7864 (+2), TIERCOMMIT 167 -> 167 (+0) — merge of deem 4eaaf9308 (deem_circuit_minmax_e2e, glob) over S9b row 2 by-node (+1 pass, +1 fail).
#                ALL 12423 -> 12424 (+1), NOIMPORTED 7864 -> 7865 (+1), TIERCOMMIT 167 -> 167 (+0) — S9b row 2: tuple == by owner identity (+1 pass fixture).
#                ALL 12424 -> 12426 (+2), NOIMPORTED 7865 -> 7867 (+2), TIERCOMMIT 167 -> 167 (+0) — auto_trait_impl_by_owner_identity.
#                ALL 12426 -> 12425 (-1), NOIMPORTED 7867 -> 7866 (-1), TIERCOMMIT 167 -> 165 (-2) — merge of deem af83d8d2e (ADR 0033 I4: deem_circuit_rec_e2e glob +1; tier_commit gates incr_scc_driver_count, incr_mutrec_refusal deleted -2) over auto_trait_impl_by_owner_identity.
#                ALL 12425 -> 12426 (+1), NOIMPORTED 7866 -> 7867 (+1), TIERCOMMIT 165 -> 165 (+0) — e0184_generic_impl_pair.
#                ALL 12426 -> 12429 (+3), NOIMPORTED 7867 -> 7870 (+3), TIERCOMMIT 165 -> 165 (+0) — merge of deem d441445bc (ADR 0033 I6 S1: deem_circuit_recompute_e2e glob +1) over enum_instance_{,drop_}by_owner_identity (+2 pass).
#                ALL 12429 -> 12430 (+1), NOIMPORTED 7870 -> 7871 (+1), TIERCOMMIT 165 -> 165 (+0) — tuple_eq_refmut_element.
#                ALL 12430 -> 12432 (+2), NOIMPORTED 7871 -> 7873 (+2), TIERCOMMIT 165 -> 165 (+0) — merge of deem e62006bc6 (ADR 0033 I7: deem_circuit_lattice_e2e, deem_circuit_lattice_negcycle glob +2).
#                ALL 12432 -> 12434 (+2), NOIMPORTED 7873 -> 7875 (+2), TIERCOMMIT 165 -> 165 (+0) — bc_drop_impl_by_owner_identity (+1 pass, +1 fail).
#                ALL 12434 -> 12435 (+1), NOIMPORTED 7875 -> 7876 (+1), TIERCOMMIT 165 -> 165 (+0) — merge of deem 61e60d73d (ADR 0033 I9: deem_circuit_explain_e2e glob +1).
#                ALL 12435 -> 12436 (+1), NOIMPORTED 7876 -> 7877 (+1), TIERCOMMIT 165 -> 165 (+0) — coex_trait_homonym_bound (+1 pass).
#                ALL 12436 -> 12437 (+1), NOIMPORTED 7877 -> 7878 (+1), TIERCOMMIT 165 -> 166 (+1) — merge of deem 5ccbc2fb6 (ADR 0039 M7 seam S1a-S1d: tier_commit lint logos_00_blockstore_seam +1).
#                ALL 12437 -> 12438 (+1), NOIMPORTED 7878 -> 7879 (+1), TIERCOMMIT 166 -> 167 (+1) — logos_09_mround_dangling (tier_commit gate +1).
#                ALL 12438 -> 12441 (+3), NOIMPORTED 7879 -> 7882 (+3), TIERCOMMIT 167 -> 167 (+0) — qualified trait paths: pass/qualified_trait_path_slots, pass/coex_trait_qualified_path, fail/qualified_impl_target_shadowed (+2 pass, +1 fail).
#                ALL 12441 -> 12442 (+1), NOIMPORTED 7882 -> 7883 (+1), TIERCOMMIT 167 -> 167 (+0) — : pass/use_as_renamed_trait_slots_homonym (+1 pass, nonglob).
#                ALL 12442 -> 12444 (+2), NOIMPORTED 7883 -> 7885 (+2), TIERCOMMIT 167 -> 168 (+1) — : merge of deem 64cb6417f (ADR 0040 B1: pass/memoria_store_abort_born +1 pass nonglob; tier_commit logos_09_store_abort_born_valgrind +1).
#                ALL 12444 -> 12446 (+2), NOIMPORTED 7885 -> 7887 (+2), TIERCOMMIT 168 -> 168 (+0) — : pass/bc_box_dyn_field_static_bound_admits (+1 pass, nonglob), fail/bc_box_dyn_field_borrow_escape_fail (+1 fail).
#                ALL 12446 -> 12447 (+1), NOIMPORTED 7887 -> 7888 (+1), TIERCOMMIT 168 -> 168 (+0) — : pass/impl_target_one_switch (+1 pass, nonglob).
#                ALL 12447 -> 12448 (+1), NOIMPORTED 7888 -> 7889 (+1), TIERCOMMIT 168 -> 168 (+0) — : pass/impl_ref_slice_bound_dispatch (+1 pass, nonglob)..
#                ALL 12448 -> 12544 (+96), NOIMPORTED 7889 -> 7985 (+96), TIERCOMMIT 168 -> 168 (+0) — : merge of deem 769fb6921 (ADR 0040 B2: tier_full family logos_09_devstore_* +95; pass/memoria_store_device_publish +1 pass nonglob)..
#                ALL 12544 -> 12548 (+4), NOIMPORTED 7985 -> 7989 (+4), TIERCOMMIT 168 -> 168 (+0) — : pass/impl_ref_and_mut_ref_slice_two_types (+1 pass, nonglob), fail/impl_ref_slice_method_on_mut_ref_slice_fail, impl_ref_slice_bound_at_mut_ref_slice_fail, impl_mut_ref_slice_method_on_ref_slice_fail (+3 fail)..
#                ALL 12548 -> 12550 (+2), NOIMPORTED 7989 -> 7991 (+2), TIERCOMMIT 168 -> 169 (+1) — : merge of deem 396f2e8e8 (ADR 0040 B3: pass/memoria_store_file_device +1 pass nonglob; tier_commit logos_09_store_file_device_crash +1)..
#                ALL 12550 -> 12554 (+4), NOIMPORTED 7991 -> 7995 (+4), TIERCOMMIT 169 -> 169 (+0) — +1 pass, +3 fail: unsized slice alias.
#                ALL 12554 -> 12556 (+2), NOIMPORTED 7995 -> 7997 (+2), TIERCOMMIT 169 -> 169 (+0) — +2 pass: impl target keyed by struct identity.
#                ALL 12556 -> 12558 (+2), NOIMPORTED 7997 -> 7999 (+2), TIERCOMMIT 169 -> 169 (+0) — +1 pass, +1 fail: qualified generic impl target.
#                ALL 12558 -> 12559 (+1), NOIMPORTED 7999 -> 8000 (+1), TIERCOMMIT 169 -> 169 (+0) — +1 pass: variadic impl method call on tuple.
#                ALL 12559 -> 12560 (+1), NOIMPORTED 8000 -> 8001 (+1), TIERCOMMIT 169 -> 169 (+0) — +1 pass: renamed impl target with bare import.
#                ALL 12560 -> 12564 (+4), NOIMPORTED 8001 -> 8005 (+4), TIERCOMMIT 169 -> 169 (+0) — +2 pass, +2 fail: block-local struct.
#                ALL 12564 -> 12565 (+1), NOIMPORTED 8005 -> 8006 (+1), TIERCOMMIT 169 -> 169 (+0) — +1 pass: block-local enum and alias.
#                ALL 12565 -> 12660 (+95), NOIMPORTED 8006 -> 8101 (+95), TIERCOMMIT 169 -> 169 (+0) — merge deem 46b7141c8 (B4): +95 logos_09_devcache_*.
#                ALL 12660 -> 12664 (+4), NOIMPORTED 8101 -> 8105 (+4), TIERCOMMIT 169 -> 169 (+0) — block-local impls: +3 pass, +1 fail.
#                ALL 12664 -> 12668 (+4), NOIMPORTED 8105 -> 8109 (+4), TIERCOMMIT 169 -> 169 (+0) — block-local impls + block-scoped local items.
#                ALL 12668 -> 12669 (+1), NOIMPORTED 8109 -> 8110 (+1), TIERCOMMIT 169 -> 169 (+0) — after merge of deem 22c831f5e (B5).
#                ALL 12669 -> 12673 (+4), NOIMPORTED 8110 -> 8114 (+4), TIERCOMMIT 169 -> 169 (+0) — block-local use.
#                ALL 12673 -> 12678 (+5), NOIMPORTED 8114 -> 8119 (+5), TIERCOMMIT 169 -> 169 (+0) — block-local static.
#                ALL 12678 -> 12682 (+4), NOIMPORTED 8119 -> 8123 (+4), TIERCOMMIT 169 -> 169 (+0) — block-local trait.
#                ALL 12682 -> 12686 (+4), NOIMPORTED 8123 -> 8127 (+4), TIERCOMMIT 169 -> 169 (+0) — block-local shadowing.
#                ALL 12686 -> 12688 (+2), NOIMPORTED 8127 -> 8129 (+2), TIERCOMMIT 169 -> 169 (+0) — block pub use.
#                ALL 12688 -> 12691 (+3), NOIMPORTED 8129 -> 8132 (+3), TIERCOMMIT 169 -> 169 (+0) — merge of deem 17f7a4a85 (ADR 0039 M8): +memoria_circuit_stored (pass + devcache + devstore).
#                ALL 12691 -> 12501 (-190), NOIMPORTED 8132 -> 7942 (-190), TIERCOMMIT 169 -> 169 (+0) — merge of deem 9d8a012ed: one registry entry per device fixture (45171ab13), three plan gates fold facts (6298caa5c), I8 fixtures.
#                ALL 12501 -> 12502 (+1), NOIMPORTED 7942 -> 7943 (+1), TIERCOMMIT 169 -> 170 (+1) — logos_09_clean_compile_no_diagnostics.
#                ALL 12502 -> 12505 (+3), NOIMPORTED 7943 -> 7946 (+3), TIERCOMMIT 170 -> 170 (+0) — block-local attributes (+2 fail, +1 pass; impl_attribute fail -> pass).
#                ALL 12505 -> 12506 (+1), NOIMPORTED 7946 -> 7947 (+1), TIERCOMMIT 170 -> 170 (+0) — merge of deem 27e7e2053 (ADR 0039 M0): +memory_model_describe.
#                ALL 12506 -> 12511 (+5), NOIMPORTED 7947 -> 7952 (+5), TIERCOMMIT 170 -> 170 (+0) — shadowed impl targets by identity (+6 pass, +1 fail, -2 fail).
#                ALL 12511 -> 12513 (+2), NOIMPORTED 7952 -> 7954 (+2), TIERCOMMIT 170 -> 170 (+0) — handler triggers on block-local types (+2 pass, +1 fail, -1 fail).
#                ALL 12513 -> 12520 (+7), NOIMPORTED 7954 -> 7961 (+7), TIERCOMMIT 170 -> 170 (+0) — GENDIR_CASES += 7 (the D1 rows' representatives).
#                ALL 12520 -> 12525 (+5), NOIMPORTED 7961 -> 7966 (+5), TIERCOMMIT 170 -> 170 (+0) — block-local items' written names (+2 pass, +3 fail).
#                ALL 12525 -> 12526 (+1), NOIMPORTED 7966 -> 7967 (+1), TIERCOMMIT 170 -> 170 (+0) — merge of deem 47ec147d7 (ADR 0027 S2): +pass/writ_table_metadata.
#                ALL 12526 -> 12527 (+1), NOIMPORTED 7967 -> 7968 (+1), TIERCOMMIT 170 -> 170 (+0) — ADR 0028 S7, the BIR checks every corpus fn (+1 fail).
#                ALL 12527 -> 12528 (+1), NOIMPORTED 7968 -> 7969 (+1), TIERCOMMIT 170 -> 170 (+0) — merge of deem 7431509f5 (ADR 0027 S5(a)): +pass/memoria_btfl_spanning.
#                ALL 12528 -> 12527 (-1), NOIMPORTED 7969 -> 7968 (-1), TIERCOMMIT 170 -> 170 (+0) — ADR 0028 S7 deletes the old checker; lint_record_borrow_monopoly (its record_borrow) retired.
#                ALL 12527 -> 12529 (+2), NOIMPORTED 7968 -> 7970 (+2), TIERCOMMIT 170 -> 170 (+0) — ADR 0029 S3.1, a closure body's return is its own (+2 pass).
#                ALL 12529 -> 12536 (+7), NOIMPORTED 7970 -> 7977 (+7), TIERCOMMIT 170 -> 170 (+0) — merge of deem 08ec078e6 (ADR 0027 S5(b),(c)): +1 pass, +6 fail.
#                ALL 12536 -> 12537 (+1), NOIMPORTED 7977 -> 7978 (+1), TIERCOMMIT 170 -> 170 (+0) — merge of deem 631b4be92 (ADR 0027 S5(d1)): +pass/memoria_multimap_spanning_cursors.
#                ALL 12537 -> 12539 (+2), NOIMPORTED 7978 -> 7980 (+2), TIERCOMMIT 170 -> 170 (+0) — ADR 0029 S3.2 step 2, the env laid out from the literal's record (+2 pass).
#                ALL 12539 -> 12544 (+5), NOIMPORTED 7980 -> 7985 (+5), TIERCOMMIT 170 -> 170 (+0) — merge of deem 1cbf6913a (ADR 0027 S5(d2)): +3 pass, +2 fail.
#                ALL 12544 -> 12546 (+2), NOIMPORTED 7985 -> 7987 (+2), TIERCOMMIT 170 -> 170 (+0) — ADR 0029 S6, #90 (+1 pass, +1 fail).
#                ALL 12546 -> 12547 (+1), NOIMPORTED 7987 -> 7988 (+1), TIERCOMMIT 170 -> 170 (+0) — ADR 0028 O4, E0106 for a nested `&[T]` result (+1 fail).
#                ALL 12547 -> 12550 (+3), NOIMPORTED 7988 -> 7991 (+3), TIERCOMMIT 170 -> 170 (+0) — merge of deem 7612ab75e (S5(d3) + `<T as Tr<A>>::f`): +2 pass, +1 fail.
#                ALL 12550 -> 12551 (+1), NOIMPORTED 7991 -> 7992 (+1), TIERCOMMIT 170 -> 170 (+0) — merge of main 84ca01a21 into deem: +1 memoria_ctr_unbounded_top_keys (nonglob, deem 1fba3b3bb).
#                ALL 12551 -> 12552 (+1), NOIMPORTED 7992 -> 7993 (+1), TIERCOMMIT 170 -> 170 (+0) — ADR 0027 S5(e1): +memoria_ctr_unbounded_int_keys (pass, nonglob).
#                ALL 12551 -> 12552 (+1), NOIMPORTED 7992 -> 7993 (+1), TIERCOMMIT 170 -> 170 (+0) — #[repr(uN)] on an enum of a named package (+1 pass).
#                ALL 12552 -> 12553 (+1), NOIMPORTED 7993 -> 7994 (+1), TIERCOMMIT 170 -> 170 (+0) — merge of deem 711df6aa8 (S5(e1)) onto main's enum repr fixture: both sides' +1.
#                ALL 12553 -> 12555 (+2), NOIMPORTED 7994 -> 7996 (+2), TIERCOMMIT 170 -> 170 (+0) — merge of main c5b867cd5 into deem: +2 with_entry abort fixtures (pass, nonglob, deem c8828823f).
#                ALL 12555 -> 12556 (+1), NOIMPORTED 7996 -> 7997 (+1), TIERCOMMIT 170 -> 170 (+0) — ADR 0027 S5(e2a): +memoria_btfl_branch_too_small_abort (pass, nonglob).
#                ALL 12556 -> 12557 (+1), NOIMPORTED 7997 -> 7998 (+1), TIERCOMMIT 170 -> 170 (+0) — S5(e2b.2) memoria_btfl_bytes_keys.
#                ALL 12557 -> 12558 (+1), NOIMPORTED 7998 -> 7999 (+1), TIERCOMMIT 170 -> 170 (+0) — S5(e2c) memoria_keycodec_ordrow.
#                ALL 12558 -> 12562 (+4), NOIMPORTED 7999 -> 8003 (+4), TIERCOMMIT 170 -> 170 (+0) — S5(e2d): +memoria_ctr_unbounded_str_keys, +memoria_btfl_branch_three_rows (nonglob); +container_codec_key_fail, +container_codec_bounded_fail.
#                ALL 12556 -> 12558 (+2), NOIMPORTED 7997 -> 7999 (+2), TIERCOMMIT 170 -> 170 (+0) — primitive-repr data enums: +pass/enum_repr_data_primitive_layout, enum_repr_clike_pattern_through_ref (pass, nonglob).
#                ALL 12558 -> 12562 (+4), NOIMPORTED 7999 -> 8003 (+4), TIERCOMMIT 170 -> 169 (-1) — explicit discriminants on data variants: +2 pass (enum_repr_data_explicit_discriminant, enum_wide_discriminant_match), +3 fail (E0732, repr range, E0081); squeue enum_discriminant_validation_admitted closed (-1, its tier-commit row).
#                ALL 12568 -> 12571 (+3), NOIMPORTED 8009 -> 8012 (+3), TIERCOMMIT 169 -> 168 (-1) — assert! in the HIR pass: +2 pass (assert_with_message, assert_in_macro_expansion), +2 fail (macro_in_macro_expansion_refused_fail, antiquote_in_nested_macro_args_fail); squeue assert_with_message_crash closed (-1 open program).
#                ALL 12571 -> 12572 (+1), NOIMPORTED 8012 -> 8013 (+1), TIERCOMMIT 168 -> 168 (+0) — Iterator adapters generic over FnMut: +pass/iter_adapter_capturing_closures; squeue iter_filter_capturing_closure_refused closed, turbofish_nested_infer_hole_crash opened (open programs net 0).
#                ALL 12572 -> 12573 (+1), NOIMPORTED 8013 -> 8014 (+1), TIERCOMMIT 168 -> 168 (+0) — merge of main d5ab21d1d with deem S9 af36abd94: +memoria_dirmap_top_level (pass, nonglob).
#                ALL 12573 -> 12582 (+9), NOIMPORTED 8014 -> 8023 (+9), TIERCOMMIT 168 -> 165 (-3) — enum variance + const-shadowing binders: +10 fail (const_shadow_{let,let_mut,match_binding,fn_param,closure_param,for_binding}_fail, static_shadow_match_fail, ref_shorthand_shadows_const_fail, enum_fn_payload_contravariant_fail, enum_mutref_payload_invariant_fail), +2 pass (enum_variance_from_payloads, struct_shorthand_const_pattern), bc_mutstaticunsafe_shadowed_local_twin pass -> fail (rustc E0530); squeue -3 open programs.
#                ALL 12582 -> 12583 (+1), NOIMPORTED 8023 -> 8024 (+1), TIERCOMMIT 165 -> 162 (-3) — an annotated let is a declared type to BIR: +3 fail (static_annotated_{local,tup,arr}_store_fail), +1 pass (static_annotated_local_takes_static); squeue -3 open programs.
#                ALL 12583 -> 12585 (+2), NOIMPORTED 8024 -> 8026 (+2), TIERCOMMIT 162 -> 161 (-1) — a nested turbofish `_` is inferred: +1 pass (turbofish_nested_infer_hole), +2 fail (turbofish_nested_hole_{uninferable,mismatch}_fail); squeue -1 open program.
#                ALL 12585 -> 12588 (+3), NOIMPORTED 8026 -> 8029 (+3), TIERCOMMIT 161 -> 159 (-2) — statement-position values must be (): +4 fail (let_else_nondiverging_else_fail, nonunit_{if,match}_statement_fail, unit_fn_tail_value_fail), +1 pass (tail_value_positions); squeue -2 open programs.
#                ALL 12588 -> 12588 (+0), NOIMPORTED 8029 -> 8029 (+0), TIERCOMMIT 159 -> 158 (-1) — unary minus traps on overflow: +1 pass (unary_neg_min_traps); squeue -1 open program.
#                ALL 12588 -> 12588 (+0), NOIMPORTED 8029 -> 8029 (+0), TIERCOMMIT 158 -> 157 (-1) — assignment evaluates the value first: +1 pass (assignment_value_before_place); squeue -1 open program.
#                ALL 12588 -> 12588 (+0), NOIMPORTED 8029 -> 8029 (+0), TIERCOMMIT 157 -> 153 (-4) — three crashes become diagnostics: +3 fail (closure_mixed_return_types_fail, recursive_type_via_option_payload_fail, array_nonconst_length_fail), +1 pass (recursive_type_through_indirection); squeue -4 open programs (one already fixed).
#                ALL 12588 -> 12588 (+0), NOIMPORTED 8029 -> 8029 (+0), TIERCOMMIT 153 -> 152 (-1) — indexing an array rvalue: +1 pass (array_call_result_index); squeue -1 open program.
#                ALL 12588 -> 12589 (+1), NOIMPORTED 8029 -> 8030 (+1), TIERCOMMIT 152 -> 151 (-1) — format named + captured args: +1 pass (format_named_and_captured_args), +1 fail (format_capture_unknown_name_fail); squeue -1 open program.
#                ALL 12589 -> 12589 (+0), NOIMPORTED 8030 -> 8030 (+0), TIERCOMMIT 151 -> 150 (-1) — destructuring assignment into places: +1 pass (destructuring_assign_places); squeue -1 open program.
#                ALL 12573 -> 12574 (+1), NOIMPORTED 8014 -> 8015 (+1), TIERCOMMIT 168 -> 168 (+0) — ADR 0027 S8 step A, memoria_dirmap_remove joins nonglob.
#                ALL 12574 -> 12575 (+1), NOIMPORTED 8015 -> 8016 (+1), TIERCOMMIT 168 -> 168 (+0) — ADR 0027 S8 step B, memoria_ctr_meta_spill joins nonglob.
#                ALL 12575 -> 12591 (+16), NOIMPORTED 8016 -> 8032 (+16), TIERCOMMIT 168 -> 151 (-17) — merge main 053ec7762 (main 4995/4701, 12589/8030/151) + deem memoria_dirmap_remove, memoria_ctr_meta_spill.
#                ALL 12589 -> 12591 (+2), NOIMPORTED 8030 -> 8032 (+2), TIERCOMMIT 150 -> 150 (+0) — merge of deem c0056b450 (S8) onto main c3e1e9a3e: deem's +2 (memoria_dirmap_remove, memoria_ctr_meta_spill) over main's 12589/8030/150.
#                ALL 12591 -> 12592 (+1), NOIMPORTED 8032 -> 8033 (+1), TIERCOMMIT 150 -> 149 (-1) — a generic is implicitly Sized in C-OBL: +1 fail (blanket_impl_implicit_sized_fail), +1 pass (blanket_impl_maybe_sized_holds_unsized); squeue -1 open program.
#                ALL 12592 -> 12592 (+0), NOIMPORTED 8033 -> 8033 (+0), TIERCOMMIT 149 -> 148 (-1) — File is a Read/Write stream: +1 pass (file_read_write_stream_lines); squeue -1 open program.
#                ALL 12592 -> 12594 (+2), NOIMPORTED 8033 -> 8035 (+2), TIERCOMMIT 148 -> 147 (-1) — aggregate operands in order in BIR: +2 fail (struct_field_move_then_index_read_fail, tuple_move_then_read_fail), +1 pass (aggregate_operands_in_order); squeue -1 open program.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 147 -> 146 (-1) — a match guard is a temporary scope: +1 pass (match_guard_temp_drops_at_guard_end); squeue -1 open program.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 146 -> 145 (-1) — str range index checks char boundaries: +1 pass (str_range_index_char_boundary); squeue -1 open program.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 145 -> 144 (-1) — closure param inferred from a later use (re-measured): +1 pass (closure_param_type_from_later_use); squeue -1 open program.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 144 -> 141 (-3) — union FRU E0436, extern fn param pattern E0130, labeled block values: +2 fail, +1 pass (labeled_block_values); squeue -3 open programs.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 141 -> 140 (-1) — 128-bit literals beyond u64: +1 pass (int128_literal_beyond_u64); squeue -1 open program.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 140 -> 139 (-1) — multi-line string literals and continuations: +1 pass (string_literal_multiline_and_continuation); squeue -1 open program.
#                ALL 12594 -> 12595 (+1), NOIMPORTED 8035 -> 8036 (+1), TIERCOMMIT 147 -> 147 (+0) — memoria_ctr_instance_pool (ADR 0027 S13) joins the non-glob half.
#                ALL 12594 -> 12595 (+1), NOIMPORTED 8035 -> 8036 (+1), TIERCOMMIT 139 -> 139 (+0) — merge of deem 94b1e6846 (S13) onto main f6c4b1016: deem's +1 (memoria_ctr_instance_pool) over main's 12594/8035/139.
#                ALL 12595 -> 12595 (+0), NOIMPORTED 8036 -> 8036 (+0), TIERCOMMIT 139 -> 137 (-2) — const range-pattern bounds and raw borrows: +1 pass (range_pattern_const_bounds_and_raw_borrow), +1 fail (range_pattern_runtime_bound_fail); squeue -2 open programs.
#                ALL 12595 -> 12595 (+0), NOIMPORTED 8036 -> 8036 (+0), TIERCOMMIT 137 -> 136 (-1) — assoc-const path patterns: +1 pass (assoc_const_path_pattern); squeue -1 open program.
#                ALL 12595 -> 12595 (+0), NOIMPORTED 8036 -> 8036 (+0), TIERCOMMIT 136 -> 135 (-1) — safe mem::swap/replace/take: +1 pass (mem_swap_replace_take_safe); squeue -1 open program.
#                ALL 12595 -> 12594 (-1), NOIMPORTED 8036 -> 8035 (-1), TIERCOMMIT 135 -> 132 (-3) — Rust 2024 extern-block forms: +1 pass (extern_block_rust2024_forms), +1 fail (extern_item_bad_qualifier_fail); squeue -3 open programs.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 132 -> 131 (-1) — inner doc comments in a fn body: +1 pass (inner_doc_in_fn_body); squeue -1 open program.
#                ALL 12594 -> 12594 (+0), NOIMPORTED 8035 -> 8035 (+0), TIERCOMMIT 131 -> 130 (-1) — const generic param defaults: +1 pass (const_generic_param_default); squeue -1 open program.
#                ALL 12595 -> 12597 (+2), NOIMPORTED 8036 -> 8038 (+2), TIERCOMMIT 135 -> 135 (+0) — S6/S7: memoria_row_tables, memoria_ctr_meta_survives_emptying.
#                ALL 12594 -> 12596 (+2), NOIMPORTED 8035 -> 8037 (+2), TIERCOMMIT 130 -> 130 (+0) — merge of deem a737285e9 (S6/S7) onto main 4f713a3e8: deem's +2 fixtures over main's 12594/8035/130.
#                ALL 12596 -> 12598 (+2), NOIMPORTED 8037 -> 8039 (+2), TIERCOMMIT 130 -> 130 (+0) — generic source impl rel columns: +1 pass (deem_generic_source_rel_columns), +1 fail (deem_generic_source_copy_bound_fail).
#                ALL 12598 -> 12597 (-1), NOIMPORTED 8039 -> 8038 (-1), TIERCOMMIT 130 -> 128 (-2) — a consuming FnOnce call drops the closure: +1 pass (fnonce_call_consumes_closure_captures); squeue -2 open programs (one program, two rows).
#                ALL 12597 -> 12601 (+4), NOIMPORTED 8038 -> 8042 (+4), TIERCOMMIT 128 -> 124 (-4) — guard moves / &mut capture by value / callee outlives to result: +2 pass (backedge_reassigned_loan_not_live, guard_reads_arm_bindings), +6 fail (guard_closure_moves_scrutinee_fail, guard_closure_moves_ref_mut_binding_fail, wf_self_type_impl_lifetime_mismatch_fail, callee_outlives_ties_result_fail, closure_moves_mutref_capture_fail, guard_moves_arm_binding_fail); squeue -4 open programs.
#                ALL 12601 -> 12603 (+2), NOIMPORTED 8042 -> 8044 (+2), TIERCOMMIT 124 -> 123 (-1) — indexing through an Index bound + Rust's Output spelling: +2 pass (generic_index_output, index_bound_rust_spelling), +1 fail (index_only_bound_assign_fail); squeue -1 open program.
#                ALL 12598 -> 12599 (+1), NOIMPORTED 8039 -> 8040 (+1), TIERCOMMIT 130 -> 130 (+0) — S6/S7 scan: memoria_row_table_scan (deem).
#                ALL 12603 -> 12604 (+1), NOIMPORTED 8044 -> 8045 (+1), TIERCOMMIT 123 -> 123 (+0) — merge of deem e9a7b0a0a (ADR 0027 S6/S7 scan) onto main 82d66fd48: deem's +1 fixture (memoria_row_table_scan) over main's 12603/8044/123.
#                ALL 12604 -> 12605 (+1), NOIMPORTED 8045 -> 8046 (+1), TIERCOMMIT 123 -> 123 (+0) — S11(a): memoria_ctr_vle_replace.
#                ALL 12605 -> 12610 (+5), NOIMPORTED 8046 -> 8051 (+5), TIERCOMMIT 123 -> 122 (-1) — `if let` match guards: +4 pass (match_guard_if_let, _forms, _places, _temps), +2 fail (match_guard_if_let_moves_binding_fail, match_guard_if_let_ref_assign_fail); squeue -1 open program.
#                ALL 12610 -> 12611 (+1), NOIMPORTED 8051 -> 8052 (+1), TIERCOMMIT 122 -> 122 (+0) — S11(b1): memoria_ctr_unbounded_overwrite.
#                ALL 12611 -> 12612 (+1), NOIMPORTED 8052 -> 8053 (+1), TIERCOMMIT 122 -> 122 (+0) — S11(c): memoria_row_col_edit.
#                ALL 12612 -> 12613 (+1), NOIMPORTED 8053 -> 8054 (+1), TIERCOMMIT 122 -> 122 (+0) — a generic value moves into a tuple literal: +1 pass (generic_value_into_tuple_moves).
#                ALL 12613 -> 12614 (+1), NOIMPORTED 8054 -> 8055 (+1), TIERCOMMIT 122 -> 122 (+0) — S12(a): +1 pass fixture memoria_row_index (nonglob).
#                ALL 12614 -> 12615 (+1), NOIMPORTED 8055 -> 8056 (+1), TIERCOMMIT 122 -> 122 (+0) — a container handle named through its CtrFamily projection: +1 pass (memoria_ctr_handle_projection_static).
#                ALL 12615 -> 12618 (+3), NOIMPORTED 8056 -> 8059 (+3), TIERCOMMIT 122 -> 122 (+0) — Vec<Box<dyn Tr>> index-mut receivers and inference through dyn args, `!=` through a PartialEq bound: +2 pass (dyn_box_vec_index_and_infer, generic_ne_through_bound), +1 fail (dyn_box_vec_index_mut_immutable_fail).
#                ALL 12618 -> 12619 (+1), NOIMPORTED 8059 -> 8060 (+1), TIERCOMMIT 122 -> 122 (+0) — S12(b): +1 pass fixture memoria_row_indexed_table (nonglob).
#                ALL 12619 -> 12620 (+1), NOIMPORTED 8060 -> 8061 (+1), TIERCOMMIT 122 -> 122 (+0) — S12(c): +1 pass fixture memoria_row_index_deem (nonglob).
#                ALL 12620 -> 12621 (+1), NOIMPORTED 8061 -> 8062 (+1), TIERCOMMIT 122 -> 122 (+0) — ADR 0027 S14(b1): memoria_btfl_sum_keys.
#                merged onto main 12645/8086/120: ALL 12646, NOIMPORTED 8087, TIERCOMMIT 120.
#                ALL 12646 -> 12650 (+4), NOIMPORTED 8087 -> 8091 (+4), TIERCOMMIT 120 -> 120 (+0) — ADR 0027 S14(a,d): memoria_ctr_sum_keys + 3 fail fixtures.
#                merged onto main 12649/8090/119: ALL 12653, NOIMPORTED 8094, TIERCOMMIT 119.
#                ALL 12648 -> 12648 (+0), NOIMPORTED 8089 -> 8089 (+0), TIERCOMMIT 101 -> 100 (-1) — squeue where_concrete_self_trait_path_static_call_refused closed into pass where_concrete_self_trait_path.
#                ALL 12648 -> 12653 (+5), NOIMPORTED 8089 -> 8094 (+5), TIERCOMMIT 100 -> 103 (+3) — GAT consumers: +pass gat_lending_consumer_bounds, +fail gat_projection_hrtb_bound_unsatisfied_fail; squeue +4 gat_* rows, -1 closed (gat_binding_and_hrtb_projection_bound_unparsed_refused).
#                ALL 12653 -> 12655 (+2), NOIMPORTED 8094 -> 8096 (+2), TIERCOMMIT 103 -> 101 (-2) — GAT regions: +2 pass (gat_impl_return_spellings_match_projection, gat_plain_projection_holds_no_loan), +2 fail (gat_projection_holds_receiver_loan_fail, gat_projection_static_return_fail); squeue -2 closed (gat_projection_not_tied_to_borrow_admitted, gat_impl_elided_return_vs_projection_refused).
#                ALL 12655 -> 12655 (+0), NOIMPORTED 8096 -> 8096 (+0), TIERCOMMIT 101 -> 100 (-1) — squeue unsafe_main_admitted closed into fail unsafe_main_refused_fail.
#                ALL 12655 -> 12654 (-1), NOIMPORTED 8096 -> 8095 (-1), TIERCOMMIT 100 -> 99 (-1) — squeue impl_trait_in_let_admitted closed (E0562; locked by the existing fail/let_impl_trait_annotation_unchecked).
#                ALL 12654 -> 12655 (+1), NOIMPORTED 8095 -> 8096 (+1), TIERCOMMIT 99 -> 99 (+0) — ADR 0025 GAT BatchStream: +fail stream_lending_batch_held_across_pull_fail.
#                ALL 12655 -> 12656 (+1), NOIMPORTED 8096 -> 8097 (+1), TIERCOMMIT 99 -> 99 (+0) — +tuple_struct_field_type_by_identity (pass, nonglob).
#                ALL 12656 -> 12657 (+1), NOIMPORTED 8097 -> 8098 (+1), TIERCOMMIT 99 -> 99 (+0) — +for_range_literal_infers_from_use (pass, nonglob).
#                ALL 12657 -> 12659 (+2), NOIMPORTED 8098 -> 8100 (+2), TIERCOMMIT 99 -> 98 (-1) — no corpus change (widening: 3 fail fixtures, squeue -1).
#                ALL 12659 -> 12660 (+1), NOIMPORTED 8100 -> 8101 (+1), TIERCOMMIT 98 -> 97 (-1) — +impl_ret_static_subtype_of_trait_region (pass, nonglob).
#                ALL 12660 -> 12660 (+0), NOIMPORTED 8101 -> 8101 (+0), TIERCOMMIT 97 -> 96 (-1) — squeue gat_projection_static_return_admitted closed into fail gat_projection_static_return_option_fail.
#                ALL 12660 -> 12662 (+2), NOIMPORTED 8101 -> 8103 (+2), TIERCOMMIT 96 -> 95 (-1) — +extern_abi_defined_fn (pass, nonglob).
#                ALL 12662 -> 12663 (+1), NOIMPORTED 8103 -> 8104 (+1), TIERCOMMIT 95 -> 94 (-1) — +range_generic_char_and_start_fields (pass, nonglob).
#                ALL 12663 -> 12663 (+0), NOIMPORTED 8104 -> 8104 (+0), TIERCOMMIT 94 -> 92 (-2) — +partialeq_rhs_heterogeneous (pass, nonglob).
#                ALL 12663 -> 12664 (+1), NOIMPORTED 8104 -> 8105 (+1), TIERCOMMIT 92 -> 91 (-1) — +tuple_unsized_tail_behind_ref (pass, nonglob).
#                ALL 12664 -> 12667 (+3), NOIMPORTED 8105 -> 8108 (+3), TIERCOMMIT 91 -> 90 (-1) — +dyn_assoc_binding (pass, nonglob).
#                ALL 12667 -> 12669 (+2), NOIMPORTED 8108 -> 8110 (+2), TIERCOMMIT 90 -> 90 (+0) — +assoc_projection_expr_path (pass, nonglob).
#                ALL 12669 -> 12669 (+0), NOIMPORTED 8110 -> 8110 (+0), TIERCOMMIT 90 -> 89 (-1) — +ufcs_trait_call_on_projection_value (pass, nonglob).
#                ALL 12669 -> 12672 (+3), NOIMPORTED 8110 -> 8113 (+3), TIERCOMMIT 89 -> 89 (+0) — merge of deem 4f40afff6 (+3 glob, ADR 0033 D5).
#                ALL 12672 -> 12675 (+3), NOIMPORTED 8113 -> 8116 (+3), TIERCOMMIT 89 -> 89 (+0) — +non_exhaustive_cross_module (pass, nonglob).
#                ALL 12675 -> 12675 (+0), NOIMPORTED 8116 -> 8116 (+0), TIERCOMMIT 89 -> 88 (-1) — squeue struct_unsized_nontail_field_admitted closed into fail struct_unsized_nontail_field_fail.
#                ALL 12675 -> 12676 (+1), NOIMPORTED 8116 -> 8117 (+1), TIERCOMMIT 88 -> 87 (-1) — +no_std_core_prelude (pass, nonglob).
#                ALL 12676 -> 12676 (+0), NOIMPORTED 8117 -> 8117 (+0), TIERCOMMIT 87 -> 86 (-1) — +no_main_custom_entry (pass, nonglob).
#                ALL 12676 -> 12677 (+1), NOIMPORTED 8117 -> 8118 (+1), TIERCOMMIT 86 -> 86 (+0) — +deem_circuit_f64_out_e2e (pass, glob; ADR 0033 I5).
#                ALL 12677 -> 12676 (-1), NOIMPORTED 8118 -> 8117 (-1), TIERCOMMIT 86 -> 85 (-1) — -logos_09_incr_retraction_population (deleted with the compiled tier's retraction admission, ADR 0033 I5).
#                ALL 12676 -> 12675 (-1), NOIMPORTED 8117 -> 8116 (-1), TIERCOMMIT 85 -> 84 (-1) — -logos_09_incr_eligibility_population (ADR 0033 I5: wql_incr_eligibility_matrix on the circuit).
#                ALL 12675 -> 12672 (-3), NOIMPORTED 8116 -> 8113 (-3), TIERCOMMIT 84 -> 84 (+0) — +deem_circuit_rederived_refusals_e2e (ADR 0033 I5; the 4 deleted fail doors are not in this pass population).
#                ALL 12672 -> 12664 (-8), NOIMPORTED 8113 -> 8105 (-8), TIERCOMMIT 84 -> 84 (+0) — -8 DRed phase fixtures (ADR 0033 I5: emit_scc_od_fns deleted; I6 closed, no DRed circuit translation).
#                ALL 12664 -> 12665 (+1), NOIMPORTED 8105 -> 8106 (+1), TIERCOMMIT 84 -> 83 (-1) — : +pass/impl_ret_header_region_named (nonglob), +fail/impl_ret_header_region_self_tied_fail; -squeue impl_method_self_tied_ret_for_header_region_admitted (tier_commit).
#                ALL 12665 -> 12670 (+5), NOIMPORTED 8106 -> 8111 (+5), TIERCOMMIT 83 -> 82 (-1) — : +pass/c_variadic_fn_pointer (nonglob), +5 fail (c_variadic_arg_f32, c_variadic_ptr_arg_u8, c_variadic_ptr_from_fixed_item, fn_ptr_invoke_arity, fn_ptr_field_call_arg_type); -squeue variadic_fn_pointer_type_refused (tier_commit).
#                ALL 12670 -> 12672 (+2), NOIMPORTED 8111 -> 8113 (+2), TIERCOMMIT 82 -> 81 (-1) — : +3 pass (default_method_generics_shadow_impl_generics, default_method_generics_renamed_apart, method_turbofish_infer_hole; nonglob); -squeue default_method_generics_shadow_impl_generics_refused (tier_commit).
#                ALL 12672 -> 12672 (+0), NOIMPORTED 8113 -> 8113 (+0), TIERCOMMIT 81 -> 80 (-1) — squeue len_returns_i64_not_usize closed into pass len_returns_usize.
#                ALL 12672 -> 12674 (+2), NOIMPORTED 8113 -> 8115 (+2), TIERCOMMIT 80 -> 82 (+2) — +squeue assert_eq_mismatch_reported_past_eof, +squeue iterator_default_methods_drop_item_ret_tmp_moved_refused.
#                ALL 12674 -> 12677 (+3), NOIMPORTED 8115 -> 8118 (+3), TIERCOMMIT 82 -> 81 (-1) — exit-value fix: +2 pass +2 fail fixtures, squeue iterator_default_methods_drop_item_ret_tmp_moved_refused closed.
#                ALL 12677 -> 12678 (+1), NOIMPORTED 8118 -> 8119 (+1), TIERCOMMIT 81 -> 81 (+0) — merge deem b488d3b64: +pass/deem_circuit_unit_source_e2e (glob).
#                ALL 12678 -> 12680 (+2), NOIMPORTED 8119 -> 8121 (+2), TIERCOMMIT 81 -> 80 (-1) — assert_eq located: +3 fail fixtures, squeue assert_eq_mismatch_reported_past_eof closed.
#                ALL 12680 -> 12686 (+6), NOIMPORTED 8121 -> 8126 (+5), TIERCOMMIT 80 -> 78 (-2) — E0392: +pass phantom_data_and_projection_use_params, +pass struct_lit_turbofish_fixes_field_types, +5 fail; squeue unused_generic_param_admitted closed; issue-64173 admit->fail (bc_admits_blocked 8->7).
#                ALL 12686 -> 12687 (+1), NOIMPORTED 8126 -> 8127 (+1), TIERCOMMIT 78 -> 76 (-2) — unknown attribute is an error: +3 fail fixtures; squeue global_allocator_attr_ignored_admitted, link_attr_ignored_admitted closed.
#                ALL 12687 -> 12688 (+1), NOIMPORTED 8127 -> 8128 (+1), TIERCOMMIT 76 -> 76 (+0) — merge deem 37381ad86: +pass/deem_circuit_keyed_anti_e2e (glob).
#                ALL 12688 -> 12689 (+1), NOIMPORTED 8128 -> 8129 (+1), TIERCOMMIT 76 -> 76 (+0) — merge deem 37381ad86: +pass/deem_circuit_keyed_anti_e2e, +logos_09_deem_circuit_tick_scale.
#                ALL 12689 -> 12690 (+1), NOIMPORTED 8129 -> 8130 (+1), TIERCOMMIT 76 -> 75 (-1) — instance regions erased: +pass adapter_instance_region_free_of_caller, +fail twin; squeue split_adapter_static_lifetime_refused closed.
#                ALL 12690 -> 12697 (+7), NOIMPORTED 8130 -> 8137 (+7), TIERCOMMIT 75 -> 74 (-1) — asm! fixtures: pass/inline_asm_{inout_double,operands,const_options,places_noreturn} join nonglob; fail/inline_asm_{outside_unsafe,unknown_reg_class,malformed_operand,reg_byte_type}_fail join the registry; the squeue row inline_asm_refused (a tier-commit test) leaves.
#                ALL 12697 -> 12698 (+1), NOIMPORTED 8137 -> 8138 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/let_ascription_region_bounded_admits.
#                ALL 12698 -> 12699 (+1), NOIMPORTED 8138 -> 8139 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/fnptr_generality_legal_directions_admits.
#                ALL 12699 -> 12700 (+1), NOIMPORTED 8139 -> 8140 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/fnptr_generality_literals_impl_admits.
#                ALL 12700 -> 12701 (+1), NOIMPORTED 8140 -> 8141 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/elided_params_named_shared_region_admits.
#                ALL 12701 -> 12703 (+2), NOIMPORTED 8141 -> 8143 (+2), TIERCOMMIT 74 -> 74 (+0) — pass/call_binder_invariant_offer_decides + fail/call_binder_covariant_offer_shorter_fail.
#                ALL 12703 -> 12703 (+0), NOIMPORTED 8143 -> 8143 (+0), TIERCOMMIT 74 -> 74 (+0) — pass/call_binder_invariant_offer_decides + fail/call_binder_covariant_offer_shorter_fail.
#                ALL 12703 -> 12704 (+1), NOIMPORTED 8143 -> 8144 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/fnitem_fnptr_generality_instantiates_admits (nonglob).
#                ALL 12704 -> 12706 (+2), NOIMPORTED 8144 -> 8146 (+2), TIERCOMMIT 74 -> 74 (+0) — pass/call_unmentioned_binder_stays_inferred_admits (nonglob) + fail twin.
#                ALL 12706 -> 12707 (+1), NOIMPORTED 8146 -> 8147 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/fnptr_generality_closure_adt_slice_admits (nonglob).
#                ALL 12707 -> 12709 (+2), NOIMPORTED 8147 -> 8149 (+2), TIERCOMMIT 74 -> 73 (-1) — pass/vec_box_btree_covariant_in_t_admits (squeue row closed) + pass/generic_raw_ptr_index_array_elem + fail/vec_mut_ref_still_invariant_in_t_fail.
#                ALL 12709 -> 12710 (+1), NOIMPORTED 8149 -> 8150 (+1), TIERCOMMIT 73 -> 73 (+0) — pass/dst_borrow_regions_claimed_admits (nonglob).
#                ALL 12710 -> 12712 (+2), NOIMPORTED 8150 -> 8152 (+2), TIERCOMMIT 73 -> 73 (+0) — pass/mut_param_binding_regions_admits + fail/mut_param_rebind_to_local_fail.
#                ALL 12706 -> 12711 (+5), NOIMPORTED 8146 -> 8151 (+5), TIERCOMMIT 74 -> 74 (+0) — ADR 0020 §4.3 DML slice 1a: pass/deem_dml_ordered_map + pass/deem_mut_container_param (glob) + fail/deem_dml_{target_not_mut,update_column,in_rel}_fail.
#                ALL 12712 -> 12717 (+5), NOIMPORTED 8152 -> 8157 (+5), TIERCOMMIT 73 -> 73 (+0) — merge deem eed173950 onto main: its DML slice 1a fixtures above.
#                ALL 12717 -> 12718 (+1), NOIMPORTED 8157 -> 8158 (+1), TIERCOMMIT 73 -> 73 (+0) — pass/self_literal_regions_ascribed_admits (nonglob).
#                ALL 12718 -> 12719 (+1), NOIMPORTED 8158 -> 8159 (+1), TIERCOMMIT 73 -> 74 (+1) — squeue row impl_ref_target_self_receiver_refused.
#                ALL 12719 -> 12720 (+1), NOIMPORTED 8159 -> 8160 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/enum_type_arg_variance_from_definition_admits (nonglob).
#                ALL 12719 -> 12720 (+1), NOIMPORTED 8159 -> 8160 (+1), TIERCOMMIT 74 -> 74 (+0) — ADR 0020 §4.3 DML slices 1b+1c: pass/deem_dml_str_value (glob).
#                ALL 12720 -> 12721 (+1), NOIMPORTED 8160 -> 8161 (+1), TIERCOMMIT 74 -> 74 (+0) — merge deem 1f7379baa onto main: its pass/deem_dml_str_value.
#                ALL 12721 -> 12722 (+1), NOIMPORTED 8161 -> 8162 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/call_result_static_position_admits (nonglob).
#                ALL 12722 -> 12723 (+1), NOIMPORTED 8162 -> 8163 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/struct_field_static_region_admits (nonglob).
#                ALL 12723 -> 12724 (+1), NOIMPORTED 8163 -> 8164 (+1), TIERCOMMIT 74 -> 74 (+0) — pass/closure_bound_ret_tie_per_param_admits (nonglob).
#                ALL 12724 -> 12725 (+1), NOIMPORTED 8164 -> 8165 (+1), TIERCOMMIT 74 -> 73 (-1) — squeue struct_lit_mutref_field_unannotated_static_borrow closed (+1 pass, +1 fail).
#                ALL 12725 -> 12726 (+1), NOIMPORTED 8165 -> 8166 (+1), TIERCOMMIT 73 -> 73 (+0) — ADR 0020 §4.3: pass/deem_multimap_source (glob).
#                ALL 12726 -> 12728 (+2), NOIMPORTED 8166 -> 8168 (+2), TIERCOMMIT 73 -> 72 (-1) — squeue impl_ref_target_self_receiver closed (+2 pass, +1 fail).
#                ALL 12728 -> 12730 (+2), NOIMPORTED 8168 -> 8170 (+2), TIERCOMMIT 72 -> 72 (+0) — ADR 0020 §4.3 multimap DML target: pass/deem_dml_multimap (glob), fail/deem_dml_upsert_multimap_fail.
#                ALL 12730 -> 12732 (+2), NOIMPORTED 8170 -> 8172 (+2), TIERCOMMIT 72 -> 72 (+0) — merge deem 8fc40cd8c onto main: fail/local_borrow_into_caller_region_{panic,loop}_fail on top.
#                ALL 12732 -> 12733 (+1), NOIMPORTED 8172 -> 8173 (+1), TIERCOMMIT 72 -> 72 (+0) — ADR 0020 §4.3 str-key map (Z-set) as a Deem source and DML target: pass/deem_dml_str_key (glob).
#                ALL 12733 -> 12734 (+1), NOIMPORTED 8173 -> 8174 (+1), TIERCOMMIT 72 -> 72 (+0) — ADR 0020 §4.3 str -> str map as a Deem source and DML target: pass/deem_dml_str_str (glob).
#                ALL 12734 -> 12736 (+2), NOIMPORTED 8174 -> 8176 (+2), TIERCOMMIT 72 -> 73 (+1) — ADR 0020 §4.3 slice 2, the bulk insert pipe: pass/deem_dml_bulk_insert (glob) and its call-count gate logos_09_ctr_dml_bulk_insert (tier_commit).
#                ALL 12736 -> 12741 (+5), NOIMPORTED 8176 -> 8181 (+5), TIERCOMMIT 73 -> 72 (-1) — : ADR 0041 R2, squeue rpit_hidden_type_visible_admitted closed (+1 pass, +5 fail, -1 squeue row)..
#                ALL 12741 -> 12744 (+3), NOIMPORTED 8181 -> 8184 (+3), TIERCOMMIT 72 -> 73 (+1) — : ADR 0041 auto-trait leak (+1 pass, +1 fail), squeue row rpitit_hidden_type_visible_admitted (+1)..
#                ALL 12744 -> 12746 (+2), NOIMPORTED 8184 -> 8186 (+2), TIERCOMMIT 73 -> 72 (-1) — : ADR 0041 D6 RPITIT, squeue rpitit_hidden_type_visible_admitted closed (+1 pass, +2 fail, -1 squeue row)..
#                ALL 12746 -> 12748 (+2), NOIMPORTED 8186 -> 8188 (+2), TIERCOMMIT 72 -> 72 (+0) — : alias hole = one inference variable in the BIR (+1 pass, +1 fail)..
#                ALL 12748 -> 12749 (+1), NOIMPORTED 8188 -> 8189 (+1), TIERCOMMIT 72 -> 72 (+0) — : &a[i].N borrows the place (+1 pass)..
#                ALL 12749 -> 12753 (+4), NOIMPORTED 8189 -> 8193 (+4), TIERCOMMIT 72 -> 76 (+4) — : four squeue rows from the interactions battery (+4)..
#                ALL 12753 -> 12753 (+0), NOIMPORTED 8193 -> 8193 (+0), TIERCOMMIT 76 -> 75 (-1) — : squeue dyn_iterator_not_object_safe_refused closed (+1 pass, -1 squeue row)..
#                ALL 12753 -> 12755 (+2), NOIMPORTED 8193 -> 8195 (+2), TIERCOMMIT 75 -> 74 (-1) — : squeue const_array_iter_promoted_refused closed, &mut K a temporary (+2 pass, +1 fail, -1 squeue row)..
#                ALL 12755 -> 12755 (+0), NOIMPORTED 8195 -> 8195 (+0), TIERCOMMIT 74 -> 73 (-1) — : squeue match_ref_binding_static_payload_refused closed (+1 pass, -1 squeue row)..
#                ALL 12755 -> 12756 (+1), NOIMPORTED 8195 -> 8196 (+1), TIERCOMMIT 73 -> 73 (+0) — : dyn binding solves integer literals (+1 pass); squeue row split (box_dyn_iterator_adapter_refused)..
#                ALL 12756 -> 12757 (+1), NOIMPORTED 8196 -> 8197 (+1), TIERCOMMIT 73 -> 73 (+0) — ordered map remove_range/remove_from/remove_up_to (+1 pass memoria_map_remove_range, nonglob half).
#                ALL 12757 -> 12758 (+1), NOIMPORTED 8197 -> 8198 (+1), TIERCOMMIT 73 -> 74 (+1) — : ADR 0043 R0, squeue borrowed_dyn_meets_its_trait_admits opened (+1 squeue row).
#                ALL 12758 -> 12759 (+1), NOIMPORTED 8198 -> 8199 (+1), TIERCOMMIT 74 -> 74 (+0) — memoria_ctr_revert (ADR 0042 E2) joins the nonglob half with 1 door (its dump query).
#                ALL 12759 -> 12764 (+5), NOIMPORTED 8199 -> 8204 (+5), TIERCOMMIT 74 -> 76 (+2) — ADR 0044 R1 fixtures fn_hints_run (pass), fn_inline_bad_arg + fn_inline_on_non_fn (fail), ir fn_hints.
#                ALL 12764 -> 12765 (+1), NOIMPORTED 8204 -> 8205 (+1), TIERCOMMIT 76 -> 76 (+0) — merge deem cdc884ee2: memoria_dir_cache joins the nonglob half.
#                ALL 12765 -> 12767 (+2), NOIMPORTED 8205 -> 8207 (+2), TIERCOMMIT 76 -> 77 (+1) — ADR 0044 R2: pass/inline_cross_archive joins the nonglob half; ir/inline_cross_archive.
#                ALL 12767 -> 12768 (+1), NOIMPORTED 8207 -> 8208 (+1), TIERCOMMIT 77 -> 78 (+1) — ADR 0044 R2b: +1 squeue row iter_max_min_shadowed_by_ord_refused.
#                ALL 12768 -> 12769 (+1), NOIMPORTED 8208 -> 8209 (+1), TIERCOMMIT 78 -> 78 (+0) — ADR 0042 E3: pass/deem_dml_stream_insert joins the glob half with 2 doors.
#                ALL 12769 -> 12770 (+1), NOIMPORTED 8209 -> 8210 (+1), TIERCOMMIT 78 -> 78 (+0) — ADR 0042 E4: pass/memoria_handle_exclusive joins the nonglob half with no door.
#                ALL 12770 -> 12775 (+5), NOIMPORTED 8210 -> 8215 (+5), TIERCOMMIT 78 -> 77 (-1) — Door-2 fix: +pass iter_max_min_by_value (was squeue row), trait_decl_after_impl, iter_max_item_ord_impl_after, impl_after_its_users; +fail trait_decl_after_impl_missing_method, iter_max_item_not_ord; -1 squeue row.
#                ALL 12775 -> 12779 (+4), NOIMPORTED 8215 -> 8219 (+4), TIERCOMMIT 77 -> 77 (+0) — unused_must_use as an error (DIVERGENCES A19): +pass must_use_consumed; +fail must_use_result_dropped, must_use_trait_method_dropped, must_use_type_in_tuple_dropped.
#                ALL 12779 -> 12780 (+1), NOIMPORTED 8219 -> 8220 (+1), TIERCOMMIT 77 -> 77 (+0) — merge deem 19354e3f7 (ADR 0042 E4b), as committed there.
#                ALL 12780 -> 12781 (+1), NOIMPORTED 8220 -> 8221 (+1), TIERCOMMIT 77 -> 78 (+1) — ADR 0046 R0b: +gate logos_09_dep_digest.
#                ALL 12782 -> 12783 (+1), NOIMPORTED 8222 -> 8223 (+1), TIERCOMMIT 78 -> 79 (+1) — ADR 0046 Rn: +gate logos_09_dep_scaling.
#                ALL 12783 -> 12784 (+1), NOIMPORTED 8223 -> 8224 (+1), TIERCOMMIT 79 -> 80 (+1) — ADR 0046 R0c: +gate logos_09_archive_corrupt.
#                ALL 12784 -> 12789 (+5), NOIMPORTED 8224 -> 8229 (+5), TIERCOMMIT 80 -> 80 (+0) — ADR 0043 R1: +pass a43_owning_dyn_meets_box_impls; +fail a43_box_dyn_not_clone_fail, a43_ref_dyn_send_not_send_fail, a43_paren_dyn_keeps_sync_fail, a43_dyn_send_bits_distinct_fail.
#                ALL 12789 -> 12790 (+1), NOIMPORTED 8229 -> 8230 (+1), TIERCOMMIT 80 -> 80 (+0) — ADR 0042 E6: +pass memoria_check_report (merge of deem fae9ab822).
#                ALL 12790 -> 12794 (+4), NOIMPORTED 8230 -> 8234 (+4), TIERCOMMIT 80 -> 81 (+1) — ADR 0043 R2: +pass a43_box_impl_methods, a43_box_impl_shadows_vtable; +fail a43_sized_box_impl_not_dyn_fail; squeue box_dyn_unsize_to_impl_trait_refused opened (+1 squeue row).
#                ALL 12794 -> 12796 (+2), NOIMPORTED 8234 -> 8236 (+2), TIERCOMMIT 81 -> 80 (-1) — ADR 0043 R3: +pass a43_box_dyn_iterator, box_dyn_iterator_adapter_admit; +fail a43_rc_dyn_iterator_fail; squeue box_dyn_iterator_adapter_refused closed (-1 row).
#                ALL 12796 -> 12799 (+3), NOIMPORTED 8236 -> 8239 (+3), TIERCOMMIT 80 -> 79 (-1) — ADR 0043 R4: +pass a43_borrowed_dyn_bounds; +fail borrowed_dyn_meets_its_trait_fail, a43_ref_dyn_bound_byref_fail, a43_mut_dyn_bound_fail; squeue borrowed_dyn_meets_its_trait_admits closed (-1 row).
#                ALL 12799 -> 12800 (+1), NOIMPORTED 8239 -> 8240 (+1), TIERCOMMIT 79 -> 79 (+0) — ADR 0042 E7: +pass memoria_disordered_keys (merge of deem 2b049d069).
#                ALL 12800 -> 12804 (+4), NOIMPORTED 8240 -> 8244 (+4), TIERCOMMIT 79 -> 79 (+0) — ADR 0043 R5: +pass a43_untyped_closure_forwarding, a43_ref_ref_dyn; +fail a43_box_dyn_names_owner_fail, a43_sync_unsize_names_auto_fail.
#                ALL 12804 -> 12808 (+4), NOIMPORTED 8244 -> 8248 (+4), TIERCOMMIT 79 -> 79 (+0) — lint levels for unused_must_use (A19): +pass must_use_lint_levels, must_use_module_allow; +fail must_use_deny_inside_allow, must_use_warn_level.
#                ALL 12808 -> 12812 (+4), NOIMPORTED 8248 -> 8252 (+4), TIERCOMMIT 79 -> 79 (+0) — #[must_use] on a trait (A19): +pass must_use_trait_values_used; +fail must_use_trait_impl_dropped, must_use_trait_box_dyn_dropped, must_use_trait_dyn_array_in_tuple_dropped.
#                ALL 12812 -> 12816 (+4), NOIMPORTED 8252 -> 8256 (+4), TIERCOMMIT 79 -> 79 (+0) — `()` a value type: fail/unit_param_type RENAMED to pass/ (rustc accepts a unit parameter); +pass unit_value_containers, unit_value_patterns, unit_value_effects; +fail unit_variant_pattern_binds_nothing_fail.
#                ALL 12816 -> 12818 (+2), NOIMPORTED 8256 -> 8258 (+2), TIERCOMMIT 79 -> 79 (+0) — `()` implements Rust's derivable traits: +pass unit_value_traits; +fail unit_value_missing_trait_fail.
#                ALL 12818 -> 12819 (+1), NOIMPORTED 8258 -> 8259 (+1), TIERCOMMIT 79 -> 79 (+0) — Canon set (a map to `()`, no value storage): +pass memoria_set.
#                ALL 12819 -> 12822 (+3), NOIMPORTED 8259 -> 8262 (+3), TIERCOMMIT 79 -> 79 (+0) — merge main's unit work onto deem's Canon set (pins summed): +fail unit_display_fail, unit_nested_display_fail; +pass unit_option_result_methods (see the three lines below, written against 12818).
#                ALL 12818 -> 12819 (+1), NOIMPORTED 8258 -> 8259 (+1), TIERCOMMIT 79 -> 79 (+0) — `()` has no Display, as Rust: +fail unit_display_fail.
#                ALL 12819 -> 12820 (+1), NOIMPORTED 8259 -> 8260 (+1), TIERCOMMIT 79 -> 79 (+0) — diagnostics print the unit type `()`: +fail unit_nested_display_fail.
#                ALL 12820 -> 12821 (+1), NOIMPORTED 8260 -> 8261 (+1), TIERCOMMIT 79 -> 79 (+0) — generic enums' eager method instances at a `()` argument: +pass unit_option_result_methods.
#                ALL 12822 -> 12823 (+1), NOIMPORTED 8262 -> 8263 (+1), TIERCOMMIT 79 -> 80 (+1) — ADR 0046 R4, a -L directory is a search path: +gate logos_09_lib_search (tier_commit).
#                ALL 12823 -> 12825 (+2), NOIMPORTED 8263 -> 8265 (+2), TIERCOMMIT 80 -> 82 (+2) — tests/dyn_exhaustive found two non-dyn defects: +squeue paren_deref_assign_skips_old_drop_run, qualified_call_static_arg_refused (tier_commit).
#                ALL 12825 -> 12828 (+3), NOIMPORTED 8265 -> 8268 (+3), TIERCOMMIT 82 -> 82 (+0) — ADR 0047, the trait-object generator as a gate: +logos_27_dyn_exhaustive_{smoke,full,refuse} (tier_full).
#                ALL 12828 -> 12829 (+1), NOIMPORTED 8268 -> 8269 (+1), TIERCOMMIT 82 -> 82 (+0) — ADR 0048 R1, the measure algebra (logos.mem.algebra.measure): +pass mem_algebra_laws.
#                ALL 12846 -> 12847 (+1), NOIMPORTED 8286 -> 8287 (+1), TIERCOMMIT 82 -> 82 (+0) — merge deem ADR 0048 R1 (+1) onto main at 12846/8286: pins summed.
#                ALL 12847 -> 12851 (+4), NOIMPORTED 8287 -> 8291 (+4), TIERCOMMIT 82 -> 83 (+1) — merge main (logos_09_tier_order gate, qualified_self pass + 2 fail) onto the ADR 0048 R1 merge: pins summed.
#                ALL 12847 -> 12848 (+1), NOIMPORTED 8287 -> 8288 (+1), TIERCOMMIT 82 -> 82 (+0) — merge main at 12847/8287 (deem ADR 0048 R1) with ADR 0047 R5 (+pass a47_box_dyn_temporary_receiver_drops): pins summed.
#                ALL 12848 -> 12850 (+2), NOIMPORTED 8288 -> 8290 (+2), TIERCOMMIT 82 -> 82 (+0) — merge deem ADR 0048 R2 (+pass canon_mir_families, +fail container_select_on_max_fail; deem 12829 -> 12831) onto main at 12848/8288: pins summed.
#                ALL 12850 -> 12854 (+4), NOIMPORTED 8290 -> 8294 (+4), TIERCOMMIT 82 -> 83 (+1) — merge deem ADR 0048 R2 main (5a19f1c7b) with the name-canon/qualified-self line: recomputed from base e18caed9a, ours +4/+4/+1, theirs +3/+3/+0.
#                ALL 12854 -> 12858 (+4), NOIMPORTED 8294 -> 8298 (+4), TIERCOMMIT 83 -> 84 (+1) — merge origin/main 70d6b999c (at 12854/8294/83) with ADR 0047 R6a (from base c64c19e0a at 12848/8288/82: +pass a47_dyn_fn_callee_resolver, +2 fail a47_*fnonce_called_through_ref_fail, +squeue mut_box_dyn_forwarding_impl_receiver_refused): pins summed.
#                ALL 12858 -> 12860 (+2), NOIMPORTED 8298 -> 8300 (+2), TIERCOMMIT 84 -> 84 (+0) — ADR 0047 R6b: +pass a47_ref_dyn_fn_handle, +fail a47_ref_mut_dyn_fn_meets_fn_fail.
#                ALL 12860 -> 12861 (+1), NOIMPORTED 8300 -> 8301 (+1), TIERCOMMIT 84 -> 84 (+0) — ADR 0047 R6c: +pass a47_dyn_fn_unsize_generic_and_literals.
#                ALL 12861 -> 12863 (+2), NOIMPORTED 8301 -> 8303 (+2), TIERCOMMIT 84 -> 84 (+0) — merge deem ADR 0048 R3a+R3b (9399a418b: +pass canon_lir_layouts, +fail container_vector_vle_elem_fail; deem 12854 -> 12856) onto main R6c at 12861/8301/84: recomputed from base 70d6b999c at 12854/8294/83, main +7/+7/+1, deem +2/+2/+0.
#                ALL 12861 -> 12875 (+14), NOIMPORTED 8301 -> 8315 (+14), TIERCOMMIT 84 -> 89 (+5) — ADR 0047 R7: +5 pass a47_r7_*, +4 fail a47_r7_*, +lint logos_00_dyn_handle_lint, +4 squeue rows.
#                merge origin/main b6ebcca36 (deem R3a+R3b, +2/+2/+0) with ADR 0047 R7 (+14/+14/+5) over base 50f9a15f1 (12861/8301/84): summed.
#                ALL 12877 -> 12880 (+3), NOIMPORTED 8317 -> 8320 (+3), TIERCOMMIT 89 -> 89 (+0) — ADR 0047 R8: +pass a47_r8_implied_outlives, +2 fail a47_r8_*.
#                ALL 12880 -> 12882 (+2), NOIMPORTED 8320 -> 8322 (+2), TIERCOMMIT 89 -> 90 (+1) — ADR 0047 R9 (R09): +pass a47_r9_object_binding_projection, +squeue dyn_binding_of_supertrait_item_refused.
#                ALL 12882 -> 12883 (+1), NOIMPORTED 8322 -> 8323 (+1), TIERCOMMIT 90 -> 90 (+0) — ADR 0047 R9 (R13): +pass a47_r9_ref_mut_dyn_fn_lifetime.
#                ALL 12883 -> 12884 (+1), NOIMPORTED 8323 -> 8324 (+1), TIERCOMMIT 90 -> 90 (+0) — ADR 0047 R9 (R14): +pass a47_r9_index_mut_dyn_element.
#                ALL 12884 -> 12887 (+3), NOIMPORTED 8324 -> 8327 (+3), TIERCOMMIT 90 -> 91 (+1) — ADR 0047 R9 (A07): +pass a47_r9_fnonce_closure_returns_captured_mut, +fail a47_r9_closure_escapes_captured_mut_ref_fail, +squeue unique_borrow_capture_needs_mut_binding.
#                ALL 12887 -> 12888 (+1), NOIMPORTED 8327 -> 8328 (+1), TIERCOMMIT 91 -> 91 (+0) — merge deem ADR 0048 R3 complete (5cde0f252: +pass canon_lir_runtime_schema; deem 12863 -> 12864) onto main R9 at 12887/8327/91: recomputed from base b6ebcca36 at 12863/8303/84, main +24/+24/+7, deem +1/+1/+0.
#                ALL 12888 -> 12889 (+1), NOIMPORTED 8328 -> 8329 (+1), TIERCOMMIT 91 -> 91 (+0) — merge origin/main 4151b0dac (deem R3, +1/+1/+0) with ADR 0047 R10 (+pass a47_r10_smart_pointer_fmt, +1/+1/+0) over base 4896bba17 (12887/8327/91): summed.
#                ALL 12889 -> 12891 (+2), NOIMPORTED 8329 -> 8331 (+2), TIERCOMMIT 91 -> 91 (+0) — squeue paren_deref_assign_skips_old_drop_run closed: +pass paren_deref_assign_skips_old_drop_run, place_assign_drops_old_every_spelling (squeue rows: -1 closed, +1 raw_ptr_assign_skips_old_drop_run).
#                ALL 12889 -> 12890 (+1), NOIMPORTED 8329 -> 8330 (+1), TIERCOMMIT 91 -> 91 (+0) — merge origin/main 483fd0815 (ADR 0047 done) into deem ADR 0048 R4a (b53eb2ebe: +pass canon_hir_rules): recomputed from base 5cde0f252 at 12864/8304/84, main +25/+25/+7, deem +1/+1/+0.
#                ALL 12890 -> 12892 (+2), NOIMPORTED 8330 -> 8332 (+2), TIERCOMMIT 91 -> 91 (+0) — merge origin/main 03c368b74 (deem R4a, 12890/8330/91) with squeue paren_deref close (+pass paren_deref_assign_skips_old_drop_run, place_assign_drops_old_every_spelling, +2/+2/+0) over base 483fd0815 (12889/8329/91): summed.
#                ALL 12889 -> 12890 (+1), NOIMPORTED 8329 -> 8330 (+1), TIERCOMMIT 91 -> 89 (-2) — ADR 0047 D11 squeue: +pass a47_d11_smart_pointer_of_ref_dyn, box_new_of_ref_dyn_admit, rc_arc_of_ref_dyn_admit; -squeue box_new_of_ref_dyn_collapses, rc_arc_of_ref_dyn_refused.
#                ALL 12890 -> 12892 (+2), NOIMPORTED 8330 -> 8332 (+2), TIERCOMMIT 89 -> 89 (+0) — ADR 0047 D9 squeue: +pass a47_d9_forwarding_impl_on_ref_receiver, mut_box_dyn_forwarding_impl_receiver_admit; squeue mut_box_dyn_forwarding_impl_receiver_refused closed, generic_mut_ref_forwarding_impl_skipped_run added.
#                ALL 12892 -> 12896 (+4), NOIMPORTED 8332 -> 8336 (+4), TIERCOMMIT 89 -> 88 (-1) — ADR 0047 D6 squeue: +pass a47_dyn_supertrait_binding, dyn_binding_of_supertrait_item_admit, +3 fail a47_dyn_*_fail; -squeue dyn_binding_of_supertrait_item_refused.
#                ALL 12896 -> 12899 (+3), NOIMPORTED 8336 -> 8339 (+3), TIERCOMMIT 88 -> 87 (-1) — squeue box_dyn_unsize_to_impl_trait_refused closed: +pass a47_handle_as_implementor, box_dyn_unsize_to_impl_trait_admit, a47_dyn_tail_place_borrow, +fail a47_ref_ref_dyn_not_upcast_fail; -1 squeue row.
#                ALL 12899 -> 12900 (+1), NOIMPORTED 8339 -> 8340 (+1), TIERCOMMIT 87 -> 87 (+0) — merge origin/main fb2876c41 (deem R4a +pass canon_hir_rules, +1/+1/+0) into sq-dyn (+10/+10/-4) over base 483fd0815 (12889/8329/91): summed.
#                ALL 12900 -> 12902 (+2), NOIMPORTED 8340 -> 8342 (+2), TIERCOMMIT 87 -> 87 (+0) — merge origin/main f0bea689e (12892/8332/91: deem R4a + squeue paren_deref close) into sq-dyn (+10/+10/-4) over base 483fd0815 (12889/8329/91): main +3/+3/+0, summed.
#                ALL 12892 -> 12893 (+1), NOIMPORTED 8332 -> 8333 (+1), TIERCOMMIT 91 -> 90 (-1) — squeue generic_method_fn_item_arg_undeclared closed: +pass generic_method_fn_item_arg_undeclared, generic_method_fn_item_instances (+2), its squeue program (tier_commit) -1.
#                ALL 12902 -> 12903 (+1), NOIMPORTED 8342 -> 8343 (+1), TIERCOMMIT 87 -> 86 (-1) — merge origin/main 0573155ca (12902/8342/87: deem R4b + sq-dyn) with squeue generic_method_fn_item_arg_undeclared close (+1/+1/-1) over base f0bea689e (12892/8332/91): summed.
#                ALL 12902 -> 12905 (+3), NOIMPORTED 8342 -> 8345 (+3), TIERCOMMIT 87 -> 88 (+1) — squeue generic_mut_ref_forwarding_impl_skipped_run closed: +pass generic_mut_ref_forwarding_impl_skipped_run, generic_ref_receiver_probe_order; squeue rows mut_ref_of_mut_ref_forwarding_impl_skipped_run, projection_forwarding_impl_other_trait_skipped_run added (net +1 row).
#                ALL 12905 -> 12906 (+1), NOIMPORTED 8345 -> 8346 (+1), TIERCOMMIT 88 -> 87 (-1) — merge origin/main 8c9d55066 (12905/8345/88: squeue generic_mut_ref close) with squeue generic_method_fn_item_arg_undeclared close (+1/+1/-1) over base 0573155ca (12902/8342/87): summed.
#                ALL 12902 -> 12903 (+1), NOIMPORTED 8342 -> 8343 (+1), TIERCOMMIT 87 -> 87 (+0) — deem ADR 0048 R5a: +pass writ_order_laws.
#                ALL 12905 -> 12906 (+1), NOIMPORTED 8345 -> 8346 (+1), TIERCOMMIT 88 -> 88 (+0) — merge origin/main 8c9d55066 (12905/8345/88) into deem R5a (+1/+1/+0) over base 0573155ca (12902/8342/87): summed.
#                ALL 12906 -> 12907 (+1), NOIMPORTED 8346 -> 8347 (+1), TIERCOMMIT 88 -> 88 (+0) — deem ADR 0048 R5a arrays: +pass writ_order_map_in_array_panics.
#                ALL 12906 -> 12907 (+1), NOIMPORTED 8346 -> 8347 (+1), TIERCOMMIT 88 -> 87 (-1) — merge origin/main 2cb2db1e8 (12906/8346/88: deem R5a) with sq-gen (+1/+1/-1) over base 8c9d55066 (12905/8345/88): summed.
#                ALL 12905 -> 12906 (+1), NOIMPORTED 8345 -> 8346 (+1), TIERCOMMIT 88 -> 87 (-1) — squeue mut_ref_of_mut_ref_forwarding_impl_skipped_run closed: +pass mut_ref_of_mut_ref_forwarding_impl_skipped_run, probe_order_nested_reference_receivers; its squeue row removed.
#                ALL 12906 -> 12907 (+1), NOIMPORTED 8346 -> 8347 (+1), TIERCOMMIT 88 -> 87 (-1) — merge origin/main 2cb2db1e8 (12906/8346/88: deem R5a +1/+1/+0) into sq-probe (mut_ref_of_mut_ref close +1/+1/-1) over base 8c9d55066 (12905/8345/88): summed.
#                ALL 12907 -> 12908 (+1), NOIMPORTED 8347 -> 8348 (+1), TIERCOMMIT 87 -> 86 (-1) — merge origin/main 3bdd3183d (12907/8347/87: sq-probe +1/+1/-1) with sq-gen (+1/+1/-1) over base 2cb2db1e8 (12906/8346/88): summed.
#                ALL 12908 -> 12909 (+1), NOIMPORTED 8348 -> 8349 (+1), TIERCOMMIT 86 -> 86 (+0) — merge origin/main 83d298bd2 (12908/8348/86) into deem R5a arrays (+1/+1/+0) over base 2cb2db1e8 (12906/8346/88): summed.
#                ALL 12909 -> 12910 (+1), NOIMPORTED 8349 -> 8350 (+1), TIERCOMMIT 86 -> 86 (+0) — deem ADR 0048 R5b/R5c: +pass memoria_dview_map_writ_order.
#                ALL 12908 -> 12909 (+1), NOIMPORTED 8348 -> 8349 (+1), TIERCOMMIT 86 -> 85 (-1) — squeue projection_forwarding_impl_other_trait_skipped_run closed: +pass projection_forwarding_impl_other_trait_skipped_run, projection_forwarding_impl_probe; its squeue row removed. (on top of main 83d298bd2 = sq-gen 12908/8348/86 over base 3bdd3183d 12907/8347/87: summed)
#                ALL 12909 -> 12910 (+1), NOIMPORTED 8349 -> 8350 (+1), TIERCOMMIT 86 -> 85 (-1) — merge origin/main c8a5eb8fb (12909/8349/86: deem R5a arrays +1/+1/+0) into sq-probe (+1/+1/-1) over base 83d298bd2 (12908/8348/86): summed.
#                ALL 12910 -> 12911 (+1), NOIMPORTED 8350 -> 8351 (+1), TIERCOMMIT 85 -> 85 (+0) — `&&mut v` expression split: +pass amp_amp_mut_expr.
#                ALL 12911 -> 12912 (+1), NOIMPORTED 8351 -> 8352 (+1), TIERCOMMIT 85 -> 85 (+0) — merge origin/main e6adc5fc6 (12911/8351/85) into deem R5b/R5c (+1/+1/+0) over base c8a5eb8fb (12909/8349/86): summed.
#                ALL 12911 -> 12915 (+4), NOIMPORTED 8351 -> 8355 (+4), TIERCOMMIT 85 -> 86 (+1) — logos_28_probe_exhaustive_{smoke,full,refuse} (tier_full, +3/+3/+0) + squeue generic_by_value_self_moves_out_of_borrow_admits (+1/+1/+1).
#                ALL 12915 -> 12916 (+1), NOIMPORTED 8355 -> 8356 (+1), TIERCOMMIT 86 -> 86 (+0) — merge origin/main 795ad7505 (12915/8355/86) into deem (12912/8352/85: R5b/R5c +1/+1/+0 over main e6adc5fc6 12911/8351/85): summed.
#                ALL 12916 -> 12918 (+2), NOIMPORTED 8356 -> 8358 (+2), TIERCOMMIT 86 -> 86 (+0) — deem ADR 0048 OQ16: +fail canon_float_key_fail, canon_float_tuple_key_fail.
#                ALL 12916 -> 12917 (+1), NOIMPORTED 8356 -> 8357 (+1), TIERCOMMIT 86 -> 87 (+1) — +squeue unsized_tuple_elem_admitted_layout_abort (open row, tier commit).
#                ALL 12917 -> 12919 (+2), NOIMPORTED 8357 -> 8359 (+2), TIERCOMMIT 87 -> 87 (+0) — merge origin/main a2455d74f (12917/8357/87) into deem OQ16 (+2/+2/+0) over base 5e0de4eaf (12916/8356/86): summed.
#                ALL 12915 -> 12915 (+0), NOIMPORTED 8355 -> 8355 (+0), TIERCOMMIT 86 -> 85 (-1) — squeue generic_by_value_self_moves_out_of_borrow_admits closed: +fail generic_by_value_self_out_of_borrow_fail, -1 squeue program (tier_commit). Door corpus unchanged (5212/4908: it counts pass fixtures).
#                ALL 12916 -> 12916 (+0), NOIMPORTED 8356 -> 8356 (+0), TIERCOMMIT 86 -> 85 (-1) — merge origin/main 5e0de4eaf (12916/8356/86: deem R5b+R5c +1/+1/+0) into sq-probe (+0/+0/-1) over base 795ad7505 (12915/8355/86): summed.
#                ALL 12917 -> 12917 (+0), NOIMPORTED 8357 -> 8357 (+0), TIERCOMMIT 87 -> 86 (-1) — merge origin/main a2455d74f (12917/8357/87: +squeue unsized_tuple_elem +1/+1/+1) into sq-probe (+0/+0/-1) over base 5e0de4eaf (12916/8356/86): summed.
#                ALL 12919 -> 12919 (+0), NOIMPORTED 8359 -> 8359 (+0), TIERCOMMIT 87 -> 86 (-1) — merge origin/main 948d99fc8 (12919/8359/87: deem OQ16 +2/+2/+0) into sq-probe (+0/+0/-1) over base a2455d74f (12917/8357/87): summed.
#                ALL 12919 -> 12920 (+1), NOIMPORTED 8359 -> 8360 (+1), TIERCOMMIT 87 -> 87 (+0) — deem ADR 0048 R5d: +pass writ_sum_laws.
#                ALL 12919 -> 12920 (+1), NOIMPORTED 8359 -> 8360 (+1), TIERCOMMIT 87 -> 86 (-1) — merge origin/main 9d406bae8 (12919/8359/86: P01 squeue close +0/+0/-1) into deem R5d (+1/+1/+0) over base 948d99fc8 (12919/8359/87): summed.
#                ALL 12919 -> 12920 (+1), NOIMPORTED 8359 -> 8360 (+1), TIERCOMMIT 86 -> 86 (+0) — logos_28 P02 closed: +pass probe_mut_ref_place_receiver_reborrow.
#                ALL 12920 -> 12921 (+1), NOIMPORTED 8360 -> 8361 (+1), TIERCOMMIT 86 -> 86 (+0) — merge origin/main 791e53f15 (12920/8360/86: deem R5d +1/+1/+0) into sq-probe (+1/+1/+0) over base 9d406bae8 (12919/8359/86): summed.
#                ALL 12920 -> 12922 (+2), NOIMPORTED 8360 -> 8362 (+2), TIERCOMMIT 86 -> 86 (+0) — deem ADR 0048 R5e: +pass memoria_row_read_in_place, +fail row_read_across_write_fail.
#                ALL 12920 -> 12923 (+3), NOIMPORTED 8360 -> 8363 (+3), TIERCOMMIT 86 -> 86 (+0) — merge origin/main 8aebd99c9 (12921/8361/86: logos_28 P02 +1/+1/+0) into deem R5e (+2/+2/+0) over base 791e53f15 (12920/8360/86): summed.
#                ALL 12919 -> 12920 (+1), NOIMPORTED 8359 -> 8360 (+1), TIERCOMMIT 87 -> 87 (+0) — +pass/gat_projection_field_store_drops_old (nonglob): mono passes a GAT projection's own arguments to the impl's item.
#                ALL 12920 -> 12921 (+1), NOIMPORTED 8360 -> 8361 (+1), TIERCOMMIT 87 -> 86 (-1) — squeue qualified_call_static_arg_refused closed: +pass qualified_call_static_arg_refused, qualified_call_static_arg_every_form (nonglob); squeue -1.
#                ALL 12921 -> 12922 (+1), NOIMPORTED 8361 -> 8362 (+1), TIERCOMMIT 86 -> 85 (-1) — squeue raw_ptr_assign_skips_old_drop_run closed (raw-store flip): +pass raw_ptr_assign_skips_old_drop_run, raw_store_drops_old_every_spelling (nonglob); placedrop_rawptr_deref_field_no_drop_old renamed _drops_old; squeue -1.
#                ALL 12922 -> 12922 (+0), NOIMPORTED 8362 -> 8362 (+0), TIERCOMMIT 85 -> 84 (-1) — merge origin/main 9d406bae8 (12919/8359/86: squeue generic_by_value_self closed +0/+0/-1 over 948d99fc8 12919/8359/87) into sq-gen (12922/8362/85: +3/+3/-2): summed.
#                ALL 12922 -> 12923 (+1), NOIMPORTED 8362 -> 8363 (+1), TIERCOMMIT 84 -> 84 (+0) — +pass/unit_zst_pointer_stride (nonglob): () is zero-sized in a pointer place.
#                ALL 12923 -> 12924 (+1), NOIMPORTED 8363 -> 8364 (+1), TIERCOMMIT 84 -> 84 (+0) — merge origin/main 791e53f15 (12920/8360/86: deem R5d +1/+1/+0 over 9d406bae8 12919/8359/86) into sq-gen (12923/8363/84: +4/+4/-2): summed.
#                ALL 12924 -> 12925 (+1), NOIMPORTED 8364 -> 8365 (+1), TIERCOMMIT 84 -> 84 (+0) — merge origin/main 8aebd99c9 (12921/8361/86: logos_28 P02 +1/+1/+0 over 791e53f15 12920/8360/86) into sq-gen (12924/8364/84: +4/+4/-2): summed.
#                ALL 12925 -> 12927 (+2), NOIMPORTED 8365 -> 8367 (+2), TIERCOMMIT 84 -> 84 (+0) — merge origin/main e60d0cb54 (12923/8363/86: deem R5e +2/+2/+0 over 8aebd99c9 12921/8361/86) into sq-gen (12925/8365/84: +4/+4/-2): summed.
#                ALL 12927 -> 12929 (+2), NOIMPORTED 8367 -> 8369 (+2), TIERCOMMIT 84 -> 83 (-1) — squeue empty_array_elem_from_later_use_refused closed: +pass empty_array_elem_from_later_use_refused, empty_array_elem_inferred_every_use (nonglob), +fail empty_array_elem_unsolved_fail; squeue -1.
#                ALL 12929 -> 12931 (+2), NOIMPORTED 8369 -> 8371 (+2), TIERCOMMIT 83 -> 82 (-1) — squeue unique_borrow_capture_needs_mut_binding closed: +pass unique_borrow_capture_needs_mut_binding, unique_borrow_capture_every_use (nonglob), +fail unique_borrow_capture_exclusive_fail; squeue -1.
#                ALL 12931 -> 12934 (+3), NOIMPORTED 8371 -> 8374 (+3), TIERCOMMIT 82 -> 81 (-1) — squeue unsized_tuple_elem_admitted_layout_abort closed: +fail unsized_tuple_elem_admitted_layout_abort, unsized_tuple_tail_sized_type_arg_fail, unsized_array_elem_fail, +pass unsized_tuple_tail_behind_pointer (nonglob); squeue -1.
#                ALL 12934 -> 12936 (+2), NOIMPORTED 8374 -> 8376 (+2), TIERCOMMIT 81 -> 81 (+0) — mlir_gen_bug res-and-or-comb-or closed: +pass method_generic_param_from_expected_every_form (nonglob), +fail method_generic_param_unsolved_fail.
#                ALL 12945 -> 12947 (+2), NOIMPORTED 8385 -> 8387 (+2), TIERCOMMIT 81 -> 81 (+0) — deem ADR 0048 R6.2(c): +pass memoria_ctr_sequence_family, +fail typeof_container_node_kind_fail.
#                ALL 12944 -> 12945 (+1), NOIMPORTED 8384 -> 8385 (+1), TIERCOMMIT 81 -> 81 (+0) — fail/mono_trap_stub_final_round_fail's program compiles since c16bc0f9d: it is pass/mono_trap_stub_turbofish_slot_admitted (nonglob), and the fail fixture has a new witness.
#                ALL 12945 -> 12948 (+3), NOIMPORTED 8385 -> 8388 (+3), TIERCOMMIT 81 -> 81 (+0) — a method turbofish names its own parameters: +pass method_turbofish_names_own_param_every_receiver (nonglob), +fail method_turbofish_arity_primitive_fail, +fail method_turbofish_arity_struct_fail.
#                ALL 12948 -> 12951 (+3), NOIMPORTED 8388 -> 8391 (+3), TIERCOMMIT 81 -> 81 (+0) — merge origin/main 035e33079 (12948/8388/81: +4/+4/+0) into deem R6.2 (12947/8387/81: +3/+3/+0) over base d93a71cd5 (12944/8384/81): summed.
#                ALL 12951 -> 12952 (+1), NOIMPORTED 8391 -> 8392 (+1), TIERCOMMIT 81 -> 81 (+0) — deem ADR 0048 R6.3: +pass memoria_ctr_sequence_ops.
#                ALL 12951 -> 12952 (+1), NOIMPORTED 8391 -> 8392 (+1), TIERCOMMIT 81 -> 82 (+1) — +gate logos_09_emit_mlir_determinism (tier_commit): --emit-mlir is byte-identical across runs (dlti.dl_spec entry order).
#                ALL 12952 -> 12953 (+1), NOIMPORTED 8392 -> 8393 (+1), TIERCOMMIT 82 -> 82 (+0) — merge origin/main f1bffdbe3 (12952/8392/82: +1/+1/+1) into deem R6.3 (12952/8392/81: +1/+1/+0) over base cce065d3c (12951/8391/81): summed.
#                ALL 12953 -> 12957 (+4), NOIMPORTED 8393 -> 8397 (+4), TIERCOMMIT 82 -> 82 (+0) — A19 unknown_lints: +pass lint_unknown_lints_controls; +fail lint_unknown_lint_warns, lint_unknown_lint_deny_warnings, lint_unknown_tool_fail.
#                ALL 12957 -> 12960 (+3), NOIMPORTED 8397 -> 8400 (+3), TIERCOMMIT 82 -> 82 (+0) — A19 Box<impl Tr>: +pass must_use_trait_box_impl_used; +fail must_use_trait_box_impl_dropped, must_use_trait_box_impl_nested_dropped.
#                ALL 12960 -> 12961 (+1), NOIMPORTED 8400 -> 8401 (+1), TIERCOMMIT 82 -> 82 (+0) — A19 lint_level_ inner-attribute read: +pass lint_attr_in_enum.
#                ALL 12961 -> 12965 (+4), NOIMPORTED 8401 -> 8405 (+4), TIERCOMMIT 82 -> 82 (+0) — A19 E0453: +pass lint_forbid_controls; +fail lint_forbid_overruled_fail, lint_forbid_group_member_fail, lint_forbid_group_yields_fail.
#                ALL 12965 -> 12966 (+1), NOIMPORTED 8405 -> 8406 (+1), TIERCOMMIT 82 -> 83 (+1) — +squeue row stdlib_module_file_as_root_ices (logos_00_squeue_ per-row test, tier_commit).
#                ALL 12966 -> 12969 (+3), NOIMPORTED 8406 -> 8409 (+3), TIERCOMMIT 83 -> 83 (+0) — A19 unfulfilled_lint_expectations: +pass lint_expect_fulfilled; +fail lint_expect_unfulfilled_fail, lint_expect_inner_decides_fail.
#                ALL 12969 -> 12974 (+5), NOIMPORTED 8409 -> 8414 (+5), TIERCOMMIT 83 -> 82 (-1) — squeue stdlib_module_file_as_root_ices closed: +fail stdlib_module_file_as_root_ices (moved from the squeue shelf), stdlib_root_char_e0519_fail, stdlib_root_str_sibling_e0519_fail, stdlib_root_mem_arc_e0519_fail, root_pkg_names_stdlib_package_e0519_fail; +pass root_pkg_names_unloaded_stdlib_package; -1 squeue per-row test (tier_commit).
#                ALL 12978 -> 12982 (+4), NOIMPORTED 8418 -> 8422 (+4), TIERCOMMIT 86 -> 86 (+0) — metaprog entry-file methods: +pass metajit_entry_trait_method, metajit_entry_inherent_method, metajit_entry_dyn, metajit_entry_method_shapes.
#                ALL 12982 -> 12983 (+1), NOIMPORTED 8422 -> 8423 (+1), TIERCOMMIT 86 -> 87 (+1) — +gate logos_09_bc_liveness_scaling (tier_commit).
#                ALL 12978 -> 12982 (+4), NOIMPORTED 8418 -> 8422 (+4), TIERCOMMIT 86 -> 86 (+0) — deem ADR 0048 R6b.1: +pass canon_tree_rules; +fail tree_entry_fail, tree_alphabet_fail, container_missing_entry_fail.
#                ALL 12982 -> 12983 (+1), NOIMPORTED 8422 -> 8423 (+1), TIERCOMMIT 86 -> 86 (+0) — deem ADR 0048 R6b.2: +pass memoria_louds_differential.
#                ALL 12983 -> 12984 (+1), NOIMPORTED 8423 -> 8424 (+1), TIERCOMMIT 86 -> 86 (+0) — deem ADR 0048 R6b.3: +pass memoria_ctr_tree_family.
#                merge: origin/main 739b755e4 (ALL +5, NOIMPORTED +5, TIERCOMMIT +1 over base d21bb0f19 12978/8418/86) into deem R6b (+6, +6, +0): summed to 12989/8429/87.
#                ALL 12989 -> 12992 (+3), NOIMPORTED 8429 -> 8432 (+3), TIERCOMMIT 87 -> 87 (+0) — deem ADR 0048 R7.1: +pass canon_tuple_key_rules, memoria_rowkey_scalars; +fail canon_key_order_fail.
#                ALL 12992 -> 12994 (+2), NOIMPORTED 8432 -> 8434 (+2), TIERCOMMIT 87 -> 88 (+1) — deem ADR 0048 R7.2: +pass memoria_set_tuple_key; +squeue ctr_handle_last_resolves_iterator (tier_commit).
#                ALL 12994 -> 12995 (+1), NOIMPORTED 8434 -> 8435 (+1), TIERCOMMIT 88 -> 88 (+0) — deem ADR 0048 R7.2 source/DML: +pass memoria_deem_tuple_key.
#                ALL 12990 -> 12991 (+1), NOIMPORTED 8430 -> 8431 (+1), TIERCOMMIT 88 -> 89 (+1) — ADR 0049 R3 P5: +gate logos_09_jit_population.
#                ALL 12991 -> 12992 (+1), NOIMPORTED 8431 -> 8432 (+1), TIERCOMMIT 89 -> 90 (+1) — ADR 0049 R3 P1: +gate logos_09_symbol_index.
#                ALL 12992 -> 12993 (+1), NOIMPORTED 8432 -> 8433 (+1), TIERCOMMIT 90 -> 91 (+1) — ADR 0049 R3 P2: +gate logos_09_metadata_digest.
#                ALL 12993 -> 12995 (+2), NOIMPORTED 8433 -> 8435 (+2), TIERCOMMIT 91 -> 92 (+1) — ADR 0049 R3 P3/P4/P6: +gates logos_09_pipeline (tier_full), logos_09_pipeline_signals.
#                ALL 12995 -> 12996 (+1), NOIMPORTED 8435 -> 8436 (+1), TIERCOMMIT 92 -> 93 (+1) — ADR 0049 R4: +gate logos_09_bc_pool.
#                ALL 12997 -> 12998 (+1), NOIMPORTED 8437 -> 8438 (+1), TIERCOMMIT 94 -> 95 (+1) — ADR 0050 R1: +gate logos_09_module_groups.
#                merge: origin/main e398b30c9 (ALL +9, NOIMPORTED +9, TIERCOMMIT +8 over base 2279c496d 12989/8429/87) into deem R7 (+6, +6, +1): summed to 13004/8444/96.
#                ALL 13004 -> 13005 (+1), NOIMPORTED 8444 -> 8445 (+1), TIERCOMMIT 96 -> 97 (+1) — ADR 0051 R2: +gate logos_09_jobserver.
#                ALL 13005 -> 13006 (+1), NOIMPORTED 8445 -> 8446 (+1), TIERCOMMIT 97 -> 98 (+1) — ADR 0050 D9: +gate logos_09_share_generics.
#                ALL 13005 -> 13008 (+3), NOIMPORTED 8445 -> 8448 (+3), TIERCOMMIT 97 -> 97 (+0) — deem ADR 0048 R8.1: +pass canon_tree_label_rules; +fail tree_measure_fail, tree_label_arity_fail; fail tree_entry_fail renamed tree_label_width_fail.
#                ALL 13008 -> 13009 (+1), NOIMPORTED 8448 -> 8449 (+1), TIERCOMMIT 97 -> 97 (+0) — deem ADR 0048 R8.2: +pass memoria_ctr_parts.
#                ALL 13009 -> 13010 (+1), NOIMPORTED 8449 -> 8450 (+1), TIERCOMMIT 97 -> 97 (+0) — deem ADR 0048 R8.3: +pass memoria_ctr_tree_labels.
#                merge: origin/main 6dcdd9ea0 (ALL +1, NOIMPORTED +1, TIERCOMMIT +1 over base 8a38e5223 13005/8445/97) into deem R8 (+5, +5, +0): summed to 13011/8451/98.
#                ALL 13011 -> 13012 (+1), NOIMPORTED 8451 -> 8452 (+1), TIERCOMMIT 98 -> 98 (+0) — node ncols in the header: +pass memoria_node_ncols.
#                ALL 13012 -> 13013 (+1), NOIMPORTED 8452 -> 8453 (+1), TIERCOMMIT 98 -> 98 (+0) — deem ADR 0048 R9.1: +pass memoria_deem_sequence.
#                ALL 13013 -> 13014 (+1), NOIMPORTED 8453 -> 8454 (+1), TIERCOMMIT 98 -> 98 (+0) — deem ADR 0048 R9.2: +gate logos_09_seq_access_path.
#                ALL 13012 -> 13013 (+1), NOIMPORTED 8452 -> 8453 (+1), TIERCOMMIT 98 -> 99 (+1) — ADR 0051 R4: +gate logos_16_lforge_pipeline.
#                merge: origin/main ed2686fe6 (ALL +1, NOIMPORTED +1, TIERCOMMIT +1 over base fb23326df 13012/8452/98) into deem R9 (+2, +2, +0): summed to 13015/8455/99.
#                ALL 13013 -> 13014 (+1), NOIMPORTED 8453 -> 8454 (+1), TIERCOMMIT 99 -> 99 (+0) — ADR 0051 R5: +gate logos_09_jobserver_stdlib (tier_full).
#                ALL 13014 -> 13015 (+1), NOIMPORTED 8454 -> 8455 (+1), TIERCOMMIT 99 -> 100 (+1) — ADR 0051 R6: +gate logos_09_lt_pool.
#                merge: origin/main 3bc511439 (13015/8455/100) into deem R9 (+2, +2, +0 over main): summed to 13017/8457/100.
#                ALL 13015 -> 13016 (+1), NOIMPORTED 8455 -> 8456 (+1), TIERCOMMIT 100 -> 101 (+1) — ADR 0051 Rn+1: +gate logos_09_codegen_units.
#                ALL 13016 -> 13028 (+12), NOIMPORTED 8456 -> 8468 (+12), TIERCOMMIT 101 -> 101 (+0) — ADR 0048 R9.3 compiler: +pass source_op_pair_eq, quote_item_rel_op_pair; +fail source_agg_{bad_col,bad_kind,bad_flag,bad_ret,dup,pair}, source_op_pair_{bad_col,not_eq}; +gate logos_09_source_agg_natspec, logos_09_gendir_quote_item_rel_op_pair.
#                merge: origin/main 4c071bd61 (13028/8468/101) into deem R9 (+2, +2, +0 over main): summed to 13030/8470/101.
#                ALL 13030 -> 13031 (+1), NOIMPORTED 8470 -> 8471 (+1), TIERCOMMIT 101 -> 101 (+0) — deem ADR 0048 R9.3: +pass memoria_deem_sequence_rank.
#                ALL 13031 -> 13033 (+2), NOIMPORTED 8471 -> 8473 (+2), TIERCOMMIT 101 -> 101 (+0) — deem ADR 0048 R9.3b: +pass memoria_seq_count_descent, +gate logos_09_seq_count_descent (tier_full).
#                ALL 13028 -> 13032 (+4), NOIMPORTED 8468 -> 8472 (+4), TIERCOMMIT 101 -> 101 (+0) — ADR 0048 R9.3b keyless agg: +fail source_agg_keyless_{dup,bad_ret,bad_kind}, source_op_keyless.
#                merge: origin/main 3b8e7252f (13032/8472/101) into deem R9 (+5, +5, +0 over main): summed to 13037/8477/101.
#                ALL 13037 -> 13038 (+1), NOIMPORTED 8477 -> 8478 (+1), TIERCOMMIT 101 -> 101 (+0) — deem ADR 0048 R9.3b.2: +pass memoria_deem_count_keyless.
#                ALL 13038 -> 13042 (+4), NOIMPORTED 8478 -> 8482 (+4), TIERCOMMIT 101 -> 100 (-1) — squeue ctr_handle_last_resolves_iterator closed: +pass ctr_handle_last_resolves_iterator, ctr_handle_inherent_last_receivers (nonglob); +fail ctr_handle_count_not_iterator_fail, ctr_handle_max_not_ord_fail, ctr_handle_refmut_count_not_iterator_fail; squeue -1.
#                ALL 13042 -> 13044 (+2), NOIMPORTED 8482 -> 8484 (+2), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R10.1: +pass memoria_deem_tree_source, +gate logos_09_tree_access_path (tier_full).
#                ALL 13044 -> 13046 (+2), NOIMPORTED 8484 -> 8486 (+2), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R10.2: +pass memoria_tree_parent_descent, +gate logos_09_tree_parent_descent (tier_full).
#                ALL 13046 -> 13047 (+1), NOIMPORTED 8486 -> 8487 (+1), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R11.0: +pass memoria_join_filtered_size.
#                ALL 13047 -> 13048 (+1), NOIMPORTED 8487 -> 8488 (+1), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R11.1: +pass memoria_zhist.
#                ALL 13046 -> 13063 (+17), NOIMPORTED 8486 -> 8503 (+17), TIERCOMMIT 100 -> 100 (+0) — ADR 0048 R11.2/R11.3 compiler: +pass container_statistics_clause, source_estimate_box; +fail source_estimate_{arity,bad_col,bad_ret,dup_col,empty,five,pair_ret,signed_ret,twice,wrong_lead}, container_statistics_{dup,dup_col,empty,five,word}_fail.
#                ALL 13063 -> 13065 (+2), NOIMPORTED 8503 -> 8505 (+2), TIERCOMMIT 100 -> 100 (+0) — merge of main 40028876e into deem: main's +17 (13046 -> 13063) and deem's R11.0/R11.1 +2 (13046 -> 13048) over base 13046.
#                ALL 13065 -> 13069 (+4), NOIMPORTED 8505 -> 8509 (+4), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R11.2: +pass memoria_vector_statistics; +fail container_statistics_{kind,col,type}_fail.
#                ALL 13069 -> 13070 (+1), NOIMPORTED 8509 -> 8510 (+1), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R11.3: +pass memoria_join_box_estimate.
#                ALL 13042 -> 13043 (+1), NOIMPORTED 8482 -> 8483 (+1), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R2: +pass a52_r2_dyn_tail_align.
#                ALL 13043 -> 13045 (+2), NOIMPORTED 8483 -> 8485 (+2), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R3 W13: +pass a52_r3_ref_dyn_to_raw, +fail a52_r3_ref_dyn_to_mut_raw_fail.
#                ALL 13045 -> 13047 (+2), NOIMPORTED 8485 -> 8487 (+2), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R3 W12: +pass a52_r3_dyn_tail_struct, +fail a52_r3_dyn_tail_struct_mut_fail.
#                ALL 13047 -> 13048 (+1), NOIMPORTED 8487 -> 8488 (+1), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R3 W3: +pass a52_r3_dyn_tail_ptr_write.
#                ALL 13048 -> 13049 (+1), NOIMPORTED 8488 -> 8489 (+1), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R3 W4: +pass a52_r3_dyn_tail_not_last_param.
#                ALL 13049 -> 13050 (+1), NOIMPORTED 8489 -> 8490 (+1), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R3 W2: +pass a52_r3_wide_ptr_eq.
#                ALL 13050 -> 13055 (+5), NOIMPORTED 8490 -> 8495 (+5), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R4: +pass a52_r4_rc_header_layout, a52_r4_atomic_unsigned_fetch_sub; +fail a52_r4_int_to_maybe_wide_fail, a52_r4_int_to_wide_fail, a52_r4_thin_to_wide_fail.
#                ALL 13076 -> 13078 (+2), NOIMPORTED 8516 -> 8518 (+2), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R3b: +pass a52_r3b_nested_dyn_tail, a52_r3b_dyn_tail_mut.
#                ALL 13078 -> 13079 (+1), NOIMPORTED 8518 -> 8519 (+1), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R5d: +fail a52_r5d_closure_type_refused.
#                ALL 13079 -> 13081 (+2), NOIMPORTED 8519 -> 8521 (+2), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R5a: +pass a52_r5a_fn_chain_call_mode; +fail a52_r5a_output_not_on_fn_fail.
#                rebase: ADR 0052 R0..R4 (+13, +13, +0 over 77f146add) onto origin/main 40028876e (13063/8503/100): summed to 13076/8516/100.
#                ALL 13076 -> 13083 (+7), NOIMPORTED 8516 -> 8523 (+7), TIERCOMMIT 100 -> 100 (+0) — merge of main b70d609dc into deem: main's +13 (13063 -> 13076) and deem's R11.2/R11.3 +7 (13063 -> 13070) over base 13063.
#                ALL 13083 -> 13085 (+2), NOIMPORTED 8523 -> 8525 (+2), TIERCOMMIT 100 -> 100 (+0) — ADR 0048 R11.3 estimate antiquote: +pass quote_item_estimate_antiquote, +gate logos_09_gendir_quote_item_estimate_antiquote.
#                ALL 13090 -> 13094 (+4), NOIMPORTED 8530 -> 8534 (+4), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R12.1: +fail container_statistics_{str_key,unbounded,tuple_key,set_val}_fail.
#                ALL 13094 -> 13096 (+2), NOIMPORTED 8534 -> 8536 (+2), TIERCOMMIT 100 -> 100 (+0) — deem ADR 0048 R12.2: +pass memoria_map_statistics, memoria_join_map_estimate.
#                ALL 13096 -> 13098 (+2), NOIMPORTED 8536 -> 8538 (+2), TIERCOMMIT 100 -> 100 (+0) — quote antiquoted method call + loud parse_as/subst failure: +pass quote_item_method_antiquote, +fail quote_item_parse_expr_trailing_fail.
#                ALL 13098 -> 13103 (+5), NOIMPORTED 8538 -> 8543 (+5), TIERCOMMIT 100 -> 99 (-1) — ADR 0052 R5b: +pass a52_r5b_dyn_fn_objects, rc_dyn_fn_from_fn_value_refused (moved from the squeue: -logos_00_squeue_rc_dyn_fn_from_fn_value_refused, the TIERCOMMIT -1), +fail a52_r5b_box_dyn_fn_send_fail, a52_r5b_arc_dyn_fn_send_sync_fail, a52_r5b_rc_dyn_trait_send_fail, a52_r5b_fnonce_bound_paren_call_twice_fail.
#                ALL 13103 -> 13106 (+3), NOIMPORTED 8543 -> 8546 (+3), TIERCOMMIT 99 -> 99 (+0) — ADR 0052 R5c: +pass a52_r5c_dyn_fn_regions, +fail a52_r5c_dyn_fn_output_variance_fail, a52_r5c_dyn_trait_arg_variance_fail.
#                ALL 13106 -> 13109 (+3), NOIMPORTED 8546 -> 8549 (+3), TIERCOMMIT 99 -> 99 (+0) — ADR 0052 R6: +pass a52_r6_fnmut_derefmut_opaque_static, +fail a52_r6_fnmut_through_rc_fail, a52_r6_opaque_captures_lifetime_fail.
#                ALL 13109 -> 13110 (+1), NOIMPORTED 8549 -> 8550 (+1), TIERCOMMIT 99 -> 100 (+1) — squeue row dyn_trait_ref_type_arg_box_refused (+logos_00_squeue_dyn_trait_ref_type_arg_box_refused, tests/soundness/open; found at ADR 0052 R5c).
#                ALL 13110 -> 13111 (+1), NOIMPORTED 8550 -> 8551 (+1), TIERCOMMIT 100 -> 100 (+0) — ADR 0052 R7: +pass a52_r7_fat_niche.
#                ALL 13111 -> 13112 (+1), NOIMPORTED 8551 -> 8552 (+1), TIERCOMMIT 100 -> 101 (+1) — squeue row dst_unsize_in_some_arg_refused (+logos_00_squeue_dst_unsize_in_some_arg_refused, tests/soundness/open; found at ADR 0052 R7).
#                ALL 13112 -> 13113 (+1), NOIMPORTED 8552 -> 8553 (+1), TIERCOMMIT 101 -> 102 (+1) — squeue row dst_ref_array_elem_write_lost (+logos_00_squeue_dst_ref_array_elem_write_lost, tests/soundness/open; found at ADR 0052 R7b).
#                ALL 13113 -> 13115 (+2), NOIMPORTED 8553 -> 8555 (+2), TIERCOMMIT 102 -> 101 (-1) — squeue dst_ref_array_elem_write_lost closed: +pass dst_ref_array_elem_write_lost (moved from the squeue: -logos_00_squeue_dst_ref_array_elem_write_lost, the TIERCOMMIT -1), fat_elem_in_aggregates, dst_ref_elem_aggregate_ops.
#                ALL 13115 -> 13116 (+1), NOIMPORTED 8555 -> 8556 (+1), TIERCOMMIT 101 -> 102 (+1) — squeue row box_dyn_field_of_lifetime_struct_refused (+logos_00_squeue_box_dyn_field_of_lifetime_struct_refused, tests/soundness/open; found by the census of squeue dst_ref_array_elem_write_lost).
#                ALL 13116 -> 13117 (+1), NOIMPORTED 8556 -> 8557 (+1), TIERCOMMIT 102 -> 103 (+1) — squeue row slice_tail_dst_unsize_refused (+logos_00_squeue_slice_tail_dst_unsize_refused, tests/soundness/open; found by the census of squeue dst_ref_array_elem_write_lost).
#                ALL 13117 -> 13119 (+2), NOIMPORTED 8557 -> 8559 (+2), TIERCOMMIT 103 -> 102 (-1) — squeue dst_unsize_in_some_arg_refused closed: +pass dst_unsize_in_some_arg_refused (moved from the squeue: -logos_00_squeue_dst_unsize_in_some_arg_refused, the TIERCOMMIT -1), dst_ref_coercion_sites, dst_ref_autoderef_field_read.
#                ALL 13119 -> 13120 (+1), NOIMPORTED 8559 -> 8560 (+1), TIERCOMMIT 102 -> 103 (+1) — squeue row closure_dst_unsize_return_region_admitted (+logos_00_squeue_closure_dst_unsize_return_region_admitted, tests/soundness/open; found by the battery of squeue dst_unsize_in_some_arg_refused).
#                ALL 13120 -> 13121 (+1), NOIMPORTED 8560 -> 8561 (+1), TIERCOMMIT 103 -> 104 (+1) — squeue row addr_of_box_dst_to_ref_box_param_refused (+logos_00_squeue_addr_of_box_dst_to_ref_box_param_refused, tests/soundness/open; found by the battery of squeue dst_unsize_in_some_arg_refused).
#                ALL 13121 -> 13125 (+4), NOIMPORTED 8561 -> 8565 (+4), TIERCOMMIT 104 -> 103 (-1) — squeue dyn_trait_ref_type_arg_box_refused closed (+2 pass, +3 fail, -1 squeue)
#                ALL 13125 -> 13126 (+1), NOIMPORTED 8565 -> 8566 (+1), TIERCOMMIT 103 -> 103 (+0) — pass/dyn_objlt_body_smart_ptr_moves (logos_27 crash after the body object-lifetime change)
#                ALL 13126 -> 13127 (+1), NOIMPORTED 8566 -> 8567 (+1), TIERCOMMIT 103 -> 104 (+1) — squeue row closure_byref_capture_dst_ref_crash (+logos_00_squeue_closure_byref_capture_dst_ref_crash, tests/soundness/open; found by the closure battery of squeue closure_dst_unsize_return_region_admitted).
#                ALL 13127 -> 13132 (+5), NOIMPORTED 8567 -> 8572 (+5), TIERCOMMIT 104 -> 103 (-1) — squeue closure_dst_unsize_return_region_admitted closed: +fail closure_dst_unsize_return_region_admitted (moved from the squeue: -logos_00_squeue_closure_dst_unsize_return_region_admitted, the TIERCOMMIT -1), closure_dst_return_region_mut_fail, closure_dst_return_region_option_fail, closure_dst_return_region_ident_fail, closure_dst_return_region_in_fn_fail, +pass closure_dst_return_region_admit.
#                ALL 13132 -> 13135 (+3), NOIMPORTED 8572 -> 8575 (+3), TIERCOMMIT 103 -> 102 (-1) — squeue closure_byref_capture_dst_ref_crash closed: +pass closure_byref_capture_dst_ref_crash (moved from the squeue: -logos_00_squeue_closure_byref_capture_dst_ref_crash, the TIERCOMMIT -1), closure_fat_capture_modes, closure_fat_capture_narrow, closure_fat_capture_paths.
#                ALL 13135 -> 13145 (+10), NOIMPORTED 8575 -> 8585 (+10), TIERCOMMIT 102 -> 112 (+10) — ten squeue rows (found by the closure capture battery of squeue closure_byref_capture_dst_ref_crash): +logos_00_squeue_{closure_box_dst_addr_of_capture_ice, closure_mut_dst_ref_capture_escape_admitted, closure_raw_fat_capture_object_lifetime_refused, box_slice_field_deref_coerce_refused, closure_body_dyn_local_object_lifetime_refused, raw_slice_deref_index_hang, box_array_unsize_let_refused, static_dyn_ref_init_crash, static_slice_unsize_init_refused, int_var_cast_operand_pins_type_refused}, tests/soundness/open.
#                ALL 13145 -> 13156 (+11), NOIMPORTED 8585 -> 8596 (+11), TIERCOMMIT 112 -> 111 (-1) — squeue closure_mut_dst_ref_capture_escape_admitted closed: +fail closure_mut_dst_ref_capture_escape_admitted (moved from the squeue: -logos_00_squeue_closure_mut_dst_ref_capture_escape_admitted, the TIERCOMMIT -1), closure_mut_slice_ref_capture_escape_fail, closure_mut_dst_ref_capture_escape_move_fail, closure_mut_dst_ref_capture_assign_fail, closure_mut_slice_ref_capture_assign_fail, closure_box_dst_reborrow_escape_fail, mut_slice_ref_move_use_fail, mut_dst_ref_move_twice_fail, mut_dst_ref_reborrow_conflict_fail, box_dst_deref_return_local_fail, box_dyn_deref_mut_return_local_fail, +pass fat_mut_ref_capture_reborrow_admit.
#                ALL 13156 -> 13159 (+3), NOIMPORTED 8596 -> 8599 (+3), TIERCOMMIT 111 -> 114 (+3) — squeue rows box_dst_field_write_refused, closure_mut_ref_store_into_capture_admitted, box_slice_deref_mut_reborrow_refused (+logos_00_squeue_*, tests/soundness/open; found by the battery of squeue closure_mut_dst_ref_capture_escape_admitted).
#                ALL 13159 -> 13166 (+7), NOIMPORTED 8599 -> 8606 (+7), TIERCOMMIT 114 -> 117 (+3) — squeue static_dyn_ref_init_crash and static_slice_unsize_init_refused closed: +pass static_dyn_ref_init_crash, static_slice_unsize_init_refused (moved from the squeue: -logos_00_squeue_{static_dyn_ref_init_crash, static_slice_unsize_init_refused}), static_fat_init_forms, static_fat_init_chain; five squeue rows found by the fat-initializer battery: +logos_00_squeue_{static_fn_item_init_refused, static_closure_init_refused, static_variant_ctor_init_refused, const_ref_type_addr_of_ice, static_non_sync_type_admitted}, tests/soundness/open.
#                ALL 13166 -> 13180 (+14), NOIMPORTED 8606 -> 8620 (+14), TIERCOMMIT 117 -> 116 (-1) — squeue static_non_sync_type_admitted closed: +fail static_non_sync_type_admitted (moved from the squeue: -logos_00_squeue_static_non_sync_type_admitted, the TIERCOMMIT -1), static_{dyn_send,raw_ptr,struct_raw_field,option_dyn,option_rc,generic_raw,nested_generic,dyn_array,raw_slice,phantom_raw,dst_ref}_not_sync_fail, phantom_raw_not_send_bound_fail; +pass static_sync_type_admit, auto_trait_sync_neighbours_admit (nonglob, no door).
#                ALL 13180 -> 13182 (+2), NOIMPORTED 8620 -> 8622 (+2), TIERCOMMIT 116 -> 118 (+2) — two squeue rows (found by the static/const x type battery of squeue static_non_sync_type_admitted): +logos_00_squeue_{const_array_index_fmt_arg_ice, static_ctor_call_init_refused}.
#                ALL 13182 -> 13193 (+11), NOIMPORTED 8622 -> 8633 (+11), TIERCOMMIT 118 -> 119 (+1) — squeue closure_mut_ref_store_into_capture_admitted closed: +fail closure_mut_ref_store_into_capture_admitted (moved from the squeue: -logos_00_squeue_closure_mut_ref_store_into_capture_admitted), closure_mut_ref_store_{vec_push,field,through_ref,struct_lit,array}_fail, closure_{fat,dyn}_mut_ref_store_fail, mut_ref_payload_no_expectation_move_fail, +pass closure_mut_ref_store_admit (the corpus/nonglob +1); +squeue closure_move_generic_field_enum_write_ice, generic_arg_return_hint_reborrow_admitted (TIERCOMMIT -1 +2).
#                ALL 13193 -> 13194 (+1), NOIMPORTED 8633 -> 8634 (+1), TIERCOMMIT 119 -> 119 (+0) — deem ADR 0048 R13.1: +pass memoria_map_key_count (nonglob, no door).
#                ALL 13194 -> 13195 (+1), NOIMPORTED 8634 -> 8635 (+1), TIERCOMMIT 119 -> 119 (+0) — deem ADR 0048 R13.2: +pass memoria_join_map_count (nonglob, no door).
#                ALL 13195 -> 13207 (+12), NOIMPORTED 8635 -> 8647 (+12), TIERCOMMIT 119 -> 118 (-1) — squeue generic_arg_return_hint_reborrow_admitted closed: +fail generic_arg_return_hint_reborrow_admitted (moved from the squeue: -logos_00_squeue_generic_arg_return_hint_reborrow_admitted, the TIERCOMMIT -1), generic_arg_known_formal_{ret,method_store,trait_method_store,assoc_store,wrap_store,pair_ret,box_store,earlier_store,alias}_fail, generic_arg_shared_formal_alias_fail, generic_arg_method_no_expectation_move_fail; +pass generic_arg_known_formal_reborrow_admit.
#                ALL 13207 -> 13220 (+13), NOIMPORTED 8647 -> 8660 (+13), TIERCOMMIT 118 -> 118 (+0) — an integer cast to a wide raw pointer refused (E0606, as rustc; spec coerce.cast.int-null-to-trait-object): +fail int_to_fat_ptr_{lit_mut_dyn,usize_const_dyn,i64_mut_dyn,u8_const_dyn,u64_const_slice,i32_mut_slice,usize_const_str,u32_mut_str,lit_const_dst_slice,u16_mut_dst_slice,isize_const_dst_dyn}_fail, +spec/fail coerce_diag_1__int-null-to-trait-object; +pass int_to_thin_ptr_admit (nonglob, no door).
#                ALL 13220 -> 13228 (+8), NOIMPORTED 8660 -> 8668 (+8), TIERCOMMIT 118 -> 118 (+0) — a thin raw pointer unsizes to a raw trait object only when its pointee implements the trait (E0277) and adds no mut (E0607), as rustc; a valid let/argument unsize ICEd: +fail raw_thin_to_dyn_{no_impl_const,no_impl_mut,no_impl_prim,no_impl_let,no_impl_arg,unbounded_param,const_as_mut}_fail; +pass raw_thin_to_dyn_unsize_admit (nonglob, no door).
#                ALL 13228 -> 13230 (+2), NOIMPORTED 8668 -> 8670 (+2), TIERCOMMIT 118 -> 118 (+0) — squeue raw_slice_deref_index_hang closed: +pass raw_slice_deref_index_hang (moved from the squeue: -logos_00_squeue_raw_slice_deref_index_hang), raw_slice_deref_place_admit (nonglob, no door); +squeue raw_deref_implicit_autoref_admitted (+logos_00_squeue_raw_deref_implicit_autoref_admitted).
#                ALL 13230 -> 13232 (+2), NOIMPORTED 8670 -> 8672 (+2), TIERCOMMIT 118 -> 118 (+0) — squeue const_ref_type_addr_of_ice closed: +pass const_ref_type_addr_of_ice (moved from the squeue: -logos_00_squeue_const_ref_type_addr_of_ice), const_ref_type_borrow_admit (nonglob, no door); +squeue const_ref_borrow_not_promoted_refused (+logos_00_squeue_const_ref_borrow_not_promoted_refused).
#                ALL 13232 -> 13234 (+2), NOIMPORTED 8672 -> 8674 (+2), TIERCOMMIT 118 -> 118 (+0) — squeue closure_box_dst_addr_of_capture_ice closed: +pass closure_box_dst_addr_of_capture_ice (moved from the squeue: -logos_00_squeue_closure_box_dst_addr_of_capture_ice), closure_binding_slot_capture_admit (nonglob, no door); +squeue generic_struct_update_literal_infer_refused (+logos_00_squeue_generic_struct_update_literal_infer_refused).
#                ALL 13234 -> 13235 (+1), NOIMPORTED 8674 -> 8675 (+1), TIERCOMMIT 118 -> 118 (+0) — squeue closure_box_dst_addr_of_capture_ice, schema-write neighbour: +pass closure_schema_write_capture_admit (nonglob, no door).
#                ALL 13235 -> 13236 (+1), NOIMPORTED 8675 -> 8676 (+1), TIERCOMMIT 118 -> 117 (-1) — squeue closure_move_generic_field_enum_write_ice closed: +pass closure_move_generic_field_enum_write_ice (moved from the squeue: -logos_00_squeue_closure_move_generic_field_enum_write_ice, the TIERCOMMIT -1), closure_move_narrow_field_write_admit (nonglob, no door).
#                ALL 13236 -> 13239 (+3), NOIMPORTED 8676 -> 8679 (+3), TIERCOMMIT 117 -> 118 (+1) — squeue const_array_index_fmt_arg_ice closed: two pass fixtures, the row program moved to pass/, two new squeue rows.
#                ALL 13239 -> 13246 (+7), NOIMPORTED 8679 -> 8686 (+7), TIERCOMMIT 118 -> 118 (+0) — ADR 0053 R2 (W4, a closure is Copy iff its captures are): +pass a53_r2_closure_copy_admits (nonglob, no door), +6 fail a53_r2_*_fail.
#                ALL 13246 -> 13249 (+3), NOIMPORTED 8686 -> 8689 (+3), TIERCOMMIT 118 -> 118 (+0) — ADR 0053 R1: logos_29_closure_exhaustive_{smoke,full,refuse} (tier_full, +3/+3/+0), over R2 dbfe6d81b (13246/8686/118).
#                ALL 13249 -> 13251 (+2), NOIMPORTED 8689 -> 8691 (+2), TIERCOMMIT 118 -> 118 (+0) — deem ADR 0048 R14, +pass memoria_multimap_key_count, memoria_multimap_merge_dup (merged over main's ADR 0053 R1 line)
#                ALL 13251 -> 13252 (+1), NOIMPORTED 8691 -> 8692 (+1), TIERCOMMIT 118 -> 119 (+1) — +squeue generic_struct_literal_int_infer_refused (+logos_00_squeue_generic_struct_literal_int_infer_refused, tier_commit), found by ADR 0053 R1's closure generator.
#                ALL 13252 -> 13257 (+5), NOIMPORTED 8692 -> 8697 (+5), TIERCOMMIT 119 -> 120 (+1) — ADR 0053 R3 (D4, a fn item is zero-sized): +pass a53_r3_fnitem_sizes, a53_r3_fnitem_carriers (nonglob, no door), +fail a53_r3_fnitem_option_fnptr_fail, a53_r3_fnitem_ref_fnptr_fail, +ir fnitem_direct_call.
#                ALL 13257 -> 13258 (+1), NOIMPORTED 8697 -> 8698 (+1), TIERCOMMIT 120 -> 120 (+0) — deem ADR 0048 R15, +pass deem_source_count_no_order (merged over main's ADR 0053 R3 line)
#                ALL 13258 -> 13259 (+1), NOIMPORTED 8698 -> 8699 (+1), TIERCOMMIT 120 -> 121 (+1) — ADR 0053 R4 (D3, a closure literal mangles by its def-path): +logos_07_ir_snapshot_closure_instance_per_literal (tier_commit); over deem ADR 0048 R15 (13258/8698/120).
#                ALL 13259 -> 13268 (+9), NOIMPORTED 8699 -> 8708 (+9), TIERCOMMIT 121 -> 121 (+0) — ADR 0053 R5 (D1, a closure is the struct of its captures): +pass a53_r5_closure_sizes, a53_r5_closure_copy_state, a53_r5_closure_loop_literal, a53_r5_closure_escape_carriers, a53_r5_box_dyn_fn_allocs, a53_r5_box_fnonce_consume (+6), +logos_09_a53_r5_box_fnonce_valgrind, logos_09_a53_r5_loop_literal_valgrind, logos_09_a53_r5_escape_carriers_valgrind (+3, tier_full).
#                ALL 13268 -> 13270 (+2), NOIMPORTED 8708 -> 8710 (+2), TIERCOMMIT 121 -> 121 (+0) — ADR 0053 R5b (a Box of a zero-sized type allocates nothing): +pass a53_r5b_box_zst (nonglob, no door), +logos_09_a53_r5b_box_zst_valgrind (tier_full).
#                ALL 13259 -> 13260 (+1), NOIMPORTED 8699 -> 8700 (+1), TIERCOMMIT 121 -> 121 (+0) — deem ADR 0048 R16.1, +fail container_statistics_multimap_col_fail.
#                ALL 13260 -> 13262 (+2), NOIMPORTED 8700 -> 8702 (+2), TIERCOMMIT 121 -> 121 (+0) — deem ADR 0048 R16.2, +pass memoria_multimap_statistics, memoria_join_multimap_estimate (nonglob, no door).
#                ALL 13270 -> 13273 (+3), NOIMPORTED 8710 -> 8713 (+3), TIERCOMMIT 121 -> 121 (+0) — merge, deem ADR 0048 R16.1+R16.2 (+3) over main ADR 0053 R5b (13270/8710/121).
#                ALL 13273 -> 13279 (+6), NOIMPORTED 8713 -> 8719 (+6), TIERCOMMIT 121 -> 121 (+0) — ADR 0053 R6 (D6, Copy/Clone of a closure from its fields): +pass a53_r6_closure_copy_clone (nonglob, no door), +4 fail a53_r6_*_fail, +logos_09_a53_r6_closure_copy_clone_valgrind (tier_full).
#                ALL 13279 -> 13286 (+7), NOIMPORTED 8719 -> 8726 (+7), TIERCOMMIT 121 -> 121 (+0) — ADR 0053 R6b (precise capture places): +pass a53_r6b_precise_capture_sizes, a53_r6b_precise_capture_drop_order, a53_r6b_precise_capture_borrowck (nonglob, no door), +3 fail a53_r6b_precise_capture_*_fail, +logos_09_a53_r6b_precise_capture_drop_order_valgrind (tier_full).
#                ALL 13286 -> 13288 (+2), NOIMPORTED 8726 -> 8728 (+2), TIERCOMMIT 121 -> 121 (+0) — ADR 0053 R7 (closure debug info): +pass a53_r7_closure_debuginfo (nonglob, no door), +logos_09_a53_r7_closure_dwarf (tier_full).
#                ALL 13288 -> 13297 (+9), NOIMPORTED 8728 -> 8737 (+9), TIERCOMMIT 121 -> 119 (-2) — ADR 0053 R8 (neighbours): +pass a53_r8_pdep_pext_debuginfo_g, a53_r8_impl_arg_struct_bound, a53_r8_box_array_unsize_coercion, a53_r8_box_slice_tail_dst_unsize, a53_r8_no_mangle_malloc_interpose, a53_r8_local_struct_shadows_imported_fn, a53_r8_size_of_val_unsized (nonglob, no door), +2 fail a53_r8_impl_arg_struct_bound{,_trait}_fail; squeue rows box_array_unsize_let_refused, box_slice_deref_mut_reborrow_refused closed and moved to pass (-2 logos_00_squeue_, +2 nonglob).
#                ALL 13297 -> 13298 (+1), NOIMPORTED 8737 -> 8738 (+1), TIERCOMMIT 119 -> 119 (+0) — ADR 0053 R8 N3: +pass a53_r8_generic_fn_item_zero_sized (nonglob, no door).
#                ALL 13298 -> 13299 (+1), NOIMPORTED 8738 -> 8739 (+1), TIERCOMMIT 119 -> 119 (+0) — ADR 0053 R8 N11: +pass a53_r8_let_wildcard_captures_nothing (nonglob, no door).
#                ALL 13299 -> 13301 (+2), NOIMPORTED 8739 -> 8741 (+2), TIERCOMMIT 119 -> 119 (+0) — ADR 0053 R8 N16, N17: +pass a53_r8_closure_debug_scopes (nonglob, no door), +logos_09_a53_r8_closure_dwarf_scopes (tier_full).
#                ALL 13301 -> 13307 (+6), NOIMPORTED 8741 -> 8747 (+6), TIERCOMMIT 119 -> 119 (+0) — ADR 0053 R8b N12-N15 (a capture place crosses a deref): +pass a53_r8b_nested_capture_places, a53_r8b_ref_reborrow_capture, a53_r8b_box_deref_capture_place, a53_r8b_mut_ref_field_places (nonglob, no door), +2 fail a53_r8b_mut_ref_field_places_{use,assign}_fail.
#                ALL 13307 -> 13309 (+2), NOIMPORTED 8747 -> 8749 (+2), TIERCOMMIT 119 -> 119 (+0) — ADR 0053 R8b N19 (a Box<[T]> slice-method receiver is reborrowed): +pass a53_r8b_box_slice_method_reborrow (nonglob, no door), +logos_09_a53_r8b_box_slice_method_reborrow_valgrind (tier_full).
#                ALL 13309 -> 13310 (+1), NOIMPORTED 8749 -> 8750 (+1), TIERCOMMIT 119 -> 119 (+0) — ADR 0053 R8b (a diagnostic spells an owning slice as written): +fail a53_r8b_box_slice_type_display_fail.
#                ALL 13310 -> 13311 (+1), NOIMPORTED 8750 -> 8751 (+1), TIERCOMMIT 119 -> 120 (+1) — ADR 0053 R8b (N18 rowed): +squeue row nested_impl_trait_two_holes_refused (logos_00_squeue_, tier_commit).
#                ALL 13311 -> 13318 (+7), NOIMPORTED 8751 -> 8758 (+7), TIERCOMMIT 120 -> 120 (+0) — ADR 0048 R18 (OQ46, tuple column component `c.N`): +pass source_estimate_tuple_component, quote_item_estimate_component_antiquote (nonglob, no door), +fail source_estimate_component_bad_base, source_estimate_component_out_of_range, source_estimate_component_not_tuple, source_estimate_component_bad_index, container_statistics_tuple_component_fail.
#                ALL 13318 -> 13320 (+2), NOIMPORTED 8758 -> 8760 (+2), TIERCOMMIT 120 -> 120 (+0) — ADR 0054 R0: logos_30_visibility_{smoke,full} (tier_full, +2/+2/+0), over eecee2cf6 (13318/8758/120).
#                ALL 13320 -> 13323 (+3), NOIMPORTED 8760 -> 8763 (+3), TIERCOMMIT 120 -> 120 (+0) — ADR 0048 R18 (`<type:T>` takes a tuple): +pass writ_type_lit_tuple, metaclass_tuple_key (nonglob, no door), +logos_09_gendir_metaclass_tuple_key (tier_full).
#                ALL 13323 -> 13324 (+1), NOIMPORTED 8763 -> 8764 (+1), TIERCOMMIT 120 -> 121 (+1) — a source member that does not load fails the build: +logos_09_emit_member_fail (tier_commit), over 99c1b7795 (13323/8763/120).
#                ALL 13324 -> 13327 (+3), NOIMPORTED 8764 -> 8767 (+3), TIERCOMMIT 121 -> 121 (+0) — ADR 0048 R18 fix (a trait-parameter column is judged at the impl's trait argument): +pass source_estimate_component_trait_param, source_estimate_component_generic_impl (nonglob, no door), +fail source_estimate_component_trait_param_not_tuple.
#                ALL 13327 -> 13330 (+3), NOIMPORTED 8767 -> 8770 (+3), TIERCOMMIT 121 -> 121 (+0) — ADR 0054 R1: +pass vis_restricted_forms (nonglob, no door), +fail vis_pub_in_unresolved_fail, vis_pub_module_deleted_fail., over 12350d0e9 (13327/8767/121).
#                ALL 13330 -> 13331 (+1), NOIMPORTED 8770 -> 8771 (+1), TIERCOMMIT 121 -> 122 (+1) — ADR 0054 R1 (D2 neighbour): +logos_00_abi_pub_visibility (tier_commit), `.abi-pub` lists Public fns only.
#                ALL 13331 -> 13335 (+4), NOIMPORTED 8771 -> 8775 (+4), TIERCOMMIT 122 -> 122 (+0) — ADR 0048 R18 (deem: Canon `key.N`, the tuple-key statistic, the planner's component bounds): +pass memoria_map_tuple_key_statistics, memoria_join_tuple_key_estimate; +fail container_statistics_tuple_component_range_fail, container_statistics_tuple_component_type_fail, container_statistics_scalar_component_fail; −fail container_statistics_tuple_component_fail (Canon now admits `key.0`), over 12350d0e9 (13327/8767/121); merged over main 9e1a32c1e (13331/8771/122).
#                ALL 13335 -> 13336 (+1), NOIMPORTED 8775 -> 8776 (+1), TIERCOMMIT 122 -> 122 (+0) — ADR 0054 R2 (E0449): +fail vis_trait_impl_item_pub_fail, over d18f9b12b (13335/8775/122).
#                ALL 13336 -> 13337 (+1), NOIMPORTED 8776 -> 8777 (+1), TIERCOMMIT 122 -> 122 (+0) — ADR 0054 R2 (V14): +fail container_private_from_module_fail (FAIL_CTR_MOD_USERS).
#                ALL 13337 -> 13340 (+3), NOIMPORTED 8777 -> 8780 (+3), TIERCOMMIT 122 -> 122 (+0) — ADR 0054 R3 neighbours (a trait path, a trait-impl method's visibility, E0599): +pass ufcs_trait_path_not_imported, trait_impl_twin_method_vis (nonglob, no door), +fail method_trait_not_reachable_fail, over 3dd2b760d (13337/8777/122).
#                ALL 13340 -> 13345 (+5), NOIMPORTED 8780 -> 8785 (+5), TIERCOMMIT 122 -> 122 (+0) — ADR 0054 R3 (imports as Rust, D4): +pass cross_pkg_const_one_import, pub_reexport_qualified_path (nonglob, no door), +fail vis_use_private_fn_fail, vis_pub_use_private_reexport_fail, vis_pub_use_crate_reexport_fail.
#                ALL 13345 -> 13348 (+3), NOIMPORTED 8785 -> 8788 (+3), TIERCOMMIT 122 -> 122 (+0) — ADR 0054 R4 (type privacy, D5): +pass vis_type_private_reachable_ok (nonglob, no door), +fail vis_type_private_method_fail, vis_type_private_binding_fail (FAIL_PUBLIB_USERS), over 663bec03d (13345/8785/122).
#                ALL 13348 -> 13351 (+3), NOIMPORTED 8788 -> 8791 (+3), TIERCOMMIT 122 -> 122 (+0) — ADR 0054 R4 neighbour (`pub(crate|super|in) use`): +pass vis_restricted_reexport_within_module (nonglob, no door), +fail vis_restricted_reexport_other_module_fail (FAIL_PUBLIB_USERS), vis_restricted_reexport_wider_fail.
#                ALL 13351 -> 13353 (+2), NOIMPORTED 8791 -> 8793 (+2), TIERCOMMIT 122 -> 124 (+2) — ADR 0054 R4 (rowed neighbours): +squeue rows box_int_literal_into_dyn_refused, qualified_fn_path_value_refused (logos_00_squeue_, tier_commit).
#                ALL 13353 -> 13356 (+3), NOIMPORTED 8793 -> 8796 (+3), TIERCOMMIT 124 -> 124 (+0) — ADR 0054 R5 neighbour (an archive's `impl Trait` results): +pass opaque_cross_module_glob, opaque_cross_module_item (nonglob, no door), +fail opaque_cross_module_trait_not_imported_fail (PUB_LIB_BIN users).
#                ALL 13356 -> 13360 (+4), NOIMPORTED 8796 -> 8800 (+4), TIERCOMMIT 124 -> 125 (+1) — ADR 0054 R5 (lints private_interfaces / private_bounds, D6): +fail private_interfaces_warns, private_bounds_warns, private_interfaces_deny_fail, +squeue row int_literal_trait_method_receiver_refused (logos_00_squeue_, tier_commit).
#                ALL 13360 -> 13368 (+8), NOIMPORTED 8800 -> 8808 (+8), TIERCOMMIT 125 -> 126 (+1) — squeue rows box_int_literal_into_dyn_refused, int_literal_trait_method_receiver_refused, qualified_fn_path_value_refused closed (-3 squeue, +3 pass), +pass int_literal_impl_selection_admit, qualified_fn_path_value_admit, +fail int_literal_method_two_traits_fail, int_literal_method_no_trait_fail, +squeue rows float_literal_variable_refused, int_var_receiver_method_fallback_refused, blanket_impl_into_bound_method_ice, qualified_fn_value_turbofish_refused (logos_00_squeue_, tier_commit).
#                ALL 13368 -> 13378 (+10), NOIMPORTED 8808 -> 8818 (+10), TIERCOMMIT 126 -> 126 (+0) — ADR 0048 R19 (OQ57, an access op on a tuple column's component `c.N`): +pass source_op_tuple_component, source_op_component_trait_param, source_op_component_generic_impl, quote_item_op_component_antiquote, +fail source_op_component_{out_of_range,bad_base,not_tuple,bad_index,trait_param_not_tuple}, source_op_bad_col.
#                ALL 13378 -> 13383 (+5), NOIMPORTED 8818 -> 8823 (+5), TIERCOMMIT 126 -> 122 (-4) — squeue rows generic_struct_update_literal_infer_refused, generic_struct_literal_int_infer_refused, int_var_cast_operand_pins_type_refused, float_literal_variable_refused, int_var_receiver_method_fallback_refused closed (-5 squeue, +5 pass), +pass numeric_literal_inference_admit, +fail float_var_inherent_method_fail, int_var_method_bound_unsatisfied_fail, int_var_single_impl_method_fixes_fail, f32_struct_generic_floatlit fail -> pass, +squeue row int_literal_float_expectation_admitted (logos_00_squeue_, tier_commit).
#                ALL 13383 -> 13406 (+23), NOIMPORTED 8823 -> 8846 (+23), TIERCOMMIT 122 -> 127 (+5) — squeue blanket_impl_into_bound_method_ice, qualified_fn_value_turbofish_refused, raw_deref_implicit_autoref_admitted, const_index_out_of_bounds_admitted closed (fixtures moved, net 0): +pass blanket_impl_bound_trait_args_admit, qualified_fn_value_turbofish_admit, raw_deref_autoref_admit, unconditional_panic_boundary_admit, +fail raw_deref_autoref_{vec_index,field_get,range_index,string_len}_fail, unconditional_panic_{const_item_index,div_zero,min_rem}_fail, arithmetic_overflow_{compound_add,shift,negate}_fail, +squeue rows str_ref_as_ref_str_refused, blanket_bound_unsatisfied_wrong_diag, fn_item_type_display_mangled_diag, for_body_const_index_admitted, folded_literal_overflow_wrong_diag, range_index_past_end_unchecked, zero_length_array_index_unchecked, ge_token_after_type_args_refused, box_slice_addr_of_typed_as_slice_refused (9 new, 4 closed: tier_commit +5); over the literal-inference class c1041a3bc (13383/8823/122).
#                ALL 13406 -> 13407 (+1), NOIMPORTED 8846 -> 8847 (+1), TIERCOMMIT 127 -> 127 (+0) — deem ADR 0048 R19 (OQ57): +pass memoria_map_tuple_key_prefix (rows of `x.key.0` filters over a tuple-keyed map, by the component range walks).
#                ALL 13407 -> 13422 (+15), NOIMPORTED 8847 -> 8862 (+15), TIERCOMMIT 127 -> 130 (+3) — squeue int_literal_float_expectation_admitted closed (fixture moved, net 0): +pass int_literal_float_expectation_admit, int_float_from_impls_admit, +fail int_literal_float_{arg,return,field,binop,compare,compound,array_elem,const,tuple}_fail, +squeue rows from_int_literal_first_impl_admitted, float_literal_trailing_dot_refused, float_int_operator_wrong_diag, static_initializer_named_const_diag (4 new, 1 closed: tier_commit +3); over 0e0f08037 (13407/8847/127).
#                ALL 13422 -> 13431 (+9), NOIMPORTED 8862 -> 8871 (+9), TIERCOMMIT 130 -> 129 (-1) — squeue from_int_literal_first_impl_admitted and for_body_const_index_admitted closed (fixtures moved to fail/): +pass int_literal_trait_arg_selection_admit, +fail int_literal_from_{var,float_target,path}_fail, int_literal_trait_{static,method}_two_impls_fail, int_literal_operator_two_impls_fail, option_match_arm_const_index_fail, +squeue row int_literal_operator_later_fix_refused.
#                ALL 13431 -> 13440 (+9), NOIMPORTED 8871 -> 8880 (+9), TIERCOMMIT 129 (0) — unconditional_panic variant / walk order: +pass unconditional_panic_variant_order_admit, +fail unconditional_panic_{explicit_disc_order,or_pattern_order,tuple_pattern_order,nested_pattern_order,after_panic_arm,after_continue_arm,nested_arm_worklist,dead_arm_worklist}_fail.
#                ALL 13440 -> 13449 (+9), NOIMPORTED 8880 -> 8889 (+9), TIERCOMMIT 129 -> 131 (+2) — squeue float_literal_trailing_dot_refused and int_literal_operator_later_fix_refused closed: +pass float_literal_trailing_dot_{refused,admit}, int_literal_operator_{later_fix_refused,deferred_admit}, +fail int_literal_operator_{output_mismatch,later_fix_no_impl}_fail, int_literal_compound_two_impls_fail; squeue 26 -> 28 rows (-2 closed, +4 rowed: float_range_refused, int_literal_operator_output_method_admitted, int_literal_operator_generic_self_refused, int_literal_ref_arg_trait_method_refused).
#                ALL 13449 -> 13455 (+6), NOIMPORTED 8889 -> 8895 (+6), TIERCOMMIT 131 (0) — ADR 0048 R20 (OQ58) compiler side: +pass source_op_pair_component, quote_item_rel_op_pair_component, +gendir quote_item_rel_op_pair_component, +fail source_op_pair_component_{out_of_range,not_tuple,lt}; fail source_op_pair_not_eq renamed source_op_pair_gt (net 0).
#                ALL 13455 -> 13474 (+19), NOIMPORTED 8895 -> 8914 (+19), TIERCOMMIT 131 -> 133 (+2) — squeue range_index_past_end_unchecked and zero_length_array_index_unchecked closed: +pass range_index_past_end_unchecked, zero_length_array_index_unchecked, range_index_{from_past_end,start_after_end,inclusive_past_end,to_inclusive_max,mut_past_end,generic_n_past_end}_panics, str_range_{past_end,start_after_end}_panics, zero_length_{array_write,array_field_write,generic_n_index,nested_index,array_ref_param}_traps, range_index_bounds_admit, box_slice_elem_write_admit; squeue 28 -> 30 rows (-2 closed, +4 rowed: zero_length_array_const_index_admitted, string_deref_mut_refused, slice_range_receiver_mut_method_refused, box_slice_range_index_moves_refused).
#                ALL 13474 -> 13475 (+1), NOIMPORTED 8914 -> 8915 (+1), TIERCOMMIT 133 (0) — range-slicing-gconf no longer relies on the removed range-index clamp: +pass range_index_closed_past_end_panics (its former `a[2..100]` case, rustc panics).
#                ALL 13475 -> 13491 (+16), NOIMPORTED 8915 -> 8931 (+16), TIERCOMMIT 133 -> 130 (-3) — squeue zero_length_array_const_index_admitted, string_deref_mut_refused, slice_range_receiver_mut_method_refused, box_slice_range_index_moves_refused closed, slice_sort_missing_refused opened: +pass string_deref_mut_refused, slice_range_receiver_mut_method_refused, box_slice_range_index_moves_refused, string_deref_mut_admit, str_range_mut_{boundary,past_end}_panics, slice_range_receiver_{mut_admit,oob_panics}, box_slice_range_{borrow_admit,drops_once}, zero_length_repeat_{drops_operand,index_traps} (12); +fail zero_length_array_const_index_admitted, zero_length_{param_ref_const_index,repeat_const_index,field_const_index_write}_fail, {string_range_mut,slice_range_receiver,box_slice_range_mut}_not_mut_fail (7); squeue rows 30 -> 27 (-3).
#                ALL 13491 -> 13492 (+1), NOIMPORTED 8931 -> 8932 (+1), TIERCOMMIT 130 -> 130 (+0) — deem ADR 0048 R20 (OQ58): +pass memoria_map_tuple_key_compound (rows of `x.key.0 == a && x.key.1 <cmp> b` over a tuple-keyed map, by the pair op).
#                ALL 13492 -> 13497 (+5), NOIMPORTED 8932 -> 8937 (+5), TIERCOMMIT 130 -> 127 (-3) — squeue static_fn_item_init_refused, static_closure_init_refused, static_variant_ctor_init_refused, static_ctor_call_init_refused, static_initializer_named_const_diag closed, const_ctor_call_init_refused, static_generic_fn_item_init_refused opened: +pass the four static_*_init_refused, static_const_init_values_admit, static_init_borrowed_temp_lives (6); +fail static_initializer_named_const_diag, static_interior_mut_temp_borrow_fail (2); squeue rows 27 -> 24 (-3).
#                ALL 13497 -> 13514 (+17), NOIMPORTED 8937 -> 8954 (+17), TIERCOMMIT 127 -> 122 (-5) — squeue box_dst_field_write_refused, addr_of_box_dst_to_ref_box_param_refused, box_slice_addr_of_typed_as_slice_refused, box_slice_field_deref_coerce_refused, slice_tail_dst_unsize_refused, slice_sort_missing_refused closed, dst_field_place_borrow_unchecked_admitted opened: +pass box_dst_field_write_refused, addr_of_box_dst_to_ref_box_param_refused, box_slice_addr_of_typed_as_slice_refused, box_slice_field_deref_coerce_refused, slice_tail_dst_unsize_refused, slice_sort_missing_refused, box_dst_addr_of_admit, box_dst_place_write_admit, slice_tail_dst_unsize_admit, slice_sort_admit; +fail box_dst_moved_while_borrowed_fail, box_dst_reborrow_mut_not_mut_fail, box_dst_tail_mut_not_mut_fail, box_dst_field_mut_borrow_not_mut_fail, box_dst_field_tail_mut_not_mut_fail, box_slice_ref_to_mut_slice_fail, slice_tail_unsize_elem_mismatch_fail, slice_tail_unsize_mut_from_shared_fail, slice_tail_write_through_shared_fail, slice_tail_raw_autoref_fail, slice_sort_shared_fail, slice_sort_not_ord_fail; squeue -6 +1 open programs.
#                ALL 13514 -> 13536 (+22), NOIMPORTED 8954 -> 8976 (+22), TIERCOMMIT 122 -> 120 (-2) — squeue closure_body_dyn_local_object_lifetime_refused, closure_raw_fat_capture_object_lifetime_refused, box_dyn_field_of_lifetime_struct_refused closed, closure_dyn_receiver_capture_whole_ref_refused opened: +pass box_dyn_field_of_lifetime_struct_refused, closure_body_dyn_local_object_lifetime_refused, closure_raw_fat_capture_object_lifetime_refused, objlt_closure_capture_admit, objlt_raw_owning_capture_admit, objlt_box_dyn_field_admit; +fail objlt_box_dst_bound_into_static_fail, objlt_box_dst_type_arg_into_static_fail, objlt_box_dyn_bound_field_escapes_fail, objlt_box_dyn_bound_field_escapes_via_fn_fail, objlt_box_dyn_bound_field_stash_fail, objlt_box_dyn_field_assign_borrow_fail, objlt_box_dyn_field_init_borrow_fail, objlt_box_dyn_field_mut_store_fail, objlt_local_dyn_into_other_param_fail, objlt_local_dyn_into_static_fail, objlt_local_struct_into_box_dyn_tr_fail, objlt_local_struct_into_static_fail, objlt_mut_raw_ptr_struct_into_static_fail, objlt_nolt_struct_box_dyn_assign_fail, objlt_nolt_struct_box_dyn_init_fail, objlt_raw_dyn_bound_into_static_fail, objlt_raw_ptr_ref_into_static_fail, objlt_raw_slice_of_ref_into_static_fail; squeue -3 +1 open programs.
#                ALL 13536 -> 13556 (+20), NOIMPORTED 8976 -> 8996 (+20), TIERCOMMIT 120 -> 122 (+2) — squeue dst_field_place_borrow_unchecked_admitted closed, dst_field_closure_capture_whole_refused, box_dst_field_move_out_refused, box_dst_shadowed_local_drop_run opened: +pass dst_field_place_borrow_admit, +fail dst_field_place_borrow_unchecked_admitted (moved from open) and 16 dst_* / box_dst_* borrow refusals.
#                ALL 13556 -> 13603 (+47), NOIMPORTED 8996 -> 9043 (+47), TIERCOMMIT 122 -> 118 (-4) — squeue float_int_operator_wrong_diag, blanket_bound_unsatisfied_wrong_diag, fn_item_type_display_mangled_diag, folded_literal_overflow_wrong_diag closed (tier 4, diag): their programs move to fail/ (row tests -4, fail +4), +fail opdiag_*_fail (46, the operator / compound / method / fn-item / folded-literal battery), +pass opdiag_bool_bitwise_blanket_admit.
#                ALL 13603 -> 13611 (+8), NOIMPORTED 9043 -> 9051 (+8), TIERCOMMIT 118 -> 117 (-1) — squeue int_literal_ref_arg_trait_method_refused, int_literal_operator_generic_self_refused, float_range_refused closed, int_literal_operator_output_method_admitted narrowed, int_literal_operator_open_output_operand_refused and float_range_pattern_refused opened: +pass the three closed rows, int_literal_ref_arg_method_admit, int_literal_operator_generic_self_admit, float_range_value_admit; +fail int_literal_operator_output_method_e0282_fail, int_literal_operator_generic_self_no_impl_fail, float_range_iterate_fail, float_range_mixed_bounds_fail; -fail core_4_adv_float_range_unsupported (now the float_range_pattern_refused row); squeue rows 15 -> 14.
#                ALL 13611 -> 13619 (+8), NOIMPORTED 9051 -> 9059 (+8), TIERCOMMIT 117 -> 113 (-4) — squeue box_dst_shadowed_local_drop_run, box_dst_field_move_out_refused, dst_field_closure_capture_whole_refused, closure_dyn_receiver_capture_whole_ref_refused closed: +pass the four, box_dst_shadowed_drop_admit, box_dst_field_move_admit, dst_field_closure_capture_admit; +fail box_dst_field_{use_after_move,move_in_loop,drop_type_move}_fail, box_dst_partially_moved_borrow_fail, box_dst_closure_capture_owner_assign_fail.
#                ALL 13619 -> 13625 (+6), NOIMPORTED 9059 -> 9065 (+6), TIERCOMMIT 113 -> 111 (-2) — squeue const_ref_borrow_not_promoted_refused, range_index_temp_extension_refused, static_generic_fn_item_init_refused closed (pass), row const_enum_value_borrow_not_promoted_refused opened: +pass const_ref_promotion_admit, temp_extension_place_chain_admit, static_generic_fn_item_admit; +fail temp_extension_fn_arg_not_extended_fail, temp_extension_assign_not_extended_fail.
#                ALL 13625 -> 13630 (+5), NOIMPORTED 9065 -> 9070 (+5), TIERCOMMIT 111 -> 111 — ADR 0048 R21 (`between`): +pass source_op_between; +fail source_op_between_{arity,bound_type}, source_op_pair_between_{arity,bound_type}.
#                ALL 13630 -> 13643 (+13), NOIMPORTED 9070 -> 9083 (+13), TIERCOMMIT 111 -> 111 — squeue ge_token_after_type_args_refused, float_range_pattern_refused, str_ref_as_ref_str_refused closed (fixtures moved to pass/, net 0; fail/float_pattern -> pass/ and spec pat_diag_1__float-* fail -> pass, net 0): +pass ge_token_split_admit, float_pattern_admit, as_ref_family_admit; +fail float_pattern_nonexhaustive_fail, float_range_pattern_{empty,empty_excl,int_scrutinee,suffix}_fail, as_mut_shared_ref_fail, borrow_ref_string_str_fail; +squeue rows const_generic_unit_struct_value_refused, borrow_identity_ref_impls_refused, into_boxed_slice_missing_refused (3 new, 3 closed: squeue rows 8 -> 8).
#                ALL 13643 -> 13645 (+2), NOIMPORTED 9083 -> 9085 (+2), TIERCOMMIT 111 -> 110 (-1) — squeue nested_impl_trait_two_holes_refused closed (fixture moved to pass/, net 0): +pass nested_impl_trait_holes_admit; +fail nested_impl_trait_hole_mismatch_fail; squeue rows 8 -> 7.
#                ALL 13645 -> 13650 (+5), NOIMPORTED 9085 -> 9090 (+5), TIERCOMMIT 110 -> 109 (-1) — squeue int_literal_operator_output_method_admitted, int_literal_operator_open_output_operand_refused closed, row int_literal_operator_open_output_shift_assign_count_refused opened: +pass int_literal_operator_open_output_operand_refused, int_literal_operator_open_output_admit; +fail int_literal_operator_output_method_admitted, int_literal_operator_open_output_{neg,typed_let,moved}_fail; -2 +1 open fixtures (the squeue row tests 7 -> 6).
#                ALL 13650 -> 13651 (+1), NOIMPORTED 9090 -> 9091 (+1), TIERCOMMIT 109 -> 109 (+0) — deem ADR 0048 R21 (OQ59): +pass memoria_map_between, over c569f2c02.
#                ALL 13651 -> 13665 (+14), NOIMPORTED 9091 -> 9105 (+14), TIERCOMMIT 109 -> 107 (-2) — squeue borrow_identity_ref_impls_refused, into_boxed_slice_missing_refused, const_generic_unit_struct_value_refused closed (fixtures moved to pass/, net 0): +pass borrow_identity_family_admit, into_boxed_slice_family_admit, const_generic_ctor_inferred_admit, ops_operator_without_import_admit, default_body_type_param_not_shadowed_admit; +fail borrow_not_in_prelude_fail, borrow_blanket_shadows_inherent_fail, const_generic_unit_uninferred_fail, into_boxed_slice_moves_fail, ops_impl_trait_without_import_fail, ops_deref_method_without_import_fail, ops_trait_method_without_import_admitted (the row opened and closed in this round), bound_trait_out_of_scope_fail; +open boxed_str_method_refused; squeue rows 6 -> 4.
#                ALL 13665 -> 13690 (+25), NOIMPORTED 9105 -> 9130 (+25), TIERCOMMIT 107 -> 130 (+23) — three serial gates split into lt-scheduled tests (one_scheduler_lint): +18 logos_09_bench_compiles_<kind>_<b> and +5 logos_09_emit_mlir_determinism_run_<k> (tier_commit), logos_09_layout_engine_agreement -> _scan/_census/_run (tier_full, +2).
#                ALL 13690 -> 13694 (+4), NOIMPORTED 9130 -> 9134 (+4), TIERCOMMIT 130 -> 130 (+0) — squeue const_enum_value_borrow_not_promoted_refused closed (fixture moved to pass/, net 0), row some_ref_into_option_dyn_let_refused opened: +pass const_promote_value_kinds_admit; +fail const_promote_own_drop_enum_fail, const_promote_drop_payload_fail; +squeue some_ref_into_option_dyn_let_refused; squeue rows 4 -> 4. Over b8ac1eba9 (13690/9130/130).
#                ALL 13694 -> 13708 (+14), NOIMPORTED 9134 -> 9148 (+14), TIERCOMMIT 130 -> 133 (+3) — squeue int_literal_operator_open_output_shift_assign_count_refused, boxed_str_method_refused closed (fixtures moved to pass/, net 0): +pass shift_count_any_integer_admit, boxed_slice_method_autoderef_admit; +fail shift_count_non_integer_fail, shift_bound_non_integer_count_fail, shift_method_literal_count_chain_fail, shift_method_literal_count_output_mismatch_fail, shift_count_trait_private_fail, boxed_str_impl_not_on_str_fail, boxed_slice_deref_sort_immutable_fail; +squeue where_clause_concrete_self_operator_refused, operator_ref_operand_impls_refused, boxed_str_clone_from_impls_refused, foreign_type_inherent_impl_admitted, ref_str_impl_by_value_self_refused.
#                ALL 13708 -> 13722 (+14), NOIMPORTED 9148 -> 9162 (+14), TIERCOMMIT 133 -> 137 (+4) — ADR 0055 R0: +lint logos_00_fat_kind_lint; +gate logos_31_box_exhaustive_{smoke,full,refuse}; squeue box_slice_eq_compares_pointers opened and closed (fixture moved to pass/, net 0); +squeue slice_compare_mixed_rhs_refused, generic_unsized_ref_eq_refused, byte_string_literal_slice_let_refused; +pass box_slice_eq_compares_pointers, slice_compare_elementwise_admit; +fail slice_compare_no_partialeq_fail, slice_compare_box_no_partialeq_fail, slice_compare_box_vs_ref_fail, slice_compare_generic_no_bound_fail, dst_compare_no_impl_fail.
#                ALL 13722 -> 13727 (+5), NOIMPORTED 9162 -> 9167 (+5), TIERCOMMIT 137 -> 138 (+1) — ADR 0055 R2a: +pass a55_r2a_box_struct_coercions, a55_r2a_partial_spec_impl_param, a55_r2a_unsized_place_match_and_cast; +fail a55_r2a_box_reassign_while_content_borrowed_fail; squeue box_closure_ref_as_dyn_fn_ice opened (+its row, tier_commit).
#                ALL 13727 -> 13729 (+2), NOIMPORTED 9167 -> 9169 (+2), TIERCOMMIT 138 unchanged — ADR 0055 logos_31 invalidation axis: +pass box_nested_dst_disjoint_field_write; +fail box_nested_dst_inner_reassign_fail.
#                ALL 13729 -> 13730 (+1), NOIMPORTED 9169 -> 9170 (+1), TIERCOMMIT 138 unchanged — ADR 0055 R1: +pass a55_r1_struct_tail_meta.
#                ALL 13730 -> 13732 (+2), NOIMPORTED 9170 -> 9172 (+2), TIERCOMMIT 138 -> 140 (+2) — ADR 0055 R1: +squeue generic_unsized_slice_ret_ref_index_refused, trait_default_mut_self_ret_dyn_impl_refused.
#                ALL 13732 -> 13732 (+0), NOIMPORTED 9172 -> 9172 (+0), TIERCOMMIT 140 -> 139 (-1) — ADR 0055 R3: squeue generic_unsized_slice_ret_ref_index_refused closed (fixture moved to pass/, net 0).
#                ALL 13732 -> 13737 (+5), NOIMPORTED 9172 -> 9177 (+5), TIERCOMMIT 139 -> 141 (+2) — ADR 0056 G0: +gate logos_32_alloc_exhaustive_{smoke,full,refuse}; +squeue struct_ref_field_niche_unused_run, zst_argument_passed_as_ptr_ir (their rows, tier_commit).
#                ALL 13737 -> 13742 (+5), NOIMPORTED 9177 -> 9182 (+5), TIERCOMMIT 141 -> 142 (+1) — ADR 0056 R1: +pass alloc_layout_allocator_api, alloc_system_global_api, alloc_handle_alloc_error_abort, crate_inner_attr_after_package; +squeue dyn_box_self_receiver_call_crash_run.
#                ALL 13742 -> 13743 (+1), NOIMPORTED 9182 -> 9183 (+1), TIERCOMMIT 142 -> 143 (+1) — ADR 0054 follow-up XDEF: +squeue array_len_imported_const_ice.
#                ALL 13743 -> 13748 (+5), NOIMPORTED 9183 -> 9188 (+5), TIERCOMMIT 143 -> 145 (+2) — ADR 0056 R2a: +pass alloc_global_overaligned, attr_linkage_stdlib_shims_admit; +fail attr_linkage_user_package_fail; +squeue layout_of_dyn_type_argument_refused, const_generic_dyn_raw_deref_arg_ice.
#                ALL 13748 -> 13755 (+7), NOIMPORTED 9188 -> 9195 (+7), TIERCOMMIT 145 -> 149 (+4) — ADR 0057 G0: +gate logos_28_probe_exhaustive_rcv_{smoke,full,refuse}; +squeue generic_rc_self_receiver_refused, generic_ref_box_self_receiver_crash_run, invalid_self_type_admitted, pin_rc_self_field_read_refused.
#                ALL 13755 -> 13756 (+1), NOIMPORTED 9195 -> 9196 (+1), TIERCOMMIT 149 -> 149 (+0) — ADR 0057 R1: squeue dyn_box_self_receiver_call_crash_run closed (fixture moved to pass/, net 0); +squeue pin_box_unsize_coercion_refused.
#                ALL 13756 -> 13756 (+0), NOIMPORTED 9196 -> 9196 (+0), TIERCOMMIT 149 -> 147 (-2) — ADR 0057 R1, the bound arm: squeue generic_ref_box_self_receiver_crash_run, generic_rc_self_receiver_refused closed (fixtures moved to pass/, net 0).
#                ALL 13756 -> 13762 (+6), NOIMPORTED 9196 -> 9202 (+6), TIERCOMMIT 147 -> 150 (+3) — ADR 0058 G0: +gate logos_33_opaque_exhaustive_{smoke,full,refuse}; +squeue tait_hidden_type_visible_admitted, tait_unconstrained_or_disagreeing_admitted, vec_into_iter_not_debug_not_send (their rows, tier_commit).
#                ALL 13762 -> 13763 (+1), NOIMPORTED 9202 -> 9203 (+1), TIERCOMMIT 150 -> 151 (+1) — ADR 0056 R2b: +ir snapshot logos_07_ir_snapshot_heap_shim_elision.
#                ALL 13763 -> 13782 (+19), NOIMPORTED 9203 -> 9222 (+19), TIERCOMMIT 151 -> 149 (-2) — ADR 0058 R1: squeue tait_hidden_type_visible_admitted, tait_unconstrained_or_disagreeing_admitted closed (fixtures moved to fail/); +fail tait_hidden_named_refused, tait_use_after_move_refused, tait_unconstrained_refused, tait_nondefining_concrete_arg_refused, tait_nondefining_repeated_param_refused, tait_item_does_not_constrain_refused, tait_recursive_use_does_not_constrain_refused, tait_let_return_disagree_refused, tait_let_binding_opaque_refused, tait_hidden_bound_refused, taitg_defs_differ_refused, tait_cycle_refused, rpit_cycle_refused, rpit_box_cycle_refused; +pass tait_let_defines, taitg_two_defs_agree, tait_nested_return, tait_closure_hidden, rpit_box_dyn_recursion.
#                ALL 13782 -> 13789 (+7), NOIMPORTED 9222 -> 9229 (+7), TIERCOMMIT 149 -> 150 (+1) — ADR 0056 R2c: +5 fail fixtures attr_global_allocator_{two,on_fn,on_const,malformed,block_local}_fail (unsupported_fail renamed not_globalalloc_fail), +pass alloc_global_allocator_counting, +gate logos_09_global_allocator_graph (tier_commit).
#                ALL 13789 -> 13790 (+1), NOIMPORTED 9229 -> 9230 (+1), TIERCOMMIT 150 -> 150 (+0) — ADR 0056 R2c block-local: fail attr_global_allocator_block_local_fail -> pass alloc_global_allocator_block_local, +fail attr_global_allocator_block_local_fn_fail.
#                ALL 13790 -> 13792 (+2), NOIMPORTED 9230 -> 9232 (+2), TIERCOMMIT 150 -> 150 (+0) — ADR 0056 R2c cfg/backstop: +pass alloc_global_allocator_cfg, +fail attr_global_allocator_metaprog_fail.
#                ALL 13792 -> 13793 (+1), NOIMPORTED 9232 -> 9233 (+1), TIERCOMMIT 150 -> 152 (+2) — ADR 0056 R2c: +squeue rows block_local_unsafe_fn_refused, global_allocator_from_expansion_refused (logos_00_squeue_, tier_commit); -fail attr_global_allocator_metaprog_fail (its program is the second row's).
#                ALL 13793 -> 13797 (+4), NOIMPORTED 9233 -> 9237 (+4) — deem ADR 0048 R22: +pass memoria_map_struct_key, memoria_derive_row_key; +fail canon_struct_key_order_fail, derive_row_key_enum_fields_fail.
#                ALL 13797 -> 13800 (+3), NOIMPORTED 9237 -> 9240 (+3), TIERCOMMIT 152 -> 152 (+0) — derive-once: derive_once_deem_container, derive_once_deem_container_all, derive_once_two_containers.
#                ALL 13800 -> 13807 (+7), NOIMPORTED 9240 -> 9247 (+7), TIERCOMMIT 152 -> 152 (+0) — trait-static Self inference: trait_static_self_inferred_arg_positions, trait_static_self_inferred_more_positions, trait_static_self_inferred_generic_trait, ctor_closure_args_expect_formal, derive_once_after_item_metacall; +fail trait_static_self_never_fixed_fail, trait_static_self_solved_unimplemented_fail.
#                merge of main fe871693b: main +10/+10/+2 since ce50d61f3 over deem 13818/9258/152.
#                ALL 13828 -> 13833 (+5), NOIMPORTED 9268 -> 9273 (+5), TIERCOMMIT 154 -> 156 (+2) — type_decl_kind: +pass metaprog_type_decl_kind, wql_imported_enum_struct_column_e2e, wql_alias_and_ordering_column_e2e; +squeue rows wql_generic_alias_column_as_int, std_enum_derives_missing.
#                ALL 13833 -> 13834 (+1), NOIMPORTED 9273 -> 9274 (+1), TIERCOMMIT 156 -> 156 (+0) — ADR 0055 R2b: +pass r2b_dst_user_drop (rebased onto 64a9be0e4 at 13833/9273/156).
#                ALL 13834 -> 13838 (+4), NOIMPORTED 9274 -> 9278 (+4), TIERCOMMIT 156 -> 159 (+3) — ADR 0056 R3: +pass zst_argument_ignored_at_abi (squeue zst_argument_passed_as_ptr_ir closed, -1); +squeue box_deref_move_frees_at_the_move, method_where_impl_param_outlives_admitted, box_deref_reinit_after_move_refused, generic_method_on_impl_with_fixed_self_arg_refused (on 13834/9274/156).
#                ALL 13847 -> 13858 (+11), NOIMPORTED 9287 -> 9298 (+11), TIERCOMMIT 162 -> 163 (+1) — outlives bounds on inherited parameters: +fail method_where_impl_param_outlives_fail (squeue method_where_impl_param_outlives_admitted closed, -1) and 8 impl_param_* / impl_self_* fails, +pass impl_param_outlives_admit; bc_ltbndenv_byval_no_bound fail -> pass and imported nll/ty-param-closure-approximate-lower-bound fail -> pass (rustc admits both); +squeue trait_method_outlives_at_generic_dispatch_admitted, trait_default_generic_impl_nongeneric_self_refused (on 13847/9287/162).
#                ALL 13868 -> 13881 (+13), NOIMPORTED 9308 -> 9321 (+13), TIERCOMMIT 164 -> 167 (+3) — a trait method's outlives bounds: +fail trait_method_outlives_at_generic_dispatch_fail (squeue trait_method_outlives_at_generic_dispatch_admitted closed, -1) and 8 trait_*_outlives_* fails, +pass trait_method_outlives_admit; +squeue dyn_object_lifetime_lost_at_trait_method_outlives_admitted, call_outlives_binder_fixed_by_result_use_admitted, call_outlives_binder_fixed_by_result_use_refused, tparam_path_call_by_value_self_refused (on 13868/9308/164).
#                ALL 13881 -> 13926 (+45), NOIMPORTED 9321 -> 9366 (+45), TIERCOMMIT 167 -> 166 (-1) — ADR 0055 R2c: +pass a55_r2c_* (36) and a55_r2c_local_reinit, +fail a55_r2c_*_fail (7); squeue box_deref_move_frees_at_the_move, box_deref_reinit_after_move_refused closed (fixtures moved to pass/); +squeue closure_once_body_moved_capture_leaks.
#                ALL 13926 -> 13946 (+20), NOIMPORTED 9366 -> 9386 (+20), TIERCOMMIT 166 -> 166 (+0) — ADR 0059 R1a (rebased onto 80735c158 at 13926/9366/166): +13 pass (metaprog_typeh_{navigate,param,has_trait,visibility,target_params,container_params}, R0 mp_bridge_{alias_handles,generic_fields,enum_payloads,has_trait_candidates,target_param}, metaprog_has_impl_disagrees_with_has_trait and wql_generic_alias_column_as_int from closed squeue rows), +7 fail (metaprog_typeh_{unknown_name,param_size,unsized_size}_fail, R0 mp_bridge_{unknown_name,param_size,unsized_size,generic_alias}_fail); squeue -2 closed +1 metaprog_type_named_generic_alias_instance_refused; +lint logos_00_type_kind_constants_lint (tier_commit).
#                ALL 13946 -> 13947 (+1), NOIMPORTED 9386 -> 9387 (+1), TIERCOMMIT 166 -> 166 (+0) — ADR 0059 R1a ref_pointee of a fat reference: +pass metaprog_typeh_dyn_ref.
#                ALL 13953 -> 13955 (+2), NOIMPORTED 9393 -> 9395 (+2), TIERCOMMIT 166 -> 166 (+0) — ADR 0059 R1b type_of_node (rebased onto 43da6396a at 13953/9393/166, the handler-callee fix's +6 fail): +pass metaprog_type_of_node, +fail metaprog_type_of_node_not_type_fail.
#                ALL 13843 -> 13844 (+1), NOIMPORTED 9283 -> 9284 (+1), TIERCOMMIT 159 -> 160 (+1) — ADR 0059 G: +lint logos_00_mp_spelling_parse_census (pinned 578).
#                ALL 13844 -> 13845 (+1), NOIMPORTED 9284 -> 9285 (+1), TIERCOMMIT 160 -> 161 (+1) — ADR 0059 R0: +squeue canon_private_alias_key_refused (closed by R4).
#                merge of main 6887c88a7 into deem: main 13868/9308/164 + deem +5/+5/+2 (pass canon_alias_key_ordered, meta_kind_pointer_sized, derive_default_field_defaults; lint logos_00_mp_spelling_parse_census; squeue canon_private_alias_key_refused).
#                merge of main 80735c158 into deem: main 13926/9366/166 + deem +5/+5/+2 (pass canon_alias_key_ordered, meta_kind_pointer_sized, derive_default_field_defaults; lint logos_00_mp_spelling_parse_census; squeue canon_private_alias_key_refused).
#                merge of main 3f37164ef into deem: main 13947/9387/166 + deem +5/+5/+2 (pass canon_alias_key_ordered, meta_kind_pointer_sized, derive_default_field_defaults; lint logos_00_mp_spelling_parse_census; squeue canon_private_alias_key_refused).
#                ALL 13952 -> 13953 (+1), NOIMPORTED 9392 -> 9393 (+1), TIERCOMMIT 168 -> 168 (+0) — ADR 0059 R6: +pass derive_graph_source_alias_fields.
#                merge of main 4de586675 into deem: main 13955/9395/166 + deem +6/+6/+2 (pass canon_alias_key_ordered, meta_kind_pointer_sized, derive_default_field_defaults, derive_graph_source_alias_fields; lint logos_00_mp_spelling_parse_census; squeue canon_private_alias_key_refused).
#                ALL 13961 -> 13968 (+7), NOIMPORTED 9401 -> 9408 (+7), TIERCOMMIT 168 -> 168 (+0) — ADR 0059 R2 #ty / literal antiquotes: +pass quote_item_typeh_splice, quote_item_lit_antiquote; +fail quote_typeh_{unspellable,expr_position,private_third_pkg,param_undeclared,param_antiquoted}_fail.
#                ALL 13968 -> 13971 (+3), NOIMPORTED 9408 -> 9411 (+3), TIERCOMMIT 168 -> 168 (+0) — ADR 0059 R2 Writ value antiquotes: +pass quote_item_writ_antiquote; +fail quote_writ_vec_value_fail, writ_antiquote_outside_quote_fail.
#                ALL 13971 -> 13973 (+2), NOIMPORTED 9411 -> 9413 (+2), TIERCOMMIT 168 -> 168 (+0) — ADR 0059 R2 (A) Writ scalar hash by canonical spelling: +pass writ_hash_canonical_spelling, writ_neg_int_value.
#                ALL 13973 -> 13975 (+2), NOIMPORTED 9413 -> 9415 (+2), TIERCOMMIT 168 -> 169 (+1) — ADR 0059 R4 D5a family home: +pass canon_private_alias_key (squeue row canon_private_alias_key_refused closed); squeue 37 -> 38 (+canon_foreign_pub_key_misqualified, canon_foreign_private_key_admitted).
#                ALL 13975 -> 13977 (+2), NOIMPORTED 9415 -> 9417 (+2), TIERCOMMIT 169 -> 170 (+1) — ADR 0059 R6 derive_hash by discriminant: +pass derive_hash_discriminant; squeue 38 -> 39 (+let_trait_static_return_not_inferred_from_use).
#                ALL 13977 -> 13981 (+4), NOIMPORTED 9417 -> 9421 (+4), TIERCOMMIT 170 -> 168 (-2) — (rebased onto 5e519b517 at 13977/9417/170) the borrow checker's type test at a call: +fail tparam_region_bound_for_static_bound_fail, call_outlives_binder_fixed_by_result_use_fail, call_outlives_binder_trait_path_fail; +pass tparam_outlives_call_admit, tparam_outlives_covariant_arg_admit, a47_r8_return_param_same_region_admit; squeue call_outlives_binder_fixed_by_result_use_admitted and _refused closed (-2).
#                ALL 13981 -> 13990 (+9), NOIMPORTED 9421 -> 9430 (+9), TIERCOMMIT 168 -> 169 (+1) — the type test from a closure body to its parent: +fail tparam_outlives_closure_{return,method,nested,capture,param,no_capture}_fail, tparam_outlives_method_autoref_fail; +pass tparam_outlives_closure_admit; +squeue closure_loan_through_fn_bound_result_admitted (tier 1).
#                ALL 13990 -> 13997 (+7), NOIMPORTED 9430 -> 9437 (+7), TIERCOMMIT 169 -> 170 (+1) — (rebased onto 48c6d4e89 at 13990/9430/169) ADR 0059 R2b TypeH repetition: +pass quote_item_typeh_repeat, quote_item_typeh_repeat_nested, quote_expr_typeh_repeat; +fail quote_typeh_repeat_{expr,ident}_position_fail, quote_expr_typeh_repeat_expr_position_fail; +squeue quote_repeat_cursor_length_mismatch_unchecked (tier 2, a tier_commit row: the +1).
#                ALL 13975 -> 13983 (+8), NOIMPORTED 9415 -> 9423 (+8), TIERCOMMIT 169 -> 169 (+0) — ADR 0059 R3a step 1 (container entry types and codec resolve at the declaration): +pass canon_row_tuple_str_key; +fail canon_foreign_private_key_fail (squeue row canon_foreign_private_key_admitted closed), canon_entry_unknown_type_fail, canon_entry_qualified_private_fail, canon_entry_generic_undeclared_fail, canon_codec_unknown_type_fail, canon_row_tuple_value_position_fail, canon_row_tuple_nested_fail; squeue 38 -> 38 (-canon_foreign_private_key_admitted, +metaprog_type_named_ignores_privacy).
#                ALL 14009 -> 14012 (+3), NOIMPORTED 9449 -> 9452 (+3), TIERCOMMIT 169 -> 171 (+2) — ADR 0059 R6 derive_row_key typed decode locals: +pass derive_row_key_typed_decode; squeue 38 -> 40 (+tparam_static_call_moves_mut_ref_arg, +tparam_static_call_impl_chosen_by_arg_type).
#                ALL 14012 -> 14013 (+1), NOIMPORTED 9452 -> 9453 (+1), TIERCOMMIT 171 -> 171 (+0) — ADR 0059 D2 `(T)` is T in type_named: +pass metaprog_typeh_named_paren.
#                ALL 14013 -> 14039 (+26), NOIMPORTED 9453 -> 9479 (+26), TIERCOMMIT 171 -> 171 (+0) — (rebased onto 229e0999d at 14013/9453/171) a type parameter is rigid inside type arguments: +fail tparam_rigid_{return,tail,let,callarg,methodarg,fieldinit,assign,fieldassign,match,if,vec,box,result,user,nested,vecopt,refopt,arropt,tupopt,otherparam,proj,projvec}_fail (22); +pass tparam_rigid_admits, tparam_rigid_controls, tparam_rigid_proj_admits, default_method_body_annotation_shadow; squeue tparam_not_rigid_in_type_args_at_return added and closed in the same commit (+0).
#                ALL 14039 -> 14040 (+1), NOIMPORTED 9479 -> 9480 (+1), TIERCOMMIT 171 -> 172 (+1) — +squeue let_generic_call_inferred_from_return_refused (tier 3, a tier_commit row: the +1); squeue 40 -> 41.
#                ALL 14040 -> 14053 (+13), NOIMPORTED 9480 -> 9493 (+13), TIERCOMMIT 172 -> 173 (+1) — (rebased onto ea5b9f6a2 at 14040/9480/172) a closure passed for `F: Fn*(..) -> &'x T` is a source at 'x: +fail closure_loan_fn_bound_{fnmut,fnonce,where,ref,method,impl_lifetime,nested,option,block_local,let_closure}_fail, +fail closure_loan_fn_bound_fn_fail (squeue row closure_loan_through_fn_bound_result_admitted moved), +pass closure_loan_fn_bound_admit; squeue 41 -> 42 (-1 closed, +2 tier-3 rows closure_value_origins_coarse_through_fn_bound_refused, fn_bound_hrtb_call_result_region_refused).
#                ALL 14053 -> 14054 (+1), NOIMPORTED 9493 -> 9494 (+1), TIERCOMMIT 173 -> 173 (+0) — tuple trait impls by arity (Rust parity; merged over main 4c1ac1e04 at 14053/9493/173): +pass tuple_trait_impls_by_arity.
#                ALL 14054 -> 14079 (+25), NOIMPORTED 9494 -> 9519 (+25), TIERCOMMIT 173 -> 170 (-3) — trait static call Self: +pass 22 (17 trait_static_self_* battery, trait_static_self_clone_closure_by_path, trait_static_self_let_and_field_t_m_noimpl_arg, 3 closed rows), +fail 6 trait_static_self_*_fail; squeue 41 -> 38 (-let_trait_static_return_not_inferred_from_use, -tparam_static_call_impl_chosen_by_arg_type, -tparam_static_call_moves_mut_ref_arg: tier_commit rows, the -3).
#                ALL 14079 -> 14087 (+8), NOIMPORTED 9519 -> 9527 (+8), TIERCOMMIT 170 -> 169 (-1) — ADR 0059 R1c type_named / has_impl through the round's sema (f0b3b4163; history line added after landing): +pass mp_type_named_scopes, 7 new fail fixtures, 2 squeue rows closed, +squeue metaprog_legacy_name_queries_ignore_scope; squeue 39 -> 38.
#                ALL 14087 -> 14090 (+3), NOIMPORTED 9527 -> 9530 (+3), TIERCOMMIT 169 -> 169 (+0) — ADR 0059 TypeH kind(str) is TYPE_KIND_STR and `[T]`'s element is T: +pass metaprog_typeh_kind_str; +fail metaprog_typeh_slice_len_fail, metaprog_typeh_str_elem_fail.
#                ALL 14090 -> 14091 (+1), NOIMPORTED 9530 -> 9531 (+1), TIERCOMMIT 169 -> 169 (+0) — (merged over main ba939c648 at 14090/9530/169) ADR 0059 R4a Canon key class from the key's handle: +pass canon_alias_key_class.
#                ALL 14091 -> 14091 (+0), NOIMPORTED 9531 -> 9531 (+0), TIERCOMMIT 169 -> 168 (-1) — ADR 0059 R1c step 3, legacy name queries through the resolver: squeue row metaprog_legacy_name_queries_ignore_scope (tier 2, a tier_commit row) closed into fail/metaprog_legacy_name_query_scope_fail.
#                ALL 14091 -> 14092 (+1), NOIMPORTED 9531 -> 9532 (+1), TIERCOMMIT 168 -> 169 (+1) — +squeue metaprog_type_named_in_metacall_refused (tier 3): type_named of a non-builtin type inside a metacall has no type oracle.
#                ALL 14092 -> 14094 (+2), NOIMPORTED 9532 -> 9534 (+2), TIERCOMMIT 169 -> 169 (+0) — ADR 0059 R4b X: entry column text written from the resolved type: +pass canon_alias_tuple_str_key, +fail canon_entry_tuple_alias_nominal_fail.
#                ALL 14094 -> 14095 (+1), NOIMPORTED 9534 -> 9535 (+1), TIERCOMMIT 169 -> 169 (+0) — (merged over main d0c2986d4 at 14094/9534/169) ADR 0059 R4b: +pass canon_noncanonical_col_refused (Canon column-type vocabulary is_canonical_col_ty; non-canonical column refused on a runtime path)
#                ALL 14095 -> 14096 (+1), NOIMPORTED 9535 -> 9536 (+1), TIERCOMMIT 169 -> 169 (+0) — +pass canon_one_tuple_key (a one-element tuple key, as Rust; ord_row_key took len >= 2)
#                ALL 14096 -> 14097 (+1), NOIMPORTED 9536 -> 9537 (+1), TIERCOMMIT 169 -> 169 (+0) — ADR 0059 R3b: +pass metaprog_source_rels_doc (a source type's relations as a document of TypeH).
#                ALL 14097 -> 14098 (+1), NOIMPORTED 9537 -> 9538 (+1), TIERCOMMIT 169 -> 169 (+0) — ADR 0060 R1: +pass writ_type_doc_fields (`<type:T>` lowers to its document, read through TypeDoc).
#                ALL 14098 -> 14099 (+1), NOIMPORTED 9538 -> 9539 (+1), TIERCOMMIT 169 -> 169 (+0) — ADR 0060 R2: +pass writ_type_doc_compile_eq_run (type_doc(h) at compile time equals the <type:T> document at run time).
#                ALL 14096 -> 14098 (+2), NOIMPORTED 9536 -> 9538 (+2), TIERCOMMIT 169 -> 168 (-1) — (merged over main origin/main at 14098/9538/168) squeue quote_repeat_cursor_length_mismatch_unchecked closed (-1 squeue, +fail quote_repeat_cursor_length_mismatch_fail, _long_first_fail, quote_expr_repeat_cursor_length_mismatch_fail)
#                ALL 14100 -> 14103 (+3), NOIMPORTED 9540 -> 9543 (+3), TIERCOMMIT 168 -> 167 (-1) — quote item-list position repeats: +pass quote_item_list_position_repeats, quote_trait_item_repeat, quote_extern_item_repeat, quote_enum_variant_repeat, +peg_spread_refusals; -3 squeue closed, +1 squeue quote_item_fn_where_clause_refused
#                ALL 14099 -> 14104 (+5), NOIMPORTED 9539 -> 9544 (+5), TIERCOMMIT 169 -> 167 (-2) — (merged over main 19b6295a4 at 14099/9539/169) deem over eeeeb2c32: repeat-cursor length (+2/+2/-1) and item-list position repeats (+3/+3/-1)
#                ALL 14104 -> 14105 (+1), NOIMPORTED 9544 -> 9545 (+1), TIERCOMMIT 167 -> 167 (+0) — ADR 0060 U1: +pass writ_type_doc_row_tuple (`<type:(str, i64)>` admitted by the column rule).
#                ALL 14105 -> 14107 (+2), NOIMPORTED 9545 -> 9547 (+2), TIERCOMMIT 167 -> 167 (+0) — ADR 0060 U1/Q5 slot class: +pass writ_type_slot_const_and_path, +fail writ_type_slot_path_unknown_fail.
#                ALL 14107 -> 14108 (+1), NOIMPORTED 9547 -> 9548 (+1), TIERCOMMIT 167 -> 167 (+0) — ADR 0060 Q4: +pass container_decl_named_imported (an imported container's record).
#                ALL 14108 -> 14110 (+2), NOIMPORTED 9548 -> 9550 (+2), TIERCOMMIT 167 -> 167 (+0) — ADR 0060 cfg_slot_type: +pass metaprog_cfg_slot_type, +fail metaprog_cfg_slot_type_unknown_fail.
REGISTRY-ALL         14110
REGISTRY-NOIMPORTED  9550
REGISTRY-TIERCOMMIT  167
RENAMED-FIXTURE  tests/imported/fail/regions/regions-creating-enums.logos  tests/imported/pass/regions/regions-creating-enums.logos: `&Ast::Num(3i64)` (no Box in the imported shape) is a promoted constant once const promotion takes enum values; rustc 1.98.1 compiles it, exit 0
RENAMED-FIXTURE  tests/imported/admit/regions/outlives-with-missing.logos  tests/imported/fail/regions/outlives-with-missing.logos  2026-09-13f: the bc_admits row it carried (lifereg.R17) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the undeclared where SUBJECT refused as an unknown type
RENAMED-FIXTURE  tests/imported/admit/lifetimes/constructor-lifetime-early-binding-error.logos  tests/imported/fail/lifetimes/constructor-lifetime-early-binding-error.logos  2026-09-13f: the bc_admits row it carried (lifereg.R17) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning a constructor turbofish's lifetime-argument count
RENAMED-FIXTURE  tests/imported/admit/nll/trait-associated-constant.logos  tests/imported/fail/nll/trait-associated-constant.logos  2026-09-13f: the bc_admits row it carried (nllmoves.R18) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning an associated const's regions against the trait's
RENAMED-FIXTURE  tests/imported/admit/nll/type-check-pointer-coercions.logos  tests/imported/fail/nll/type-check-pointer-coercions.logos  2026-09-14b: the bc_admits row it carried (nllmoves.R14) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning a reference-to-raw-pointer coercion's pointee variance at a return
RENAMED-FIXTURE  tests/imported/admit/borrowck/borrowck-loan-vec-content.logos  tests/imported/fail/borrowck/borrowck-loan-vec-content.logos  2026-09-14b: the bc_admits row it carried (bck.B) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning a Vec index store under a live element loan
RENAMED-FIXTURE  tests/imported/admit/nll/type-check-pointer-comparisons.logos  tests/imported/fail/nll/type-check-pointer-comparisons.logos  2026-09-14f: the bc_admits row it carried (nllmoves.R2) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning a pointer comparison's invariant regions
RENAMED-FIXTURE  tests/imported/admit/regions/regions-creating-enums3.logos  tests/imported/fail/regions/regions-creating-enums3.logos  2026-09-14d: the bc_admits row it carried (lifereg.NEW-N1) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning an enum literal whose binder is offered two regions
RENAMED-FIXTURE  tests/imported/admit/regions/regions-glb-free-free--glb-free-free.logos  tests/imported/fail/regions/regions-glb-free-free--glb-free-free.logos  2026-09-14d: the bc_admits row it carried (lifereg.NEW-R19) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning a struct literal whose binder is offered a named and an elided region
# 2026-08-23 (#120 — THE 15th KIND OF GATE LIE, and the one that shipped `ud2`.
# `poisoned_fns` demotes a function to a trap stub when mono cannot instantiate
# something it needs. Inside a metaprog round that is EXPECTED — the round is
# superseded and its object discarded, and mono_scan's own message says so.
# Surviving into the FINAL emission it is neither: MEASURED, `a.and::<i64>(b)`
# binds the method-level tparam to the wrong slot, `main` itself is demoted,
# `logosc: wrote …`, rc 0, and the linked binary dies rc 132 with ZERO
# destructor calls. Every pass fixture asserts an exit code, so a compile that
# replaces `main` with a trap and exits 0 is invisible BY CONSTRUCTION — #103's
# argument one layer up, and routed through #103's SAME sink so one mechanism
# enforces both.
#   src/compiler/mlir_gen_impl.hpp  trap_demotion_check() (new report)
#   src/compiler/mlir_gen.cpp       both trap-emission sites call it
#   tests/logos/fail/mono_trap_stub_final_round_fail.logos   (+ .expected; a new witness
#: the first, `a.and::<i64>(b)`, compiles since c16bc0f9d and is
#     tests/logos/pass/mono_trap_stub_turbofish_slot_admitted.logos)
#   tests/logos/pass/mono_trap_stub_final_round_ctl.logos    (+ .expected)
# CONTROL REVERT: without the check, `logosc: wrote` and rc 0 return; restored,
# md5 asserted equal, refusal rc 1 with no object.
#
# ⚠ AND A LEDGER ROW RETIRED ITSELF, WHICH IS THE POINT OF LEDGERS.
# `tests/logos/type_apply_trap.ledger` had recorded this exact defect months ago
# as `apply_nongeneric | 0 | 132 | demoted to trap stubs` — a program that
# compiled clean and died on SIGILL — precisely because neither outcome fits the
# corpus harness. When #120 landed, `type_apply_trap_gate.sh` compared the row
# against the tree, saw it had IMPROVED, and printed its own instruction:
# delete the row, land the behaviour as an ordinary test. Done — the fixture is
# now tests/logos/fail/type_apply_nongeneric_arity_fail.logos, and the ledger
# carries the retirement with its ground. The gate did not merely fail to lie;
# it told the next person what to do about the truth.
# ⚠ The ARITY defect underneath is NOT fixed: `type_apply("Marked", [T])` on a
# non-generic `Marked` is still unchecked by parser, sema and mono. Only the
# consequence moved, from an object file to a refusal.
#
# +3 registered: 7551 -> 7554 / 3868 -> 3871 / tier_commit 46 unchanged.
# The mlir_gen report census moves 49 -> 50 (mlir_gen_impl.hpp 10 -> 11) — the
# ADDING direction, pinned deliberately, same mechanism that refuses a removal.
# 2026-08-22 (#104 — capturing a genuine stdlib `StringView` into an `@{}` writ
# literal CRASHED THE COMPILER: rc 139, core dumped inside the verifier's own
# diagnostic printer (`ExtractValueOp::verifyInvariantsImpl` -> `emitOpError` ->
# `printFunctionalType`). The arm built `ExtractValue` — an operation on an
# aggregate VALUE — against `cap_val`, which is a POINTER to the capture. The
# neighbouring slice arm twelve lines up GEPs the SAME `cap_val` as a pointer
# and loads through it; the two arms disagreed about what a memory-represented
# capture is, and only one of them had ever been executed by a test. Fixed by
# mirroring the slice idiom, with the struct's registered layout looked up
# qualified-first and a loud refusal if it is missing.
#
# ⚠ THE ARM HAD NO FIXTURE AT ALL, AND THAT IS WHY IT SURVIVED. #99 cited this
# exact call site as the live capability that argued against deleting
# `is_string_view`, and never compiled a program that reaches it — so the
# capability being defended had never worked. Both halves of that reasoning are
# now pinned:
#   tests/logos/pass/writ_capture_string_view.logos  (+ .expected, exit 42 + stdout)
#   tests/logos/pass/writ_capture_cstr_ctl.logos     (+ .expected, the `*const u8`
#                                                     spelling that always worked)
# The oracle is a VALUE, not "it stopped crashing": exit 42 requires the document
# to be built and its root non-null, which the pre-fix compiler could not produce
# at all. Both halves bitten (exit and stdout), restore green.
#
# CONTROL REVERT, one stash + rebuild: `ExtractValue` back -> rc 139, core dumped;
# restored -> md5 of mlir_gen_expr.cpp asserted equal, pair green.
# +2 registered: 7487 -> 7489 / 3804 -> 3806 / tier_commit 45 unchanged.
# Door pins re-derived by direct listing: 2288 = 191 + 2097, doors 36 = 10 + 26.
# 2026-08-23 (#112 — THE `*((&x) as *const T)` DUPLICATE-OWNER CLASS. The shape
# reads an OWNING value out of a place through a raw pointer, so one allocation
# gets two owners. MEASURED before the repair, with a heap-owning AND printing
# payload (`struct Inner { n: i64, v: Vec<i64> }` + `impl Drop`):
# `Option::Some(mk(7)).filter(keep)` printed `DROP n=7` TWICE and died
# `free(): double free detected in tcache 2`, rc 134. A printing-only payload did
# NOT abort — that is why every fixture in this round owns heap AND prints, and
# why the oracle is an exact destructor-line count rather than an exit code.
#
# ── THE POPULATION IS 34, AND THE GREP THE ROUND WAS HANDED FOUND 22 ────────
# `\*\(\(&[a-z_]*\) as \*const ` anchors the place on `[a-z_]*` and therefore
# CANNOT MATCH A DOTTED RECEIVER. Twelve of the occurrences were exactly that
# (`self.sep`, `self.peeked`, `self.buf`, `self.value`). The class grep is
# `\*\(\(&[^)]*\) as \*const ` -> 34, of which the 22 are a strict subset.
# Widening once further (`\*\(.*&.*as \*const `) adds only unrelated shapes
# (plan.logos WSchemaH tag reinterprets, container_item ref-to-ref).
#
# PARTITION, and it sums: 34 = 17 (a) + 5 (c) + 1 (b, pre-enforced) + 11 (d).
#   (a) a CONSUMING signature forced the duplicate  -> the signature now BORROWS
#   (c) the duplicate was gratuitous                -> deleted
#   (b) genuinely Copy-only                         -> the bound is the enforcer
#   (d) a fourth cell the three-cell enumeration had no slot for, a THIRD of the
#       class: reading a value out of a place the struct STILL OWNS. No consuming
#       callee forces it, nothing enforces Copy, and deleting the read breaks the
#       function. They are MISSING MOVE-OUT, closed with `mem::replace`, with
#       `T: Clone`, or (for the two const-generic array buffers) with `T: Copy`.
# AFTER: 5 survive, each with a ground AT THE SITE and a roster row.
#
# ── WHAT MOVED, BY CELL ─────────────────────────────────────────────────────
# (a) `Option::filter`, `Iterator::{filter, min_by, max_by, take_while,
#     skip_while, inspect, find}`, `FilterIter`/`TakeWhileIter`/`SkipWhileIter`/
#     `InspectIter` `pred`/`visit` FIELDS, `iter_filter`/`iter_take_while`/
#     `iter_skip_while`/`iter_inspect`, `iter_partition_vec` — the predicate,
#     comparator and observer now take `&T` (Rust's own shape:
#     `Option::filter(self, P: FnOnce(&T) -> bool)`). Nothing is duplicated,
#     because nothing is consumed.
# (c) `iter_max`/`iter_min` — `Ord::cmp(&self, &Self)` ALREADY borrows, so both
#     duplicates were pure waste (and dropped one value twice).
# (d) `PeekableIter::{next, peek, next_back}` and `OnceIter::{next, next_back}`
#     now MOVE the cached value out with `mem::replace` (`OnceIter.val` became
#     `Option<T>` so there is something to leave behind);
#     `IntersperseIter` and `RepeatIter` take `T: Clone` and clone (Rust carries
#     the same bounds); `ArrayChunksIter` and `MapWindowsIter` take `T: Copy`,
#     which turns an unenforced comment into a bound the compiler checks.
#
# ── THE TWO COMPILER DEFECTS THE REPAIR UNCOVERED, BOTH MEASURED ────────────
# 1. A CONDITIONAL MOVE OUT OF A MATCH BINDING LEAKS. `if take_v { best = v; }`
#    emits no drop for `v` on the not-taken path: three heap-owning items into
#    `max_by`, TWO destructor calls out. The first repair of `min_by`/`max_by`
#    shipped exactly the double-free-for-leak trade #110 was warned about, and
#    the counting oracle caught it. Closed in the stdlib by routing the winner
#    through `iter_pick_by(a, b, take_b)`, which makes every move unconditional
#    and destroys the loser as an ordinary parameter. The COMPILER defect stands.
# 2. THE RETURN-ESCAPE CHANNEL REFUSES A REBIND. 4-line repro, no iterators:
#      fn pick(o: Option<&mut i64>) -> Option<&mut i64> {
#          match o { Option::None => { return Option::None; }
#                    Option::Some(v) => { let r: &mut i64 = v;
#                                         return Option::Some(r); } } }
#    -> "cannot return reference to local variable '?'". The direct
#    `return Option::Some(v);` spelling compiles, so it is the REBIND that is
#    refused. `impl<T> Iterator<&mut T> for VecIterMut<T>` instantiates every
#    trait default, so this reaches `Iterator::reduce`: its raw duplicate is a
#    BORROW-CHECKER LAUNDER, not a signature workaround, and is the one survivor
#    that is UNSOUND (3 destructor calls for 2 values). Rostered `bc-blocked`.
#
# ── CALLERS RE-AIMED: 16 files, all measured, none left red ─────────────────
# tests/logos: iter_basic, iter_more_adapters, iter_method_shortcuts,
# iter_find_position, iter_fnmut_terminals (5).
# tests/imported: batch_b87_iter_helpers, iter_collect, iter_min_max,
# iter_take_while, iter_skip_while, iter_filter, iter_minmax_by, iter_search,
# opt-filter-or, filter-fold-pipeline-itx, iter-map-filter-sum-b138 (11).
# stdlib callers of the changed signatures: ZERO (the one `.filter(` hit in
# stdlib/lang/iter/iter.logos:159 is a comment).
# ⚠ TWO OF THE SIXTEEN WERE NOT COMPILE ERRORS. `iter_find_position` and
# `iter_fnmut_terminals` COMPILED against the new `FindFn: FnMut(&Item) -> bool`
# while still passing an `fn(i32) -> bool`, and returned WRONG ANSWERS (rc 1 and
# rc 6-instead-of-42). A generic fn-trait bound is NOT checked against the
# supplied fn-pointer type — a live permissive defect, filed separately; the
# concrete `fn(&T)` parameters (filter, take_while, min_by, partition) ARE
# checked, which is why the other fourteen were diagnostics.
#
# ── THE GATE ────────────────────────────────────────────────────────────────
# tests/logos/stdlib_raw_dup_lint.sh + stdlib_raw_dup.ledger, registered
# logos_00_stdlib_raw_dup_lint (tier_commit). Population DERIVED by the broad
# grep; exit 2 if it matches nothing or if the narrow grep stops being a subset.
# Five facts, and each was BITTEN with a restore to green in between:
#   new ungrounded duplicate planted   -> rc 1 ("UNGROUNDED RAW DUPLICATE")
#   ledger row deleted                 -> rc 1 (both the set diff and the count)
#   `T: Copy` deleted from ArrayChunks -> rc 1 (the enforcer re-derived)
#   a `_copy_ctl` twin deleted         -> rc 1
#   refuse fixture stripped of its diagnostic -> rc 1
#   a root whose stdlib has no matches  -> rc 2, never 0
#
# ── ABI ─────────────────────────────────────────────────────────────────────
# scripts/abi-check.sh: REMOVED 1828, CHANGED(breaking) 5 (FilterIter,
# InspectIter, OnceIter, SkipWhileIter, TakeWhileIter field lists), ADDED 1911.
# VERDICT: ABI-BREAKING. project VERSION 0.40.0 -> 0.41.0 in the SAME change;
# re-run reads "ABI broke AND version bumped (0.40 -> 0.41) — OK".
# ⚠ AND ONE MEASUREMENT INSIDE THAT NUMBER IS WORTH KEEPING. The first working
# `min_by` compared through `best.as_ref()`. Calling ANY inherent `Option<Item>`
# METHOD from a trait default that is instantiated for all 81 stdlib Iterator
# impls makes mono emit the WHOLE `impl<T> Option<T>` surface for every one of
# those item types: the spec went 12518 -> 15578 sym. Replacing it with the
# pattern form `match &best` — same question, no method call — gives 12601.
# 2977 emitted symbols for one `.as_ref()`; the pattern spelling is now the
# documented requirement at the site.
#
# +27 registered: 7489 -> 7516 / 3806 -> 3833 / tier_commit 45 -> 46.
# PREDICTED BEFORE RECONFIGURE as 23 pass + 3 fail + 1 gate = 7516, verified by
# `ctest -N`. Pins re-derived BY DIRECT FILE LISTING, not by arithmetic:
# tests/logos/pass/*.logos 2288 -> 2311, tests/logos/fail/*.expected 784 -> 787,
# tests/logos/*.sh 64 -> 65.
# 2026-08-22 (#103 — THE `mlir_gen:` CHANNEL BECOMES FATAL. `logosc` printed its
# OWN diagnosis that lowering had dropped a store, a call or a whole field-drop
# chain, then printed `logosc: wrote <obj>` and EXITED 0. The line was not
# prefixed `internal:`, so it did not count toward the R2 tally either — and
# because every pass fixture asserts an exit code, a compile that emits a broken
# object and exits 0 is INVISIBLE TO THE CORPUS BY CONSTRUCTION. This is the
# permissive-defect-invisible-to-green class at its source.
#
# THE POPULATION, derived from the source and partitioned to its total. 55 grep
# hits for `"mlir_gen: ` in src/compiler, of which 2 are mentions inside
# COMMENTS (mlir_gen_expr.cpp's own note that "44 sites still bypass bugs_"),
# leaving 53 emission sites. Before:
#   cell I   (not a malfunction report)                        8
#   cell II  (already fatal at the site)                       3
#   cell III (debug-guarded, SILENT by default)                4
#   cell IV  (raw malfunction, compile CONTINUES)             38
#   —— 8 + 3 + 4 + 38 = 53.
# After: cell IV is EMPTY. 30 sites route through the R2 sink via a new printf
# adapter `bug_printf` (same `bug_raw`, so counted / `internal:`-marked /
# enforced; printf spelling kept because hand-translating 40 format strings to
# std::format is 40 chances to change a message in a round about this channel
# being untrustworthy); 4 register_struct sites route through the new
# round-aware `struct_reg_fail`; 4 `logos_to_mlir` arms are re-spelled
# `warning:` because they are the negative answer of a TOTAL QUERY; the 4 cell
# III arms lose their env guard (3 of them) and are re-spelled `warning:`.
# Final roster of RAW `mlir_gen:` emissions: 20, all cells I/II/III.
# ⚠ THE AFTER-PARTITION IS DERIVED FROM THE PIN, NOT RESTATED FROM THE PLAN.
# This entry first carried an after-column of I=8 / II=3 / III=12 / IV=0 = 23
# while asserting both columns total 53 — it did not sum, and it was written
# from what the round INTENDED rather than from what the roster holds. Counted
# off `PINNED_WITH_CELLS` in tests/logos/mlir_gen_exit_code_gate.sh:
#     I = 9, II = 3, III = 8, IV = 0  ->  20, which is the roster's own count.
# The other 33 of the 53 are no longer raw: 30 route through the R2 sink
# (`bug_printf`), 3 through `struct_reg_fail`. 20 + 33 = 53, and the 53 itself
# is 55 grep hits minus the 2 comment mentions. A partition that does not sum is
# not a partition, and in a round whose whole subject is a channel nobody could
# trust, an arithmetic that has to be taken on faith is the wrong artefact.
#
# ── CAUSE 1, AND IT IS A LIVE MISCOMPILE, NOT TIDINESS ──────────────────────
# `mlir_gen_stmt.cpp gen_drop_value` asked `all_struct_defs_.find(name)` — the
# BARE first-registered-wins alias — BEFORE the package-qualified key. This is
# the #98 "bare-FIRST, order property inverted" cell of the key-identity class,
# and the STRUCT_TYPES_ half of the very same lookup was already qualified-first,
# so the two halves disagreed and only the DEF half was wrong. A user
# `struct Item` inside a stdlib generic instance took
# `logos.std.compiler.metaprog.Item`'s field list (`raw: WAny`, from
# stdlib/mem/core/compiler/metaprog/ast.logos), `gep_field` found no field `raw`,
# returned nullptr, and EVERY field drop was skipped.
# THE OBSERVABLE IS A VALUE, not a diagnostic: the homonym program printed the
# inner destructor 0 times, the byte-identical renamed control 2 times.
# CONTROL REVERT, its own build each way: fix reverted -> homonym 0 drops /
# control 2 drops; fix restored -> both 2. Two fixtures pin it as a PAIR so a
# regression shows up as a DIFFERENCE, not as both halves going quiet together.
# The 29 `has no field 'raw'` lines on `vec_struct_homonym_stride_shapes` — the
# largest emitter in the corpus — are gone with it.
# ⚠ THE PRIOR DIAGNOSIS NAMED THE WRONG SITE (mlir_gen_stmt.cpp's SDrop path,
# already hardened on 08-21). That site resolves CORRECTLY: instrumented, it
# printed `hit='r1.Item' f0='id'` every time. The real caller was found by an
# execinfo backtrace at the failing `gep_field`, not by reading the neighbouring
# comment — a hardened site next to an unhardened one is exactly what makes the
# comment look like the answer.
#
# ── CAUSE 2 — SUPERSEDED METAPROG ROUNDS, and why this is NOT an exemption ──
# The `unresolved AssocType` / `unknown field type` lines on the four
# `ctr_*`/`typeof_container_*` fixtures all come from METAPROG FIXPOINT ROUNDS.
# Their `plan.err` holds three layout-verify blocks; the FINAL round — the one
# whose module becomes the object — emits ZERO of them (measured per round:
# 4/4/0 and 4/4/0 with `declined` 7/10/0). `register_struct`'s caller in
# mlir_gen.cpp ALREADY defers a failed registration in a metaprog round (#61,
# "a decline in a metaprog round is NOT YET, not NEVER"), so the message printed
# from inside register_struct was announcing a decision the caller had already
# declined to make. It now reports at a round-aware helper: `warning: metaprog
# round — deferred, not refused` in a fixpoint round (UNCONDITIONAL, not
# env-gated — louder than before), `bug_false` → the R2 sink → COMPILE FAILED in
# the final gen. The recoverability is established by RE-RUNNING THE IDENTICAL
# CHECK at the point the object is built, not by "the tests still pass".
# The refuse side is unmoved and STRENGTHENED: `typeof_container_field_no_family_fail`
# and `…_tuple_field_no_family_fail` still refuse (rc=1, no object), and their
# `.expected` now demands `mlir_gen: internal: …` rather than the bare text —
# i.e. the refusal must go through the sink, which the old assertion could not
# distinguish from a raw fprintf.
#
# ── THE OTHER DIRECTION, SWEPT ──────────────────────────────────────────────
# All 2275 pass fixtures compiled with the flipped compiler and BOTH
# `*_DEBUG_UNDEF` vars forced on: `mlir_gen: internal:` fires ZERO times, and no
# `self-diagnosed malfunction(s) — COMPILE FAILED` line appears anywhere. The
# whole stdlib + examples build (54 targets) is likewise clean. The only
# remaining emissions over the corpus are 30 `warning: no MLIR type for
# AssocType` and 2 `warning: metaprog round`, all inside superseded rounds.
# Residual cell-III counts, recorded rather than assumed: `undefined '%s' in fn`
# 8 firings over 4 GREEN fixtures (stale VarRefs from mono void-payload specs);
# `method '%s' not found` 3 firings (already accounted at the STATEMENT level via
# method_lower_misses_); `get_struct_ptr` / `get_subscript_ptr` undefined ZERO
# firings over both the corpus and the stdlib build.
# ⚠ THOSE TWO ZERO-FIRING ARMS ARE UN-GUARDED, NOT DELETED, and the reason is
# stated rather than assumed: their `return nullptr` is still reachable, so
# deleting the only REPORT of that malfunction would make the channel quieter —
# the one move this round forbids. Un-guarding is what turns "never observed"
# into "observable"; the next sweep counts them for free.
#
# ── THE GATE (the deliverable that keeps this closed) ───────────────────────
# `tests/logos/mlir_gen_exit_code_gate.sh` is EXTENDED, not duplicated — a second
# gate asserting a neighbouring property is how one class grows two ledgers that
# disagree, which this ledger's own header records happening once. Part 1 (one
# specimen: rc != 0, no object, the sink reached, the enforcement line present,
# plus a clean-control instrument canary) is untouched. Part 2 DERIVES the roster
# of raw `mlir_gen:` emission sites from the compiler source on every run, keyed
# by FILE + MESSAGE PREFIX and never by line number, and diffs it against a pin
# of 20 rows carrying a cell letter each. A new raw site reds at birth with
# exactly two honest moves offered (route it through `bug*()`, or roster it with
# its cell and the ground written at the site). It ALSO refuses to accept a
# pinned `IV |…` row at all, so the property cannot be slipped through the
# equality check by widening the pin. It exits 2 — not 1 — when it cannot
# measure: zero extracted sites is impossible while the sink's own
# `"mlir_gen: internal: %s"` exists, so that reads as a broken instrument, not a
# pass. `mlir_gen_bug_ledger_gate.sh` is untouched and still re-measures its four
# rows in both directions; nothing in this round changes a ledgered count.
#   tests/logos/pass/drop_glue_struct_homonym_field_list.logos          (+ .expected)
#   tests/logos/pass/drop_glue_struct_homonym_field_list_control.logos  (+ .expected)
# +2 registered: 7472 -> 7474 / 3789 -> 3791 / tier_commit 45 unchanged (the
# gate was EXTENDED, so no test was added).
# Door pins re-derived by direct listing: 2275 = 191 + 2084, doors 36 = 10 + 26.
# 2026-08-22 (#94 — an ARRAY literal in a match arm / if branch was read back as
# the ADDRESS of the arm's buffer. `logos_to_mlir` answers `ptr` for a Tuple and
# the ARRAY TYPE for an array, while BOTH literals lower to a pointer into an
# arm-local buffer — so the merge slot for an array was a VALUE slot fed a
# POINTER, and `m[0]` read 8 bytes of address as data. Three lines, no dyn, no
# call, no diagnostic at any layer: `exit 3` where 42 was expected.
#
# The guard for the OPPOSITE direction already existed (slot is `ptr`, arm
# yielded an aggregate by value -> spill) and had a paragraph explaining itself;
# the mirror case had neither. Landed at three sites: the match's
# `store_arm_result` and the if-expression's two open-coded arm stores, which
# had drifted from each other — the if arms also missed LLVMArrayType in the
# spill direction. ⚠ The load is placed BEFORE `coerce_numeric`, not after: on a
# pointer against an array slot that call is a no-op that silently leaves the
# mismatch in place.
#
# CONTROL REVERT, one stash + rebuild: `match` and `if` both red (exit 3), the
# TUPLE spelling green — which is what kept this invisible, since the tuple
# corpus covers the shape and the array one did not.
#   tests/logos/pass/arr_match_arm_value.logos            (+ .expected, exit 42)
#   tests/logos/pass/arr_if_branch_value.logos            (+ .expected, exit 42)
#   tests/logos/pass/arr_match_arm_value_tuple_ctl.logos  (+ .expected, exit 42)
# Both admits check BOTH elements, so a fix recovering only the first still
# reds; oracles bitten on the exit code and on the m[1] arm separately.
# +3 registered: 7469 -> 7472 / 3786 -> 3789 / tier_commit 45 unchanged.
# Door pins re-derived by direct listing: 2273 = 191 + 2082, doors 36 = 10 + 26.
# 2026-08-22 (#100 RESIDUAL — the round's OWN VERIFY witnessed a live instance of
# the class the round declared closed, and it is fixed here rather than filed.
# `sema.cpp`'s GAT-arity check (`Bug 5 fix`) consulted `traits_` BARE, so a user
# `trait Datatype { type View; }` was checked against the STDLIB homonym's
# `type View<S: Storage>` and refused —
#   error [fn g]: associated type 'Datatype::View' expects 1 GAT argument(s), got 0
# — while the collision-free twin of the same program compiled. Now asks
# `find_trait_iter_scoped` FIRST, bare slot LAST (the order property that must
# survive every conversion in this class).
#
# CONTROL REVERT, both directions, each with its own build: bare -> the homonym
# takes the stdlib's arity again and the twin does not; restored -> both agree,
# md5 of sema.cpp asserted equal to the pre-revert file. ⚠ THE FIRST PROBE I
# WROTE WAS GREEN ON BOTH SIDES AND PROVED NOTHING — it had no associated type,
# so it never reached the site. The witness that does reach it came from the
# verify's own artefacts; green over a branch that never executed is the trap
# this round nearly repeated.
#   tests/logos/pass/trait_homonym_gat_arity.logos      (+ .expected, exit 27)
#   tests/logos/pass/trait_homonym_gat_arity_ctl.logos  (+ .expected, exit 27)
# Exit 27 is 20+7 through the user's own `mk`, so a wrong binding cannot produce
# it by accident; oracle bitten (27 -> 28 reds, restore greens).
# +2 registered tests: 7467 -> 7469 / 3784 -> 3786 / tier_commit 45 unchanged,
# measured by direct ctest -N.
#
# ⚠ AND THE CLASS IS NOT CLOSED. 44 bare `traits_` consults remain, by file:
# mono_impl.hpp 17, sema_expr.cpp 11, sema_impl.hpp 7, sema.cpp 5, sema_decl.cpp
# 2, sema_auto_trait.cpp 1. The round's 127x2 matrix reaches none of them — that
# is coverage against the shapes it wrote, not against the lattice, and this
# residual is the witness that the difference matters. Filed as #109.
# 2026-08-22, +15/+15/+1 (7452/3769/44 -> 7467/3784/45), PREDICTED BEFORE THE
# RECONFIGURE AS +15/+15/+1 AND MET EXACTLY. #100 — traits_ ANSWERS FOR THE
# STDLIB HOMONYM: THREE CONSULT SITES, THREE HALVES, ONE OF THEM A CODE PATH.
#
# THE COUNT, RE-DERIVED BY DIRECT FILE LISTING (never by addition):
#   ls tests/logos/pass/trait_homonym_*.logos   → 8
#   ls tests/logos/fail/trait_homonym_*.logos   → 6
#   tests/logos/trait_homonym_symbol_gate.sh    → 1 (logos_00_…, tier_commit)
#   8 + 6 + 1 = 15, and the gate is the sole tier_commit row, hence +1 there.
# All 15 verified PRESENT BY NAME in `ctest -N` before the pin moved — a count
# that agrees by arithmetic while a fixture silently failed to glob is the
# "missing test" shape this file already carries a section about.
#
# WHAT MOVED, AND WHY IT IS THREE SITES AND NOT ONE. `traits_` is keyed by a
# BARE trait name, and #97's enumeration filed "trait-name homonym × dyn
# dispatch — MEASURED CLOSED" on a SINGLE probe (`Hash`, which is 0-arity).
# Re-measured over ALL 127 stdlib trait names × BOTH spellings, with a `Zq*`
# control per cell: 127/127 controls green, 31/127 homonyms refused.
#
#   HALF C — sema_decl.cpp `lower_impl_block`, four bare `traits_.find`
#     (trait-arg binding, the DEFAULT-BODY loop, the type-param cleanup, the
#     dispatch-entry table) → `find_trait_iter_scoped`, which is what
#     `collect_impl` already used. The two disagreeing is the defect: collect
#     registered the USER trait's method list while lower walked the STDLIB
#     homonym's and synthesised its default-bodied methods INTO THE USER'S
#     IMPL. Not a diagnostic bug — stdlib source lowered against user types
#     across a package boundary. MEASURED, `nm -C` of a five-line program:
#       T ZqH__is_empty                 ← stdlib ExactSizeIterator default body
#       T test.ZqH__len__f__ref_ZqH     ← the only fn the file declares
#     The injected symbol is UNQUALIFIED and UNMANGLED — no package prefix, no
#     `__f__sig` — so two packages taking this path collide at the LINKER.
#     With `trait Datum` the injected body did not compile and said
#     `…logos:89: error [fn ZqH__from_datum]: unknown type 'DView'` — line 89
#     of a six-line file.
#     ⚠ HOW FAR IT GOES, STATED AS MEASURED AND NOT AS HOPED: the injected
#     method was EMITTED but never entered METHOD RESOLUTION (collect was
#     already scoped), so no .logos source could call it. A user body was NOT
#     silently replaced by a stdlib one — `overridden` is computed from the
#     impl's own items, so injection only ADDS. What could not be ruled out is
#     the DispatchEntry table (same function, `dispatch_keys::FN_SYMBOL`),
#     which is tag-system dynamic dispatch and does not go through method
#     resolution; it moved with the same conversion and is not separately
#     pinned.
#   HALF A — sema_impl.hpp `check_trait_bounds_well_formed`. Its lookup was
#     ALREADY the scope-aware `find_trait_by_name` — and the sweep runs from
#     `SemaChecker::collect` two statements AFTER `cur_package_ = {}`, so it
#     had no scope and fell through to the bare slot every time. Now asks
#     `TraitBound::canonical_trait` (the identity captured by
#     `read_trait_bound_args` in the DECLARING scope) FIRST, bare fallback LAST.
#     27 of the 31.
#   HALF B — sema.cpp, the Fn-family, which was HALF-reachable and is the
#     reason a one-spelling probe gets this cell wrong in both directions:
#       `resolve_type`'s DYN_TYPE arm rewrote a user `dyn FnMut` to
#       `Kind::Closure` → over-REFUSED;  `read_trait_bound_args` set
#       `is_fn_family` by bare name and `check_trait_bounds_well_formed` SKIPS
#       every such bound → the generic spelling was not checked AT ALL.
#     MEASURED pre-fix: `trait FnMut<A>` + bound `T2: FnMut` (zero args)
#     admitted rc=0, while the collision-free twin refused rc=1.
#     `logos.lang.ops` declares real `Fn`/`FnMut`/`FnOnce`, so the guard is the
#     B-mv-02 marker — the shortcut fires only while
#     `canonical_trait_name(n) == n` — not a hardcoded package name.
#
# AFTER, over the full matrix: 254/254 homonym programs (127 names × 2
# spellings) admit AND return the observable 27; 254/254 `Zq*` controls green;
# 0 refusals. Each of the three sites was control-reverted ALONE, rebuilt, and
# measured to bring its own defect back (rc=1 / the injected symbol returning),
# and each conversion was landed on a FULL rebuild of all 53 targets whose red
# list was EMPTY.
#
# ⚠ THE EXEMPTION AT `check_symbol_key_separators` IS NOT RETIRED, AND THAT IS
# A FINDING, NOT AN OMISSION. That exemption is about the DOUBLE-SEPARATOR
# invariant (a stored key carrying two `::` makes find/rfind disagree), NOT
# about bare keys, and its stated ground — traits_'s one `::` site,
# `resolve_trait_query_name`, is a `== npos` presence test that extracts no
# substring — still holds after these conversions. Closing #100 does not touch
# it. `tests/logos/key_identity.ledger` has no `traits_` row either: that
# lint's population is entity-name-producer key EXPRESSIONS, and these sites
# key on a plain `trait_name` string variable — the LAUNDERED-THROUGH-A-LOCAL
# blind spot the lint's own header records as an UNDER-count.
#
# 2026-08-22, +0/+0/0 (7452/3769/44 -> 7452/3769/44), PREDICTED BEFORE THE
# RECONFIGURE AS ZERO AND MET. #106 — THE SECOND PACKAGE-LESS SYNTHESIS CHANNEL,
# AND THE MEASUREMENT THAT REFUTED ITS OWN BRIEF.
#
# THE PREDICTION OF ZERO IS THE FINDING, not an omission. The brief tasked this
# round with closing `LirBuilder::struct_lit`'s bare-name channel and expected
# `QuoteItemBlob`'s refusal to fall out of it. It does not, and no fixture can
# claim it does, because THE CHANNEL IS NOT LIVE.
#
# WHAT WAS MEASURED, with the arm bite-proved by an unconditional `[slit-any]`
# twin printed from the same line (44,614 prints on the corpus alone, so a zero
# from the guarded arm is a zero and not a dead probe): the bare-name FALLBACK
# in `gen_struct_lit` (`: struct_types_.find(name)`) and the one in
# `mlir_gen_stmt.cpp`'s StructLit-`let` path (`: std::string(lit.name())`) fired
# ZERO times across 91,923 struct-literal lowerings —
#   44,614  tests/logos, 3,055 files (pass + fail + ir), the #99/#102 homonym
#           fixtures included
#   35,582  the stdlib + examples build
#   11,727  tests/imported, 3,711 files
# Every one resolved through the pkg-QUALIFIED key off the literal's TypeRef.
# Post-#102 that TypeRef already carries the owner package, so the bare string
# beside it was never consulted. The brief's premise — "the literal carries no
# package and binds by first-registered-wins downstream" — is REFUTED at the
# only three sites that read the string, all of which are qualified-first.
#
# CONTROL REVERT, the proof that nothing moved: the six repros (QuoteItemBlob
# shapes A and B, Wu6, WMap, WAny, and the collision-free `Zq*` twins) were run
# against a build of 4b0673d5 with this round STASHED and against the same tree
# with it restored. BYTE-IDENTICAL rc and diagnostic in all six. And 247
# metaprog/writ/quote/reflect/anyval objects compiled before and after the
# conversion hash IDENTICALLY, 247/247.
#
# SO NO FIXTURE IS ADDED. A refuse/admit pair here could only assert the
# behaviour the tree already had, under a label claiming this round caused it —
# a green over a branch that never executed, with the round's own name on it.
# The prediction was made BEFORE the reconfigure precisely so that zero would
# have to be defended rather than discovered.
#
# WHAT DID LAND, and why it is worth landing without a fixture:
#   (1) ALL 17 SYNTHESIS SITES CONVERTED to a new overload
#       `LirBuilder::struct_lit(TypeRef ty, fields)` that derives the stored
#       name from the type through `concrete_struct_name` — the same canonical
#       identity `mlir_struct_key` and `register_struct` use, `$M…` module fold
#       and `$G…` args included. The identity now has ONE spelling at these
#       sites instead of two that can drift apart, which is how #99's deleted
#       `name == "AnyVal"` arm came to exist in the first place.
#   (2) BOTH ZERO-FIRING FALLBACK ARMS DELETED rather than shipped guarded.
#       `struct_types_`'s bare slot is the first-registered-wins alias #60
#       installed, so the arms' ONLY possible effect was to bind a literal to a
#       same-named struct from another package, silently. A miss is now the
#       `unknown struct` diagnostic, which names both the bare name and the
#       qualified key. ⚠ That diagnostic does not by itself fail the compile
#       (#103), so it is a louder failure, not a refusal.
#
# THE CENSUS CORRECTED THE BRIEF IN BOTH DIRECTIONS, and the correction is the
# same class of error the brief was written to warn about:
#   * NOT 16 SITES BUT 17. The brief's grep was SINGLE-LINE, so
#     `builder().struct_lit(\n    "IdentSpan", …)` at sema_expr.cpp — a real
#     site, on a name #102 had itself closed — was missing from a population
#     stated as exact. A matcher tracking a SPELLING, one layer down, for the
#     third time in this arc.
#   * NOT 9 mono_clone SITES BUT 8. The 9th (mono_clone.cpp:1915) is a COMMENT
#     describing the shape; it is updated to the new spelling rather than
#     counted.
#   THE PARTITION SUMS: 17 = 8 (mono_clone code) + 8 (sema_expr `Type`×5,
#   `QuoteItemBlob`, `ExprBlob`, `IdentSpan`) + 1 (mono_clone COMMENT, not code,
#   not converted, rewritten). Sites NOT converted: exactly the one comment.
#
# THE FOUR #107 RESIDUALS, RE-MEASURED AFTER THE CHANGE, none moved:
#   WMap  rc 1 `mlir-gen: duplicate function body for symbol
#         'WMap$Mc77fa5795c9df79c$G2$WString$WAny__set'` — the MANGLING end
#         (#58/#60), not this channel. `ZqWMap9` rc 0.
#   WAny  rc 1, same shape, `'WArray$G1$WAny$Md1acff0cedb26168__push'`.
#         `ZqWAny9` rc 0.
#   Wu6   rc 1 `mlir_gen: internal: 'let __ret_tmp_0' initializer produced no
#         value (expr kind 18) — statement DROPPED` + `'return' value lowered to
#         no value` + `2 self-diagnosed malfunction(s) — COMPILE FAILED`.
#         ⚠ THIS IS NOT #107's DIAGNOSTIC (`func.call op incorrect number of
#         operands`). #107's 8-line repro was not reproduced verbatim — it is
#         described in the task text but not stored as a file — so what is
#         recorded here is a NEW repro of the same subject (a user `struct Wu6`
#         + `schema … make::<S>()` + one field write), measured identically on
#         baseline and post-change. Whether it is #107's exact shape is UNKNOWN
#         and is stated as unknown rather than assumed. `ZqWu69` rc 0.
#   QuoteItemBlob  TWO shapes, both refuse, both identical on baseline:
#         (A) `let blob: QuoteItemBlob = quote_item!{…}` beside a user
#             `struct QuoteItemBlob` -> rc 1 `let 'blob': type mismatch —
#             expected main.QuoteItemBlob, got
#             logos.std.compiler.metaprog.QuoteItemBlob`. Its `ZqQib9` twin
#             refuses too, with the nonce on the left — so this shape is a
#             CORRECT refusal of a user annotation, not a homonym defect.
#         (B) `metacall assemble_greeter::<…>()` beside a user
#             `struct QuoteItemBlob` -> rc 1 `metacall (item position): callee
#             must return QuoteItemBlob or ItemList`; `ZqQib9` twin rc 0.
#         Neither is the `field read: struct 'QuoteItemBlob' has no field
#         'idents_blob'` #107 recorded. That diagnostic's source is now NAMED:
#         it is GENERATED SOURCE TEXT — the metacall thunk built in
#         sema_expr.cpp (:21587/:21611, :24048/:24071, :24368/:24389) emits
#         `let __b: QuoteItemBlob = …; … __b.idents_blob` INTO THE USER'S
#         PACKAGE, where the bare name resolves to the user's struct. See the
#         THIRD CHANNEL below.
#
# THE THIRD CHANNEL, asked because the brief asked for it, and found:
#   (3a) GENERATED SOURCE TEXT. The metacall thunk (6 `std::format` sites in
#        sema_expr.cpp) spells `QuoteItemBlob`, `ItemList` and `Vec<QuoteItemBlob>`
#        as BARE NAMES in Logos source emitted into `package {pkg}` = the USER's
#        package. This is not a C++ lookup key and no C++-side matcher can see
#        it. It is also NOT FIXABLE by qualification today: MEASURED, a
#        qualified type path does not parse —
#          `let id: logos.std.compiler.metaprog::Ident = …`
#          -> `syntax error near '::' at line 6 col 84`, rc 4.
#        So this channel needs a LANGUAGE feature (a qualified type path, or a
#        hygiene marker for compiler-generated source) before it can be closed.
#        NAMED, NOT CLOSED. This is #107's true residual for QuoteItemBlob.
#   (3b) THE RESOLVER CALLS. Tree-wide census of bare entity names in
#        call-argument position. ⚠ CORRECTED: this entry first said "73 callees /
#        721 sites unfiltered; 34 callees / 179 sites filtered", labelled
#        MEASURED. The shipped matcher gives 33 callees / 178 sites (== the
#        ledger's #ARGSCAN rows, diff empty), and the unfiltered pair is not
#        reproducible from the shipped regex (35 / 204). Only the filtered
#        figure the gate itself produces is quoted now. Partition:
#          42+10+8+2  make_synth_{struct,enum,generic_struct,datatype} — the
#                     #102 FIX; the literal is the KEY into `synth_owner_pkg_`,
#                     which SUPPLIES the package. Correct, not a channel.
#          33         mono's TraitEngine unit test (satisfies/add_impl/add_blanket/
#                     add_shape_auto_impl/resolve/trace_satisfies/add_auto_impl/
#                     add_negative) — a TEST harness, not the compiler; deleted
#                     with the engine 2026-10-05 (ADR 0030 S9, C-OBL).
#          33         THE OPEN SET: find_struct_by_name 2, find_enum_by_name 3,
#                     make_generic_struct 8, make_generic_enum 3, enum_lit 3,
#                     enum_lit_data 3, try_variant 4, try_prelude 3,
#                     try_prelude_variant 3, prelude_remap 4, remap 2.
#                     ⚠ `enum_lit`/`enum_lit_data` are LirBuilder siblings of
#                     `struct_lit` with the SAME bare-string signature — the
#                     exact analogue, un-converted, and NOT measured for
#                     liveness this round. That is #98's and #100's subject and
#                     is left to them rather than half-done here.
#          38         residue: find 12, count 9, erase 9, at 3, make_typevar 3,
#                     has_any_ 3, string 2, mk 1, pick 1,
#                     sema_has_impl_recursive 1 — container/utility calls whose
#                     literal happens to be entity-shaped.
#        34+179 is the pinned population; 33 of those sites are open questions
#        this round did not answer, and says so.
#
# THE GATE, and it is half of what landed. `tests/logos/key_identity_lint.sh`
# FACT 4 pins bare-name intercepts per FILE, and ALL FOUR of its matchers
# (SCAN_LHS / SCAN_ACC / SCAN_FREE / SCAN_REV) key on `==`/`!=`. A name PASSED
# as an argument is not a comparison, so the entire 17-site channel was
# invisible to it — the SECOND time a channel escaped this gate because a
# matcher tracked a spelling rather than the question (the first was the
# nested-paren hole #99 closed, over sites that round had itself converted).
# WIDENED, not merely stated: FACT 5, one row per CALLEE (count + roster
# digest), with the callee set DERIVED from the tree by a SHAPE — first argument
# is a string literal with a leading uppercase and at least one lowercase — and
# never hand-listed. The shape filter is what drops `getenv` (91 sites),
# `emplace_back`, `find`, `rfind` and `starts_with` and keeps the gate keepable:
# the filtered result is 33 callees / 178 sites, which is exactly what the
# ledger's #ARGSCAN rows hold (diff against `--argscan-raw` empty). ⚠ The
# earlier "73/721 -> 34/179, MEASURED both ways" was wrong on BOTH halves and
# is corrected above; neither figure was reproducible from the shipped matcher.
# A future `struct_lit("Foo", …)` reds AT BIRTH as a NEW ROW even though
# `struct_lit` now holds ZERO such sites and therefore has no pin.
# BITTEN IN FIVE SHAPES, all red, restore green after each:
#   1 a new `struct_lit("IdentSpan", …)` site -> `struct_lit() is handed 1 bare
#     entity NAME(s) and the ledger pins NONE` (a NEW ROW, the #106 channel
#     returning)
#   2 literal swap at CONSTANT count -> `make_synth_struct() … same count 42 but
#     a DIFFERENT roster (6f1e7530 vs pinned 06543857)`
#   3 an existing callee gains a site -> `count 43, ledger pins 42`
#   4 a pin whose subject vanished -> `the ledger pins never_existed_fn() … and
#     the tree holds none`
#   5 the shape filter blinded -> exit 2 `the FACT 5 arg-position matcher is
#     BLIND or MISCALIBRATED`, NOT a green
# FACT 5 carries its OWN canary (2 planted subjects on 2 callees, plus an
# ALL-CAPS env string, an all-lowercase field name, a SECOND-position name and a
# `//` comment, all of which must NOT match), so the matcher cannot go quiet.
# FACT 4's `--scan-raw` roster RE-DERIVED and UNCHANGED by this round (18 rows).
# ⚠ FACT 5's STATED LIMITS, at the site: first argument only; a name reaching
# the callee in a VARIABLE is invisible; an all-lowercase or underscored entity
# name is invisible; and it does NOT classify — most of its rows are correct.
#
# GATES: L1 734/734 + gates tier 44/44 (rc 0), L2 2346/2346 + gates tier 44/44
# (rc 0), `ctest -j32 -R "writ|anyval|metaprog|quote|reflect|ir_"` rc 0,
# `ctest -j32 -L fail` rc 0 (502 tests), census_pin + plan_ground_census +
# direct_door_census + spec_path_lint + key_identity_lint + one_scheduler_lint
# all Passed (2266/2266 in the combined -R run). scripts/abi-check.sh:
# sym 12518 / type 369 / vtable 123 / schema 2 on both sides, ADDED 0,
# VERDICT ABI-PRESERVING; abi_closure_gate OK, 3 canaries caught.
# Registry re-derived BY DIRECT `ctest -N`, not by addition: ALL 7452,
# -LE imported 3769, -L '^tier_commit$' 44 — unmoved, as predicted.
# 2026-08-22 (#102 — A COMPILER-SYNTHESISED TYPE CAN NO LONGER BE HANDED THE
# USER'S PACKAGE. Root under #99. `make_struct_type(name, pkg={})` and its three
# siblings filled an omitted package from `resolve_struct_pkg_`, which resolves a
# BARE name through `lookup_qualified_` — whose FIRST tier is
# `sema_key(cur_package_, name)`, the module being compiled, ahead of every
# import. So the compiler's own internal type, synthesised inside a module that
# declares a homonym, BECAME the user's type; `types_compatible` then correctly
# found them equal (it does compare pkg_name) and the wrong lowering followed
# with no diagnostic.
#
# LANDED: `synth_owner_pkg_` — a fixed NAME -> OWNER-PACKAGE table — plus
# `make_synth_struct` / `make_synth_datatype` / `make_synth_enum` /
# `make_synth_generic_struct`, which consult ONLY that table and never the
# declaration tables. A name ABSENT from the table is compiler-owned and gets the
# EMPTY package, which is what `is_anyval`'s `pkg.empty()` discriminator already
# assumed and could not enforce (`AnyVal`, `WritArr`, `WritMap` are declared in
# no .logos anywhere). Owners read from each declaration's `package` LINE, never
# its directory; all twelve table values match the packages #99's nine qualified
# predicates already demand, which is an independent derivation of the same map.
#
# POPULATION, re-derived (the #99 brief's "40 sites / 11 names" is wrong in both
# directions): 46 grep hits, TWO of them inside COMMENTS (sema_impl.hpp:1785 and
# :1869 — the latter is #99's own "(no make_struct_type(\"DataRef\") site)", so
# `DataRef` has ZERO live sites), leaving 44 live over 11 names — Type 17,
# WritStatic 8, Wu6 6, AnyVal 3, ExprBlob 3, Ident 2, and WSchemaH / Writ /
# QuoteItemBlob / IdentSpan / Allocator 1 each. All 44 converted, ONE NAME PER
# STEP, each with a full 53-target rebuild (rc 0) and a targeted red list; `Type`
# landed alone. Beyond the brief's scope, the identical three lines in
# `make_enum_type` (WAny, 10 sites) and the 4th-parameter generic constructors
# (WMap 6, WritArr 1, WritMap 1) were converted too — Wu6 is only ever a type
# ARGUMENT of WMap<Wu6,WAny>, so converting it alone would have left the cluster
# half-qualified. 62 synth calls now; the grep for package-less sites returns
# only the two comments.
#
# NOT CONVERTED, and why — `Vec` 7 + `HashMap` 1 (make_generic_struct, 4th param
# omitted) are a DIFFERENT CELL: those sites do not name a compiler-internal
# type, they invent a type for a USER value (a var_ref/field_read against
# `ph.var_name`, or a comprehension whose guard `find_struct_by_name("Vec")`
# already resolved a package and then DISCARDED it). The repair there is to carry
# the resolution, not to pin a package — pinning would silently change which
# `Vec` a list comprehension uses in a module that declares its own, and
# tests/logos/pass/vec_usage.logos declares exactly that and is green. Same for
# the one open-coded copy of the three lines outside all five constructors,
# sema_expr.cpp:11597 in the struct-literal lowering, where `sname` is
# user-written and the resolution is the correct one. Filed with #98/#100.
#
# CONTROLS, each a full rebuild so the stdlib archives match the compiler under
# test (a revert measured against prebuilt archives proves nothing):
#   * `synth_owner_pkg_("WritStatic")` -> a nonce package: the diagnostic's right
#     side follows it verbatim, and the 53-target build REDS at
#     stdlib/mem/core/any/any.logos:48 and stdlib/mem/bt/storecfg.logos:523. The site
#     fires and the table value is what reaches the comparison.
#   * `WritStatic` sites reverted: fail/synth_pkg_writstatic_homonym REDS, its
#     _ctl stays green.
#   * `Type`'s 17 sites reverted: pass/synth_pkg_type_homonym REDS
#     (`field read: struct 'Type' has no field 'size'`), _ctl green.
#   * `IdentSpan` reverted: pass/synth_pkg_identspan_quote REDS with exactly the
#     censused malfunction (`mlir_gen: struct 't.IdentSpan' has no field 'ptr'`
#     -> `let __qei_2 initializer produced no value - statement DROPPED`), _ctl
#     green.
#   * `WSchemaH` / `Writ` / `Allocator` -> nonce packages: build rc 0 and 1203
#     targeted tests green. Their package is UNOBSERVED on every path the tree
#     exercises. Converted anyway (the table is the point), but recorded as
#     UNPROVEN-FIRING rather than claimed inert.
#
# +6 fixtures (4 pass, 2 fail), all with `_ctl` twins under names in no compiler
# table, all asserting an observable VALUE and not an exit code — a `mlir_gen:`
# line does not fail a compile (#103), so rc alone proves nothing in this class:
#   tests/logos/fail/synth_pkg_writstatic_homonym.logos       (+_ctl)
#   tests/logos/pass/synth_pkg_type_homonym.logos             (+_ctl)
#   tests/logos/pass/synth_pkg_identspan_quote.logos          (+_ctl)
# PREDICTED 7452 / 3769 / 44 BEFORE reconfiguring (+4 pass, +2 fail, none
# declaring tier_commit); MEASURED 7452 / 3769 / 44 by `ctest -N`.
#
# RESIDUAL, measured, NOT closed here: a `struct QuoteItemBlob` homonym over the
# quote_item path still fails (`'logos_lang…mem$dealloc__f__pmut_u8' does not
# reference a valid function` -> `mlir_gen: module verification failed`) while
# its `ZqQib9` control compiles. It failed before this round too (with a
# different diagnostic), so it is not a regression; the residual binding is not
# in the synthesis constructor. No fixture pins it — a green test asserting a
# defect is worse than none.
# 2026-08-22 (#99 POST-VERIFY — the round's own adversarial verify REFUTED its
# partition, and this is what was done about it before committing.
#
#   1. `is_writ_static` was filed QUALIFIED-strict, "the census saw that package
#      and nothing else". The census is a statement about the CORPUS, and the
#      corpus contains no user `struct WritStatic` — the same construction that
#      hid the AnyVal defect for as long as it existed. A 4-line paired probe
#      admits the homonym, prints `mlir_gen: struct '<pkg>.WritStatic' has no
#      field 'ptr'`, writes the object and exits 0; the binary then reads a
#      field that was never stored. Nine other stdlib names and a nonce refuse
#      identically.
#      DIAGNOSED ONE LAYER DOWN and filed as #102: the root is not the
#      predicate but `make_struct_type(name, pkg={})`, which resolves an omitted
#      package via `resolve_struct_pkg_` BY BARE NAME against the module under
#      compilation — so a type the COMPILER synthesises for itself is handed the
#      USER's package and becomes the user's type. 40 package-less sites over 11
#      names (Type 17, WritStatic 8, AnyVal 4, ExprBlob 3, Ident 2, WSchemaH,
#      Writ, QuoteItemBlob, IdentSpan, DataRef, Allocator 1 each). Landed here:
#      only the hardcoded `struct_types_.find("WritStatic")` in mlir_gen_expr,
#      now qualified-first / bare-last. That is a correct hardening and it does
#      NOT close #102 — the admission happens in sema, before mlir_gen runs.
#
#   2. FACT 4's widened matcher had a blind spot over sites THIS ROUND ITSELF
#      CONVERTED: the argument pattern barred parens, so
#      `type_str(recv_t.pointee()) == "AnyVal"` was invisible, and HEAD carried
#      two of them in mlir_gen_expr.cpp. The ledger had claimed the widening
#      "exposes eight sites" and stated no residual. Now one level of nesting is
#      matched, the reversed operand order (`"X" == t.struct_name()`) is matched
#      too, and the four spellings that still evade are written down as an
#      HONEST LIMIT at the site with the reason each is or is not chased.
#      Bitten: nested-paren plant -> rc 1 naming the file; reversed-operand
#      plant -> rc 1; restore -> rc 0. Roster re-derived with `--scan-raw`.
#
#   3. Filed, not fixed: #103 (56 `mlir_gen:` diagnostics do not fail the
#      compile — the object is written and logosc exits 0, which is WHY both
#      wrong answers were invisible to a corpus that asserts exit codes) and
#      #104 (capturing a genuine StringView into a writ literal SIGSEGVs the
#      compiler — the "capability" #99 cited as the reason not to delete
#      `is_string_view` has never worked; nothing in the corpus reaches it).
# Registry unchanged by this addendum: 7446 / 3763 / 44, measured by ctest -N.
# 2026-08-22 (#99 — THE NINE BARE-NAME TYPE PREDICATES. `is_named_struct(t,name)`
# in sema_impl.hpp matches a BARE struct name, and nine predicates were built on
# it two lines below `is_stdlib_box`, whose comment already spells out why that
# is wrong: "Matching by bare name would let a user `struct Box` in their own
# package hijack the box special-casing". `is_anyval` was the live wrong answer:
# it decides a REPRESENTATION (i32 everywhere, layout {4,4}, "no interior
# pointers", a skipped fn-arg slot), so a user `struct AnyVal { raw: i64 }`
# printed `raw=-8757281498698088448` and exited 1, silently, the value varying
# run to run.
#
# THE OWNING PACKAGES WERE MEASURED, NOT READ OFF THE DIRECTORY TREE, and the
# tree would have lied about five of them: ExprBlob/QuoteItemBlob/ItemList/Ident
# all declare `package logos.std.compiler.metaprog`, not `logos.mem.compiler.
# metaprog.ast` / `...itemlist` / `...tokens`. `Ident` is declared TWICE in
# stdlib — stdlib/mem/core/compiler/tokens/tokens.logos:79 and
# stdlib/mem/core/compiler/metaprog/ast.logos:158, in different packages — so no
# single grep could have answered it; an instrumented build — every predicate logging
# the pkg of each type it accepted, over a full 53-target stdlib+examples build
# AND over all 7406 corpus .logos (5887 of which compile) — gave the roster:
#   is_anyval          <EMPTY>                       (no declaration exists)
#   is_writ_static     logos.lang.writ.wstatic
#   is_ident           logos.std.compiler.metaprog   (NOT ...tokens)
#   is_exprblob        logos.std.compiler.metaprog
#   is_quote_item_blob logos.std.compiler.metaprog
#   is_item_list       logos.std.compiler.metaprog
#   is_writ            never answered YES
#   is_string_view     never answered YES
#   is_dataref         never answered YES
# THE RED LIST PER PREDICATE IS THEREFORE EMPTY BY MEASUREMENT — the census is a
# stronger instrument than a post-hoc red list, because it enumerates what the
# predicate ACCEPTED rather than what happened to break. Each conversion still
# got its own full rebuild (~3m45 each, 9 of them) with
# `ctest -j32 -R "writ|anyval|metaprog|quote|ir_"` (431/431) between.
#
# THE PARTITION SUMS TO NINE. 8 QUALIFIED, 1 DELETED:
#   is_anyval          QUALIFIED on `pkg.empty()` — and that is the
#                      DISCRIMINATOR here, not a tolerance hatch: `struct AnyVal`
#                      is declared in NO .logos anywhere (stdlib, tests, and the
#                      6132 generated units the facts tier emits
#                      all hold zero), so the compiler's own un-packaged
#                      make_struct_type("AnyVal") is the only legitimate subject.
#   is_writ_static / is_ident / is_exprblob / is_quote_item_blob / is_item_list
#                      QUALIFIED, STRICT (no `pkg.empty()` arm): the census saw
#                      an empty package for none of them, so an empty-tolerating
#                      hatch would have had no measured user.
#   is_writ / is_string_view
#                      QUALIFIED, cell UNEXERCISED-NOT-DEAD. Never answered YES,
#                      but their TYPES are live in stdlib; what no corpus program
#                      does is take the one path that asks (a bare-`Writ` freeze,
#                      a StringView writ-capture). Deleting would retire a
#                      capability on the strength of a corpus gap; qualifying
#                      removes the hazard and keeps it. Said out loud because it
#                      is the one place this round did NOT delete a zero-firing
#                      arm.
#   is_dataref         DELETED, with both arms it gated (try_dataref_field_write
#                      in sema_stmt + its call, and the ergonomic field read in
#                      sema_expr). Its cell is different from the two above: the
#                      SUBJECT cannot exist. `struct DataRef` is declared nowhere
#                      in the tree and the compiler never synthesises one, so this
#                      was not an unexercised path but an arm no program can
#                      reach — kept alive only by a bare name a user `struct
#                      DataRef` could have walked into, which would have fired an
#                      unsafe `.mut_ptr()`/`.ptr()` desugar on a stranger's struct.
#
# THE FOUR FREE-FUNCTION SITES, AND FOUR MORE THE TASK DID NOT NAME.
# mlir_gen.cpp:934/943/1109 (`type_str(recv_ty) == "AnyVal"`) and :1189
# (`gen_struct_lit`'s `if (name == "AnyVal")`, which sat AHEAD of the qualified
# `mlir_struct_key` probe three lines below it) all now go through the
# pkg-checked `is_anyval`; :1189's arm is DELETED outright (below). The same
# channel had four more bare sites in mlir_gen_fn.cpp:67, mlir_gen_stmt.cpp:1800,
# mlir_gen_types.cpp:246 and mlir_gen_expr.cpp:2945 (`strip_struct_pkg(tname) ==
# "AnyVal"` — the strip is what made it bare; it now compares the UNSTRIPPED mlir
# key, and the synthesised AnyVal's key IS the bare name while a user's is
# "<pkg>.AnyVal"), plus two `.struct_name() == "StringView"` writ-capture sites
# in mlir_gen_expr.cpp that EXTRACT fields 0 and 1 out of whatever they are
# handed. All closed.
#
# THE DEAD ARM, MEASURED AND DELETED. `gen_struct_lit`'s AnyVal arm existed
# because "Writ source still spells it as a struct literal". `AnyVal {` occurs in
# ZERO stdlib modules, ZERO of the 6132 generated units, and exactly one .logos
# tree-wide: tests/logos/ir/param_attrs_freeze_lattice.logos, which DECLARES ITS
# OWN `struct AnyVal { raw: i64 }`. The instrumented build confirmed the arm's
# only firing site corpus-wide was that user struct's `main` — the very case it
# miscompiles. Zero firings for its stated purpose, so DELETED, not shipped
# guarded.
#
# AND THE PIN THAT ASSERTED THE DEFECT IS RE-AIMED, NOT PRESERVED.
# param_attrs_freeze_lattice.check:147 pinned `align 4 dereferenceable(4)` for
# `axis_anyval` and the comment above it called that 4/4 "the discriminator"
# — i.e. the .check asserted, as expected output, that the compiler had given a
# user's 8-byte struct its own internal 4-byte representation. It now pins
# `align 8 dereferenceable(8)`, and the axis is re-aimed to the NEGATIVE
# direction: drop the qualification and the line goes back to 4/4 and red. The
# `; AXIS axis_anyval` marker and freeze_arms.ledger row 2 are unchanged — the
# arm still exists, it is only qualified — and the pre-existing HONEST LIMIT
# (the Struct arm answers Freeze for `{raw:i64}` too, so this line never pinned
# the arm's EXISTENCE) is carried over verbatim.
#
# THE GATE THAT SHOULD HAVE CAUGHT IT, WIDENED AND BITTEN.
# key_identity_scan.py's FACT 4 matched `name == "X"` and `.type_str() == "X"`
# but NOT the free-function `type_str(recv_ty) == "X"`, so three of the four
# mlir_gen.cpp sites were invisible while the fourth was counted — which is
# exactly how the file's #SCAN row read green over a live silent miscompile.
# SCAN_FREE added (7 free-function name producers, BOTH `==` and `!=`). Over the
# HEAD tree the widening exposes EIGHT previously-invisible sites: mlir_gen.cpp
# 1->4, mlir_gen_expr.cpp 5->8, mlir_gen_types.cpp 1->2, and mlir_gen_fn.cpp /
# mlir_gen_stmt.cpp 0->1 each (two files that had NO row at all and so could not
# have gone red). BITTEN two ways: the pre-fix mlir_gen.cpp reads `1 f40e89e1`
# under the old matcher and `4 7fe89614` under the widened one; and a planted
# `type_str(p) == "ZzBiteProbe"` in module_loader.cpp reds the lint (rc 1,
# naming the file), restored rc 0. Roster re-derived with `--scan-raw`: 19 rows
# -> 18 (mlir_gen.cpp RETIRED at zero, mlir_gen_expr.cpp 5->2, mlir_gen_impl.hpp
# 1->2 for the two pkg-checked predicates).
#
# +2 registered tests (the homonym PAIR below), pass fixtures, so ALL and
# NOIMPORTED move and tier_commit does not. PREDICTED 7446 / 3763 / 44 BEFORE
# the reconfigure and measured identical after, by direct `ctest -N`, not by
# addition.
#   tests/logos/pass/anyval_homonym_repr.logos      (+ .expected)
#   tests/logos/pass/anyval_homonym_repr_ctl.logos  (+ .expected)
# THE ADMIT ASSERTS AN OBSERVABLE VALUE, not an exit code: `raw: i64` set to
# 4294967296 = 1<<32, whose whole content lives ABOVE the low 32 bits, so it
# survives iff the field really is 8 bytes. `_ctl` is the same program under
# `ZqAnyVal`, in no compiler table. CONTROL REVERT recorded in the task notes:
# with `is_anyval` put back to the bare form the homonym goes red and the
# control stays green.
# ⚠ EIGHT OF THE NINE HAVE NO FIXTURE, AND THE PROGRAMS THAT TRIED ARE THE
# EVIDENCE. A homonym/control pair was written for all nine names in the same
# shape as the AnyVal pair (a `{ pub raw: i64 }` struct, the 1<<32 payload, a
# printed field read); only AnyVal bit — the other eight compiled and ran
# correctly on the PRE-fix compiler, because a plain struct never reaches their
# sites. A second attempt put a user `struct ItemList` in a module that imports
# `logos.std.compiler.metaprog` and drives the metaprog machinery: also green.
# Those sites are reached only through `macro_info->ret_type` on a real macro
# dispatch, and a module cannot both import the package that declares the name
# and declare it itself. So the eight are converted DEFENSIVELY, on the census,
# and the honest statement is that no fixture in this corpus can see either
# direction for them.
# 2026-08-21 (#85 residue — ONE SCHEDULER, the lint. The conversion round closed
# the three CORPUS-CENSUS gates but left the CLASS standing: three registered
# gates still run `xargs -P` from inside a ctest slot, which is the shape that
# produced #82 in one direction and the serial-for-nothing case in the other.
# The population is a grep, so the recorded rule is sweep-and-gate. The three
# are not pure folds (plan_independence recompiles each fixture a second time
# with FORCED flags — a different compile from the one the fixture's own test
# runs), so they are sized as #101 and pinned as OPEN rows instead of converted
# here. The lint reds BOTH directions: a new fan-out in any registered script,
# and an OPEN row whose subject stopped fanning out, so the rows cannot rot.
# Bitten in three shapes (new xargs in a converted gate -> rc 1 naming it; an
# OPEN row gone stale -> rc 1; the registration read broken -> rc 2), restore
# green. One measured FALSE POSITIVE was fixed at the matcher rather than by
# exempting the file: `&&` at a line end is a continued boolean, not a
# background job, and it fired on an awk one-liner in flat_body_gate.sh — an
# exemption there would have hidden a real `&` in the same file.
#   tests/logos/one_scheduler_lint.sh                       (new, tier_commit)
# +1 registered test in all three columns; measured by direct `ctest -N`, not
# by addition: 7444 / 3761 / 44.
#
# TWO HOLES THE ROUND'S OWN VERIFY MEASURED IN facts_require, closed here:
#   `plan.err` was consumed by the door census and NOT required — deleting one
#   fixture's left the gate rc 0 and green with a `grep: No such file` on a
#   stderr nobody reads. It is now required with `rc`, `stamp` and `gen/`.
#   `args` was RECORDED so a fold "can say what it folded over" and never read
#   — the verify wrote `-lTOTALLY_BOGUS` into a fixture's and every fold stayed
#   green and byte-identical. Its md5 is now a third stamp line, so the
#   existing staleness check covers it. A recorded fact no consumer checks is
#   not a fact, it is a comment — and this one carries the archive map the door
#   gate's own argument rests on.
# 2026-08-21 (task #85, TEST INFRA — THE SWEEP GATES STOP BEING A SECOND
# SCHEDULER. Victor: «зачем там shell-скрипты, когда тесты запускаются
# ctest-ом?» / «короче, xargs тебе вообще не надо». +5 tests, tier_commit.
#   THE DEFECT, NOT MERELY SLOW. Three census gates each swept a fixture corpus
#     with a `one()` worker of their own behind `xargs -0 -P "$SWEEP_P"`, with
#     `SWEEP_P` picked from LOGOS_GATE_SWEEP_P / CTEST_INTERACTIVE_DEBUG_MODE /
#     nproc. #82's "serial under ctest" was a patch on the seam between TWO
#     schedulers: `ctest -j32 -R "logos_09_pull_shape|logos_09_plan_ground
#     _census"` selected two tests, held 32 idle slots and ran two `logosc`
#     processes for ~19 minutes. And all 2636 of those compiles were RECOMPILES
#     — the ordinary per-fixture ctest test already compiles every one of these
#     fixtures; run_test.sh simply did not pass `--gen-dir`.
#   THE SHAPE NOW.
#     tests/logos/facts_emit.sh   the ONE compile, with `--gen-dir` and
#       LOGOS_TRACE_PLAN=1, writing gen/ (unit by unit — the three gates scope
#       units differently and the scoping is load-bearing), plan.err, rc, args
#       and a STAMP, into a durable per-fixture dir under the BUILD tree.
#     tests/logos/run_test.sh     pass mode calls it when LOGOS_FACTS_DIR is
#       set; unset, byte-for-byte the old behaviour (a hand invocation stays
#       clean). Trace lines are dropped from the compile-failure message —
#       `[plan] ` is that channel's only spelling.
#     tests/logos/facts_fold.sh   `facts_require`, sourced by all three gates:
#       the population's expected list is derived exactly as before and EVERY
#       missing or wrongly-stamped member is named at exit 2. This is the
#       gate-lie the change had to not introduce — SILENCE READ AS ZERO, "not
#       selected under -R" reading as "no doors here".
#     tests/logos/CMakeLists.txt  every `tests/logos/pass` test is
#       FIXTURES_SETUP for `logos_facts_all` (and for `logos_facts_glob` if it
#       is `wql_*`/`deem_*`); the gates declare FIXTURES_REQUIRED. Five
#       `pass/*.logos` have no `.expected` and so no corpus test — all five in
#       unregistered.ledger — so `logos_09_facts_<base>` is registered for them
#       FROM THE SAME GLOB, derived and not listed. Without that the door census
#       would have measured 2249 of 2254 or reddened forever.
#   DELETED ENTIRELY, zero live hits left in the tree (15 remaining mentions are
#     all comments recording the history): the three `one()` workers, `xargs`,
#     `SWEEP_P`, `LOGOS_GATE_SWEEP_P`, the `CTEST_INTERACTIVE_DEBUG_MODE`
#     branch, `PROCESSORS 8`, the `PRESWEPT` hooks, `LOGOS_DOOR_SWEEP_OUT`, and
#     direct_door_census_gate.sh's hand-copy of `logos_pass_extra_args` (the
#     archive map — twenty-odd `-l` lines, the `memoria_` prefix rule and the
#     `--test` rule, a mirror its own comment admitted drifts).
#   ⚠ THE OLD `PRESWEPT` HOOK WAS ITSELF THE LIE. pull_shape_gate.sh set
#     `NFIX=0`, `cp "$PRESWEPT"/*.user 2>/dev/null`, and SKIPPED the probe-
#     completeness check — fed 3 fixtures it measured 3 and reported green.
#     There is one path now, and the refusals run on it.
#   TWO PINS MOVED, PREDICTED AND PROVED BY CONTROL. Riding the fixture's own
#     test means inheriting its `-l` archives, so the two GLOB fixtures the old
#     sweep could not compile now do. `wql_wref_field_pkg` emits 0 gen units and
#     0 trace lines (measured) and moves nothing; every delta is
#     `wql_mapping_cross_module_e2e`'s own 7 units / 25 trace lines.
#     CONTROL: the facts tree copied, that fixture's gen/ + plan.err emptied and
#     rc set back to 4 — exactly the state the failed compile left — and both
#     gates re-run against the copy: rc 0, output BYTE-IDENTICAL to HEAD
#     1711035e. So nothing else moved, and NO per-fixture plan-vs-artifact
#     identity moved at all.
#       tests/logos/pull_shape_gate.sh   dumps 174->175 · walks_total
#         3301->3313 · walks_internal 2513->2517 · walks_fixpoint 610->618.
#         Every other pin unmoved (nb_pull, nb_forward, SliceStream, .next()
#         and its four classes, walks_param/field/unclaimed, all door pins).
#       tests/logos/plan_ground_census_gate.sh  EXPECT_FAILED {the two} -> {} ·
#         OUTQ 609->610 · OUTR/RLND 45->46 · OUTHEAD "query output" 481->482,
#         "rel result" 45->46 · FPACC 84->85 · ARRANGE/INDEX 599->602 ·
#         HASHJOIN 496->499 · NOMAT container 76->77 · REFUSED 492->493 ·
#         DXWHY "borrows" 18->19 · FPHEAD derived-frontier 222->223,
#         novelty-set 218->219, frontier 176->177, rel-dedup-set 45->46.
#         EXPECT_FIXTURES stays 191 — the population was never what was missing.
#       tests/logos/direct_door_census_gate.sh  NOTHING MOVED. Output BYTE-
#         IDENTICAL: corpus 2254 = glob 191 + nonglob 2063 · unswept 0 ·
#         doors 36 = glob 10 + nonglob 26 · plan 36 · non-deem residual 1/1.
#   BITE TABLE — the missing-facts refusal is the new assertion, so it is the
#   one bitten, on sandbox COPIES of the facts tree (the real tree untouched):
#     A  delete deem_pipeline_chain's facts        pull_shape   rc 2, named
#     B  delete a second one                       plan_ground  rc 2, both named
#     C  delete a NON-glob fixture (`hello`)        direct_door  rc 2, named
#     D  delete a LEDGER fixture (lforge_manifest) direct_door  rc 2, named
#        — the leg that proves the five no-.expected fixtures are covered
#     E  forge one stamp (`logosc 1 1`)            direct_door  rc 2, "facts
#        from a DIFFERENT tree", the fixture named
#     restore -> rc 0, the green checkpoint, after every leg.
#   AND ON THE REAL TREE: the `deem_source_size` facts directory (under the
#     BUILD tree's facts root, not the source tree) deleted ->
#     pull_shape rc 2 naming it; then `ctest -R '^logos_09_pull_shape$'` ->
#     FIXTURES_REQUIRED re-ran the producer and the gate passed. The regenerated
#     facts differ from the deleted ones in ONE byte-range: logosc's own
#     `logosc: wrote /tmp/tmp.XXXX/test.o` line in plan.err (a mktemp path). Every
#     gen unit, the rc, args, stamp and every `[plan] ` line byte-identical.
#   WALL-CLOCK, same box, idle, `-j32`:
#     BEFORE (each gate standalone, its own sweep at -P32, compiles included)
#       pull_shape 60 s · plan_ground 61 s · direct_door 249 s = 370 s, and that
#       is BEFORE the 2254-test pass corpus runs at all. Under ctest the two
#       glob gates ran serially by design: the `-j32 -R` two-gate case #82 was
#       patching took ~19 min.
#     AFTER (`ctest -j32 -R '^logos_09_(pull_shape|plan_ground_census|direct_
#       door_census)$'` = 2257 tests: 2254 pass fixtures COMPILED, LINKED and
#       RUN, the 5 facts tests, and all three gates)
#       285.5 s total. The folds themselves: pull_shape 5.0 s ·
#       direct_door 19.8 s · plan_ground 22.8 s = 47.6 s.
#   TIMEOUTS RE-PRICED DOWN (a strengthening, not a relaxation): all three
#     1800 -> 300, and `PROCESSORS 8` dropped. The compiles these gates no
#     longer run are timed by their own tests at 120 s each.
#   THE FIVE FACTS TESTS ARE THE +5 IN THE THREE NUMBERS ABOVE
#     (7438->7443, 3755->3760, 38->43), predicted before the gate was re-run.
#     They assert only what the door census already asserted about all 2254
#     (`unswept` pinned 0): the compiler accepts the file. They do NOT discharge
#     unregistered.ledger — there is still no `.expected` and nothing compares
#     an exit code or a stdout.
#   MEASURED AND LEFT ALONE, a pre-existing drift found en route: the prose
#     table at the head of pull_shape_gate.sh says `next_batch() calls 1040 /
#     PULLS 1030`, while the PIN block says `nb_pull 1031` and the gate measures
#     1041/1031 — the table went stale at the V2-M1 round and no clause reads
#     it. Not touched here: a number I did not derive is not a number I may
#     re-type.
#   L1 732/732 · L2 2336/2336 · `ctest -j32 -L fail` 1440/1440 · the three gates
#     green both standalone and under ctest. logos_00_gate_lint and
#     logos_00_census_pin both reddened first and were fixed at the class:
#     facts_fold.sh into NOT_GATES with its ground (a sourced library with no
#     main — R5), an inline `# lint:exit-ok` on facts_emit.sh's `exit "$rc"`
#     (R1 — a real wait status, captured at `$?`), and the registry pin above.
# 2026-08-21 (CLASS SWEEP A, THE GATE — the class is now held by a census, not
# by the memory of the six rounds that found it. +1 test, tier_commit, 0.94 s.
#   THE INSTRUMENT: tests/logos/key_identity_lint.sh + key_identity_scan.py,
#     pinned by tests/logos/key_identity.ledger. Registered in
#     tests/logos/CMakeLists.txt as logos_00_key_identity_lint.
#   POPULATION, DERIVED, NEVER LISTED. Subject = an access into a string-keyed
#     container whose KEY EXPRESSION is built by an ENTITY-NAME producer and not
#     by a package-qualifying primitive. The container set is grepped from the
#     tree (StrMap/StrSet included — impls_, traits_, coherence_keys_ and
#     cfg_features_ are spelled that way and are INVISIBLE to a `<std::string`
#     grep, so a lint built on the headline grep would not see #88 at all). The
#     QUALIFIER set is a FIXPOINT seeded by sema_key/qualify_pkg, because
#     mlir_struct_key IS qualify_pkg under another name: 6 keymakers, 18 probes,
#     both reviewable. ⚠ The probe half is ONE HOP, not a fixpoint — the
#     transitive version was MEASURED and ran away, marking all 41 rows "safe".
#   RESULT: 41 rows / 44 sites over 12 files. Cells O 20, B#98 8, D 6, B#88 3,
#     B#90 2, Q 2. The naive population (every std::*map<std::string,…>) is 352
#     declarations / 1,554 sites / 1,519 textually bare — a 372-row ledger is the
#     rubber stamp separator_split_lint.sh refused when it declined `::`.
#   NO UNCHECKED HATCH. O (qualified probe first, bare slot last) and Q (key is a
#     mangled link name) are DERIVED — the ledger can only agree, never assert.
#     D and B#nn demand a `KEY-IDENTITY:` ground comment AT THE SITE, and B#nn's
#     task number must match on both sides. `!UNGROUNDED` is refused BY NAME on
#     either side, so pasting one into the ledger cannot silence a site.
#   FACT 3 — THE SCAN-BY-NAME HALF, which has no map in it and produced the
#     WRONG ANSWER. Pinned structurally: 14 `callee == "<lit>"` inside the
#     `if (!builtin_shadowed)` guard, 66 inside lower_type_intrinsic, 11
#     unguarded; both guards asserted present.
#   IT EARNED ITS KEEP AT BIRTH: filed task #98 — sema.cpp ~8516 and
#     sema_collect.cpp ~4741 probe BARE FIRST, qualified last, the documented
#     order property inverted, with the sites' own comments stating it.
#   BITE TABLE — every assertion perturbed in a sandbox copy of the tree
#   (/home/logos/sandbox/gateA/bite), md5-restored after each:
#     B1  new unqualified lookup added          rc 1, names the site
#     B2  new QUALIFIED lookup added            rc 0  (no false positive)
#     B3  an existing site converted away       rc 1  (held both directions)
#     B4  qualified probe inside find_struct_it rc 1  (4 call sites flip out of O)
#         deleted
#     B5  a KEY-IDENTITY ground comment deleted rc 1, names the site
#     B5b the ground renumbered #90 -> #77      rc 1  (one side only)
#     B6  !UNGROUNDED pasted into the ledger    rc 1  (the hatch, refused by name)
#     B7  bare-callee compare outside guards    rc 1  (unguarded 11 -> 12)
#     B8  `if (!builtin_shadowed)` deleted      rc 1
#     B9  bare_intrinsic stops yielding         rc 1
#     B10 lower_type_intrinsic early return cut rc 1
#     B11 subject does not resolve              rc 2
#     B12 ledger does not resolve               rc 2
#     B13 subject resolves but is EMPTY         rc 2
#     B14 registries but zero subjects          rc 2  (never reads as a pass)
#     B15 scanner's producer regex neutered     rc 2  (canary: saw 0, wants 3)
#     B16 scanner stops stripping // comments   rc 2  (canary: saw 4, wants 3)
#     B17 scanner forgets the qualifier roots   rc 2  (canary: saw 5, wants 3)
#   ⚠ THE CANARY LIED FIRST. Its original form counted output LINES and was
#     blind to B16 exactly: with stripping off, the `//` plant and the block-
#     comment plant share one (file, registry, cell, key) ROW, so the row count
#     stayed 3 and the canary passed a scanner that had lost comment handling.
#     It now sums the SITE column. Recorded because the failure is the lesson:
#     a canary that counts the wrong thing certifies the tree it cannot see.
#   ⚠ WHAT THE LINT DOES NOT COVER, so nobody reads it as total: keys LAUNDERED
#     THROUGH A LOCAL are invisible (sema.cpp's `std::string n{ft.struct_name()};
#     impls_.count("StableLayout::" + n)` — an UNDER-count, the same blind spot
#     separator_split_lint.sh records for its own pattern); `/* */` blocks count
#     as live code (over-count, the safe direction); and the scan-by-name
#     sub-population is held structurally by FACT 3, not censused.
#   No compiler behaviour changed this round: the src/compiler edits are the 19
#   ground COMMENTS the cells demand. Full build rc 0, all 53 targets.

# 2026-08-21 (CLASS SWEEP A — "a lookup KEY is not an IDENTITY", sites b1/b2/b5
# of the consequence-ordered cell (b). Three conversions, each landed and
# measured on its own full rebuild of all 53 targets with the other two in place.
#   b1 THE INTRINSIC TABLES. sema's ~66 `callee == "<bare name>"` intercepts run
#      BEFORE resolve_function_call, and mlir_gen recovers a bare name by
#      STRIPPING THE PACKAGE off the mangled callee, so a user package's
#      `fn popcount_u64` was emitted, never called, and the call site became
#      llvm.intr.ctpop with NO diagnostic. Sema now yields to a non-extern
#      definition from a non-stdlib package (SemaChecker::builtin_name_shadowed);
#      mlir_gen strips only when the callee is unmangled or `logos.*`-mangled.
#      An `extern fn` of an intrinsic name is deliberately NOT a shadow — it
#      names the very runtime symbol the op replaces — and that exemption is
#      probed in the ABUSE direction by the arm-fires fixture and the gate.
#   b2 THE COPY VERDICT AND THE FIELD-DROP WALK. `copy_types_` held only the
#      BARE struct name and `all_struct_defs_` carries a first-registered-wins
#      bare alias, so a user struct sharing a stdlib name was judged Copy AND had
#      the stdlib's field list read for its drop walk: the destructor of a
#      Drop-carrying field ran ZERO times and a use-after-move was admitted.
#      SWEEP over all 421 stdlib struct names, one program each, drop glue
#      counted by an observable side effect: 99 RED before, 5 RED after — and the
#      five (Formatter, String, WArray, WMap, WString) REFUSE for two OTHER open
#      classes (the print!-expansion `let __buf: String` quote channel, and a
#      mono duplicate-mangling abort), not silently.
#   b5 THE impls_ TARGET HALF (task #88). `Trait::Target` with a bare target made
#      the stdlib's `Copy::TypeId` meet a user `Drop::TypeId`, and the stdlib's
#      `Drop::String` meet a user one. `target_typeref` cannot answer (measured
#      null for all 421 plain impls), so the identity is captured at collect time
#      as SemaImplInfo::target_pkg — non-empty exactly when THIS package declares
#      a type of that name. coherence_keys_ is RE-keyed by it; the E0184 arm
#      compares it. impls_ itself keeps its bare key: the ~50 bare stdlib trait
#      probes named at the insert site are correct only because that trait owns
#      the bare slot, and re-keying would silence them. SWEEP: 6/421 refused
#      before, 0/421 after; the genuine local `impl Copy` + `impl Drop` pair and
#      a genuine duplicate impl both still refuse.
# PREDICTED +13/+13/+1 (7424/3741/36 -> 7437/3754/37) before the reconfigure and
# MET exactly. THIRTEEN new registry entries: eleven pass fixtures, one fail
# fixture, and one gate test.
#   b1 tests/logos/pass/intrinsic_bare_name_homonym_sema.logos      (was rc 1,
#        printed ctpop(3)=2 where the body returns 3007)
#      tests/logos/pass/intrinsic_bare_name_homonym_sema_ctl.logos
#      tests/logos/pass/intrinsic_bare_name_homonym_mlirgen.logos   (was rc 1)
#      tests/logos/pass/intrinsic_bare_name_homonym_mlirgen_ctl.logos
#      tests/logos/pass/intrinsic_bare_name_no_homonym_arm_fires.logos (the arm
#        still fires, BY VALUE, and the extern exemption is abused on purpose)
#      tests/logos/intrinsic_bare_name_binding_gate.sh -> the new tier_commit
#        test logos_00_intrinsic_bare_name_binding: asserts the RELOCATION out of
#        `main` and the undefined-symbol list, because the pre-fix compiler
#        emitted the user's fn as a DEFINED symbol and never called it.
#        ⚠ ITS FIRST DRAFT PASSED ON THE CONTROL REVERT — it grepped the whole
#        `objdump -dr`, which prints a header line per DEFINED symbol, so it
#        matched the defect. It now greps ONLY relocation lines; that is why the
#        control revert is run before the gate is believed.
#   b2 tests/logos/pass/copy_verdict_homonym_drop_glue.logos        (printed
#        nothing; the control printed `D7 D7`)
#      tests/logos/pass/copy_verdict_homonym_drop_glue_ctl.logos
#      tests/logos/fail/copy_verdict_homonym_use_after_move_fail.logos (compiled
#        clean at rc 0 — the admitted use-after-move no pass fixture can see)
#   b5 tests/logos/pass/impl_target_homonym_drop.logos              (was rc 1)
#      tests/logos/pass/impl_target_homonym_drop_ctl.logos
#      tests/logos/pass/impl_target_homonym_copy_verdict.logos      (was rc 1)
#      tests/logos/pass/impl_target_homonym_copy_verdict_ctl.logos
# ⚠ b1's cell-(a) claim, checked in the ABUSE direction and left UNCONVERTED:
# the mlir_gen `match_intr` family (`__vtable_of__`, `__dyn_from_parts__`,
# `__dyn_data__`) is compiler-synthesized under a leading-dunder spelling and
# was not converted; no program in this round provoked it.
# ⚠ NOT closed this round, with repros: task #90 (closure_kind_ keyed by
# type_str(signature)) — the read site, check_type_bounds, receives only a
# TypeRef and every one of its ~10 callers passes (name, type_params, args) with
# no argument expression, so nothing short of giving a closure LITERAL an
# identity that survives to the bound check repairs it. That is a type-identity
# change with mono/mangling reach. The site's own comment already says so; this
# round CONFIRMED the refusal is live (rc 1 with the sibling closure present,
# rc 0 with it deleted) and did not weaken anything to hide it.
# ⚠ AND ONE FINDING OUTSIDE THIS CLASS, recorded not fixed: 56 `mlir_gen: …`
# diagnostics do not set the exit code. b2's conversion removed the specific
# diagnostics that made it visible here (the stdlib field list crossing onto a
# user homonym), but the exit-code plumbing is untouched and belongs to
# the exit-code-gate-lies class, which already has logos_00_mlir_gen_exit_code.
# 2026-08-21 (#95 diagnostic RE-SPELLING — the aggregate-slot refusal stopped
# impersonating the type-mismatch verdict. The two new emitters spelled
# `expected {}, got {}`, which scripts/lint-mismatch-monopoly.sh reserves for
# SemaChecker::expect_type — it counted three emitters and redded L4. The lint's
# ground is that a position wanting to reject must route through the JUDGMENT,
# not re-implement its verdict; and this refusal is a DIFFERENT verdict (the
# types are not merely unequal — the slot is not a coercion site and the trait
# is not implemented, so the element's vtable half would be uninitialised).
# Re-spelled as `slot type X needs an unsize from Y, but the type does not
# implement the trait, …`; the lint reads 1 emitter. Three .expected re-aimed
# under the RE-SPELLING rule (grep of tests/ + *.sh + CMakeLists.txt returned
# exactly these three, all fixture text, no gate pattern):
#   tests/logos/fail/aggregate_unsize_enum_literal_no_impl.expected
#   tests/logos/fail/aggregate_unsize_boxdyn_wrong_trait_fail.expected
#   tests/logos/fail/tuple_dyn_element_no_impl.expected
# No fixture added or removed; the registry counts are unchanged by this note.
# 2026-08-21 (#95 M1/M2/M3 — the three LIVE CRASHES the #95 round's OWN VERIFY
# found inside the #95 landing. All three were in find_uncoerced_aggregate_slot
# or its callers, and all three were the PERMISSIVE direction of a question
# whose `true` is a refusal.
#   M1 the DEPTH CAP admitted on exhaustion — `depth > 8 -> return false` said
#      "no uncoerced slot" when it had merely stopped looking; depth >= 9
#      compiled and SIGSEGVed (rc 139) and the cap also defeated the impl check
#      at depth. Replaced by a NODE BUDGET whose exhaustion REFUSES, plus an
#      `expected == actual` short-circuit so ordinary code never reaches it.
#   M2 the OWNING `Box<dyn>` slot was EXEMPTED as "unmeasured, narrow on
#      purpose"; measured it was rc 139 in three shapes. The literal half now
#      COERCES (the annotated spelling already lowered correctly, which is what
#      settled the decision) and the hoisted half REFUSES.
#   M3 the generic-instance arm was guarded Struct-and-Struct, so an ENUM
#      instance was never walked: `Option<&Sq>` against `Option<&dyn Shape>`
#      compiled and returned the WRONG ANSWER, wrong-trait included. The arm now
#      covers Enum, its type-arg recursion passes at_slot, and an enum LITERAL
#      is stamped at a coercion site like a tuple/array one.)
# PREDICTED +13/+13/0 (7411/3728/36 -> 7424/3741/36) before the reconfigure and
# MET exactly. THIRTEEN new files: ten fail, three pass.
#   M1 tests/logos/fail/aggregate_unsize_deep_nesting_fail.logos      (was 139)
#      tests/logos/fail/aggregate_unsize_deep_wrong_trait_fail.logos  (was 139)
#      tests/logos/fail/aggregate_unsize_deep_array_fail.logos        (was 139)
#      tests/logos/fail/aggregate_unsize_budget_exhausted.logos       (fires the
#        exhaustion arm itself: an alias-doubled 2^11-slot type)
#      tests/logos/pass/aggregate_unsize_deep_nesting_admit.logos     (the SAME
#        depth, built at the coercion site, so it coerces)
#   M2 tests/logos/fail/aggregate_unsize_boxdyn_hoisted_fail.logos    (was 139)
#      tests/logos/fail/aggregate_unsize_boxdyn_hoisted_array_fail.logos (139)
#      tests/logos/fail/aggregate_unsize_boxdyn_wrong_trait_fail.logos (the
#        owning copy of the permissive twin: `Sq: !Other` used to compile)
#      tests/logos/pass/aggregate_unsize_boxdyn_literal_admit.logos   (was 139;
#        pins BOTH the call-site literal and the annotated binding)
#   M3 tests/logos/fail/aggregate_unsize_enum_instance_fail.logos     (was a
#        WRONG ANSWER, rc 1)
#      tests/logos/fail/aggregate_unsize_enum_wrong_trait_fail.logos  (compiled)
#      tests/logos/fail/aggregate_unsize_enum_literal_no_impl.logos   (the enum
#        copy of the permissive twin, opened BY the M3 admit and closed with it)
#      tests/logos/pass/aggregate_unsize_enum_literal_admit.logos     (was rc 1)
# 2026-08-21 (#95 — THE ROOT of the #68 class: `types_compatible`'s
# "Struct -> &dyn Trait coercion (impl check deferred to codegen)" arm is a
# BLANKET ACCEPT, and the Tuple / Array / generic-instance arms walk an
# aggregate ELEMENTWISE into it, so a value already typed as the thin aggregate
# is accepted where the fat one is wanted and NO coercion is ever attempted).
# PREDICTED +7/+7/0 (7404/3721/36 -> 7411/3728/36) before the reconfigure and MET
# exactly. SEVEN new files: six fail, one pass.
#   tests/logos/fail/aggregate_unsize_needs_cast_tuple.logos          (was 139)
#   tests/logos/fail/aggregate_unsize_needs_cast_array.logos          (was 112 —
#     a WRONG ANSWER, not a segfault: same root, different crash shape)
#   tests/logos/fail/aggregate_unsize_needs_cast_enum_payload.logos   (was 139)
#   tests/logos/fail/aggregate_unsize_needs_cast_generic_field.logos  (was 139)
#   tests/logos/fail/aggregate_unsize_needs_cast_wrong_trait.logos    — the
#     PERMISSIVE twin's hoisted half; fail/tuple_dyn_element_no_impl closed only
#     the literal half, which reached a stamp attempt. This one needs no impl
#     question at all.
#   fail/aggregate_unsize_generic_field_literal_overrefusal (now
#     tests/logos/pass/cexp_generic_field_literal_unsize.logos: ADR 0030 C-EXP
#     closed task #96 on 2026-09-30 and it went red as predicted) —
#     ⚠ PINNED AN OVER-REFUSAL ON PURPOSE. Rust accepts it; Logos does not
#     propagate the expectation through a generic struct literal's field, so no
#     literal is in reach where the mismatch surfaces. It ran rc=139 before, so
#     the refusal is strictly better than what it replaces; the fix is an
#     inference change, filed as TASK #96, and this test GOES RED when it lands.
#   tests/logos/pass/aggregate_unsize_literal_and_cast_admit.logos — the admit
#     half, eight groups: the literal at a coercion site (tuple + array), the
#     explicit `as &dyn` hoisted, the SCALAR unsize in both spellings, a plain
#     struct field from a literal, an enum payload from a LITERAL (rc=139 before
#     #95 — the payload site guarded its `expect_type` with the very
#     `types_compatible` that blanket-accepted the pair, so neither the stamp nor
#     the refusal was reachable), a generic field with an explicit cast, and the
#     already-fat / thin-concrete siblings with their sizeof facts (16 vs 24).
# 2026-08-21 (#68 CLASS — an aggregate LITERAL's slot types have no second
# source, so the `&Concrete` -> `&dyn Trait` unsize had to be recorded on the
# LITERAL at the coercion site), PREDICTED +2/+2/0 (7402/3719/36 -> 7404/3721/36)
# before the reconfigure and MET exactly. TWO new files, not three: the third
# fixture of the round, tests/logos/pass/tuple_dyn_element_implicit.logos, was
# already in the 7402 baseline (the earlier, let-only spelling of the fix added
# it) and is EXTENDED here rather than added — it now carries the eight contexts
# the verify measured, each asserting a runtime value.
#   tests/logos/pass/array_dyn_element_implicit.logos  — the ARRAY half of the
#     class: call argument (was 176), struct field (was 139) and assignment (was
#     139), with `let` / `return` kept as the pair that was ALREADY green and is
#     the reason the earlier round concluded "arrays are safe".
#   tests/logos/fail/tuple_dyn_element_no_impl.logos   — the PERMISSIVE twin
#     this round's own probe found: a `&dyn Other` slot fed a `&Sq` that does not
#     implement Other USED TO COMPILE to an object file, because types_compatible
#     blanket-accepts Struct -> TraitObject and defers the impl check to codegen,
#     which in the aggregate case never runs (nothing attempts the coercion).
# 2026-08-21 (#69 class A — a loop body whose fall-through bottom is a `-> !`
# CALL was treated as reaching the back edge), PREDICTED +3/+3/0
# (7399/3716/36 -> 7402/3719/36) before the reconfigure and MET exactly. One
# admit and TWO refuses, because the repair moves the borrow checker in the
# PERMISSIVE direction and one refuse cannot separate the two back-edge
# channels:
#   tests/logos/pass/bc_loop_bot_divergent_call_admit.logos — the admit. Control
#     revert of src/compiler/borrow_check.cpp: rc 1, "use of moved value 'g'".
#   tests/logos/fail/bc_loop_bot_plain_call_refuse.logos — the arm's CONDITION.
#     Same body, tail call returns `i64` instead of `!`: the bottom does reach
#     the back edge and the refusal stands.
#   tests/logos/fail/bc_loop_bot_divergent_no_reinit_refuse.logos — the OTHER
#     channel. The `-> !` tail is present (so the new arm fires) but the
#     `continue` path drops the re-init, so frame1.continue_states still carries
#     the move and the refusal stands. A repair that suppressed the whole back
#     edge on divergence, not just the fall-through arm, would look green
#     without this one.
# The imported red this closes —
# tests/imported/pass/for-loop-while/loop-no-reinit-needed-post-bot-b145.logos —
# is outside every gate, which is why it survived; the admit fixture is the
# gated copy of its shape.
# 2026-08-21 (#68 — a `&dyn` TUPLE ELEMENT with no explicit `as &dyn` cast:
# SIGSEGV, not a diagnostic), PREDICTED +1/+1/0 (7398/3715/36 -> 7399/3716/36)
# before the reconfigure and MET exactly. ONE fixture, and the reason there is no
# refuse twin is stated rather than skipped: this is a CODEGEN repair, not a
# checker rule — the defective spelling was already ACCEPTED by sema and the
# borrow checker and then miscompiled, so there is no refusal to pair with. The
# pair that does the separating work here is admit×admit across the two
# SPELLINGS, and the second half already existed:
#   tests/logos/pass/tuple_dyn_element_implicit.logos — NEW. `(&a, 7i64)` at type
#     `(&dyn Shape, i64)`, plus dyn in the SECOND slot and a two-dyn literal
#     mixing the cast and no-cast spellings. Bite-proven: on the control build
#     (the one-arm revert of src/compiler/mlir_gen_expr.cpp) it exits 139, and on
#     the fixed build 42.
#   tests/logos/pass/tuple_dyn_element_inline.logos — PRE-EXISTING, unchanged.
#     Pins `(&a as &dyn Shape, 7i64)`, and it is GREEN ON THE CONTROL BUILD too.
#     That is what makes the pair informative: the corpus pinned the cast
#     spelling and left the implicit-coercion spelling unpinned, and the delta
#     between the two fixtures on one control build is exactly the missing arm.
# The arm added to gen_expr_kind(ETupleLitView) in src/compiler/mlir_gen_expr.cpp
# is the one gen_arr_lit already carries per array element in
# src/compiler/mlir_gen.cpp (peel Ref/MutRef/Ptr -> TraitObject,
# concrete_struct_name, coerce_to_dyn, then a 16-byte MemcpyOp into the slot GEP
# — an 8-byte store would leave the vtable half uninitialised).
# 2026-08-21 (#61 D6 — a typeof-container projection in a struct FIELD, an enum
# PAYLOAD and a TUPLE element), PREDICTED +2/+2/0 (7396/3713/36 -> 7398/3715/36)
# before the reconfigure and MET exactly. One admit + one refuse, 1 ctest test
# each, neither labelled `imported`, no gate added:
#   tests/logos/pass/typeof_container_field_admit.logos — the field and the enum
#     payload are constructed, drained and checked against `c.seek`/`c.next` (a
#     per-row cursor that knows nothing about the batch plane), under
#     LOGOS_VERIFY_LAYOUT=1 like every pass test.
#     ⚠ CORRECTED 2026-08-21, and the correction is the point: this entry, and
#     the header of the fail twin below, both claimed a TUPLE ELEMENT was
#     constructed and checked here. THERE IS NO TUPLE IN THAT FIXTURE. The round
#     verify caught it, and re-measuring by hand confirms the cell is NOT fixed:
#     `pub struct S { t: (<typeof(K) as CtrLeafFamily>::LeafWalk, u64) }` with
#     the family demanded and the holder CONSTRUCTED is rc 1 ("unknown tuple
#     field type in 'S'" + "struct literal field 't': expected (…::LeafWalk,
#     u64), got (<error>, u64)"), and the SIZED-only spelling still prints
#     "unknown tuple field type" as a now-non-fatal metaprog-round diagnostic.
#     CONSEQUENCE, stated rather than papered over: the round's second
#     permissive-hole repair — the on-demand register_struct recovery in
#     tuple_llvm_type's Struct arm — has NO passing pin. Only its DECLINE arm is
#     pinned (by the fail twin). By this round's own C4 standard (an arm that
#     fires zero times is not landed) that repair is UNPINNED, not proven. Filed
#     as its own cell; repro /tmp/d6v/probes/p23_tuple_field_notype_literal.logos
#     and the constructed spelling in the same directory.
#   tests/logos/fail/typeof_container_tuple_field_no_family_fail.logos — pins
#     the arm this round ADDED: register_struct's Tuple branch used to answer
#     `ptr_type()` for an element it could not size (a silent 8 bytes against
#     layout_of's 16), and now declines. Without the refuse half that arm fires
#     zero times in the corpus.
# The two existing canaries are RE-GROUNDED, not weakened: pass/typeof_container
# _hand_written_state and fail/typeof_container_field_no_family_fail each
# recorded "the field position aborts under LOGOS_VERIFY_LAYOUT with `[declined]
# <kind 32>`" as the reason the position stayed refused. The measurement was
# real; the conclusion was not. Those declines were recorded in metaprog fixpoint
# ROUND 0, and the ledger deduped (engine,key) FIRST-WINS, so round 0's {8,8}
# guess beat the final round's correct 72 about the SAME struct. Both fixtures
# keep their exit codes; only the recorded ground moved.
# 2026-08-20 (the METHOD-RESOLUTION channel of the same class), PREDICTED
# +4/+4/0 (7392/3709/36 -> 7396/3713/36) before the reconfigure and MET
# exactly: two pass fixtures (mlirgen_odr_drop_glue_homonym and its `_ctl`)
# and two fail fixtures (mlirgen_odr_operator_homonym and its `_ctl`), 1 ctest
# test each, none labelled `imported`, no gate added.
# 2026-08-20 (#59 — the FREE-FN generic-instance channel of the same class),
# +2/+2/0 (7390/3707/36 -> 7392/3709/36), predicted before the reconfigure and
# met exactly: the two missing `_ctl` twins
# (mlirgen_odr_vec_datumcol_ctl, mlirgen_odr_vec_header_ctl), 1 ctest test
# each, neither labelled `imported`. No new NON-control fixture: the three
# vec_* homonym fixtures were RE-PROVOKED in place (2 pushes -> 8, and the
# element widened past the stdlib homonym's size) because at 2 pushes none of
# them could see the defect they name — measured: under the control revert the
# 2-push versions PASSED.
#
# THE FREE-FN CHANNEL. sema's `mangle_type_for_name` folds
# `ambiguous_type_arg_fingerprint` into a struct type ARG; mono's `mangle_type`
# (mono_impl.hpp, the composer behind `Mono::mangle(base, type_args)` — every
# generic FREE-FN instance name) did NOT. One emitted IR carried both
# spellings: `Vec$G1$ExprBlob$M975819681a395537` (method channel, folded) next
# to the bare `<mem-archive-prefix>vec$vec_new__g__void__ExprBlob` —
# and that bare symbol is T-defined in liblogos-mem.a at the STDLIB ExprBlob,
# so the user's `vec_new<test.ExprBlob>` was elided and `init_cap *
# sizeof::<T>()` allocated for an 8-byte element. Measured threshold: 4 pushes
# of a 16-byte user struct fine, 5 => abort (64/16 + 1). Fixed by giving mono's
# Struct arm the same fold under the same predicate.
#
# THE ENUMERATION (measured, by an env-gated trace at every mangler site that
# spells a type into a symbol; counts are calls in ONE compile of the 8-push
# ExprBlob probe, FOLDED/BARE read off the produced text):
#   sema mangle_type_for_name Struct       50540 calls   FOLDED (#58) — with 44
#     BARE, all in one contiguous pre-install window (the ambiguous-set is not
#     yet installed there); only the STDLIB ExprBlob and `Vec$G1$ExprBlob` pass
#     through it, never the user's, and no emitted symbol keeps that spelling.
#   sema mangle_type_for_name Enum          1596 calls   NOT folded (module
#     suffix only)
#   mono mangle_type Struct                21298 calls   FOLDED (#59, this round)
#   mono mangle_type Enum                   7033 calls   NOT folded
#   mono enum_instance_name (composer)     37933 calls   no suffix at all (the
#     divergence already recorded at its own definition site)
#   mono mangle(base, type_args), the FREE-FN instance composer  7321 calls —
#     folds THROUGH the Struct arm above, which is why one change closes it.
# concrete_struct_name / concrete_struct_name_raw / the DstRef arm / sema's
# function_signature_key route their ARGS through sema's Struct arm and fold
# with it — they are not separate decision sites.
#
# THE ENUM CHANNEL STAYS OPEN, deliberately, measured. `Ordering` and
# `ControlFlow` are the two stdlib bare names declared in >=2 packages. One
# compile of a user `enum Ordering`: user-package spellings BARE 218 (sema) +
# 555 (mono); `logos.lang.cmp` FOLDED 280 (+28 bare in the pre-install window);
# `logos.lang.atomic` BARE 162 — two stdlib packages of ONE module already
# disagree, because atomic's package has no owning module_id in the map while
# cmp's does. NO BITE against today's archives: over every `__g__` instance
# symbol in the shipped archives, ZERO have a bare ambiguous ENUM as the type
# argument, so no user enum can bind to a prebuilt definition. Folding it would
# move stdlib symbol TEXT (atomic's `..__f__..__Ordering` params) — the shape
# the previous round refuted for identities — so it needs its own round with
# its own control, not a ride-along. NOT fixed, NOT fixtured (a fixture that
# cannot see its defect is the F7 anti-pattern), NAMED here.
#
# ALSO MEASURED, NOT FIXED: mono's `mangle_type` has no ZonedStruct arm (falls
# to `type_str`) while sema's routes ZonedStruct through the Struct arm.
# 2026-08-20 (#58/#59/#60 — the bare-struct-name IDENTITY class), +16/+16/0
# (7374/3691/36 -> 7390/3707/36), predicted before the reconfigure and met
# exactly: 16 pass fixtures, 1 ctest test each, none labelled `imported`.
#
# THE DEFECT, in two halves.
#
# (1) #58/#59 — THE GENERIC-INSTANCE SYMBOL. A user `Vec<test.ExprBlob>` in a
#     PLAIN compile (one source file straight to `logosc`, no `--emit-module`)
#     mangled to the bare `Vec$G1$ExprBlob`. That is a symbol DEFINED in
#     liblogos-mem.a — the stdlib's prebuilt
#     `Vec<logos.std.compiler.metaprog.ExprBlob>` — so `is_binary_skip` ELIDED
#     the user's instance body (`declare`, not `define`, in the emitted IR) and
#     every call bound to an element stride of 8 instead of 16. Measured on an
#     8-line program with no deem and no slice: `b=103138573533184`. The same
#     program with `Header` SIGSEGV'd (139); with `DatumCol` it printed
#     correctly and then SIGSEGV'd in drop (134). 25 nominal names appear as
#     `Vec$G1$<Name>` DEFINED in the shipped archives and 420 struct names are
#     declared in stdlib, so any user struct taking one of those names was
#     exposed. The G156-1 ambiguous-name fingerprint EXISTED and did not fire:
#     `type_module_suffix` declined for a package with no owning module_id,
#     i.e. the fingerprint was granted to the stdlib side (whose package IS in
#     a module) and withheld from the user side. Applied to exactly the side
#     that does not need it.
#
# (2) #60 — THE BARE LOOKUP SITES. `TypeRef::struct_name()` and
#     `PatStructView::struct_name()` yield a BARE base name: no package, no
#     `$M<fp>` fold, no `$G…` instance suffix. A `struct_types_` /
#     `all_struct_defs_` lookup on one lands in the first-registered-wins BARE
#     alias installed by register_struct / mlir_gen.cpp:127, so a user struct
#     took an IMPORTED homonym's field offsets and footprint.
#
# WHAT LANDED FOR (1), AND THE REFUTED ATTEMPT THAT CAME FIRST.
# The obvious fix — drop the `if (!mid.empty())` guard so `type_module_suffix`
# folds for every ambiguous name — WAS WRITTEN, BUILT, AND REVERTED. It broke
# def==use, because a nominal type's suffix is part of its IDENTITY and identity
# is minted in `collect_impl` (concrete-specialisation impl targets), which runs
# BEFORE `set_ambiguous_type_names` is installed — the set is BUILT from what
# collect registered. Measured, three ways, on the tree that carried it:
#   * `impl Header<i64> { fn weight(..) }` in a package with no module_id ->
#     "'Header$M05bf4536d7351c91$G1$i64' has no method 'weight'" (the impl
#     target was keyed UNFOLDED in collect, the call site FOLDED in lower);
#   * the `Box` / `Rc` / `Arc` lang-item shapes lost their receiver type
#     entirely ("method call: receiver is not a struct (got i64)");
#   * tests/logos/ir/metacall_instantiate.logos (a user `struct Box<T>` next to
#     `logos.mem.boxed.Box`) went red on exactly that message. CONTROL: with
#     only that one sema hunk reverted and a logosc-only rebuild, the 8-line
#     repro compiled at rc 0; with it restored, rc 1.
# What landed instead is `ambiguous_type_arg_fingerprint` (src/compiler/sema.cpp,
# consumed by `mangle_type_for_name`'s Struct/ZonedStruct case): the TYPE-ARG
# half of the fold and only that half. A generic instance NAME is not an
# identity minted in collect — it is a SYMBOL minted in mono/lower, on the
# definition and the use side alike, always after the set is installed. So
# `Vec<test.ExprBlob>` becomes `Vec$G1$ExprBlob$M<fp>` and stops matching the
# archive symbol, while `test.ExprBlob`'s own identity stays `ExprBlob` and
# collect/lower cannot desynchronise. It fires ONLY where type_module_suffix has
# already declined AND the name is ambiguous, so a uniquely-named type and every
# type in a package that HAS a module_id are byte-identical to before.
# `scripts/abi-check.sh` rc 0: sym 12518 / type 369 / vtable 123, ADDED 0,
# VERDICT ABI-PRESERVING, abi_closure_gate OK (3 canaries caught).
#
# WHAT LANDED FOR (2) — measured, not swept. Each converted site was fitted with
# a temporary `odr_fire` print (site, chosen key, bare key, and whether the bare
# slot holds a DIFFERENT llvm_type) and swept over the WHOLE 2229-fixture pass
# corpus ON THE LANDED TREE. The instrument was then removed and the tree
# rebuilt and re-gated. `div=1` = the bare key this site used BEFORE resolves to
# a different LLVM aggregate than the qualified key it uses now, i.e. the
# conversion is load-bearing at that fire.
#
#   SITE                                        fires    div=1   fixture producing div=1
#   A gen_match extract_payload PatStruct           37       3    mlirgen_odr_match_stmt (1), mlirgen_odr_pat_refutable (2)
#   B gen_expr(EMatchExprView)  PatStruct           13       2    mlirgen_odr_match_expr
#   C pat_test                  PatStruct            8       2    mlirgen_odr_pat_refutable
#   D pat_bind                  PatStruct            3       1    mlirgen_odr_pat_nested
#   T tuple_llvm_type element footprint           6211       4    mlirgen_odr_tuple_field
#   F register_variant inline field footprint   107918      85    vec_struct_homonym_stride_shapes (the D4 fixture)
#   E DST drop glue (TypeRef::struct_name)           3       0    reached, never divergent
#   I WritLit result struct from ret_type          771       0    reached, never divergent
#   H dstref_has_slice_tail                         59     n/a    behaviour change, see below
#   G mlir_gen_dyn rel-path field walk               0     n/a    DELETED, see below
#
# A/B/C/D go through one new helper, `pat_struct_ty` (src/compiler/mlir_gen_impl.hpp):
# it narrows the SCRUTINEE TypeRef (peeling ref/ptr) to the struct the pattern
# names, returning null when the scrutinee is not one — enum-variant payloads,
# tuple scrutinees, missing type info — so the caller keeps the bare key as the
# LAST resort. That is sema's recorded find_struct_repr_ order (⚠ QUALIFIED KEY
# FIRST, BARE SLOT LAST): a program declaring its own S still cannot alias a
# foreign S, and no site that resolved before becomes a miss. The lookup ORDER
# is unchanged, so the two imported tests the sema comment names cannot regress
# by reordering.
#
# G WAS DELETED, NOT SHIPPED. The `mlir_gen_dyn.cpp` rel-path field walk is a
# bare site with a TypeRef in hand, cell (c) by inspection. Its conversion was
# WRITTEN, built, and measured to fire ZERO times over the whole pass corpus. An
# arm that never executes is not evidence; `git checkout` restored the file and
# the site stays in the partition as "not reached by this corpus" — neither
# proven wrong nor proven unreachable.
#
# H IS A BEHAVIOUR CHANGE, DECLARED. `dstref_has_slice_tail` looked up ONLY the
# bare `struct_name()`, so for a monomorphized generic DST it MISSED and
# returned false — the same bug its neighbour `dstref_pointee_self_describing`
# already documents and works around. It now probes qualified -> concrete ->
# bare. All 59 corpus fires are `div=2` (the new key HITS where the bare key
# missed), so it genuinely changes what the fat/thin discriminator answers at 59
# sites. It has NO red-first fixture of its own — it is carried on the corpus
# gates, and is named here so the next reader can revert it independently.
#
# A LEDGER ROW WAS DELETED, NOT MOVED: `pat_6` (tests/logos/mlir_gen_bug.ledger).
# Its recorded cause — "a struct pattern over a GENERIC struct (`GPair<u8,u16>`)
# binds fields whose initialisers lower to nothing" — was this very defect: the
# bare `GPair` key missed because the instance is registered as
# `GPair$G2$u8$u16`, so gen_match's PatStruct case returned early and every
# dependent statement vanished. `logos_00_mlir_gen_bug_ledger` reported it
# ("pat_6 no longer self-diagnoses — the defect is FIXED"), the row was removed,
# and tests/spec/pass/pat_6.logos is now held to the R2 rule with the rest
# of the corpus (logos_25_spec_pass_pat_6 green). `logos_00_layout_decline_ledger`
# reported the same for `zone_zvec_two_zones` on the REFUTED variant only; on
# the landed tree it is green with its entry intact, so nothing was removed
# there.
#
# CELLS NOT CONVERTED, and why (the partition is the deliverable):
#   (a) ALREADY QUALIFIED — key is `mlir_struct_key(TypeRef)` or a registration
#       key. mlir_gen_types.cpp register_struct field embed and the `info->name`
#       sweep; mlir_gen_fn.cpp 74/124/557/574/598; mlir_gen_stmt.cpp
#       186/951/1173/1904/2918/3059; mlir_gen_expr.cpp 1263; mlir_gen_dyn.cpp
#       1740/2033; mlir_gen_debug.cpp 218; mlir_gen.cpp gen_struct_lit and the
#       DstRef chain in gen_recv_struct (both qualified-first, bare-last).
#       ⚠ A SECOND HAZARD DIRECTION IS OPEN THERE: mlir_gen_fn.cpp's five sites
#       are qualified with NO bare fallback, so a bare-only-registered struct
#       MISSES and degrades to `ptr_type()` (8 bytes). Unmeasured; not touched.
#   (c) CONCRETE_STRUCT_NAME FAMILY — the ~25
#       `struct_types_.find(concrete_struct_name(t))` sites. `qualify_pkg` and
#       `concrete_struct_name` fold the same suffix, so these are correct
#       whenever the qualified registration exists; the two that were MEASURED
#       divergent (T and F) were converted to find_struct_it, the rest are not
#       reached divergently by any fixture in the corpus.
#   (d) QUALIFIED BY CONSTRUCTION THROUGH A STRING CHANNEL — mlir_gen.cpp
#       961/990, mlir_gen_expr.cpp 2596, mlir_gen_stmt.cpp
#       3277/3292/3362/3374/3414. Keys come from `StructInfo::name` /
#       `StructInfo.fields[].struct_name` / `var_struct_`, all WRITTEN as
#       `mlir_struct_key`. Correct only while every producer stores qualified
#       keys — that wants an assertion at the PRODUCER, not a conversion here.
#   (e) HARDCODED BARE, cannot be qualified from a TypeRef —
#       `struct_types_.find("WritStatic")` in mlir_gen_expr.cpp. The ret_type
#       half of that site WAS converted; the `"WritStatic"` default remains a
#       bare key and a user struct named `WritStatic` still competes for it.
#   (f) MONO SIDE — mono.cpp 1042/1092/1117, mono_scan.cpp 276/295/298,
#       mono_clone.cpp 5621, mono_impl.hpp 621 (`concrete_struct_types_`, whose
#       bare/`strip_mtags` aliases are LAST-wins where mlir-gen's are
#       FIRST-wins). Not fired, not converted. The diagnosis's S3 (poison the
#       bare alias at registration) and S2 (un-blind `ffo_canonical` /
#       `strip_mtags` to `$M`) were NOT done: no measured program needs them
#       once the type-arg fold lands, and S3 without S5 (a loud decline at every
#       miss path) trades a silent mis-bind for a silent 8-byte miss. Named
#       debt, not silently dropped.
#
# EVIDENCE. CONTROL REVERT of the whole src change (git stash, FULL rebuild
# rc 0): all 7 of the then-existing homonym fixtures RED — `mlirgen_odr_match_expr` r=33554432,
# `match_stmt` "a= b=", `pat_nested` r=3, `pat_refutable` red, `tuple_field`
# b=5, `vec_stride` b0=97567985197066, `vec_header` exit 139, `vec_datumcol`
# exit 134 — and all 7 of their `_ctl` oracles GREEN, so every fixture bites and every
# `_ctl` proves its numbers independently of the name. Restored, FULL rebuild
# rc 0, all green. Gates on the landed tree: L1 727/727 + gates tier,
# L2 2293/2293 + gates tier, `ctest -R _bc_` 290 tests green,
# `ctest -L fail` 1417 tests exit 0, `logos_09_direct_door_census` green
# (421 s alone), census_pin / spec_path_lint / gate_lint green,
# `scripts/abi-check.sh` rc 0.
#   tests/logos/pass/mlirgen_odr_vec_stride.logos
#   tests/logos/pass/mlirgen_odr_vec_stride_ctl.logos
#   tests/logos/pass/mlirgen_odr_vec_header.logos
#   tests/logos/pass/mlirgen_odr_vec_datumcol.logos
#   tests/logos/pass/mlirgen_odr_tuple_field.logos
#   tests/logos/pass/mlirgen_odr_tuple_field_ctl.logos
#   tests/logos/pass/mlirgen_odr_match_stmt.logos
#   tests/logos/pass/mlirgen_odr_match_stmt_ctl.logos
#   tests/logos/pass/mlirgen_odr_match_expr.logos
#   tests/logos/pass/mlirgen_odr_match_expr_ctl.logos
#   tests/logos/pass/mlirgen_odr_pat_nested.logos
#   tests/logos/pass/mlirgen_odr_pat_nested_ctl.logos
#   tests/logos/pass/mlirgen_odr_pat_refutable.logos
#   tests/logos/pass/mlirgen_odr_pat_refutable_ctl.logos
#   tests/logos/pass/mlirgen_odr_mangle_channels.logos
#   tests/logos/pass/mlirgen_odr_mangle_channels_ctl.logos
# `mangle_channels` is the guard on the type-arg fold's own risk: it walks every
# channel `mangle_type_for_name` feeds with a homonym struct — by-value free fn,
# a generic fn instantiated AT the homonym and called through a fn-POINTER
# parameter, an inherent impl method, a trait impl method, a `Vec<homonym>`
# instance, and a SECOND homonym in the same program — and asserts VALUES, so a
# def/use split shows up as a link error or a wrong number. PER-HUNK CONTROL
# (only src/compiler/sema.cpp reverted, logosc-only rebuild): `mangle_channels`
# rc 1 (`vec=99423547105285`), `vec_stride` rc 1, `vec_header` exit 139,
# `vec_datumcol` exit 134, while `tuple_field` and `match_stmt` stayed GREEN —
# i.e. the sema hunk owns the four generic-instance fixtures and the four
# PatStruct/tuple fixtures are owned by the mlir_gen site conversions, exactly
# as the div=1 fire table says. Restored, FULL rebuild rc 0, all 16 green.
# +16 pass fixtures, so `logos_09_direct_door_census` moves: corpus 2215 ->
# 2231, glob 191 (unmoved), nonglob 2024 -> 2040, doors 36 = 10 + 26 unmoved.
# Re-derived by direct file listing, not by adding 16 to the previous pin.
#
# (3) THE METHOD-RESOLUTION CHANNEL — A CELL THE PARTITION ABOVE DID NOT HAVE,
#     AND ITS ABSENCE IS PART OF THE FINDING. Cells (a)-(f) enumerate lookups of
#     a struct's LAYOUT (`struct_types_` / `all_struct_defs_`). Nothing in them
#     covers the lookup of a struct's METHOD, which runs through entirely
#     different tables and was package-blind in three more places. Two produced
#     RUNTIME SIGSEGVs on programs of 5 and 8 lines with no unsafe, no deem and
#     no slice.
#
#     THE NAMED SITE WAS NOT ONE OF THEM. `resolve_method_symbol`
#     (src/compiler/mlir_gen_impl.hpp) really was bare and first-registered-wins
#     — `for (auto& sd : prog_->structs) if (sd.name() != bare_struct) continue;`
#     — but instrumented (a temporary print at its head, removed again) it fired
#     ZERO times on either repro, and zero times on a program with a plain
#     `impl Drop`. It is not the channel those bites travel. It was converted
#     anyway (below) because the SDrop repair needs an authoritative answer from
#     it, and that use makes it fire and pins it.
#
#     THE SITES, and what each one does now:
#
#     M1 mono_clone.cpp `__typevar_pending__drop` arm — INVENTS the symbol.
#        `drop_fn = concrete_struct_name(ty) + "__drop"`, unconditional: it never
#        asks whether the substituted T HAS a Drop impl, and the name is BARE.
#        NOT CHANGED — mono has no method table at that point (measured:
#        `out_.structs` reports `methods=[]` for both the user's and the stdlib's
#        struct there), so the check cannot be made where the name is invented.
#        Named debt.
#     M2 mlir_gen_expr.cpp `find_func_op` canonical fallback — BINDS it.
#        `ffo_canonical` strips the package off the callee AND every def, so M1's
#        bare `String__drop` bound `logos.mem.string.String__drop__f__String`,
#        which read a user `struct String { a: i64 }`'s i64 as a heap pointer and
#        called free() on it (gdb: `__GI___libc_free (mem=0x5)`). The same
#        fallback bound mono's OPERATOR callee `test.Ident__eq` — mono_clone's
#        BinOp arm rewrites a struct `==` that reaches it into an invented
#        `<pkg>.<Bare>__eq` — to
#        `logos.std.compiler.metaprog.Ident__eq__f__ref_Ident__ref_Ident`.
#        CONVERTED: a PACKAGE GUARD refuses the cross-package canonical bind, but
#        only on evidence that a homonym exists — the callee names a package,
#        that package declares its own struct that OWNS the symbol, and the def
#        lives elsewhere. Every other cross-package canonical bind (the
#        assoc-const accessors, the sig-stripped stdlib intrinsics, any callee
#        whose package declares no such struct) is byte-identical to before.
#        ⚠ The owner test is ANCHORED ON A CARRIED PART — each candidate struct's
#        own name recomposed with `__` and compared as a prefix — not a
#        `find("__")` cut; the separator-split lint is green with the ledger
#        unchanged.
#     M3 mlir_gen_stmt.cpp SDrop — CONSUMES it. M2's guard cannot help here
#        because M1's invented drop symbol carries NO package at all. The var's
#        TypeRef does, so SDrop now asks `resolve_method_symbol` PACKAGE-SCOPED
#        first; when that package's struct exists and has no drop, and the
#        pkg-blind chokepoint would answer with a def from a DIFFERENT package,
#        no call is emitted. Every other answer falls through to the historic
#        path, so a destructor that used to run for a type that has one still
#        runs.
#     M4 resolve_method_symbol itself — QUALIFIED FIRST, BARE LAST, plus one
#        added rule that is the actual fix: when a struct of exactly that
#        package+name EXISTS, its method table is AUTHORITATIVE and the bare pass
#        is closed off (an `owns` out-param reports that to M3). ⚠ The recorded
#        find_struct_repr_ order is preserved — the bare pass still runs for every
#        call that names no package and for every name whose owning package holds
#        no such struct, so no site that resolved before becomes a miss.
#
#     SIBLINGS FOUND WITH THE SAME SHAPE AND NOT CLOSED (grep `prog_->structs`,
#     `strip_struct_pkg`):
#       * mlir_gen_dyn.cpp:1361 — `if (sd.name() != v.tag_system()) continue;`
#         over prog_->structs, then the same scan over prog_->functions. Bare,
#         first-wins. The LIR's `tag_system` is a bare STRING with no package in
#         hand at the site, so it cannot be qualified the way M4 was. Not fired
#         by any repro; named, not converted.
#       * mono_clone.cpp tuple_all_eq element resolve — walks out_.functions /
#         in_.functions for the first symbol CONTAINING `<T>__eq__f__`. Same
#         first-wins shape one layer up. Not reached by either repro.
#       * sema.cpp `drop_fn_for` — already carries a B-mv-02 package guard, but
#         only on the `fn drop(&self)` REF-form loop; the leading
#         `find_func_by_base_and_signature` and the by-value `types_equal` loop
#         have none, and the guard's own "empty package on either side is a
#         wildcard" hatch is unchecked in the abuse direction. Measured to be
#         asked exactly ONCE in the Vec<String> repro (`Vec__drop`), so it is not
#         on the bite path; named.
#
#     STILL OPEN, MEASURED, NOT CLOSED THIS ROUND — and this is why the operator
#     pair is a `fail` pair and not the `pass` pair that was asked for:
#       * SEMA METHOD RESOLUTION IS PACKAGE-BLIND IN THE OVER-REFUSAL DIRECTION.
#         Give the user's `Ident` its OWN `impl Eq`, and the homonym program
#         stops compiling: "[fn Ident__ne]: method call: 'Ident' has no method
#         'eq'" — the trait's DEFAULT `ne` body resolves `self.eq(..)` against the
#         wrong `Ident`. The collision-free twin compiles and prints the right
#         values. CONTROL: identical with all three of this round's hunks
#         disabled, so it is PRE-EXISTING and independent.
#       * THE COPY VERDICT IS TAKEN FROM THE HOMONYM TOO, and is NOT closed.
#         Measured: `Vec<String>::get` on a user `struct String { a: i64 }` is
#         refused with "element type `String` is not `Copy`" while the
#         collision-free twin IS Copy and compiles. The cause is NOT this
#         round's channel — `copy_types_` is a set of BARE names by construction
#         (sema.cpp, the comment says so), and the fixpoint that fills it skips
#         any struct for which `impls_.count("Drop::" + bare)` holds, where
#         `impls_` is bare-keyed BY A CARRIED DESIGN DECISION (sema_collect.cpp
#         documents ~50 probes that compose a bare stdlib trait name and are
#         correct only because that trait owns the bare slot). Closing it means
#         making the impl TARGET key package-qualified, which is a different and
#         much wider change than the four sites above; doing it inside this round
#         would have been a sweep, not a fix. Named, with the measurement, as the
#         next step of this class.
#       * THE QUOTE CHANNEL HAS THE SAME DEFECT. `println!` expands to
#         `let __buf: String`, so a package that declares its own `String` gets
#         "let '__buf': type mismatch — expected test.String, got
#         logos.mem.string.String" plus three follow-ons. That is why
#         mlirgen_odr_drop_glue_homonym asserts an EXIT CODE and not a printed
#         line.
#
#     THE `__f__`/`__g__` SPELLING INCONSISTENCY IS NOT CLOSED BY ANY OF THIS,
#     and the reason is structural: those 13 bare symbols
#     (the archive's `<mod>.<pkg>$println__f__Vec$G1$ExprBlob` spelling beside
#     `…Vec$G1$ExprBlob$M2b09…__drop__g__Vec$G1$T`) are ARCHIVE-DEFINED — minted
#     when the stdlib was compiled, where `ExprBlob` was unambiguous and the fold
#     did not apply. Nothing decided in a USER compile can rename a symbol that
#     is already in a `.a`. The same fact has an ABI-clean consequence worth one
#     sentence: logos.std.compiler.metaprog has no owning module_id, so in a user
#     compile its `ExprBlob` folds and the object RE-EMITS
#     `Vec$G1$ExprBlob$M2b09…__drop/__index/__borrow/__into_iter` locally instead
#     of binding the archive's bare symbols — two definitions of one logical
#     instance across the archive/object boundary, resolved by
#     `-Wl,--allow-multiple-definition`, identical in content.
#
#     FIXTURES (all four bite-proven by per-channel kill-switches compiled in,
#     measured, then removed and the tree rebuilt green):
#       tests/logos/pass/mlirgen_odr_drop_glue_homonym.logos
#       tests/logos/pass/mlirgen_odr_drop_glue_homonym_ctl.logos
#       tests/logos/fail/mlirgen_odr_operator_homonym.logos
#       tests/logos/fail/mlirgen_odr_operator_homonym_ctl.logos
# 2026-08-20 (later, #86 VERIFY ROUND 2), +8/+8/0 (7366/3683/36 ->
# 7374/3691/36), for the 8 fixtures of MISS-A/B/C/D (4 fail + 4 admit twins):
#   tests/logos/fail/bc_esc_holder_reborrow_field_dangle.logos
#   tests/logos/fail/bc_esc_holder_reborrow_container_dangle.logos
#   tests/logos/fail/bc_esc_holder_index_assign_dangle.logos
#   tests/logos/pass/bc_esc_holder_residency_pershare_dangle.logos (since 2026-10-01 a runtime #437 panic)
#   tests/logos/pass/bc_esc_holder_reborrow_field_admit.logos
#   tests/logos/pass/bc_esc_holder_reborrow_container_admit.logos
#   tests/logos/pass/bc_esc_holder_index_assign_admit.logos
#   tests/logos/pass/bc_esc_holder_residency_pershare_admit.logos
# ⚠ THE PREDICTION WAS WRONG AND IS RECORDED WRONG. It read "+16/+16" —
# arrived at by reading the PREVIOUS row's "+16/+16 for eight pass fixtures"
# and inferring two registrations per fixture. The previous row added SIXTEEN
# fixtures (eight pass + eight fail) and its own text names only the pass half,
# so the rate is ONE registration per fixture, not two. Measured after the
# reconfigure: 7374/3691/36 — the ARITHMETIC was off, the direction and the
# fixture list were not. The rule this row states for the next reader: derive
# the delta from `ls` on BOTH directories, never from a previous delta.
# MISS-E adds NO fixture: it corrects the diagnostic STRING of two existing
# ones, and its pins are their `.expected` files
# (fail/bc_esc_holder_return_chained_dangle: '__ret_tmp_0' -> 'o';
#  fail/wany_escapes_rc_container: '__ret_tmp_0' -> 'e').
#
# RED LIST PER HOLE, measured between the holes, each on its own full 53-target
# rebuild (`ninja -k 0` from build/, rc stated) plus a compile-only sweep of the
# WHOLE corpus — 2211 `tests/logos/pass/*.logos` + 754 `tests/logos/fail/*.logos`
# = 2965 files, rc recorded per file (the sweep's own instrument artefacts: 50
# pass + 32 fail fixtures answer rc=4, "needs -I", and 3 fail fixtures compile
# clean — all three pre-existing and none of them borrow-check rows):
#   MISS-A   build rc 0 · sweep: 2161 pass rc0 / 0 pass rc1 · 719 fail rc1
#   MISS-B/C build rc 0 · sweep byte-identical to MISS-A's
#   MISS-D   build rc 0 · sweep byte-identical
#   MISS-E   build rc 0 · sweep byte-identical (message-only change)
#
# ⚠ ONE MEASURED REFUSAL, AND IT IS WHY MISS-B/C IS NARROWER THAN ITS OBVIOUS
# SHAPE. The first MISS-B/C attempt taught the SHARED walker `place_write_root`
# the two borrow-forming steps (AddrOf / AddrOfTemp) — the right shape, since
# `flow_operand_root` and `apply_call_outparam_rules` both pre-peel exactly
# those kinds before calling it. The 53-target build then FAILED: 4 stdlib
# E0597 over-refusals in stdlib/mem/wql/lower.logos (`lower_aggr`: 'rg'
# borrowed by 'ra'; `gp_build` x2: 'js0'/'js' borrowed by 'starr';
# `gp_desugar_query`: 'orig2' borrowed by 'sa'), ALL FOUR FALSE — each stores a
# WRef HANDLE into an arena container in the same `h: &Writ`, so nothing dies
# at the loop-body scope the diagnostic names. `logos-mem` failed, so every
# package downstream of it was never measured at all. The widening was
# therefore applied to the ESCAPE record only; the uncovered count it buys is
# on the bounding list (the LOAN channel stays blind to 3115 of 3116 AddrOfTemp
# `&mut self` receivers over the first 300 pass fixtures).
#
# ── THE BOUNDING LIST: HOLDER-ESCAPE SPELLINGS THIS ROUND DID *NOT* CLOSE ────
# Eight consecutive rounds have shipped a fix whose own report missed a hole
# one site over. These were PROBED on the fixed tree, with the rc measured, so
# the next reader inherits a list instead of a surprise. Scratch repros:
# /home/logos/sandbox/miss86/probe/*.logos.
#
# B1  WHOLE-VALUE WRITE THROUGH A REBORROW LOCAL — `*r = W { v: o.as_str() };`
#     with `let r: &mut W = &mut w;`, then `return w.v`.  rc 0, NO DOOR FIRES
#     AT ALL (LOGOS_86_TRACE silent). It is not `Code::Assign` (the place is
#     `*r`, not a name) and the DerefWrite §B6/holder block excludes it by its
#     own guard `atv.inner().kind() != EC::VarRef`. Repro: probe/P1.logos.
#     Closest sibling that DOES refuse: fail/bc_esc_holder_reborrow_field_dangle
#     (`r.v = o.as_str()`), one character of place syntax away.
#
# B2  CONTAINER REACHED THROUGH A REBORROW OF A STRUCT FIELD —
#     `let r: &mut Vec<str> = &mut k.v; r.push(o.as_str()); return k;`  rc 0.
#     The ROOT resolves correctly (`r` -> `k.v` -> `k`, and the return gate
#     DOES open: `[#86trace-gate] fn=fn bad`), and the deposit is then lost on
#     the ELEMENT TYPE: the receiver expression's type is a `MutRef` whose
#     `elem()` measures NULL, and the `holder_ty_of(rn86)` fallback answers
#     `K` — a struct with no type-args — so `el86` is empty and `at == el`
#     never matches. Repro: probe/P7.logos. This is the one residual of the
#     MISS-B fix that is NOT a missing shape but a missing container TYPE at a
#     dotted holder.
#
# B3  TWO SHARES IN DIFFERENT FRAMES — MISS-D's rule counts share handles among
#     the bindings THIS function declares, so `fn bad(other: &mut Rc<Writ>) {
#     let mut h = writ_rc(64); let e = mk(&mut h); return hold_any(other, e); }`
#     has ONE local share and admits. rc 0. Repro: probe/P12.logos. Closing it
#     needs the real `e ∈ h` provenance edge, i.e. task #81 (summaries for
#     prebuilt stdlib methods), not a wider frame count.
#
# B4  ZERO-SHARE EXEMPT FRAMES — `residency_exemption_holds` still returns YES
#     when the escaping expression reaches NO share handle at all (every local
#     is `Held`/`WAny`-typed and no `Rc` is named). That is today's answer and
#     was left unchanged deliberately: tightening it is unmeasured.
#
# B5  THE LOAN CHANNEL'S OWN AddrOfTemp BLINDNESS — the MISS-B/C widening was
#     confined to the ESCAPE record after the shared-walker version produced 4
#     false stdlib E0597s (above). `place_write_root` still answers "" for an
#     AddrOf / AddrOfTemp receiver, so `add_ref_sources` and D1 door 8b remain
#     blind on 3115 of the 3116 AddrOfTemp `&mut self` receivers measured over
#     the first 300 pass fixtures. Closing it requires the arena-handle
#     question first (a `WRef` into `h: &Writ` is not frame storage).
#
# B6  `'?'` IN THE CLOSURE DIAGNOSTIC — MISS-E removed every `__ret_tmp_N` from
#     the corpus (measured: 0 of 2965 fixtures now print one), but FOUR fixtures
#     still print `local variable '?'`:
#       tests/logos/fail/bc_d1r3_f4_closure_local.logos
#       tests/logos/fail/bc_d1r4_n2_bare_closure_plain_ref_held.logos
#       tests/logos/fail/bc_d1r4_n2_bare_closure_return_held.logos
#       tests/logos/fail/bc_d1r4_n3_closure_struct_field_held.logos
#     `'?'` is a placeholder, not a fabricated name, and their `.expected`
#     files stop at "cannot return reference to local variable" — so nothing
#     pins the placeholder either way. Separate item.
#
# B7  NOT PROBED, so NOT CLAIMED EITHER WAY: a store into a `static` / module
#     const; a store into a captured variable from inside a closure body; the
#     `HashMap::insert(k, borrow)` two-arg container shape; array-element
#     assign (probe/P5 could not be measured — `[str; 2]` by-value return hits
#     an UNRELATED pre-existing mlir-gen defect, `llvm.getelementptr` operand
#     type on `!llvm.array<2 x struct<(ptr,i64)>>`); and the nested
#     `v.get_mut(0).v = …` shape (probe/P3: sema declines the deep assignment
#     before the borrow checker ever sees it).
# The earlier round's note: #86 VERIFY — THE THREE HOLES THE #86 LANDING'S
# OWN VERIFY FOUND, ONE LINE OVER. The landing was sound and narrow; it was
# also the SEVENTH consecutive round whose verify found a hole beside the fix,
# so the abuse direction was the primary task here, not the epilogue. Three
# holes, closed ONE AT A TIME, each with its own full 53-target rebuild and its
# own control-revert chain.
#
# MISS 1 — THE MUTATION AFTER THE LET (runtime-confirmed UAF, one line from the
#   landing's own fixture tests/logos/fail/bc_esc_holder_return_field_dangle.logos):
#     let mut w: W = W { v: "" };  w.v = o.as_str();  return w.v;      // rc 0
#   #86 hunk (B) wrote `prov_` ONLY at the `let` INITIALIZER. Every later store
#   into the holder left it empty, so the gate — which DID open
#   (LOGOS_DUMP_RETGATE: mcb=1, and the loan channel even named the source,
#   srcs=[o,]) — had no provenance to refuse on. Whole-value reassign, `Option`
#   reassign, tuple-element assign and the container deposit were all rc 0.
#   THE FIX is ONE helper, `note_holder_escape_prov`, at FOUR doors. It records
#   what hunk (B) records and no more: the ESCAPE FACT only (is_local/is_temp,
#   never `params`), so it cannot start check_return_value's elision arm on a
#   binding that never fed it. ADDITIVE (OR-ed in), because a field write
#   touches ONE field of a holder whose siblings may still carry an earlier
#   borrow; the alternative, clearing on every store, LOSES the sibling borrow,
#   which is the permissive direction and the direction this hole is in.
#   PARAMS ARE SKIPPED DELIBERATELY: writing a local borrow through a `&mut`
#   PARAMETER and returning it is the FRAME escape, task #78, still open.
#   ⚠ THE TWO DEAD DOORS, MEASURED, NOT ASSUMED. The first draft hooked
#   Code::FieldWrite and Code::TupleWrite — the arms whose NAMES match the
#   spelling. A print in both fired ZERO times over all 2211 pass + 1413 fail
#   fixtures AND the whole 53-target build: sema lowers `w.v = …` and `t.0 = …`
#   to SDerefWrite(AddrOfTemp(FieldRead/TupleIndex(VarRef w))), which this
#   file's own §2-Wave-9 comment already said. Both hooks were DELETED and the
#   instrument that proved it is kept as LOGOS_DUMP_BC_PLACEWRITE_DOOR, so the
#   claim can be re-checked instead of believed.
#   `holder_ty_` is new state: the mutation doors know only the receiver's
#   NAME and VarState carries no type. Recorded at the `let`, cleared per
#   FUNCTION beside `prov_`, and NOT part of the branch save/restore (a
#   binding's type does not change across a branch).
#   CONTROL CHAIN (each door disabled alone, logosc-only rebuild, the other
#   left in — the two hit DISJOINT fixtures):
#     DerefWrite door off -> assign_field rc 1, assign_tuple rc 1 (RED),
#                            assign_whole rc 0, assign_option rc 0 (green)
#     Assign door off     -> assign_whole rc 1, assign_option rc 1 (RED),
#                            assign_field rc 0, assign_tuple rc 0 (green)
#     restored            -> all four rc 0 (green checkpoint re-measured)
#   RED LIST ON A FULL 53-TARGET REBUILD: EMPTY (rc 0, 0 FAILED, 0 logos
#   errors). L1 726/726, L2 2256/2256 at that stage.
#
# MISS 2 — THE RESIDENCY EXEMPTION WAS UNCHECKED IN THE ABUSE DIRECTION
#   (runtime-confirmed UAF). `type_is_residency_exempt` is a NAME test over
#   `ts_.residency_exempt`, auto-populated for ANY struct with a field whose
#   package-stripped name is Rc/Arc, and registered under the BARE name too. So
#     pub struct E { pub h: Rc<i64>, pub v: str }
#   switched BOTH #86 hunks off wholesale: returning `E`, or `e.v`, with `v`
#   borrowing a fn-local String was rc 0. The Rc share keeps a DIFFERENT
#   allocation alive and says nothing about `v`. Also reachable by BARE-NAME
#   COLLISION: a user struct named `Held` in any package matched.
#   ⚠ THE LANDING'S CTRL-D PROVED THE EXEMPTION NECESSARY AND NOTHING ELSE.
#   That is the repo rule `feedback_gate_exemption_checked_in_abuse_direction`
#   exactly: an unchecked hatch is worse than no gate, because the green now
#   vouches for it.
#   WHAT SEPARATES THE REAL USER FROM THE ABUSE, MEASURED rather than argued.
#   With the exemption forced off, examples/writ_container_showcase.logos
#   `make_held_doc` reds naming `h` — and `h: Rc<Writ>` IS the share
#   ([retgate] fn=fn make_held_doc line=91 … srcs=[h,]). The abuse reds naming
#   `o: String`, which no share covers. So the exemption's real claim is not
#   "this TYPE is exempt" but "the borrow that escapes is kept alive by the
#   share this value carries".
#   THE FIX, and it is the narrowing the task named "exempt only the
#   residency-carrying part" reduced to a checkable form:
#   `residency_exemption_holds(t, e)` = the old name test AND every local the
#   escaping expression names is itself residency-backed
#   (`type_is_residency_backed`: Rc/Arc, anything already in
#   `residency_exempt`, or one type-arg hop to either). Absence of a recorded
#   type answers NO — the refusing direction, which is the direction this hole
#   is in. THE HATCH KEEPS ITS REAL USER: the admit twin IS make_held_doc.
#   CONTROL CHAIN:
#     CTRL-2  blanket exemption restored -> abuse fixture rc 1 (RED),
#             pass/bc_esc_holder_residency_backed_admit rc 0 (still green)
#     CTRL-2B exemption removed entirely -> the admit fixture AND
#             examples/writ_container_showcase.logos both red with
#             "cannot return reference to local variable 'h'" (the hatch is
#             NECESSARY, re-measured on the new fixture, not inherited)
#     restored -> abuse rc 0, backed rc 0
#   ⚠ NOT TOUCHED, and named rather than implied: the REGISTRATION-level
#   application of the same set (`is_borrow_carrying_type`, the
#   `residency_exempt.count(nm)` early-out) is unchanged. Its blast radius is
#   the whole transitive borrow-carrying fixpoint, not the #86 escape gate, and
#   it belongs to its own round. 1 site left open, named.
#   ONE PRE-EXISTING PASS FIXTURE NOW DENIES THE EXEMPTION and still admits:
#   tests/logos/pass/bc_d1_residency_exempt_return_admits.logos, `fn main`,
#   src=`c` (a local `C`, not residency-backed). It stays green because the
#   escape fact there is empty, not because the exemption saved it. If that
#   ever changes, that fixture is the canary and it is already in the corpus.
#   RED LIST ON A FULL 53-TARGET REBUILD: EMPTY. L1 726/726, L2 2266/2266.
#
# MISS 3 — CONTAINER HOLDERS. `Vec<str>` and `Vec<H>` built from a fn-local
#   borrow and returned admitted at rc 0; the #86 fixture set contained no
#   container holder at all. Same root as MISS 1 (the borrow enters by a
#   MUTATION), and it needs TWO doors, which a control proved are BOTH
#   load-bearing and NEITHER redundant:
#     (i)  apply_flow_outparams — the callee SUMMARY door (`out0<-0x2`), the
#          only one that covers a FREE FUNCTION `stash(&mut v, H { … })`.
#          Hooked BEFORE the existing loan filter and with its own gate: that
#          filter's three predicates are the LOAN channel's, and widening THEM
#          would widen inherit_loans / take_ref_borrows / the A2 alias edges in
#          one move — three rules in one control.
#     (ii) the `&mut self` RECEIVER arm — the only one that covers
#          `v.push(o.as_str())` on a `Vec<str>`, because `Vec<str>::push` comes
#          PREBUILT from the stdlib archive and has NO summary at all (fs=0,
#          measured — that is task #81 showing through). It needs none: it
#          reads the receiver's own ELEMENT TYPES. `stored_ref_elem` is not
#          reused there because it requires `is_ref_kind(at)`, which is exactly
#          what made the `Vec<H>` spelling deposit NOTHING even in the §B6
#          channel (srcs=[] measured, against srcs=[o,] for the `Vec<str>`
#          twin). The element-type match is what discriminates a STORE from a
#          read (`contains(&&T)`: type != element); the ref-ness never was.
#   CONTROL CHAIN (each door disabled alone, the other left in):
#     receiver arm off  -> vec_str rc 0 (RED), vec_struct rc 1, outparam rc 1
#     out-param arm off -> outparam rc 0 (RED), vec_str rc 1, vec_struct rc 1
#   — so each door has a fixture that fires it ALONE, which is why the
#   out-param pair exists separately from the two Vec pairs.
#   THE DIAGNOSTIC HAD TO MOVE WITH IT. The `Vec<H>` spelling first refused
#   with "cannot return reference to local variable '__ret_tmp_0'" — a name in
#   no source file. #77 round 2's repair chases `ref_sources_under(temp)` and
#   found nothing, because the §B6 channel never recorded a source for a
#   by-VALUE element. `note_holder_escape_prov` now deposits the §B6 source
#   too, through `store_ref_sources` (ADDITIVE — `add_ref_sources` would
#   `erase_ref_sources_under` the place first and lose an earlier push's
#   source, the permissive direction). Not a wider claim: it fires only where
#   the escape fact is already local/temp, i.e. the two channels are answering
#   the same question, one of them just where the diagnostic can read it.
#   RED LIST ON A FULL 53-TARGET REBUILD: EMPTY, on both of this hole's two
#   rebuilds (the doors, then the §B6 deposit).
#
# FIRE COUNTS, WITH THE INSTRUMENT STILL IN PLACE WHEN QUOTED
#   (LOGOS_86_TRACE over 2211 pass + 1413 fail fixtures + examples, one output
#   file per fixture so nothing interleaves):
#     gate 1 043 522 · let 606 · outparam 140 (107 files) · assign 47 (41
#     files) · recvstore 43 (25 files) · derefwrite 13 (13 files) · carry 5 ·
#     exempt-denied 2 (2 files)
#   IN-TREE, over a forced full 53-target rebuild (87 logosc processes,
#   LOGOS_DUMP_BC_HOLDERPROV, which now prints per door):
#     fired=36 · assign=18 · outparam=18 · derefwrite=0 · recvstore=0
#   So two of the four doors fire only in the CORPUS, not in the tree — and
#   they are pinned by fixtures that FIRE them (13 and 25 files respectively,
#   including the new refuse halves), which is the standard this repo applies
#   to a zero-firing arm. The place-write dead-door instrument reads 0 in both
#   populations, which is why those two hooks are gone rather than kept.
#
# THE SIXTEEN (8 fail + 8 pass). Every refuse has an admit twin whose ONE
# VARIABLE is where the carried borrow is ROOTED — a fn-LOCAL in the refuse
# half, a PARAMETER in the admit half — except the residency pair, whose one
# variable is whether the escaping borrow is rooted at the RESIDENCY HOLDER
# itself. Logos has no lifetime parameters, so the admit half IS the elision
# model and a red there is the over-refusal, not progress:
#   tests/logos/fail/bc_esc_holder_assign_field_dangle.logos
#   tests/logos/fail/bc_esc_holder_assign_whole_dangle.logos
#   tests/logos/fail/bc_esc_holder_assign_option_dangle.logos
#   tests/logos/fail/bc_esc_holder_assign_tuple_dangle.logos
#   tests/logos/fail/bc_esc_holder_residency_abuse_dangle.logos
#   tests/logos/fail/bc_esc_holder_container_vec_str_dangle.logos
#   tests/logos/fail/bc_esc_holder_container_vec_struct_dangle.logos
#   tests/logos/fail/bc_esc_holder_container_outparam_dangle.logos
#   tests/logos/pass/bc_esc_holder_assign_field_admit.logos
#   tests/logos/pass/bc_esc_holder_assign_whole_admit.logos
#   tests/logos/pass/bc_esc_holder_assign_option_admit.logos
#   tests/logos/pass/bc_esc_holder_assign_tuple_admit.logos
#   tests/logos/pass/bc_esc_holder_residency_backed_admit.logos
#   tests/logos/pass/bc_esc_holder_container_vec_str_admit.logos
#   tests/logos/pass/bc_esc_holder_container_vec_struct_admit.logos
#   tests/logos/pass/bc_esc_holder_container_outparam_admit.logos
# CANARIES RE-MEASURED GREEN, not assumed: examples/writ_container_showcase.logos
# (make_held_doc), tests/logos/fail/bc_argcomp_tvbuild_byvalue_fat_sig_fail.logos (was the _admit pin; refused since 2026-10-01, the signature verdict rustc gives),
# all 33 `bc_esc_holder_*` / `bc_fatret_*` / `bc_d1r3_*` tests
# (`ctest -R bc_esc_holder` 33/33, `ctest -R _bc_` 282/282,
# `ctest -L fail` 1413/1413).
# GATES: L1 726/726 + gates tier 36/36, L2 2272/2272 + gates tier 36/36, and
# all three tier_full sweep gates run SERIALLY and green
# (logos_09_plan_ground_census, logos_09_pull_shape,
# logos_09_direct_door_census). Door census re-derived BY DIRECT FILE LISTING:
# 2211 = 191 + 2020, doors unmoved at 36 = 10 + 26.
# UNCOVERED, COUNTED AND NAMED rather than implied:
#   (1) THE FRAME ESCAPE THROUGH A `&mut` PARAMETER IS STILL OPEN — task #78,
#       and this round deliberately did not touch it: `note_holder_escape_prov`
#       skips params by construction, because marking a parameter `is_local`
#       would refuse every later return of that parameter, not just the stored
#       borrow. 1 named door.
#   (2) THE REGISTRATION-LEVEL RESIDENCY EXEMPTION IS UNNARROWED — the
#       `residency_exempt.count(nm)` early-out inside `is_borrow_carrying_type`.
#       MISS 2 narrowed the four ESCAPE-GATE applications only. 1 named site.
#   (3) #81 SHOWED THROUGH AND IS NOT CLOSED: `Vec<str>::push` has no summary
#       because it is prebuilt (fs=0, measured here for the first time). MISS 3
#       routes AROUND it via the receiver arm rather than through it, so a
#       summary-less callee that is NOT a `&mut self` method and NOT a
#       container store still deposits nothing. Not measured how many such
#       shapes exist; stated as unproven rather than as a finding.
#   (4) THE ADDITIVE FIELD-WRITE RULE OVER-REFUSES ONE SHAPE BY DESIGN:
#       `let w = W{v:o.as_str()}; w.v = "static"; return w.v;` is refused
#       although the local borrow was overwritten. Priced deliberately (see
#       MISS 1); 0 occurrences in the corpus or the tree — the full rebuild and
#       L1/L2 are the measurement.
# 2026-08-20, +17/+17/0 (7333/3650/36 -> 7350/3667/36), predicted before the
# reconfigure and met exactly. #86 — A VALUE THAT HOLDS A BORROW ESCAPED BY
# RETURN, UNCHECKED. Runtime-confirmed use-after-free in four lines, no
# generics and no call:
#   `pub struct W { pub v: str }`
#   `pub fn bad() -> str { let o = String::from("hello");`
#   `                     let w: W = W { v: o.as_str() }; return w.v; }`  rc 0
#   THE SHAPE OF THE QUESTION. `check_return_value`'s gate asked "is this a
#   REFERENCE" (`is_ref_kind || is_borrow_carrying_type`, plus a retention arm
#   for the erased kinds `type_hides_borrow` names). It must ask "does this
#   value HOLD a borrow". #71 had already built that predicate —
#   `holds_any_ref`, read by `type_may_carry_borrow` — and it answered 1 for
#   every one of the nine measured spellings the whole time. THE HYPOTHESIS IN
#   THE TICKET WAS CONFIRMED BY MEASUREMENT, not assumed: instrumenting the
#   gate (`LOGOS_DUMP_RETGATE`, kept) split the nine into THREE groups, not
#   two, which is what named the third sub-site.
#   THREE SUB-SITES, THREE HUNKS, EACH SEPARATELY CONTROL-REVERTED:
#     (A) THE GATE. `-> W`, `-> (str,i64)`, `-> Option<str>` are none of the
#         three admitted kinds, so the gate never opened at all. New
#         `holds_gate` term + the F4 `prov_of_retained` fallback extended to
#         it. CONTROL `holds_gate := false`, logosc-only rebuild: struct /
#         tuple / option spellings back to rc 0, the other six keep rc 1.
#     (B) THE LET. `prov_[name]` was recorded only for a ref-kind or
#         `#[borrow_carrying]` binding, so `let w: W = W{v:o.as_str()}` left
#         `prov_` empty and the return gate — which for `-> str` DID open —
#         found nothing to say. A third branch records the ESCAPE FACT ONLY
#         (`is_local`/`is_temp`, never `params`), so the elision arm of
#         `check_return_value` cannot start firing on bindings that never fed
#         it. This arm also owns the value-returning spellings, because sema's
#         `make_return_with_drops` rewrites their returns through a
#         `let __ret_tmp_0` of the value type. CONTROL `:= false`: ALL EIGHT
#         gate-closable spellings back to rc 0.
#     (C) THE BORROW THE RECEIVER *CARRIES*. `mk(o.as_str()).get()` and
#         `let w = W{v:o.as_str()}; return w.get();` still admitted after (A)
#         and (B). NOT a generics defect and not a chained-call defect — the
#         plain bound spelling admits identically (measured). The callee
#         summary `W::get(&self) -> str` is `result<-0 EXACT` and that is
#         CORRECT: it is `stored_shared_extract`, the Rust-parity rule that a
#         `str` copied out of a `&W` has the FIELD's lifetime. So
#         `recv_contributes` is false and prov_of's MethodCall arm merged
#         nothing — nobody asked where the FIELD's borrow came from. New
#         clause merges the receiver's CARRIED escape fact. CONTROL
#         `if (false && ...)`: chained + bound spellings back to rc 0, the
#         other six keep rc 1. The three controls hit DISJOINT fixtures.
#   ⚠ THE CARRY CLAUSE MUST NOT READ `prov_of(receiver)`, and the first draft
#   did. A `&self` call spells its receiver `&w`, and prov_of's AddrOf arm
#   answers `is_local` for ANY local — that is the provenance of a borrow OF
#   `w`, not of the borrow `w` HOLDS, i.e. exactly the F2 over-refusal the
#   `recv_contributes` guard exists to prevent. MEASURED: it refused
#   `fn ok(s: str) -> str { let w = W{v:s}; return w.get(); }` (rc 1, "cannot
#   return reference to local variable 'w'") — THE ELISION CASE, which must
#   compile. `carried_prov_of_recv` reads the provenance recorded FOR THE
#   VALUE instead. pass/bc_esc_holder_return_chained_admit pins that mistake.
#   ⚠ `type_is_residency_exempt` SHIPS WITH THE GATE OR THE HATCH REDS.
#   `type_may_carry_borrow` routes through `loan_carrying_type`, which by
#   design does NOT apply `ts_.residency_exempt` (it feeds the LOAN channel);
#   the #86 gate is an ESCAPE gate, so it must apply it itself. CONTROL
#   (`return false` at the head of the helper, logosc rebuild + the one
#   target): examples/writ_container_showcase.logos `make_held_doc` fails,
#   "cannot return reference to local variable 'h'" — `return hold_any(&mut h,
#   e);` is the hatch's whole PURPOSE (`c4_exempt_return`).
#   RED LIST ON A FULL TREE REBUILD (51 logos targets: stdlib lang/mem/lcm/std,
#   lforge, peg_gen_logos, memoria-ctr/-store, ub_boundary, ctr_mod, examples):
#   EMPTY, on three separate full rebuilds (rc 0, 0 FAILED, 0 logos errors).
#   THE RED LIST THAT MATTERS IS THE REJECTED DESIGN'S. A first version used
#   the flat `collect_ref_sources` as the verdict channel; it stopped ninja at
#   `liblogos-mem.a` (target 2 of 51) and, measured under a soft mask, came out
#   at 106 hits / 41 unique sites, 0 REAL, 41 FALSE — 25 deem-emitted plan fns
#   (`ss_grp(&__pl, a)`: a borrow of a local the result never touches, which
#   the summary-aware `prov_of_retained` gets right and a flat source collector
#   cannot), 7 arena-backed WAny locals rooted at a param, 3 interning through
#   a scratch arena, and the residency hatch. That mask (`LOGOS_86_SOFT`) is
#   NOT in the landed patch: an env var that disables a safety check is the
#   un-abuse-checked hatch this repo has a rule about. `LOGOS_DUMP_RETGATE` and
#   `LOGOS_86_TRACE` are print-only and kept.
#   BOTH WIDE ARMS MEASURED FIRING IN-TREE, not argued (`LOGOS_86_TRACE` over a
#   full 51-target rebuild): `holds_gate` opens 49 387 times, the Let record
#   fires 1 226 times (12 distinct sites, all `loc=1 tmp=0`, e.g.
#   `ByteSplitter__reduce:449 first`, `format_args_str:120 f`,
#   `walk_program_params:1538 pick_ap`), the carry clause fires 2 times
#   (`writ_map_comp_new`, `writ_list_comp_new`). None is dead code, and the
#   first two counts are IDENTICAL before and after (C) — which is the evidence
#   that the third hunk did not perturb the first two.
#   THE SEVENTEEN (8 fail + 9 pass). Every refuse has an admit twin whose ONE
#   VARIABLE is where the carried borrow is ROOTED — a fn-LOCAL in the refuse
#   half, a PARAMETER in the admit half. Logos has no lifetime parameters, so
#   the admit half IS the elision model and a red there is the over-refusal,
#   not progress:
#     tests/logos/fail/bc_esc_holder_return_field_dangle.logos
#     tests/logos/fail/bc_esc_holder_return_struct_dangle.logos
#     tests/logos/fail/bc_esc_holder_return_tuple_dangle.logos
#     tests/logos/fail/bc_esc_holder_return_option_dangle.logos
#     tests/logos/fail/bc_esc_holder_return_chained_dangle.logos
#     tests/logos/fail/bc_esc_holder_return_method_dangle.logos
#     tests/logos/fail/bc_esc_holder_return_dyn_dangle.logos
#     tests/logos/fail/bc_esc_holder_return_generic_dangle.logos
#     tests/logos/pass/bc_esc_holder_return_field_admit.logos
#     tests/logos/pass/bc_esc_holder_return_struct_admit.logos
#     tests/logos/pass/bc_esc_holder_return_tuple_admit.logos
#     tests/logos/pass/bc_esc_holder_return_option_admit.logos
#     tests/logos/pass/bc_esc_holder_return_chained_admit.logos
#     tests/logos/pass/bc_esc_holder_return_method_admit.logos
#     tests/logos/pass/bc_esc_holder_return_dyn_admit.logos
#     tests/logos/pass/bc_esc_holder_return_generic_admit.logos
#     tests/logos/pass/bc_esc_holder_outparam_param_borrow_admit.logos
#   BITE-PROVEN, not asserted: with `src/compiler/borrow_check.cpp` restored to
#   7b72b89c and logosc relinked, ALL EIGHT fail fixtures go rc 1 through
#   `run_test.sh` (i.e. the compiler admits them) and ALL NINE pass fixtures
#   stay rc 0 — so the admit half is a genuine permissive guard and not
#   something this change made green.
#   UNCOVERED, COUNTED AND NAMED rather than implied:
#     (1) THE §B6 LOAN CHANNEL HAS NO CHAINED-CALL ARM. `collect_ref_sources`
#         deposits nothing for `mk(o.as_str()).get()`, so the diagnostic for
#         fail/bc_esc_holder_return_chained_dangle names the compiler temp
#         `__ret_tmp_0` instead of `o`. The #77-round repair that normally
#         recovers the user name asks that same channel. The string is PINNED
#         in the `.expected` so closing it is a visible edit. 1 of 17.
#     (2) #78 DOES NOT CLOSE WITH THIS, measured both ways: a callee-local
#         borrow stored through the caller's `&mut` out-param admits at rc 0
#         before AND after, and so does its DIRECT control (`out: &mut str`,
#         `*out = o.as_str()`). A different channel — the STORE side, not the
#         return gate. pass/bc_esc_holder_outparam_param_borrow_admit is the
#         permissive guard the eventual #78 repair has to keep green.
#     (3) #81 IS NOT CLOSED AND WAS NOT MEASURED HERE. Reasoning from the code
#         only: `prov_of_retained`'s Call arm falls back to `each_arg(one)`
#         when `flow_of_call` misses, which is the pre-F4 CONSERVATIVE rule, so
#         an unavailable foreign summary makes this channel more refusing, not
#         less. Stated as unproven rather than as a finding.
# 2026-08-20, +7/+7/0 (7326/3643/36 -> 7333/3650/36), predicted before the
# reconfigure and met exactly. #83 — A METHOD CALL ON A GENERIC RECEIVER WAS
# SUMMARY-BLIND, AND THE TICKET'S STATED CAUSE WAS REFUTED BY MEASUREMENT.
#   THE ROOT, instrumented. `resolve_method_flow` narrowing to zero candidates
#   for a TypeVar receiver was NOT it: that function is never entered on the
#   repro, because POST-mono the node is not a MethodCall at all. Mono
#   devirtualises a trait call on a TypeVar receiver into a `Code::Call` whose
#   callee it writes as its OWN worklist key (`K__thru`), while the function is
#   emitted as `<pkg>.K__thru__f__ref_K__slice_u8`. Summaries are keyed by the
#   LIR name ⇒ `flow_of_call` missed. A LOOKUP KEY IS NOT AN IDENTITY, again.
#   And PRE-mono, the generic-template pass was handed `flows == {}` outright,
#   so a generic fn with NO call site — checked only in that pass — was blind
#   in its whole body.
#   TWO ARMS, TWO REPAIRS, EACH SEPARATELY PINNED BY A FIXTURE THAT FIRES IT:
#     (1) `resolve_call_flow` gains a mono-key fallback via `FnIndex::by_bare`
#         (`bare_fn_name` of every function name), narrowed to symbols with NO
#         `__f__`/`__g__` signature tail — a fully mangled miss is a genuinely
#         unknown callee (residuals (a)/(e), #81's seam) and stays a miss.
#         Ambiguity ⇒ agree() ⇒ nullptr, never a guess.
#         PINNED BY fail/bc_esc_generic_monokey_dangle — two impls with
#         DIFFERENT summaries, so the pre-mono agree() cannot decide and only
#         the post-mono key resolution can.
#     (2) summaries are computed and consumed in the PRE-mono pass too.
#         PINNED BY fail/bc_esc_generic_uninst_dangle — no call site at all.
#   THE FIX IS PRECISE, NOT CONSERVATIVE, and that is the reason it was worth
#   the extra round. The measure-only round costed the documented (d) route
#   (unresolvable receiver ⇒ retains every ref-kind argument): green on this
#   tree, but it refuses `fn f<T: Tr>(t: &T) -> str { let o = String::from(..);
#   return t.pick(o.as_str()); }` where `pick` returns `self.s` — stricter than
#   BOTH the `&dyn` and the concrete spelling of the same program, which rustc
#   accepts (elision rule 3). Naming the callee instead resolves `result<-0x1`
#   and admits it. pass/bc_esc_generic_recv_admit and
#   pass/bc_esc_generic_monokey_admit are what keep that distinction visible: a
#   corpus that merely stays green cannot tell a precise fix from a blanket one.
#   THE SEVEN (4 fail + 3 pass), refuse/admit in pairs:
#     tests/logos/fail/bc_esc_generic_recv_dangle.logos
#     tests/logos/fail/bc_esc_generic_uninst_dangle.logos
#     tests/logos/fail/bc_esc_generic_monokey_dangle.logos
#     tests/logos/fail/bc_esc_generic_outparam_dangle.logos
#     tests/logos/pass/bc_esc_generic_recv_admit.logos
#     tests/logos/pass/bc_esc_generic_uninst_admit.logos
#     tests/logos/fail/bc_esc_generic_monokey_sig_fail.logos (was the _admit pin; refused since 2026-10-01)
#   CONTROLS, one variable each, logosc-only rebuild, restored between:
#     (1) `if (true) return nullptr;` at the head of the mono-key fallback ->
#         fail/bc_esc_generic_monokey_dangle rc 0 (defect back); the other six
#         fixtures keep their verdicts.
#     (2) `generic_templates_only ? nullptr : &flows` at the checker ->
#         fail/bc_esc_generic_uninst_dangle rc 0 (defect back); the other six
#         keep their verdicts.
#   That the two controls hit DISJOINT fixtures is what makes the arms
#   separately pinned rather than jointly.
#   RED LIST ON A FULL TREE REBUILD (51 logos targets: stdlib lang/mem/std,
#   lforge, peg_gen_logos, memoria-ctr/-store, ub_boundary, ctr_mod, examples):
#   EMPTY. rc 0, 0 logos errors. Build time 2m56s with the change against 3m09s
#   with the pre-mono summaries reverted on the same tree — the second
#   summarizer run is inside the build's noise.
#   ⚠ A SIDE EFFECT WORTH NAMING, NOT A CLOSURE: the generic-receiver spelling
#   of the OUT-PARAM channel now refuses too (fail/bc_esc_generic_outparam_
#   dangle, E0597), because `apply_flow_outparams` finally resolves the callee.
#   #78 — a CALLEE-local borrow stored through the caller's `&mut` — is
#   untouched and stays open.
# 2026-08-19, +2/+2/0 (7324/3641/36 -> 7326/3643/36), predicted before the
# reconfigure and met exactly. THE #80-VERIFY FINDINGS RE-VERIFIED, and the
# same rule applied to the repair the previous entry made.
#   (A) THE ENTRY BELOW'S OWN FINDING (2) LEFT A ZERO-FIRING ARM. It made
#       `place_slot_type`'s struct-key miss a LOUD DECLINE and justified it
#       with "zero misses measured" — which is exactly the shape finding (1)
#       refused one paragraph earlier: a report no program executes. Both
#       declines are now EXECUTABLE, one fixture per arm:
#         tests/logos/fail/mlirgen_place_slot_decline.logos       (struct miss)
#         tests/logos/fail/mlirgen_place_slot_null_decline.logos  (null type)
#       Fault injection in `declare_local_place`, same shape as
#       `__slotfit_canary`: `__slotmiss_canary*` sets `slot_decline_canary_`
#       so the `struct_types_` lookup takes its miss arm, `__slotnull_canary*`
#       asks with a null TypeRef. ONE PREFIX PER ARM because the fail runner's
#       assertion is `grep -F` over the whole `.expected`, and a two-line
#       pattern there is an OR — a single fixture asserting both texts would
#       stay green after either report was deleted.
#       CONTROLS, logosc-only rebuild each, restored to md5
#       868ffa31b10473d04be34f272d78b41a (mlir_gen_expr.cpp — the file then
#       took COMMENT-ONLY edits naming the two fixtures at their sites, so the
#       committed md5 is cb2ca02d27e239a85355d16277df5f49; the full rebuild and
#       every gate below ran on that one):
#         `if (false) bug(...)` on the NULL arm   -> null fixture rc 1
#                                                   ("logosc: wrote /dev/null")
#         `if (false) bug(...)` on the STRUCT arm -> struct fixture rc 1
#       And the perturbation that proves the struct arm's text without the
#       injection: `if (false && sit != struct_types_.end())` -> compiling
#       pass/bc_fatval_deferred_init_len reports the miss for
#       `bc_fatval_deferred_init_len.S` and `.W`, rc 1.
#   (B) THE NULL ARM WAS NOT A DEAD ARM — it fired once on correct code, and
#       the ask was SPECULATIVE. `gen_lvalue_addr`'s IndexRead case computed
#       the element stride EAGERLY, before dispatching on the receiver kind;
#       `TypeRef(Ptr/Ref).elem()` is null, so the two pointer-receiver arms
#       (which then recompute the stride from the POINTEE) asked
#       `place_slot_type(null)` and discarded the answer. Harmless while that
#       answer was a silent i32 guess; a FALSE REPORT once it became a decline.
#       Measured on pass/bc_fatval_deferred_init_len (one fire, backtrace via
#       LOGOS_MLIRGEN_ABORT_ON_BUG + gdb: place_slot_type <- gen_lvalue_addr).
#       Closed by making the ask LAZY, per receiver arm — the Slice and Array
#       arms ask, the two pointer arms keep the stride they already computed
#       from the pointee. No stride changes.
#       Also loud now: the NULL fallback used to answer i32, a FOUR-byte place,
#       which is smaller than every fat repr and most scalars — wrong in the
#       overwrite direction, the #80 defect's own shape.
#   (C) THE PROSE REPAIR THE ENTRY BELOW CLAIMS WAS INCOMPLETE. It fixed the
#       header map of pass/bc_fatval_deferred_init_len but not the three
#       SECTION headers, which a reader debugging a red reaches first:
#       "1-5" -> "1-6" (the call-arrival cell 6 is in that section),
#       "7-13" -> "7-17" (struct W is 14/15, zone_mut 16/17),
#       "22-28" -> "22-30" (the zone_mut control returns 29/30). The map at the
#       top and the section headers now both match the `return` values.
#   (D) THE SENSOR AND THE &mut [T] CELL RE-VERIFIED FROM SCRATCH, not taken on
#       report. `fail/mlirgen_slot_fits_sensor` rc 0; injection disabled
#       (`if (false && nm.rfind(...))`, logosc-only rebuild) -> rc 1 with
#       "logosc: wrote /dev/null", i.e. green-by-silence, restored to md5
#       bc71ba7e8873708727744ef7e4969243 before the next step. Injection WIDENED
#       to every deferred local -> pass/bc_fatval_deferred_init_len does not
#       compile, 11 sensor reports naming v1 v2 v4 v5 v6 sl cl st v7 and `ms`
#       — `ms` is the deferred `&mut [i64]` the #80 report called unbuildable,
#       so cell 31-36 bites on the class it was written for.
# +2 registry rows = 2 fail fixtures; the pass corpus is unmoved, so
# logos_09_direct_door_census's 2191/191/2000 stand (re-derived by direct file
# listing: `ls tests/logos/pass/*.logos|wc -l` = 2191,
# `ls tests/logos/pass/{wql_*,deem_*}.logos|wc -l` = 191).
# 2026-08-19, +1/+1/0 (7323/3640/36 -> 7324/3641/36), predicted before the
# reconfigure and met exactly. #80 VERIFY — three findings, and the +1 is the
# fixture that makes the first one executable.
#   (1) `check_slot_fits` WAS A SENSOR NOTHING EXECUTED. Measured with a
#       temporary fprintf on its comparison line: the guard is ASKED 45 494
#       times — 17 113 over the fixture corpus (4 473 programs, 399 of them
#       reaching a call site) and 28 381 over a full stdlib+examples build —
#       and `have` equalled `want` EVERY time. Correct codegen cannot reach the
#       report, so its green said nothing. It is now executed by a name-scoped
#       FAULT INJECTION in `declare_local_place`: a local named
#       `__slotfit_canary*` gets the pre-#80 8-byte handle slot, so the
#       assignment copies 16 into 8 and the compile fails with the sensor's own
#       words. Both halves control-reverted, logosc-only rebuild each:
#       injection disabled -> the fail fixture reds (rc 1, "stderr did not
#       contain"); sensor's report disabled (`if (true || have >= bytes)`) ->
#       same rc 1; both restored (md5 mlir_gen_stmt.cpp
#       bc71ba7e8873708727744ef7e4969243, mlir_gen_impl.hpp
#       bd9c4a8bae3ead2a74cf8f990a4ef187) and green again.
#         tests/logos/fail/mlirgen_slot_fits_sensor.logos
#   (2) `place_slot_type`'s Struct arm GUESSED on a `struct_types_` miss — it
#       fell through to `logos_to_mlir(Struct)` = the 8-byte handle `ptr`, i.e.
#       a place slot / element stride of 8 bytes for a struct of any size, and
#       since #80 also a deferred-`let` slot that registers `var_struct_`. The
#       miss is the open bare-name class (#58/#60/#61). Now a LOUD DECLINE
#       through the R2 sink. Measured on the same two sweeps: ZERO misses over
#       the corpus and the full build, so no program in the tree reaches it
#       today — the decline is there so the first one that does is a named
#       compile failure and not silent 8 bytes.
#   (3) REFUTED CLAIM REPAIRED. The #80 report said a `&mut [T]` local is
#       unbuildable and sema refuses every spelling. FALSE: the whole-array
#       borrow `let s: &mut [i64] = &mut a;` builds one, and so does the
#       DEFERRED spelling. Cells 31-36 of the fixture carry it — deferred
#       `&mut [i64]` + three live neighbours + write-through + the initialised
#       control — and they BITE: with the pre-#80 slot decision forced on for
#       every deferred local, `ms` does not compile ("copies 16 bytes of a fat
#       {data,meta} pair into a 8-byte slot"). The fixture's prose numbering was
#       also repaired in the same edit: the header said the overwrite was cell
#       14 and the controls 20-27, while the code returns 19-21 and 22-30.
#         tests/logos/pass/bc_fatval_deferred_init_len.logos  (30 -> 36 cells)
# +1 registry row = 1 fail fixture; the pass corpus is unmoved (an existing
# fixture grew cells), so logos_09_direct_door_census's 2191/191/2000 stand,
# re-derived by direct file listing.
# 2026-08-19, +7/+7/0 (7316/3633/36 -> 7323/3640/36), predicted before the
# reconfigure and met exactly. #77 ROUND 2 — the verify of the just-landed
# #77/#78/#79 returned four findings, each landed on its own with a stated rc
# and a full stdlib rebuild between:
#   (1) the summary SEED was blind to a by-value aggregate holding a SHARED
#       borrow, and the `approx` flag recorded only bits GUESSED IN, so an
#       INCOMPLETE mask printed EXACT and the #77 door trusted it. Seed closed
#       (`bc_holds_any_ref_type` in `can_carry`), flag split into
#       `over_approx` / `under_approx` with the under half CONSUMED (an
#       under-approximate summary is refused by `flow_of_call` /
#       `flow_of_method` / `flow_of_fnptr`, so every consumer takes its
#       summary-less route instead of trusting a mask that narrows). The
#       widening needed its Rust-parity cut in the SAME step —
#       `stored_shared_extract`, "a shared borrow copied out through a `&` has
#       the STORED borrow's lifetime" — measured: without it the full stdlib
#       rebuild came back 6 red, all in wql/plan_walker.logos.
#         tests/logos/fail/bc_esc_summary_seed_field_dangle.logos
#         tests/logos/pass/bc_esc_summary_seed_field_admit.logos
#   (2) `prov_of`'s Code::MethodCall arm had the SAME door defect #77 had just
#       fixed on Code::Call — its fat gate returned {} before the summary
#       consult. Measured twin, one variable: the method spelling admitted at
#       rc 0 while the free-fn spelling of the same body refused at rc 1.
#         tests/logos/fail/bc_esc_method_retain_dangle.logos
#         tests/logos/pass/bc_esc_method_retain_admit.logos
#   (3) #79's residual was understated: `flow_of_fnptr` resolves only a LOCAL
#       whose initializer is a known fn item, so a pointer arriving as a
#       PARAMETER or read from a STRUCT FIELD admitted a real dangle (and so
#       did the `fnptr_multi_` case round 1 named). An unresolvable indirect
#       callee now takes the documented (d) route.
#         tests/logos/fail/bc_esc_fnptr_param_dangle.logos
#         tests/logos/pass/bc_esc_fnptr_param_admit.logos
#   (4) the #77 repair leaked a compiler-internal temp name: a function with a
#       droppable local printed "local variable '__ret_tmp_0'" where the thin
#       twin correctly named `t`. No fixture pinned that path.
#         tests/logos/fail/bc_esc_ret_temp_name.logos
# +7 registry rows = 4 fail + 3 pass; tier_commit unmoved — none of the seven
# is a lint or a census gate.
# 2026-08-19, +1/+1/0 (7315/3632/36 -> 7316/3633/36), predicted before the
# reconfigure and met exactly. #80 — A DEFERRED-INIT LOCAL OF A FAT TYPE GOT AN
# 8-BYTE SLOT. `let v: T;` with no initialiser decided its slot with
# `logos_to_mlir(T)`, which is the by-pointer HANDLE query and answers `ptr` for
# every fat repr, and it registered no shape; the INITIALISED `let` arms each
# allocate the storage type (slice/dyn/closure/tuple/enum) and register the
# shape that makes a read take the slot AS the value. So a deferred fat local
# had an 8-byte slot that the later `v = …` memcpy'd 16 bytes into — a stack
# overwrite of the next local — and every read loaded through it once too many.
# Measured PRE-EXISTING at 6440e565 (2026-08-04): identical values AND
# byte-identical `@main` IR on both binaries; `git blame` puts the branch at
# 813aa91b5 (2026-05-11). NOT caused by the #70-#79 borrow-check work.
#   THE FIX IS ONE DECISION SITE: `MLIRGenImpl::declare_local_place`
#   (src/compiler/mlir_gen_stmt.cpp), called from the `!val_le` branch of
#   `gen_let_inner`. It states each kind's convention by mirroring the
#   initialised arm it has to agree with — Slice/Closure/Tuple → the 16-byte
#   pair + `var_tuple_`; TraitObject (incl. `&dyn`, `Box<dyn>`) → dyn_llvm_type
#   + `var_dyn_trait_`; tagged Enum → the inline body + `var_tagged_enum_`;
#   Struct → place_slot_type + `var_struct_`; Array → the array + var_subscript_;
#   `&Struct`/`&mut Struct` → an 8-byte slot + var_local_ptrs_ (the `let mut r =
#   &s` arm, since a deferred binding is rebindable by construction); scalars
#   unchanged. A raw `*const/*mut dyn` deliberately keeps HANDLE semantics.
#   THE CLASS, measured cell by cell (probe -> before -> after):
#     str 1 -> 5 · &[i64] 2 -> 3 · &dyn SIGSEGV -> 7 · closure SIGSEGV -> 7 ·
#     Box<dyn> SIGSEGV -> 7 · FatZoneMut 10 -> 0 · [i64;3] COMPILE_FAIL -> 6 ·
#     neighbour local clobbered (a=5) -> intact. Shapes: straight-line, block,
#     if/else arms, match arms, `let mut`, value-through-a-call — all 1/0 -> 5.
#     Unmoved and correct before and after: tuple, struct, String, i64, &i64,
#     and every initialised twin.
#   PLUS TWO SITES THE FIX EXPOSES RATHER THAN CAUSES: `gen_assign` had no
#   whole-TUPLE rebind arm (it worked only because the 8-byte slot ALIASED the
#   RHS temporary), and every value-copy rebind arm memcpy'd into the slot with
#   no size check. `check_slot_fits` now compares the destination alloca's
#   allocated type against the copy size and reports a malfunction through the
#   R2 sink — under it, the OLD slot decision is a COMPILE ERROR instead of a
#   silent stack overwrite (measured: with the fix reverted behind an env gate,
#   str / slice / closure / the clobber probe all fail to compile naming the
#   8-byte slot; the whole stdlib builds with the fix and fires it 0 times).
#   ⚠ CORRECTED BY THE #80 VERIFY (entry above): "fires it 0 times" was the
#   whole of the evidence for the sensor, and a report arm no program executes
#   is not evidence at all. It is now asked 45 494 times with 0 fires AND its
#   report is executed by tests/logos/fail/mlirgen_slot_fits_sensor.logos
#   THE FIXTURE: tests/logos/pass/bc_fatval_deferred_init_len.logos — 36
#   assertions (30 at landing + cells 31-36, the deferred `&mut [T]` class the
#   report had called unbuildable), one exit code each, every one bite-proven by
#   perturbing its constant or, for 31-36, by forcing the pre-#80 slot decision.
#   Cells 22-30 are the INITIALISED controls in the same file, so a "fix" that
#   broke both spellings into agreement cannot satisfy it.
#   DEBT PAID: four admit fixtures asserted `len() >= 0` — a tautology forced by
#   this defect — and now assert the real length: bc_fatret_nested_call_admit,
#   bc_fatret_methodarg_admit (5), bc_esc_fnptr_admit (5),
#   bc_esc_outparam_scope_admit (5 and 2). All four bite (perturbed -> rc 1).
#   bc_fatret_struct_field_admit was named in the brief but never had the
#   weakening — it asserts `*held.r == 9` and is untouched.
# 2026-08-19, +6/+6/0 (7309/3626/36 -> 7315/3632/36), predicted before the
# reconfigure and met exactly. #77 / #78 / #79 — THE THREE ESCAPE CHANNELS THAT
# NEVER ASKED THE CALLEE, landed ONE AT A TIME, each with its own full stdlib
# rebuild as the red list and its own control revert. The previous entry's
# closing sentence is the brief for this one: the deposit site consults a
# summary, and NO OTHER escape site did. That framing was TESTED here and it
# holds for two of the three — but #77 turned out not to be summary-blind by
# its RULE at all, only by its DOOR (see below).
#   #77 RETURN ESCAPE — `prov_of`'s `Code::Call` arm opened on
#   `is_borrow_carrying_type(result)`, so a call returning a bare `&i64`
#   returned {} two lines BEFORE the summary consult that was already there and
#   already correct. Widened to `type_may_carry_borrow` (the predicate the
#   §B6 deposit arm moved to at round 14 / Q5 for the same question).
#   RED LIST of the un-narrowed widening, measured on a full stdlib rebuild:
#   3, all in `eval_sexpr` (stdlib/mem/wql/deem/tpl.logos:329/420/424, the three
#   `return RtVal::S(intern(scratch, &t))` spellings), all classified FALSE —
#   `intern` (deem.logos:1062) retains only its ARENA; `Writ::wstring` COPIES
#   the bytes (copy_bytes, stdlib/lang/writ/wstring.logos:58) and declares
#   `&'a WString` tied to `self` alone, so rustc accepts all three. The bit
#   came from `Writ::wstring` being UNAVAILABLE across the package boundary
#   (#81) and `call_result_taint`'s (a)-(d) fallback tying the result to every
#   borrowing operand: `intern: result<-0x3` where the truth is `0x1`.
#   THE NARROWING, and it is a new FACT the summary now carries:
#   `FlowSummary::approx` — true iff a mask bit came from a GUESS (this
#   function's own fallback, or a callee whose summary is itself approx),
#   monotone, in the same fixpoint as the masks (`flow_eq`, +1 per fn in the
#   ICE's derived round bound). The NEW door takes EXACT summaries only; the
#   OLD `#[borrow_carrying]` door is untouched, because that is the behaviour
#   every bc_* pin was measured against. Red list after the narrowing: 0.
#   UNCOVERED, stated with repro paths rather than hidden: (i) a ref result
#   whose callee summary is approx — every cross-package callee — still
#   admits; (ii) `pick(h: H) -> &i64 { return h.r; }` with `H { r: &i64 }`
#   passed BY VALUE summarises `result<-0` (sandbox/escchan/p_struct.logos,
#   rc 0) and so does the array spelling (sandbox/escchan/p_arr.logos) — a
#   SUMMARIZER SEED gap, not a channel gap: `seed()` marks a by-value aggregate param through
#   `bc_holds_mut_ref_type`, which does not see a plain `&`. Widening that seed
#   moves every channel at once and needs its own measured red list.
#   #78 OUT-PARAM SCOPE ESCAPE — `apply_flow_outparams` read `to_outparam[j]`
#   and moved LOANS and alias edges through it, so a later MUTATION was caught;
#   nothing wrote `ref_borrow_sources_`, so the source simply DYING was
#   invisible. `set2(&mut k, owner.as_str())` admitted at rc 0 while the direct
#   `k.f = owner.as_str()` refused with E0597 naming `k`. Deposit added at the
#   same site, keyed to the out-param ROOT (the mask names a PARAMETER, as A2
#   and X1 already had to say). RED LIST on the full stdlib rebuild: 0.
#   #79 FN-POINTER CALL — the §B6 `FnPtrCall` arm applied the summary-LESS
#   filter triple only, so a fat by-value arg deposited nothing:
#   `let f: fn(str)->str = keep1; v = f(owner.as_str())` admitted while the
#   identical direct call refused. `flow_of_fnptr` (G1's resolver: known fn
#   ITEM, never reassigned) is now consulted, i.e. the priced-and-not-taken
#   option ("be conservative for every ref-typed arg through any pointer") is
#   NOT what landed. RED LIST on the full stdlib rebuild: 0. UNCOVERED: a
#   pointer in `fnptr_multi_` (assigned two different fns) resolves to nullptr
#   and its dangle still admits — sandbox/escchan/r79_multi.logos, rc 0; and a
#   ClosureCall's ARGUMENTS are still never consulted (a closure body is never
#   summarised; its CAPTURES are, and were already).
#   THE ARMS EXECUTE, fire-printed over one `stdlib/mem` module build and the
#   prints then REMOVED (this is the check the previous round's two deleted
#   arms failed): #77's new door TAKEN 408 times on exact summaries and SHUT
#   238 times on approx ones; #78's deposit 68 times; #79's summary term admits
#   238 arguments that none of the other three predicates admit. All with 0
#   reds, so each is live and each is priced.
#   THE PAIRS, +3 fail / +3 pass, each pair one variable:
#     fail/bc_esc_return_summary_dangle  · pass/bc_esc_return_summary_admit
#       (which argument `second<'a>(a:&i64, b:&'a i64)` retains — the local or
#        the parameter; `result<-0x2`, so the arm does not tie every ref arg)
#     fail/bc_esc_outparam_scope_dangle  · pass/bc_esc_outparam_scope_admit
#       (the stored borrow's SOURCE — an inner-block local, or the caller's own
#        parameter; the admit half carries the static-literal direction too)
#     fail/bc_esc_fnptr_dangle           · pass/bc_esc_fnptr_admit
#       (what the pointed-to fn DOES — returns its argument, or a literal)
#   CONTROL REVERTS, each perturbing the side that fires, each restored to a
#   green checkpoint before the next: #77 gate reverted to `is_borrow_carrying_
#   type` -> its fail fixture rc 1 (ch2/ch3 unmoved); #77 mask ignored (tie
#   every arg) -> its ADMIT fixture rc 1 AND the stdlib build breaks in 2 places
#   (`parse`, `wbs_read`); #78 deposit `if (false)` -> its fail fixture rc 1
#   (ch1 rc 0); #78 out-param mask ignored -> the stdlib build breaks
#   (`ward_rule_join`, "cannot borrow 'wp' as mutable"); #79 summary term
#   `&& false` -> its fail fixture rc 1 (ch2 rc 0).
# 2026-08-19, +8/+8/0 (7301/3618/36 -> 7309/3626/36), predicted before the
# reconfigure and met exactly. #71/#72: THE RAW-POINTER ROUND TRIP SEVERED
# BORROW PROVENANCE, IN TWO SEPARATE CHANNELS, AND BOTH ARE CLOSED AT THE
# DEPOSIT SITE (collect_ref_sources_paths) — NOT AT THE RETURN SITE. The
# round's own verify measured the difference and it is not a quibble: the
# return-escape channel never consults a flow summary, it is keyed on the
# DECLARED #[borrow_carrying] attribute, so `fn bad() -> &i64 { let t = 9;
# return keepr(&t); }` — a plain &i64 through a one-line identity call —
# still ADMITS (task #77, with the same shape for FnPtrCall/ClosureCall in
# #79 and the out-param scope-escape half in #78). "Closed" here means: the
# deposit site now ties what the callee's summary says it retains, which is
# what #72's cross-fn shape and #71's struct-field shape needed.
#   Layer 1 — src/compiler/borrow_flow_summary.inc. Four repairs to the
#   summarizer's `taint_of` / `call_result_taint`: a `SlicePtr` arm (`s.as_ptr()`
#   on a SLICE is a node, not a MethodCall), an address-arithmetic PEEL entered
#   from a Cast into a carrying type (`(p as i64 + 8) as *const T` decays the
#   static type, so no can_carry-GATED BinOp arm can see it), a `PtrArith` arm
#   (`p.byte_add(n)` is its own node — found while bite-proving the peel), and
#   the fallback ARG gate widened from a three-predicate triple to the same
#   `can_carry` the RESULT gate one line above already used (the asymmetry
#   inside one fallback WAS the defect: bodyless `str_from_raw` contributed
#   nothing, so the whole `string_as_str` family read `result<-0`).
#   TWO ARMS WERE WRITTEN, MEASURED DEAD AND REMOVED rather than shipped: a
#   gated `BinOp` and a gated `Unary` arm executed ZERO times over the probes,
#   the stdlib and examples/deem_memoria_showcase.logos (fire-print) — a BinOp
#   can never be pointer-typed and generic bodies are never summarised.
#   Layer 2 — src/compiler/borrow_check.cpp collect_ref_sources_paths. The
#   per-arg filters never consulted a summary, so a FAT by-value argument
#   (`my_as_str2(owner.as_str())`) tied nothing even when the callee's summary
#   said `result<-0x1`. An argument now ties iff the callee's flow summary says
#   its bit reaches the result, which keeps the tv_build exemption BY
#   CONSTRUCTION (`tvb` summarises `result<-0`; measured) instead of by a
#   fat-versus-plain guess. The MethodCall arm's entry gate widens the same way
#   (`result_borrows_self` asks only about the RECEIVER, so a method retaining
#   an ARGUMENT was invisible).
#   THE SIX NEW TESTS, three refuse/admit PAIRS, one per channel:
#     tests/logos/fail/bc_flowsum_rawtrip_outparam_dangle.logos
#     tests/logos/pass/bc_flowsum_rawtrip_outparam_admit.logos
#     tests/logos/fail/bc_fatret_nested_call_dangle.logos
#     tests/logos/fail/bc_fatret_nested_call_sig_fail.logos (was the _admit pin; refused since 2026-10-01)
#     tests/logos/fail/bc_fatret_methodarg_dangle.logos
#     tests/logos/pass/bc_fatret_methodarg_admit.logos
#   Each admit twin differs from its dangle twin by ONE VARIABLE — whether the
#   callee RETAINS its argument — not by the argument's type, which is the same
#   fat `str` on both sides. None is tier_commit; none is imported; the names
#   carry the `bc_` prefix and so stay outside the `logos_09` glob populations.
#   Layer 3 — #71, the plain-struct raw-ref FIELD, lands here too, with its own
#   pair (+2 of the 8). `type_may_carry_borrow` is the ENTRY gate of the EC::Call
#   arm and it answered NO for `struct H { r: &i64 }`: not a ref kind, not
#   `#[borrow_carrying]`, not loan-carrying (that set propagates only NAMED
#   carriers), no type_args, not a tuple, not an array — so the arg loop inside
#   the `if` never ran and `pick(H { r: &tmp })` escaped at rc 0 while its
#   generic twin `H<T> { r: T }` refused. New `TypeSets::holds_any_ref`:
#   holds_mut_ref's fixpoint with ONE predicate changed (MutRef -> is_ref_kind)
#   plus tuple/array element seeding, which holds_mut_ref's SET BUILDER lacks.
#     tests/logos/fail/bc_fatret_struct_field_dangle.logos
#     tests/logos/pass/bc_fatret_struct_field_admit.logos
#   THE WIDENING WAS PRICED BEFORE IT LANDED, not after: 446 names enter the set
#   where holds_mut_ref holds 17 (measured over the whole stdlib), and against
#   that the corpus moved ZERO rows — L1 725/725, L2 2213/2213, `ctest -R _bc_`
#   226/226, `ctest -L fail` 1382/1382, and the stdlib itself still builds. The
#   abuse-direction control (`if (!n.empty()) return true;` — every named type
#   carries) reds the STDLIB build, so the set's NARROWNESS is load-bearing and
#   the green is not vacuous.
# 2026-08-19 (post-landing repair, no count change): the #75 fix's own verify
# found its residual REACHABLE, and it is closed here. The point packed the
# ordinal into 20 bits, so past 1,048,575 statements on ONE physical line the
# ordinal SATURATED and every later statement collapsed to one point — the fix
# silently re-opened the exact hole it exists for, in exactly the channel it
# exists for (a single-line emitted module puts its whole statement count on
# line 1). Witness pair, built by the verify and re-run here on the widened
# build: sandbox/verify75/big_sub.logos (1,000,004 statements on one line) and
# sandbox/verify75/big_sat.logos (1,100,004) straddle the cap — the second read
# rc 0 at 20 bits and reads rc 1 now. A line is uint32, so (uint64(line) << 32) | ord is EXACT: the
# point domain is the full cross product and nothing is packed away.
# Also repaired, same round, no count change: pass/bc_line_ordinal_emitted_admit
# now CALLS the emitted fn and asserts its value (its `main` was `return 0i32;`,
# so "compiles, links and runs" asserted nothing past codegen — bite-proven);
# direct_door_census_gate.sh's header numbers corrected to the measured 26
# doors / 11 fixtures / 36 corpus doors, its tautological CLAUSE-3 attribution
# leg DELETED with the reason (same accumulator read twice — CLAUSE 4 and
# CLAUSE 5 are what actually check attribution), its vacuous `overlap` pin
# marked as set-arithmetic rather than left reading like a check, and its
# clause labels reconciled with the code.

# 2026-08-19, +1/+1/0 (7300/3617/36 -> 7301/3618/36), predicted before the
# reconfigure and met exactly. #76: THE DIRECT DOORS OUTSIDE THE QUERY GLOB WERE
# PINNED BY NOTHING. `logos_09_pull_shape` and `logos_09_plan_ground_census`
# both sweep `pass/wql_*` + `pass/deem_*` — 191 of 2180 pass fixtures — and
# between them pin 10 ADR 0025 §12 direct doors. The corpus holds 36. The new
# `logos_09_direct_door_census` (tier_full, +1 test, not tier_commit, not
# imported) sweeps ALL 2180 and pins the rest.
#   THE PARTITION, asserted in the gate: corpus 2180 = glob 191 + nonglob 1989,
#   the glob half read with the LITERAL shell globs the other two gates use and
#   compared as a SET against the prefix rule, plus swept-vs-listed both ways —
#   which is the only half of that clause not forced by arithmetic.
#   THE COUNT WAS RE-DERIVED, NOT INHERITED. The briefed floor was 22 (the
#   S5-direct verify over the 69 non-glob fixtures mentioning `deem`, counted by
#   the `^pub struct …Dx… {` shape). Measured: 26. +2 `memoria_showcase_deem`
#   (4 doors, not 2) and +1 `memoria_ctr_vec_deem`, all three emitted into
#   `logos.gen.*` units that the inherited user-module dump rule DROPS; +1
#   `container_item_from_module`, which does not compile standalone at all
#   (needs `-l libctr_mod.a`, exit 4) and contributed a silent zero. 22+2+1+1=26.
#   THE RULE IS SCOPED BY PROVENANCE, NOT SHAPE, and the corpus forced it:
#   `pass/bc_d8_quote_field_split_admit` emits `#[borrow_carrying] pub struct
#   QuoteDx` with a matching `next_batch` from `gen_quote` — a HAND-WRITTEN
#   mimic (tasks #74/#75), 2 of the 5 door spellings. A shape-only wide count
#   reads it as a half-emitted door. Every `--gen-dir` unit carries
#   `// emitted by: <fn>`; only `deem` units may hold a door, and the mimic is
#   pinned per spelling in a non-deem residual so it cannot absorb a real one.
#   PER-FIXTURE PLAN↔ARTIFACT IDENTITY: `LOGOS_TRACE_PLAN=1` states the decision
#   in words ("`_stream` DOOR is now the §12 DIRECT form"); plan 36 == artifact
#   36, compared PER FIXTURE, because two totals agree while a door moves.
#   BITES (5, each on a sandbox copy of the swept dumps fed back through the
#   script's 4th argument, each restored md5-proven with a green checkpoint):
#     B1 retype one facade in `memoria_ctr_plan_pushdown` -> CLAUSE 3 reads
#        36/36/36/35/36/36 + PIN dx_facade.
#     B2 delete a whole door unit from `container_item_from_module` -> CLAUSE 4
#        (1 pinned, 0 measured) + CLAUSE 5 (plan 1, artifact 0) + 8 pins.
#     B3 re-attribute one door unit's emitter to `gen_quote` -> CLAUSE 4 +
#        CLAUSE 5 + 14 pins, the residual naming the fixture.
#     B4 set one fixture's recorded rc to 4 -> CLAUSE 2 + PIN unswept 0->1.
#     B5 remove one fixture's rc file -> CLAUSE 1 "never probed".
#   NOT A NARROWING OF ANYTHING: no existing pin moved, `logos_09_pull_shape`'s
#   10 is re-measured here by an independent sweep and CONFIRMED — including on
#   the two GLOB fixtures that gate cannot compile (`wql_mapping_cross_module
#   _e2e`, `wql_wref_field_pkg`, 0 doors each), a fact nothing recorded before.
# 2026-08-19, +4/+4/0 (7296/3613/36 -> 7300/3617/36), predicted before the
# reconfigure and met exactly. #75: LOAN LIVENESS WAS KEYED ON THE SOURCE LINE.
# `release_dead_borrows(cur_line)` released a loan whose holder's last use was
# `<= cur_line`, so two statements sharing ONE physical line released the first
# one's loans before the second one's conflicting use was checked — and every
# metaprog emitter that pushes a whole module as a single-line string was
# thereby exempt from ALL exclusivity checking (move checks and the §B6 escape
# channel still fired, which is why the hole looked like coverage). The key is
# now the pair (line, per-line statement ordinal), lexicographic; statements on
# distinct lines keep ordinal 0 and compare exactly as their lines did, so
# multi-line code is bit-identical and only shared-line code changes.
#   fail/bc_line_ordinal_oneline_fail — the whole hazard on one line; refused
#     with the checker's own B-arm spelling (REUSED, not minted). BITE: dropping
#     the later `p.at` removes the conflict and the assertion misses (rc 1).
#   pass/bc_line_ordinal_admit — two legs the ordinal must NOT refuse: the
#     multi-line original (the bit-identical half) and the SAME pattern on one
#     line with the loan dead before the reborrow (single-line code is checked,
#     not blanket-refused). BITES: moving `p.at` after `w.plain()` reds leg 2
#     (one-line) and leg 1 (multi-line) independently.
# The second pair pins the CHANNEL the hole was found in — a metaprog handler
# that push_str's a WHOLE MODULE as ONE line — because no stdlib emitter in the
# tree emits a single-line fn body today, so without it the class is pinned only
# by hand-written one-liners:
#   fail/bc_line_ordinal_emitted_oneline_fail — the emitted chunk carries the
#     same hazard; MEASURED rc 0 on the pre-#75 compiler, rc 1 now. BITE:
#     dropping the later `p.at` INSIDE the emitted string kills the refusal.
#   pass/bc_line_ordinal_emitted_admit — byte-identical emitter, conflicting use
#     removed; the single-line emitted module still compiles and runs. BITE:
#     putting `w.plain()` back into the emitted string reds it.
# CONTROL: forcing the ordinal to 0 at its assignment site (`stmt_point`, not a
# call site) rebuilds a compiler that admits the fail fixtures again and leaves
# both admits green — the pin is held by the ordinal, not by anything else in
# the round.
# 2026-08-19, +2/+2/0 (7294/3611/36 -> 7296/3613/36), predicted before the
# reconfigure and met exactly: the #74 fix round's OWN verify found a second
# site of the class it had just closed, and this pair pins it. A MATCH
# SCRUTINEE is a whole-value read; `take_borrow`'s B83 arm has refused
# whole-value shared borrows against a live MUT FIELD loan since it was
# written, but the scrutinee is visited non-consumingly and never reaches
# take_borrow — the only guard that ran was `check_live`, which reads the
# WHOLE-VARIABLE flag alone. Found by a ONE-TOKEN twin pair (loan on `&mut d`
# refuses / loan on `&mut d.a` ADMITTED, same `match &d`), pre-existing and
# with zero instances corpus-wide — the permissive shape.
#   fail/bc_d8_match_scrutinee_field_loan_fail — refuses with B83's own
#     spelling (REUSED, not minted: same fact, two routes). BITE: moving the
#     loan's last use BEFORE the match kills it under NLL and the assertion
#     misses (rc 1) — so the guard does not outlive the loan.
#   pass/bc_d8_match_scrutinee_disjoint_admit — three legs the guard must NOT
#     refuse: a disjoint FIELD scrutinee, the same `match &d` after the loan is
#     dead, and a CALL scrutinee (the direct emitter's own shape). BITE: leg 1's
#     `&d.b` → `&d` reds the fixture.
# 2026-08-19, +1/+1/0 (7293/3610/36 -> 7294/3611/36), predicted before the
# reconfigure and MEASURED exactly: V2-M1 — the §12 `direct` door ADMITTED a
# query whose emitted door does not compile. `emit_simple`'s `dx_on` cascade
# asked nine questions and not the tenth: is the rendered `select`/`where`
# INFALLIBLE? `emit_sexpr` lowers checked-integer arithmetic through the
# error-returning tower (`el_addu(..)?`), and that `?` is well-typed in the
# buffered `_run` (`Result<Vec<E>, ElError>`) and NOT in the direct door's
# `next_batch` (`Option<&[E]>`), so `select (e.key, e.val + 1u64)` or
# `where e.key + 1u64 > 30u64` over a container walk emitted
# `'?' operator used in function that does not return Result<T, E>` against a fn
# nobody wrote. All ten corpus doors project bare fields, so no gate saw it.
# CLOSED AT THE DECISION SITE, not at the emitter: a new cascade clause
# (`clause_infallible`, rexpr_walk.logos) refuses the door and states why. The
# alternative — threading the error out of `next_batch` — is UNAVAILABLE, and
# that is a fact about `BatchStream<B>::next(&mut self) -> Option<B>`
# (stdlib/lang/stream/stream.logos): the pull protocol has no error channel, so
# a `Result`-returning `next_batch` could only be re-wrapped by DISCARDING the
# error at the trait facade, trading a compile-time red for a short answer.
# One test:
#   pass/deem_direct_fallible_buffered — the one-token pair-mate of
#     `deem_direct_stream_pull` (`+ 1u64` in the projection). It COMPILES (which
#     is the refusal, and the failure mode no runtime oracle reaches), reads
#     `pk == 1` — the BUFFERED door's signature, against its direct sibling's
#     `pk >= 2` over the same container and the same 2000 rows — and its rows,
#     key-sum and value-sum equal the CONTAINER'S OWN CURSOR walked with the
#     same predicate and the `+ 1` applied by hand. Bite-proven: perturbing the
#     new clause to `false && (…)` re-admits the query and the fixture reds at
#     COMPILE time with the exact two errors above, while its bare-field sibling
#     stays rc 0; restored md5-asserted (rexpr_walk.logos
#     44c0ae2f62fdafd04c64696cd2378fad).
# `deem_direct_fallible_buffered` IS a `deem_*` fixture and therefore joins the
# logos_09 glob populations. Both were re-derived and both are green:
#   logos_09_plan_ground_census — EXPECT_FIXTURES 190 -> 191, EXPECT_OUTQ
#     608 -> 609, EXPECT_OUTHEAD["query output"] 480 -> 481, EXPECT_NOMAT
#     readonce 28 -> 29, EXPECT_REFUSED 491 -> 492, EXPECT_DIRECT unmoved at 10.
#     The per-clause refusal census moved OFF the comment and INTO code
#     (`EXPECT_DXWHY`, thirteen first-reason counts with an asserted sum);
#     `slice` 82 -> 55 and `notfwd` 51 -> 50 are pure RE-ATTRIBUTION — the new
#     clause is a SHAPE clause and is asked before the SOURCE clauses, so 28
#     queries that were refused for their source are now refused for their
#     arithmetic. Bite-proven: moving the clause to the END of the cascade reds
#     exactly those three per-clause pins and leaves EXPECT_REFUSED (492) GREEN,
#     which is the hole a total-only pin had.
#   logos_09_pull_shape — dumps 173 -> 174, nb_all 1040 -> 1041, nb_pull
#     1030 -> 1031, both batch-loop counts 1030 -> 1031; nb_forward and all four
#     door counts UNMOVED at 10, which is the fixture's own assertion read off
#     the artifact.
# 2026-08-19, +2/+2/0 (7291/3608/36 -> 7293/3610/36), predicted before the
# reconfigure and MEASURED exactly: V1-M1 — the SHARED half of the receiver
# conflict check. `check_recv_conflict` consulted the field-loan table for
# `is_mut` receivers ONLY, so a `&self` method call on the WHOLE variable while
# one of its FIELDS carried a live mut loan was ADMITTED. The D8 landing above
# is what exposed it: D8 moved the receiver loan out of the whole-variable flag
# (`mut_borrowed`, which check_live refuses for any use) into the field table,
# leaving this arm as the only guard on the path — and it had no shared branch.
# A `self` receiver is the only spelling that reaches it, because `self` is a
# reference parameter and sema never wraps it in an AddrOfTemp; the value-local
# twin goes to take_borrow, whose shared arm (§B83) has had the check all along.
# Two tests, one PAIR:
#   fail/bc_d8_shared_use_while_field_mut_fail — the quote_item! channel; the
#     `&self` method READS `self.w.at`, the field `self.w.next_batch()` holds
#     `&mut` and mutates, so the alias is real and not a shape technicality.
#     Control-reverted: with the new arm disabled the file emits NO diagnostic
#     at all (admitted), rc 1 against its .expected.
#   pass/bc_d8_disjoint_field_use_admit — the same live loan on `self.a.w`, but
#     four following uses at three depths all name DISJOINT places, including a
#     DEEP SIBLING (`self.a.sc`, under the same field `a` the loan is rooted
#     in). Bite-proven: disabling the D8 field split (loan widens to whole
#     `self`) reds it on the disjoint writes and the deep sibling; restored
#     md5-asserted (borrow_check.cpp 7c7ac0b4ae62ebf2926c031d1e5e342a).
# Both are bc_* and so stay outside the logos_09 glob populations — the
# deem_*/wql_* gate counts are unaffected and were not re-derived.
# 2026-08-19, +1/+1/0 (7290/3607/36 -> 7291/3608/36), predicted before the
# reconfigure and MEASURED exactly: ADR 0025 §12 — the `direct` STREAM DOOR
# lands, unblocked by D8 above (the fix that closed #74 is what made this stage
# possible; the two are separate landings and this one adds exactly one test).
#   pass/deem_direct_stream_pull  — the direct door pulls MULTI-PACKET (pk >= 2
#     over 2000 rows in an ordered_map) and its rows and key-sum equal the
#     CONTAINER'S OWN CURSOR walked with the same predicate — a different
#     mechanism, not the emitter compared with itself — and the buffered `_run`
#     Vec surface still agrees. Bite-proven three ways, each restored md5-asserted:
#     `pk < 2u64` -> `pk < 200000u64` gives rc 3; the oracle's `> 30u64` -> `> 33u64`
#     gives rc 4 (the FIRST attempt, `> 31u64`, did NOT bite — the keys are
#     multiples of 3, so 30 and 31 select the same set; recorded because a
#     perturbation that changes no set is not a bite); `rows_o` -> `rows_o + 1u64`
#     on the buffered comparison gives rc 7.
# ⚠ THE FIXTURE IS `deem_*`, SO IT JOINS BOTH logos_09 POPULATIONS BY NAME. It
# moved, and every one is re-derived in the gate beside the pin: plan_ground
# census EXPECT_FIXTURES 189->190, EXPECT_OUTQ 607->608, EXPECT_OUTHEAD["query
# output"] 479->480, EXPECT_NOMAT["readonce"] 27->28; pull_shape `dumps` 172->173
# and the batch plane 1019->1030 (+11 = the fixture's own `_run` pull, plus one
# `(self.w).next_batch()` per direct door).
# THE EMITTER, in one sentence: `rexpr_walk::emit_stream_direct` emits, per
# eligible query, a `#[borrow_carrying] pub struct <Q>Dx<walk-ty>` holding the
# source's batch stream as a FIELD plus an owned scratch `Vec<E>` and a `done`
# flag, an inherent `next_batch(&mut self) -> Option<&[E]>` that pulls ONE source
# packet and projects into the scratch, a `BatchStream` forward, and a
# `<q>_stream(...) -> Result<<Q>Dx…, ElError>` facade; the decision site is
# `emit_simple`'s `dx_on`, and every refusal is authored there and printed in the
# landing's ground. 10 doors corpus-wide, all of them the CONTAINER-WALK class.
# ⚠ TWO THINGS THE CORPUS FOUND THAT THE RECONSTRUCTION SPEC DID NOT PREDICT,
# both fixed here rather than deferred:
#   (a) THE STATE TYPE IS PER (QUERY, SOURCE FAMILY). A `deem` over a container
#       CLASS is instantiated once per family (render_deem_plan_chunks, keyed
#       `package::name@family`) and every instance re-enters the emitter with the
#       SAME fn_name. The query FN survives on overloading; a TYPE cannot, so
#       `pass/memoria_ctr_class_deem` and `pass/memoria_ctr_gen_vector_deem` red
#       with `duplicate struct 'HighValueEntriesDx'` / `'TallDx'`. The name now
#       carries the walk type's identifier bytes, which is the family's own
#       emitted name and therefore unique per instance.
#   (b) THE REFUSAL CLAUSES HAD TO BE REORDERED FOR THE GROUND TO BE TRUE. Asked
#       source-first, every `order by` query — which takes the sort ARM and so
#       never claims a walk — was refused as "the source is not a forward batch
#       producer", which is FALSE of a sorted container walk. Shape clauses first,
#       source clauses last. 62 lines changed their reason; none changed its
#       verdict.
# ANSWER ORACLE (the instrument an emitter change owes): answer_diff_instrument
# on the pre-direct tree (D8 only, full rebuild) vs this one — matched population
# 189, MOVED ANSWER ROWS 0, one row ADDED (`deem_direct_stream_pull exit=0`).
# Artifacts change at 10 sites; no answer does.
# 2026-08-18 (third entry), +2/+2/0 (7288/3605/36 -> 7290/3607/36), predicted
# before the reconfigure and met exactly: task #74 / D8 — the MethodCall receiver
# arm in borrow_check.cpp that fires when sema wrapped a FIELD place in an
# AddrOfTemp (`self.w.next_batch()`, callee `&mut self` + borrow-carrying return)
# deposited the loan with take_borrow on the ROOT and DISCARDED bp.path, so every
# sibling-field use that followed (`self.sc.clear()/push()/as_slice()`) red with
# `cannot use 'self' while it is mutably borrowed`. Its two siblings — the
# bare-place receiver arm and the explicit `&mut place` AddrOf arm — already split
# on the path; this one now does too. The filed premise ("the quote_item! splice
# channel loses the place path") is REFUTED: the defect is channel-independent
# and reproduces in plain multi-line source; the module-source half that looked
# green was emitted as ONE physical line, and loan liveness is keyed on source
# LINE, so it was never borrow-checked at all (that permissive hole is SEPARATE
# and still open — a fix there moves in the REFUSING direction over a population
# no gate has ever checked, and must land with a measured red list).
# The unit is a refuse+admit PAIR — an admit alone cannot tell a field split from
# a dropped loan:
#   pass/bc_d8_quote_field_split_admit         — the sibling-field uses ADMIT,
#     pinned on BOTH channels in one compilation (quote_item! splice + ordinary
#     MULTI-LINE source; a single-line half would be a vacuous oracle here)
#   fail/bc_d8_quote_whole_self_conflict_fail  — through the SAME quote channel,
#     a `&mut self` method on the WHOLE struct while the `self.w` loan is live
#     still REFUSES, and now names the field: `cannot borrow 'self': 'self.w' is
#     already mutably borrowed`
# The diagnostic for the mut-binding shape sharpens with the split ('d' -> 'd.w',
# the spelling take_field_borrow already used); RE-SPELLING swept: the one
# in-tree fixture holding `as mutable: not declared as mut`
# (tests/spec/fail/borrow_diag_1__take-mut-requires-mut-binding.expected) pins a
# whole-variable target and does not move.
# 2026-08-18 (second entry, same task), +3/+3/0 (7285/3602/36 -> 7288/3605/36),
# predicted before the reconfigure and met exactly: the #70 verify's MISS-2 —
# the (a) widening had covered only the nested-Call spelling; a borrow composed
# by an AGGREGATE LITERAL in argument position still escaped. forms_borrow_at_call
# gained literal arms (tuple/struct/enum/array member recursion) and
# type_may_carry_borrow gained structural tuple-elem/array-elem recursion.
#   fail/bc_argcomp_aggr_tuple_dangle   — `pick((&tmp, 1))` refuses E0597
#   fail/bc_argcomp_aggr_enum_dangle    — `pick(MyOpt::Some(&tmp))` refuses E0597
#   pass/bc_argcomp_aggr_lit_admit      — all three spellings at fn scope admit
# The STRUCT spelling (`pick(H { r: &tmp })`) is the remaining residual — a
# plain struct's raw-ref field is invisible to type_may_carry_borrow without a
# holds-any-ref fixpoint set (task #71, repro m16_dangle_structlit_real).
# MISS-1 also paid: the tv_build pin's stand-in returned i64 (vacuous — a
# scalar cannot tie under ANY widening); it now returns a #[borrow_carrying]
# enum, the faithful WAny shape.
# 2026-08-18, +5/+5/0 (7280/3597/36 -> 7285/3602/36), predicted before the
# reconfigure and met exactly: task #70, the borrow/move formed by COMPOSITION
# in ARGUMENT position — the over-refusal direction fully, the permissive
# direction for the nested-Call spelling (see the entry above for the
# aggregate-literal spellings). Five fixtures, none of
# them under the wql_*/deem_* globs, so logos_09_plan_ground_census and
# logos_09_pull_shape keep their populations.
#   (b) OVER-REFUSAL — take_ref_borrows dropped `record_only` on its aggregate
#   recursion, so apply_call_outparam_rules' re-walk visited the composed
#   argument a SECOND time and stdlib `Option<T>::replace` ("return
#   replace_ref(self, Option::Some(value))") reported a double move of a value
#   moved exactly once. Control-reverted: stash -> rc 1 on all three probes,
#   unstash -> rc 0.
#     tests/logos/pass/bc_argcomp_replace_admit.logos       (instantiates AND
#       CALLS .replace on a #[borrow_carrying] T with an owned Vec field; the
#       runtime answer is asserted, so a wrongly-admitted move shows as a wrong
#       exit code)
#     tests/logos/fail/bc_argcomp_use_after_move_fail.logos (abuse direction:
#       `value` used AFTER the composition moved it must still refuse)
#   (a) PERMISSIVE — a nested borrow-forming call in argument position
#   (`pick1(&arr[0..2])`, the arg being the fat-typed slice_get_range Call
#   node) deposited no sources, so the dangle was admitted at rc 0 while the
#   one-level twin bc_d1res_r2_sliceform_dangle refused.
#     tests/logos/fail/bc_argcomp_nested_call_dangle.logos
#     tests/logos/pass/bc_argcomp_nested_call_admit.logos
#     tests/logos/fail/bc_argcomp_tvbuild_byvalue_fat_sig_fail.logos (was the _admit pin; refused since 2026-10-01, the signature verdict rustc gives)  (the
#       by-value fat COPY exemption the per-arg filters exist for — before this
#       task NOTHING under tests/ pinned it; grep found tv_build in exactly one
#       stdlib file and zero tests, and no bc_* fixture mentioned as_str)
# 2026-08-18, +2/+2/0 (7278/3595/36 -> 7280/3597/36), predicted before the
# reconfigure: the #62 (D7) fix — the metaprog dispatch loop no longer advances
# next_delta_start across an uncached deferral-retry round (whose collected
# logos.gen registrations were discarded with no snapshot), and resolve_type's
# metaprog TYPE_REF swallow records an `emitted-type` pending in item-signature
# position instead of freezing Kind::Error into a struct field ({8,8} layout
# guess, `[declined] <kind 46>`, LOGOS_VERIFY_LAYOUT abort sema 8 vs
# llvm::DataLayout 72). The pair:
#   tests/logos/pass/deem_emitted_struct_field_layout.logos   (a LATE emitted
#     chunk holds the emitted family LeafWalk struct as a FIELD; every pass
#     test compiles under LOGOS_VERIFY_LAYOUT=1, so this was rc 134 pre-fix —
#     control-reverted: stash -> 134 with sema 8 vs 72 on test.LwFieldProbe,
#     unstash -> green, exit 0)
#   tests/logos/fail/emitted_struct_field_unknown_fail.logos  (same position,
#     a NEVER-emitted type: refuses by name, `unknown type
#     'HsNeverEmittedD7Probe'` — the admit's separation from a blanket admit)
# 2026-08-18, +4/+4/0 (7274/3591/36 -> 7278/3595/36), predicted before the
# reglob: the D1-residuals slice §B6 pair (task #51, R1/R2 — the store side
# records sources for slice-forming call args via forms_borrow_at_call, plus
# the SliceLit/SliceIndex read arms in collect_ref_sources_paths):
#   tests/logos/fail/bc_d1res_r1_sliceindex_dangle.logos  (o = sl[0] escaping
#     the slice's array's scope refuses E0597 like the array twin)
#   tests/logos/pass/bc_d1res_r1_sliceindex_admit.logos   (fn-scope twin, exit 7)
#   tests/logos/fail/bc_d1res_r2_sliceform_dangle.logos   (o = &arr[0..2] in an
#     inner scope refuses E0597 — the slice-forming spelling itself)
#   tests/logos/pass/bc_d1res_r2_sliceform_admit.logos    (fn-scope twin, exit 1)
# 2026-08-18, +3/+3/0 (7271/3588/36 -> 7274/3591/36), predicted before the
# reconfigure: the D3 miscompile fix (task #50, thin-ref-to-struct pattern
# bindings + tuple/array-index fat receivers) lands with
#   tests/logos/pass/bc_d3_struct_pat_fat_mut_recv.logos   (the z3 repro, exit 1)
#   tests/logos/pass/bc_d3_thin_ref_binding_class.logos    (10-leg class matrix)
#   tests/logos/pass/zone_mut_tupleidx_fat_recv.logos      (t.0.v through a
#     tuple-held fat &mut — the receiver-path defect the aggregate admit
#     fixture used to carry as a commented NON-assertion; that comment is now a
#     real `if t.0.v != 42i64 { return 9; }` in
#     tests/logos/pass/zone_mut_thin_source_admits_aggregate.logos)

# 2026-08-23 (#118 — CONDITIONAL MOVE GETS DROP FLAGS. The two shapes #112's
# ledger left open with repros ("both need drop flags … that is a mechanism, not
# a patch, and it is not this round's") are closed here, together with three
# more roots the sweep that priced them turned up.
#
# THE DEFECT, MEASURED. `moved_vars_` (sema_impl.hpp) is per-function,
# per-NAME, flow-sensitive and PATH-INSENSITIVE: every branch construct merges
# its arms by UNION (sema_stmt.cpp lower_if / lower_match / lower_match_expr),
# and `emit_frame_drops` (sema.cpp) consults that union to decide whether to
# emit a destructor at all — a name in it produces NO `SDrop` node. So
# `if c { k = a; } else { k = b; }` put BOTH `a` and `b` in the union and
# emitted neither drop: whichever branch did not run lost its value. rc 0, no
# diagnostic, exactly one heap-owning value leaked per execution. Symmetrically
# `let k: Pay = if c { a } else { b };` marked NOTHING moved — `lower_if_expr`
# (sema_expr.cpp) had no `mark_moved` at all, while its match twin did — so
# both arms kept their destructors AND `k`, a bitwise copy of whichever arm slot
# the pointer-select yielded, got its own: three calls for two values,
# `free(): double free detected in tcache 2`, rc 134.
#
# THE LATTICE, SWEPT. {if/else, if-no-else, match 2+ arms, loop with a
# conditional move, early return, break/continue after a move, nested
# conditionals, move-in-one-arm-reinit-in-the-other} x {assign to a local, `let`
# from the expression, a field, an element} x {taken, not taken}, with a
# counting oracle (destructor calls vs values created) over a heap-owning
# `struct Pay { n: i64, v: Vec<i64> }`. 18 cells + 6 controls, all under
# /home/logos/sandbox/df118 and re-derived here before any edit. FIVE distinct
# roots, not one:
#   R1 the union merge (cells A C D E J K L Q S) — silent leak, rc 0.
#   R2 `lower_if_expr` marks nothing (cells B N O R) — rc 134, EXCEPT cell O
#      (if-expr into a FIELD) which double-frees and EXITS 0. Not a
#      path-sensitivity defect at all: `let k = if true { a } else { mk(9) }`
#      aborted with a CONSTANT condition and a single named source.
#   R3 `branch_diverges` lumps `break`/`continue` with `return` (cell H) — the
#      branch's moves were discarded, but control DOES reach the enclosing
#      frame's drops via the loop edge, so the moved-out heap was re-freed.
#   R4 `gen_index_write` (mlir_gen_stmt.cpp) has no drop-before-replace at all:
#      `arr[0] = mk(1)` leaks with NO branch and NO move. INDEPENDENT of #118,
#      NOT FIXED HERE, and the reason cell M still shows one leaked value.
#   R5 = #113, and it is a DIFFERENT ROOT — see below.
#
# THE MECHANISM. Runtime drop flags, Rust's drop elaboration, built entirely out
# of statements the L-IR already has — no `lir_schema::stmt::Code` change, no
# new node kind. For a local moved on SOME reaching path and not others:
#   * `let mut __df_N: bool = true;` spliced into the block of the frame that
#     DECLARES the local (`pending_frame_lets_`, flushed by `lower_block` just
#     before it appends the statement that armed it; params retarget to the
#     function body block, arm scopes to their enclosing block);
#   * `__df_N = false;` spliced into every reaching path that moved it — before
#     a trailing terminator, so the loop-exit path gets it (that is R3);
#   * `if __df_N { <drop> }` at the scope exit, in place of today's silent skip.
# `elaborate_cond_moves` (sema.cpp) is the ONE implementation, called from all
# four branch constructs. Expression-form arms have no statement list, so their
# clear is appended by rebuilding the arm value as `{ let t = <val>; __df =
# false; t }` — the same shape `lower_match_expr` already uses for arm drops.
# Idempotence is per (frame, name) plus a `flag_clear_log_` window per branch,
# so a nested merge arms ONE flag and the enclosing merge adds nothing.
#
# ⚠ AND IT SUPERSEDES A NAMED WORKAROUND. `sema_decl.cpp`'s fn-epilogue passed
# `body_ever_moved_` as `extra_skip` — "a param that was EVER moved (on any
# branch) … Conservative skip (sound, may leak on the non-move path). Proper fix
# = B8-style drop-flag elaboration extended to params." That leak is this task's
# leak; the flag arm in `emit_frame_drops` deliberately does not consult
# `extra_skip`, and the comment saying why is at the site. `HashMap::
# get_or_insert` is the stdlib shape it fixes.
#
# WHAT IS NOT REPRESENTABLE, STATED PLAINLY: nothing was refused. An earlier
# reading held that a source-side flag needs a new LIR statement so mlir-gen can
# see the move site (there is no Move/Kill code among the 23). It does not — the
# flag is an ordinary `bool` local and the clear an ordinary `SAssign`, both
# emitted by sema. The B8 destination-side flag (`uninit_drop_flag_`,
# mlir_gen_stmt.cpp) is untouched and composes with this one: cell Q drops the
# destination once by the B8 flag and the unused source once by the new one.
#
# THE COST, MEASURED, INTERLEAVED IN ONE PROCESS. Old and new `logosc` binaries
# built from the same tree, run A/B/A/B per fixture against the SAME stdlib
# archives so the compiler is the only variable; 158 fixtures (150 sampled from
# tests/logos/pass + the 12 new, 4 non-compiling under both), 3 reps.
#   compile time  old 183009 / 182645 / 183581 ms   new 182402 / 182913 / 183451
#                 mean delta -156 ms on 183 s = -0.09%: NOISE, not a saving.
#   object bytes  old 5441120  new 5443848  = +2728 (+0.050%), IDENTICAL across
#                 all three reps.
#   ⚠ AND WHERE THOSE BYTES ARE: the 150 PRE-EXISTING corpus fixtures are
#     BYTE-IDENTICAL, every one. All +2728 sit in the six new #118 fixtures
#     (+848 if_expr, +560 if_assign, +544 match, +432 dest_field_and_uninit,
#     +288 reinit_and_param, +40 loop_exit) and +16 in one control. The cost is
#     confined to programs that CONTAIN a conditional move of a droppable value,
#     and the corpus contained none — which is the premise this task opened with.
#   stdlib      `liblogos-lang.a` rebuilt by both binaries, interleaved, same
#               -L: old 11517164 -> new 11520644 = +3480 B (+0.030%); 21008 vs
#               20860 ms (rep 1), 20991 vs 21259 (rep 2) — noise.
#               ⚠ NOT MEASURED: the `lcm`/`mem`/`std` layers. Built out of tree
#               they fail under BOTH binaries identically ("metaprog hook lookup
#               … Symbols not found"), which is a module-ordering artefact of the
#               invocation, not a signal; rather than report a number I could not
#               produce the same way for both sides, the gap is named here.
# A per-scope bitmap and a static "prove the flag unnecessary" analysis were both
# rejected on the sweep's own evidence: cells A/D/J/L have BOTH paths moving
# DIFFERENT sources, which is precisely the case no static answer resolves.
#
# THE RED LIST, MEASURED BY RUNNING, not predicted: ZERO. Measured on the fixed
# compiler with the whole stdlib rebuilt by it, BEFORE the fixtures were added
# (so the numbers are about the change, not about the change plus its tests):
# L1 740/740, L2 2406/2406, `ctest -L fail` 1456/1456, `ctest -L pass -LE
# imported` 2493/2493. Not one program that compiled before stopped compiling,
# and not one green fixture changed its answer. AFTER the twelve fixtures and
# the two pin edits: L1 740/740, L2 2415/2415, `ctest -L fail` 1456/1456,
# `ctest -L pass -LE imported` 2505/2505, all 21 logos_00 lints green, and the
# three census gates green (logos_00_census_pin, logos_09_plan_ground_census,
# logos_09_direct_door_census).
#
# ── ABI ─────────────────────────────────────────────────────────────────────
# scripts/abi-check.sh: ADDED 0, VERDICT ABI-PRESERVING; sym 12601, type 370,
# vtable 123, schema 2 — all four unchanged against origin/main, and the differ's
# own canaries caught. The drop flag is a FUNCTION-LOCAL `bool`: it changes no
# signature, no field list and no layout, so no version bump is due and none was
# made. abi_closure_gate OK (479 records, 165 edges, 2 exemptions, 3 canaries).
#
# THE FIXTURES — six PAIRS, each cell asserting an EXACT destructor multiset on
# BOTH paths, each with a `_ctl` twin whose move is unconditional (or absent) so
# the other direction is pinned too:
#   tests/logos/pass/cond_move_if_assign.logos            (cells A, C, J)
#   tests/logos/pass/cond_move_if_assign_ctl.logos
#   tests/logos/pass/cond_move_if_expr.logos              (cells B, R, N, O)
#   tests/logos/pass/cond_move_if_expr_ctl.logos
#   tests/logos/pass/cond_move_match.logos                (cells D, E)
#   tests/logos/pass/cond_move_match_ctl.logos
#   tests/logos/pass/cond_move_loop_exit.logos            (cells H, G)
#   tests/logos/pass/cond_move_loop_exit_ctl.logos
#   tests/logos/pass/cond_move_dest_field_and_uninit.logos  (cells L, Q)
#   tests/logos/pass/cond_move_dest_field_and_uninit_ctl.logos
#   tests/logos/pass/cond_move_reinit_and_param.logos     (cells K, S, param)
#   tests/logos/pass/cond_move_reinit_and_param_ctl.logos
# BITE-PROVED BY CONTROL REVERT, not by argument: `git checkout -- src/compiler`,
# FULL REBUILD (ctest links prebuilt archives — a revert that is not built proves
# nothing), `ctest -R cond_move` -> 7 of 12 RED. The six defect fixtures all red;
# five of the six controls stay GREEN, which is their job (they assert the
# behaviour that must NOT change). The sixth, `cond_move_if_expr_ctl`, reds on
# its `ctlConst` leg — `let k = if true { a } else { mk(9) }`, rc 134 pre-fix —
# and that is the leg that proves R2 was never about path-sensitivity. The patch
# was then re-applied, rebuilt, and `ctest -R cond_move` returned 12/12 GREEN
# before anything else was measured.
#
# #113 IS NOT THIS ROOT, and the program that decides it is a PAIR:
#   * `let a: Pay = mk(1); let a: Pay = mk(2);` — ZERO branches, ZERO moves,
#     still leaks the first (with a type change, drops NOTHING). `moved_vars_`
#     is empty throughout; there is no merge and no `lower_if_expr` involved, so
#     #118 cannot explain it. Its root is that the scope frame is keyed by NAME:
#     sema_impl.hpp's declare pushes `var_order` only when the name is NEW and
#     OVERWRITES `vars[name]`, so `emit_frame_drops` emits one drop per NAME
#     describing the LATEST binding and the first is unreachable from the drop
#     set — even though a fresh dense SLOT was allocated for it.
#   * `let a = mk(1); if c { consume(a); }` with c=false — ZERO shadowing, one
#     name, one slot, and it leaked before this change.
# Neither is explicable by the other's root and the fix sites are disjoint. #113
# STAYS OPEN; it is measured green-adjacent here only in the sense that its
# controls (inner-scope shadow, plain re-assignment) are correct and stay so.
#
# LEFT OPEN, WITH THE MEASUREMENT: R4 above. `gen_index_write` emits no
# drop-before-replace, so `arr[0] = v` destroys nothing it overwrites —
# `let mut arr: [Pay; 2] = …; arr[0] = mk(1);` leaks the original with no branch
# and no move at all, and `sema` has no `lower_index_write` drop_old hint (only
# the field path, sema_stmt.cpp, has one). Independent of everything here.
#
# +12 registered: 7527 -> 7539 / 3844 -> 3856 / tier_commit 46 -> 46.
# PREDICTED BEFORE RECONFIGURE as 12 pass + 0 fail + 0 gates = 7539, verified by
# `ctest -N`. Pins re-derived BY DIRECT FILE LISTING, not by arithmetic:
# tests/logos/pass/*.logos 2319 -> 2331, tests/logos/pass/*.expected 2314 ->
# 2326, tests/logos/fail/*.expected 790 -> 790, tests/logos/*.sh 65 -> 65.

# §3 table arithmetic. UNCHANGED BY THE CUT, and deliberately so: the class
# column records how each row was PRICED before the deletion, so the loss ledger
# keeps its shape. What changed is which rows are LIVE — see GONE-FIXTURE below.
CENSUS-ROWS          86
CLASS-A              39
CLASS-B              26
CLASS-C              19
CLASS-D              1
CLASS-G              1

# The rows P5 killed, one line each, with a cause of death. FACT 3 skips them and
# FACT 8 then requires the `.logos` AND its `.expected` to be absent and the line
# to say why. This is the loss ledger, machine-checked rather than narrated: a
# restored fixture reds here the same day, and so does a `.logos` deleted while
# its `.expected` is left behind to register a test with no program.
GONE-FIXTURE  tests/logos/pass/deem_dred_phases23_spec.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_adv_errvalues.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_compile_robust_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_diff_fuzz.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_diff_str_adv.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_el_arith_err_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_gpath_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_budget_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_ctl_journal_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_factstore_e2e_join.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_factstore_e2e_rec.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_guard.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_join_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_join_fuzz.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_journal_replay.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_nasty_join.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_nasty_sssp.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_nasty_tc.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_prov_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_s4_select_one.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_sssp_fuzz.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_sssp_guard.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_tc_fuzz.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_tc_guard.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_tc_retract.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_trace_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_interp_smoke.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_metamorphic_adv.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_observer_l1.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_parser_robust_advX.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_proto_observer_l0.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_rec_agg_batch_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_run_errors_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_incr_rec_agg_retract_lattice.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_incr_rec_dred_error_window.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_factstore_unit.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_factstore_epochs.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_incr_factstore_float_identity_unit.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_dyn_bool_arith_pinned.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_lenient_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_lenient_null_fuzz_adv.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/query_u64_ordw_origin.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/vfy_nan_key_probe.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_domain_carrier_positions.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_domain_incr_disagreement.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_domain_runtime_extremes.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_domain_runtime_order_a.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_domain_runtime_order_b.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_domain_runtime_order_c.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_domain_u64_order_seams.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_u64_sum_accumulator.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_u64_sum_scalar_arith.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/wql_engine_source_e2e.logos  died with its subject at P5 (see its §3 row)
GONE-FIXTURE  tests/logos/pass/deem_dred_od_rw_split.logos  died with its subject at ADR 0033 I5: the DRed phase fns (emit_scc_od_fns) went with the compiled tier; I6 closed (User): DRed is not built as a circuit translation
GONE-FIXTURE  tests/logos/pass/wql_incr_rel_dred_mutrec_full.logos  died with its subject at ADR 0033 I5: the DRed phase fns and the cross-epoch `_i` driver went with the compiled tier (I6 closed: no DRed circuit translation)
RENAMED-FIXTURE  tests/imported/admit/borrowck/borrow-immutable-upvar-mutation-impl-trait.logos  tests/imported/fail/borrowck/borrow-immutable-upvar-mutation-impl-trait.logos  2026-09-12b: the bc_admits row it carried was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the Fn-family kind verdict at the `-> impl Fn` return position
RENAMED-FIXTURE  tests/imported/admit/nll/issue-27868.logos  tests/imported/fail/nll/issue-27868.logos  2026-09-12f: the bc_admits row it carried was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning upstream's own E0506 sentence
RENAMED-FIXTURE  tests/imported/admit/borrowck/borrowck-lend-flow-loop.logos  tests/imported/fail/borrowck/borrowck-lend-flow-loop.logos  2026-09-12i: the bc_admits row it carried (bck.NEW-2) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the E0502 verdict upstream's own .stderr gives it
RENAMED-FIXTURE  tests/imported/admit/nll/method-ufcs-inherent-3.logos  tests/imported/fail/nll/method-ufcs-inherent-3.logos  2026-09-12r: the bc_admits row it carried (nllmoves.NEW-1) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the E0597 verdict at the let
RENAMED-FIXTURE  tests/imported/admit/nll/method-ufcs-inherent-4.logos  tests/imported/fail/nll/method-ufcs-inherent-4.logos  2026-09-12r: the bc_admits row it carried (nllmoves.NEW-S7-1) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the E0597 verdict at the let
RENAMED-FIXTURE  tests/imported/admit/regions/regions-free-region-ordering-caller1.logos  tests/imported/fail/regions/regions-free-region-ordering-caller1.logos  2026-09-12r: the bc_admits row it carried (lifereg.D) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the E0716 verdict upstream's own .stderr gives first
RENAMED-FIXTURE  tests/imported/admit/nll/issue-55394--b.logos  tests/imported/fail/nll/issue-55394--b.logos  2026-09-13b: the bc_admits row it carried (nllmoves.NEW-3) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the return-type region verdict against the impl's anonymous lifetime
RENAMED-FIXTURE  tests/imported/admit/nll/issue-98170.logos  tests/imported/fail/nll/issue-98170.logos  2026-09-13b: the bc_admits row it carried (nllmoves.R13) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the `Self` literal region verdict at the literal, as upstream's first error
RENAMED-FIXTURE  tests/imported/admit/nll/issue-69114-static-mut-ty.logos  tests/imported/fail/nll/issue-69114-static-mut-ty.logos  2026-09-13d: the bc_admits row it carried (nllmoves.R1) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the write to a `static mut` against its 'static elided region
RENAMED-FIXTURE  tests/imported/admit/regions/regions-static-bound.logos  tests/imported/fail/regions/regions-static-bound.logos  2026-09-13d: the bc_admits row it carried (lifereg.L2) was CLOSED, so the program leaves the admit shelf and becomes an ordinary fail fixture pinning the callee's `'a: 'static` asked at the call
RENAMED-FIXTURE  tests/logos/pass/wql_agg_avg_bool_three_engines.logos  tests/logos/pass/wql_agg_avg_bool_value_rule.logos  P5: the old name stated a COUNT of engines the cut falsified
RENAMED-FIXTURE  tests/logos/pass/query_incr_f64_agg_three_engines.logos  tests/logos/pass/query_f64_agg_hand_derived.logos  P5: the old name stated a COUNT of engines the cut falsified
RENAMED-FIXTURE  tests/logos/pass/query_order_by_float_static_vs_dynamic.logos  tests/logos/pass/query_order_by_float_data_key.logos  P5: the old name stated a COUNT of engines the cut falsified
RENAMED-FIXTURE  tests/logos/pass/wql_incr_static_three_ways.logos  tests/logos/pass/wql_incr_static_two_ways.logos  P5: the old name stated a COUNT of engines the cut falsified
RENAMED-FIXTURE  tests/logos/pass/wql_incr_retract_three_ways.logos  tests/logos/pass/wql_incr_retract_two_ways.logos  P5: the old name stated a COUNT of engines the cut falsified
RENAMED-FIXTURE  tests/logos/pass/wql_tier_capability_disagreement.logos  tests/logos/pass/wql_u64_capability_matrix.logos  P5: the old name stated a COUNT of engines the cut falsified
RENAMED-FIXTURE  tests/logos/pass/wql_value_domain_tiers_measured.logos  tests/logos/pass/wql_value_domain_measured.logos  P5: the old name stated a COUNT of engines the cut falsified
RENAMED-FIXTURE  tests/imported/admit/nll/issue-54124.logos  tests/imported/fail/nll/issue-54124.logos  2026-09-14k: the bc_admits row it carried (nllmoves.NEW-L1) was CLOSED, so the program leaves the admit shelf and is held as an imported fail fixture with its diagnostic pinned
RENAMED-FIXTURE  tests/imported/admit/regions/issue-101280.logos  tests/imported/fail/regions/issue-101280.logos  2026-09-14k: the bc_admits row it carried (lifereg.NEW-N4) was CLOSED, so the program leaves the admit shelf and is held as an imported fail fixture with its diagnostic pinned
RENAMED-FIXTURE  tests/imported/admit/borrowck/buffer-reuse-pattern-issue-147694.logos  tests/imported/fail/borrowck/buffer-reuse-pattern-issue-147694.logos  2026-09-14m: the bc_admits row it carried (bck.NEW-L) was CLOSED, so the program leaves the admit shelf and is held as an imported fail fixture with its diagnostic pinned
RENAMED-FIXTURE  tests/imported/pass/nll/tpb-fn-call-no-conflict.logos  tests/imported/fail/nll/tpb-fn-call-no-conflict.logos  2026-09-19 ADR 0028: an explicit `&mut` argument is not two-phase in Rust (E0503); the program is held as an imported fail
RENAMED-FIXTURE  tests/imported/pass/nll/tpb-mut-with-copy-read.logos  tests/imported/fail/nll/tpb-mut-with-copy-read.logos  2026-09-19 ADR 0028: an explicit `&mut` argument is not two-phase in Rust (E0503); the program is held as an imported fail
RENAMED-FIXTURE  tests/imported/pass/nll/tpb-mut-with-shared-ref-arg.logos  tests/imported/fail/nll/tpb-mut-with-shared-ref-arg.logos  2026-09-19 ADR 0028: an explicit `&mut` argument is not two-phase in Rust (E0502); the program is held as an imported fail
RENAMED-FIXTURE  tests/imported/pass/nll/tpb-nested-call.logos  tests/imported/fail/nll/tpb-nested-call.logos  2026-09-19 ADR 0028: an explicit `&mut` argument is not two-phase in Rust (E0503); the program is held as an imported fail
RENAMED-FIXTURE  tests/imported/pass/nll/tpb-three-args.logos  tests/imported/fail/nll/tpb-three-args.logos  2026-09-19 ADR 0028: an explicit `&mut` argument is not two-phase in Rust (E0503); the program is held as an imported fail
RENAMED-FIXTURE  tests/imported/pass/nll/tpb-with-field-args.logos  tests/imported/fail/nll/tpb-with-field-args.logos  2026-09-19 ADR 0028: an explicit `&mut` argument is not two-phase in Rust (E0503); the program is held as an imported fail
RENAMED-FIXTURE  tests/imported/admit/borrowck/two-phase-nonrecv-autoref--c-mut-and-shared-args.logos  tests/imported/fail/borrowck/two-phase-nonrecv-autoref--c-mut-and-shared-args.logos  2026-09-19 ADR 0028: the bc_admits row it carried (bck.D, #38) was CLOSED, so the program leaves the admit shelf and is held as an imported fail
RENAMED-FIXTURE  tests/imported/admit/borrowck/two-phase-nonrecv-autoref--d-index-two-phase.logos  tests/imported/fail/borrowck/two-phase-nonrecv-autoref--d-index-two-phase.logos  2026-09-19 ADR 0028: the bc_admits row it carried (bck.D, #39) was CLOSED, so the program leaves the admit shelf and is held as an imported fail
RENAMED-FIXTURE  tests/imported/fail/nll/where-clauses-in-structs.logos  tests/imported/pass/nll/where-clauses-in-structs.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — a struct literal's regions are fresh and shrink until the declared `'a: 'b` holds); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/fail/regions/region-struct-where-violation.logos  tests/imported/pass/regions/region-struct-where-violation.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — the struct's `where` bound is implied by the signature's type, a literal's regions are fresh); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/fail/regions/regions-struct-where-bound.logos  tests/imported/pass/regions/regions-struct-where-bound.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — the struct's `where` bound is implied by the signature's type, a literal's regions are fresh); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/fail/regions/where-bound-inverted-pair.logos  tests/imported/pass/regions/where-bound-inverted-pair.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — the struct's `where` bound is implied by the signature's type, a literal's regions are fresh); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/fail/regions/where-bound-missing-where.logos  tests/imported/pass/regions/where-bound-missing-where.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — the struct's `where` bound is implied by the signature's type, a literal's regions are fresh); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/fail/regions/where-bound-reverse-direction.logos  tests/imported/pass/regions/where-bound-reverse-direction.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — the struct's `where` bound is implied by the signature's type, a literal's regions are fresh); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/fail/regions/where-bound-static-fail.logos  tests/imported/pass/regions/where-bound-static-fail.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — the struct's `where` bound is implied by the signature's type, a literal's regions are fresh); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/fail/regions/where-bound-three-params.logos  tests/imported/pass/regions/where-bound-three-params.logos  2026-09-25: the PORT is legal (rustc 1.98.1 compiles it — the struct's `where` bound is implied by the signature's type, a literal's regions are fresh); it pinned sema's rigid literal instantiation, retired with squeue where_struct_literal_instantiation_rigid_refused
RENAMED-FIXTURE  tests/imported/admit/lifetimes/issue-64173-unused-lifetimes.logos  tests/imported/fail/lifetimes/issue-64173-unused-lifetimes.logos: E0392 landed (squeue unused_generic_param_admitted), so the program is refused as upstream refuses it ("parameter `'s` is never used"); it leaves the admit shelf for fail.
RENAMED-FIXTURE  tests/logos/fail/unit_param_type.logos  tests/logos/pass/unit_param_type.logos: the refusal "unit-typed parameters carry no information" was a crash guard (B-ty-01), not a divergence; rustc 1.98.1 accepts `fn helper(x: ()) -> i32`, so the program now compiles and runs
RENAMED-FIXTURE  tests/logos/pass/placedrop_rawptr_deref_field_no_drop_old.logos  tests/logos/pass/placedrop_rawptr_deref_field_drops_old.logos: raw-store flip — `*p = v` / `(*p).f = v` through `*mut T` drops the old value, as in Rust (rustc 1.98.1 prints 1001); the non-dropping store is `ptr::write`.
RENAMED-FIXTURE  tests/logos/fail/source_op_pair_not_eq.logos  tests/logos/fail/source_op_pair_gt.logos  ADR 0048 R20 (OQ58): a column pair answers `ge` / `le` besides `eq`, so the fixture's `ge` is admitted; it now pins the refusal of a strict `gt`

# The population rule, executable, in the form FACT 6 now uses. ⚠ THIS LIST WAS
# CORRECTED BEFORE THE FACT WAS RE-AIMED, because its own comment used to assert
# "every name here is sole-defined in a §2 file" and that was FALSE for nine of
# the 28: `Tpl`, `Chk`, `chk_new`, `sx_of`, `rbinds_new`, `eval_sexpr` and
# `RBinds` live in the SURVIVING stdlib/mem/wql/deem/tpl.logos, and `h_step`,
# `ts_scan` in the SURVIVING stdlib/mem/wql/deem/graphsrc.logos. The list still
# produced the right answer, by luck — the extra names co-occurred with real ones
# — which is the failure mode FACT 6 exists to prevent, applied to FACT 6 itself.
# The nine are dropped and `es_scan` (sole-defined in exec.logos, moved back there
# at 4569535c precisely so it would die with the engine) is added.
CUT-SYMBOL  qplan_new
CUT-SYMBOL  check_rexpr
CUT-SYMBOL  QPlan
CUT-SYMBOL  relctx_new
CUT-SYMBOL  exec_root
CUT-SYMBOL  rt_key_hash
CUT-SYMBOL  RelCtx
CUT-SYMBOL  OutTab
CUT-SYMBOL  es_scan
CUT-SYMBOL  Query
CUT-SYMBOL  QRows
CUT-SYMBOL  FactStore
CUT-SYMBOL  FactHistory
CUT-SYMBOL  IncrRec
CUT-SYMBOL  IncrJoin
CUT-SYMBOL  EngineState
CUT-SYMBOL  deem_state_trace
CUT-SYMBOL  deem_state_epochs
CUT-SYMBOL  deem_state_tail
CUT-SYMBOL  deem_state_controls

# Files the population rule finds whose every match is a COMMENT or a ledger row.
# Measured: with `sed 's://.*::'` applied, none of these matches a CUT-SYMBOL.
# ADR 0033 I3: deem_incr_join_e2e dropped — its port to the circuit
# `step` rewrote the header that mentioned a cut symbol; ten files remain.
# ⚠ RE-MEASURED AFTER THE CUT AND UNCHANGED — same eleven files. That is not a
# coincidence worth glossing: the twenty surviving fixtures that mention a cut
# symbol do so in their own P5 notes and are LIVE ROWS, so they are accounted for
# by the row column and not by an exemption.
NOT-AFFECTED  tests/logos/census_pin_gate.sh                            comment-only
NOT-AFFECTED  tests/logos/pass/wql_domain_static_ordw_origin.logos     comment-only
NOT-AFFECTED  tests/logos/pass/wql_incr_eligibility_matrix.logos       comment-only
NOT-AFFECTED  tests/logos/fail/wql_domain_layer_map_param_u8_fail.logos comment-only
NOT-AFFECTED  tests/logos/pass/wql_alias_element_e2e.logos              comment-only
NOT-AFFECTED  tests/logos/pass/wql_source_trait_e2e.logos               comment-only
NOT-AFFECTED  tests/logos/shared_ref_ub.ledger                          ledger-row
NOT-AFFECTED  tests/logos/wql_shadowed_column_gate.sh                   comment-only
```

## 8g. THE ADMITS LEDGER IS A 451-COMPILE SERIAL FOLD IN ONE ctest SLOT — 2026-08-25

RECORDED AS A DEBT AT BIRTH, because it will only get worse.

`logos_00_bc_admits_ledger` is ONE registered ctest test whose gate compiles
every row of `tests/logos/bc_admits.ledger` — 451 programs today — one after
another inside a single slot. It correctly does NOT fan out (task #85: ctest is
the only scheduler), so the cost is ~0.9 s/row, ~7 min of wall time with one
core busy and thirty-one idle.

⚠ THE FORM WAS RIGHT AND THE SCALE WAS NOT, AND THAT IS THE LESSON. The landing
brief said "reuse `mlir_gen_bug_ledger_gate.sh`'s idiom, do not write a second
gate", and the semantics ARE right: a row reds when its program stops being
defective, so a class fix is proven by the ledger going red because it
improved. But that idiom was built for a ledger of TENS of rows. The form was
carried over verbatim without recomputing what it costs at 451, by the same
person who had just grown the suite from 7139 to 8014 tests that morning.

THE CONVERSION, which is #85's own pattern and #101's unfinished half:
each admit program becomes its OWN registered ctest test, so ctest parallelises
them (~20 s across 32 cores instead of ~7 min in one slot), and the gate
becomes a cheap serial fold over their recorded verdicts.
⚠ It is not mechanical: unlike the corpus fixtures the census gates fold over,
these 451 programs are compiled by NOTHING ELSE, so there are no facts to fold.
They need a per-row verdict emitter, in the shape of `facts_emit.sh`.

⚠ PRIORITY IS DRIVEN BY GROWTH, NOT BY THE CURRENT 7 MINUTES: the ledger holds
only the borrowck/nll/lifetimes blocks. Every further import block adds rows,
and the fold is linear in them.

## 8h. CLASS C IS BLOCKED BY THREE PRE-EXISTING DEFECTS, NOT BY A MISSING MODEL — 2026-08-25

The round (`w8vzif6gg`) was reverted on its own adversarial verify, and what it
established is worth more than what it landed.

⚠ THE BRIEF'S PREMISE WAS WRONG AND THE AGENT REFUTED IT. I wrote that the
two-axis capture model (MODE × PLACE) had to be built. IT IS ALREADY BUILT — in
`take_ref_borrows`, `case Code::ClosureBox`, which already reads `cb.is_move()`,
`cb.capture_path(i)` and `cb.capture_is_mut(i)` and already calls
`take_field_borrow`. The LIR closure schema already carries CAPTURE_PATHS,
MUT_CAPTURES, IS_MOVE and CAPTURE_FIELD_TYPES. Nothing needed adding. The
reverted first attempt had been looking at `note_closure_caps`, which is not
where the loan lives, and I carried that location into the brief.

Measured one-property matrix proving the place axis is live and disjoint-safe:
field capture + same-field write -> refused; field capture + SIBLING write ->
admitted; field capture + read -> admitted.

THE HOLE IS ONE BRANCH: a SHARED whole-root capture calls `check_live(root)`
where the mut arm calls `take_borrow`. The comment justifying it — "Logos
captures a whole variable (not a precise field path), so a whole-var shared
borrow would wrongly block RFC-2229 disjoint sibling mutation" — is STALE and
was refuted by probe: a disjoint sibling capture has a non-empty relative path
and never reaches that branch.

⚠ BUT CLOSING IT MAKES THREE PRE-EXISTING DEFECTS REACHABLE, and six programs
rustc accepts stopped compiling. Verified by me:

    while i < 3 { let c = || -> i64 { return n; }; acc = acc + c(); n = n + 1; i = i + 1; }
        -> "cannot assign to 'n' because it is borrowed"
    the SAME body without the loop -> compiles

  D1  A LOOP-CARRIED HOLDER IS NEVER RELEASED across the back edge. Pre-existing
      in the mut arm (`o25m` refuses at HEAD); the shared arm merely makes it
      reachable for the FAR COMMONER shape — any read-only closure in a loop body
      over a variable written later in the same body.
  D2  `take_field_borrow(root, NO_SLOT, rel, is_mut, line)` is called WITHOUT a
      holder, so a field loan is never NLL-released. Pre-existing for struct
      fields; the change routes tuple captures into the same unNLL'd path.
      ⚠ The round's own admit twin could not see it: it writes the sibling
      BEFORE the closure's last use, so it never exercises write-after-death.
  D3  `closure_kind_` is keyed by SIGNATURE, not identity (task #90), so marking
      one closure FnMut poisons an unrelated sibling closure of the same
      signature — in a different function, even.

SO CLASS C IS NOT A MODELLING PROBLEM. It is blocked on D1, D2 and #90, each of
which is worth closing on its own merits and none of which is about closures.

TWO SMALLER DISCLOSURES from the verify, kept because they generalise:
  * One ledger row was closed through the Fn/FnMut CLASSIFICATION channel rather
    than the loan channel, and the report did not say so — a row can go green for
    a reason other than the one the round is claiming.
  * Four new `.expected` were bare prefixes (`cannot borrow 'x' as mutable`) that
    would still match if the diagnostic degraded to a DIFFERENT, wrong root. The
    twelve imported ones pin the full sentence; the native ones should too.

The work is in `git stash` with the roots in its message, not discarded.

## D1 + D2 — A LOAN OUTLIVES THE LIVENESS OF ITS HOLDER (2026-08-25)

The two spellings the class-C round left blocking, closed one cell at a time.
Both are in `src/compiler/borrow_check.cpp`; neither touches the other's code.

D1 — NO LOOP BODY IN THE LANGUAGE HAD INTRA-BODY NLL. `release_dead_borrows`
had two call sites, both inside a statement walk that folds the release cursor;
`visit_loop_body` walked its body with a bare `each_stmt` in BOTH passes and had
neither. All four loop forms (While / For / Loop / ForEach) route through it, so
a loan raised in any loop body survived to the body's `}` and was retired only
lexically by `pop_scope`. Isolating pair, one property (THE LOOP), same body:

    while i < 3 { let r = &mut n; *r = *r + 1; acc = acc + n; }   rc 1
    if   i < 3 { let r = &mut n; *r = *r + 1; acc = acc + n; }    rc 0

BOTH SUSPECTS NAMED IN THE BRIEF WERE REJECTED BY PROBE, not by reading. The
back-edge `merge_loans` J0 rule is refuted by a use of `n` ABOVE the raise
inside the body (rc 0 — no raised counter crosses into iteration 2 for this
shape). `release_dead_borrows` sweeping only `scopes_.back()` is not D1's root
either: the record is deposited into the loop-body frame, which IS `back()`.
FIX: one walk, `walk_stmts_releasing(BlockRef, bool defer_release)`, called from
`visit_block`, both `visit_loop_body` passes, and the transparent-destructuring
block — which removes the duplicated fold that site was carrying.

D2 — THE FIELD-CAPTURE ARM WAS THE ONE CALL OF SIX THAT PASSED NO HOLDER.
`take_field_borrow` has six call sites; five pass `holder`, the `ClosureBox`
capture arm did not. The missing argument is the closure binding — the same
`holder` variable, in scope, already used sixteen lines below, and already
passed by the whole-root arm eleven lines above (which is why a whole-var
capture was fine). `release_dead_borrows`' field loop skips `holder.empty()`
records, so a `|| s.a` capture was unreachable by NLL. FIX: one call, two words.
This is the sixth time this month the fix was a call that was not made.

D3 — REPORTED, NOT LANDED, AND WHY. `release_dead_borrows` sweeping only
`scopes_.back()` is a real, separate defect: a loan whose holder dies inside a
nested block is invisible to that block's releases, so `let r = &mut n; { *r =
…; z = n; }` refuses while THE IDENTICAL STATEMENTS WITHOUT THE BLOCK compile.
Three attempts to close it in this round, each rebuilt and measured, each
producing an OVER-REFUSAL from a change that only ever releases: sweeping every
frame stops `plan_walker.register_native_rels` compiling; adding a pass-1
snapshot/restore of the surviving frames moves the failure to eight
`btfl`/`bt` functions ("cannot borrow 'a' as mutable: 'a' has shared borrows");
stating the boundary as a release FLOOR on the loop body instead leaves those
same eight. The third variant was reverted and the revert rebuilt GREEN (rc 0,
stdlib compiles), which is the control in both directions. D3 needs its own
round with a guard corpus for the frame/counter interaction, and folding it in
here would have made every attribution in the round ambiguous.

TWO PERMISSIVE HOLES FOUND AND LEFT OPEN, each with its isolating pair, because
each is larger than this round: a TUPLE-field capture registers no loan at all
(`|| t.0` then `t.0 = 5` WHILE THE CLOSURE IS STILL LIVE, rc 0, against rc 1 for
the struct twin) — the tuple path never reaches `take_field_borrow`, so closing
it CREATES a D2 instance; and CLOSURE BODIES ARE NOT LOAN-CHECKED AT ALL (a flat
`let r = &mut n; let s = &mut n; *r = *s + 1;` inside a closure body, rc 0,
against rc 1 for the identical three statements in `fn main`). The second makes
"a loop inside a closure" unmeasurable today, so that neighbour's rc 0 is not
evidence of health.

FIXTURES — FOUR refuse fixtures and SIX admit twins (the narrative said five and
five; the census block above it says +6 pass / +4 fail, and direct listing
agrees with the census block. Corrected here rather than in the block, because
the block was right.) EVERY ADMIT TWIN
EXERCISES THE WRITE AFTER THE HOLDER IS DEAD, which is the whole property the
last round's twin could not see. The refuse half is the over-refusal guard set:
the holder still live below the write (both roots), a genuinely overlapping
mutable pair inside one iteration, and RFC-2229 sibling disjointness.

## 8i. D6 — A `&mut` CLOSURE CAPTURE OF A FIELD REGISTERS A SHARED LOAN — 2026-08-25

Found by the D1/D2 round's adversarial verify, CONFIRMED BY ME, and it is why
that round's `_mut` fixture pair could not pin what its header claimed.

    two mut-capturing closures of the SAME FIELD, both live   -> rc 0   ADMITTED
    the byte-identical program over the WHOLE VARIABLE        -> rc 1
        "cannot borrow 'n' as mutable: already mutably borrowed"

One property apart: field versus whole. `capture_is_mut` never reaches the field
record, so `|| { s.a = s.a + 1 }` does not block a concurrent read or a second
mut capture of `s.a`, where both the whole-var capture and the direct
`&mut s.a` spelling do.

⚠ THE EVIDENCE THAT IT WAS INVISIBLE: `bc_nll_d2_field_live_refuse.expected` and
`bc_nll_d2_field_live_mut_refuse.expected` pin the SAME string, and it is the
SHARED-borrow wording. Perturbing the mutness reds neither. The mut fixture's
header has been corrected to say so, and to state that when D6 closes, its
`.expected` must move to the mutably-borrowed wording — that change IS the proof
the fix landed.

This is the third fixture this week that could not contradict its own claim (the
const cell's admit twin exercised only the bare spelling; the class-C twin wrote
its sibling before the holder's last use). The pattern is worth naming: a twin
written from the FIX rather than from the PROPERTY tests the path the author
just walked, and the untaken path is exactly where the next hole is.

## 8j. usize built-ins — the emitted index and limit SPELLING moved, re-golden

`.len()` and slice indexing are `usize` (squeue len_returns_i64_not_usize). The
query emitter now writes the batch-row read as `[(__bj0 as usize)]` and the
limit guard as `((__out.len() as i64)) < (N)`. Measured equal: the change is the
cast's target type only; the loop shape, the reads and the break are the same
tokens in the same order (`slice_scan_shape.golden` differs in that one cast).
Re-goldened: `slice_scan_shape.golden`; needles moved in
`slice_scan_codegen_gate.sh`, `rowmajor_batch_gate.sh`,
`order_desc_pair_gate.sh`, `order_elision_pair_gate.sh`.


## 8k. ElError by its path — the emitted return type's SPELLING moved, re-golden

ADR 0059 R1c step 3: the legacy name queries resolve at the hook as written code
does, so the query emitter spells the error type it writes into a signature by
its path, `logos.std.wql.el.ElError` (the hook module, e.g. a Canon hook, need
not import `logos.std.wql.el`). Measured equal: the change is the type's
spelling only; it names the same declaration (`logos.std.wql.el::ElError`), and
the loop shape, the reads and the break are the same tokens in the same order
(`slice_scan_shape.golden` differs in that one path).
Re-goldened: `slice_scan_shape.golden`; the needle moved in
`wql_shadowed_column_gate.sh` (it accepts either spelling).